#pragma once

#include "CoreMinimal.h"
#include "Containers/StaticArray.h"

struct FWowEquipmentSet
{
    static constexpr int32 MaxSets = 10;
    static constexpr int32 SlotCount = 19;
    static constexpr uint64 IgnoreSlot = 1;
    static constexpr uint8 ActionType = 0x20;

    uint32 Index = 0;
    uint64 Guid = 0;
    FString Name;
    FString Icon;
    TStaticArray<uint64, SlotCount> Items{InPlace, 0ull};

    FString GetIconPath() const
    {
        return TEXT("Interface\\Icons\\") + Icon;
    }
};

struct WOWNETWORK_API FWowEquipmentSetItemLocation
{
    uint8 Bag = 0;
    uint8 Slot = 0;

    int32 ToLuaLocation(bool bForSlotFlyout = false) const;
};

struct FWowEquipmentSetSwap
{
    FString Name;
    uint8 Result = 0;
};

struct FWowEquipmentSetWarnings
{
    bool bCombat = false;
    bool bMissingItem = false;
};
