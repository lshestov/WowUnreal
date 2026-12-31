#pragma once

#include "WowPacketHandler.h"

namespace WowQuestMenuUi
{
inline bool IsComplete(const FWowPacketHandler& Handler, uint32 QuestId)
{
    const auto* Entry = Handler.QuestLog.FindByPredicate([QuestId](const FWowQuestLogEntry& Row) { return Row.QuestId == QuestId; });
    if (!Entry || (Entry->State & 2) || Entry->bTimerExpired) return false;
    if (Entry->State & 1) return true;

    // 12340 treats a held quest with no objectives as ready, without waiting for a completion bit.
    const auto* Quest = Handler.QuestTemplates.Find(QuestId);
    if (!Quest || (Quest->Flags & 6) || Quest->ObjectiveFactionId[0] || Quest->ObjectiveFactionId[1] ||
        Quest->RequiredPlayerKills || Quest->Money < 0) return false;
    for (uint32 Objective : Quest->CreatureId)
        if (Objective) return false;
    for (int32 Index = 0; Index < UE_ARRAY_COUNT(Quest->ItemId); ++Index)
        if (Quest->ItemId[Index] && (Quest->ItemId[Index] != Quest->SourceItemId || Quest->ItemCount[Index] > 1)) return false;
    return true;
}
}
