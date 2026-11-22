#include "WowPacketHandler.h"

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
