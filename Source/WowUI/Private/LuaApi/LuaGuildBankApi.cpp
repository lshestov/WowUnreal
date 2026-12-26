#include "LuaApiRegistry.h"
#include "HAL/PlatformTime.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"
#include "WowFrameManager.h"
#include "WowGuildEmblem.h"
#include "WowLuaVM.h"
#include "WowMacros.h"
#include "WowMultiLineEditBox.h"

struct FWowGuildBankUiView
{
    struct FItemCursor
    {
        uint64 BankGuid;
        uint8 Tab;
        uint8 Slot;
        uint32 Count;
        uint32 SlotRevision;
    };

    TOptional<FItemCursor> ItemCursor;
    uint64 ShownGuid = 0;
    uint32 Revision = 0;
    uint64 Money = 0;
    uint32 MoneyAllowanceRevision = 0;
    uint32 TextRevision[FWowPacketHandler::GuildBankMaxTabs] = {};
    uint8 Tab = 0;
    bool bClosing = false;
    TSet<uint32> PendingTemplates;
    TSet<uint32> PendingLogTemplates;
    TSet<uint64> PendingLogNames;
    uint32 LogRevision = 0;
    bool bRefreshingLog = false;
};

#if __has_include("lua.h")
extern "C" {
#include "lauxlib.h"
#include "lua.h"
}

namespace
{
constexpr int32 GuildBankTabCount = FWowPacketHandler::GuildBankMaxTabs;
constexpr int32 GuildBankSlotCount = FWowPacketHandler::GuildBankMaxSlots;
constexpr int32 GuildBankTabNameBytes = 16;
constexpr int32 GuildBankTabTextBytes = 500;
constexpr const TCHAR* DefaultGuildBankIcon = TEXT("Interface\\Icons\\INV_Misc_QuestionMark");

void RegisterGuildBankFunction(lua_State* L, const char* Name, lua_CFunction Function)
{
    lua_pushcfunction(L, Function);
    lua_setglobal(L, Name);
}

const FWowPlayerEntity* LocalGuildBankPlayer(const FWowLuaContext* Context)
{
    return Context && Context->EntityManager ? Context->EntityManager->GetLocalPlayer() : nullptr;
}

const FWowPacketHandler* GuildBankPackets(const FWowLuaContext* Context)
{
    return Context && Context->ConnectionManager ? &Context->ConnectionManager->PacketHandler : nullptr;
}

FWowGuildBankUiView& GuildBankView(FWowLuaContext& Context)
{
    if (!Context.GuildBankUi) Context.GuildBankUi = MakeShared<FWowGuildBankUiView>();
    return *Context.GuildBankUi;
}

int32 GuildBankIndex(lua_State* L, int32 Argument, int32 Count)
{
    const lua_Number Value = luaL_checknumber(L, Argument);
    return Value >= 1 && Value <= Count && Value == int32(Value) ? int32(Value) - 1 : INDEX_NONE;
}

TOptional<FString> GuildBankInput(lua_State* L, int32 Argument, int32 MaxBytes)
{
    size_t Bytes = 0;
    const char* Input = luaL_checklstring(L, Argument, &Bytes);
    if (Bytes > size_t(MaxBytes) || size_t(FCStringAnsi::Strlen(Input)) != Bytes) return {};
    if (!Bytes) return FString();
    const FUTF8ToTCHAR Value(Input, int32(Bytes));
    return FString(Value.Length(), Value.Get());
}

bool IsGuildBankPurchaseTab(const FWowLuaContext* Context, const FWowPacketHandler& Packets, int32 Tab)
{
    const auto* Player = LocalGuildBankPlayer(Context);
    return Player && Player->GetField(PlayerField::GUILD_ID) && Player->GetField(PlayerField::GUILD_RANK) == 0
        && Tab == Packets.GuildBankTabs && Packets.GetGuildBankTabCost() != 0;
}

void PushGuildBankString(lua_State* L, const FString& Value)
{
    lua_pushstring(L, TCHAR_TO_UTF8(*Value));
}

void PushGuildBankAllowance(lua_State* L, uint32 Allowance)
{
    lua_pushnumber(L, Allowance == MAX_uint32 ? -1.0 : double(Allowance));
}

void ShowGuildBankError(FWowLuaContext& Context, const TCHAR* Key)
{
    if (Context.EventSystem)
        Context.EventSystem->FireEvent(TEXT("UI_ERROR_MESSAGE"), {Context.EventSystem->ResolveText(Key)});
}

const FWowGuildBankItem* GuildBankItemAt(const FWowPacketHandler* Packets, int32 Tab, int32 Slot)
{
    if (!Packets || !Packets->GuildBankOpen || Tab == INDEX_NONE || Slot == INDEX_NONE ||
        !Packets->CanViewGuildBankTab(uint8(Tab)) || !Packets->GuildBankTabLoaded[Tab]) return nullptr;
    return Packets->GuildBankItems[Tab].Find(uint8(Slot));
}

using EItemMove = FWowPacketHandler::EGuildBankWithdrawal;

void NotifyGuildBankItemMove(FWowLuaContext& Context, EItemMove Result, const TCHAR* InvalidDestinationError = TEXT("ERR_WRONG_BAG_TYPE"))
{
    switch (Result)
    {
    case EItemMove::Denied: ShowGuildBankError(Context, TEXT("ERR_GUILD_PERMISSIONS")); break;
    case EItemMove::LimitReached: ShowGuildBankError(Context, TEXT("ERR_GUILD_WITHDRAW_LIMIT")); break;
    case EItemMove::InvalidDestination: ShowGuildBankError(Context, InvalidDestinationError); break;
    case EItemMove::Sent:
        if (Context.EventSystem) Context.EventSystem->FireEvent(TEXT("GUILDBANK_ITEM_LOCK_CHANGED"));
        break;
    default: break;
    }
}

void HoldGuildBankItem(FWowLuaContext& Context, int32 Tab, int32 Slot, uint32 Count)
{
    const auto* Packets = GuildBankPackets(&Context);
    const auto* Item = GuildBankItemAt(Packets, Tab, Slot);
    if (!Item || !Item->Count || Count > Item->Count || Packets->IsGuildBankItemLocked(uint8(Tab), uint8(Slot))) return;
    if (Context.ConnectionManager->GetState() != EWowSessionState::WorldInGame || Context.ConnectionManager->HasCursorPayload() ||
        Context.ConnectionManager->HasPendingItemSpell() || Context.ConnectionManager->HasPendingWorldItemSpell() ||
        Context.ConnectionManager->IsRepairMode()) return;
    auto& View = GuildBankView(Context);
    if (View.ItemCursor) return;
    View.ItemCursor = FWowGuildBankUiView::FItemCursor{
        Packets->GuildBankGuid, uint8(Tab), uint8(Slot), Count == Item->Count ? 0u : Count,
        Packets->GuildBankSlotRevision[Tab][Slot]};
    if (Context.EventSystem) Context.EventSystem->FireEvent(TEXT("GUILDBANK_ITEM_LOCK_CHANGED"));
}

int32 GuildLogTab(lua_State* L)
{
    return GuildBankIndex(L, 1, GuildBankTabCount + 1);
}

const FWowPacketHandler::FGuildBankTransaction* GuildLogRow(const FWowPacketHandler* Packets, int32 Tab, int32 Index)
{
    if (!Packets || Tab == INDEX_NONE || !Packets->CanReadGuildBankLog(uint8(Tab))) return nullptr;
    const auto& Rows = Packets->GuildBankTransactions[Tab];
    return Rows.IsValidIndex(Index) ? &Rows[Index] : nullptr;
}

void PushGuildLogName(lua_State* L, FWowLuaContext& Context, const FWowPacketHandler& Packets, uint64 Guid)
{
    if (const auto* Name = Packets.PlayerNameCache.Find(Guid))
        PushGuildBankString(L, *Name);
    else
    {
        GuildBankView(Context).PendingLogNames.Add(Guid);
        lua_pushnil(L);
    }
}

void PushGuildLogAge(lua_State* L, uint32 Seconds)
{
    const uint32 Days = Seconds / 86400;
    lua_pushinteger(L, Days / 365);
    lua_pushinteger(L, (Days % 365) / 30);
    lua_pushinteger(L, (Days % 365) % 30);
    lua_pushinteger(L, (Seconds / 3600) % 24);
}

void HideGuildBankPanel(FWowLuaContext& Context)
{
    auto& View = GuildBankView(Context);
    View.ItemCursor.Reset();
    if (!View.ShownGuid) return;
    if (Context.ConnectionManager && Context.ConnectionManager->HasGuildBankMoneyCursor())
        Context.ConnectionManager->ClearCursorPayload();
    View.ShownGuid = 0;
    View.Tab = 0;
    View.PendingTemplates.Reset();
    View.PendingLogTemplates.Reset();
    View.PendingLogNames.Reset();
    TGuardValue<bool> Closing(View.bClosing, true);
    if (Context.EventSystem) Context.EventSystem->FireEvent(TEXT("GUILDBANKFRAME_CLOSED"));
}
}

const FWowGuildBankItem* WowLuaApi::GetGuildBankItemCursor(FWowLuaContext* Context, uint32& Count)
{
    if (!Context || !Context->GuildBankUi || !Context->GuildBankUi->ItemCursor) return nullptr;
    auto& Cursor = Context->GuildBankUi->ItemCursor;
    const auto* Packets = GuildBankPackets(Context);
    const auto* Item = GuildBankItemAt(Packets, Cursor->Tab, Cursor->Slot);
    if (!Item || Packets->GuildBankGuid != Cursor->BankGuid ||
        Packets->GuildBankSlotRevision[Cursor->Tab][Cursor->Slot] != Cursor->SlotRevision ||
        Context->ConnectionManager->GetState() != EWowSessionState::WorldInGame ||
        Packets->IsGuildBankItemLocked(Cursor->Tab, Cursor->Slot) ||
        Context->ConnectionManager->HasCursorPayload() || Context->ConnectionManager->HasPendingItemSpell() ||
        Context->ConnectionManager->HasPendingWorldItemSpell() || Context->ConnectionManager->IsRepairMode())
    {
        Cursor.Reset();
        return nullptr;
    }
    Count = Cursor->Count ? Cursor->Count : Item->Count;
    return Item;
}

void WowLuaApi::ClearGuildBankItemCursor(FWowLuaContext* Context)
{
    if (!Context || !Context->GuildBankUi || !Context->GuildBankUi->ItemCursor) return;
    Context->GuildBankUi->ItemCursor.Reset();
    if (Context->EventSystem) Context->EventSystem->FireEvent(TEXT("GUILDBANK_ITEM_LOCK_CHANGED"));
}

void WowLuaApi::AutoDepositGuildBankBagItem(FWowLuaContext& Context, const FWowItemEntity& Item, int32 Bag, int32 Slot)
{
    auto* Connection = Context.ConnectionManager;
    if (!Connection || !Context.GuildBankUi || !Context.GuildBankUi->ShownGuid ||
        Connection->GetState() != EWowSessionState::WorldInGame || Connection->HasCursorPayload() ||
        Bag < 0 || Bag > 4 || Slot < 1 || Slot > 36) return;
    auto& Packets = Connection->PacketHandler;
    if (Packets.GuildBankGuid != Context.GuildBankUi->ShownGuid) return;
    if (!Packets.ItemTemplates.Contains(Item.Entry))
    {
        Connection->RequestItemTemplate(Item.Entry);
        return;
    }
    if (const TCHAR* Error = Packets.GuildBankDepositItemError(Item))
    {
        ShowGuildBankError(Context, Error);
        return;
    }
    const auto Result = Connection->AutoDepositGuildBankItem(Context.GuildBankUi->Tab, uint8(Bag), uint8(Slot));
    NotifyGuildBankItemMove(Context, Result, TEXT("ERR_GUILD_BANK_FULL"));
}

bool WowLuaApi::PlaceGuildBankCursorInBag(FWowLuaContext* Context, int32 Bag, int32 Slot)
{
    if (!Context || !Context->GuildBankUi || !Context->GuildBankUi->ItemCursor) return false;
    uint32 Count = 0;
    if (GetGuildBankItemCursor(Context, Count) && Bag >= 0 && Bag <= 4 && Slot >= 1 && Slot <= 36)
    {
        const auto Cursor = *Context->GuildBankUi->ItemCursor;
        const auto Result = Context->ConnectionManager->WithdrawGuildBankItemToBag(Cursor.Tab, Cursor.Slot,
            uint8(Bag), uint8(Slot), Cursor.Count);
        if (Result == EItemMove::Sent) Context->GuildBankUi->ItemCursor.Reset();
        NotifyGuildBankItemMove(*Context, Result);
    }
    return true;
}

void WowLuaApi::RegisterGuildBankApi(lua_State* L)
{
    RegisterGuildBankFunction(L, "GetNumGuildBankTabs", [](lua_State* S) -> int {
        const auto* Packets = GuildBankPackets(GetContext(S));
        lua_pushinteger(S, Packets ? Packets->GuildBankTabs : 0);
        return 1;
    });
    RegisterGuildBankFunction(L, "GetGuildBankTabInfo", [](lua_State* S) -> int {
        const int32 Tab = GuildBankIndex(S, 1, GuildBankTabCount);
        const auto* Context = GetContext(S);
        const auto* Packets = GuildBankPackets(Context);
        const auto* Player = LocalGuildBankPlayer(Context);
        const bool bHasMetadata = Packets && Player && Player->GetField(PlayerField::GUILD_ID) &&
            Packets->GuildBankTabNames.IsValidIndex(Tab);
        const bool bCanView = bHasMetadata && Packets->CanViewGuildBankTab(uint8(Tab));
        const uint32 Rank = Player ? Player->GetField(PlayerField::GUILD_RANK) : MAX_uint32;
        if (bHasMetadata)
        {
            const auto& Metadata = Packets->GuildBankTabNames[Tab];
            PushGuildBankString(S, Metadata.Name);
            FString Icon = Metadata.Icon.IsEmpty() ? DefaultGuildBankIcon : Metadata.Icon;
            if (!Icon.Contains(TEXT("\\")) && !Icon.Contains(TEXT("/"))) Icon = TEXT("Interface\\Icons\\") + Icon;
            PushGuildBankString(S, Icon);
        }
        else
        {
            lua_pushnil(S);
            lua_pushnil(S);
        }
        if (bCanView) lua_pushinteger(S, 1); else lua_pushnil(S);
        if (bCanView && (Packets->GuildBankMemberAccess.TabRights[Tab] & 2)) lua_pushinteger(S, 1); else lua_pushnil(S);
        const uint32 Remaining = !bCanView ? 0 : Packets->GuildBankTabLoaded[Tab]
            ? Packets->GuildBankRemainingWithdraw[Tab] : Packets->GuildBankMemberAccess.TabSlots[Tab];
        const uint32 Limit = bCanView && Packets->GuildRankAccess.IsValidIndex(Rank)
            ? Packets->GuildRankAccess[Rank].TabSlots[Tab] : Remaining;
        PushGuildBankAllowance(S, Limit);
        PushGuildBankAllowance(S, Remaining);
        return 6;
    });
    RegisterGuildBankFunction(L, "GetCurrentGuildBankTab", [](lua_State* S) -> int {
        auto* Context = GetContext(S);
        lua_pushinteger(S, Context && Context->GuildBankUi ? Context->GuildBankUi->Tab + 1 : 1);
        return 1;
    });
    RegisterGuildBankFunction(L, "SetCurrentGuildBankTab", [](lua_State* S) -> int {
        const int32 Tab = GuildBankIndex(S, 1, GuildBankTabCount);
        auto* Context = GetContext(S);
        const auto* Packets = GuildBankPackets(Context);
        if (Packets && Tab != INDEX_NONE && (Packets->CanViewGuildBankTab(uint8(Tab))
            || IsGuildBankPurchaseTab(Context, *Packets, Tab)))
        {
            auto& View = GuildBankView(*Context);
            if (View.Tab != Tab) View.PendingTemplates.Reset();
            View.Tab = uint8(Tab);
        }
        return 0;
    });
    RegisterGuildBankFunction(L, "QueryGuildBankTab", [](lua_State* S) -> int {
        const int32 Tab = GuildBankIndex(S, 1, GuildBankTabCount);
        auto* Context = GetContext(S);
        if (Context && Context->ConnectionManager && Tab != INDEX_NONE)
            Context->ConnectionManager->QueryGuildBankTab(uint8(Tab));
        return 0;
    });
    RegisterGuildBankFunction(L, "GetGuildBankItemInfo", [](lua_State* S) -> int {
        const int32 Tab = GuildBankIndex(S, 1, GuildBankTabCount);
        const int32 Slot = GuildBankIndex(S, 2, GuildBankSlotCount);
        auto* Context = GetContext(S);
        const auto* Packets = GuildBankPackets(Context);
        const auto* Item = GuildBankItemAt(Packets, Tab, Slot);
        if (Item)
        {
            auto& View = GuildBankView(*Context);
            if (View.Tab == Tab && !Packets->ItemTemplates.Contains(Item->ItemId))
                View.PendingTemplates.Add(Item->ItemId);
            PushGuildBankString(S, ItemIconForUi(Context, Item->ItemId));
        }
        else lua_pushnil(S);
        lua_pushinteger(S, Item ? Item->Count : 0);
        uint32 CursorCount = 0;
        const auto* View = Context && Context->GuildBankUi ? Context->GuildBankUi.Get() : nullptr;
        const bool bHeld = Item && View && View->ItemCursor && View->ItemCursor->Tab == Tab && View->ItemCursor->Slot == Slot &&
            GetGuildBankItemCursor(Context, CursorCount);
        if (bHeld || (Packets && Tab != INDEX_NONE && Slot != INDEX_NONE && Packets->IsGuildBankItemLocked(uint8(Tab), uint8(Slot))))
            lua_pushinteger(S, 1);
        else lua_pushnil(S);
        return 3;
    });
    RegisterGuildBankFunction(L, "WowGuildBankSlotIdentity", [](lua_State* S) -> int {
        const int32 Tab = GuildBankIndex(S, 1, GuildBankTabCount);
        const int32 Slot = GuildBankIndex(S, 2, GuildBankSlotCount);
        const auto* Packets = GuildBankPackets(GetContext(S));
        if (!Packets || Tab == INDEX_NONE || Slot == INDEX_NONE || !Packets->CanViewGuildBankTab(uint8(Tab)) ||
            !Packets->GuildBankTabLoaded[Tab]) return 0;
        // Encode occupancy in the low bit, leaving a distinct revision even for a loaded empty slot.
        const double Occupied = Packets->GuildBankItems[Tab].Contains(uint8(Slot)) ? 1.0 : 0.0;
        lua_pushnumber(S, 2.0 * Packets->GuildBankSlotRevision[Tab][Slot] + Occupied);
        return 1;
    });
    RegisterGuildBankFunction(L, "AutoStoreGuildBankItem", [](lua_State* S) -> int {
        const int32 Tab = GuildBankIndex(S, 1, GuildBankTabCount);
        const int32 Slot = GuildBankIndex(S, 2, GuildBankSlotCount);
        auto* Context = GetContext(S);
        if (!Context || !Context->ConnectionManager || Tab == INDEX_NONE || Slot == INDEX_NONE) return 0;
        if (!Context->GuildBankUi || !Context->GuildBankUi->ItemCursor)
            NotifyGuildBankItemMove(*Context, Context->ConnectionManager->WithdrawGuildBankItem(uint8(Tab), uint8(Slot)));
        return 0;
    });
    RegisterGuildBankFunction(L, "PickupGuildBankItem", [](lua_State* S) -> int {
        const int32 Tab = GuildBankIndex(S, 1, GuildBankTabCount);
        const int32 Slot = GuildBankIndex(S, 2, GuildBankSlotCount);
        auto* Context = GetContext(S);
        const auto* Packets = GuildBankPackets(Context);
        if (!Packets || Tab == INDEX_NONE || Slot == INDEX_NONE) return 0;

        uint32 Count = 0;
        if (Context->GuildBankUi && Context->GuildBankUi->ItemCursor)
        {
            if (!GetGuildBankItemCursor(Context, Count)) return 0;
            const auto Cursor = *Context->GuildBankUi->ItemCursor;
            if (Cursor.Tab == Tab && Cursor.Slot == Slot)
            {
                ClearGuildBankItemCursor(Context);
                return 0;
            }
            const auto Result = Context->ConnectionManager->MoveGuildBankItem(Cursor.Tab, Cursor.Slot,
                uint8(Tab), uint8(Slot), Cursor.Count);
            if (Result == EItemMove::Sent) Context->GuildBankUi->ItemCursor.Reset();
            NotifyGuildBankItemMove(*Context, Result, TEXT("ERR_CANT_STACK"));
            return 0;
        }
        auto& Connection = *Context->ConnectionManager;
        const auto* Item = Connection.GetCursorItem();
        if (!Item)
        {
            HoldGuildBankItem(*Context, Tab, Slot, 0);
            return 0;
        }
        if (IsSocketingItemLocked(Context, Item->Guid)) return 0;
        if (!Packets->ItemTemplates.Contains(Item->Entry))
        {
            Connection.RequestItemTemplate(Item->Entry);
            return 0;
        }
        if (const TCHAR* Error = Packets->GuildBankDepositItemError(*Item))
        {
            ShowGuildBankError(*Context, Error);
            return 0;
        }
        uint8 WireBag = 0, WireSlot = 0;
        if (!Connection.FindCarriedItemPosition(Item->Guid, WireBag, WireSlot)) return 0;
        const uint8 Bag = WireBag == 255 ? 0 : WireBag - 18;
        const uint8 BagSlot = WireBag == 255 ? WireSlot - 22 : WireSlot + 1;
        Count = Connection.GetCursorItemCount();
        const auto Result = Connection.DepositGuildBankItemFromBag(uint8(Tab), uint8(Slot), Bag, BagSlot,
            Count == uint32(Item->GetStackCount()) ? 0 : Count);
        if (Result == EItemMove::Sent) Connection.ClearCursorPayload();
        NotifyGuildBankItemMove(*Context, Result);
        return 0;
    });
    RegisterGuildBankFunction(L, "SplitGuildBankItem", [](lua_State* S) -> int {
        const int32 Tab = GuildBankIndex(S, 1, GuildBankTabCount);
        const int32 Slot = GuildBankIndex(S, 2, GuildBankSlotCount);
        const lua_Number Count = luaL_checknumber(S, 3);
        if (auto* Context = GetContext(S); Context && Count >= 1 && Count <= MAX_uint32 && Count == uint32(Count))
            HoldGuildBankItem(*Context, Tab, Slot, uint32(Count));
        return 0;
    });
    RegisterGuildBankFunction(L, "GetGuildBankItemLink", [](lua_State* S) -> int {
        const int32 Tab = GuildBankIndex(S, 1, GuildBankTabCount);
        const int32 Slot = GuildBankIndex(S, 2, GuildBankSlotCount);
        auto* Context = GetContext(S);
        const auto* Item = GuildBankItemAt(GuildBankPackets(Context), Tab, Slot);
        if (!Item) return 0;
        PushGuildBankString(S, ItemLinkForUi(Context, *Item));
        return 1;
    });
    RegisterGuildBankFunction(L, "GetGuildBankMoney", [](lua_State* S) -> int {
        const auto* Packets = GuildBankPackets(GetContext(S));
        lua_pushnumber(S, Packets && Packets->GuildBankOpen ? double(Packets->GuildBankMoney) : 0.0);
        return 1;
    });
    RegisterGuildBankFunction(L, "DepositGuildBankMoney", [](lua_State* S) -> int {
        const lua_Number Amount = luaL_checknumber(S, 1);
        auto* Context = GetContext(S);
        if (!Context || !Context->ConnectionManager || !(Amount > 0 && Amount <= MAX_uint32)
            || Amount != uint32(Amount)) return 0;
        if (Context->ConnectionManager->DepositGuildBankMoney(uint32(Amount))
            == FWowPacketHandler::EGuildBankDeposit::InsufficientFunds)
            ShowGuildBankError(*Context, TEXT("ERR_NOT_ENOUGH_MONEY"));
        return 0;
    });
    RegisterGuildBankFunction(L, "CanWithdrawGuildBankMoney", [](lua_State* S) -> int {
        const auto* Packets = GuildBankPackets(GetContext(S));
        if (Packets && Packets->CanWithdrawGuildBankMoney()) lua_pushnumber(S, 1);
        else lua_pushnil(S);
        return 1;
    });
    RegisterGuildBankFunction(L, "WithdrawGuildBankMoney", [](lua_State* S) -> int {
        const lua_Number Amount = luaL_checknumber(S, 1);
        auto* Context = GetContext(S);
        if (!Context || !Context->ConnectionManager || !(Amount > 0 && Amount <= MAX_uint32)
            || Amount != uint32(Amount)) return 0;
        using EResult = FWowPacketHandler::EGuildBankMoneyWithdrawal;
        switch (Context->ConnectionManager->WithdrawGuildBankMoney(uint32(Amount)))
        {
        case EResult::Denied: ShowGuildBankError(*Context, TEXT("ERR_GUILD_PERMISSIONS")); break;
        case EResult::LimitReached: ShowGuildBankError(*Context, TEXT("ERR_GUILD_WITHDRAW_LIMIT")); break;
        case EResult::InsufficientFunds: ShowGuildBankError(*Context, TEXT("ERR_GUILD_NOT_ENOUGH_MONEY")); break;
        case EResult::WalletFull: ShowGuildBankError(*Context, TEXT("ERR_TOO_MUCH_GOLD")); break;
        default: break;
        }
        return 0;
    });
    RegisterGuildBankFunction(L, "GetGuildTabardFileNames", [](lua_State* S) -> int {
        const auto* Context = GetContext(S);
        const auto* Packets = GuildBankPackets(Context);
        const auto* Player = LocalGuildBankPlayer(Context);
        const auto* Guild = Packets && Player ? Packets->Guilds.Find(Player->GetField(PlayerField::GUILD_ID)) : nullptr;
        if (!Guild) return 0;
        const FWowGuildEmblem Emblem{Guild->Emblem[0], Guild->Emblem[1], Guild->Emblem[2], Guild->Emblem[3], Guild->Emblem[4]};
        if (!Emblem.Valid()) return 0;
        const auto Upper = Emblem.Textures(true);
        const auto Lower = Emblem.Textures(false);
        for (int32 Index = 0; Index < Upper.Num(); ++Index)
        {
            PushGuildBankString(S, Upper[Index]);
            PushGuildBankString(S, Lower[Index]);
        }
        return 6;
    });
    RegisterGuildBankFunction(L, "CloseGuildBankFrame", [](lua_State* S) -> int {
        auto* Context = GetContext(S);
        if (!Context || !Context->ConnectionManager || GuildBankView(*Context).bClosing) return 0;
        const bool bHadBank = Context->ConnectionManager->PacketHandler.GuildBankGuid != 0;
        Context->ConnectionManager->CloseGuildBank();
        if (bHadBank) Context->ConnectionManager->SendRawPacket(WowOpcode::MSG_GUILD_PERMISSIONS, {});
        HideGuildBankPanel(*Context);
        return 0;
    });

    RegisterGuildBankFunction(L, "QueryGuildBankLog", [](lua_State* S) -> int {
        auto* Context = GetContext(S);
        const int32 Tab = GuildLogTab(S);
        if (Tab != INDEX_NONE && Context && Context->ConnectionManager
            && Context->ConnectionManager->GetState() == EWowSessionState::WorldInGame)
        {
            auto& View = GuildBankView(*Context);
            auto& Packets = Context->ConnectionManager->PacketHandler;
            const auto& Requested = Packets.GuildBankLogRequestedAt[Tab];
            const uint32 Revision = Packets.GuildBankLogRefreshRevision[Tab];
            // Repainting a tab can ask for its journal again without any bank change.
            if (View.bRefreshingLog && Requested && *Requested == Revision) return 0;
            Packets.RequestGuildBankLog(uint8(Tab));
        }
        return 0;
    });
    RegisterGuildBankFunction(L, "GetNumGuildBankTransactions", [](lua_State* S) -> int {
        const auto* Packets = GuildBankPackets(GetContext(S));
        const int32 Tab = GuildBankIndex(S, 1, GuildBankTabCount);
        lua_pushinteger(S, Packets && Tab != INDEX_NONE && Packets->CanReadGuildBankLog(uint8(Tab))
            ? Packets->GuildBankTransactions[Tab].Num() : 0);
        return 1;
    });
    RegisterGuildBankFunction(L, "GetNumGuildBankMoneyTransactions", [](lua_State* S) -> int {
        const auto* Packets = GuildBankPackets(GetContext(S));
        constexpr uint8 Tab = FWowPacketHandler::GuildBankMoneyLog;
        lua_pushinteger(S, Packets && Packets->CanReadGuildBankLog(Tab) ? Packets->GuildBankTransactions[Tab].Num() : 0);
        return 1;
    });
    RegisterGuildBankFunction(L, "GetGuildBankTransaction", [](lua_State* S) -> int {
        auto* Context = GetContext(S);
        const auto* Packets = GuildBankPackets(Context);
        const int32 Tab = GuildBankIndex(S, 1, GuildBankTabCount);
        const auto* Row = GuildLogRow(Packets, Tab, GuildBankIndex(S, 2, MAX_uint8));
        if (!Row) return 0;
        lua_pushstring(S, Row->Type == 1 ? "deposit" : Row->Type == 2 ? "withdraw" : "move");
        PushGuildLogName(S, *Context, *Packets, Row->Player);
        if (!Packets->ItemTemplates.Contains(Row->ItemOrMoney))
            GuildBankView(*Context).PendingLogTemplates.Add(Row->ItemOrMoney);
        PushGuildBankString(S, ItemLinkForUi(Context, Row->ItemOrMoney));
        lua_pushinteger(S, Row->Count);
        lua_pushinteger(S, Tab + 1);
        lua_pushinteger(S, Row->Destination + 1);
        PushGuildLogAge(S, Row->Seconds);
        return 10;
    });
    RegisterGuildBankFunction(L, "GetGuildBankMoneyTransaction", [](lua_State* S) -> int {
        auto* Context = GetContext(S);
        const auto* Packets = GuildBankPackets(Context);
        const auto* Row = GuildLogRow(Packets, FWowPacketHandler::GuildBankMoneyLog, GuildBankIndex(S, 1, MAX_uint8));
        if (!Row) return 0;
        const char* Type = "repair";
        switch (Row->Type)
        {
        case 4: Type = "deposit"; break;
        case 5: Type = "withdraw"; break;
        case 8: Type = "withdrawForTab"; break;
        case 9: Type = "buyTab"; break;
        }
        lua_pushstring(S, Type);
        PushGuildLogName(S, *Context, *Packets, Row->Player);
        lua_pushnumber(S, Row->ItemOrMoney);
        PushGuildLogAge(S, Row->Seconds);
        return 7;
    });

    RegisterGuildBankFunction(L, "CanEditGuildTabInfo", [](lua_State* S) -> int {
        const int32 Tab = GuildBankIndex(S, 1, GuildBankTabCount);
        const auto* Packets = GuildBankPackets(GetContext(S));
        if (Packets && Tab != INDEX_NONE && Packets->CanEditGuildBankText(uint8(Tab))) lua_pushinteger(S, 1);
        else lua_pushnil(S);
        return 1;
    });
    RegisterGuildBankFunction(L, "GetGuildBankTabCost", [](lua_State* S) -> int {
        const auto* Packets = GuildBankPackets(GetContext(S));
        const uint32 Cost = Packets ? Packets->GetGuildBankTabCost() : 0;
        if (Cost) lua_pushnumber(S, Cost);
        else lua_pushnil(S);
        return 1;
    });
    RegisterGuildBankFunction(L, "WowCanBuyGuildBankTab", [](lua_State* S) -> int {
        const auto* Packets = GuildBankPackets(GetContext(S));
        lua_pushboolean(S, Packets && Packets->CanBuyGuildBankTab());
        return 1;
    });
    RegisterGuildBankFunction(L, "BuyGuildBankTab", [](lua_State* S) -> int {
        auto* Context = GetContext(S);
        const auto* Packets = GuildBankPackets(Context);
        if (!Packets || !IsGuildBankPurchaseTab(Context, *Packets, Packets->GuildBankTabs)) return 0;
        if (LocalGuildBankPlayer(Context)->GetCoinage() < Packets->GetGuildBankTabCost())
            ShowGuildBankError(*Context, TEXT("ERR_NOT_ENOUGH_MONEY"));
        else Context->ConnectionManager->BuyGuildBankTab();
        return 0;
    });
    RegisterGuildBankFunction(L, "SetGuildBankTabInfo", [](lua_State* S) -> int {
        const int32 Tab = GuildBankIndex(S, 1, GuildBankTabCount);
        const auto Name = GuildBankInput(S, 2, GuildBankTabNameBytes);
        auto* Context = GetContext(S);
        const auto* Packets = GuildBankPackets(Context);
        if (!Packets || Tab == INDEX_NONE || !Packets->CanEditGuildBankTabInfo(uint8(Tab))) return 0;
        if (!Name || Name->TrimStartAndEnd().IsEmpty() || Name->Contains(TEXT("|")))
        {
            ShowGuildBankError(*Context, TEXT("ERR_NAME_INVALID"));
            return 0;
        }
        FString Icon = Packets->GuildBankTabNames[Tab].Icon;
        if (Icon.IsEmpty()) Icon = DefaultGuildBankIcon;
        if (!lua_isnoneornil(S, 3))
        {
            const auto& Icons = FWowMacros::ItemIcons(S);
            const int32 Index = GuildBankIndex(S, 3, Icons.Num());
            if (Index == INDEX_NONE) return 0;
            Icon = Icons[Index];
        }
        lua_pushboolean(S, Context->ConnectionManager->SetGuildBankTabInfo(uint8(Tab), *Name, Icon));
        return 1;
    });
    RegisterGuildBankFunction(L, "QueryGuildBankText", [](lua_State* S) -> int {
        const int32 Tab = GuildBankIndex(S, 1, GuildBankTabCount);
        auto* Context = GetContext(S);
        if (Context && Context->ConnectionManager && Tab != INDEX_NONE)
            Context->ConnectionManager->QueryGuildBankText(uint8(Tab));
        return 0;
    });
    RegisterGuildBankFunction(L, "GetGuildBankText", [](lua_State* S) -> int {
        const int32 Tab = GuildBankIndex(S, 1, GuildBankTabCount);
        const auto* Packets = GuildBankPackets(GetContext(S));
        const FString* Text = Packets && Tab != INDEX_NONE ? Packets->GetGuildBankText(uint8(Tab)) : nullptr;
        if (Text) PushGuildBankString(S, *Text);
        else lua_pushnil(S);
        return 1;
    });
    RegisterGuildBankFunction(L, "SetGuildBankText", [](lua_State* S) -> int {
        const int32 Tab = GuildBankIndex(S, 1, GuildBankTabCount);
        const auto Text = GuildBankInput(S, 2, GuildBankTabTextBytes);
        auto* Context = GetContext(S);
        const auto* Packets = GuildBankPackets(Context);
        if (!Packets || Tab == INDEX_NONE || !Packets->CanEditGuildBankText(uint8(Tab))) return 0;
        if (!Text || Text->Contains(TEXT("|")))
        {
            ShowGuildBankError(*Context, TEXT("ERR_GUILD_INTERNAL"));
            return 0;
        }
        lua_pushboolean(S, Context->ConnectionManager->SetGuildBankText(uint8(Tab), *Text));
        return 1;
    });
    RegisterGuildBankFunction(L, "WowGuildBankSetTextEditable", [](lua_State* S) -> int {
        const auto* Context = GetContext(S);
        if (!Context || !Context->FrameManager) return 0;
        const int64 Handle = Context->FrameManager->FindFrame(TEXT("GuildBankTabInfoEditBox"));
        if (auto* Widget = Context->FrameManager->GetMultiLineEditBoxWidget(Handle))
            Widget->SetIsReadOnly(!lua_toboolean(S, 1));
        return 0;
    });
}

int WowLuaApi::SetGuildBankItemTooltip(lua_State* L)
{
    const int32 Tab = GuildBankIndex(L, 2, GuildBankTabCount);
    const int32 Slot = GuildBankIndex(L, 3, GuildBankSlotCount);
    auto* Context = GetContext(L);
    ShowGuildBankItemTooltip(L, GuildBankItemAt(GuildBankPackets(Context), Tab, Slot));
    return 0;
}

void WowLuaApi::UpdateGuildBank(lua_State* L)
{
    auto* Context = GetContext(L);
    const auto* Packets = GuildBankPackets(Context);
    if (!Packets || !Context->EventSystem || (!Context->GuildBankUi && !Packets->GuildBankOpen)) return;

    if (Context->ConnectionManager->GetState() == EWowSessionState::WorldInGame)
    {
        if (Context->ConnectionManager->HasGuildBankMoneyCursor() && !Context->ConnectionManager->GetGuildBankCursorMoney())
            Context->ConnectionManager->ClearCursorPayload();
        using EFailure = FWowPacketHandler::EGuildBankWithdrawalFailure;
        const auto Failure = Context->ConnectionManager->PacketHandler.PollGuildBankWithdrawalFailure(FPlatformTime::Seconds());
        if (Failure == EFailure::InventoryFull) ShowGuildBankError(*Context, TEXT("ERR_INV_FULL"));
        else if (Failure == EFailure::Unconfirmed) ShowGuildBankError(*Context, TEXT("ERR_GUILD_INTERNAL"));
        if (Context->ConnectionManager->PacketHandler.PollGuildBankDepositUnconfirmed(FPlatformTime::Seconds()))
            ShowGuildBankError(*Context, TEXT("ERR_GUILD_INTERNAL"));
        if (Context->ConnectionManager->PacketHandler.PollGuildBankMoneyWithdrawalUnconfirmed(FPlatformTime::Seconds()))
            ShowGuildBankError(*Context, TEXT("ERR_GUILD_INTERNAL"));
    }
    auto& View = GuildBankView(*Context);
    const uint64 Guid = Packets->GuildBankOpen ? Packets->GuildBankGuid : 0;
    if (View.ShownGuid != Guid)
    {
        HideGuildBankPanel(*Context);
        if (!Guid) return;
        View.ShownGuid = Guid;
        View.Revision = Packets->GuildBankRevision;
        View.Money = Packets->GuildBankMoney;
        Context->EventSystem->FireEvent(TEXT("GUILDBANKFRAME_OPENED"));
    }
    if (!View.ShownGuid) return;

    for (int32 Tab = 0; Tab < GuildBankTabCount; ++Tab)
    {
        const uint32 Revision = Packets->GuildBankTextRevision[Tab];
        if (View.TextRevision[Tab] == Revision) continue;
        View.TextRevision[Tab] = Revision;
        Context->EventSystem->FireEventNumbers(TEXT("GUILDBANK_UPDATE_TEXT"), {double(Tab + 1)});
    }

    if (View.MoneyAllowanceRevision != Packets->GuildBankMoneyAllowanceRevision)
    {
        View.MoneyAllowanceRevision = Packets->GuildBankMoneyAllowanceRevision;
        Context->EventSystem->FireEvent(TEXT("GUILDBANK_UPDATE_WITHDRAWMONEY"));
    }

    if (View.Revision != Packets->GuildBankRevision)
    {
        View.Revision = Packets->GuildBankRevision;
        if (View.Money != Packets->GuildBankMoney)
        {
            View.Money = Packets->GuildBankMoney;
            Context->EventSystem->FireEvent(TEXT("GUILDBANK_UPDATE_MONEY"));
        }
        // Clear slots while permissions are unknown. Let FrameXML choose a different tab
        // only after the new access and metadata have arrived.
        if (!Packets->IsGuildBankRefreshing())
        {
            TGuardValue<bool> RefreshLog(View.bRefreshingLog, true);
            Context->EventSystem->FireEvent(TEXT("GUILDBANK_UPDATE_TABS"));
        }
        if (View.ShownGuid) Context->EventSystem->FireEvent(TEXT("GUILDBANKBAGSLOTS_CHANGED"));
    }

    bool bTemplateArrived = false;
    for (auto Pending = View.PendingTemplates.CreateIterator(); Pending; ++Pending)
    {
        if (Packets->ItemTemplates.Contains(*Pending))
        {
            Pending.RemoveCurrent();
            bTemplateArrived = true;
        }
    }
    if (bTemplateArrived) Context->EventSystem->FireEvent(TEXT("GUILDBANKBAGSLOTS_CHANGED"));

    bool bLogChanged = View.LogRevision != Packets->GuildBankLogRevision;
    if (bLogChanged)
    {
        View.LogRevision = Packets->GuildBankLogRevision;
        View.PendingLogNames.Reset();
        View.PendingLogTemplates.Reset();
    }
    for (auto Pending = View.PendingLogNames.CreateIterator(); Pending; ++Pending)
    {
        if (!Packets->PlayerNameCache.Contains(*Pending)) continue;
        Pending.RemoveCurrent();
        bLogChanged = true;
    }
    for (auto Pending = View.PendingLogTemplates.CreateIterator(); Pending; ++Pending)
    {
        if (!Packets->ItemTemplates.Contains(*Pending)) continue;
        Pending.RemoveCurrent();
        bLogChanged = true;
    }
    if (bLogChanged && View.ShownGuid)
    {
        TGuardValue<bool> RefreshLog(View.bRefreshingLog, true);
        Context->EventSystem->FireEvent(TEXT("GUILDBANKLOG_UPDATE"));
    }
}

void WowLuaApi::InstallGuildBankPanel(FWowLuaVM& Lua)
{
    Lua.ExecuteString(TEXT(R"LUA(
        if not GuildBankFrame then return end

        tinsert(UISpecialFrames, "GuildBankFrame")
        local function isPurchaseTab(tab)
            return tab <= MAX_GUILDBANK_TABS and tab == GetNumGuildBankTabs() + 1 and IsGuildLeader()
        end
        local function firstViewableTab()
            for tab=1,GetNumGuildBankTabs() do
                if select(3, GetGuildBankTabInfo(tab)) then return tab end
            end
        end

        local function slotButton(slot)
            local column = ceil(slot / NUM_SLOTS_PER_GUILDBANK_GROUP)
            local row = mod(slot - 1, NUM_SLOTS_PER_GUILDBANK_GROUP) + 1
            return _G["GuildBankColumn"..column.."Button"..row]
        end
        local paintedTab, paintedSlots, selectionGeneration = nil, {}, 0
        local slotIdentity = WowGuildBankSlotIdentity
        local function matchesPaint(self, tab, slot)
            return self:IsVisible() and GuildBankFrame.mode == "bank" and self:GetID() == slot
                and tab == paintedTab and paintedSlots[slot] ~= nil and paintedSlots[slot] == slotIdentity(tab, slot)
        end
        -- FrameXML reads the live slot on hover and caches the handler in UpdateTooltip.
        -- Hide a stale tooltip until the button has actually repainted the same item.
        local showItem, pendingHover = GuildBankItemButton_OnEnter
        GuildBankItemButton_OnEnter = function(self, ...)
            if self.guildBankSlot and not matchesPaint(self, GetCurrentGuildBankTab(), self:GetID()) then
                pendingHover = self
                if GameTooltip:GetOwner() == self then GameTooltip:Hide() end
                return
            end
            pendingHover = nil
            return showItem(self, ...)
        end
        local splitSource
        local updateBank = GuildBankFrame_Update
        GuildBankFrame_Update = function()
            local tab = GetCurrentGuildBankTab()
            local previousTab = paintedTab
            updateBank()
            paintedTab = nil
            wipe(paintedSlots)
            -- The stock update binds every button to the current tab on the same game thread.
            if GuildBankFrame.mode == "bank" and GuildBankFrame:IsVisible() and not GuildBankFrame.noViewableTabs
                and tab == GetCurrentGuildBankTab() then
                paintedTab = tab
                for slot=1,MAX_GUILDBANK_SLOTS_PER_TAB do paintedSlots[slot] = slotIdentity(tab, slot) end
            end
            if previousTab ~= paintedTab then selectionGeneration = selectionGeneration + 1 end
            if splitSource and (paintedTab ~= splitSource.tab or paintedSlots[splitSource.slot] ~= splitSource.identity) then
                -- A different member can replace a stack with another of exactly the same size.
                if StackSplitFrame.owner == slotButton(splitSource.slot) then StackSplitFrame:Hide() end
                splitSource = nil
            end
            if pendingHover and paintedTab and pendingHover:IsMouseOver() then
                GuildBankItemButton_OnEnter(pendingHover)
            end
        end
    )LUA") TEXT(R"LUA(
        for slot=1,MAX_GUILDBANK_SLOTS_PER_TAB do
            local button = slotButton(slot)
            local boundSlot = slot
            local press = {}
            button.guildBankSlot = true
            button.UpdateTooltip = GuildBankItemButton_OnEnter
            button:HookScript("OnLeave", function(self)
                if pendingHover == self then pendingHover = nil end
            end)

            local function snapshot()
                local identity = paintedSlots[boundSlot]
                local occupied = identity and mod(identity, 2) == 1
                return { tab = paintedTab, identity = identity, occupied = occupied, generation = selectionGeneration }
            end
            local function isCurrent(self, selection)
                -- A server update can arrive while a click or stack split is in progress.
                local tab = GetCurrentGuildBankTab()
                return tab == selection.tab and selection.generation == selectionGeneration
                    and selection.identity == paintedSlots[boundSlot] and matchesPaint(self, tab, boundSlot)
            end

            -- The controller sends a carried payload to OnReceiveDrag on mouse
            -- down, while a scripted click enters OnClick. Share the money path.
            local function handleMoney(cursorType, money)
                if cursorType == "money" then
                    DepositGuildBankMoney(money)
                elseif cursorType == "guildbankmoney" then
                    DropCursorMoney()
                else
                    return false
                end
                ClearCursor()
                return true
            end
            button:SetScript("OnMouseDown", function(self, mouseButton)
                press[mouseButton] = snapshot()
            end)
            button:SetScript("OnClick", function(self, mouseButton)
                local selection = press[mouseButton] or snapshot()
                press[mouseButton] = nil
                if not isCurrent(self, selection) then return end
                local tab = selection.tab
                if selection.occupied and HandleModifiedItemClick(GetGuildBankItemLink(tab, boundSlot)) then return end
                local cursorType, money = GetCursorInfo()
                if IsModifiedClick("SPLITSTACK") then
                    if not cursorType and selection.occupied then
                        local _, count, locked = GetGuildBankItemInfo(tab, boundSlot)
                        if not locked and count > 1 then
                            splitSource = selection
                            splitSource.slot = boundSlot
                            OpenStackSplitFrame(count, self, "BOTTOMLEFT", "TOPLEFT")
                        end
                    end
                elseif handleMoney(cursorType, money) then
                    return
                elseif mouseButton == "RightButton" then
                    if not cursorType and selection.occupied then AutoStoreGuildBankItem(tab, boundSlot) end
                elseif mouseButton == "LeftButton" then
                    PickupGuildBankItem(tab, boundSlot)
                end
            end)
            button:SetScript("OnDragStart", function(self)
                local selection = press.LeftButton or snapshot()
                press.LeftButton = nil
                if selection.occupied and isCurrent(self, selection) and not GetCursorInfo() then
                    PickupGuildBankItem(selection.tab, boundSlot)
                end
            end)
            button:SetScript("OnReceiveDrag", function(self)
                local selection = snapshot()
                if not isCurrent(self, selection) then return end
                local cursorType, money = GetCursorInfo()
                if not handleMoney(cursorType, money) and cursorType == "item" then
                    PickupGuildBankItem(selection.tab, boundSlot)
                end
            end)
            button.SplitStack = function(self, count)
                local selection = splitSource
                splitSource = nil
                if selection and selection.slot == boundSlot and isCurrent(self, selection) then
                    SplitGuildBankItem(selection.tab, boundSlot, count)
                end
            end
        end

    )LUA") TEXT(R"LUA(
        local notes = GuildBankTabInfoEditBox
        local function saveNotes()
            local tab = GetCurrentGuildBankTab()
            if notes.bankTab ~= tab or not CanEditGuildTabInfo(tab) or GetGuildBankText(tab) == nil then return end
            local draft = notes:GetText()
            if draft ~= notes.text and SetGuildBankText(tab, draft) then
                notes.text = draft
                notes:ClearFocus()
            end
        end
        function GuildBankFrame_UpdateTabInfo(tab)
            if not notes or GuildBankFrame.mode ~= "tabinfo" or tab ~= GetCurrentGuildBankTab() then return end
            local text = GetGuildBankText(tab)
            local editable = text ~= nil and CanEditGuildTabInfo(tab)
            -- A delayed response must not replace an in-progress edit on the same tab.
            if not editable or notes.bankTab ~= tab or notes:GetText() == notes.text then
                notes.bankTab = tab
                notes.text = text or ""
                -- Older realm data can contain 500 characters stored before the wire limit was applied.
                local limit = max(500, #notes.text)
                notes:SetMaxLetters(limit)
                notes:SetMaxBytes(limit)
                notes:SetText(notes.text)
            end
            WowGuildBankSetTextEditable(editable)
            if editable then GuildBankInfoSaveButton:Show() else
                GuildBankInfoSaveButton:Hide()
                notes:ClearFocus()
            end
        end
        if notes then
            GuildBankInfoSaveButton:SetScript("OnClick", saveNotes)
            GuildBankInfo:SetScript("OnHide", function()
                saveNotes()
                notes.bankTab = nil
                notes:ClearFocus()
            end)
            GuildBankPopupEditBox:SetMaxBytes(16)
            GuildBankPopupOkayButton_OnClick = function()
                local tab = GetCurrentGuildBankTab()
                local name = GuildBankPopupEditBox:GetText()
                if not name:find("%S") then name = format(GUILDBANK_TAB_NUMBER, tab) end
                if SetGuildBankTabInfo(tab, name, GuildBankPopupFrame.selectedIcon) then GuildBankPopupFrame:Hide() end
            end
        end

        local selectTab = GuildBankTab_OnClick
        GuildBankTab_OnClick = function(self, button, tab)
            tab = tab or self:GetParent():GetID()
            local purchase = GuildBankFrame.mode == "bank" and isPurchaseTab(tab) and GetGuildBankTabCost()
            if not purchase and not select(3, GetGuildBankTabInfo(tab)) then return end
            GameTooltip:Hide()
            if tab ~= GetCurrentGuildBankTab() then GuildBankPopupFrame:Hide() end
            selectTab(self, button, tab)
            GuildBankFrame_UpdateTabInfo(tab)
        end

        local selectMode = GuildBankFrameTab_OnClick
        GuildBankFrameTab_OnClick = function(button, id, ...)
            if id < 1 or id > 4 then return end
            if id == 4 and not firstViewableTab() then return end
            local owner = GameTooltip:GetOwner()
            if owner and owner.guildBankSlot then GameTooltip:Hide() end
            GuildBankPopupFrame:Hide()
            if id == 4 and not select(3, GetGuildBankTabInfo(GetCurrentGuildBankTab())) then
                SetCurrentGuildBankTab(firstViewableTab())
            end
            selectMode(button, id, ...)
            GuildBankFrame_UpdateTabInfo(GetCurrentGuildBankTab())
        end

        local selectAvailableTab = GuildBankFrame_SelectAvailableTab
        GuildBankFrame_SelectAvailableTab = function()
            if GuildBankFrame.mode == "bank" and isPurchaseTab(GetCurrentGuildBankTab()) then
                GuildBankFrame_UpdateTabs()
                GuildBankFrame_Update()
            else
                selectAvailableTab()
            end
        end

    )LUA") TEXT(R"LUA(
        function GuildBankFrame_UpdateTabBuyingInfo()
            local tabCost = GetGuildBankTabCost()
            local numTabs = GetNumGuildBankTabs()
            GuildBankFrameBuyInfoNumTabsPurchasedText:SetText(format(NUM_GUILDBANK_TABS_PURCHASED, numTabs, MAX_GUILDBANK_TABS))
            if tabCost then
                MoneyFrame_Update("GuildBankFrameTabCostMoneyFrame", tabCost)
                local canBuy = WowCanBuyGuildBankTab()
                SetMoneyFrameColor("GuildBankFrameTabCostMoneyFrame", canBuy and "white" or "red")
                if canBuy then GuildBankFramePurchaseButton:Enable() else GuildBankFramePurchaseButton:Disable() end
            else
                GuildBankFramePurchaseButton:Disable()
            end
        end

        local confirmBuy = StaticPopupDialogs and StaticPopupDialogs.CONFIRM_BUY_GUILDBANK_TAB
        if confirmBuy then
            confirmBuy.OnShow = function(self)
                self.guildBankPurchaseTab = GetNumGuildBankTabs() + 1
                self.guildBankPurchaseCost = GetGuildBankTabCost()
                MoneyFrame_Update(self.moneyFrame, self.guildBankPurchaseCost or 0)
            end
            confirmBuy.OnAccept = function(self)
                if self.guildBankPurchaseTab == GetNumGuildBankTabs() + 1
                    and self.guildBankPurchaseCost and self.guildBankPurchaseCost == GetGuildBankTabCost() then
                    BuyGuildBankTab()
                    GuildBankFrame_UpdateTabBuyingInfo()
                end
            end
        end

        local updateTabs = GuildBankFrame_UpdateTabs
        GuildBankFrame_UpdateTabs = function()
            updateTabs()
            for id=1,GetNumGuildBankTabs() do
                if not select(3, GetGuildBankTabInfo(id)) then _G["GuildBankTab"..id.."Button"].tooltip = nil end
            end
            if GuildBankFrame.mode ~= "tabinfo" then
                if firstViewableTab() then GuildBankFrameTab4:Enable() else GuildBankFrameTab4:Disable() end
            end
            local currentTab = GetCurrentGuildBankTab()
            if GuildBankFrame.mode == "moneylog" then
                return
            elseif select(3, GetGuildBankTabInfo(currentTab)) then
                local title = _G["GuildBankTab"..currentTab.."Button"].tooltip
                if GuildBankFrame.mode == "log" then title = format(GUILDBANK_LOG_TITLE_FORMAT, title) end
                if GuildBankFrame.mode == "tabinfo" then title = format(GUILDBANK_INFO_TITLE_FORMAT, title) end
                GuildBankTabTitle:SetText(title)
                GuildBankTabTitleBackground:SetWidth(GuildBankTabTitle:GetWidth() + 20)
            elseif not firstViewableTab() and not isPurchaseTab(currentTab) then
                GuildBankFrame.noViewableTabs = true
            end
        end

        local updateWithdrawMoney = GuildBankFrame_UpdateWithdrawMoney
        GuildBankFrame_UpdateWithdrawMoney = function()
            MoneyFrame_Update("GuildBankMoneyFrame", GetGuildBankMoney())
            updateWithdrawMoney()
        end

        GuildBankFrame:HookScript("OnEvent", function(self, event)
            -- A transaction can arrive while a journal request is pending.
            -- Its reply makes the deferred refresh eligible to send.
            if event == "GUILDBANK_UPDATE_TABS" or event == "GUILDBANKLOG_UPDATE" then
                if self.mode == "log" then QueryGuildBankLog(GetCurrentGuildBankTab()) end
                if self.mode == "moneylog" then QueryGuildBankLog(MAX_GUILDBANK_TABS + 1) end
            end
            if notes and (event == "GUILDBANK_UPDATE_TABS" or event == "GUILD_ROSTER_UPDATE") then
                GuildBankFrame_UpdateTabInfo(GetCurrentGuildBankTab())
                if GuildBankPopupFrame:IsShown() and not IsGuildLeader() then GuildBankPopupFrame:Hide() end
            end
            if event ~= "GUILDBANKBAGSLOTS_CHANGED" or not self:IsVisible() or not GameTooltip:IsShown() then return end
            local owner = GameTooltip:GetOwner()
            if owner and owner.guildBankSlot then GuildBankItemButton_OnEnter(owner) end
        end)
        GuildBankFrame:HookScript("OnHide", function()
            pendingHover = nil
            splitSource = nil
            paintedTab = nil
            wipe(paintedSlots)
            selectionGeneration = selectionGeneration + 1
            local owner = GameTooltip:GetOwner()
            if owner and owner.guildBankSlot then GameTooltip:Hide() end
        end)
    )LUA"), TEXT("=guild_bank_panel"));
}
#else
void WowLuaApi::RegisterGuildBankApi(lua_State*) {}
const FWowGuildBankItem* WowLuaApi::GetGuildBankItemCursor(FWowLuaContext*, uint32&) { return nullptr; }
void WowLuaApi::ClearGuildBankItemCursor(FWowLuaContext*) {}
bool WowLuaApi::PlaceGuildBankCursorInBag(FWowLuaContext*, int32, int32) { return false; }
void WowLuaApi::AutoDepositGuildBankBagItem(FWowLuaContext&, const FWowItemEntity&, int32, int32) {}
void WowLuaApi::UpdateGuildBank(lua_State*) {}
void WowLuaApi::InstallGuildBankPanel(FWowLuaVM&) {}
int WowLuaApi::SetGuildBankItemTooltip(lua_State*) { return 0; }
#endif
