#include "LuaApiRegistry.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"
#include "WowGuildEmblem.h"
#include "WowLuaVM.h"

struct FWowGuildBankUiView
{
    uint64 ShownGuid = 0;
    uint32 Revision = 0;
    uint64 Money = 0;
    uint8 Tab = 0;
    bool bClosing = false;
    TSet<uint32> PendingTemplates;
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
    return Value >= 1 && Value <= Count ? int32(Value) - 1 : INDEX_NONE;
}

void PushGuildBankString(lua_State* L, const FString& Value)
{
    lua_pushstring(L, TCHAR_TO_UTF8(*Value));
}

void PushGuildBankAllowance(lua_State* L, uint32 Allowance)
{
    lua_pushnumber(L, Allowance == MAX_uint32 ? -1.0 : double(Allowance));
}

const FWowGuildBankItem* GuildBankItemAt(const FWowPacketHandler* Packets, int32 Tab, int32 Slot)
{
    if (!Packets || !Packets->GuildBankOpen || Tab == INDEX_NONE || Slot == INDEX_NONE ||
        !Packets->CanViewGuildBankTab(uint8(Tab)) || !Packets->GuildBankTabLoaded[Tab]) return nullptr;
    return Packets->GuildBankItems[Tab].Find(uint8(Slot));
}

void HideGuildBankPanel(FWowLuaContext& Context)
{
    auto& View = GuildBankView(Context);
    if (!View.ShownGuid) return;
    View.ShownGuid = 0;
    View.Tab = 0;
    View.PendingTemplates.Reset();
    TGuardValue<bool> Closing(View.bClosing, true);
    if (Context.EventSystem) Context.EventSystem->FireEvent(TEXT("GUILDBANKFRAME_CLOSED"));
}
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
            FString Icon = Metadata.Icon.IsEmpty() ? TEXT("INV_Misc_QuestionMark") : Metadata.Icon;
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
        if (Packets && Packets->GuildBankOpen && Tab != INDEX_NONE && Packets->CanViewGuildBankTab(uint8(Tab)))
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
        lua_pushnil(S);
        return 3;
    });
    RegisterGuildBankFunction(L, "GetGuildBankItemLink", [](lua_State* S) -> int {
        const int32 Tab = GuildBankIndex(S, 1, GuildBankTabCount);
        const int32 Slot = GuildBankIndex(S, 2, GuildBankSlotCount);
        auto* Context = GetContext(S);
        const auto* Item = GuildBankItemAt(GuildBankPackets(Context), Tab, Slot);
        if (!Item) return 0;
        PushGuildBankString(S, ItemLinkForUi(Context, Item->ItemId));
        return 1;
    });
    RegisterGuildBankFunction(L, "GetGuildBankMoney", [](lua_State* S) -> int {
        const auto* Packets = GuildBankPackets(GetContext(S));
        lua_pushnumber(S, Packets && Packets->GuildBankOpen ? double(Packets->GuildBankMoney) : 0.0);
        return 1;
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

    // Stock FrameXML and addons call these APIs even in a client without bank write support.
    for (const char* Name : {"CanWithdrawGuildBankMoney", "CanEditGuildTabInfo", "PickupGuildBankItem",
        "AutoStoreGuildBankItem", "SplitGuildBankItem", "PickupGuildBankMoney", "DepositGuildBankMoney",
        "WithdrawGuildBankMoney", "GetGuildBankTabCost", "BuyGuildBankTab", "SetGuildBankTabInfo",
        "QueryGuildBankLog", "QueryGuildBankText", "GetGuildBankText", "SetGuildBankText"})
    {
        RegisterGuildBankFunction(L, Name, [](lua_State*) -> int { return 0; });
    }
}

int WowLuaApi::SetGuildBankItemTooltip(lua_State* L)
{
    const int32 Tab = GuildBankIndex(L, 2, GuildBankTabCount);
    const int32 Slot = GuildBankIndex(L, 3, GuildBankSlotCount);
    auto* Context = GetContext(L);
    const auto* Item = GuildBankItemAt(GuildBankPackets(Context), Tab, Slot);
    PushGuildBankString(L, Item ? ItemLinkForUi(Context, Item->ItemId) : FString());
    lua_replace(L, 2);
    return SetHyperlinkTooltip(L);
}

void WowLuaApi::UpdateGuildBank(lua_State* L)
{
    auto* Context = GetContext(L);
    const auto* Packets = GuildBankPackets(Context);
    if (!Packets || !Context->EventSystem || (!Context->GuildBankUi && !Packets->GuildBankOpen)) return;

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
        if (!Packets->IsGuildBankRefreshing()) Context->EventSystem->FireEvent(TEXT("GUILDBANK_UPDATE_TABS"));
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
}

void WowLuaApi::InstallGuildBankPanel(FWowLuaVM& Lua)
{
    Lua.ExecuteString(TEXT(R"LUA(
        if not GuildBankFrame then return end

        tinsert(UISpecialFrames, "GuildBankFrame")
        GuildBankFrameDepositButton:Disable()
        GuildBankFrameWithdrawButton:Disable()
        for id=2,4 do _G["GuildBankFrameTab"..id]:Hide() end
        local selectMode = GuildBankFrameTab_OnClick
        GuildBankFrameTab_OnClick = function(button, id, ...)
            if id == 1 then selectMode(button, id, ...) end
        end

        local function slotButton(slot)
            local column = ceil(slot / NUM_SLOTS_PER_GUILDBANK_GROUP)
            local row = mod(slot - 1, NUM_SLOTS_PER_GUILDBANK_GROUP) + 1
            return _G["GuildBankColumn"..column.."Button"..row]
        end
        for slot=1,MAX_GUILDBANK_SLOTS_PER_TAB do
            local button = slotButton(slot)
            button.guildBankSlot = true
            button:SetScript("OnClick", function(self)
                HandleModifiedItemClick(GetGuildBankItemLink(GetCurrentGuildBankTab(), self:GetID()))
            end)
            button:SetScript("OnDragStart", nil)
            button:SetScript("OnReceiveDrag", nil)
            button.SplitStack = nil
        end

        local selectTab = GuildBankTab_OnClick
        GuildBankTab_OnClick = function(self, button, tab)
            tab = tab or self:GetParent():GetID()
            if not select(3, GetGuildBankTabInfo(tab)) then return end
            GameTooltip:Hide()
            selectTab(self, "LeftButton", tab)
        end

        local updateTabs = GuildBankFrame_UpdateTabs
        GuildBankFrame_UpdateTabs = function()
            updateTabs()
            local purchaseTab = _G["GuildBankTab"..(GetNumGuildBankTabs() + 1)]
            if purchaseTab then purchaseTab:Hide() end
            for id=1,GetNumGuildBankTabs() do
                if not select(3, GetGuildBankTabInfo(id)) then _G["GuildBankTab"..id.."Button"].tooltip = nil end
            end
            local currentTab = GetCurrentGuildBankTab()
            if select(3, GetGuildBankTabInfo(currentTab)) then
                GuildBankTabTitle:SetText(_G["GuildBankTab"..currentTab.."Button"].tooltip)
                GuildBankTabTitleBackground:SetWidth(GuildBankTabTitle:GetWidth() + 20)
            elseif not IsTabViewable(currentTab) and not GuildBankFrame.nextAvailableTab then
                GuildBankFrame.noViewableTabs = true
            end
        end

        GuildBankFrame_UpdateWithdrawMoney = function()
            GuildBankMoneyLimitLabel:Hide()
            GuildBankMoneyUnlimitedLabel:Hide()
            GuildBankWithdrawMoneyFrame:Hide()
        end

        GuildBankFrame:HookScript("OnEvent", function(self, event)
            if event ~= "GUILDBANKBAGSLOTS_CHANGED" or not self:IsVisible() or not GameTooltip:IsShown() then return end
            local owner = GameTooltip:GetOwner()
            if owner and owner.guildBankSlot then GuildBankItemButton_OnEnter(owner) end
        end)
        GuildBankFrame:HookScript("OnHide", function()
            local owner = GameTooltip:GetOwner()
            if owner and owner.guildBankSlot then GameTooltip:Hide() end
        end)
    )LUA"), TEXT("=guild_bank_read_only"));
}
#else
void WowLuaApi::RegisterGuildBankApi(lua_State*) {}
void WowLuaApi::UpdateGuildBank(lua_State*) {}
void WowLuaApi::InstallGuildBankPanel(FWowLuaVM&) {}
int WowLuaApi::SetGuildBankItemTooltip(lua_State*) { return 0; }
#endif
