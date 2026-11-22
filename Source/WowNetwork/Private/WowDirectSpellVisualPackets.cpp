#include "WowPacketHandler.h"

void FWowPacketHandler::HandlePlaySpellVisual(FPacketReader& R)
{
    ReadDirectSpellVisual(R, false);
}

void FWowPacketHandler::HandlePlaySpellImpact(FPacketReader& R)
{
    ReadDirectSpellVisual(R, true);
}

void FWowPacketHandler::ReadDirectSpellVisual(FPacketReader& R, bool bImpact)
{
    if (R.Remaining() != 12) return;
    const uint64 Owner = R.ReadU64();
    const uint32 Kit = R.ReadU32();
    const auto* Entity = EntityManager.Find(Owner);
    if (Kit && Entity && Entity->IsUnit()) OnDirectSpellVisual.Broadcast(Owner, Kit, bImpact);
}
