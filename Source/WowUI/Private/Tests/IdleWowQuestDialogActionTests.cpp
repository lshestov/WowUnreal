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
#include "WowQuestDialogActions.h"
#include "../LuaApi/LuaApiRegistry.h"

namespace
{
TSharedPtr<SButton> QuestActionButton(const TSharedRef<SWidget>& Widget, const FString& Label)
{
    if (!Widget->GetVisibility().IsVisible()) return nullptr;
    if (Widget->GetType() == TEXT("STextBlock") &&
        StaticCastSharedRef<STextBlock>(Widget)->GetText().ToString() == Label)
        for (auto Parent = Widget->GetParentWidget(); Parent; Parent = Parent->GetParentWidget())
            if (Parent->GetType() == TEXT("SButton")) return StaticCastSharedPtr<SButton>(Parent);
    FChildren* Children = Widget->GetChildren();
    for (int32 Index = 0; Index < Children->Num(); ++Index)
        if (auto Found = QuestActionButton(Children->GetChildAt(Index), Label)) return Found;
    return nullptr;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowQuestDialogActionTest, "WowUnreal.Hud.QuestDialogActions",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowQuestDialogActionTest::RunTest(const FString&)
{
    const TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& Packet = Connection->PacketHandler.QuestDetails;
    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Initialize Lua"), Lua.Initialize())) return false;
    FWowLuaContext Context;
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Connection->PacketHandler.EntityManager;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); };

    int32 Accepts = 0, Declines = 0, Continues = 0;
    TArray<int32> Rewards;
    TSharedPtr<SWowQuestDialog> Dialog;
    SAssignNew(Dialog, SWowQuestDialog)
        .OnQuestAccept_Lambda([&](uint64, uint32)
        {
            ++Accepts;
            Dialog->AcceptCurrentQuest();
        })
        .OnQuestDecline_Lambda([&]
        {
            ++Declines;
            Dialog->DismissCurrentQuest();
        })
        .OnQuestContinue_Lambda([&](uint64, uint32) { ++Continues; })
        .OnQuestComplete_Lambda([&](uint64, uint32, int32 Choice)
        {
            Rewards.Add(Choice);
            Dialog->CompleteCurrentQuest();
        });
    const auto ShowPacket = [&](bool bReward = false, bool bPvPRealm = false)
    {
        Context.bQuestDialogActive = true;
        Context.bQuestRewardPage = bReward;
        Context.ShownQuestDialogWidget = Dialog;
        if (bReward) Dialog->ShowQuestReward(Packet);
        else Dialog->ShowQuestDetails(Packet, bPvPRealm);
    };

    TestTrue(TEXT("Closed stages produce one nil per flag and no decisions"), Lua.ExecuteString(TEXT(
        "assert(select('#',QuestFlagsPVP())==1 and QuestFlagsPVP()==nil and QuestGetAutoAccept()==nil); "
        "AcceptQuest(); CompleteQuest(); GetQuestReward(); CloseQuest(); DeclineQuest()")) &&
        Accepts==0 && Declines==0 && Continues==0 && Rewards.IsEmpty());
    Packet.QuestGiverGuid = 12;
    Packet.QuestId = 12170;
    Packet.Title = TEXT("Blackriver Brawl");
    Packet.Flags = 0x2000;
    TestTrue(TEXT("The stock offer warning applies on a PvE realm"), WowQuestDialogActions::FlagsPvP(Packet, false) &&
        !WowQuestDialogActions::FlagsPvP(Packet, true));
    ShowPacket();
    TestTrue(TEXT("Lua accept requires the native PvP prompt and repeats cannot confirm it"),
        Lua.ExecuteString(TEXT("assert(QuestFlagsPVP()==1 and QuestGetAutoAccept()==nil); AcceptQuest(); AcceptQuest(); CompleteQuest()")) &&
        Accepts==0 && Continues==0);
    const auto PvpConfirm = QuestActionButton(Dialog.ToSharedRef(), TEXT("Accept"));
    if (!TestTrue(TEXT("The native PvP button is visible"), PvpConfirm.IsValid())) return false;
    PvpConfirm->SimulateClick();
    PvpConfirm->SimulateClick();
    TestTrue(TEXT("The PvP decision is dispatched once"), Accepts==1 && !Dialog->GetVisibility().IsVisible());

    Packet.Flags = 0x80000;
    Packet.bAutoAccepted = true;
    ShowPacket();
    TestTrue(TEXT("An auto-accepted offer only closes"), Lua.ExecuteString(TEXT(
        "assert(QuestFlagsPVP()==nil and select('#',QuestGetAutoAccept())==1 and QuestGetAutoAccept()==1); AcceptQuest(); AcceptQuest()")) &&
        Accepts==1 && !Dialog->GetVisibility().IsVisible());
    Packet.Flags = 0;
    Packet.bAutoAccepted = false;
    ShowPacket();
    TestTrue(TEXT("Explicit close dismisses once and a later decline cannot reopen it"), Lua.ExecuteString(TEXT(
        "CloseQuest(); DeclineQuest(); AcceptQuest()")) && Declines==1 && Accepts==1 && !Dialog->GetVisibility().IsVisible());
    ShowPacket();
    TestTrue(TEXT("An ordinary accept sends once after reopening"), Lua.ExecuteString(TEXT(
        "AcceptQuest(); AcceptQuest(); GetQuestReward()")) && Accepts==2 && Rewards.IsEmpty());

    Packet.QuestId = 33;
    Packet.ChoiceRewards = {{80, 1, 0}, {6070, 1, 0}};
    ShowPacket(true);
    TestTrue(TEXT("Choice validation preserves the Lua error and leaves a choice to be made"), Lua.ExecuteString(TEXT(
        "local ok,why=pcall(GetQuestReward,0); assert(not ok and why:find('Invalid reward choice',1,true)); "
        "assert(not pcall(GetQuestReward,3)); CompleteQuest()")) && Rewards.IsEmpty() && Continues==0);
    TestTrue(TEXT("A supplied one-based choice is sent as the correct zero-based reward once"), Lua.ExecuteString(TEXT(
        "GetQuestReward(2); GetQuestReward(1)")) && Rewards.Num()==1 && Rewards[0]==1);

    Packet.RequiredMoney = 100000;
    ShowPacket(true);
    TestTrue(TEXT("Lua cannot confirm charged selection or replace its chosen item"), Lua.ExecuteString(TEXT(
        "GetQuestReward(2); GetQuestReward(1); AcceptQuest(); CompleteQuest()")) && Rewards.Num()==1);
    const auto PaidConfirm = QuestActionButton(Dialog.ToSharedRef(), TEXT("Complete Quest"));
    if (!TestTrue(TEXT("The native paid confirmation is visible"), PaidConfirm.IsValid())) return false;
    PaidConfirm->SimulateClick();
    PaidConfirm->SimulateClick();
    TestTrue(TEXT("Paid consent dispatches exactly the chosen reward"), Rewards.Num()==2 && Rewards.Last()==1);

    FWowQuestDetails Offer;
    Offer.QuestGiverGuid = 12;
    Offer.QuestId = 9156;
    Offer.Activate = 1;
    FWowGossipMenu Menu;
    Menu.Guid = Offer.QuestGiverGuid;
    Menu.Revision = 8;
    Menu.PendingQuestId = Offer.QuestId;
    using WowQuestDialogActions::CanReturnToSourceMenu;
    TestTrue(TEXT("A selected row matches its current source menu even when the offer carries autoLaunched"),
        CanReturnToSourceMenu(Offer, Menu, 8, 30));
    TestFalse(TEXT("Direct offer without visible menu provenance cannot reopen gossip"),
        CanReturnToSourceMenu(Offer, Menu, 0, 30));
    TestFalse(TEXT("A previous menu revision cannot reopen gossip"),
        CanReturnToSourceMenu(Offer, Menu, 7, 30));
    Offer.DividerGuid = 41;
    TestFalse(TEXT("A party share cannot reopen gossip even when list provenance matches"),
        CanReturnToSourceMenu(Offer, Menu, 8, 12));
    Offer.DividerGuid = 0;
    Offer.bAutoAccepted = true;
    TestFalse(TEXT("An already accepted quest cannot reopen gossip"),
        CanReturnToSourceMenu(Offer, Menu, 8, 30));
    Offer.bAutoAccepted = false;
    Menu.PendingQuestId = 9123;
    TestFalse(TEXT("An unrelated pending row cannot reopen gossip"),
        CanReturnToSourceMenu(Offer, Menu, 8, 30));

    double RetryAt = 0.0;
    TestTrue(TEXT("Progress requests suppress repeated input but permit a later manual retry"),
        WowQuestDialogActions::TryBeginProgressRequest(10.0, RetryAt) &&
        !WowQuestDialogActions::TryBeginProgressRequest(10.0, RetryAt) &&
        !WowQuestDialogActions::TryBeginProgressRequest(12.99, RetryAt) &&
        WowQuestDialogActions::TryBeginProgressRequest(13.0, RetryAt));
    RetryAt = 0.0;
    TestTrue(TEXT("A newly opened progress page is immediately eligible"),
        WowQuestDialogActions::TryBeginProgressRequest(13.01, RetryAt));
    return true;
}
#endif
