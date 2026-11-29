#include "WowPacketHandler.h"
#include "WowConnectionManager.h"
#include "WowOpcodes.h"
#include "Formats/Dbc/DbcStore.h"
#include "Formats/Dbc/MapUiDbc.h"

namespace
{
constexpr uint32 CanSwitchSeat = 0x04000000;

void AppendSeatTarget(TArray<uint8>& Body, uint64 Guid, uint8 Seat)
{
    const int32 MaskIndex = Body.Add(0);
    for (int32 Byte = 0; Byte < 8; ++Byte)
    {
        if (const uint8 Part = uint8(Guid >> (8 * Byte)))
        {
            Body[MaskIndex] |= uint8(1u << Byte);
            Body.Add(Part);
        }
    }
    Body.Add(Seat);
}

TArray<uint8> ControlledSeatChange(const FWowEntity& Base, uint64 TargetGuid, uint8 Seat)
{
    const uint32 Clock = uint32(uint64(FPlatformTime::Seconds() * 1000.));
    auto Body = UWowConnectionManager::BuildMovementPacket(Base.Guid, Base.Movement, Clock);
    AppendSeatTarget(Body, TargetGuid, Seat);
    return Body;
}

const FWowEntity* ResolveSeat(const FWowPacketHandler& Handler, const FWowEntity& Base, int32& Remaining,
    int8& OutSeat, TSet<uint64>& Visited)
{
    const auto* Vehicle = FDbcStore::Get().MapUi().Vehicle(Base.VehicleId);
    if (!Vehicle || Visited.Contains(Base.Guid)) return nullptr;
    Visited.Add(Base.Guid);
    for (int8 Seat = 0; Seat < int8(UE_ARRAY_COUNT(Vehicle->Seats)); ++Seat)
    {
        const auto* Passenger = Handler.FindVehicleSeatOccupant(Base.Guid, Seat);
        if (Passenger && !Passenger->IsPlayer() && FDbcStore::Get().MapUi().Vehicle(Passenger->VehicleId))
        {
            if (const auto* Found = ResolveSeat(Handler, *Passenger, Remaining, OutSeat, Visited)) return Found;
        }
        else if (Vehicle->Seats[Seat] && Remaining-- == 0)
        {
            OutSeat = Seat;
            return &Base;
        }
    }
    return nullptr;
}
}

const FWowEntity* FWowPacketHandler::FindVehicleSeatOccupant(uint64 VehicleGuid, int8 Seat) const
{
    for (const auto& Pair : EntityManager.GetAll())
    {
        const auto& Unit = *Pair.Value;
        if (Unit.IsUnit() && Unit.Movement.TransportGuid == VehicleGuid && Unit.Movement.TransportSeat == Seat)
            return &Unit;
    }
    return nullptr;
}

const FWowEntity* FWowPacketHandler::ResolveVehicleVirtualSeat(const FWowEntity* Unit, int32 VirtualSeat, int8& OutSeat,
    const FWowEntity** OutRoot) const
{
    if (!Unit || !Unit->IsUnit() || VirtualSeat < 0) return nullptr;
    const FWowEntity* Base = Unit;
    TSet<uint64> Parents{Base->Guid};
    while (const auto* Parent = GetRiddenVehicle(Base))
    {
        if (Parents.Contains(Parent->Guid)) return nullptr;
        Parents.Add(Parent->Guid);
        Base = Parent;
    }
    if (OutRoot) *OutRoot = Base;
    TSet<uint64> Visited;
    return ResolveSeat(*this, *Base, VirtualSeat, OutSeat, Visited);
}

bool FWowPacketHandler::RequestVehicleSeatStep(bool bNext)
{
    const auto* Rider = EntityManager.GetLocalPlayer();
    const auto* Base = GetRiddenVehicle(Rider);
    const auto* Seat = Base ? FDbcStore::Get().MapUi().Seat(Base->VehicleId, Rider->Movement.TransportSeat) : nullptr;
    if (!Seat || !(Seat->Flags & CanSwitchSeat) || !OnSendPacket.IsBound()) return false;

    BeginVehicleSeatChange(Rider->Guid);
    if (GetActiveMover() == Base->Guid)
    {
        const uint8 Direction = bNext ? 1 : 0xFF;
        OnSendPacket.Execute(WowOpcode::CMSG_CHANGE_SEATS_ON_CONTROLLED_VEHICLE, ControlledSeatChange(*Base, 0, Direction));
    }
    else if (bNext) OnSendPacket.Execute(WowOpcode::CMSG_REQUEST_VEHICLE_NEXT_SEAT, {});
    else OnSendPacket.Execute(WowOpcode::CMSG_REQUEST_VEHICLE_PREV_SEAT, {});
    return true;
}

bool FWowPacketHandler::RequestVehicleSeatSwitch(int32 VirtualSeat)
{
    const auto* Rider = EntityManager.GetLocalPlayer();
    const auto* Base = GetRiddenVehicle(Rider);
    const auto& Dbc = FDbcStore::Get().MapUi();
    const auto* CurrentSeat = Base ? Dbc.Seat(Base->VehicleId, Rider->Movement.TransportSeat) : nullptr;
    if (!CurrentSeat || !(CurrentSeat->Flags & CanSwitchSeat) || !OnSendPacket.IsBound()) return false;

    int8 TargetIndex = -1;
    const auto* Target = ResolveVehicleVirtualSeat(Rider, VirtualSeat, TargetIndex);
    const auto* TargetSeat = Target ? Dbc.Seat(Target->VehicleId, TargetIndex) : nullptr;
    if (!TargetSeat || !(TargetSeat->Flags & CanSwitchSeat) || FindVehicleSeatOccupant(Target->Guid, TargetIndex))
        return false;

    BeginVehicleSeatChange(Rider->Guid);
    if (GetActiveMover() == Base->Guid)
    {
        OnSendPacket.Execute(WowOpcode::CMSG_CHANGE_SEATS_ON_CONTROLLED_VEHICLE,
            ControlledSeatChange(*Base, Target->Guid, uint8(TargetIndex)));
    }
    else
    {
        TArray<uint8> Body;
        AppendSeatTarget(Body, Target->Guid, uint8(TargetIndex));
        OnSendPacket.Execute(WowOpcode::CMSG_REQUEST_VEHICLE_SWITCH_SEAT, Body);
    }
    return true;
}
