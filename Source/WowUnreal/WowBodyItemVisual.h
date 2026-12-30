#pragma once

#include "CoreMinimal.h"
#include "WowUpdateFields.h"

class FItemUiDbc;
struct FWowItemTemplate;

namespace WowBodyItemVisual
{
inline constexpr uint8 Slots[] = {
    PlayerField::EQUIPMENT_SLOT_HEAD, PlayerField::EQUIPMENT_SLOT_SHOULDERS,
    PlayerField::EQUIPMENT_SLOT_SHIRT, PlayerField::EQUIPMENT_SLOT_CHEST,
    PlayerField::EQUIPMENT_SLOT_WAIST, PlayerField::EQUIPMENT_SLOT_LEGS,
    PlayerField::EQUIPMENT_SLOT_FEET, PlayerField::EQUIPMENT_SLOT_WRISTS,
    PlayerField::EQUIPMENT_SLOT_HANDS, PlayerField::EQUIPMENT_SLOT_BACK,
    PlayerField::EQUIPMENT_SLOT_TABARD
};

struct FDisplay
{
    uint32 DisplayId = 0;
    uint32 InventoryType = 0;
    bool operator==(const FDisplay&) const = default;
};

TOptional<FDisplay> Find(uint32 Entry, const FWowItemTemplate* Item, const FItemUiDbc& DbcItems);
}
