#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
#include "../LuaApi/LuaApiRegistry.h"
#include "Components/CanvasPanel.h"
#include "Formats/Dbc/DbcStore.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/ScopeExit.h"
#include "Mpq/MpqManager.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"
#include "WowFrameManager.h"
#include "WowLuaVM.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowIndexedItemTooltipTest, "WowUnreal.Hud.IndexedItemTooltip",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowIndexedItemTooltipTest::RunTest(const FString&)
{
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsDeferredLoaded())
    {
        FString Path;
        FMpqManager Mpq;
        if (!TestTrue(TEXT("Open the original currency and merchant cost data"),
            FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Path) && Mpq.Initialize(Path))) return false;
        if (!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
        Dbc.LoadDeferred(Mpq);
    }

    constexpr uint32 Heroism = 40752, Triumph = 47241, BattleToken = 26045, ResearchToken = 26044;
    const auto* HeroismCurrency = Dbc.Currencies().FindByPredicate([](const auto& Row) { return Row.Item == Heroism; });
    const auto* TriumphCurrency = Dbc.Currencies().FindByPredicate([](const auto& Row) { return Row.Item == Triumph; });
    if (!TestTrue(TEXT("Both currencies and the two-cost merchant row are present in the DBC"),
        HeroismCurrency && TriumphCurrency && Dbc.ItemUi().ExtendedCost(6) && Dbc.ItemUi().ExtendedCost(2531))) return false;

    TStrongObjectPtr<UWowConnectionManager> Connection{NewObject<UWowConnectionManager>()};
    Connection->State = EWowSessionState::WorldInGame;
    auto& Packets = Connection->PacketHandler;
    auto& Entities = Packets.EntityManager;
    Entities.LocalPlayerGuid = 1;
    auto& Player = Entities.PromoteToTyped(1, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    const uint64 Known = (1ULL << (HeroismCurrency->Bit - 1)) | (1ULL << (TriumphCurrency->Bit - 1));
    Player.SetField(PlayerField::BASE + 0x01E4, uint32(Known));
    Player.SetField(PlayerField::BASE + 0x01E5, uint32(Known >> 32));
    constexpr uint32 OwnedTriumph = 11;
    auto& Currency = Entities.PromoteToTyped(OwnedTriumph, WowTypeMask::OBJECT | WowTypeMask::ITEM);
    Currency.Entry = Triumph;
    Currency.SetField(ItemField::STACK_COUNT, 3);
    Player.SetField(PlayerField::BASE + 0x019C, OwnedTriumph);

    auto& Merchant = Packets.Merchant;
    Merchant.Open = true;
    Merchant.Guid = 2;
    auto& TwoCosts = Merchant.Items.AddDefaulted_GetRef();
    TwoCosts.ItemId = 27637;
    TwoCosts.ExtendedCost = 6;
    auto& OneCost = Merchant.Items.AddDefaulted_GetRef();
    OneCost.ItemId = 40700;
    OneCost.ExtendedCost = 2531;
    const auto AddTemplate = [&](uint32 Id, const TCHAR* Name)
    {
        auto& Definition = Packets.ItemTemplates.FindOrAdd(Id);
        Definition.Id = Id;
        Definition.Name = Name;
    };
    AddTemplate(ResearchToken, TEXT("Halaa Research Token"));
    AddTemplate(Triumph, TEXT("Emblem of Triumph"));

    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Initialize Lua"), Lua.Initialize())) return false;
    FWowFrameManager Frames;
    FWowEventSystem Events;
    FWowLuaContext Context;
    TStrongObjectPtr<UCanvasPanel> Canvas{NewObject<UCanvasPanel>()};
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Entities;
    Context.FrameManager = &Frames;
    Context.EventSystem = &Events;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); };
    Events.SetLuaVM(&Lua);
    Events.SetFrameManager(&Frames);
    Frames.SetEventSystem(&Events);
    Frames.Initialize(Canvas.Get());
    Events.CreateFrameObject(Frames.FindFrame(TEXT("UIParent")), TEXT("UIParent"));

    if (!TestTrue(TEXT("A cached merchant cost shows the second cost immediately, while a cold cost queues its own query"),
        Lua.ExecuteString(TEXT(R"LUA(
            CostTip = CreateFrame('GameTooltip', 'CostTip', UIParent)
            CostOwner = CreateFrame('Button', 'CostOwner', UIParent)
            CostOwner.index, CostOwner.item = 1, 2
            CostTip:SetOwner(CostOwner, 'ANCHOR_NONE')
            CostTip:SetMerchantCostItem(1, 2)
            assert(CostTipTextLeft1:GetText()=='Halaa Research Token')
            assert(select(2, GetMerchantItemCostItem(1, 1))==20 and select(2, GetMerchantItemCostItem(1, 2))==1)
            assert(not pcall(CostTip.SetMerchantCostItem, CostTip, 1, {}))
            CostOwner.item = 1
            CostTip:SetMerchantCostItem('1', '1')
            assert(CostTipTextLeft1:GetText()=='Retrieving item information...')
        )LUA")) && Packets.RequestedItems.Contains(BattleToken))) return false;

    AddTemplate(BattleToken, TEXT("Halaa Battle Token"));
    WowLuaApi::UpdateDynamicItemTooltips(Lua.GetState());
    TestTrue(TEXT("An arriving template updates the current tooltip without another hover"),
        Lua.ExecuteString(TEXT("assert(CostTipTextLeft1:GetText()=='Halaa Battle Token')")));
    Lua.ExecuteString(TEXT("CostOwner.index=2"));
    WowLuaApi::UpdateDynamicItemTooltips(Lua.GetState());
    TestTrue(TEXT("A recycled merchant button follows the new row"), Lua.ExecuteString(TEXT(
        "assert(CostTipTextLeft1:GetText()=='Retrieving item information...')")) && Packets.RequestedItems.Contains(Heroism));
    Lua.ExecuteString(TEXT("CostTip:Hide()"));
    AddTemplate(Heroism, TEXT("Emblem of Heroism"));
    WowLuaApi::UpdateDynamicItemTooltips(Lua.GetState());
    const int64 CostHandle = Frames.FindFrame(TEXT("CostTip"));
    TestTrue(TEXT("A reply after leaving the button keeps the tooltip hidden and clears the pending source"),
        !Frames.IsFrameVisible(CostHandle) && !Frames.GetTooltipState(CostHandle)->IndexedItem);

    if (!TestTrue(TEXT("The full currency list and the watched subset use their displayed indices"),
        Lua.ExecuteString(TEXT(R"LUA(
            TokenTip = CreateFrame('GameTooltip', 'TokenTip', UIParent)
            TokenRow = CreateFrame('Frame', 'TokenRow', UIParent)
            TokenRow.index = 2
            TokenIcon = CreateFrame('Button', 'TokenIcon', TokenRow)
            TokenTip:SetOwner(TokenIcon, 'ANCHOR_NONE')
            TokenTip:SetCurrencyToken(2)
            assert(TokenTipTextLeft1:GetText()=='Emblem of Heroism')
            assert(not pcall(TokenTip.SetCurrencyToken, TokenTip, {}))
            assert(not pcall(TokenTip.SetBackpackToken, TokenTip))
            TokenRow.index = 3
        )LUA")))) return false;
    WowLuaApi::UpdateDynamicItemTooltips(Lua.GetState());
    const int64 TokenHandle = Frames.FindFrame(TEXT("TokenTip"));
    TestTrue(TEXT("Scrolling to another row resolves the tier and keeps the real currency GUID"),
        Lua.ExecuteString(TEXT("assert(TokenTipTextLeft1:GetText()=='Emblem of Triumph')")) &&
        Frames.GetTooltipState(TokenHandle)->ItemGuid == OwnedTriumph);

    TestTrue(TEXT("The first watched currency may be the second list currency"), Lua.ExecuteString(TEXT(R"LUA(
        SetCurrencyBackpack(3, true)
        TokenTip:SetOwner(UIParent, 'ANCHOR_NONE')
        TokenTip:SetBackpackToken(1)
        assert(TokenTipTextLeft1:GetText()=='Emblem of Triumph')
        SetCurrencyBackpack(2, true)
    )LUA")));
    WowLuaApi::UpdateDynamicItemTooltips(Lua.GetState());
    TestTrue(TEXT("Changing the watched order refreshes the indexed tooltip and invalid indices clear it"),
        Lua.ExecuteString(TEXT(R"LUA(
            assert(TokenTipTextLeft1:GetText()=='Emblem of Heroism')
            TokenTip:SetBackpackToken(1/0)
            assert(not TokenTip:IsShown() and TokenTip:NumLines()==0)
            CurrencyChanges = {}
            local listener = CreateFrame("Frame")
            listener:RegisterEvent("CURRENCY_DISPLAY_UPDATE")
            listener:RegisterEvent("KNOWN_CURRENCY_TYPES_UPDATE")
            listener:SetScript("OnEvent", function(_, event) table.insert(CurrencyChanges, event) end)
        )LUA")));
    const auto Refresh = [&]() {
        WowLuaApi::UpdateCurrencyState(Lua.GetState());
        WowLuaApi::UpdateCurrencyState(Lua.GetState());
    };
    auto& SecondStack = Entities.PromoteToTyped(12, WowTypeMask::OBJECT | WowTypeMask::ITEM);
    SecondStack.Entry = Triumph;
    SecondStack.SetField(ItemField::STACK_COUNT, 8);
    Player.SetField(PlayerField::BASE + 0x019E, 12);
    Refresh();
    TestTrue(TEXT("The displayed balance comes from the first currency stack"),
        Lua.ExecuteString(TEXT("assert(select(6,GetCurrencyListInfo(3))==3)")));
    Currency.SetField(ItemField::STACK_COUNT, 4);
    Refresh();
    const uint64 WithoutHeroism = 1ULL << (TriumphCurrency->Bit - 1);
    Player.SetField(PlayerField::BASE + 0x01E4, uint32(WithoutHeroism));
    Player.SetField(PlayerField::BASE + 0x01E5, uint32(WithoutHeroism >> 32));
    Refresh();
    TestTrue(TEXT("Entering the world, a stack change and removing a currency each notify the stock UI once"),
        Lua.ExecuteString(TEXT("assert(table.concat(CurrencyChanges, ',')=='CURRENCY_DISPLAY_UPDATE,CURRENCY_DISPLAY_UPDATE,KNOWN_CURRENCY_TYPES_UPDATE')")));
    constexpr uint32 Frost = 49426, BadgeOfJustice = 29434;
    const auto* FrostCurrency = Dbc.Currencies().FindByPredicate([](const auto& Row) { return Row.Item == Frost; });
    const auto* BadgeCurrency = Dbc.Currencies().FindByPredicate([](const auto& Row) { return Row.Item == BadgeOfJustice; });
    if (!TestTrue(TEXT("The test currencies have authored DBC categories and bits"),
        FrostCurrency && BadgeCurrency && FrostCurrency->Category == HeroismCurrency->Category &&
        BadgeCurrency->Category != HeroismCurrency->Category)) return false;

    const uint64 FourKnown = Known | (1ULL << (FrostCurrency->Bit - 1)) | (1ULL << (BadgeCurrency->Bit - 1));
    AddTemplate(BadgeOfJustice, TEXT("Badge of Justice"));
    Player.SetField(PlayerField::BASE + 0x01E4, uint32(FourKnown));
    Player.SetField(PlayerField::BASE + 0x01E5, uint32(FourKnown >> 32));
    Refresh();
    TestTrue(TEXT("A known cold row returns its item ID while awaiting its name"),
        Lua.ExecuteString(TEXT("local name, _, _, _, _, _, _, icon, item = GetCurrencyListInfo(4); "
            "assert(name==nil and icon==nil and item==49426); CurrencyChanges={}")));

    AddTemplate(Frost, TEXT("Emblem of Frost"));
    Refresh();
    TestTrue(TEXT("A late item response reorders the currency list by name and refreshes it once"),
        Lua.ExecuteString(TEXT(R"LUA(
            assert(table.concat(CurrencyChanges, ',')=='CURRENCY_DISPLAY_UPDATE')
            local name,header,expanded,unused,watched,count,kind,icon,id=GetCurrencyListInfo(1)
            assert(name=='Dungeon and Raid' and header and expanded and not unused and not watched)
            assert(count==0 and kind==0 and icon==nil and id==0)
            assert(select(9,GetCurrencyListInfo(2))==49426)
            assert(select(9,GetCurrencyListInfo(3))==40752)
            assert(select(9,GetCurrencyListInfo(4))==47241)
            assert(GetCurrencyListInfo(5)=='Miscellaneous' and select(9,GetCurrencyListInfo(6))==29434)
        )LUA")));

    TestTrue(TEXT("Display order and backpack order are independent of expansion and inactivity"),
        Lua.ExecuteString(TEXT(R"LUA(
            SetCurrencyBackpack(2,1)
            assert(select(5,GetBackpackCurrencyInfo(1))==40752)
            assert(select(5,GetBackpackCurrencyInfo(2))==47241)
            assert(select(5,GetBackpackCurrencyInfo(3))==49426)
            ExpandCurrencyList(2,0)
            SetCurrencyUnused(1,1)
            SetCurrencyBackpack(1,1)
            assert(GetCurrencyListSize()==6 and select(3,GetCurrencyListInfo(1)))
            ExpandCurrencyList(1,0)
            assert(GetCurrencyListSize()==3 and not select(3,GetCurrencyListInfo(1)))
            assert(GetCurrencyListInfo(2)=='Miscellaneous' and select(5,GetBackpackCurrencyInfo(3))==49426)
            SetCurrencyBackpack(3,1)
            assert(select(5,GetBackpackCurrencyInfo(1))==29434 and select(5,GetBackpackCurrencyInfo(4))==49426)
            assert(not select(3,GetCurrencyListInfo(1)))
            SetCurrencyBackpack(3,0)
            ExpandCurrencyList(1,1)
            SetCurrencyUnused(2,1)
            assert(GetCurrencyListInfo(6)=='Unused' and select(4,GetCurrencyListInfo(6)))
            local _,header,expanded,unused,watched,_,_,_,id=GetCurrencyListInfo(7)
            assert(not header and not expanded and unused and watched and id==49426)
            assert(select(5,GetBackpackCurrencyInfo(3))==49426)
            ExpandCurrencyList(6,0)
            assert(GetCurrencyListSize()==6 and not select(3,GetCurrencyListInfo(6)))
            assert(select(5,GetBackpackCurrencyInfo(3))==49426)
            ExpandCurrencyList(6,1)
            SetCurrencyUnused(7,0)
            assert(GetCurrencyListSize()==6 and select(9,GetCurrencyListInfo(2))==49426)
            SetCurrencyUnused(6,1)
            assert(GetCurrencyListInfo(5)=='Miscellaneous' and GetCurrencyListInfo(6)=='Unused')
            assert(select(9,GetCurrencyListInfo(7))==29434)
            SetCurrencyUnused(7,0)
        )LUA")));
    return true;
}
#endif
