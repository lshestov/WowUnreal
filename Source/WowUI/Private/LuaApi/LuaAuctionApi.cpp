#include "LuaApiRegistry.h"
#include "Formats/Dbc/DbcStore.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"

#if __has_include("lua.h")
extern "C" {
#include "lua.h"
#include "lauxlib.h"
}

namespace
{
using namespace WowLuaApi;

constexpr uint32 PageSize = 50;
constexpr uint32 Durations[] = {720, 1440, 2880};
constexpr uint32 Classes[] = {2, 4, 1, 0, 16, 7, 6, 11, 9, 3, 15, 12};
constexpr const char* SortNames[] = {"level", "quality", "buyoutthenbid", "duration", "status", "name", "minbidbuyout", "seller", "bid", "quantity", "buyout"};
constexpr struct { uint32 Id; const char* Token; bool bMisc, bOnlyMisc; } Slots[] = {
    {1,"INVTYPE_HEAD",true,false}, {2,"INVTYPE_NECK",true,true}, {3,"INVTYPE_SHOULDER",false,false},
    {4,"INVTYPE_BODY",true,true}, {5,"INVTYPE_CHEST",false,false}, {6,"INVTYPE_WAIST",false,false},
    {7,"INVTYPE_LEGS",false,false}, {8,"INVTYPE_FEET",false,false}, {9,"INVTYPE_WRIST",false,false},
    {10,"INVTYPE_HAND",false,false}, {11,"INVTYPE_FINGER",true,true}, {12,"INVTYPE_TRINKET",true,true},
    {16,"INVTYPE_CLOAK",false,true}, {23,"INVTYPE_HOLDABLE",true,true}
};

UWowConnectionManager* Connection(lua_State* L)
{
    const auto* C = GetContext(L);
    return C ? C->ConnectionManager : nullptr;
}

FWowPacketHandler* Handler(lua_State* L)
{
    auto* N = Connection(L);
    return N ? &N->PacketHandler : nullptr;
}

EWowAuctionList ListType(lua_State* L, int32 Arg)
{
    const FString Name = UTF8_TO_TCHAR(luaL_optstring(L, Arg, "list"));
    if (Name.Equals(TEXT("owner"), ESearchCase::IgnoreCase)) return EWowAuctionList::Owner;
    if (Name.Equals(TEXT("bidder"), ESearchCase::IgnoreCase)) return EWowAuctionList::Bidder;
    return Name.Equals(TEXT("list"), ESearchCase::IgnoreCase) ? EWowAuctionList::Browse : EWowAuctionList::Count;
}

FWowAuctionResults* Results(lua_State* L)
{
    auto* H = Handler(L);
    const auto List = ListType(L, 1);
    return H && H->Auction.Guid && List != EWowAuctionList::Count ? &H->Auction.List(List) : nullptr;
}

int32 Index(lua_State* L, int32 Arg)
{
    const double Number = lua_tonumber(L, Arg);
    return FMath::IsFinite(Number) ? int32(FMath::Clamp(Number, 0.0, double(MAX_int32))) - 1 : INDEX_NONE;
}

uint32 Positive(lua_State* L, int32 Arg, uint32 Fallback = 0, uint32 Max = MAX_uint32)
{
    const double Number = lua_isnumber(L, Arg) ? lua_tonumber(L, Arg) : Fallback;
    return FMath::IsFinite(Number) ? uint32(FMath::Clamp(Number, 0.0, double(Max))) : 0;
}

uint32 Duration(lua_State* L, int32 Arg)
{
    const int32 At = Index(L, Arg);
    return At >= 0 && At < UE_ARRAY_COUNT(Durations) ? Durations[At] : Durations[1];
}

uint32 ClassId(int32 Index)
{
    return Index >= 0 && Index < UE_ARRAY_COUNT(Classes) ? Classes[Index] : MAX_uint32;
}

const FItemUiDbc::FAuctionSubclass* Subclass(uint32 Class, int32 Index)
{
    const auto* Values = FDbcStore::Get().ItemUi().AuctionSubclasses(Class);
    return Values && Values->IsValidIndex(Index) ? &(*Values)[Index] : nullptr;
}

void PushString(lua_State* L, const FString& Text)
{
    if (Text.IsEmpty()) lua_pushnil(L);
    else lua_pushstring(L, TCHAR_TO_UTF8(*Text));
}

void PushFlag(lua_State* L, bool Value)
{
    if (Value) lua_pushinteger(L, 1);
    else lua_pushnil(L);
}

FString PlayerName(lua_State* L, uint64 Guid)
{
    auto* N = Connection(L);
    if (!N || !Guid) return {};
    if (Guid == N->PacketHandler.EntityManager.LocalPlayerGuid) return N->GetCharacterName();
    return N->PacketHandler.PlayerNameCache.FindRef(Guid);
}

void AuctionUiError(lua_State* L, const TCHAR* Key)
{
    if (const auto* C = GetContext(L); C && C->EventSystem)
        C->EventSystem->FireEvent(TEXT("UI_ERROR_MESSAGE"), {C->EventSystem->ResolveText(Key)});
}

const TCHAR* SellError(const UWowConnectionManager& N, const FWowItemEntity& Item, const FWowItemTemplate& Template)
{
    if (Item.GetField(ItemField::DURABILITY) < Item.GetField(ItemField::MAX_DURABILITY)) return TEXT("ERR_AUCTION_REPAIR_ITEM");
    if (Template.Spells[0].Id && int32(Item.GetField(ItemField::SPELL_CHARGES)) != Template.Spells[0].Charges)
        return TEXT("ERR_AUCTION_USED_CHARGES");
    if (Template.Bonding == 4 || Template.Class == 12) return TEXT("ERR_AUCTION_QUEST_ITEM");
    if (Item.GetField(ItemField::FLAGS) & 1) return TEXT("ERR_AUCTION_BOUND_ITEM");
    if (Template.Flags & 2) return TEXT("ERR_AUCTION_CONJURED_ITEM");
    if (Template.DurationSeconds || Item.GetField(ItemField::DURATION)) return TEXT("ERR_AUCTION_LIMITED_DURATION_ITEM");
    if (const auto* Bag = N.PacketHandler.EntityManager.FindContainer(Item.Guid))
        for (int32 Slot = 0; Slot < Bag->GetNumSlots(); ++Slot)
            if (Bag->GetItemGuidAtSlot(Slot)) return TEXT("ERR_AUCTION_BAG");
    return nullptr;
}

TArray<FWowAuctionSaleStack> SellSources(lua_State* L, const FWowItemEntity& Item, const FWowItemTemplate& T)
{
    TArray<FWowAuctionSaleStack> Sources;
    auto* N = Connection(L);
    if (!N) return Sources;
    if (Item.GetStackCount() > 0) Sources.Add({Item.Guid, uint32(Item.GetStackCount())});
    if (T.MaxStack <= 1) return Sources;
    for (const auto* Other : N->PacketHandler.EntityManager.GetInventoryItems())
    {
        if (Other == &Item || Other->Entry != Item.Entry || Other->GetStackCount() <= 0 ||
            Other->GetField(ItemField::RANDOM_PROPERTIES_ID) != Item.GetField(ItemField::RANDOM_PROPERTIES_ID) ||
            N->IsItemInOutgoingMail(Other->Guid) || N->IsItemInTrade(Other->Guid) || SellError(*N, *Other, T)) continue;
        uint8 Bag = 0, Slot = 0;
        if (N->FindCarriedItemPosition(Other->Guid, Bag, Slot)) Sources.Add({Other->Guid, uint32(Other->GetStackCount())});
    }
    return Sources;
}

uint32 DepositRate(lua_State* L)
{
    const auto* H = Handler(L);
    return H ? FDbcStore::Get().ItemUi().AuctionDepositRate(H->Auction.Id) : 0;
}

void SetSort(lua_State* L, FWowAuctionResults& List, bool bToggle)
{
    const FString Column = UTF8_TO_TCHAR(luaL_checkstring(L, 2));
    for (uint8 Id = 0; Id < UE_ARRAY_COUNT(SortNames); ++Id)
    {
        if (!Column.Equals(UTF8_TO_TCHAR(SortNames[Id]), ESearchCase::IgnoreCase)) continue;
        const bool bReversed = bToggle ?
            (!List.Sort.IsEmpty() && List.Sort[0].Column == Id && !List.Sort[0].bReversed) : lua_toboolean(L, 3) != 0;
        List.Sort.RemoveAll([Id](const auto& Sort) { return Sort.Column == Id; });
        List.Sort.Insert(FWowAuctionSort{Id, bReversed}, 0);
        break;
    }
}

int GetAuctionItemInfo(lua_State* L)
{
    auto* C = GetContext(L);
    const auto* H = Handler(L);
    const auto* Row = AuctionRowForUi(L, 1, 2);
    const auto* Item = Row ? QueryItemTemplate(C, Row->Item.ItemEntry) : nullptr;
    luaL_checkstack(L, 13, "auction info");
    PushString(L, Item ? Item->Name : FString());
    PushString(L, Item ? ItemIconForUi(C, Item->Id, Item->DisplayId) : FString());
    lua_pushnumber(L, Row ? Row->Item.Count : 1);
    lua_pushinteger(L, Item ? int32(Item->Quality) : -1);
    PushFlag(L, Item && CanUseItem(C, *Item));
    lua_pushnumber(L, Item ? FMath::Max(1u, Item->RequiredLevel) : 0);
    lua_pushnumber(L, Row ? Row->StartBid : 0);
    lua_pushnumber(L, Row ? Row->Increment : 0);
    lua_pushnumber(L, Row ? Row->Buyout : 0);
    lua_pushnumber(L, Row ? Row->Bid : 0);
    if (ListType(L, 1) == EWowAuctionList::Owner) PushString(L, Row ? PlayerName(L, Row->Bidder) : FString());
    else PushFlag(L, Row && H && Row->Bidder && Row->Bidder == H->EntityManager.LocalPlayerGuid);
    PushString(L, Row ? PlayerName(L, Row->Owner) : FString());
    lua_pushinteger(L, Row && Row->bSold ? 1 : 0);
    return 13;
}

int GetAuctionSellItemInfo(lua_State* L)
{
    auto* C = GetContext(L);
    const auto* Item = AuctionSellItemForUi(L);
    const auto* T = Item ? QueryItemTemplate(C, Item->Entry) : nullptr;
    uint32 Available = 0;
    if (T) for (const auto& Source : SellSources(L, *Item, *T)) Available += Source.Count;
    luaL_checkstack(L, 9, "auction sell info");
    PushString(L, T ? T->Name : FString());
    PushString(L, T ? ItemIconForUi(C, T->Id, T->DisplayId) : FString());
    const uint32 Count = Item ? FMath::Max(0, Item->GetStackCount()) : 1;
    lua_pushnumber(L, Count);
    lua_pushinteger(L, T ? int32(T->Quality) : -1);
    PushFlag(L, T && CanUseItem(C, *T));
    lua_pushnumber(L, T ? uint64(Count) * T->SellPrice : 0);
    lua_pushnumber(L, T ? T->SellPrice : 0);
    lua_pushnumber(L, T ? FMath::Max(1u, T->MaxStack) : 0);
    lua_pushnumber(L, Available);
    return 9;
}

void Register(lua_State* L, const char* Name, lua_CFunction Function)
{
    lua_register(L, Name, Function);
}
}

const FWowAuctionRow* WowLuaApi::AuctionRowForUi(lua_State* L, int32 TypeArg, int32 IndexArg)
{
    auto* H = Handler(L);
    const auto Type = ListType(L, TypeArg);
    if (!H || !H->Auction.Guid || Type == EWowAuctionList::Count) return nullptr;
    const auto& Rows = H->Auction.List(Type).Rows;
    const int32 At = Index(L, IndexArg);
    return Rows.IsValidIndex(At) ? &Rows[At] : nullptr;
}

const FWowItemEntity* WowLuaApi::AuctionSellItemForUi(lua_State* L)
{
    auto* N = Connection(L);
    uint8 Bag = 0, Slot = 0;
    if (!N || !N->FindCarriedItemPosition(N->PacketHandler.Auction.SellItem, Bag, Slot)) return nullptr;
    return N->PacketHandler.EntityManager.FindItem(N->PacketHandler.Auction.SellItem);
}

void WowLuaApi::UpdateAuction(lua_State* L)
{
    auto* H = Handler(L);
    if (!H || !H->Auction.Guid) return;
    H->TickAuctionHouse();
    if (H->Auction.SellItem && !H->Auction.PendingAction && !AuctionSellItemForUi(L)) H->SetAuctionSellItem(0);
}

void WowLuaApi::RegisterAuctionApi(lua_State* L)
{
    Register(L, "CloseAuctionHouse", [](lua_State* S) -> int { if (auto* H = Handler(S)) H->CloseAuctionHouse(); return 0; });
    Register(L, "CanSendAuctionQuery", [](lua_State* S) -> int
    {
        const auto* H = Handler(S);
        const auto List = ListType(S, 1);
        PushFlag(S, H && List != EWowAuctionList::Count && H->CanQueryAuctions(List));
        PushFlag(S, H && List == EWowAuctionList::Browse && H->CanQueryAuctions(List, true));
        return 2;
    });
    Register(L, "QueryAuctionItems", [](lua_State* S) -> int
    {
        auto* H = Handler(S);
        if (!H) return 0;
        FWowAuctionQuery Query;
        Query.Name = UTF8_TO_TCHAR(luaL_optstring(S, 1, ""));
        Query.MinLevel = Positive(S, 2, 0, 255);
        Query.MaxLevel = Positive(S, 3, 0, 255);
        const int32 Slot = Index(S, 4);
        if (Slot >= 0 && Slot < UE_ARRAY_COUNT(Slots)) Query.InventoryType = Slots[Slot].Id;
        Query.Class = ClassId(Index(S, 5));
        if (const auto* Sub = Subclass(Query.Class, Index(S, 6))) Query.Subclass = Sub->Id;
        Query.Offset = Positive(S, 7, 0, MAX_uint32 / PageSize) * PageSize;
        Query.bUsable = lua_type(S, 8) == LUA_TNUMBER ? lua_tonumber(S, 8) != 0 : lua_toboolean(S, 8) != 0;
        Query.Quality = luaL_optnumber(S, 9, -1) < 0 ? MAX_uint32 : Positive(S, 9, 0, 7);
        Query.bGetAll = lua_type(S, 10) == LUA_TBOOLEAN && lua_toboolean(S, 10);
        if (H->CanQueryAuctions(EWowAuctionList::Browse, Query.bGetAll))
        {
            H->Auction.bClearBrowse = true;
            H->QueryAuctions(EWowAuctionList::Browse, Query);
        }
        return 0;
    });
    Register(L, "GetOwnerAuctionItems", [](lua_State* S) -> int
    {
        if (auto* H = Handler(S)) H->QueryAuctions(EWowAuctionList::Owner, {});
        return 0;
    });
    Register(L, "GetBidderAuctionItems", [](lua_State* S) -> int
    {
        if (auto* H = Handler(S))
        {
            FWowAuctionQuery Query;
            Query.Offset = Positive(S, 1, 0, MAX_uint32 / PageSize) * PageSize;
            H->QueryAuctions(EWowAuctionList::Bidder, Query);
        }
        return 0;
    });
    Register(L, "GetNumAuctionItems", [](lua_State* S) -> int
    {
        const auto* List = Results(S);
        lua_pushinteger(S, List ? List->Rows.Num() : 0);
        lua_pushnumber(S, List ? (ListType(S, 1) == EWowAuctionList::Owner ? List->Rows.Num() : List->Total) : 0);
        return 2;
    });
    Register(L, "GetAuctionItemInfo", GetAuctionItemInfo);
    Register(L, "GetAuctionItemLink", [](lua_State* S) -> int
    {
        const auto* Row = AuctionRowForUi(S, 1, 2);
        auto* C = GetContext(S);
        PushString(S, Row && QueryItemTemplate(C, Row->Item.ItemEntry) ? ItemLinkForUi(C, Row->Item) : FString());
        return 1;
    });
    Register(L, "GetAuctionItemTimeLeft", [](lua_State* S) -> int
    {
        const auto* Row = AuctionRowForUi(S, 1, 2);
        if (!Row) { lua_pushinteger(S, 0); return 1; }
        const double Left = FMath::Max(0.0, Row->ExpiresAt - FPlatformTime::Seconds());
        if (Row->bSold) lua_pushinteger(S, int32(Left));
        else lua_pushinteger(S, 1 + (Left >= 1800) + (Left >= 7200) + (Left >= 43200));
        return 1;
    });
    Register(L, "SetSelectedAuctionItem", [](lua_State* S) -> int
    {
        if (auto* List = Results(S))
        {
            const auto* Row = AuctionRowForUi(S, 1, 2);
            List->SelectedId = Row ? Row->Id : 0;
        }
        return 0;
    });
    Register(L, "GetSelectedAuctionItem", [](lua_State* S) -> int
    {
        const auto* List = Results(S);
        const int32 At = List ? List->Rows.IndexOfByPredicate([List](const auto& Row) { return Row.Id == List->SelectedId; }) : INDEX_NONE;
        lua_pushinteger(S, At + 1);
        return 1;
    });
    Register(L, "PlaceAuctionBid", [](lua_State* S) -> int
    {
        auto* H = Handler(S);
        const auto* Row = AuctionRowForUi(S, 1, 2);
        const auto* P = H ? H->EntityManager.GetLocalPlayer() : nullptr;
        if (!Row || !P) return 0;
        uint32 Amount = Positive(S, 3, 0, 2000000000);
        if (Row->Buyout) Amount = FMath::Min(Amount, Row->Buyout);
        if (Amount < Row->StartBid) AuctionUiError(S, TEXT("ERR_AUCTION_MIN_BID"));
        else if (Amount <= Row->Bid) AuctionUiError(S, TEXT("ERR_AUCTION_HIGHER_BID"));
        else if (Row->Bid && Amount < uint64(Row->Bid) + Row->Increment && Amount != Row->Buyout)
            AuctionUiError(S, TEXT("ERR_AUCTION_BID_INCREMENT"));
        else if (P->GetCoinage() < Amount - (Row->Bidder == P->Guid ? Row->Bid : 0)) AuctionUiError(S, TEXT("ERR_NOT_ENOUGH_MONEY"));
        else H->BidOnAuction(ListType(S, 1), Row->Id, Amount);
        return 0;
    });
    Register(L, "CanCancelAuction", [](lua_State* S) -> int
    {
        auto* H = Handler(S);
        const int32 At = Index(S, 1);
        const auto* Rows = H ? &H->Auction.List(EWowAuctionList::Owner).Rows : nullptr;
        PushFlag(S, Rows && Rows->IsValidIndex(At) && !(*Rows)[At].bSold);
        return 1;
    });
    Register(L, "CancelAuction", [](lua_State* S) -> int
    {
        auto* H = Handler(S);
        const int32 At = Index(S, 1);
        if (H && H->Auction.List(EWowAuctionList::Owner).Rows.IsValidIndex(At))
            H->CancelAuction(H->Auction.List(EWowAuctionList::Owner).Rows[At].Id);
        return 0;
    });
    Register(L, "GetAuctionItemClasses", [](lua_State* S) -> int
    {
        const auto& Dbc = FDbcStore::Get().ItemUi();
        luaL_checkstack(S, UE_ARRAY_COUNT(Classes), "auction item classes");
        for (uint32 Id : Classes)
        {
            const auto* Name = Dbc.ClassName(Id);
            lua_pushstring(S, Name ? TCHAR_TO_UTF8(**Name) : "");
        }
        return UE_ARRAY_COUNT(Classes);
    });
    Register(L, "GetAuctionItemSubClasses", [](lua_State* S) -> int
    {
        const uint32 Class = ClassId(Index(S, 1));
        const auto* Rows = FDbcStore::Get().ItemUi().AuctionSubclasses(Class);
        if (Class == 12 || !Rows) return 0;
        luaL_checkstack(S, Rows->Num(), "auction item subclasses");
        for (const auto& Row : *Rows) lua_pushstring(S, TCHAR_TO_UTF8(*Row.Name));
        return Rows->Num();
    });
    Register(L, "GetAuctionInvTypes", [](lua_State* S) -> int
    {
        const uint32 Class = ClassId(Index(S, 1));
        const int32 SubIndex = Index(S, 2);
        const auto* Sub = Subclass(Class, SubIndex);
        if (!Sub || !(Sub->Flags & 0x200)) return 0;
        luaL_checkstack(S, 2 * UE_ARRAY_COUNT(Slots), "auction inventory types");
        for (const auto& Slot : Slots)
        {
            lua_pushstring(S, Slot.Token);
            PushFlag(S, Class != 4 || (SubIndex == 0 ? Slot.bMisc : (!Slot.bOnlyMisc || (SubIndex == 1 && Slot.Id == 16))));
        }
        return 2 * UE_ARRAY_COUNT(Slots);
    });
    Register(L, "GetAuctionSort", [](lua_State* S) -> int
    {
        const int32 At = Index(S, 2);
        const auto* List = Results(S);
        const auto* Sort = List && List->Sort.IsValidIndex(At) ? &List->Sort[At] : nullptr;
        if (Sort) lua_pushstring(S, SortNames[Sort->Column]); else lua_pushnil(S);
        PushFlag(S, Sort && Sort->bReversed);
        return 2;
    });
    Register(L, "IsAuctionSortReversed", [](lua_State* S) -> int
    {
        const auto* List = Results(S);
        const FString Name = UTF8_TO_TCHAR(luaL_checkstring(S, 2));
        PushFlag(S, List && List->Sort.ContainsByPredicate([&Name](const auto& Sort)
            { return Sort.bReversed && Name.Equals(UTF8_TO_TCHAR(SortNames[Sort.Column]), ESearchCase::IgnoreCase); }));
        return 1;
    });
    Register(L, "SortAuctionClearSort", [](lua_State* S) -> int { if (auto* List = Results(S)) List->Sort.Reset(); return 0; });
    Register(L, "SortAuctionSetSort", [](lua_State* S) -> int { if (auto* List = Results(S)) SetSort(S, *List, false); return 0; });
    Register(L, "SortAuctionApplySort", [](lua_State* S) -> int
    {
        const auto List = ListType(S, 1);
        if (auto* H = Handler(S); H && Results(S)) H->NotifyAuctionList(List);
        return 0;
    });
    Register(L, "SortAuctionItems", [](lua_State* S) -> int
    {
        auto* H = Handler(S);
        if (auto* List = Results(S))
        {
            SetSort(S, *List, true);
            const auto Type = ListType(S, 1);
            if (Type == EWowAuctionList::Browse && H->Auction.LastBrowse) List->bRefresh = true;
            else H->NotifyAuctionList(Type);
        }
        return 0;
    });
    Register(L, "GetAuctionHouseDepositRate", [](lua_State* S) -> int { lua_pushnumber(S, DepositRate(S)); return 1; });
    Register(L, "CalculateAuctionDeposit", [](lua_State* S) -> int
    {
        const auto* Item = AuctionSellItemForUi(S);
        const auto* T = Item ? QueryItemTemplate(GetContext(S), Item->Entry) : nullptr;
        const uint32 Count = Item ? Positive(S, 2, FMath::Max(0, Item->GetStackCount())) : 0;
        const double Fee = T ? double(DepositRate(S)) * Count * T->SellPrice * Duration(S, 1) / 24000.0 : 0;
        lua_pushnumber(S, T ? FMath::Max(100.0, FMath::FloorToDouble(Fee)) : 0);
        return 1;
    });
    Register(L, "ClickAuctionSellItemButton", [](lua_State* S) -> int
    {
        auto* N = Connection(S);
        if (!N || !N->PacketHandler.Auction.Guid || N->PacketHandler.Auction.PendingAction) return 0;
        auto& H = N->PacketHandler;
        const uint64 Previous = H.Auction.SellItem;
        const auto* Held = N->GetCursorItem();
        const uint64 Guid = Held ? Held->Guid : 0;
        if (Guid && Guid == Previous) { N->ClearCursorPayload(); return 0; }
        uint8 Bag = 0, Slot = 0;
        if (Held)
        {
            if (!N->FindCarriedItemPosition(Guid, Bag, Slot) || N->IsItemInOutgoingMail(Guid) || N->IsItemInTrade(Guid)) return 0;
            const auto* T = QueryItemTemplate(GetContext(S), Held->Entry);
            if (!T) return 0;
            if (const TCHAR* Key = SellError(*N, *Held, *T)) { AuctionUiError(S, Key); return 0; }
        }
        N->ClearCursorPayload();
        H.SetAuctionSellItem(Guid);
        if (Previous && N->FindCarriedItemPosition(Previous, Bag, Slot))
            if (const auto* Item = H.EntityManager.FindItem(Previous)) N->PickupBagItemCursor(Bag, Slot, Item->Entry);
        return 0;
    });
    Register(L, "GetAuctionSellItemInfo", GetAuctionSellItemInfo);
    Register(L, "StartAuction", [](lua_State* S) -> int
    {
        auto* N = Connection(S);
        const auto* Item = AuctionSellItemForUi(S);
        const auto* T = Item ? QueryItemTemplate(GetContext(S), Item->Entry) : nullptr;
        if (!N || !T || N->IsItemInOutgoingMail(Item->Guid) || N->IsItemInTrade(Item->Guid)) return 0;
        if (const TCHAR* Key = SellError(*N, *Item, *T)) { AuctionUiError(S, Key); return 0; }
        FWowAuctionSale Sale;
        Sale.StartBid = Positive(S, 1, 0, 2000000000);
        Sale.Buyout = Positive(S, 2, 0, 2000000000);
        if (Sale.Buyout) Sale.Buyout = FMath::Max(Sale.Buyout, Sale.StartBid);
        Sale.Duration = Duration(S, 3);
        Sale.StackSize = Positive(S, 4, uint32(FMath::Max(0, Item->GetStackCount())), FMath::Max(1u, T->MaxStack));
        Sale.Total = Positive(S, 5, 1);
        Sale.Sources = SellSources(S, *Item, *T);
        uint64 Count = 0;
        for (const auto& Source : Sale.Sources) Count += Source.Count;
        if (Count < uint64(Sale.Total) * Sale.StackSize) AuctionUiError(S, TEXT("ERR_AUCTION_ENOUGH_ITEMS"));
        else N->PacketHandler.StartAuctionSale(MoveTemp(Sale));
        return 0;
    });
    Register(L, "CancelSell", [](lua_State* S) -> int
    {
        if (auto* H = Handler(S); H && H->Auction.PendingAction == EWowAuctionAction::Sell && H->Auction.Sale.Total > 1)
        {
            H->Auction.Sale.Total = H->Auction.Sale.Completed + 1;
            H->OnAuctionEvent.Broadcast(TEXT("AUCTION_MULTISELL_FAILURE"));
        }
        return 0;
    });
    Register(L, "SetAuctionsTabShowing", [](lua_State* S) -> int
    {
        if (auto* H = Handler(S)) H->Auction.bAuctionsTabShowing = lua_toboolean(S, 1) != 0;
        return 0;
    });
}
#else
void WowLuaApi::RegisterAuctionApi(lua_State*) {}
void WowLuaApi::UpdateAuction(lua_State*) {}
#endif
