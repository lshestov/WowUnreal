#pragma once

#include "Containers/UnrealString.h"

class FWowLuaVM;
struct FWowPetActionSlot;

namespace WowPetActionUi
{
FString TexturePath(const FWowPetActionSlot& Slot);
bool InstallTooltipRefresh(FWowLuaVM& Lua);
}
