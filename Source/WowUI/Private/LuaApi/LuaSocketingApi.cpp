#include "LuaApiRegistry.h"

#include "Formats/Dbc/DbcStore.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"
#include "WowSocketGems.h"

#if __has_include("lua.h")
extern "C" {
#include "lua.h"
#include "lauxlib.h"
}

struct FWowSocketingView
{
    uint64 Item = 0;
    uint64 Gems[WowSockets::GemSlots] = {};
    uint32 ResultRevision = 0;
    TArray<uint32> Snapshot;
    bool bOpened = false;
};

namespace
{
using namespace WowSockets;

const FWowItemEntity* FindItem(const FWowLuaContext* Context, uint64 Guid)
{
    return Context && Context->EntityManager ? Context->EntityManager->FindItem(Guid) : nullptr;
}

const FWowItemEntity* SocketItem(const FWowLuaContext* Context)
{
    return Context && Context->Socketing ? FindItem(Context, Context->Socketing->Item) : nullptr;
}

const FWowItemTemplate* ItemTemplate(FWowLuaContext* Context, const FWowItemEntity* Item)
{
    return Item ? WowLuaApi::QueryItemTemplate(Context, Item->Entry) : nullptr;
}

const FItemUiDbc::FGem* GemProperties(const FWowItemTemplate* Item)
{
    return Item ? FDbcStore::Get().ItemUi().Gem(Item->GemProperties) : nullptr;
}

uint32 ExistingGemId(uint32 EnchantId)
{
    const auto* Enchant = FDbcStore::Get().ItemUi().Enchant(EnchantId);
    return Enchant ? Enchant->Gem : 0;
}

int32 NumSockets(const FWowItemTemplate& Template, const FWowItemEntity& Item)
{
    int32 Count = 0;
    for (int32 Index = 0; Index < GemSlots; ++Index)
        Count += Color(Template, Item, Index) != Absent;
    return Count;
}

uint32 NewGemId(const FWowLuaContext* Context, int32 Index)
{
    const auto* Gem = Context && Context->Socketing ? FindItem(Context, Context->Socketing->Gems[Index]) : nullptr;
    return Gem ? Gem->Entry : 0;
}

uint32 GemItemId(FWowLuaContext* Context, int32 Index, bool bNew)
{
    if (Index < 0 || Index >= GemSlots) return 0;
    if (bNew) return NewGemId(Context, Index);
    const auto* Item = SocketItem(Context);
    return Item ? ExistingGemId(Item->GetEnchantmentId(FirstGemEnchant + Index)) : 0;
}

int Close(lua_State* L)
{
    auto* Context = WowLuaApi::GetContext(L);
    if (!Context || !Context->Socketing) return 0;
    const bool bOpened = Context->Socketing->bOpened;
    Context->Socketing.Reset();
    if (Context->ConnectionManager) Context->ConnectionManager->OnCursorChanged.Broadcast();
    if (bOpened && Context->EventSystem) Context->EventSystem->FireEvent(TEXT("SOCKET_INFO_CLOSE"));
    return 0;
}

int Click(lua_State* L)
{
    const int32 Index = luaL_checkinteger(L, 1) - 1;
    WowLuaApi::UpdateSocketing(L);
    auto* Context = WowLuaApi::GetContext(L);
    const auto* Item = SocketItem(Context);
    const auto* Template = ItemTemplate(Context, Item);
    if (!Template || !Context->ConnectionManager) return 0;
    const uint32 SocketColor = Color(*Template, *Item, Index);
    if (SocketColor == Absent) return 0;
    auto& Net = *Context->ConnectionManager;
    auto& View = *Context->Socketing;
    if (Net.PacketHandler.IsSocketRequestPending(Item->Guid)) return 0;

    const auto* CursorGem = Net.GetCursorItem();
    const uint64 NewGem = CursorGem ? CursorGem->Guid : 0;
    if (CursorGem)
    {
        const auto* Properties = GemProperties(ItemTemplate(Context, CursorGem));
        if (!Properties || !Properties->Enchant || CursorGem->IsWrapped() || NewGem == View.Item ||
            WowLuaApi::IsSocketingItemLocked(Context, NewGem) || Net.IsItemInTrade(NewGem) || Net.IsItemInOutgoingMail(NewGem)) return 0;
        if (!CanPlace(SocketColor, Properties->Color))
        {
            if (Context->EventSystem)
            {
                const char* Key = (SocketColor & Meta) ? "ERR_SOCKETING_REQUIRES_META_GEM" : "ERR_SOCKETING_META_GEM_ONLY_IN_METASLOT";
                Context->EventSystem->FireEventTyped(TEXT("UI_ERROR_MESSAGE"), [Key](lua_State* State) { lua_getglobal(State, Key); return 1; });
            }
            return 0;
        }
    }
    else if (Net.HasCursorPayload() || !View.Gems[Index]) return 0;

    const uint64 Replaced = View.Gems[Index];
    View.Gems[Index] = NewGem;
    Net.ClearCursorPayload();
    if (const auto Location = Net.PacketHandler.FindEquipmentSetItem(Replaced))
    {
        if (const auto* Old = FindItem(Context, Replaced))
            Net.PickupBagItemCursor(Location->Bag, Location->Slot, Old->Entry, WowLuaApi::ItemLinkForUi(Context, Old->Entry));
    }
    if (Context->EventSystem) Context->EventSystem->FireEvent(TEXT("SOCKET_INFO_UPDATE"));
    return 0;
}

int GetGemInfo(lua_State* L, bool bNew)
{
    const int32 Index = luaL_checkinteger(L, 1) - 1;
    auto* Context = WowLuaApi::GetContext(L);
    const uint32 Id = GemItemId(Context, Index, bNew);
    const auto* Gem = Id ? WowLuaApi::QueryItemTemplate(Context, Id) : nullptr;
    const auto* Item = SocketItem(Context);
    const auto* Template = ItemTemplate(Context, Item);
    if (!Gem || !Template)
    {
        lua_pushnil(L);
        lua_pushnil(L);
        lua_pushnil(L);
        return 3;
    }
    lua_pushstring(L, TCHAR_TO_UTF8(*Gem->Name));
    lua_pushstring(L, TCHAR_TO_UTF8(*WowLuaApi::ItemIconForUi(Context, Id, Gem->DisplayId)));
    const auto* Properties = GemProperties(Gem);
    if (Properties && Matches(Color(*Template, *Item, Index), Properties->Color)) lua_pushinteger(L, 1);
    else lua_pushnil(L);
    return 3;
}

int GetGemLink(lua_State* L, bool bNew)
{
    auto* Context = WowLuaApi::GetContext(L);
    const uint32 Id = GemItemId(Context, luaL_checkinteger(L, 1) - 1, bNew);
    if (!Id) return 0;
    lua_pushstring(L, TCHAR_TO_UTF8(*WowLuaApi::ItemLinkForUi(Context, Id)));
    return 1;
}

int SocketTypes(lua_State* L)
{
    const int32 Index = luaL_checkinteger(L, 1) - 1;
    auto* Context = WowLuaApi::GetContext(L);
    const auto* Item = SocketItem(Context);
    const auto* Template = ItemTemplate(Context, Item);
    if (!Template) return 0;
    const uint32 SocketColor = Color(*Template, *Item, Index);
    if (SocketColor == Absent) return 0;
    const char* Types[] = {"Meta", "Red", "Yellow", "Blue"};
    int32 Count = 0;
    for (int32 Bit = 0; Bit < UE_ARRAY_COUNT(Types); ++Bit)
    {
        if (!(SocketColor & (1u << Bit))) continue;
        lua_pushstring(L, Types[Bit]);
        ++Count;
    }
    if (Count) return Count;
    lua_pushliteral(L, "Socket");
    return 1;
}

int SocketItemInfo(lua_State* L)
{
    auto* Context = WowLuaApi::GetContext(L);
    const auto* Item = SocketItem(Context);
    const auto* Template = ItemTemplate(Context, Item);
    if (Template)
    {
        lua_pushstring(L, TCHAR_TO_UTF8(*Template->Name));
        lua_pushstring(L, TCHAR_TO_UTF8(*WowLuaApi::ItemIconForUi(Context, Item->Entry, Template->DisplayId)));
    }
    else
    {
        lua_pushnil(L);
        lua_pushnil(L);
    }
    lua_pushinteger(L, Template ? (Template->InventoryType ? int32(Template->Quality) : -1) : 0);
    return 3;
}

int Refundable(lua_State* L)
{
    auto* Context = WowLuaApi::GetContext(L);
    const auto* Item = SocketItem(Context);
    if (!Item || !Context->ConnectionManager || !(Item->GetField(ItemField::FLAGS) & 0x1000)) return 0;
    for (int32 Slot = 0; Slot <= PrismaticEnchant; ++Slot)
        if (Item->GetEnchantmentId(Slot)) return 0;
    const auto& Packets = Context->ConnectionManager->PacketHandler;
    const auto* Refund = Packets.ItemRefunds.Find(Item->Guid);
    if (Refund && Packets.PlayedTimeReceived > 0 && uint64(Refund->PurchasePlayedTime) + 7200 <= Packets.TotalPlayedTime) return 0;
    lua_pushinteger(L, 1);
    return 1;
}
}

void WowLuaApi::OpenSocketItem(lua_State* L, uint64 Guid)
{
    auto* Context = GetContext(L);
    auto* Net = Context ? Context->ConnectionManager : nullptr;
    const auto* Item = FindItem(Context, Guid);
    if (!Net || Net->GetState() != EWowSessionState::WorldInGame || !Item || Item->IsWrapped() ||
        !Net->PacketHandler.FindEquipmentSetItem(Guid) || Net->IsItemInOutgoingMail(Guid) || Net->IsItemInTrade(Guid) ||
        IsSocketingItemLocked(Context, Guid) || (Net->GetCursorItem() && Net->GetCursorItem()->Guid == Guid)) return;
    const auto* Template = ItemTemplate(Context, Item);
    if (!Template || !NumSockets(*Template, *Item)) return;
    Context->Socketing = MakeShared<FWowSocketingView>();
    Context->Socketing->Item = Guid;
    Context->Socketing->ResultRevision = Net->PacketHandler.GetSocketResultRevision();
    UpdateSocketing(L);
}

bool WowLuaApi::IsSocketingItemLocked(const FWowLuaContext* Context, uint64 Guid)
{
    if (!Guid || !Context || !Context->Socketing) return false;
    const auto& View = *Context->Socketing;
    if (View.Item == Guid) return true;
    for (uint64 Gem : View.Gems) if (Gem == Guid) return true;
    return false;
}

void WowLuaApi::UpdateSocketing(lua_State* L)
{
    auto* Context = GetContext(L);
    if (!Context || !Context->Socketing || !Context->ConnectionManager) return;
    auto& View = *Context->Socketing;
    auto& Net = *Context->ConnectionManager;
    auto& Packets = Net.PacketHandler;
    const auto* Item = SocketItem(Context);
    if (!Item || Net.GetState() != EWowSessionState::WorldInGame || !Packets.FindEquipmentSetItem(View.Item))
    {
        Close(L);
        return;
    }
    const auto* Template = ItemTemplate(Context, Item);
    if (!Template) return;
    if (!NumSockets(*Template, *Item))
    {
        Close(L);
        return;
    }

    bool bLocksChanged = !View.bOpened;
    const bool bAccepted = View.ResultRevision != Packets.GetSocketResultRevision() && Packets.GetSocketResultItem() == View.Item;
    View.ResultRevision = Packets.GetSocketResultRevision();
    TArray<uint32> Snapshot;
    for (int32 Slot = 0; Slot < GemSlots; ++Slot)
    {
        auto& Guid = View.Gems[Slot];
        if (Guid && (bAccepted || !Packets.FindEquipmentSetItem(Guid) || !FindItem(Context, Guid)))
        {
            Guid = 0;
            bLocksChanged = true;
        }
        const uint32 Enchant = Item->GetEnchantmentId(FirstGemEnchant + Slot);
        const uint32 GemId = ExistingGemId(Enchant);
        Snapshot.Add(Enchant);
        Snapshot.Add(GemId && QueryItemTemplate(Context, GemId) ? GemId : 0);
    }
    Snapshot.Add(Item->GetEnchantmentId(BonusEnchant));
    Snapshot.Add(Item->GetEnchantmentId(PrismaticEnchant));
    Snapshot.Add(Item->GetField(ItemField::FLAGS));
    const bool bUpdated = bLocksChanged || View.Snapshot != Snapshot;
    View.Snapshot = MoveTemp(Snapshot);
    View.bOpened = true;
    if (bLocksChanged) Net.OnCursorChanged.Broadcast();
    if (bUpdated && Context->EventSystem) Context->EventSystem->FireEvent(TEXT("SOCKET_INFO_UPDATE"));
}

int WowLuaApi::SetSocketedItemTooltip(lua_State* L)
{
    auto* Context = GetContext(L);
    const auto* Item = SocketItem(Context);
    const auto* Template = ItemTemplate(Context, Item);
    if (!Template) return 0;

    FWowItemEntity Preview = *Item;
    bool bHasNewGem = false;
    bool bMatchesBonus = Template->SocketBonus != 0;
    for (int32 Index = 0; Index < GemSlots; ++Index)
    {
        const uint32 New = NewGemId(Context, Index);
        const auto* Properties = New ? GemProperties(QueryItemTemplate(Context, New)) : nullptr;
        if (Properties)
        {
            bHasNewGem = true;
            Preview.SetField(ItemField::ENCHANTMENT_1_1 + (FirstGemEnchant + Index) * 3, Properties->Enchant);
        }
        const uint32 ColorRequired = Template->Sockets[Index].Color;
        if (!ColorRequired) continue;
        const uint32 Existing = !Properties ? ExistingGemId(Item->GetEnchantmentId(FirstGemEnchant + Index)) : 0;
        if (Existing) Properties = GemProperties(QueryItemTemplate(Context, Existing));
        bMatchesBonus &= Properties && Matches(ColorRequired, Properties->Color);
    }
    if (bHasNewGem)
        Preview.SetField(ItemField::ENCHANTMENT_1_1 + BonusEnchant * 3, bMatchesBonus ? Template->SocketBonus : 0);
    ShowSocketingTooltip(L, Item->Entry, bHasNewGem ? &Preview : Item);
    return 0;
}

int WowLuaApi::SetSocketGemTooltip(lua_State* L)
{
    ShowSocketingTooltip(L, GemItemId(GetContext(L), luaL_checkinteger(L, 2) - 1, true));
    return 0;
}

int WowLuaApi::SetExistingSocketGemTooltip(lua_State* L)
{
    ShowSocketingTooltip(L, GemItemId(GetContext(L), luaL_checkinteger(L, 2) - 1, false), nullptr, lua_toboolean(L, 3) != 0);
    return 0;
}

void WowLuaApi::RegisterSocketingApi(lua_State* L)
{
    lua_register(L, "GetSocketTypes", SocketTypes);
    lua_register(L, "GetSocketItemInfo", SocketItemInfo);
    lua_register(L, "GetSocketItemRefundable", Refundable);
    lua_register(L, "GetSocketItemBoundTradeable", [](lua_State* S) -> int
    {
        const auto* Item = SocketItem(GetContext(S));
        if (!Item || !(Item->GetField(ItemField::FLAGS) & 0x100)) return 0;
        lua_pushinteger(S, 1);
        return 1;
    });
    lua_register(L, "GetNumSockets", [](lua_State* S) -> int
    {
        auto* Context = GetContext(S);
        const auto* Item = SocketItem(Context);
        const auto* Template = ItemTemplate(Context, Item);
        lua_pushinteger(S, Template ? NumSockets(*Template, *Item) : 0);
        return 1;
    });
    lua_register(L, "GetExistingSocketInfo", [](lua_State* S) -> int { return GetGemInfo(S, false); });
    lua_register(L, "GetNewSocketInfo", [](lua_State* S) -> int { return GetGemInfo(S, true); });
    lua_register(L, "GetExistingSocketLink", [](lua_State* S) -> int { return GetGemLink(S, false); });
    lua_register(L, "GetNewSocketLink", [](lua_State* S) -> int { return GetGemLink(S, true); });
    lua_register(L, "ClickSocketButton", Click);
    lua_register(L, "CloseSocketInfo", Close);
    lua_register(L, "AcceptSockets", [](lua_State* S) -> int
    {
        UpdateSocketing(S);
        auto* Context = GetContext(S);
        if (Context && Context->ConnectionManager && Context->Socketing)
            Context->ConnectionManager->SubmitSocketGems(Context->Socketing->Item, Context->Socketing->Gems);
        return 0;
    });
}

#else
void WowLuaApi::OpenSocketItem(lua_State*, uint64) {}
void WowLuaApi::RegisterSocketingApi(lua_State*) {}
void WowLuaApi::UpdateSocketing(lua_State*) {}
bool WowLuaApi::IsSocketingItemLocked(const FWowLuaContext*, uint64) { return false; }
int WowLuaApi::SetSocketedItemTooltip(lua_State*) { return 0; }
int WowLuaApi::SetSocketGemTooltip(lua_State*) { return 0; }
int WowLuaApi::SetExistingSocketGemTooltip(lua_State*) { return 0; }
#endif
