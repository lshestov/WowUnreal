#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
#include "Layout/Children.h"
#include "Misc/ScopeExit.h"
#include "UObject/StrongObjectPtr.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/SWowQuestDialog.h"
#include "Widgets/Text/STextBlock.h"
#include "WowConnectionManager.h"
#include "WowLuaVM.h"
#include "WowQuestMenuUi.h"
#include "WowUpdateFields.h"
#include "../LuaApi/LuaApiRegistry.h"

namespace
{
TSharedPtr<SButton> FindQuestMenuButton(const TSharedRef<SWidget>& Widget, const FString& Title)
{
    if (!Widget->GetVisibility().IsVisible()) return nullptr;
    if (Widget->GetType() == TEXT("STextBlock") &&
        StaticCastSharedRef<STextBlock>(Widget)->GetText().ToString() == Title)
    {
        for (auto Parent = Widget->GetParentWidget(); Parent; Parent = Parent->GetParentWidget())
            if (Parent->GetType() == TEXT("SButton")) return StaticCastSharedPtr<SButton>(Parent);
    }

    FChildren* Children = Widget->GetChildren();
    for (int32 Index = 0; Index < Children->Num(); ++Index)
        if (auto Found = FindQuestMenuButton(Children->GetChildAt(Index), Title)) return Found;
    return nullptr;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowQuestMenuPresentationTest, "WowUnreal.Hud.QuestMenuPresentation",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowQuestMenuPresentationTest::RunTest(const FString&)
{
    const TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& Packets = Connection->PacketHandler;
    auto& Menu = Packets.GossipMenu;
    Menu.Guid = 123;
    Menu.Revision = 42;
    Menu.Quests = {
        {9156, 2, 0, 21, false, TEXT("Wanted: Knucklerot and Luzran")},
        {20, 3, 0, 21, false, TEXT("In progress")},
        {11945, 2, 0x1000, 72, false, TEXT("Preparing for the Worst")},
        {21, 2, 0, -1, true, TEXT("Repeatable")},
    };
    Packets.EntityManager.LocalPlayerGuid = 1;
    auto& Player = Packets.EntityManager.PromoteToTyped(1, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Player.SetField(UnitField::LEVEL, 27);

    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Initialize Lua"), Lua.Initialize())) return false;
    FWowLuaContext Context;
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Packets.EntityManager;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); };

    TestTrue(TEXT("A packet retained without a shown menu does not expose rows"), Lua.ExecuteString(TEXT(
        "assert(GetNumGossipAvailableQuests()==0 and select('#',GetGossipAvailableQuests())==0)")));
    Context.ShownQuestMenuRevision = Menu.Revision;
    TestTrue(TEXT("The stock gossip return groups contain five values per available quest"), Lua.ExecuteString(TEXT(R"LUA(
        assert(GetNumGossipAvailableQuests()==3 and GetNumAvailableQuests()==0)
        assert(select('#', GetGossipAvailableQuests())==15)
        local title,level,trivial,daily,repeatable, t2,l2,tr2,d2,r2, t3,l3,tr3,d3,r3=GetGossipAvailableQuests()
        assert(title=='Wanted: Knucklerot and Luzran' and level==21 and trivial==nil and daily==nil and repeatable==nil)
        assert(t2=='Preparing for the Worst' and l2==72 and tr2==nil and d2==1 and r2==nil)
        assert(t3=='Repeatable' and l3==-1 and tr3==nil and d3==nil and r3==1)
    )LUA")));
    const TCHAR* Title = TEXT("Wanted: Knucklerot and Luzran");
    const TCHAR* TrivialTitle = TEXT("Wanted: Knucklerot and Luzran (low level)");
    uint32 SelectedQuest = 0;
    const auto Dialog = SNew(SWowQuestDialog).OnGossipQuest_Lambda([&](uint32 Id) { SelectedQuest = Id; });
    Dialog->ShowGossip(Menu, 27);
    TestTrue(TEXT("At the exact green-range boundary the raw title remains an enabled row"),
        FindQuestMenuButton(Dialog, Title).IsValid() && !FindQuestMenuButton(Dialog, TrivialTitle));

    Player.SetField(UnitField::LEVEL, 28);
    Dialog->ShowGossip(Menu, 28);
    const auto TrivialRow = FindQuestMenuButton(Dialog, TrivialTitle);
    if (!TestTrue(TEXT("One player level higher changes the visible native title"), TrivialRow.IsValid())) return false;
    TrivialRow->SimulateClick();
    TestEqual(TEXT("The formatted low-level row still selects its original quest"), SelectedQuest, 9156u);
    TestTrue(TEXT("The Lua class changes on the same boundary"), Lua.ExecuteString(TEXT(
        "assert(select(3,GetGossipAvailableQuests())==1)")));
    TestTrue(TEXT("A scalable repeatable and a daily use separate stock artwork"),
        FCString::Strcmp(WowQuestMenuUi::AvailableIcons[WowQuestMenuUi::AvailableIconIndex(Menu.Quests[2])],
            TEXT("Interface\\GossipFrame\\DailyQuestIcon")) == 0 &&
        FCString::Strcmp(WowQuestMenuUi::AvailableIcons[WowQuestMenuUi::AvailableIconIndex(Menu.Quests[3])],
            TEXT("Interface\\GossipFrame\\DailyActiveQuestIcon")) == 0);
    TestTrue(TEXT("Only a trivial active quest in the quest-list panel uses the lighter tint"),
        WowQuestMenuUi::IconIntensity(true, true) == .75f &&
        WowQuestMenuUi::IconIntensity(true, false) == .5f &&
        WowQuestMenuUi::IconIntensity(false, false) == 1.f);

    Menu.bQuestList = true;
    Dialog->ShowGossip(Menu, 28);
    TestTrue(TEXT("The NPC quest-list presentation also marks active trivial quests"),
        FindQuestMenuButton(Dialog, TEXT("In progress (low level)")).IsValid() &&
        FindQuestMenuButton(Dialog, TEXT("Repeatable")).IsValid());
    TestTrue(TEXT("Quest-list APIs separate the active and available one-based indices"), Lua.ExecuteString(TEXT(R"LUA(
        assert(GetNumGossipAvailableQuests()==0 and GetNumAvailableQuests()==3)
        assert(GetAvailableTitle(2)=='Preparing for the Worst' and GetAvailableTitle(4)==nil)
        local trivial,daily,repeatable=GetAvailableQuestInfo(2)
        assert(select('#',GetAvailableQuestInfo(2))==3 and trivial==nil and daily==1 and repeatable==nil)
        assert(IsActiveQuestTrivial(1)==1 and IsActiveQuestTrivial(2)==nil)
    )LUA")));
    Menu.Revision++;
    TestTrue(TEXT("A replaced packet is hidden until its own menu opens"), Lua.ExecuteString(TEXT(
        "assert(GetNumAvailableQuests()==0 and IsActiveQuestTrivial(1)==nil)")));
    return true;
}
#endif
