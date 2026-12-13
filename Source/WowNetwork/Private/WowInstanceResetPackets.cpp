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
    Handlers.Add(WowOpcode::SMSG_RAID_INSTANCE_INFO, &FWowPacketHandler::HandleSavedInstances);
    Handlers.Add(WowOpcode::SMSG_CALENDAR_RAID_LOCKOUT_UPDATED, &FWowPacketHandler::HandleCalendarLockoutUpdated);
    Handlers.Add(WowOpcode::SMSG_UPDATE_INSTANCE_OWNERSHIP, &FWowPacketHandler::HandleInstanceOwnership);
    Handlers.Add(WowOpcode::SMSG_UPDATE_LAST_INSTANCE, &FWowPacketHandler::HandleLastInstance);
    Handlers.Add(WowOpcode::SMSG_INSTANCE_RESET, &FWowPacketHandler::HandleInstanceReset);
    Handlers.Add(WowOpcode::SMSG_INSTANCE_RESET_FAILED, &FWowPacketHandler::HandleInstanceResetFailed);
}

void FWowPacketHandler::QuerySavedInstances()
{
    OnSendPacket.ExecuteIfBound(WowOpcode::CMSG_REQUEST_RAID_INFO, {});
}

bool FWowPacketHandler::SetSavedInstanceExtend(int32 Index, bool bExtend, const FMapDbc& Maps)
{
    if (!EntityManager.LocalPlayerGuid || !OnSendPacket.IsBound() || !SavedInstances.IsValidIndex(Index)) return false;
    const double Now = FPlatformTime::Seconds();
    if (PendingRaidExtension && Now < PendingRaidExtension->Deadline) return false;

    const auto& Save = SavedInstances[Index];
    const auto* Map = Maps.GetById(Save.Map);
    if (!Map || Map->MapType != 2 || !Save.Locked || !Save.Id || !Save.Reset || Save.Extended == bExtend) return false;

    TArray<uint8> Data;
    Data.Reserve(9);
    for (const uint32 Field : {Save.Map, Save.Difficulty})
        for (int32 Byte = 0; Byte < 4; ++Byte)
            Data.Add(uint8(Field >> (8 * Byte)));
    Data.Add(bExtend ? 1 : 0);

    PendingRaidExtension = FPendingRaidExtension{Save.Map, Save.Difficulty, Save.Id, bExtend, Now + 5.0};
    OnSendPacket.Execute(WowOpcode::CMSG_SET_SAVED_INSTANCE_EXTEND, Data);
    return true;
}

void FWowPacketHandler::HandleSavedInstances(FPacketReader& R)
{
    if (!R.CanRead(4)) return;
    const uint32 Count = R.ReadU32();
    if (Count >= 1000 || R.Remaining() != int32(Count) * 22) return;

    TArray<FSavedInstance> Parsed;
    Parsed.Reserve(Count);
    TSet<uint64> Modes;
    for (uint32 Index = 0; Index < Count; ++Index)
    {
        FSavedInstance Row;
        Row.Map = R.ReadU32();
        Row.Difficulty = R.ReadU32();
        Row.Id = R.ReadU64();
        const uint8 Locked = R.ReadU8();
        const uint8 Extended = R.ReadU8();
        Row.Reset = R.ReadU32();
        const uint64 Mode = (uint64(Row.Map) << 32) | Row.Difficulty;
        if (!Row.Id || Row.Difficulty > 3 || Locked > 1 || Extended > 1 || Modes.Contains(Mode)) return;
        Modes.Add(Mode);
        Row.Locked = Locked != 0;
        Row.Extended = Extended != 0;
        Parsed.Add(Row);
    }
    SavedInstances = MoveTemp(Parsed);
    OnSavedInstancesChanged.Broadcast();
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
