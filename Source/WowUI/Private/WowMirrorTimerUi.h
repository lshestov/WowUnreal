#pragma once

#include "CoreMinimal.h"

class FWowEventSystem;
class FWowLuaVM;
class FWowPacketHandler;
enum class EWowMirrorTimerEvent : uint8;
struct lua_State;

namespace WowMirrorTimerUi
{
void RegisterApi(lua_State* L);
void FixFrameHandlers(FWowLuaVM& LuaVM);
void Dispatch(FWowEventSystem& Events, const FWowPacketHandler& Handler, EWowMirrorTimerEvent Event, uint32 Slot);
}
