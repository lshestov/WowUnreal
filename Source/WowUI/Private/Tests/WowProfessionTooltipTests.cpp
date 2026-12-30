#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
#include "Components/CanvasPanel.h"
#include "Formats/Dbc/DbcStore.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/ScopeExit.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowTooltipTestFonts.h"
#include "../LuaApi/LuaApiRegistry.h"

namespace
{
TOptional<FWowScriptHandler> FindOnEnter(const FWowFrameDef& Def, const FString& Name)
{
    if (Def.Name == Name)
        for (const auto& Script : Def.Scripts)
            if (Script.Event == TEXT("OnEnter")) return Script;
    for (const auto& Child : Def.Children)
        if (const auto Script = FindOnEnter(Child, Name); Script.IsSet()) return Script;
    return {};
}

TOptional<FWowScriptHandler> FindOnEnter(const TArray<FWowXmlDirective>& Document, const TCHAR* Name)
{
    for (const auto& Def : Document)
        if (Def.Type == FWowXmlDirective::EType::Frame)
            if (const auto Script = FindOnEnter(Def.FrameDef, Name); Script.IsSet()) return Script;
    return {};
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowProfessionTooltips, "WowUnreal.Hud.ProfessionTooltips",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowProfessionTooltips::RunTest(const FString&)
{
    FString Data;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open the 12340 UI and spell records"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Data) && Mpq.Initialize(Data))) return false;
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
    if (!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);

    TArray<uint8> TrainerXml, TradeXml, TradeLua;
    const TCHAR* TrainerPath = TEXT("Interface\\AddOns\\Blizzard_TrainerUI\\Blizzard_TrainerUI.xml");
    const TCHAR* TradePath = TEXT("Interface\\AddOns\\Blizzard_TradeSkillUI\\Blizzard_TradeSkillUI.xml");
    const TCHAR* TradeLuaPath = TEXT("Interface\\AddOns\\Blizzard_TradeSkillUI\\Blizzard_TradeSkillUI.lua");
    if (!TestTrue(TEXT("Read the stock trainer and tradeskill handlers"), Mpq.ReadFile(TrainerPath, TrainerXml) &&
        Mpq.ReadFile(TradePath, TradeXml) && Mpq.ReadFile(TradeLuaPath, TradeLua))) return false;
    const auto TradeDoc = FWowFrameXmlParser::ParseXml(TradeXml, TradePath);
    const auto TrainerHover = FindOnEnter(FWowFrameXmlParser::ParseXml(TrainerXml, TrainerPath), TEXT("ClassTrainerSkillIcon"));
    const auto ProductHover = FindOnEnter(TradeDoc, TEXT("TradeSkillSkillIcon"));
    const auto ReagentHover = FindOnEnter(TradeDoc, TEXT("TradeSkillItemTemplate"));
    if (!TestTrue(TEXT("Find the three stock OnEnter scripts"),
        TrainerHover.IsSet() && ProductHover.IsSet() && ReagentHover.IsSet())) return false;

    FWowFontManager Fonts;
    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Open the Lua VM"), Lua.Initialize())) return false;
    const TStrongObjectPtr<UCanvasPanel> Canvas(NewObject<UCanvasPanel>());
    const TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& Packets = Connection->PacketHandler;
    FWowFrameManager Frames;
    FWowEventSystem Events;
    FWowLuaContext Context;
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Packets.EntityManager;
    Context.FrameManager = &Frames;
    Context.EventSystem = &Events;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); };
    Events.SetLuaVM(&Lua);
    Events.SetFrameManager(&Frames);
    Frames.SetEventSystem(&Events);
    Frames.Initialize(Canvas.Get());
    Events.CreateFrameObject(Frames.FindFrame(TEXT("UIParent")), TEXT("UIParent"));
    if (!WowTooltipTest::LoadFonts(*this, Lua, Mpq, Frames, Fonts)) return false;

    Packets.EntityManager.LocalPlayerGuid = 1;
    auto& Player = Packets.EntityManager.PromoteToTyped(1, WowTypeMask::PLAYER);
    // Heavy Linen Bandage has separate class masks for death knights and other classes.
    Player.SetField(UnitField::BYTES_0, 1u | (8u << 8)); // Human mage
    Player.SetField(PlayerField::SKILL_INFO, 129);
    Player.SetField(PlayerField::SKILL_INFO + 1, 40u | (75u << 16));
    Packets.KnownSpells.Append({3273, 3275, 3276});
    Packets.Trainer.Guid = 198;
    for (const uint32 Entry : {116u, 7763u, 10843u})
    {
        if (!TestNotNull(TEXT("Use a real trainer or taught spell"), Dbc.Spells().GetById(Entry))) return false;
        Packets.Trainer.Offers.AddDefaulted_GetRef().Spell = Entry;
    }
    ++Packets.TrainerRevision;
    const auto CacheItem = [&](uint32 ItemId, const TCHAR* Name, uint32 SellPrice)
    {
        auto& Item = Packets.ItemTemplates.Add(ItemId);
        Item.Id = ItemId;
        Item.Name = Name;
        Item.SellPrice = SellPrice;
        Item.Quality = 1;
    };
    CacheItem(8545, TEXT("Heavy Mageweave Bandage"), 17);
    CacheItem(2589, TEXT("Linen Cloth"), 7);
    CacheItem(2581, TEXT("Heavy Linen Bandage"), 6);
    CacheItem(1251, TEXT("Linen Bandage"), 3);

    if (!TestTrue(TEXT("Create the real receiver and visible controls for the stock scripts"), Lua.ExecuteString(TEXT(R"lua(
        GameTooltip = CreateFrame('GameTooltip', 'GameTooltip', UIParent)
        ClassTrainerSkillIcon = CreateFrame('Button', 'ClassTrainerSkillIcon', UIParent)
        ClassTrainerFrame = {}
        TradeSkillSkillIcon = CreateFrame('Button', 'TradeSkillSkillIcon', UIParent)
        TradeSkillReagent1 = CreateFrame('Button', 'TradeSkillReagent1', UIParent)
        TradeSkillReagent1:SetID(1)
        TradeSkillFrame = {selectedSkill = 0}
        UIPanelWindows = {}
        function CursorUpdate() end
        function TrainerRow(id)
            local expected=GetSpellInfo(id)
            for i=1,GetNumTrainerServices() do
                local name,rank,state=GetTrainerServiceInfo(i)
                if name==expected and state~='header' then return i end
            end
        end
        function RecipeRow(id)
            local expected=GetSpellInfo(id)
            for i=1,GetNumTradeSkills() do if GetTradeSkillInfo(i)==expected then return i end end
        end
    )lua")))) return false;
    const FUTF8ToTCHAR TradeText(reinterpret_cast<const UTF8CHAR*>(TradeLua.GetData()), TradeLua.Num());
    if (!TestTrue(TEXT("Load the original trade skill hover function"),
        Lua.ExecuteString(FString(TradeText.Length(), TradeText.Get()), TradeLuaPath))) return false;
    const int64 Tip = Frames.FindFrame(TEXT("GameTooltip"));
    TestTrue(TEXT("A minimum width for the money row reserves both outer insets"),
        Lua.ExecuteString(TEXT(R"lua(
            GameTooltip:SetOwner(UIParent, "ANCHOR_NONE")
            GameTooltip:AddLine("1")
            GameTooltip:SetMinimumWidth(96)
            assert(GameTooltip:GetMinimumWidth()==96)
            assert(GameTooltip:GetWidth()>=112 and GameTooltip:GetWidth()<115)
            GameTooltip:SetOwner(UIParent, "ANCHOR_NONE")
            GameTooltip:AddLine("1")
            assert(GameTooltip:GetMinimumWidth()==0 and GameTooltip:GetWidth()<112)
            GameTooltip:Hide()
        )lua")));
    Events.SetFrameScript(Tip, TEXT("OnTooltipAddMoney"), TEXT("assert(type(cost)=='number'); LastPrice=cost; LastMaxPrice=maxcost"));
    Events.SetFrameScript(Tip, TEXT("OnTooltipCleared"), TEXT("LastPrice=nil; LastMaxPrice=nil"));
    const auto Hover = [&](const TCHAR* Name, const TOptional<FWowScriptHandler>& Script, const TCHAR* Assertion)
    {
        const int64 Handle = Frames.FindFrame(Name);
        // The product icon names its handler with function= while the other two use inline Lua.
        FWowFrameDef Receiver;
        Receiver.Name = Name;
        Receiver.Scripts.Add(Script.GetValue());
        Events.CompileFrameScripts(Handle, Receiver);
        return Events.RunFrameScript(Handle, TEXT("OnEnter")) && Lua.ExecuteString(Assertion);
    };

    TestTrue(TEXT("Normal trainer hover formats the offered spell"),
        Lua.ExecuteString(TEXT("ClassTrainerFrame.selectedService=assert(TrainerRow(116))")) &&
        Hover(TEXT("ClassTrainerSkillIcon"), TrainerHover, TEXT(R"lua(
            assert(GameTooltip:IsOwned(ClassTrainerSkillIcon) and select(3,GameTooltip:GetSpell())==116)
            assert(GameTooltipTextLeft1:GetText()==GetSpellInfo(116) and not GameTooltip:GetItem())
        )lua")));
    TestTrue(TEXT("A teach-spell service uses its learned spell rather than the wrapper"),
        Lua.ExecuteString(TEXT("ClassTrainerFrame.selectedService=assert(TrainerRow(7763))")) &&
        Hover(TEXT("ClassTrainerSkillIcon"), TrainerHover,
            TEXT("assert(select(3,GameTooltip:GetSpell())==688 and not GameTooltip:GetItem())")));
    TestTrue(TEXT("The original trade-teaching branch uses a product item without a sell price"),
        Lua.ExecuteString(TEXT("ClassTrainerFrame.selectedService=assert(TrainerRow(10843))")) &&
        Hover(TEXT("ClassTrainerSkillIcon"), TrainerHover, TEXT(R"lua(
            local name,link=GameTooltip:GetItem()
            assert(name=='Heavy Mageweave Bandage' and link:find('item:8545:',1,true) and not GameTooltip:GetSpell())
            assert(not LastPrice)
        )lua")));

    if (!TestTrue(TEXT("Open known First Aid and keep a different recipe selected in the view"),
        WowLuaApi::TryOpenTradeSkill(Lua.GetState(), 3273) && Lua.ExecuteString(TEXT(R"lua(
            TradeSkillFrame.selectedSkill=assert(RecipeRow(3276))
            OtherRecipe=assert(RecipeRow(3275)); SelectTradeSkill(OtherRecipe)
        )lua")))) return false;
    TestTrue(TEXT("Product hover uses passed row rather than the native selection"), Hover(TEXT("TradeSkillSkillIcon"), ProductHover, TEXT(R"lua(
        local name,link=GameTooltip:GetItem()
        assert(GameTooltip:IsOwned(TradeSkillSkillIcon) and name=='Heavy Linen Bandage' and link:find('item:2581:',1,true))
        assert(GetTradeSkillSelectionIndex()==OtherRecipe and LastPrice==6 and not LastMaxPrice)
    )lua")));
    TestTrue(TEXT("First visible reagent finds a nonzero reagent in a later DBC slot and multiplies price by its required count"),
        Hover(TEXT("TradeSkillReagent1"), ReagentHover, TEXT(R"lua(
            local name,link=GameTooltip:GetItem()
            assert(GameTooltip:IsOwned(TradeSkillReagent1) and name=='Linen Cloth' and link:find('item:2589:',1,true))
            assert(LastPrice==14 and not LastMaxPrice and GetTradeSkillSelectionIndex()==OtherRecipe)
        )lua")));
    TestTrue(TEXT("Invalid native indices preserve tooltip state and clearing releases price state"), Lua.ExecuteString(TEXT(R"lua(
        local valid=TradeSkillFrame.selectedSkill
        local ok,err=pcall(GameTooltip.SetTradeSkillItem, GameTooltip, valid, 2)
        assert(not ok and err:find('Invalid trade skill item in SetTradeSkillItem',1,true))
        assert(not pcall(GameTooltip.SetTradeSkillItem, GameTooltip, 1))
        assert(not pcall(GameTooltip.SetTrainerService, GameTooltip, 0))
        assert(not pcall(GameTooltip.SetTrainerService, GameTooltip, 1))
        assert(GameTooltip:GetItem()=='Linen Cloth' and LastPrice==14)
        GameTooltip:ClearLines(); assert(not LastPrice and not GameTooltip:GetItem())
    )lua")));
    Packets.ItemTemplates.Remove(2589);
    TestTrue(TEXT("A cold reagent tooltip uses the ordinary retrieval state"), Hover(TEXT("TradeSkillReagent1"), ReagentHover,
        TEXT("assert(GameTooltip:IsOwned(TradeSkillReagent1) and not LastPrice)")));
    if (!TestTrue(TEXT("The missing item is marked for refresh"), Frames.GetTooltipState(Tip)->PendingProfessionItem.IsSet())) return false;
    CacheItem(2589, TEXT("Linen Cloth"), 7);
    WowLuaApi::UpdateDynamicItemTooltips(Lua.GetState());
    TestTrue(TEXT("Item arrival updates the original hovered reagent without moving the mouse"),
        Lua.ExecuteString(TEXT("assert(GameTooltip:IsOwned(TradeSkillReagent1) and GameTooltip:GetItem()=='Linen Cloth' and LastPrice==14)")));
    return true;
}
#endif
