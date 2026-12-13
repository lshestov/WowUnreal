#include "LuaApiRegistry.h"
#include "Formats/Dbc/DbcStore.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"
#include "WowLuaVM.h"

#if __has_include("lua.h")
extern "C" {
#include "lauxlib.h"
#include "lua.h"
}

namespace
{
void RegisterWorldConfirmationFunction(lua_State* L, const char* Name, lua_CFunction Function)
{
    lua_pushcfunction(L, Function);
    lua_setglobal(L, Name);
}

const FWowPacketHandler* ConfirmationPackets(const FWowLuaContext* Context)
{
    return Context && Context->ConnectionManager ? &Context->ConnectionManager->PacketHandler : nullptr;
}

bool MatchesInstance(const FLfgUiDbc::FEncounter& Encounter, const FWowPacketHandler& Packets)
{
    return Encounter.Map == Packets.CurrentMapId && Encounter.Difficulty == Packets.InstanceDifficulty;
}

bool IsBossDefeated(const FLfgUiDbc::FEncounter& Encounter, uint32 Mask)
{
    return Encounter.Index < 32 && (Mask & (1u << Encounter.Index)) != 0;
}

double LockTimeRemaining(const FWowPacketHandler* Packets)
{
    return Packets ? FMath::Max(0.0, Packets->InstanceLockWarning.Deadline - FPlatformTime::Seconds()) : 0.0;
}

FString QuestSharerName(const FWowPacketHandler& Packets, uint64 Guid)
{
    if (const auto* Name = Packets.PlayerNameCache.Find(Guid); Name && !Name->IsEmpty()) return *Name;
    if (const auto* Member = Packets.GroupInfo.FindMember(Guid)) return Member->Name;
    return {};
}

// A newer offer can arrive between painting the dialog and handling its click.
bool IsDisplayedQuest(const FWowLuaContext* Context)
{
    const auto* Packets = ConfirmationPackets(Context);
    return Packets && Context->WorldConfirmationUi.bQuestShown &&
        Context->WorldConfirmationUi.QuestRevision == Packets->QuestAcceptConfirmation.Revision;
}

bool CanShowConfirmationPopup(lua_State* L, const char* Which)
{
    lua_getglobal(L, "WowUnreal_CanShowConfirmationPopup");
    if (!lua_isfunction(L, -1))
    {
        lua_pop(L, 1);
        return false;
    }
    lua_pushstring(L, Which);
    if (lua_pcall(L, 1, 1, 0) != 0)
    {
        UE_LOG(LogWowLuaFrame, Warning, TEXT("Confirmation popup availability: %s"), UTF8_TO_TCHAR(lua_tostring(L, -1)));
        lua_pop(L, 1);
        return false;
    }
    const bool bCanShow = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    return bCanShow;
}

void HideQuestConfirmation(lua_State* L)
{
    for (const char* Which : {"QUEST_ACCEPT", "QUEST_ACCEPT_LOG_FULL"})
    {
        lua_getglobal(L, "StaticPopup_Hide");
        if (!lua_isfunction(L, -1))
        {
            lua_pop(L, 1);
            return;
        }
        lua_pushstring(L, Which);
        if (lua_pcall(L, 1, 0, 0) != 0)
        {
            UE_LOG(LogWowLuaFrame, Warning, TEXT("Quest confirmation popup: %s"), UTF8_TO_TCHAR(lua_tostring(L, -1)));
            lua_pop(L, 1);
        }
    }
}
}

void WowLuaApi::RegisterWorldConfirmationApi(lua_State* L)
{
    RegisterWorldConfirmationFunction(L, "ConfirmAcceptQuest", [](lua_State* S) -> int {
        auto* Context = GetContext(S);
        if (IsDisplayedQuest(Context)) Context->ConnectionManager->ConfirmAcceptQuest();
        return 0;
    });
    RegisterWorldConfirmationFunction(L, "DeclineQuestConfirmation", [](lua_State* S) -> int {
        auto* Context = GetContext(S);
        if (IsDisplayedQuest(Context)) Context->ConnectionManager->DeclineQuestConfirmation();
        return 0;
    });
    RegisterWorldConfirmationFunction(L, "GetInstanceLockTimeRemaining", [](lua_State* S) -> int {
        const auto* Packets = ConfirmationPackets(GetContext(S));
        const double Remaining = LockTimeRemaining(Packets);
        int32 Total = 0;
        int32 Defeated = 0;
        if (Packets)
        {
            const uint32 Mask = Remaining > 0 ? Packets->InstanceLockWarning.CompletedEncountersMask : 0;
            for (const auto& Encounter : FDbcStore::Get().LfgUi().Encounters())
            {
                if (!MatchesInstance(Encounter, *Packets)) continue;
                ++Total;
                Defeated += IsBossDefeated(Encounter, Mask);
            }
        }
        lua_pushnumber(S, Remaining);
        lua_pushboolean(S, Remaining > 0 && Packets->InstanceLockWarning.Extending);
        lua_pushinteger(S, Total);
        lua_pushinteger(S, Defeated);
        return 4;
    });
    RegisterWorldConfirmationFunction(L, "GetInstanceLockTimeRemainingEncounter", [](lua_State* S) -> int {
        const auto* Packets = ConfirmationPackets(GetContext(S));
        lua_Integer Index = luaL_checkinteger(S, 1);
        if (Index > 0 && LockTimeRemaining(Packets) > 0)
        {
            for (const auto& Encounter : FDbcStore::Get().LfgUi().Encounters())
            {
                if (!MatchesInstance(Encounter, *Packets) || --Index != 0) continue;
                lua_pushstring(S, TCHAR_TO_UTF8(*Encounter.Name));
                const auto* Icon = FDbcStore::Get().SpellIcons().GetById(Encounter.Icon);
                if (Icon && !Icon->TexturePath.IsEmpty()) lua_pushstring(S, TCHAR_TO_UTF8(*Icon->TexturePath));
                else lua_pushnil(S);
                lua_pushboolean(S, IsBossDefeated(Encounter, Packets->InstanceLockWarning.CompletedEncountersMask));
                return 3;
            }
        }
        return 0;
    });
    RegisterWorldConfirmationFunction(L, "RespondInstanceLock", [](lua_State* S) -> int {
        auto* Context = GetContext(S);
        const bool bAccept = lua_toboolean(S, 1) != 0 && (!lua_isnumber(S, 1) || lua_tonumber(S, 1) != 0);
        const auto* Packets = ConfirmationPackets(Context);
        if (Packets && Context->WorldConfirmationUi.bLockShown &&
            Context->WorldConfirmationUi.LockRevision == Packets->InstanceLockWarning.Revision)
            Context->ConnectionManager->RespondInstanceLock(bAccept);
        return 0;
    });
}

void WowLuaApi::InstallQuestConfirmationDialog(FWowLuaVM& Lua)
{
    Lua.ExecuteString(TEXT(R"LUA(
        if not StaticPopupDialogs then return end
        for _, name in ipairs({"QUEST_ACCEPT", "QUEST_ACCEPT_LOG_FULL"}) do
            local dialog = StaticPopupDialogs[name]
            if dialog then
                dialog.OnCancel = function(self, data, reason)
                    if self and (reason == "clicked" or reason == "override") then DeclineQuestConfirmation() end
                end
            end
        end
        local raidLock = StaticPopupDialogs.INSTANCE_LOCK
        if raidLock and raidLock.OnCancel then
            local originalCancel = raidLock.OnCancel
            raidLock.OnCancel = function(self, data, reason)
                if self and (reason == "clicked" or reason == "timeout") then
                    return originalCancel(self, data, reason)
                end
            end
        end

        function WowUnreal_CanShowConfirmationPopup(which)
            local dialog = StaticPopupDialogs[which]
            if not dialog or (UnitIsDeadOrGhost("player") and not dialog.whileDead)
                or (InCinematic() and not dialog.interruptCinematic) then return false end
            if StaticPopup_FindVisible(which) then return true end
            for i = 1, STATICPOPUP_NUMDIALOGS do
                local frame = _G["StaticPopup" .. i]
                if frame and not frame:IsShown() then return true end
            end
            return false
        end
    )LUA"), TEXT("=quest_confirmation_dialog"));
}

void WowLuaApi::UpdateWorldConfirmations(lua_State* L)
{
    auto* Context = GetContext(L);
    const auto* Packets = ConfirmationPackets(Context);
    if (!Packets || !Context->EventSystem) return;
    auto& View = Context->WorldConfirmationUi;
    const auto& Quest = Packets->QuestAcceptConfirmation;
    if (View.QuestRevision != Quest.Revision)
    {
        View.QuestRevision = Quest.Revision;
        View.QuestNameDeadline = 0;
        const bool bWasShown = View.bQuestShown;
        View.bQuestShown = false;
        if (bWasShown) HideQuestConfirmation(L);
    }
    if (Quest.QuestId && !View.bQuestShown && CanShowConfirmationPopup(L, "QUEST_ACCEPT"))
    {
        FString Sharer = QuestSharerName(*Packets, Quest.PlayerGuid);
        if (Sharer.IsEmpty())
        {
            const double Now = FPlatformTime::Seconds();
            if (View.QuestNameDeadline == 0) View.QuestNameDeadline = Now + 1.0;
            if (Now >= View.QuestNameDeadline) Sharer = Context->EventSystem->ResolveText(TEXT("UNKNOWN"));
        }
        if (!Sharer.IsEmpty())
        {
            View.bQuestShown = true;
            Context->EventSystem->FireEvent(TEXT("QUEST_ACCEPT_CONFIRM"), {Sharer, Quest.Title});
        }
    }

    const bool bLockActive = LockTimeRemaining(Packets) > 0;
    if (!bLockActive)
    {
        View.LockRevision = Packets->InstanceLockWarning.Revision;
        if (View.bLockShown)
        {
            View.bLockShown = false;
            Context->EventSystem->FireEvent(TEXT("INSTANCE_LOCK_STOP"));
        }
    }
    else if ((!View.bLockShown || View.LockRevision != Packets->InstanceLockWarning.Revision) &&
        CanShowConfirmationPopup(L, "INSTANCE_LOCK"))
    {
        View.LockRevision = Packets->InstanceLockWarning.Revision;
        View.bLockShown = true;
        Context->EventSystem->FireEvent(TEXT("INSTANCE_LOCK_START"));
    }
}
#else
void WowLuaApi::RegisterWorldConfirmationApi(lua_State*) {}
void WowLuaApi::InstallQuestConfirmationDialog(FWowLuaVM&) {}
void WowLuaApi::UpdateWorldConfirmations(lua_State*) {}
#endif
