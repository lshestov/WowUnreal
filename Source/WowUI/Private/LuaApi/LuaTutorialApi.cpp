#include "LuaApiRegistry.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"

#if __has_include("lua.h")
extern "C" {
#include "lua.h"
#include "lauxlib.h"
}

namespace
{
constexpr int32 TutorialCount = 60;
constexpr char HistoryKey[] = "completedTutorials";

bool IsValidTutorial(int32 TutorialId)
{
    return TutorialId >= 1 && TutorialId <= TutorialCount;
}

int32 GetTutorialArgument(lua_State* L)
{
    const double Value = luaL_checknumber(L, 1);
    if (!(Value >= 1 && Value <= TutorialCount)) return 0;
    const int32 TutorialId = static_cast<int32>(Value);
    return TutorialId == Value ? TutorialId : 0;
}

bool TutorialsEnabled(lua_State* L)
{
    lua_getglobal(L, "GetCVarBool");
    lua_pushliteral(L, "showTutorials");
    const bool bEnabled = lua_pcall(L, 1, 1, 0) == 0 && lua_toboolean(L, -1);
    lua_pop(L, 1);
    return bEnabled;
}

bool PushHistory(lua_State* L, bool bCreate)
{
    lua_getglobal(L, "IdleWowUIState");
    if (!lua_istable(L, -1) && bCreate)
    {
        lua_pop(L, 1);
        lua_newtable(L);
        lua_pushvalue(L, -1);
        lua_setglobal(L, "IdleWowUIState");
    }
    if (!lua_istable(L, -1))
    {
        lua_pop(L, 1);
        return false;
    }

    lua_getfield(L, -1, HistoryKey);
    if (!lua_istable(L, -1) && bCreate)
    {
        lua_pop(L, 1);
        lua_newtable(L);
        lua_pushvalue(L, -1);
        lua_setfield(L, -3, HistoryKey);
    }
    lua_remove(L, -2);
    if (lua_istable(L, -1)) return true;
    lua_pop(L, 1);
    return false;
}

void RememberCompletion(lua_State* L, int32 TutorialId)
{
    if (!PushHistory(L, true)) return;
    const int32 Count = FMath::Min<int32>(lua_objlen(L, -1), TutorialCount);
    for (int32 Index = 1; Index <= Count; ++Index)
    {
        lua_rawgeti(L, -1, Index);
        const int32 Value = lua_tointeger(L, -1);
        lua_pop(L, 1);
        if (Value == TutorialId)
        {
            lua_pop(L, 1);
            return;
        }
    }
    if (Count < TutorialCount)
    {
        lua_pushinteger(L, TutorialId);
        lua_rawseti(L, -2, Count + 1);
    }
    lua_pop(L, 1);
}

int NavigateHistory(lua_State* L, bool bForward)
{
    const int32 TutorialId = GetTutorialArgument(L);
    const auto* Context = WowLuaApi::GetContext(L);
    const auto* Connection = Context ? Context->ConnectionManager : nullptr;
    if (!TutorialId || !Connection || !PushHistory(L, false)) return 0;

    const int32 Count = FMath::Min<int32>(lua_objlen(L, -1), TutorialCount);
    bool bFound = false;
    for (int32 Step = 0; Step < Count; ++Step)
    {
        lua_rawgeti(L, -1, bForward ? 1 + Step : Count - Step);
        const int32 Value = lua_tointeger(L, -1);
        lua_pop(L, 1);
        if (bFound && IsValidTutorial(Value) && Connection->PacketHandler.IsTutorialFlagged(Value - 1))
        {
            lua_pop(L, 1);
            lua_pushinteger(L, Value);
            return 1;
        }
        bFound |= Value == TutorialId;
    }
    lua_pop(L, 1);
    return 0;
}

void FlagTutorial(lua_State* L, FWowLuaContext& Context, int32 TutorialId)
{
    if (Context.ConnectionManager && Context.ConnectionManager->SendTutorialFlag(TutorialId - 1))
    {
        Context.TutorialsShown |= uint64(1) << (TutorialId - 1);
        RememberCompletion(L, TutorialId);
    }
}
}

void WowLuaApi::TriggerTutorial(lua_State* L, int32 TutorialId)
{
    if (!L || !IsValidTutorial(TutorialId)) return;
    auto* Context = GetContext(L);
    const auto* Connection = Context ? Context->ConnectionManager : nullptr;
    if (!Connection || !Context->EventSystem || !Connection->PacketHandler.HasTutorialFlags()) return;

    const uint64 Bit = uint64(1) << (TutorialId - 1);
    if ((Context->TutorialsShown & Bit) || Connection->PacketHandler.IsTutorialFlagged(TutorialId - 1)) return;

    if (TutorialsEnabled(L))
    {
        // FrameXML flags a tutorial when its page actually opens, even if it was queued earlier.
        Context->TutorialsShown |= Bit;
        Context->EventSystem->FireEventNumbers(TEXT("TUTORIAL_TRIGGER"), {static_cast<double>(TutorialId)});
    }
    else
    {
        FlagTutorial(L, *Context, TutorialId);
    }
}

void WowLuaApi::RegisterTutorialApi(lua_State* L)
{
    lua_register(L, "TriggerTutorial", [](lua_State* S) -> int {
        TriggerTutorial(S, GetTutorialArgument(S));
        return 0;
    });
    lua_register(L, "FlagTutorial", [](lua_State* S) -> int {
        const int32 TutorialId = GetTutorialArgument(S);
        if (auto* Context = GetContext(S); Context && TutorialId) FlagTutorial(S, *Context, TutorialId);
        return 0;
    });
    lua_register(L, "IsTutorialFlagged", [](lua_State* S) -> int {
        const int32 TutorialId = GetTutorialArgument(S);
        const auto* Context = GetContext(S);
        const auto* Connection = Context ? Context->ConnectionManager : nullptr;
        if (TutorialId && Connection && Connection->PacketHandler.IsTutorialFlagged(TutorialId - 1))
            lua_pushinteger(S, 1);
        else
            lua_pushnil(S);
        return 1;
    });
    lua_register(L, "CanResetTutorials", [](lua_State* S) -> int {
        const auto* Context = GetContext(S);
        if (Context && (Context->TutorialsShown || (Context->ConnectionManager &&
            Context->ConnectionManager->PacketHandler.HasAnyTutorialFlag())))
            lua_pushinteger(S, 1);
        else
            lua_pushnil(S);
        return 1;
    });
    lua_register(L, "ClearTutorials", [](lua_State* S) -> int {
        if (auto* Context = GetContext(S); Context && Context->ConnectionManager)
            Context->ConnectionManager->SendTutorialClear();
        return 0;
    });
    lua_register(L, "ResetTutorials", [](lua_State* S) -> int {
        auto* Context = GetContext(S);
        if (Context && Context->ConnectionManager && Context->ConnectionManager->SendTutorialReset())
        {
            Context->TutorialsShown = 0;
            lua_getglobal(S, "IdleWowUIState");
            if (lua_istable(S, -1))
            {
                lua_pushnil(S);
                lua_setfield(S, -2, HistoryKey);
            }
            lua_pop(S, 1);
        }
        return 0;
    });
    lua_register(L, "GetNextCompleatedTutorial", [](lua_State* S) -> int { return NavigateHistory(S, true); });
    lua_register(L, "GetPrevCompleatedTutorial", [](lua_State* S) -> int { return NavigateHistory(S, false); });
    lua_register(L, "GetTutorialsEnabled", [](lua_State* S) -> int {
        lua_pushboolean(S, TutorialsEnabled(S));
        return 1;
    });
    lua_register(L, "SetTutorialsEnabled", [](lua_State* S) -> int {
        const bool bEnabled = lua_isnumber(S, 1) ? lua_tonumber(S, 1) != 0 : lua_toboolean(S, 1) != 0;
        lua_getglobal(S, "SetCVar");
        lua_pushliteral(S, "showTutorials");
        lua_pushboolean(S, bEnabled);
        lua_call(S, 2, 0);
        return 0;
    });
}
#else
void WowLuaApi::RegisterTutorialApi(lua_State*) {}
void WowLuaApi::TriggerTutorial(lua_State*, int32) {}
#endif
