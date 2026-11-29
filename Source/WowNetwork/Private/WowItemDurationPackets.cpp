#include "WowPacketHandler.h"

void FWowPacketHandler::HandleItemTimeUpdate(FPacketReader& Reader)
{
    if (Reader.Remaining() != 12 || !EntityManager.LocalPlayerGuid) return;
    const uint64 ItemGuid = Reader.ReadU64();
    const uint32 Seconds = Reader.ReadU32();
    if (!ItemGuid) return;
    EntityManager.UpdateItemLifetime(ItemGuid, Seconds);
}
