#pragma once

struct lua_State;
class FWowLuaVM;

namespace WowLuaHelp
{
    void RegisterWowLuaHelpApi(lua_State* L);
    void DispatchKnowledgeBaseEvents(lua_State* L);
    void InstallLagReportGuard(FWowLuaVM& Lua);
}
