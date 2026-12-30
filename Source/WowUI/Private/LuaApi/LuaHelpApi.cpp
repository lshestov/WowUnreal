#include "LuaHelpApi.h"
#include "LuaApiRegistry.h"
#include "WowEventSystem.h"
#include "WowLuaVM.h"

#if __has_include("lua.h")
extern "C" {
#include "lua.h"
}

namespace
{
enum EKnowledgeBaseFailure : uint8
{
    SetupFailure = 1 << 0,
    QueryFailure = 1 << 1,
    ArticleFailure = 1 << 2
};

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
    Lua.ExecuteString(TEXT(R"LUA(
        if type(HelpReportLag) ~= "function" or type(StaticPopupDialogs) ~= "table" then
            return
        end

        local report = HelpReportLag
        local unavailableDialog = "IDLEWOW_LAG_REPORT_UNAVAILABLE"
        StaticPopupDialogs[unavailableDialog] = {
            text = ERR_SYSTEM_DISABLED,
            button1 = OKAY,
            timeout = 0,
            whileDead = 1,
            hideOnEscape = 1,
        }
        HelpReportLag = function(kind)
            if type(GMReportLag) == "function" and type(STATIC_CONSTANTS) == "table"
                and type(STATIC_CONSTANTS[kind]) == "number" then
                return report(kind)
            end
            StaticPopup_Show(unavailableDialog)
        end
    )LUA"), TEXT("=idlewow_help_lag_report_guard"));
}

#else
void WowLuaHelp::RegisterWowLuaHelpApi(lua_State*) {}
void WowLuaHelp::DispatchKnowledgeBaseEvents(lua_State*) {}
void WowLuaHelp::InstallLagReportGuard(FWowLuaVM&) {}
#endif
