#include "Misc/AutomationTest.h"
#include "Components/CanvasPanel.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/ScopeExit.h"
#include "Formats/Dbc/DbcStore.h"
#include "Mpq/MpqManager.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"
#include "WowFrameManager.h"
#include "WowLuaVM.h"
#include "../LuaApi/LuaApiRegistry.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowFirstAidTest, "WowUnreal.Hud.FirstAid",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowFirstAidTest::RunTest(const FString&)
{
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsLoaded() || !Dbc.IsDeferredLoaded())
    {
        FString Path;
        FMpqManager Mpq;
        if (!TestTrue(TEXT("Load the client profession and reagent records"),
            FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Path) && Mpq.Initialize(Path))) return false;
        if (!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
        if (!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);
    }

    FWowLuaVM Lua;
    if (!Lua.Initialize()) return false;
    const TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& H = Connection->PacketHandler;
    auto& E = H.EntityManager;
    FWowEventSystem Events;
    Events.SetLuaVM(&Lua);
    FWowLuaContext Context;
    Context.ConnectionManager = Connection.Get();
    Context.EventSystem = &Events;
    Context.EntityManager = &E;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); };

    E.LocalPlayerGuid = 1;
    auto& Player = E.PromoteToTyped(1, WowTypeMask::PLAYER);
    // Heavy Linen Bandage has separate class masks for death knights and other classes.
    Player.SetField(UnitField::BYTES_0, 1u | (8u << 8)); // Human mage
    Player.SetField(PlayerField::SKILL_INFO, 129);
    Player.SetField(PlayerField::SKILL_INFO + 1, 40u | (75u << 16));
    auto& Cloth = E.PromoteToTyped(2, WowTypeMask::ITEM);
    Cloth.Entry = 2589;
    Cloth.SetField(ItemField::STACK_COUNT, 5);
    Player.SetField(PlayerField::INV_SLOT_HEAD + 23 * 2, 2);
    auto& BankCloth = E.PromoteToTyped(3, WowTypeMask::ITEM);
    BankCloth.Entry = 2589;
    BankCloth.SetField(ItemField::STACK_COUNT, 20);
    Player.SetField(PlayerField::INV_SLOT_HEAD + 39 * 2, 3);

    FWowItemTemplate Linen, Bandage, Heavy;
    Linen.Id = 2589;
    Linen.Name = TEXT("Linen Cloth");
    Bandage.Id = 1251;
    Bandage.Name = TEXT("Linen Bandage");
    Bandage.Subclass = 7;
    Heavy = Bandage;
    Heavy.Id = 2581;
    Heavy.Name = TEXT("Heavy Linen Bandage");
    H.ItemTemplates.Add(Bandage.Id, Bandage);

    TestFalse(TEXT("Ordinary spells never open a profession window"), WowLuaApi::TryOpenTradeSkill(Lua.GetState(), 116));
    TestTrue(TEXT("The unopened profession does not list recipes"), Lua.ExecuteString(TEXT("assert(GetNumTradeSkills() == 0)")));
    H.KnownSpells.Append({3273, 3275, 116});
    TestTrue(TEXT("A learned profession opener is handled locally"), WowLuaApi::TryOpenTradeSkill(Lua.GetState(), 3273));
    TestTrue(TEXT("The skill line shows the server rank and only the learned recipe"), Lua.ExecuteString(TEXT(R"LUA(
        local name,rank,maximum=GetTradeSkillLine()
        assert(name=='First Aid' and rank==40 and maximum==75 and GetNumTradeSkills()==2)
        local row=GetFirstTradeSkill()
        local recipe,difficulty,available=GetTradeSkillInfo(row)
        assert(recipe==GetSpellInfo(3275) and difficulty=='medium' and available==5)
        assert(GetTradeSkillIcon(row):lower():find('inv_misc_bandage_15',1,true))
        assert(GetTradeSkillNumReagents(row)==1 and GetTradeSkillItemLink(row):find('item:1251:',1,true))
        local cloth,_,needed,owned=GetTradeSkillReagentInfo(row,1)
        assert(cloth==nil and needed==1 and owned==5 and not GetTradeSkillReagentItemLink(row,1))
        local minimum,maximum=GetTradeSkillNumMade(row)
        assert(minimum==1 and maximum==1)
        SelectTradeSkill(row)
    )LUA")));

    H.ItemTemplates.Add(Linen.Id, Linen);
    TestTrue(TEXT("Reagent details and link see a template before the next refresh"), Lua.ExecuteString(TEXT(R"LUA(
        local row=GetFirstTradeSkill()
        local cloth,_,needed,owned=GetTradeSkillReagentInfo(row,1)
        assert(cloth=='Linen Cloth' and needed==1 and owned==5)
        assert(GetTradeSkillReagentItemLink(row,1):find('item:2589:',1,true))
    )LUA")));

    H.KnownSpells.Add(3276);
    WowLuaApi::UpdateTradeSkill(Lua.GetState());
    TestTrue(TEXT("A newly learned recipe appears and its two-cloth requirement rounds down"), Lua.ExecuteString(TEXT(R"LUA(
        assert(GetNumTradeSkills()==3 and GetTradeSkillInfo(GetTradeSkillSelectionIndex())==GetSpellInfo(3275))
        local row=GetFirstTradeSkill()
        HeavyRecipeBeforeQuery=row
        local recipe,difficulty,available=GetTradeSkillInfo(row)
        assert(recipe==GetSpellInfo(3276) and difficulty=='optimal' and available==2)
        assert(GetTradeSkillItemLink(row)=='|cffffd000|Henchant:3276|h[Heavy Linen Bandage]|h|r')
        local _,_,needed,owned=GetTradeSkillReagentInfo(row,1)
        assert(needed==2 and owned==5)
        SetTradeSkillItemNameFilter('Heavy')
        assert(GetNumTradeSkills()==2 and GetTradeSkillInfo(GetFirstTradeSkill())==GetSpellInfo(3276))
        SetTradeSkillItemNameFilter('')
    )LUA")));

    H.ItemTemplates.Add(Heavy.Id, Heavy);
    WowLuaApi::UpdateTradeSkill(Lua.GetState());
    TestTrue(TEXT("A cold crafted-item template cannot change recipe rows or the selection"), Lua.ExecuteString(TEXT(R"LUA(
        local row=GetFirstTradeSkill()
        assert(GetNumTradeSkills()==3 and row==HeavyRecipeBeforeQuery and GetTradeSkillInfo(row)==GetSpellInfo(3276))
        assert(GetTradeSkillInfo(GetTradeSkillSelectionIndex())==GetSpellInfo(3275))
        assert(GetTradeSkillItemLink(row):find('item:2581:',1,true))
    )LUA")));

    Player.SetField(PlayerField::INV_SLOT_HEAD + 23 * 2, 0);
    WowLuaApi::UpdateTradeSkill(Lua.GetState());
    Events.SetFrameScript(1, TEXT("OnEvent"), TEXT("FirstAidErrors[#FirstAidErrors+1] = select(1,...)"));
    Events.RegisterEvent(1, TEXT("UI_ERROR_MESSAGE"));
    TestTrue(TEXT("Bank cloth does not enable a craft and the makeable filter removes both rows"), Lua.ExecuteString(TEXT(R"LUA(
        local row=GetFirstTradeSkill()
        assert(select(3,GetTradeSkillInfo(row))==0 and select(4,GetTradeSkillReagentInfo(row,1))==0)
        FirstAidErrors={}
        SPELL_FAILED_REAGENTS='Missing reagent: %1$s'
        ERR_SPELL_FAILED_REAGENTS_GENERIC='Missing reagent'
        DoTradeSkill(row,20)
        assert(GetTradeskillRepeatCount()==1)
        assert(#FirstAidErrors==1 and FirstAidErrors[1]=='Missing reagent: Linen Cloth')
        SPELL_FAILED_REAGENTS='Invalid template: %d'
        DoTradeSkill(row,20)
        assert(#FirstAidErrors==2 and FirstAidErrors[2]=='Missing reagent')
        SPELL_FAILED_REAGENTS='Missing reagent: %s'
        TradeSkillOnlyShowMakeable(1)
        assert(GetNumTradeSkills()==0)
        TradeSkillOnlyShowMakeable(0)
        assert(GetNumTradeSkills()==3)
    )LUA")));
    H.ItemTemplates.Remove(Linen.Id);
    TestTrue(TEXT("An uncached reagent uses the generic message"), Lua.ExecuteString(TEXT(
        "assert(GetTradeskillRepeatCount()==1); DoTradeSkill(GetFirstTradeSkill()); "
        "assert(#FirstAidErrors==3 and FirstAidErrors[3]==ERR_SPELL_FAILED_REAGENTS_GENERIC)")));
    TestTrue(TEXT("Casting the opener a second time closes and clears the view"), WowLuaApi::TryOpenTradeSkill(Lua.GetState(), 3273));
    TestTrue(TEXT("Closed profession returns no stale recipe rows"), Lua.ExecuteString(TEXT("assert(GetNumTradeSkills()==0)")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowProfessionToolsTest, "WowUnreal.Hud.ProfessionTools",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowProfessionToolsTest::RunTest(const FString&)
{
    FString Path;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open the original 12340 trade skill data and UI"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Path) && Mpq.Initialize(Path))) return false;
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
    if (!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);

    FWowLuaVM Lua;
    if (!Lua.Initialize()) return false;
    const TStrongObjectPtr<UCanvasPanel> Canvas(NewObject<UCanvasPanel>());
    const TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& Handler = Connection->PacketHandler;
    auto& Entities = Handler.EntityManager;
    FWowFrameManager Frames;
    FWowEventSystem Events;
    FWowLuaContext Context;
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Entities;
    Context.FrameManager = &Frames;
    Context.EventSystem = &Events;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); Lua.Shutdown(); };
    Events.SetLuaVM(&Lua);
    Events.SetFrameManager(&Frames);
    Frames.SetEventSystem(&Events);
    Frames.Initialize(Canvas.Get());
    Events.CreateFrameObject(Frames.FindFrame(TEXT("UIParent")), TEXT("UIParent"));
    for (const TCHAR* File : {TEXT("Interface\\FrameXML\\GlobalStrings.lua"),
        TEXT("Interface\\FrameXML\\Constants.lua"), TEXT("Interface\\FrameXML\\UIParent.lua")})
    {
        TArray<uint8> Bytes;
        if (!TestTrue(File, Mpq.ReadFile(File, Bytes) && Lua.ExecuteBuffer(Bytes, File))) return false;
    }

    Entities.LocalPlayerGuid = 1;
    auto& Player = Entities.PromoteToTyped(1, WowTypeMask::PLAYER);
    Player.SetField(UnitField::BYTES_0, 1u | (8u << 8)); // Human mage
    const auto SetSkill = [&](uint16 Slot, uint32 Skill, uint32 Rank, uint32 Cap)
    {
        const uint16 Field = PlayerField::SKILL_INFO + 3 * Slot;
        Player.SetField(Field, Skill);
        Player.SetField(Field + 1, Rank | (Cap << 16));
    };
    SetSkill(0, 164, 24, 75);  // Blacksmithing
    SetSkill(1, 185, 36, 75);  // Cooking
    SetSkill(2, 202, 85, 150); // Engineering
    SetSkill(3, 755, 64, 150); // Jewelcrafting
    SetSkill(4, 129, 40, 75);  // First Aid, another known recipe source
    Handler.KnownSpells.Append({2018, 2661, 2663, 2550, 2538, 4036, 3926, 25229, 25278, 3273, 3275, 116});

    const auto SetSlot = [&](uint16 Slot, uint32 Guid)
    {
        Player.SetField(PlayerField::INV_SLOT_HEAD + 2 * Slot, Guid);
    };
    const auto AddItem = [&](uint16 Slot, uint32 Entry, uint32 Count, const TCHAR* Name, uint32 Category = 0)
    {
        const uint32 Guid = 100 + Slot;
        auto& Item = Entities.PromoteToTyped(Guid, WowTypeMask::ITEM);
        Item.Entry = Entry;
        Item.SetField(ObjectField::ENTRY, Entry);
        Item.SetField(ItemField::STACK_COUNT, Count);
        auto& ItemTemplate = Handler.ItemTemplates.Add(Entry);
        ItemTemplate.Id = Entry;
        ItemTemplate.Name = Name;
        ItemTemplate.TotemCategory = Category;
        SetSlot(Slot, Guid);
    };
    constexpr uint16 LinenSlot = 26, HammerSlot = 28, SpannerSlot = 29, KnifeSlot = 30, KitSlot = 31;
    AddItem(23, 2840, 5, TEXT("Copper Bar"));
    AddItem(24, 2672, 3, TEXT("Stringy Wolf Meat"));
    AddItem(25, 4359, 5, TEXT("Handful of Copper Bolts"));
    AddItem(LinenSlot, 2589, 3, TEXT("Linen Cloth"));
    AddItem(27, 2841, 5, TEXT("Bronze Bar"));
    // Prime the item-query name without introducing a carried copy of the exact tool.
    AddItem(KitSlot, 20815, 1, TEXT("Jeweler's Kit"));
    SetSlot(KitSlot, 0);

    if (!TestTrue(TEXT("Bind the stock tool formatter and watch trade skill events"), Lua.ExecuteString(TEXT(R"LUA(
        ProfessionShows, ProfessionUpdates, ProfessionCloses = 0, 0, 0
        local observer = CreateFrame("Frame")
        observer:RegisterEvent("TRADE_SKILL_SHOW")
        observer:RegisterEvent("TRADE_SKILL_UPDATE")
        observer:RegisterEvent("TRADE_SKILL_CLOSE")
        observer:SetScript("OnEvent", function(_, event)
            if event == "TRADE_SKILL_SHOW" then
                ProfessionShows = ProfessionShows + 1
            elseif event == "TRADE_SKILL_UPDATE" then
                ProfessionUpdates = ProfessionUpdates + 1
            else
                ProfessionCloses = ProfessionCloses + 1
            end
        end)
        function ExpectRecipes(...)
            local expected = {}
            for index = 1, select("#", ...) do
                expected[GetSpellInfo((select(index, ...)))] = true
            end
            local first = GetSpellInfo((...))
            local row
            for index = 1, GetNumTradeSkills() do
                local name, difficulty = GetTradeSkillInfo(index)
                if difficulty ~= "header" then
                    assert(expected[name], "Unexpected recipe: "..tostring(name))
                    expected[name] = nil
                    if name == first then row = index end
                end
            end
            assert(next(expected) == nil)
            return assert(row)
        end
        function ExpectProfession(title, rank, cap, ...)
            local actual, value, maximum = GetTradeSkillLine()
            assert(actual == title and value == rank and maximum == cap)
            return ExpectRecipes(...)
        end
        function ExpectTools(row, ...)
            assert(select("#", GetTradeSkillTools(row)) == select("#", ...))
            local actual = { GetTradeSkillTools(row) }
            for index = 1, select("#", ...) do
                assert(actual[index] == select(index, ...))
            end
        end
        function ExpectReagent(row, slot, name, needed, owned)
            local actual, _, count, inventory = GetTradeSkillReagentInfo(row, slot)
            assert(actual == name and count == needed and inventory == owned)
        end
    )LUA")))) return false;

    TestTrue(TEXT("Blacksmithing shows its two learned recipes and distinguishes anvil from hammer"),
        WowLuaApi::TryOpenTradeSkill(Lua.GetState(), 2018) && Lua.ExecuteString(TEXT(R"LUA(
            local row = ExpectProfession("Blacksmithing", 24, 75, 2663, 2661)
            assert(ProfessionShows == 1 and GetTradeSkillNumReagents(row) == 1)
            ExpectTools(row, "Anvil", 1, "Blacksmith Hammer", nil)
            assert(BuildColoredListString(GetTradeSkillTools(row)) ==
                "Anvil, "..RED_FONT_COLOR_CODE.."Blacksmith Hammer"..FONT_COLOR_CODE_CLOSE)
            ExpectReagent(row, 1, "Copper Bar", 2, 5)
            assert(select(3, GetTradeSkillInfo(row)) == 2)
        )LUA")));

    TestTrue(TEXT("The slot filter lists only learned output slots and uses exclusive or all selection"),
        Lua.ExecuteString(TEXT(R"LUA(
            local waist, wrist = GetTradeSkillInvSlots()
            assert(select("#", GetTradeSkillInvSlots()) == 2 and waist == INVTYPE_WAIST and wrist == INVTYPE_WRIST)
            assert(GetTradeSkillInvSlotFilter(0) == 1 and GetTradeSkillInvSlotFilter(1) == nil and GetTradeSkillInvSlotFilter(2) == nil)

            SetTradeSkillInvSlotFilter(2, 1, 1)
            assert(GetTradeSkillInvSlotFilter(0) == nil and GetTradeSkillInvSlotFilter(1) == nil and GetTradeSkillInvSlotFilter(2) == 1)
            ExpectRecipes(2663)

            SetTradeSkillInvSlotFilter(1, 1, 1)
            assert(GetTradeSkillInvSlotFilter(0) == nil and GetTradeSkillInvSlotFilter(1) == 1 and GetTradeSkillInvSlotFilter(2) == nil)
            ExpectRecipes(2661)

            SetTradeSkillInvSlotFilter(0, 1, 1)
            assert(GetTradeSkillInvSlotFilter(0) == 1)
            ExpectRecipes(2663, 2661)

            SetTradeSkillInvSlotFilter(2, 1, 1)
            SetTradeSkillItemNameFilter("Copper Bracers")
            SelectTradeSkill(ExpectRecipes(2663))
        )LUA")));

    TestTrue(TEXT("Switching to Cooking resets the slot, search and selection filters"),
        WowLuaApi::TryOpenTradeSkill(Lua.GetState(), 2550) && Lua.ExecuteString(TEXT(R"LUA(
            local row = ExpectProfession("Cooking", 36, 75, 2538)
            assert(ProfessionShows == 2 and GetTradeSkillSelectionIndex() == 0 and GetTradeSkillInvSlotFilter(0) == 1)
            ExpectTools(row, "Cooking Fire", 1)
            ExpectReagent(row, 1, "Stringy Wolf Meat", 1, 3)
            SelectTradeSkill(row)
        )LUA")));
    SetSkill(1, 185, 54, 150);
    WowLuaApi::UpdateTradeSkill(Lua.GetState());
    TestTrue(TEXT("An open Cooking view refreshes rank and cap while keeping its recipe selected"),
        Lua.ExecuteString(TEXT(R"LUA(
            local row = ExpectProfession("Cooking", 54, 150, 2538)
            assert(GetTradeSkillSelectionIndex() == row)
        )LUA")));

    TestTrue(TEXT("Engineering presents one station and two missing tools without reducing reagent craft count"),
        WowLuaApi::TryOpenTradeSkill(Lua.GetState(), 4036) && Lua.ExecuteString(TEXT(R"LUA(
            EngineeringRow = ExpectProfession("Engineering", 85, 150, 3926)
            assert(ProfessionShows == 3 and GetTradeSkillNumReagents(EngineeringRow) == 3)
            ExpectTools(EngineeringRow, "Anvil", 1, "Blacksmith Hammer", nil, "Arclight Spanner", nil)
            ExpectReagent(EngineeringRow, 1, "Handful of Copper Bolts", 2, 5)
            ExpectReagent(EngineeringRow, 2, "Copper Bar", 1, 5)
            ExpectReagent(EngineeringRow, 3, "Linen Cloth", 2, 3)
            assert(select(3, GetTradeSkillInfo(EngineeringRow)) == 1)
            SelectTradeSkill(EngineeringRow)
            UpdatesBeforeHammer = ProfessionUpdates
        )LUA")));
    AddItem(HammerSlot, 5956, 1, TEXT("Blacksmith Hammer"), 162);
    WowLuaApi::UpdateTradeSkill(Lua.GetState());
    TestTrue(TEXT("A tool-only inventory change refreshes the selected recipe and colors only the missing spanner"),
        Lua.ExecuteString(TEXT(R"LUA(
            assert(ProfessionUpdates > UpdatesBeforeHammer and GetTradeSkillSelectionIndex() == EngineeringRow)
            local errors = {}
            local listener = CreateFrame("Frame")
            listener:RegisterEvent("UI_ERROR_MESSAGE")
            listener:SetScript("OnEvent", function(_, _, message) table.insert(errors, message) end)
            DoTradeSkill(EngineeringRow)
            assert(#errors == 1 and errors[1] == format(SPELL_FAILED_TOTEM_CATEGORY, "Arclight Spanner"))
            listener:UnregisterAllEvents()
            ExpectTools(EngineeringRow, "Anvil", 1, "Blacksmith Hammer", 1, "Arclight Spanner", nil)
            assert(BuildColoredListString(GetTradeSkillTools(EngineeringRow)) ==
                "Anvil, Blacksmith Hammer, "..RED_FONT_COLOR_CODE.."Arclight Spanner"..FONT_COLOR_CODE_CLOSE)
            assert(select(3, GetTradeSkillInfo(EngineeringRow)) == 1)
        )LUA")));

    AddItem(SpannerSlot, 6219, 1, TEXT("Arclight Spanner"), 14);
    WowLuaApi::UpdateTradeSkill(Lua.GetState());
    TestTrue(TEXT("The separate hammer and spanner satisfy their own categories"), Lua.ExecuteString(TEXT(
        "ExpectTools(EngineeringRow, 'Anvil', 1, 'Blacksmith Hammer', 1, 'Arclight Spanner', 1)")));
    SetSlot(HammerSlot, 0);
    SetSlot(SpannerSlot, 0);
    AddItem(KnifeSlot, 40772, 1, TEXT("Gnomish Army Knife"), 161);
    WowLuaApi::UpdateTradeSkill(Lua.GetState());
    TestTrue(TEXT("One Army Knife covers both categories with the same original category labels"), Lua.ExecuteString(TEXT(
        "ExpectTools(EngineeringRow, 'Anvil', 1, 'Blacksmith Hammer', 1, 'Arclight Spanner', 1); "
        "assert(BuildColoredListString(GetTradeSkillTools(EngineeringRow)) == 'Anvil, Blacksmith Hammer, Arclight Spanner')")));

    SetSlot(LinenSlot, 0);
    WowLuaApi::UpdateTradeSkill(Lua.GetState());
    TestTrue(TEXT("Missing linen makes the recipe uncraftable while the tool pairs remain available"),
        Lua.ExecuteString(TEXT(R"LUA(
            ExpectTools(EngineeringRow, "Anvil", 1, "Blacksmith Hammer", 1, "Arclight Spanner", 1)
            ExpectReagent(EngineeringRow, 3, "Linen Cloth", 2, 0)
            assert(select(3, GetTradeSkillInfo(EngineeringRow)) == 0)
            TradeSkillOnlyShowMakeable(1)
            assert(GetNumTradeSkills() == 0)
        )LUA")));

    TestTrue(TEXT("Jewelcrafting resets the filter and checks exact carried item 20815"),
        WowLuaApi::TryOpenTradeSkill(Lua.GetState(), 25229) && Lua.ExecuteString(TEXT(R"LUA(
            JewelcraftingRow = ExpectProfession("Jewelcrafting", 64, 150, 25278)
            assert(ProfessionShows == 4 and GetTradeSkillNumReagents(JewelcraftingRow) == 1)
            ExpectTools(JewelcraftingRow, "Jeweler's Kit", nil)
            ExpectReagent(JewelcraftingRow, 1, "Bronze Bar", 2, 5)
            assert(select(3, GetTradeSkillInfo(JewelcraftingRow)) == 2)
        )LUA")));
    SetSlot(KitSlot, 100 + KitSlot);
    WowLuaApi::UpdateTradeSkill(Lua.GetState());
    TestTrue(TEXT("Putting the exact kit in the bag satisfies the literal requirement"), Lua.ExecuteString(TEXT(
        "ExpectTools(JewelcraftingRow, \"Jeweler's Kit\", 1); assert(select(3, GetTradeSkillInfo(JewelcraftingRow)) == 2); "
        "ClosesBeforeToggle = ProfessionCloses")));
    TestTrue(TEXT("Reusing the same profession opener closes its view"),
        WowLuaApi::TryOpenTradeSkill(Lua.GetState(), 25229) && Lua.ExecuteString(TEXT(
            "assert(ProfessionCloses == ClosesBeforeToggle + 1 and GetNumTradeSkills() == 0)")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowTradeSkillLinksTest, "WowUnreal.Hud.ProfessionLinks",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowTradeSkillLinksTest::RunTest(const FString&)
{
    auto& Dbc = FDbcStore::Get();
    FString Path;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Read the original 12340 profession tables"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Path) && Mpq.Initialize(Path))) return false;
    if (!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
    if (!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);
    const auto* Rows = Dbc.SpellBook().LinkAbilities(129);
    if (!TestTrue(TEXT("First Aid has 34 authored positions, including the class-specific duplicate"),
        Rows && Rows->Num() == 34 && (*Rows)[2].Spell == 3275 && (*Rows)[3].Spell == 3276 && (*Rows)[27].Spell == 3276)) return false;

    FWowLuaVM Lua;
    if (!Lua.Initialize()) return false;
    const TStrongObjectPtr<UCanvasPanel> Canvas(NewObject<UCanvasPanel>());
    const TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& Packets = Connection->PacketHandler;
    auto& Entities = Packets.EntityManager;
    FWowFrameManager Frames;
    FWowEventSystem Events;
    FWowLuaContext Context;
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Entities;
    Context.FrameManager = &Frames;
    Context.EventSystem = &Events;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); Lua.Shutdown(); };
    Events.SetLuaVM(&Lua);
    Events.SetFrameManager(&Frames);
    Frames.SetEventSystem(&Events);
    Frames.Initialize(Canvas.Get());
    Events.CreateFrameObject(Frames.FindFrame(TEXT("UIParent")), TEXT("UIParent"));

    constexpr uint64 LocalGuid = 0x1A2B, OtherGuid = 0x2B;
    Entities.LocalPlayerGuid = LocalGuid;
    auto& Player = Entities.PromoteToTyped(LocalGuid, WowTypeMask::PLAYER);
    Player.SetField(UnitField::BYTES_0, 1u | (8u << 8)); // Human mage
    Player.SetField(PlayerField::SKILL_INFO, 129);
    Player.SetField(PlayerField::SKILL_INFO + 1, 40u | (75u << 16));
    Packets.KnownSpells.Append({3273, 3275, 116});

    TestTrue(TEXT("Open the normal local profession"), WowLuaApi::TryOpenTradeSkill(Lua.GetState(), 3273));
    if (!TestTrue(TEXT("Build the exact known-spell bitmap in both native link APIs"), Lua.ExecuteString(TEXT(R"LUA(
        function RecipeRow(id)
            for i = 1, GetNumTradeSkills() do
                if GetTradeSkillInfo(i) == GetSpellInfo(id) then return i end
            end
        end
        local expected = '|cffffd000|Htrade:3273:40:75:1A2B:FAAAAA|h[First Aid]|h|r'
        local spell, profession = GetSpellLink(3273)
        assert(spell:find('|Hspell:3273|h',1,true) and profession == expected and GetTradeSkillListLink() == expected)
        assert(select(2,GetSpellLink(116)) == nil and not IsTradeSkillLinked())
        assert(RecipeRow(3275) and not RecipeRow(3276))
        Tip = CreateFrame('GameTooltip', 'LinkProfessionTooltip', UIParent)
        Tip:SetOwner(UIParent, 'ANCHOR_NONE')
        Tip:SetHyperlink('trade:3273:55:150:2B:JAAAAA')
        local linked, author = IsTradeSkillLinked()
        local _, value, cap = GetTradeSkillLine()
        assert(linked == 1 and not author and value == 55 and cap == 150)
        assert(RecipeRow(3276) and not RecipeRow(3275) and not Tip:IsShown())
    )LUA")))) return false;

    Packets.PlayerNameCache.Add(OtherGuid, TEXT("Recipeowner"));
    // Simulate the spellbook update after a specialization switch with no change in count.
    Packets.KnownSpells.Remove(3275);
    Packets.KnownSpells.Add(7928);
    WowLuaApi::UpdateTradeSkill(Lua.GetState());
    TestTrue(TEXT("Resolve the owner without replacing the snapshot with the viewer's spellbook"), Lua.ExecuteString(TEXT(R"LUA(
        local linked, author = IsTradeSkillLinked()
        assert(linked == 1 and author == 'Recipeowner' and not GetTradeSkillListLink())
        assert(RecipeRow(3276) and not RecipeRow(3275) and not RecipeRow(7928))
        for _, malformed in ipairs({
            'trade:3273:151:150:2B:JAAAAA', 'trade:3273:55:150:2B:JAAAA',
            'trade:3273:55:150:2B:JA!AAA', 'trade:3273:55:150:2B:JAAAA/',
            'trade:3273:55:150:GG:JAAAAA', 'trade:116:55:150:2B:JAAAAA',
        }) do
            Tip:SetHyperlink(malformed)
            assert(IsTradeSkillLinked() and RecipeRow(3276))
        end
        LinkErrors = 0
        local listener = CreateFrame('Frame')
        listener:RegisterEvent('UI_ERROR_MESSAGE')
        listener:SetScript('OnEvent', function() LinkErrors = LinkErrors + 1 end)
        DoTradeSkill(assert(RecipeRow(3276)), 2)
        assert(LinkErrors == 0 and GetTradeskillRepeatCount() == 1 and IsTradeSkillLinked())
    )LUA")));

    TestTrue(TEXT("Opening the local spellbook entry replaces a foreign view of the same skill"),
        WowLuaApi::TryOpenTradeSkill(Lua.GetState(), 3273));
    TestTrue(TEXT("Local state reflects the changed spellbook and restores the local rank"), Lua.ExecuteString(TEXT(R"LUA(
        local _, value, cap = GetTradeSkillLine()
        assert(value == 40 and cap == 75 and not IsTradeSkillLinked())
        assert(not RecipeRow(3275) and RecipeRow(7928) and not RecipeRow(3276))
        assert(GetTradeSkillListLink() == '|cffffd000|Htrade:3273:40:75:1A2B:BBAAAA|h[First Aid]|h|r')
    )LUA")));
    Packets.KnownSpells.Remove(7928);
    Packets.KnownSpells.Add(3275);
    WowLuaApi::UpdateTradeSkill(Lua.GetState());
    TestTrue(TEXT("The open local view and link follow an equal-size change of learned spells"), Lua.ExecuteString(TEXT(R"LUA(
        assert(RecipeRow(3275) and not RecipeRow(7928) and not RecipeRow(3276))
        assert(GetTradeSkillListLink() == '|cffffd000|Htrade:3273:40:75:1A2B:FAAAAA|h[First Aid]|h|r')
        Tip:SetHyperlink(GetTradeSkillListLink())
        assert(IsTradeSkillLinked() and RecipeRow(3275))
        DoTradeSkill(assert(RecipeRow(3275)))
        assert(LinkErrors == 0 and GetTradeskillRepeatCount() == 1)
        Tip:SetHyperlink('trade:3273:70:75:2B:BAAAIA')
        assert(IsTradeSkillLinked() and RecipeRow(3276) and not RecipeRow(7928))
    )LUA")));
    TestTrue(TEXT("Return from a snapshot with the Death Knight row"), WowLuaApi::TryOpenTradeSkill(Lua.GetState(), 3273));
    TestTrue(TEXT("The second local click closes the normal profession"), WowLuaApi::TryOpenTradeSkill(Lua.GetState(), 3273));
    TestTrue(TEXT("Close clears both ordinary and linked state"), Lua.ExecuteString(TEXT("assert(GetNumTradeSkills()==0 and not IsTradeSkillLinked())")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowProfessionIconLinksTest, "WowUnreal.Hud.ProfessionIconLinks",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowProfessionIconLinksTest::RunTest(const FString&)
{
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsLoaded() || !Dbc.IsDeferredLoaded())
    {
        FString Path;
        FMpqManager Mpq;
        if (!TestTrue(TEXT("Load the original profession spell records"),
            FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Path) && Mpq.Initialize(Path))) return false;
        if (!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
        if (!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);
    }

    FWowLuaVM Lua;
    if (!Lua.Initialize()) return false;
    const TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& Packets = Connection->PacketHandler;
    auto& Entities = Packets.EntityManager;
    FWowLuaContext Context;
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Entities;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); Lua.Shutdown(); };

    Entities.LocalPlayerGuid = 1;
    auto& Player = Entities.PromoteToTyped(1, WowTypeMask::PLAYER);
    Player.SetField(UnitField::BYTES_0, 1u | (8u << 8)); // Human mage
    Player.SetField(PlayerField::SKILL_INFO, 333); // Enchanting
    Player.SetField(PlayerField::SKILL_INFO + 1, 25u | (75u << 16));
    Player.SetField(PlayerField::SKILL_INFO + 3, 773); // Inscription
    Player.SetField(PlayerField::SKILL_INFO + 4, 25u | (75u << 16));
    Packets.KnownSpells.Append({7411, 7418, 7421, 45357, 61288});

    // The DBC lists this scroll on the enchant effect. Even if its template is
    // cached, the profession icon shows the enchant itself.
    FWowItemTemplate Scroll;
    Scroll.Id = 38679;
    Scroll.Name = TEXT("Scroll of Enchant Bracer - Minor Health");
    Packets.ItemTemplates.Add(Scroll.Id, Scroll);

    if (!TestTrue(TEXT("Open a profession with an enchant and a crafted item"),
        WowLuaApi::TryOpenTradeSkill(Lua.GetState(), 7411))) return false;
    TestTrue(TEXT("An enchant and a cold crafted item use the authored spell link"), Lua.ExecuteString(TEXT(R"LUA(
        function IconLinkRow(id)
            for i = 1, GetNumTradeSkills() do
                if GetTradeSkillInfo(i) == GetSpellInfo(id) then return i end
            end
        end
        local enchant = assert(IconLinkRow(7418))
        local rod = assert(IconLinkRow(7421))
        local expected = '|cffffd000|Henchant:7418|h[Enchant Bracer - Minor Health]|h|r'
        assert(GetTradeSkillItemLink(enchant) == expected and GetTradeSkillRecipeLink(enchant) == expected)
        assert(GetTradeSkillItemLink(tostring(enchant)) == expected)
        assert(GetTradeSkillItemLink(rod) == '|cffffd000|Henchant:7421|h[Runed Copper Rod]|h|r')
        local _, header = GetTradeSkillInfo(1)
        assert(header == 'header' and select('#', GetTradeSkillItemLink(1)) == 0)
        assert(select('#', GetTradeSkillItemLink(0)) == 0)
        assert(select('#', GetTradeSkillItemLink(GetNumTradeSkills() + 1)) == 0)
        assert(select('#', GetTradeSkillItemLink(4294967297)) == 0)
        assert(not pcall(GetTradeSkillItemLink, 'recipe'))
    )LUA")));

    FWowItemTemplate Rod;
    Rod.Id = 6218;
    Rod.Name = TEXT("Runed Copper Rod");
    Packets.ItemTemplates.Add(Rod.Id, Rod);
    TestTrue(TEXT("The icon returns the cached item while the recipe row keeps its spell link"),
        Lua.ExecuteString(TEXT(R"LUA(
        local row = assert(IconLinkRow(7421))
        local _, item = GetItemInfo(6218)
        assert(item and item:find('|Hitem:6218:', 1, true) and GetTradeSkillItemLink(row) == item)
        assert(GetTradeSkillRecipeLink(row) == '|cffffd000|Henchant:7421|h[Runed Copper Rod]|h|r')
    )LUA")));

    if (!TestTrue(TEXT("Open Inscription with a random-item recipe and no fixed product"),
        WowLuaApi::TryOpenTradeSkill(Lua.GetState(), 45357))) return false;
    TestTrue(TEXT("A recipe without a fixed result still has an icon link"), Lua.ExecuteString(TEXT(R"LUA(
        local row = assert(IconLinkRow(61288))
        assert(GetTradeSkillItemLink(row) == '|cffffd000|Henchant:61288|h[Minor Inscription Research]|h|r')
    )LUA")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowEnchantTargetInvalidationTest, "WowUnreal.Hud.EnchantTargetInvalidation",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowEnchantTargetInvalidationTest::RunTest(const FString&)
{
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsLoaded() || !Dbc.IsDeferredLoaded())
    {
        FString Path;
        FMpqManager Mpq;
        if (!TestTrue(TEXT("Load the original enchanting records"),
            FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Path) && Mpq.Initialize(Path))) return false;
        if (!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
        if (!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);
    }

    FWowLuaVM Lua;
    if (!Lua.Initialize()) return false;
    const TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& Packets = Connection->PacketHandler;
    auto& Entities = Packets.EntityManager;
    FWowLuaContext Context;
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Entities;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); Lua.Shutdown(); };

    Entities.LocalPlayerGuid = 1;
    auto& Player = Entities.PromoteToTyped(1, WowTypeMask::PLAYER);
    Player.SetField(UnitField::BYTES_0, 1u | (8u << 8)); // Human mage
    Player.SetField(PlayerField::SKILL_INFO, 333);
    Player.SetField(PlayerField::SKILL_INFO + 1, 25u | (75u << 16));
    const auto AddItem = [&](uint32 ItemId, uint32 Guid, uint8 Slot, uint32 TotemCategory, const TCHAR* Name)
    {
        auto& Item = Entities.PromoteToTyped(Guid, WowTypeMask::ITEM);
        Item.Entry = ItemId;
        Item.SetField(ItemField::OWNER, 1);
        Item.SetField(ItemField::STACK_COUNT, 1);
        Player.SetField(PlayerField::INV_SLOT_HEAD + Slot * 2, Guid);
        auto& Template = Packets.ItemTemplates.Add(ItemId);
        Template.Id = ItemId;
        Template.Name = Name;
        Template.TotemCategory = TotemCategory;
    };
    AddItem(6218, 2, 23, 6, TEXT("Runed Copper Rod"));
    AddItem(10940, 3, 24, 0, TEXT("Strange Dust"));
    AddItem(38679, 4, 25, 0, TEXT("Scroll of Enchant Bracer - Minor Health"));
    AddItem(2853, 5, 26, 0, TEXT("Copper Bracers"));
    Packets.KnownSpells.Append({7411, 7418, 7421});

    int32 CursorChanges = 0;
    const FDelegateHandle CursorListener = Connection->OnGlyphTargetingChanged.AddLambda([&] { ++CursorChanges; });
    ON_SCOPE_EXIT { Connection->OnGlyphTargetingChanged.Remove(CursorListener); };
    if (!TestTrue(TEXT("Start item targeting from the learned recipe"),
        WowLuaApi::TryOpenTradeSkill(Lua.GetState(), 7411) && Lua.ExecuteString(TEXT(R"LUA(
            function EnchantRow(id)
                for i=1,GetNumTradeSkills() do
                    if GetTradeSkillInfo(i)==GetSpellInfo(id) then return i end
                end
            end
            DoTradeSkill(assert(EnchantRow(7418)))
            assert(SpellIsTargeting() and SpellCanTargetItem()==1)
        )LUA")))) return false;

    using EConfirmation = UWowConnectionManager::EItemSpellConfirmation;
    Connection->SetItemSpellConfirmation(5, EConfirmation::Replace);
    const int32 ArmedChanges = CursorChanges;
    Packets.HandlePacket(WowOpcode::SMSG_REMOVED_SPELL, {0xFA, 0x1C, 0, 0, 0});
    Packets.HandlePacket(WowOpcode::SMSG_REMOVED_SPELL, {0xFD, 0x1C, 0, 0}); // Runed Copper Rod, 7421.
    TestTrue(TEXT("A malformed packet and removal of another recipe leave the current enchant armed"),
        Connection->GetPendingItemSpellId() == 7418 && CursorChanges == ArmedChanges);
    Packets.HandlePacket(WowOpcode::SMSG_REMOVED_SPELL, {0xFA, 0x1C, 0, 0});
    TestTrue(TEXT("Forgetting this spell clears the item target and broadcasts the change on packet dispatch"),
        !Connection->GetPendingItemSpellId() && CursorChanges == ArmedChanges + 1 &&
        Lua.ExecuteString(TEXT("assert(not SpellIsTargeting() and SpellCanTargetItem()==nil); SpellTargetItem(2853)")));
    WowLuaApi::UpdateTradeSkill(Lua.GetState());
    TestTrue(TEXT("The lost recipe disappears from the still-trained profession"), Lua.ExecuteString(TEXT(
        "assert(GetTradeSkillLine()=='Enchanting' and not EnchantRow(7418))")));
    Packets.HandlePacket(WowOpcode::SMSG_LEARNED_SPELL, {0xFA, 0x1C, 0, 0, 0, 0});
    TestTrue(TEXT("Relearning the recipe does not rearm the stale target or accept its confirmation"),
        !Connection->HasPendingItemSpell() && !Connection->ConfirmItemSpell(EConfirmation::Replace));

    TestTrue(TEXT("Begin the genuine scroll, which supplies the same spell ID"), Connection->BeginItemSpell(7418, 4, 255, 25));
    Packets.HandlePacket(WowOpcode::SMSG_REMOVED_SPELL, {0xFA, 0x1C, 0, 0});
    TestTrue(TEXT("The same spell from an owned scroll does not depend on learning the recipe"),
        !Packets.KnownSpells.Contains(7418) && Connection->GetPendingItemSpellId() == 7418);
    Player.SetField(PlayerField::INV_SLOT_HEAD + 25 * 2, 0);
    TestFalse(TEXT("Removing the scroll from the original slot invalidates its target"), Connection->HasPendingItemSpell());
    Connection->CancelItemSpell();

    Packets.HandlePacket(WowOpcode::SMSG_LEARNED_SPELL, {0xFA, 0x1C, 0, 0, 0, 0});
    TestTrue(TEXT("Rearm from the spellbook before a rank replacement"), Connection->BeginItemSpell(7418));
    Packets.HandlePacket(WowOpcode::SMSG_SUPERCEDED_SPELL, {0xFA, 0x1C, 0, 0, 0xFC, 0x1C, 0, 0});
    TestTrue(TEXT("A superseding spell does not inherit the original target"),
        !Connection->HasPendingItemSpell() && Packets.KnownSpells.Contains(7420));
    TestTrue(TEXT("Arm an item target before a full spellbook replacement"), Connection->BeginItemSpell(7420));
    const int32 BeforeSnapshot = CursorChanges;
    Packets.HandlePacket(WowOpcode::SMSG_INITIAL_SPELLS, {0, 1, 0, 0xF3, 0x1C, 0, 0, 0, 0, 0, 0});
    TestTrue(TEXT("A full spellbook replacement also clears the vanished target"),
        !Connection->HasPendingItemSpell() && CursorChanges == BeforeSnapshot + 1);
    return true;
}
#endif
