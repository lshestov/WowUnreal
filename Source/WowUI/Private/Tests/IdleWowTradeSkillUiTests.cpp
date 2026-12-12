#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/ScopeExit.h"
#include "Formats/Dbc/DbcStore.h"
#include "Mpq/MpqManager.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"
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
        assert(recipe==GetSpellInfo(3276) and difficulty=='optimal' and available==2 and not GetTradeSkillItemLink(row))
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
#endif
