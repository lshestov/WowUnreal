#include "WowPacketHandler.h"
#include "Formats/Dbc/DbcStore.h"

namespace
{
constexpr uint32 GhostFlag = 0x10;
constexpr uint32 WaitingToResurrect = 2584;
constexpr uint32 ResurrectionIntervalMs = 30000;
constexpr double EnterDistanceSquared = 20. * 20.;
constexpr double LeaveDistanceSquared = 22. * 22.;

bool IsReleasedGhost(const FWowPlayerEntity* Player)
{
    return Player && (Player->GetField(PlayerField::FLAGS) & GhostFlag);
}

bool HasWaitingAura(const FWowPlayerEntity& Player)
{
    return Player.Auras.ContainsByPredicate([](const FAuraInfo& Aura)
    {
        return Aura.bActive && Aura.SpellId == WaitingToResurrect;
    });
}

template <typename T>
TArray<uint8> PacketField(const T& Value)
{
    return TArray<uint8>(reinterpret_cast<const uint8*>(&Value), sizeof(Value));
}
}

double FWowPacketHandler::AreaSpiritGuideDistanceSquared(const FWowPlayerEntity& Player, const FWowEntity* Guide) const
{
    if (!Guide || !Guide->IsUnit() || Guide->IsPlayer() || !(Guide->GetField(UnitField::NPC_FLAGS) & WowNpcFlags::SPIRIT_GUIDE))
        return TNumericLimits<double>::Max();
    const uint32 PlayerFaction = Player.GetFactionTemplate();
    const uint32 GuideFaction = Guide->GetField(UnitField::FACTIONTEMPLATE);
    if (!PlayerFaction || !GuideFaction || (GuideFaction != PlayerFaction &&
        FDbcStore::Get().ItemUi().DefaultReaction(GuideFaction, PlayerFaction) < 5))
        return TNumericLimits<double>::Max();
    const auto& Position = LastLocalMovementGuid == Player.Guid ? LastLocalMovement.Position : Player.Movement.Position;
    if (Position.ContainsNaN() || Guide->Movement.Position.ContainsNaN()) return TNumericLimits<double>::Max();
    return FVector::DistSquared(Position, Guide->Movement.Position);
}

void FWowPacketHandler::CloseAreaSpiritHealer()
{
    if (AreaSpiritHealer.bInRange) ++AreaSpiritHealer.Revision;
    AreaSpiritHealer.bInRange = false;
    AreaSpiritHealer.Deadline = 0.;
    bAreaSpiritHealerQuery = false;
}

void FWowPacketHandler::ResetAreaSpiritHealer()
{
    CloseAreaSpiritHealer();
    AreaSpiritHealer.Guid = 0;
    AreaSpiritHealerPlayer = 0;
    bAreaSpiritHealerQueueSent = false;
    bAreaSpiritHealerAuraSeen = false;
    bAreaSpiritHealerCancelSent = false;
}

int32 FWowPacketHandler::GetAreaSpiritHealerTime() const
{
    return AreaSpiritHealer.bInRange
        ? FMath::FloorToInt(FMath::Max(0., AreaSpiritHealer.Deadline - FPlatformTime::Seconds())) : 0;
}

bool FWowPacketHandler::RequestAreaSpiritHealer(uint64 Guid)
{
    const auto* Player = EntityManager.GetLocalPlayer();
    if (!IsReleasedGhost(Player) || !Guid || !OnSendPacket.IsBound() ||
        AreaSpiritGuideDistanceSquared(*Player, EntityManager.Find(Guid)) > EnterDistanceSquared) return false;
    if (AreaSpiritHealerPlayer != Player->Guid)
    {
        ResetAreaSpiritHealer();
        AreaSpiritHealerPlayer = Player->Guid;
    }
    if (AreaSpiritHealer.Guid == Guid && (bAreaSpiritHealerQuery || AreaSpiritHealer.Deadline)) return false;
    if (AreaSpiritHealer.Guid && AreaSpiritHealer.Guid != Guid)
    {
        CancelAreaSpiritHeal();
        CloseAreaSpiritHealer();
    }
    AreaSpiritHealer.Guid = Guid;
    bAreaSpiritHealerQuery = OnSendPacket.ExecuteIfBound(WowOpcode::CMSG_AREA_SPIRIT_HEALER_QUERY, PacketField(Guid));
    if (!bAreaSpiritHealerQuery) AreaSpiritHealer.Guid = 0;
    return bAreaSpiritHealerQuery;
}

bool FWowPacketHandler::AcceptAreaSpiritHeal()
{
    const auto* Player = EntityManager.GetLocalPlayer();
    if (!IsReleasedGhost(Player) || Player->Guid != AreaSpiritHealerPlayer || !AreaSpiritHealer.bInRange ||
        !AreaSpiritHealer.Guid || bAreaSpiritHealerQueueSent || bAreaSpiritHealerCancelSent || HasWaitingAura(*Player) ||
        AreaSpiritGuideDistanceSquared(*Player, EntityManager.Find(AreaSpiritHealer.Guid)) > LeaveDistanceSquared)
        return false;
    bAreaSpiritHealerQueueSent = OnSendPacket.ExecuteIfBound(WowOpcode::CMSG_AREA_SPIRIT_HEALER_QUEUE,
        PacketField(AreaSpiritHealer.Guid));
    return bAreaSpiritHealerQueueSent;
}

bool FWowPacketHandler::CancelAreaSpiritHeal()
{
    const auto* Player = EntityManager.GetLocalPlayer();
    if (!IsReleasedGhost(Player) || Player->Guid != AreaSpiritHealerPlayer || bAreaSpiritHealerCancelSent ||
        (!bAreaSpiritHealerQueueSent && !HasWaitingAura(*Player))) return false;
    if (!OnSendPacket.ExecuteIfBound(WowOpcode::CMSG_CANCEL_AURA, PacketField(WaitingToResurrect))) return false;
    // Ordered after any pending queue request. A late application of 2584 does not re-open the old offer.
    bAreaSpiritHealerCancelSent = true;
    bAreaSpiritHealerQueueSent = false;
    CloseAreaSpiritHealer();
    return true;
}

void FWowPacketHandler::UpdateAreaSpiritHealer()
{
    const auto* Player = EntityManager.GetLocalPlayer();
    if (!IsReleasedGhost(Player))
    {
        // A battleground wave clears the ghost flag but can leave the permanent
        // waiting aura on the player. Close this guide's queue on the realm too.
        if (Player && Player->Guid == AreaSpiritHealerPlayer && AreaSpiritHealer.Deadline &&
            !bAreaSpiritHealerCancelSent && (bAreaSpiritHealerQueueSent || HasWaitingAura(*Player)))
        {
            OnSendPacket.ExecuteIfBound(WowOpcode::CMSG_CANCEL_AURA, PacketField(WaitingToResurrect));
        }
        ResetAreaSpiritHealer();
        return;
    }
    if (AreaSpiritHealerPlayer != Player->Guid)
    {
        ResetAreaSpiritHealer();
        AreaSpiritHealerPlayer = Player->Guid;
    }

    const bool bHasAura = HasWaitingAura(*Player);
    if (bAreaSpiritHealerAuraSeen && !bHasAura)
    {
        // Aura removal signals the end of the actual queue. If the player switched guides,
        // preserve a new timer received while waiting for the old cancellation to settle.
        if (!bAreaSpiritHealerCancelSent) CloseAreaSpiritHealer();
        bAreaSpiritHealerCancelSent = false;
        bAreaSpiritHealerQueueSent = false;
    }
    bAreaSpiritHealerAuraSeen = bHasAura;
    if (AreaSpiritHealer.Guid &&
        AreaSpiritGuideDistanceSquared(*Player, EntityManager.Find(AreaSpiritHealer.Guid)) <= LeaveDistanceSquared)
    {
        if (AreaSpiritHealer.Deadline && !AreaSpiritHealer.bInRange && !bHasAura)
        {
            bAreaSpiritHealerCancelSent = false;
            AreaSpiritHealer.bInRange = true;
            ++AreaSpiritHealer.Revision;
        }
        return;
    }
    if (AreaSpiritHealer.Guid)
    {
        CancelAreaSpiritHeal();
        CloseAreaSpiritHealer();
        AreaSpiritHealer.Guid = 0;
    }
    if (!OnSendPacket.IsBound()) return;

    double BestDistance = EnterDistanceSquared;
    uint64 Best = 0;
    for (const auto& Pair : EntityManager.GetAll())
    {
        const double Distance = AreaSpiritGuideDistanceSquared(*Player, Pair.Value.Get());
        if (Distance > BestDistance || (Distance == BestDistance && Best && Pair.Key >= Best)) continue;
        BestDistance = Distance;
        Best = Pair.Key;
    }
    if (Best) RequestAreaSpiritHealer(Best);
}

void FWowPacketHandler::HandleAreaSpiritHealerTime(FPacketReader& Reader)
{
    if (Reader.Remaining() != 12 || !bAreaSpiritHealerQuery) return;
    const uint64 Guid = Reader.ReadU64();
    const uint32 Milliseconds = Reader.ReadU32();
    const auto* Player = EntityManager.GetLocalPlayer();
    if (!Guid || Guid != AreaSpiritHealer.Guid || !Milliseconds || Milliseconds > ResurrectionIntervalMs ||
        !IsReleasedGhost(Player) || Player->Guid != AreaSpiritHealerPlayer ||
        AreaSpiritGuideDistanceSquared(*Player, EntityManager.Find(Guid)) > LeaveDistanceSquared) return;

    bAreaSpiritHealerQuery = false;
    AreaSpiritHealer.Deadline = FPlatformTime::Seconds() + Milliseconds / 1000.;
    if (bAreaSpiritHealerCancelSent && HasWaitingAura(*Player)) return;
    bAreaSpiritHealerCancelSent = false;
    if (!AreaSpiritHealer.bInRange)
    {
        AreaSpiritHealer.bInRange = true;
        ++AreaSpiritHealer.Revision;
    }
}
