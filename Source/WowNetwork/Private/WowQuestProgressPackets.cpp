#include "WowPacketHandler.h"
#include "WowOpcodes.h"
#include "HAL/PlatformTime.h"

void FWowPacketHandler::RegisterQuestProgressHandlers()
{
    Handlers.Add(WowOpcode::SMSG_QUERY_QUESTS_COMPLETED_RESPONSE, &FWowPacketHandler::HandleCompletedQuests);
    Handlers.Add(WowOpcode::SMSG_QUERY_TIME_RESPONSE, &FWowPacketHandler::HandleQueryTimeResponse);
    Handlers.Add(WowOpcode::SMSG_QUESTGIVER_QUEST_INVALID, &FWowPacketHandler::HandleQuestInvalid);
    Handlers.Add(WowOpcode::SMSG_QUESTGIVER_QUEST_FAILED, &FWowPacketHandler::HandleQuestFailed);
    Handlers.Add(WowOpcode::SMSG_QUESTLOG_FULL, &FWowPacketHandler::HandleQuestLogFull);
    Handlers.Add(WowOpcode::SMSG_QUESTUPDATE_FAILEDTIMER, &FWowPacketHandler::HandleQuestTimerFailed);
}

void FWowPacketHandler::QueryCompletedQuests()
{
    OnSendPacket.ExecuteIfBound(WowOpcode::CMSG_QUERY_QUESTS_COMPLETED, {});
}

void FWowPacketHandler::StartQuestResetTimer(double Now)
{
    NextQuestResetQueryAt = Now;
    RefreshQuestResetTimer(Now);
}

void FWowPacketHandler::RefreshQuestResetTimer(double Now)
{
    if (!NextQuestResetQueryAt || Now < *NextQuestResetQueryAt || !OnSendPacket.IsBound()) return;

    NextQuestResetQueryAt = Now + 5.0; // Retry if the realm has not answered.
    OnSendPacket.Execute(WowOpcode::CMSG_QUERY_TIME, {});
}

int32 FWowPacketHandler::QuestResetSeconds(double Now) const
{
    const double Remaining = QuestResetAt.Get(Now) - Now;
    return Remaining > 0.0 ? int32(FMath::CeilToInt64(Remaining)) : 0;
}

void FWowPacketHandler::ResetQuestResetTimer()
{
    QuestResetAt.Reset();
    NextQuestResetQueryAt.Reset();
}

void FWowPacketHandler::HandleQueryTimeResponse(FPacketReader& R)
{
    if (!NextQuestResetQueryAt || R.Remaining() != 8) return;
    R.Skip(4); // Realm Unix epoch. The following field is relative to that instant.
    const uint32 Seconds = R.ReadU32();
    // The realm may serialize a negative interval just before processing the reset.
    const double Remaining = Seconds <= uint32(MAX_int32) ? double(Seconds) : 0.0;
    const double Now = FPlatformTime::Seconds();
    QuestResetAt = Now + Remaining;
    NextQuestResetQueryAt = Now + FMath::Clamp(Remaining, 1.0, 3600.0);
    OnQuestLogChanged.Broadcast();
}

void FWowPacketHandler::HandleCompletedQuests(FPacketReader& R)
{
    if (!R.CanRead(4)) return;
    const uint32 Count = R.ReadU32();
    const uint32 Bytes = uint32(R.Remaining());
    if (Bytes % 4 || Count != Bytes / 4) return;

    TSet<uint32> Snapshot;
    Snapshot.Reserve(int32(Count));
    for (uint32 Index = 0; Index < Count; ++Index)
    {
        const uint32 QuestId = R.ReadU32();
        if (!QuestId) return;
        Snapshot.Add(QuestId);
    }

    CompletedQuests = MoveTemp(Snapshot);
    OnQuestQueryComplete.Broadcast();
}

void FWowPacketHandler::HandleQuestInvalid(FPacketReader& R)
{
    if (R.Remaining() != 4) return;
    const uint32 Reason = R.ReadU32();
    // 018F does not identify a quest. Release only this menu's retry gate.
    GossipMenu.ClearQuestSelection();
    OnQuestInvalid.Broadcast(Reason);
}

void FWowPacketHandler::HandleQuestFailed(FPacketReader& R)
{
    if (R.Remaining() != 8) return;
    const uint32 QuestId = R.ReadU32();
    const uint32 Reason = R.ReadU32();
    if (!QuestId) return;
    if (QuestId == GossipMenu.PendingQuestId) GossipMenu.ClearQuestSelection();
    OnQuestFailed.Broadcast(QuestId, Reason);
}

void FWowPacketHandler::HandleQuestLogFull(FPacketReader& R)
{
    if (!R.Remaining()) OnQuestLogFull.Broadcast();
}

void FWowPacketHandler::HandleQuestTimerFailed(FPacketReader& R)
{
    if (R.Remaining() != 4) return;
    const uint32 QuestId = R.ReadU32();
    auto* Quest = QuestLog.FindByPredicate([QuestId](const auto& Entry) { return Entry.QuestId == QuestId; });
    if (!Quest || (Quest->State & 2)) return;

    Quest->bTimerExpired = true;
    Quest->State = 2;
    OnQuestTimerFailed.Broadcast(QuestId);
    OnQuestLogChanged.Broadcast();
}
