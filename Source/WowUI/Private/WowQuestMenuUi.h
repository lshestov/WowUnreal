#pragma once

#include "WowEntity.h"

namespace WowQuestMenuUi
{
inline const char* OptionType(uint8 Icon)
{
    static constexpr const char* Types[] = {
        "gossip", "vendor", "taxi", "trainer", "healer", "binder", "banker", "petition", "tabard", "battlemaster",
        "auctioneer", "gossip", "gossip", "gossip", nullptr, nullptr, "gossip", "gossip", "gossip", "gossip", "gossip", nullptr
    };
    return Icon < UE_ARRAY_COUNT(Types) ? Types[Icon] : nullptr;
}

inline FString OptionIconPath(uint8 Icon)
{
    // The local Wrath archives have no AuctioneerGossipIcon or reserved icons.
    const char* Type = Icon <= 9 ? OptionType(Icon) : "gossip";
    return FString::Printf(TEXT("Interface\\GossipFrame\\%sGossipIcon"), ANSI_TO_TCHAR(Type));
}

inline int32 GreenRange(int32 PlayerLevel)
{
    constexpr int32 Ranges[] = {4,4,5,5,6,6,7,7,8,8,8,8,8,8,8,8,8,8,8,8};
    return PlayerLevel > 0 ? Ranges[FMath::Min(PlayerLevel / 5, int32(UE_ARRAY_COUNT(Ranges)) - 1)] : 0;
}

inline bool IsTrivial(int32 QuestLevel, int32 PlayerLevel)
{
    return PlayerLevel > 0 && QuestLevel != -1 && QuestLevel < PlayerLevel - GreenRange(PlayerLevel);
}

inline bool IsDaily(const FWowGossipQuest& Quest)
{
    return (Quest.Flags & 0x1000u) != 0;
}

inline float IconIntensity(bool bTrivial, bool bActiveQuestListRow)
{
    return bTrivial ? (bActiveQuestListRow ? .75f : .5f) : 1.f;
}

inline constexpr const TCHAR* AvailableIcons[] = {
    TEXT("Interface\\GossipFrame\\AvailableQuestIcon"),
    TEXT("Interface\\GossipFrame\\DailyQuestIcon"),
    TEXT("Interface\\GossipFrame\\DailyActiveQuestIcon")
};

inline int32 AvailableIconIndex(const FWowGossipQuest& Quest)
{
    if (IsDaily(Quest)) return 1;
    return Quest.bRepeatable ? 2 : 0;
}
}
