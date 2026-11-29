#include "WowPacketHandler.h"
#include "WowOpcodes.h"
#include "WowConnectionManager.h"
#include "Formats/Dbc/DbcStore.h"
#include "Formats/Dbc/MapUiDbc.h"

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
    TArray<uint8> Body;
    Body.Append(reinterpret_cast<const uint8*>(&Guid), sizeof(Guid));
    OnSendPacket.Execute(bPlayerMount ? WowOpcode::CMSG_PLAYER_VEHICLE_ENTER : WowOpcode::CMSG_SPELLCLICK, Body);
    return true;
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
