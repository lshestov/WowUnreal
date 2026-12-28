#include "LuaApiRegistry.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"
#include "Formats/Dbc/DbcStore.h"

#if __has_include("lua.h")
extern "C" {
#include "lua.h"
}

struct FWowPendingEquipConfirmation
{
    struct FSwap
    {
        FWowInventoryFailure Failure;
        uint64 Player = 0;
        uint32 Index = 0;
        uint64 Destination = 0;
    };
    TOptional<FSwap> Swap;
    uint32 NextIndex = 0;
};

namespace
{
// BAG_RESULT values from 12340. Several distinct server results have the same UI text.
constexpr const char* InventoryErrors[] = {
    nullptr, "ERR_CANT_EQUIP_LEVEL_I", "ERR_CANT_EQUIP_SKILL", "ERR_WRONG_SLOT", // 0–3
    "ERR_BAG_FULL", "ERR_BAG_IN_BAG", "ERR_TRADE_EQUIPPED_BAG", "ERR_AMMO_ONLY",
    "ERR_PROFICIENCY_NEEDED", "ERR_NO_SLOT_AVAILABLE", "ERR_CANT_EQUIP_EVER", "ERR_CANT_EQUIP_EVER",
    "ERR_NO_SLOT_AVAILABLE", "ERR_2HANDED_EQUIPPED", "ERR_2HSKILLNOTFOUND", "ERR_WRONG_BAG_TYPE",
    "ERR_WRONG_BAG_TYPE", "ERR_ITEM_MAX_COUNT", "ERR_NO_SLOT_AVAILABLE", "ERR_CANT_STACK",
    "ERR_NOT_EQUIPPABLE", "ERR_CANT_SWAP", "ERR_SLOT_EMPTY", "ERR_ITEM_NOT_FOUND",
    "ERR_DROP_BOUND_ITEM", "ERR_OUT_OF_RANGE", "ERR_TOO_FEW_TO_SPLIT", "ERR_SPLIT_FAILED",
    "ERR_SPELL_FAILED_REAGENTS_GENERIC", "ERR_NOT_ENOUGH_MONEY", "ERR_NOT_A_BAG", "ERR_DESTROY_NONEMPTY_BAG",
    "ERR_NOT_OWNER", "ERR_ONLY_ONE_QUIVER", "ERR_NO_BANK_SLOT", "ERR_NO_BANK_HERE",
    "ERR_ITEM_LOCKED", "ERR_GENERIC_STUNNED", "ERR_PLAYER_DEAD", "ERR_CLIENT_LOCKED_OUT",
    "ERR_INTERNAL_BAG_ERROR", "ERR_ONLY_ONE_BOLT", "ERR_ONLY_ONE_AMMO", "ERR_CANT_WRAP_STACKABLE",
    "ERR_CANT_WRAP_EQUIPPED", "ERR_CANT_WRAP_WRAPPED", "ERR_CANT_WRAP_BOUND", "ERR_CANT_WRAP_UNIQUE",
    "ERR_CANT_WRAP_BAGS", "ERR_LOOT_GONE", "ERR_INV_FULL", "ERR_BANK_FULL",
    "ERR_VENDOR_SOLD_OUT", "ERR_BAG_FULL", "ERR_ITEM_NOT_FOUND", "ERR_CANT_STACK",
    "ERR_BAG_FULL", "ERR_VENDOR_SOLD_OUT", "ERR_OBJECT_IS_BUSY", "ERR_CANT_BE_DISENCHANTED",
    "ERR_NOT_IN_COMBAT", "ERR_NOT_WHILE_DISARMED", "ERR_BAG_FULL", "ERR_CANT_EQUIP_RANK",
    "ERR_CANT_EQUIP_REPUTATION", "ERR_TOO_MANY_SPECIAL_BAGS", "ERR_LOOT_CANT_LOOT_THAT_NOW", "ERR_ITEM_UNIQUE_EQUIPPABLE",
    "ERR_VENDOR_MISSING_TURNINS", "ERR_NOT_ENOUGH_HONOR_POINTS", "ERR_NOT_ENOUGH_ARENA_POINTS", "ERR_ITEM_MAX_COUNT_SOCKETED",
    "ERR_MAIL_BOUND_ITEM", "ERR_INTERNAL_BAG_ERROR", "ERR_BAG_FULL", "ERR_ITEM_MAX_COUNT_EQUIPPED_SOCKETED",
    "ERR_ITEM_UNIQUE_EQUIPPABLE_SOCKETED", "ERR_TOO_MUCH_GOLD", "ERR_NOT_DURING_ARENA_MATCH", "ERR_TRADE_BOUND_ITEM",
    "ERR_CANT_EQUIP_RATING", nullptr, "ERR_NOT_SAME_ACCOUNT", nullptr,
    "ERR_ITEM_MAX_LIMIT_CATEGORY_COUNT_EXCEEDED_IS", "ERR_ITEM_MAX_LIMIT_CATEGORY_SOCKETED_EXCEEDED_IS",
    "ERR_SCALING_STAT_ITEM_LEVEL_EXCEEDED", "ERR_PURCHASE_LEVEL_TOO_LOW", "ERR_CANT_EQUIP_NEED_TALENT",
    "ERR_ITEM_MAX_LIMIT_CATEGORY_EQUIPPED_EXCEEDED_IS", "ERR_SHAPESHIFT_FORM_CANNOT_EQUIP", "ERR_ITEM_INVENTORY_FULL_SATCHEL",
};
static_assert(UE_ARRAY_COUNT(InventoryErrors) == 92);

FString InventoryGlobalText(lua_State* L, const char* Key)
{
    lua_getglobal(L, Key);
    const FString Result = lua_type(L, -1) == LUA_TSTRING ? UTF8_TO_TCHAR(lua_tostring(L, -1)) : TEXT("");
    lua_pop(L, 1);
    return Result;
}

FString InventoryText(lua_State* L, const char* Key, TOptional<uint32> Value = {}, const FString* Label = nullptr)
{
    const FString Pattern = InventoryGlobalText(L, Key);
    if (!Value && !Label) return Pattern;
    if (Pattern.IsEmpty()) return {};

    lua_getglobal(L, "format");
    if (!lua_isfunction(L, -1))
    {
        lua_pop(L, 1);
        return {};
    }
    lua_pushstring(L, TCHAR_TO_UTF8(*Pattern));
    if (Value) lua_pushnumber(L, Value.GetValue());
    if (Label) lua_pushstring(L, TCHAR_TO_UTF8(**Label));
    const int32 Status = lua_pcall(L, 1 + int32(Value.IsSet()) + int32(Label != nullptr), 1, 0);
    const FString Result = Status == 0 && lua_isstring(L, -1) ? UTF8_TO_TCHAR(lua_tostring(L, -1)) : TEXT("");
    lua_pop(L, 1);
    return Result;
}

const FString* BagFamily(const FWowPacketHandler& Packets, uint8 Slot)
{
    const auto* Player = Packets.EntityManager.GetLocalPlayer();
    if (!Player) return nullptr;
    const uint64 Guid = Slot >= 19 && Slot <= 22 ? Player->GetBagGuid(Slot - 18) :
        Slot >= 67 && Slot <= 73 && Packets.CurrentBankerGuid ? Player->GetBankBagGuid(Slot - 67) : 0;
    const auto* Bag = Packets.EntityManager.FindItem(Guid);
    const auto* Item = Bag ? Packets.ItemTemplates.Find(Bag->Entry) : nullptr;
    return Item && Item->BagFamily ? FDbcStore::Get().ItemUi().BagFamilyName(FMath::FloorLog2(uint32(Item->BagFamily)) + 1) : nullptr;
}

TOptional<uint8> ContainerWireSlot(const FWowPacketHandler& Packets, uint64 Container)
{
    const auto* Player = Packets.EntityManager.GetLocalPlayer();
    if (!Player || !Container) return {};
    if (Container == Player->Guid) return uint8(255);
    for (uint8 Bag = 1; Bag <= 4; ++Bag)
        if (Player->GetBagGuid(Bag) == Container) return uint8(Bag + 18);
    if (Packets.CurrentBankerGuid)
        for (uint8 Bag = 0; Bag < 7; ++Bag)
            if (Player->GetBankBagGuid(Bag) == Container) return uint8(Bag + 67);
    return {};
}

TArray<double> ItemEventArguments(const FWowPacketHandler& Packets, uint64 Guid)
{
    if (!Guid) return {};
    const auto* Player = Packets.EntityManager.GetLocalPlayer();
    if (!Player) return {};
    if (const auto Location = Packets.FindEquipmentSetItem(Guid))
    {
        const uint8 Slot = Location->Slot;
        switch (Location->Bag)
        {
        case 255:
            if (Slot < 23) return {double(Slot + 1)};
            if (Slot < 39) return {0., double(Slot - 22)};
            return {-1., double(Slot - 38)};
        default:
            return {double(Location->Bag < 23 ? Location->Bag - 18 : Location->Bag - 62), double(Slot + 1)};
        }
    }
    for (uint8 Bag = 1; Bag <= 4; ++Bag)
        if (Player->GetBagGuid(Bag) == Guid) return {double(Bag + 19)};
    if (Packets.CurrentBankerGuid)
        for (uint8 Bag = 0; Bag < 7; ++Bag)
            if (Player->GetBankBagGuid(Bag) == Guid) return {-1., double(Bag + 29)};
    return {};
}

void UnlockInventoryItem(FWowLuaContext& Context, uint64 Guid)
{
    if (!Guid || Context.ConnectionManager->IsItemInTrade(Guid) || Context.ConnectionManager->IsItemInOutgoingMail(Guid)) return;
    const auto* Cursor = Context.ConnectionManager->GetCursorItem();
    if (Cursor && Cursor->Guid == Guid) return;
    const auto Slot = ItemEventArguments(Context.ConnectionManager->PacketHandler, Guid);
    if (!Slot.IsEmpty())
    {
        Context.EventSystem->FireEventNumbers(TEXT("ITEM_LOCK_CHANGED"), Slot);
        Context.EventSystem->FireEventNumbers(TEXT("ITEM_UNLOCKED"), Slot);
    }
}

bool MatchesSource(const FWowPacketHandler& Packets, const FWowInventoryFailure& Failure, uint8 Bag)
{
    const auto Actual = Packets.FindEquipmentSetItem(Failure.Item);
    return Actual && Actual->Bag == Bag && Actual->Slot == Failure.SourceSlot;
}

void StartBindConfirmation(lua_State* L, FWowLuaContext& Context, const FWowInventoryFailure& Failure)
{
    auto& Connection = *Context.ConnectionManager;
    const auto& Packets = Connection.PacketHandler;
    const auto SourceBag = ContainerWireSlot(Packets, Failure.SourceContainer);
    const auto* Item = Packets.EntityManager.FindItem(Failure.Item);
    if (!SourceBag || !Item || !MatchesSource(Packets, Failure, SourceBag.GetValue())
        || Connection.HasCursorPayload() || Connection.IsItemInOutgoingMail(Failure.Item) || Connection.IsItemInTrade(Failure.Item)) return;
    const auto DestinationBag = ContainerWireSlot(Packets, Failure.DestinationContainer);
    if (Failure.DestinationContainer && !DestinationBag) return;

    if (!Context.PendingEquip) Context.PendingEquip = MakeShared<FWowPendingEquipConfirmation>();
    auto& Pending = *Context.PendingEquip;
    const uint32 Index = Pending.NextIndex++;
    const uint64 Destination = Failure.DestinationContainer ? Connection.ResolveInventorySlotGuid(DestinationBag.GetValue(), Failure.Bag) : 0;
    Pending.Swap = FWowPendingEquipConfirmation::FSwap{Failure, Packets.EntityManager.LocalPlayerGuid, Index, Destination};
    Connection.PickupBagItemCursor(SourceBag.GetValue(), uint8(Failure.SourceSlot), Item->Entry);
    if (!WowLuaApi::DispatchItemBindPrompt(L, EWowItemBindPrompt::AutoEquip, Index) &&
        Pending.Swap && Pending.Swap->Index == Index)
    {
        Pending.Swap.Reset();
        if (const auto* Held = Connection.GetCursorItem(); Held && Held->Guid == Failure.Item)
            Connection.ClearCursorPayload();
    }
}

int FinishBindConfirmation(lua_State* L, bool bEquip)
{
    auto* Context = WowLuaApi::GetContext(L);
    if (!Context || !Context->ConnectionManager || !lua_isnumber(L, 1)) return 0;
    const double Arg = lua_tonumber(L, 1);
    if (!(Arg >= 0 && Arg <= MAX_uint32 && FMath::FloorToDouble(Arg) == Arg)) return 0;
    if (Context->ConnectionManager->FinishItemEquipBinding(static_cast<uint32>(Arg), bEquip) || !Context->PendingEquip) return 0;

    auto& Pending = Context->PendingEquip->Swap;
    if (!Pending || Pending->Index != uint32(Arg)) return 0;
    const auto Swap = Pending.GetValue();
    Pending.Reset();
    auto& Connection = *Context->ConnectionManager;
    const auto& Packets = Connection.PacketHandler;
    if (Swap.Player != Packets.EntityManager.LocalPlayerGuid) return 0;
    const auto* Cursor = Connection.GetCursorItem();
    const bool bStillHeld = Cursor && Cursor->Guid == Swap.Failure.Item;
    if (bStillHeld) Connection.ClearCursorPayload();
    if (bEquip && bStillHeld && Connection.GetState() == EWowSessionState::WorldInGame)
    {
        const auto SourceBag = ContainerWireSlot(Packets, Swap.Failure.SourceContainer);
        if (SourceBag && MatchesSource(Packets, Swap.Failure, SourceBag.GetValue())
            && !Connection.IsItemInTrade(Swap.Failure.Item) && !Connection.IsItemInOutgoingMail(Swap.Failure.Item))
        {
            if (!Swap.Failure.DestinationContainer)
                Connection.SendRawPacket(WowOpcode::CMSG_AUTOEQUIP_ITEM, {SourceBag.GetValue(), uint8(Swap.Failure.SourceSlot)});
            else if (const auto DestinationBag = ContainerWireSlot(Packets, Swap.Failure.DestinationContainer);
                DestinationBag && Connection.ResolveInventorySlotGuid(DestinationBag.GetValue(), Swap.Failure.Bag) == Swap.Destination)
                Connection.SendRawPacket(WowOpcode::CMSG_SWAP_ITEM, {DestinationBag.GetValue(), Swap.Failure.Bag, SourceBag.GetValue(), uint8(Swap.Failure.SourceSlot)});
        }
    }
    UnlockInventoryItem(*Context, Swap.Failure.Item);
    return 0;
}

int CloseUseBindPrompt(lua_State* L)
{
    if (auto* Context = WowLuaApi::GetContext(L); Context && Context->ConnectionManager && lua_istable(L, 1))
    {
        lua_getfield(L, 1, "__wowUseBindIndex");
        const double Index = lua_tonumber(L, -1);
        lua_pop(L, 1);
        if (Index > 0 && Index <= MAX_uint32 && FMath::FloorToDouble(Index) == Index)
            Context->ConnectionManager->FinishItemUseBinding(false, uint32(Index));
    }
    if (lua_isfunction(L, lua_upvalueindex(1)))
    {
        lua_pushvalue(L, lua_upvalueindex(1));
        lua_pushvalue(L, 1);
        lua_pushvalue(L, 2);
        lua_call(L, 2, 0);
    }
    return 0;
}

bool InstallUseBindClose(lua_State* L)
{
    const int32 Top = lua_gettop(L);
    lua_getglobal(L, "StaticPopupDialogs");
    if (lua_istable(L, -1)) lua_getfield(L, -1, "USE_BIND");
    const bool bHasDialog = lua_gettop(L) == Top + 2 && lua_istable(L, -1);
    if (bHasDialog)
    {
        lua_getfield(L, -1, "OnHide");
        if (lua_tocfunction(L, -1) != CloseUseBindPrompt)
        {
            lua_pushcclosure(L, CloseUseBindPrompt, 1);
            lua_setfield(L, -2, "OnHide");
        }
    }
    lua_settop(L, Top);
    return bHasDialog;
}
}

bool WowLuaApi::DispatchItemBindPrompt(lua_State* L, EWowItemBindPrompt Prompt, uint32 Index)
{
    const auto* Context = GetContext(L);
    if (!Context || !Context->EventSystem) return false;
    const char* Popup = "USE_BIND";
    if (Prompt == EWowItemBindPrompt::Use)
    {
        // Never attach a second request to an earlier popup left open by an addon.
        lua_getglobal(L, "StaticPopup_FindVisible");
        if (!lua_isfunction(L, -1)) { lua_pop(L, 1); return false; }
        lua_pushstring(L, Popup);
        const bool bAvailable = lua_pcall(L, 1, 1, 0) == 0 && lua_isnil(L, -1);
        lua_pop(L, 1);
        if (!bAvailable) return false;
        if (!InstallUseBindClose(L)) return false;
        Context->EventSystem->FireEvent(TEXT("USE_BIND_CONFIRM"));
    }
    else if (Prompt == EWowItemBindPrompt::AutoEquip)
    {
        Popup = "AUTOEQUIP_BIND";
        Context->EventSystem->FireEventNumbers(TEXT("AUTOEQUIP_BIND_CONFIRM"), {double(Index)});
    }
    else
    {
        Popup = "EQUIP_BIND";
        Context->EventSystem->FireEventNumbers(TEXT("EQUIP_BIND_CONFIRM"), {double(Index)});
    }
    lua_getglobal(L, "StaticPopup_FindVisible");
    if (!lua_isfunction(L, -1)) { lua_pop(L, 1); return false; }
    lua_pushstring(L, Popup);
    bool bShown = lua_pcall(L, 1, 1, 0) == 0 && lua_istable(L, -1);
    if (bShown && Prompt == EWowItemBindPrompt::Use)
    {
        lua_pushnumber(L, Index);
        lua_setfield(L, -2, "__wowUseBindIndex");
    }
    else if (bShown)
    {
        lua_getfield(L, -1, "data");
        bShown = lua_isnumber(L, -1) && lua_tonumber(L, -1) == Index;
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
    return bShown;
}

void WowLuaApi::RegisterInventoryFailureApi(lua_State* L)
{
    lua_register(L, "EquipPendingItem", [](lua_State* S) -> int { return FinishBindConfirmation(S, true); });
    lua_register(L, "CancelPendingEquip", [](lua_State* S) -> int { return FinishBindConfirmation(S, false); });
    lua_register(L, "ConfirmBindOnUse", [](lua_State* S) -> int {
        if (auto* Context = GetContext(S); Context && Context->ConnectionManager)
            Context->ConnectionManager->FinishItemUseBinding(true);
        return 0;
    });
}

void WowLuaApi::DispatchInventoryFailure(lua_State* L, const FWowInventoryFailure& Failure)
{
    auto* Context = GetContext(L);
    if (!Context || !Context->ConnectionManager || !Context->EventSystem) return;
    auto& Connection = *Context->ConnectionManager;
    const auto& Packets = Connection.PacketHandler;
    const char* Key = Failure.Result < UE_ARRAY_COUNT(InventoryErrors) ? InventoryErrors[Failure.Result] : "ERR_BAG_FULL";

    FString Message;
    switch (Failure.Result)
    {
    case FWowInventoryFailure::RequiredLevel:
    case FWowInventoryFailure::PurchaseLevel:
        Message = InventoryText(L, Key, Failure.RequiredLevelOrCategory);
        break;
    case FWowInventoryFailure::BagSubclass:
        if (const FString* Family = BagFamily(Packets, Failure.Bag); Family && !Family->IsEmpty())
            Message = InventoryText(L, "ERR_WRONG_BAG_TYPE_SUBCLASS", {}, Family);
        if (Message.IsEmpty()) Message = InventoryText(L, Key);
        break;
    case FWowInventoryFailure::LimitCarried:
    case FWowInventoryFailure::LimitSocketed:
    case FWowInventoryFailure::LimitEquipped:
        if (const auto* Category = FDbcStore::Get().ItemUi().ItemLimit(Failure.RequiredLevelOrCategory);
            Category && !Category->Name.IsEmpty())
            Message = InventoryText(L, Key, Category->Quantity, &Category->Name);
        else
            Message = InventoryText(L, "ERR_ITEM_MAX_COUNT");
        break;
    case FWowInventoryFailure::BindConfirm:
        StartBindConfirmation(L, *Context, Failure);
        break;
    default:
        if (Key) Message = InventoryText(L, Key);
        break;
    }
    if (Key && !Message.IsEmpty()) Context->EventSystem->FireEvent(TEXT("UI_ERROR_MESSAGE"), {Message});
    if (Key && FCStringAnsi::Strcmp(Key, "ERR_BAG_FULL") == 0) TriggerTutorial(L, 57);

    Connection.CancelItemSpellForSource(Failure.Item);
    UnlockInventoryItem(*Context, Failure.Item);
    if (Failure.OtherItem != Failure.Item) UnlockInventoryItem(*Context, Failure.OtherItem);
    RefreshLootAfterInventoryFailure(L, Failure.Item);
}
#else
void WowLuaApi::RegisterInventoryFailureApi(lua_State*) {}
void WowLuaApi::DispatchInventoryFailure(lua_State*, const FWowInventoryFailure&) {}
bool WowLuaApi::DispatchItemBindPrompt(lua_State*, EWowItemBindPrompt, uint32) { return false; }
#endif
