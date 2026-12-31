#pragma once

#include "WowConnectionManager.h"
#include "WowEventSystem.h"

namespace WowQuestDialogActions
{
inline bool IsPvPRealm(const UWowConnectionManager* Connection)
{
    if (!Connection) return false;
    const auto Realms = Connection->GetCachedRealms();
    const auto* Realm = Realms.FindByPredicate([Connection](const auto& Entry)
    {
        return Entry.Name == Connection->GetRealmName();
    });
    return Realm && (Realm->Type == 1 || Realm->Type == 8);
}

inline bool FlagsPvP(const FWowQuestDetails& Quest, bool bPvPRealm)
{
    return !bPvPRealm && (Quest.Flags & 0x2000u) != 0;
}

inline bool AutoAccepts(const FWowQuestDetails& Quest)
{
    return (Quest.Flags & 0x80000u) != 0;
}

inline bool CanReturnToSourceMenu(const FWowQuestDetails& Quest, const FWowGossipMenu& Menu,
    uint64 MenuRevision, uint64 LocalPlayerGuid)
{
    return MenuRevision && Menu.Revision == MenuRevision && Menu.Guid == Quest.QuestGiverGuid &&
        Quest.QuestId && Menu.PendingQuestId == Quest.QuestId && !Menu.bSelectionSubmitted &&
        !Quest.bAutoAccepted && !Quest.GetSharingPlayer(LocalPlayerGuid);
}

inline bool TryBeginProgressRequest(double Now, double& RetryAt)
{
    if (Now < RetryAt) return false;
    // A repeat may request the same offer. It cannot itself grant or pay for a reward.
    RetryAt = Now + 3.0;
    return true;
}

inline void ReportError(FWowEventSystem* Events, const TCHAR* Key)
{
    if (Events) Events->FireEvent(TEXT("UI_ERROR_MESSAGE"), { Events->ResolveText(Key) });
}
}
