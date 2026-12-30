#include "LuaApiRegistry.h"
#include "WowKeyBindings.h"
#include "WowMacros.h"
#include "WowChatColors.h"
#include "WowEventSystem.h"
#include "WowCombatLogUi.h"
#include "WowMirrorTimerUi.h"

#if __has_include("lua.h")
extern "C" {
#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
}
#define HAS_LUA 1
#else
#define HAS_LUA 0
#endif

static const char* WOW_CONTEXT_KEY = "WowLuaContext";

const char* WowLuaApi::FRAME_METATABLE = "WowFrame";

void WowLuaApi::RegisterAll(lua_State* L)
{
#if HAS_LUA
    if (!L) return;
    RegisterGlobals(L);
    RegisterStubs(L);
    WowChatColors::RegisterLua(L);
    FWowEventSystem::RegisterPlayerLogging(L);
    RegisterItemApi(L);
    RegisterSocketingApi(L);
    RegisterItemTextApi(L);
    RegisterInventoryFailureApi(L);
    RegisterTrainerApi(L);
    RegisterBarberShopApi(L);
    RegisterTradeSkillApi(L);
    RegisterEquipmentSetApi(L);
    RegisterMerchantApi(L);
    RegisterBankApi(L);
    RegisterTaxiApi(L);
    RegisterMailApi(L);
    RegisterAuctionApi(L);
    RegisterCalendarApi(L);
    RegisterTradeApi(L);
    RegisterChannelApi(L);
    RegisterCursorApi(L);
    RegisterSpellApi(L);
    RegisterTotemApi(L);
    RegisterClassApi(L);
    RegisterGlyphApi(L);
    RegisterUnitApi(L);
    RegisterDeathApi(L);
    RegisterGroupApi(L);
    RegisterVehicleApi(L);
    RegisterLootApi(L);
    RegisterPanelApi(L);
    RegisterPetStableApi(L);
    RegisterHunterServiceApi(L);
    RegisterGuildApi(L);
    RegisterGuildBankApi(L);
    RegisterWorldConfirmationApi(L);
    RegisterSocialApi(L);
    RegisterWhoApi(L);
    RegisterThreatApi(L);
    RegisterInspectApi(L);
    RegisterTabardApi(L);
    RegisterPetitionApi(L);
    RegisterPvpApi(L);
    RegisterLfgApi(L);
    RegisterRaidBrowserApi(L);
    RegisterAchievementApi(L);
    RegisterMapApi(L);
    RegisterWorldMapApi(L);
    RegisterReputationApi(L);
    RegisterSettingsApi(L);
    RegisterTutorialApi(L);
    FWowKeyBindings::RegisterApi(L);
    FWowMacros::RegisterApi(L);
    FWowCombatLogUi::RegisterApi(L);
    WowMirrorTimerUi::RegisterApi(L);
    RegisterFrameApi(L);
    RegisterQuestMapApi(L);
    RegisterMinimapApi(L);
#endif
}

void WowLuaApi::SetContext(lua_State* L, FWowLuaContext* Ctx)
{
#if HAS_LUA
    if (!L) return;
    lua_pushlightuserdata(L, Ctx);
    lua_setfield(L, LUA_REGISTRYINDEX, WOW_CONTEXT_KEY);
#endif
}

void WowLuaApi::ClearContext(lua_State* L)
{
#if HAS_LUA
    if (!L) return;
    lua_pushnil(L);
    lua_setfield(L, LUA_REGISTRYINDEX, WOW_CONTEXT_KEY);
#endif
}

FWowLuaContext* WowLuaApi::GetContext(lua_State* L)
{
#if HAS_LUA
    if (!L) return nullptr;
    lua_getfield(L, LUA_REGISTRYINDEX, WOW_CONTEXT_KEY);
    FWowLuaContext* Ctx = static_cast<FWowLuaContext*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return Ctx;
#else
    return nullptr;
#endif
}
