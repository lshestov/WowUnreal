#include "WowEventSystem.h"

namespace
{
// Wrath searches its last 60 recorded player messages in arrival order.
// Some types occupy a history slot but cannot be used for a spam report.
constexpr int32 HistoryLimit = 60;

int32 ComplaintPriority(uint8 Type, uint32 ChannelId)
{
    switch (Type)
    {
        case 7: case 47: return 0;       // Whisper, Battle.net
        case 17: return ChannelId ? 1 : 2;
        case 45: return 3;               // Battleground leader
        case 44: return 4;               // Battleground
        case 39: return 5;               // Raid leader
        case 40: return 6;               // Raid warning
        case 3: return 7;                // Raid
        case 51: return 8;               // Party leader
        case 2: return 9;                // Party
        case 6: return 10;               // Yell
        case 1: return 11;               // Say
        case 10: return 12;              // Emote
        case 23: return 13;              // AFK
        case 24: return 14;              // DND
        default: return MAX_int32;
    }
}

bool StoresChatRecord(uint8 Type)
{
    if (ComplaintPriority(Type, 0) != MAX_int32) return true;
    // Guild, officer, outgoing whispers, text emotes and Battle.net conversations.
    return Type == 4 || Type == 5 || Type == 9 || Type == 11 || (Type >= 53 && Type <= 55);
}
}

uint32 FWowEventSystem::RecordChat(uint8 Type, uint64 SenderGuid, uint32 SenderContext, uint32 ChannelId,
    const FString& SenderName, const FString& Message, const FString& Channel, uint64 LocalGuid)
{
    const uint32 LineId = ++NextChatLineId;
    if (!StoresChatRecord(Type)) return LineId;
    if (ChatRecords.Num() == HistoryLimit) ChatRecords.RemoveAt(0, 1, EAllowShrinking::No);
    auto& Record = ChatRecords.AddDefaulted_GetRef();
    Record.LineId = LineId;
    Record.SenderGuid = SenderGuid;
    Record.SenderContext = SenderContext;
    Record.ChannelId = ChannelId;
    Record.Type = Type;
    Record.SenderName = SenderName;
    Record.Message = Message;
    Record.ReceivedAt = FPlatformTime::Seconds();
    Record.Description = FString::Printf(
        TEXT("Type: [%u], Channel: [%s], Player Name: [%s], Sender GUID: [%016llX], Active player: [%016llX], Text: [%s]"),
        uint32(Type), *Channel, *SenderName, SenderGuid, LocalGuid, *Message);
    return LineId;
}

const FWowChatRecord* FWowEventSystem::FindChatRecord(uint32 LineId, const FString& Name, const FString& Text) const
{
    if (!LineId && Name.IsEmpty()) return nullptr;
    const FWowChatRecord* Best = nullptr;
    int32 BestPriority = MAX_int32;
    for (const auto& Record : ChatRecords)
    {
        if ((LineId && Record.LineId != LineId) ||
            (!Name.IsEmpty() && !Record.SenderName.Equals(Name, ESearchCase::IgnoreCase)) ||
            (!Text.IsEmpty() && !Record.Message.Equals(Text, ESearchCase::IgnoreCase))) continue;
        const int32 Priority = ComplaintPriority(Record.Type, Record.ChannelId);
        if (Priority < BestPriority)
        {
            Best = &Record;
            BestPriority = Priority;
        }
    }
    return Best;
}

void FWowEventSystem::RestoreChatHistory(FWowEventSystem& Previous)
{
    NextChatLineId = Previous.NextChatLineId;
    ChatRecords = MoveTemp(Previous.ChatRecords);
}
