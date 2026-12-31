#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
#include "Formats/Dbc/DbcStore.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/ScopeExit.h"
#include "Mpq/MpqManager.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowLuaVM.h"
#include "../LuaApi/LuaApiRegistry.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowProfessionFilterTest, "WowUnreal.Hud.ProfessionSearchFilters",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowProfessionFilterTest::RunTest(const FString&)
{
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsLoaded() || !Dbc.IsDeferredLoaded())
    {
        FString Path;
        FMpqManager Mpq;
        if (!TestTrue(TEXT("Load the original trade skill and item records"),
            FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Path) && Mpq.Initialize(Path))) return false;
        if (!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
        if (!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);
    }

    FWowLuaVM Lua;
    if (!Lua.Initialize()) return false;
    const TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& Handler = Connection->PacketHandler;
    auto& Entities = Handler.EntityManager;
    FWowLuaContext Context;
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Entities;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); };

    Entities.LocalPlayerGuid = 1;
    auto& Player = Entities.PromoteToTyped(1, WowTypeMask::PLAYER);
    Player.SetField(UnitField::BYTES_0, 1u | (8u << 8));
    Player.SetField(PlayerField::SKILL_INFO, 164);
    Player.SetField(PlayerField::SKILL_INFO + 1, 75u | (75u << 16));
    Handler.KnownSpells.Append({2018, 2661, 2663});

    FWowItemTemplate Belt;
    Belt.Id = 2851;
    Belt.Name = TEXT("Copper Chain Belt");
    Belt.ItemLevel = 11;
    Belt.RequiredLevel = 6;
    Handler.ItemTemplates.Add(Belt.Id, Belt);
    if (!TestTrue(TEXT("Open learned Blacksmithing"), WowLuaApi::TryOpenTradeSkill(Lua.GetState(), 2018))) return false;
    TestTrue(TEXT("A numeric filter can reject a known level and leave a cold product in the list"),
        Lua.ExecuteString(TEXT(R"LUA(
            function FindRecipeForFilterTest(spell)
                local wanted = GetSpellInfo(spell)
                for i = 1, GetNumTradeSkills() do
                    local name, kind = GetTradeSkillInfo(i)
                    if name == wanted and kind ~= 'header' then return i end
                end
            end
            assert(FindRecipeForFilterTest(2661) and FindRecipeForFilterTest(2663))
            local function CheckDefaultOutput(index)
                local lo, hi = GetTradeSkillNumMade(index)
                assert(lo == 1 and hi == 1)
            end
            CheckDefaultOutput(1) -- Group heading
            CheckDefaultOutput(GetNumTradeSkills() + 1)
            SetTradeSkillItemLevelFilter(2, 2)
            assert(FindRecipeForFilterTest(2663) and not FindRecipeForFilterTest(2661))
            SetTradeSkillItemLevelFilter(7, 7)
            assert(FindRecipeForFilterTest(2663) and not FindRecipeForFilterTest(2661))
        )LUA")));

    FWowItemTemplate Bracers;
    Bracers.Id = 2853;
    Bracers.Name = TEXT("Copper Bracers");
    Bracers.ItemLevel = 7;
    Bracers.RequiredLevel = 2;
    Handler.ItemTemplates.Add(Bracers.Id, Bracers);
    WowLuaApi::UpdateTradeSkill(Lua.GetState());
    TestTrue(TEXT("The item reply updates the numeric filter using the character level requirement"),
        Lua.ExecuteString(TEXT(R"LUA(
            assert(not FindRecipeForFilterTest(2663))
            SetTradeSkillItemLevelFilter(2, 2)
            assert(FindRecipeForFilterTest(2663) and not FindRecipeForFilterTest(2661))
            SetTradeSkillItemLevelFilter(2, 6)
            assert(FindRecipeForFilterTest(2663) and FindRecipeForFilterTest(2661))
            SetTradeSkillItemLevelFilter(0, 0)
            SetTradeSkillItemNameFilter('CoPpEr BaR')
            assert(not FindRecipeForFilterTest(2663))
        )LUA")));

    FWowItemTemplate Copper;
    Copper.Id = 2840;
    Copper.Name = TEXT("Copper Bar");
    Handler.ItemTemplates.Add(Copper.Id, Copper);
    WowLuaApi::UpdateTradeSkill(Lua.GetState());
    TestTrue(TEXT("A reagent reply exposes matching recipes without further typing"),
        Lua.ExecuteString(TEXT("assert(FindRecipeForFilterTest(2663) and not IsTradeSkillLinked())")));

    const FString Link = WowLuaApi::TradeSkillListLink(Lua.GetState(), 2018);
    const int32 Begin = Link.Find(TEXT("|H"));
    const int32 End = Link.Find(TEXT("|h"), ESearchCase::CaseSensitive, ESearchDir::FromStart, Begin + 2);
    if (!TestTrue(TEXT("Blacksmithing can be opened through a real profession link"), Begin >= 0 && End > Begin + 2
        && WowLuaApi::TryOpenTradeSkillLink(Lua.GetState(), Link.Mid(Begin + 2, End - Begin - 2)))) return false;
    TestTrue(TEXT("A linked list carries and applies both independent filters"),
        Lua.ExecuteString(TEXT(R"LUA(
            assert(IsTradeSkillLinked() == 1 and FindRecipeForFilterTest(2663))
            assert(GetTradeSkillItemNameFilter() == 'CoPpEr BaR')
            SetTradeSkillItemLevelFilter(7, 7)
            assert(not FindRecipeForFilterTest(2663))
            SetTradeSkillItemLevelFilter(2, 2)
            assert(FindRecipeForFilterTest(2663))
            SetTradeSkillItemNameFilter('Linen Cloth')
            assert(GetNumTradeSkills() == 0 and GetFirstTradeSkill() == 0)
            local lo, hi = GetTradeSkillNumMade(GetFirstTradeSkill())
            assert(lo == 1 and hi == 1 and not (hi > 1))
            assert(not FindRecipeForFilterTest(2663))
        )LUA")));
    return true;
}
#endif
