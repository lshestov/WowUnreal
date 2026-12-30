#include "WowBodyItemVisual.h"

#include "Formats/Dbc/ItemUiDbc.h"
#include "WowEntity.h"

TOptional<WowBodyItemVisual::FDisplay> WowBodyItemVisual::Find(uint32 Entry, const FWowItemTemplate* Item,
    const FItemUiDbc& DbcItems)
{
    if (!Entry) return FDisplay{};
    if (Item) return FDisplay{Item->DisplayId, Item->InventoryType};
    if (const auto* DbcItem = DbcItems.ItemModel(Entry)) return FDisplay{DbcItem->DisplayId, DbcItem->InventoryType};
    return {};
}
