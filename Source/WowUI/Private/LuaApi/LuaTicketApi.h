#pragma once

struct lua_State;
class FWowLuaVM;

namespace WowLuaTickets
{
    void Register(lua_State* L);
    void InstallGuards(FWowLuaVM& Lua);
    void Update(lua_State* L);
}
