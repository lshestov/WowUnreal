#pragma once

#include "CoreMinimal.h"

class FWowEventSystem;
struct lua_State;

namespace WowChatColors
{
    const TCHAR* GetPacketTypeName(uint8 Type);
    void RegisterLua(lua_State* L);
    void Publish(lua_State* L, FWowEventSystem& Events, bool bPublishDefaultClassColors = false);
}
