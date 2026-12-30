#include "LuaHelpApi.h"
#include "LuaApiRegistry.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"
#include "WowLuaVM.h"
#include "WowMinimapUi.h"

#if __has_include("lua.h")
extern "C" {
#include "lua.h"
#include "lauxlib.h"
}

namespace
{
enum EKnowledgeBaseFailure : uint8
{
    SetupFailure = 1 << 0,
    QueryFailure = 1 << 1,
    ArticleFailure = 1 << 2
};

constexpr const char* LagConstants[] = {
    "STATIC_CONSTANTS", "Loot", "AuctionHouse", "Mail", "Chat", "Movement", "Spell"
};

int RegisterStaticConstants(lua_State* L)
{
    if (lua_type(L, 1) != LUA_TTABLE)
        return luaL_error(L, "Usage: RegisterStaticConstants(table)");

    for (int32 Index = 0; Index < UE_ARRAY_COUNT(LagConstants); ++Index)
    {
        lua_pushnumber(L, Index);
        lua_setfield(L, 1, LagConstants[Index]);
    }
    return 0;
}

int32 LagReportType(lua_State* L)
{
    if (!lua_isnumber(L, 1)) return INDEX_NONE;
    const lua_Number Kind = lua_tonumber(L, 1);
    if (!(Kind >= 1 && Kind < UE_ARRAY_COUNT(LagConstants))) return INDEX_NONE;
    const int32 Type = static_cast<int32>(Kind);
    return Kind == Type ? Type - 1 : INDEX_NONE;
}

bool SubmitLagReport(lua_State* L, int32 ReportType)
{
    auto* Context = WowLuaApi::GetContext(L);
    auto* Connection = Context ? Context->ConnectionManager : nullptr;
    if (!Connection || Connection->GetState() != EWowSessionState::WorldInGame ||
        Context->EntityManager != &Connection->PacketHandler.EntityManager)
        return false;

    const auto* Player = Context->EntityManager->GetLocalPlayer();
    if (!Player) return false;

    const FVector Position = WowMinimapUi::Position(Context, Player->Guid);
    return Connection->SendLagReport(uint32(ReportType), Position);
}

int GMReportLag(lua_State* L)
{
    const int32 ReportType = LagReportType(L);
    if (ReportType == INDEX_NONE)
        return luaL_error(L, "Usage: GMReportLag(number)");
    SubmitLagReport(L, ReportType);
    return 0;
}

int TryReportLag(lua_State* L)
{
    const int32 ReportType = LagReportType(L);
    lua_pushboolean(L, ReportType != INDEX_NONE && SubmitLagReport(L, ReportType));
    return 1;
}

char PendingKnowledgeBaseEvents;

uint8 ReadPendingEvents(lua_State* L)
{
    lua_pushlightuserdata(L, &PendingKnowledgeBaseEvents);
    lua_rawget(L, LUA_REGISTRYINDEX);
    const uint8 Pending = uint8(lua_tointeger(L, -1));
    lua_pop(L, 1);
    return Pending;
}

void WritePendingEvents(lua_State* L, uint8 Pending)
{
    lua_pushlightuserdata(L, &PendingKnowledgeBaseEvents);
    if (Pending) lua_pushinteger(L, Pending);
    else lua_pushnil(L);
    lua_rawset(L, LUA_REGISTRYINDEX);
}

template<EKnowledgeBaseFailure Failure>
int QueueFailure(lua_State* L)
{
    // One completion per operation. The frame can call Setup again before
    // its next event pass, for example when it is hidden and shown.
    WritePendingEvents(L, uint8(ReadPendingEvents(L) | Failure));
    return 0;
}

int IsLoaded(lua_State* L)
{
    lua_pushboolean(L, false);
    return 1;
}

int GetServerNotice(lua_State* L)
{
    lua_pushnil(L);
    return 1;
}
}

void WowLuaHelp::RegisterWowLuaHelpApi(lua_State* L)
{
    lua_register(L, "KBSetup_BeginLoading", QueueFailure<SetupFailure>);
    lua_register(L, "KBQuery_BeginLoading", QueueFailure<QueryFailure>);
    lua_register(L, "KBArticle_BeginLoading", QueueFailure<ArticleFailure>);
    lua_register(L, "KBSetup_IsLoaded", IsLoaded);
    lua_register(L, "KBQuery_IsLoaded", IsLoaded);
    lua_register(L, "KBArticle_IsLoaded", IsLoaded);
    lua_register(L, "KBSystem_GetServerNotice", GetServerNotice);
    lua_register(L, "RegisterStaticConstants", RegisterStaticConstants);
    lua_register(L, "GMReportLag", GMReportLag);
}

void WowLuaHelp::DispatchKnowledgeBaseEvents(lua_State* L)
{
    const uint8 Pending = ReadPendingEvents(L);
    if (!Pending) return;

    // Clear first so a retry from an event handler stays queued for the next tick.
    WritePendingEvents(L, 0);
    const auto* Context = WowLuaApi::GetContext(L);
    if (!Context || !Context->EventSystem) return;
    auto& Events = *Context->EventSystem;
    if (Pending & SetupFailure) Events.FireEvent(TEXT("KNOWLEDGE_BASE_SETUP_LOAD_FAILURE"));
    if (Pending & QueryFailure) Events.FireEvent(TEXT("KNOWLEDGE_BASE_QUERY_LOAD_FAILURE"));
    if (Pending & ArticleFailure) Events.FireEvent(TEXT("KNOWLEDGE_BASE_ARTICLE_LOAD_FAILURE"));
}

void WowLuaHelp::InstallLagReportGuard(FWowLuaVM& Lua)
{
    // The stock API returns no values. Keep a private result for the Help
    // buttons so a disconnected session cannot show a successful submission.
    if (!Lua.GetState()) return;
    lua_register(Lua.GetState(), "IdleWowTryReportLag", TryReportLag);
    Lua.ExecuteString(TEXT(R"LUA(
        local submit = IdleWowTryReportLag
        IdleWowTryReportLag = nil
        if type(HelpReportLag) ~= "function" or type(StaticPopupDialogs) ~= "table" then
            return
        end

        local unavailableDialog = "IDLEWOW_LAG_REPORT_UNAVAILABLE"
        StaticPopupDialogs[unavailableDialog] = {
            text = ERR_SYSTEM_DISABLED,
            button1 = OKAY,
            timeout = 0,
            whileDead = 1,
            hideOnEscape = 1,
        }
        HelpReportLag = function(kind)
            local category = type(STATIC_CONSTANTS) == "table" and STATIC_CONSTANTS[kind]
            if type(category) == "number" and submit(category) then
                HideUIPanel(HelpFrame)
                StaticPopup_Show("LAG_SUCCESS")
            else
                StaticPopup_Show(unavailableDialog)
            end
        end
    )LUA"), TEXT("=idlewow_help_lag_report_guard"));
}

#else
void WowLuaHelp::RegisterWowLuaHelpApi(lua_State*) {}
void WowLuaHelp::DispatchKnowledgeBaseEvents(lua_State*) {}
void WowLuaHelp::InstallLagReportGuard(FWowLuaVM&) {}
#endif
