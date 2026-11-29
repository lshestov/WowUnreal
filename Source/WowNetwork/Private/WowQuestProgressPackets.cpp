#include "WowPacketHandler.h"
#include "WowOpcodes.h"

void FWowPacketHandler::RegisterQuestProgressHandlers()
{
    Handlers.Add(WowOpcode::SMSG_QUERY_QUESTS_COMPLETED_RESPONSE, &FWowPacketHandler::HandleCompletedQuests);
    Handlers.Add(WowOpcode::SMSG_QUESTGIVER_QUEST_INVALID, &FWowPacketHandler::HandleQuestInvalid);
    Handlers.Add(WowOpcode::SMSG_QUESTGIVER_QUEST_FAILED, &FWowPacketHandler::HandleQuestFailed);
    Handlers.Add(WowOpcode::SMSG_QUESTLOG_FULL, &FWowPacketHandler::HandleQuestLogFull);
    Handlers.Add(WowOpcode::SMSG_QUESTUPDATE_FAILEDTIMER, &FWowPacketHandler::HandleQuestTimerFailed);
}

void FWowPacketHandler::QueryCompletedQuests()
{
    OnSendPacket.ExecuteIfBound(WowOpcode::CMSG_QUERY_QUESTS_COMPLETED, {});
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
    if (R.Remaining() == 4) OnQuestInvalid.Broadcast(R.ReadU32());
}

void FWowPacketHandler::HandleQuestFailed(FPacketReader& R)
{
    if (R.Remaining() != 8) return;
    const uint32 QuestId = R.ReadU32();
    const uint32 Reason = R.ReadU32();
    if (QuestId) OnQuestFailed.Broadcast(QuestId, Reason);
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
