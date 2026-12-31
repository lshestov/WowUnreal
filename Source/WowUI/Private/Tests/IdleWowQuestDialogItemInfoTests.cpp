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
#include "WowUpdateFields.h"
#include "../LuaApi/LuaApiRegistry.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowQuestDialogItemInfoTest, "WowUnreal.Hud.QuestDialogItemInfo",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowQuestDialogItemInfoTest::RunTest(const FString&)
{
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsLoaded() || !Dbc.IsDeferredLoaded())
    {
        FString DataPath;
        FMpqManager Mpq;
        if (!TestTrue(TEXT("Open the 12340 item display records"),
            FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath) && Mpq.Initialize(DataPath))) return false;
        if (!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
        if (!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);
    }
    const auto* PeltDisplay = Dbc.ItemDisplayInfo().GetById(8952);
    const auto* ShoesDisplay = Dbc.ItemDisplayInfo().GetById(16854);
    if (!TestTrue(TEXT("The pelt and the shoes have distinct stock icons"), PeltDisplay && ShoesDisplay &&
        !PeltDisplay->Icon1.IsEmpty() && !ShoesDisplay->Icon1.IsEmpty() && PeltDisplay->Icon1 != ShoesDisplay->Icon1)) return false;

    const TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& Packets = Connection->PacketHandler;
    auto& Details = Packets.QuestDetails;
    Packets.EntityManager.LocalPlayerGuid = 1;
    auto& Player = Packets.EntityManager.PromoteToTyped(1, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Player.SetField(UnitField::LEVEL, 10);

    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Initialize the quest Lua API"), Lua.Initialize())) return false;
    FWowLuaContext Context;
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Packets.EntityManager;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); };

    TestTrue(TEXT("Cold dialogue state has zero counts, an empty slot tuple, and an error for an invalid slot or kind"),
        Lua.ExecuteString(TEXT(R"LUA(
        function counts(required, reward, choice)
            assert(select('#', GetNumQuestItems()) == 1 and GetNumQuestItems() == required)
            assert(select('#', GetNumQuestRewards()) == 1 and GetNumQuestRewards() == reward)
            assert(select('#', GetNumQuestChoices()) == 1 and GetNumQuestChoices() == choice)
        end
        function item(kind, row, name, icon, count, quality, usable)
            assert(select('#', GetQuestItemInfo(kind, row)) == 5)
            local n, t, c, q, u = GetQuestItemInfo(kind, row)
            assert(n == name and t == icon and c == count and q == quality and u == usable)
        end
        emptyIcon = 'Interface\\Icons\\INV_Misc_QuestionMark'
        counts(0, 0, 0)
        item('choice', 1, '', emptyIcon, 0, 0, 1)
        for _, row in ipairs({0, -1, 7, 'bad', math.huge, 0/0}) do
            local ok, err = pcall(GetQuestItemInfo, 'choice', row)
            assert(not ok and err:find('Invalid quest item', 1, true))
        end
        assert(not pcall(GetQuestItemInfo, 'other', 1))
        assert(not pcall(GetQuestItemInfo, 'choice'))
    )LUA")));

    Details.QuestId = 33;
    Context.bQuestDialogActive = true;
    Details.RequestedItems.Emplace().Items.Add({50432, 8, 8952});
    TestTrue(TEXT("The required slot exposes its packet icon and count before the template arrives"),
        Lua.ExecuteString(*FString::Printf(TEXT(R"LUA(
        peltIcon = 'Interface\\Icons\\%s'
        counts(1, 0, 0)
        item('ReQuIrEd', '1', '', peltIcon, 8, 0, 1)
        item('required', 6, '', emptyIcon, 1, 0, 1)
    )LUA"), *PeltDisplay->Icon1)));

    auto& Pelt = Packets.ItemTemplates.Add(50432);
    Pelt.Id = 50432;
    Pelt.Name = TEXT("Diseased Wolf Pelt");
    Pelt.DisplayId = 16854; // The item query must not replace the dialogue's display ID.
    Pelt.Quality = 1;
    Details.RequestedItems->Items.Add({50432, 1, 0});
    Details.RequestedItems->Items.Add({50432, 1, 8952});
    TestTrue(TEXT("Loaded non-equipment has quality minus one and a missing display ends required-item counting"),
        Lua.ExecuteString(TEXT("counts(1, 0, 0); item('required', 1, 'Diseased Wolf Pelt', peltIcon, 8, -1, 1)")));

    Details = {};
    Details.QuestId = 33;
    Details.ChoiceRewards.Add({80, 1, 16854});
    Details.ChoiceRewards.Add({6070, 1, 17173});
    Details.RewardItems.Add({6078, 2, 18664});
    auto& Shoes = Packets.ItemTemplates.Add(80);
    Shoes.Id = 80;
    Shoes.Name = TEXT("Soft Fur-lined Shoes");
    Shoes.InventoryType = 8;
    Shoes.Quality = 2;
    Shoes.RequiredLevel = 11;
    TestTrue(TEXT("Choice and guaranteed counts remain separate, and unusable equipment yields nil"),
        Lua.ExecuteString(*FString::Printf(TEXT(R"LUA(
        shoesIcon = 'Interface\\Icons\\%s'
        counts(0, 1, 2)
        item('choice', 1, 'Soft Fur-lined Shoes', shoesIcon, 1, 2, nil)
        assert(select(3, GetQuestItemInfo('reward', 1)) == 2)
    )LUA"), *ShoesDisplay->Icon1)));

    Player.SetField(UnitField::LEVEL, 11);
    TestTrue(TEXT("Equipment meeting the requirement yields a numeric one"),
        Lua.ExecuteString(TEXT("item('choice', 1, 'Soft Fur-lined Shoes', shoesIcon, 1, 2, 1)")));
    Context.bQuestDialogActive = false;
    TestTrue(TEXT("A closed dialogue hides cached choices and rewards"), Lua.ExecuteString(TEXT(R"LUA(
        counts(0, 0, 0)
        item('choice', 1, '', emptyIcon, 0, 0, 1)
        item('reward', 1, '', emptyIcon, 0, 0, 1)
    )LUA")));
    return true;
}
#endif
