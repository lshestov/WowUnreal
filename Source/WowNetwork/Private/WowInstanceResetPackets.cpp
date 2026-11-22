#include "WowPacketHandler.h"
#include "Formats/Dbc/DbcStore.h"

namespace
{
bool IsInstanceMap(const FMapDbcEntry* Map)
{
    return Map && (Map->MapType == 1 || Map->MapType == 2);
}

bool HasScheduledReset(uint32 MapId, uint32 Difficulty)
{
    const auto* Mode = FDbcStore::Get().Maps().GetDifficulty(MapId, Difficulty);
    return Mode && Mode->ResetSeconds != 0;
}
}

void FWowPacketHandler::RegisterInstanceResetHandlers()
{
    Handlers.Add(WowOpcode::SMSG_UPDATE_INSTANCE_OWNERSHIP, &FWowPacketHandler::HandleInstanceOwnership);
    Handlers.Add(WowOpcode::SMSG_UPDATE_LAST_INSTANCE, &FWowPacketHandler::HandleLastInstance);
    Handlers.Add(WowOpcode::SMSG_INSTANCE_RESET, &FWowPacketHandler::HandleInstanceReset);
    Handlers.Add(WowOpcode::SMSG_INSTANCE_RESET_FAILED, &FWowPacketHandler::HandleInstanceResetFailed);
}

void FWowPacketHandler::HandleInstanceOwnership(FPacketReader& R)
{
    if (R.Remaining() != 4) return;
    const uint32 Owns = R.ReadU32();
    if (Owns <= 1) bOwnsInstance = Owns != 0;
}

void FWowPacketHandler::RememberResettableInstance(uint32 FromMap, uint32 ToMap)
{
    const auto* Map = FDbcStore::Get().Maps().GetById(FromMap);
    if (FromMap == ToMap || !IsInstanceMap(Map)) return;
    const uint32 Difficulty = Map->MapType == 2 ? RaidDifficulty : DungeonDifficulty;
    if (HasScheduledReset(FromMap, Difficulty)) return;
    LastResettableMap = FromMap;
    LastResettableInstanceAt = FPlatformTime::Seconds();
}

void FWowPacketHandler::HandleLastInstance(FPacketReader& R)
{
    if (R.Remaining() == 4) RememberResettableInstance(R.ReadU32(), CurrentMapId);
}

bool FWowPacketHandler::CanShowResetInstances() const
{
    if (!bOwnsInstance || LastResettableMap == MAX_uint32 ||
        FPlatformTime::Seconds() - LastResettableInstanceAt > 90000.0) return false;
    const auto& Maps = FDbcStore::Get().Maps();
    const auto* Current = Maps.GetById(CurrentMapId);
    if (IsInstanceMap(Current) && !HasScheduledReset(CurrentMapId, Current->MapType == 2 ? RaidDifficulty : DungeonDifficulty)) return false;
    const auto* Previous = Maps.GetById(LastResettableMap);
    return IsInstanceMap(Previous) && !HasScheduledReset(LastResettableMap, Previous->MapType == 2 ? RaidDifficulty : DungeonDifficulty);
}

void FWowPacketHandler::SendResetInstances()
{
    if (!CanShowResetInstances() || (GroupInfo.MemberCount > 1 && GroupInfo.LeaderGuid != EntityManager.LocalPlayerGuid)) return;
    OnSendPacket.ExecuteIfBound(WowOpcode::CMSG_RESET_INSTANCES, {});
}

void FWowPacketHandler::HandleInstanceReset(FPacketReader& R)
{
    if (R.Remaining() != 4) return;
    const uint32 Map = R.ReadU32();
    LastResettableMap = MAX_uint32;
    if (InstanceResetNotices.Num() >= 64) InstanceResetNotices.RemoveAt(0);
    InstanceResetNotices.Add({Map, INDEX_NONE});
}

void FWowPacketHandler::HandleInstanceResetFailed(FPacketReader& R)
{
    if (R.Remaining() != 8) return;
    const uint32 Reason = R.ReadU32();
    const uint32 Map = R.ReadU32();
    if (Reason > 2) return;
    if (InstanceResetNotices.Num() >= 64) InstanceResetNotices.RemoveAt(0);
    InstanceResetNotices.Add({Map, int32(Reason)});
}
