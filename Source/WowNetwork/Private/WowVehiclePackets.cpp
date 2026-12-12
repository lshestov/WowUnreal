#include "WowPacketHandler.h"
#include "WowOpcodes.h"
#include "WowConnectionManager.h"
#include "Formats/Dbc/DbcStore.h"
#include "Formats/Dbc/MapUiDbc.h"

DEFINE_LOG_CATEGORY_STATIC(LogWowVehiclePackets, Log, All);

const FWowEntity* FWowPacketHandler::GetRiddenVehicle(const FWowEntity* Rider) const
{
    const auto* Base = Rider && Rider->Movement.TransportSeat >= 0 ? EntityManager.Find(Rider->Movement.TransportGuid) : nullptr;
    return Base && Base->IsUnit() && Base->VehicleId ? Base : nullptr;
}

bool FWowPacketHandler::RequestSpellClick(uint64 Guid)
{
    const auto* Player = EntityManager.GetLocalPlayer();
    const auto* Target = EntityManager.FindUnit(Guid);
    if (!Player || !Target || Target == Player || Player->GetHealth() <= 0 || Target->GetHealth() <= 0
        || !OnSendPacket.IsBound()) return false;
    const bool bPlayerMount = Target->IsPlayer();
    const uint32 Flag = bPlayerMount ? WowNpcFlags::PLAYER_VEHICLE : WowNpcFlags::SPELLCLICK;
    if (!(Target->GetNpcFlags() & Flag) || (bPlayerMount && !GroupInfo.FindMember(Guid))) return false;
    if (FVector::DistSquared(Player->Movement.Position, Target->Movement.Position) > FMath::Square(5.f +
        FMath::Max(0.f, Target->GetFieldFloat(UnitField::COMBATREACH)))) return false;
    if (Target->VehicleId || bPlayerMount)
    {
        const double Now = FPlatformTime::Seconds();
        if (PendingRideGuid == Guid && Now < PendingRideDeadline) return false;
        PendingRideGuid = Guid;
        PendingRideDeadline = Now + 2.0;
    }
    TArray<uint8> Body;
    Body.Append(reinterpret_cast<const uint8*>(&Guid), sizeof(Guid));
    OnSendPacket.Execute(bPlayerMount ? WowOpcode::CMSG_PLAYER_VEHICLE_ENTER : WowOpcode::CMSG_SPELLCLICK, Body);
    return true;
}

void FWowPacketHandler::HandleCancelExpectedRide(FPacketReader& R)
{
    if (R.Remaining() || !PendingRideGuid) return;
    UE_LOG(LogWowVehiclePackets, Log, TEXT("Cancelled expected vehicle ride: guid=%llu"), PendingRideGuid);
    PendingRideGuid = 0;
}

void FWowPacketHandler::HandleBreakTarget(FPacketReader& R)
{
    if (!R.CanRead(1 + FMath::CountBits(R.Data[R.Pos]))) return;
    const uint64 Guid = R.ReadPackedGuid();
    if (Guid && !R.Remaining()) OnBreakTarget.Broadcast(Guid);
}

void FWowPacketHandler::AcknowledgeLocalSplineDone(const FWowMovementInfo& Movement, uint32 Time)
{
    constexpr uint32 TransportSpline = WowSplineFlags::TransportEnter | WowSplineFlags::TransportExit;
    const uint64 Guid = EntityManager.LocalPlayerGuid;
    if (!Guid || Movement.bHasActiveSpline || (!Movement.bTaxiSpline && !(Movement.SplineFlags & TransportSpline)) ||
        !OnSendPacket.IsBound()) return;
    auto Body = UWowConnectionManager::BuildMovementPacket(Guid, Movement, Time);
    Body.Append(reinterpret_cast<const uint8*>(&Movement.SplineId), sizeof(Movement.SplineId));
    OnSendPacket.Execute(WowOpcode::CMSG_MOVE_SPLINE_DONE, Body);
}

bool FWowPacketHandler::RequestVehicleExit()
{
    const auto* Player = EntityManager.GetLocalPlayer();
    const auto* Base = GetRiddenVehicle(Player);
    const auto* Seat = Base ? FDbcStore::Get().MapUi().Seat(Base->VehicleId, Player->Movement.TransportSeat) : nullptr;
    if (!Seat || !(Seat->Flags & 0x02000000) || !OnSendPacket.IsBound()) return false;
    if (GetActiveMover() == Base->Guid)
    {
        const uint32 Clock = uint32(uint64(FPlatformTime::Seconds() * 1000.));
        OnSendPacket.Execute(WowOpcode::CMSG_DISMISS_CONTROLLED_VEHICLE,
            UWowConnectionManager::BuildMovementPacket(Base->Guid, Base->Movement, Clock));
    }
    else OnSendPacket.Execute(WowOpcode::CMSG_REQUEST_VEHICLE_EXIT, {});
    return true;
}

void FWowPacketHandler::HandlePlayerVehicleData(FPacketReader& R)
{
    if (!R.CanRead(5)) return;
    const uint64 Guid = R.ReadPackedGuid();
    if (R.Remaining() != 4) return;
    if (auto* Unit = EntityManager.FindUnit(Guid))
    {
        Unit->VehicleId = R.ReadU32();
        EntityManager.OnEntityUpdated.Broadcast(*Unit);
    }
}
