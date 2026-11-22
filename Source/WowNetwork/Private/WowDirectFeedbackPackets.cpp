#include "WowPacketHandler.h"
#include "Net/WowPacketAudit.h"

DEFINE_LOG_CATEGORY_STATIC(LogWowDirectFeedback, Log, All);

void FWowPacketHandler::HandlePreResurrect(FPacketReader& Reader)
{
    if (!Reader.CanRead(1) || Reader.Remaining()!=1+int32(FMath::CountBits(Reader.Data[Reader.Pos]))) return;
    const uint64 Guid=Reader.ReadPackedGuid();
    if (!Guid) return;
    OnClearMissilesForTarget.Broadcast(Guid);
    if (WowPacketAudit::Enabled()) UE_LOG(LogWowDirectFeedback,Log,TEXT("pre-resurrect target=%016llX"),Guid);
}

void FWowPacketHandler::HandleDurabilityDeath(FPacketReader& Reader)
{
    if (Reader.Remaining()) return;
    OnDurabilityDeath.Broadcast();
    if (WowPacketAudit::Enabled()) UE_LOG(LogWowDirectFeedback,Log,TEXT("durability-death"));
}

void FWowPacketHandler::HandlePlayerBound(FPacketReader& Reader)
{
    if (Reader.Remaining() != 12) return;
    const uint64 Binder = Reader.ReadU64();
    const uint32 Area = Reader.ReadU32();
    // The home position and area are authoritative only in SMSG_BINDPOINTUPDATE.
    OnDirectSound.Broadcast(0x475);
    OnPlayerBound.Broadcast(Binder, Area);
}

void FWowPacketHandler::HandlePlaySound(FPacketReader& Reader)
{
    if (Reader.Remaining() != 4) return;
    if (const uint32 Kit = Reader.ReadU32()) OnDirectSound.Broadcast(Kit);
}
