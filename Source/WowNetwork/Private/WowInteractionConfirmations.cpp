#include "WowConnectionManager.h"

void FWowPacketHandler::HandleQuestConfirmAccept(FPacketReader& R)
{
    if (!R.CanRead(13)) return;
    FQuestAcceptConfirmation Offer;
    Offer.QuestId = R.ReadU32();
    Offer.Title = R.ReadCString();
    if (!Offer.QuestId || Offer.Title.IsEmpty() || R.Remaining() != sizeof(uint64)) return;
    Offer.PlayerGuid = R.ReadU64();
    if (!Offer.PlayerGuid || Offer.PlayerGuid == EntityManager.LocalPlayerGuid) return;

    Offer.Revision = QuestAcceptConfirmation.Revision + 1;
    QuestAcceptConfirmation = MoveTemp(Offer);
    if (!PlayerNameCache.Contains(QuestAcceptConfirmation.PlayerGuid))
    {
        TArray<uint8> Query;
        Query.Append(reinterpret_cast<const uint8*>(&QuestAcceptConfirmation.PlayerGuid), sizeof(uint64));
        OnSendPacket.ExecuteIfBound(WowOpcode::CMSG_NAME_QUERY, Query);
    }
}

bool FWowPacketHandler::ConfirmAcceptQuest()
{
    if (!QuestAcceptConfirmation.QuestId || !OnSendPacket.IsBound()) return false;

    TArray<uint8> Data;
    Data.Append(reinterpret_cast<const uint8*>(&QuestAcceptConfirmation.QuestId), sizeof(uint32));
    DeclineQuestConfirmation();
    OnSendPacket.Execute(WowOpcode::CMSG_QUEST_CONFIRM_ACCEPT, Data);
    return true;
}

void FWowPacketHandler::DeclineQuestConfirmation()
{
    if (!QuestAcceptConfirmation.QuestId) return;

    const uint32 Revision = QuestAcceptConfirmation.Revision + 1;
    QuestAcceptConfirmation = {};
    QuestAcceptConfirmation.Revision = Revision;
}

void FWowPacketHandler::HandleInstanceLockWarning(FPacketReader& R)
{
    if (R.Remaining() != 9) return;
    const uint32 DurationMs = R.ReadU32();
    const uint32 CompletedEncountersMask = R.ReadU32();
    const uint8 Extending = R.ReadU8();
    if (!DurationMs || Extending > 1) return;

    InstanceLockWarning.Deadline = FPlatformTime::Seconds() + DurationMs / 1000.0;
    InstanceLockWarning.CompletedEncountersMask = CompletedEncountersMask;
    InstanceLockWarning.Extending = Extending == 1;
    ++InstanceLockWarning.Revision;
}

bool FWowPacketHandler::RespondInstanceLock(bool bAccept)
{
    if (!InstanceLockWarning.Deadline || !OnSendPacket.IsBound()) return false;

    const bool bInTime = FPlatformTime::Seconds() < InstanceLockWarning.Deadline;
    ClearInstanceLockWarning();
    if (!bInTime) return false;

    OnSendPacket.Execute(WowOpcode::CMSG_INSTANCE_LOCK_RESPONSE, {uint8(bAccept)});
    return true;
}

void FWowPacketHandler::ClearInstanceLockWarning()
{
    if (!InstanceLockWarning.Deadline) return;

    const uint32 Revision = InstanceLockWarning.Revision + 1;
    InstanceLockWarning = {};
    InstanceLockWarning.Revision = Revision;
}

bool UWowConnectionManager::ConfirmAcceptQuest()
{
    return State == EWowSessionState::WorldInGame && PacketHandler.ConfirmAcceptQuest();
}

void UWowConnectionManager::DeclineQuestConfirmation()
{
    PacketHandler.DeclineQuestConfirmation();
}

bool UWowConnectionManager::RespondInstanceLock(bool bAccept)
{
    return State == EWowSessionState::WorldInGame && PacketHandler.RespondInstanceLock(bAccept);
}
