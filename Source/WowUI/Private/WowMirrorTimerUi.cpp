#include "WowMirrorTimerUi.h"
#include "Formats/Dbc/DbcStore.h"
#include "LuaApi/LuaApiRegistry.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"
#include "WowLuaVM.h"

#if __has_include("lua.h")
extern "C" {
#include "lua.h"
#include "lauxlib.h"
}

namespace
{
constexpr const char* TimerTokens[] = {"EXHAUSTION", "BREATH", "FEIGNDEATH"};
constexpr const char* TimerLabelKeys[] = {"EXHAUSTION_LABEL", "BREATH_LABEL", "FEIGNDEATH_LABEL"};
static_assert(UE_ARRAY_COUNT(TimerTokens) == FWowMirrorTimer::SlotCount);
static_assert(UE_ARRAY_COUNT(TimerLabelKeys) == FWowMirrorTimer::SlotCount);

const FWowMirrorTimer* GetTimer(lua_State* L, uint32 Slot)
{
    const auto* Context = WowLuaApi::GetContext(L);
    return Context && Context->ConnectionManager ? Context->ConnectionManager->PacketHandler.GetMirrorTimer(Slot) : nullptr;
}

int PushTimerInfo(lua_State* L, uint32 Slot, const FWowMirrorTimer* Timer)
{
    lua_pushstring(L, Timer ? TimerTokens[Slot] : "UNKNOWN");
    lua_pushnumber(L, Timer ? Timer->ValueMilliseconds : 0.0);
    lua_pushnumber(L, Timer ? Timer->MaximumMilliseconds : 0);
    lua_pushnumber(L, Timer ? Timer->Scale : 0);
    lua_pushnumber(L, Timer && Timer->bPaused ? 1 : 0);

    if (Timer && Timer->SpellId)
    {
        if (const auto* Spell = FDbcStore::Get().Spells().GetById(Timer->SpellId); Spell && !Spell->SpellName.IsEmpty())
        {
            lua_pushstring(L, TCHAR_TO_UTF8(*Spell->SpellName));
            return 6;
        }
    }
    lua_getglobal(L, Timer ? TimerLabelKeys[Slot] : "UNKNOWN_LABEL");
    if (!lua_isstring(L, -1))
    {
        lua_pop(L, 1);
        lua_pushstring(L, Timer ? TimerTokens[Slot] : "");
    }
    return 6;
}

int GetMirrorTimerInfo(lua_State* L)
{
    const double Index = luaL_checknumber(L, 1);
    if (!(Index >= 1.0 && Index < FWowMirrorTimer::SlotCount + 1.0))
        return luaL_argerror(L, 1, "invalid mirror timer index");

    const uint32 Slot = static_cast<uint32>(Index) - 1;
    return PushTimerInfo(L, Slot, GetTimer(L, Slot));
}

int GetMirrorTimerProgress(lua_State* L)
{
    const char* Token = luaL_checkstring(L, 1);
    for (uint32 Slot = 0; Slot < FWowMirrorTimer::SlotCount; ++Slot)
    {
        if (FCStringAnsi::Stricmp(Token, TimerTokens[Slot]) != 0) continue;
        const auto* Timer = GetTimer(L, Slot);
        lua_pushnumber(L, Timer ? Timer->ProgressAt(FPlatformTime::Seconds()) : 0.0);
        return 1;
    }
    return luaL_argerror(L, 1, "invalid mirror timer name");
}
}
#endif

void WowMirrorTimerUi::RegisterApi(lua_State* L)
{
#if __has_include("lua.h")
    lua_register(L, "GetMirrorTimerInfo", GetMirrorTimerInfo);
    lua_register(L, "GetMirrorTimerProgress", GetMirrorTimerProgress);
#endif
}

void WowMirrorTimerUi::FixFrameHandlers(FWowLuaVM& LuaVM)
{
    // 12340 FrameXML compares the pause event's timer name to zero.
    // Its world-entry loop can also hide an active bar at the next inactive slot.
    LuaVM.ExecuteString(TEXT(R"lua(
        local original = MirrorTimerFrame_OnEvent
        if not original then return end
        function MirrorTimerFrame_OnEvent(self, event, timer, paused, ...)
            if event == "MIRROR_TIMER_PAUSE" then
                if self:IsShown() and self.timer == timer then
                    self.paused = paused > 0 and 1 or nil
                    if self.paused then
                        self.value = GetMirrorTimerProgress(timer) / 1000
                        _G[self:GetName().."StatusBar"]:SetValue(self.value)
                    end
                end
                return
            end
            if event == "PLAYER_ENTERING_WORLD" then
                if self == MirrorTimer1 then
                    for index = 1, MIRRORTIMER_NUMTIMERS do
                        local frame = _G["MirrorTimer"..index]
                        frame:Hide()
                        frame.timer = nil
                    end
                    for index = 1, MIRRORTIMER_NUMTIMERS do
                        local name, _, maximum, scale, isPaused, label = GetMirrorTimerInfo(index)
                        if name ~= "UNKNOWN" then
                            MirrorTimer_Show(name, GetMirrorTimerProgress(name), maximum, scale, isPaused, label)
                        end
                    end
                end
                return
            end
            return original(self, event, timer, paused, ...)
        end
    )lua"), TEXT("=MirrorTimerFrameHandlers"));
}

void WowMirrorTimerUi::Dispatch(FWowEventSystem& Events, const FWowPacketHandler& Handler, EWowMirrorTimerEvent Event, uint32 Slot)
{
#if __has_include("lua.h")
    switch (Event)
    {
    case EWowMirrorTimerEvent::Start:
        Events.FireEventTyped(TEXT("MIRROR_TIMER_START"), [&](lua_State* L)
        {
            return PushTimerInfo(L, Slot, Handler.GetMirrorTimer(Slot));
        });
        break;
    case EWowMirrorTimerEvent::Pause:
        if (const auto* Timer = Handler.GetMirrorTimer(Slot))
            Events.FireEventStringNumber(TEXT("MIRROR_TIMER_PAUSE"), ANSI_TO_TCHAR(TimerTokens[Slot]), Timer->bPaused ? 1.0 : 0.0);
        break;
    case EWowMirrorTimerEvent::Stop:
        Events.FireEvent(TEXT("MIRROR_TIMER_STOP"), {ANSI_TO_TCHAR(TimerTokens[Slot])});
        break;
    }
#endif
}
