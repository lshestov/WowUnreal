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
#include "WowOpcodes.h"
#include "WowUpdateFields.h"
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

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowQuestReturnTest, "WowUnreal.Hud.QuestGiverReturn",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowQuestReturnTest::RunTest(const FString&)
{
    const TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& Handler = Connection->PacketHandler;
    auto& Quest = Handler.QuestDetails;
    constexpr uint64 Npc = 0xF130000337000012ULL;
    constexpr uint64 Board = 0xF110000001000013ULL;
    constexpr uint64 Item = 0x4000000000000014ULL;
    constexpr uint64 Player = 12;
    Handler.EntityManager.LocalPlayerGuid = Player;
    Handler.EntityManager.PromoteToTyped(Player, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Handler.EntityManager.PromoteToTyped(Item, WowTypeMask::OBJECT | WowTypeMask::ITEM);
    auto& Object = Handler.EntityManager.PromoteToTyped(Board, WowTypeMask::OBJECT | WowTypeMask::GAMEOBJECT);
    Object.SetField(GameObjectField::BYTES_1, uint32(WowGameObjectType::QUESTGIVER) << 8);
    auto& Unit = Handler.EntityManager.PromoteToTyped(Npc, WowTypeMask::OBJECT | WowTypeMask::UNIT);
    Unit.SetField(UnitField::NPC_FLAGS, WowNpcFlags::GOSSIP | WowNpcFlags::QUESTGIVER);
    TArray<uint32> Messages;
    TArray<uint8> Expected;
    const uint64 NpcGuid = Npc;
    Expected.Append(reinterpret_cast<const uint8*>(&NpcGuid), sizeof(NpcGuid));
    Handler.OnSendPacket.BindLambda([&](uint32 Op, const TArray<uint8>& Bytes)
    {
        TestTrue(TEXT("Return addresses the original giver"), Expected == Bytes);
        Messages.Add(Op);
    });
    TArray<uint64> Uses;
    Handler.OnReopenQuestObject.BindLambda([&](const FWowEntity& Target) { Uses.Add(Target.Guid); });

    Quest.QuestId = 18;
    Quest.QuestGiverGuid = Npc;
    Quest.Activate = 1;
    TestTrue(TEXT("A direct NPC page resumes gossip before considering autoLaunched"),
        Handler.ReopenQuestGiver() && Messages.Num() == 1 && Messages.Last() == 0x017B);
    Unit.SetField(UnitField::NPC_FLAGS, WowNpcFlags::QUESTGIVER);
    TestFalse(TEXT("The same page closes locally on a quest-only NPC"), Handler.ReopenQuestGiver());

    const auto Progress = [&](uint32 CloseOnCancel)
    {
        TArray<uint8> Body = Expected;
        const auto Write = [&](uint32 Value) { Body.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value)); };
        Write(18);
        Body.AddZeroed(2 + 8); // title, description, emote pair
        Write(CloseOnCancel);
        Body.AddZeroed(16); // flags, party size, money, item count
        for (int32 Index = 0; Index < 4; ++Index) Write(1);
        Handler.HandlePacket(WowOpcode::SMSG_QUESTGIVER_REQUEST_ITEMS, Body);
    };
    Progress(1);
    TestTrue(TEXT("Progress close-on-cancel is retained"),
        Quest.RequestedItems.IsSet() && Quest.Activate && !Handler.ReopenQuestGiver());
    Progress(0);
    TestTrue(TEXT("A non-launched progress page reopens the ordinary quest list"),
        !Quest.Activate && Handler.ReopenQuestGiver() && Messages.Num() == 2 && Messages.Last() == 0x0184);

    Quest.QuestGiverGuid = Board;
    TestTrue(TEXT("A board uses the world interaction path"),
        Handler.ReopenQuestGiver() && Uses.Num() == 1 && Uses.Last() == Board);
    Quest.Activate = 1;
    TestFalse(TEXT("An auto-launched board does not fire twice"), Handler.ReopenQuestGiver());
    Quest.Activate = 0;
    for (uint64 Source : {Item, Player, uint64(0), uint64(999)})
    {
        Quest.QuestGiverGuid = Source;
        TestFalse(TEXT("Items, players and missing sources never send a hello"), Handler.ReopenQuestGiver());
    }
    Quest.QuestGiverGuid = Player;
    Quest.DividerGuid = 41;
    TestFalse(TEXT("A party share is handled separately"), Handler.ReopenQuestGiver());
    Quest.QuestGiverGuid = Npc;
    Quest.DividerGuid = 0;
    Quest.bAutoAccepted = true;
    TestFalse(TEXT("Already accepted offers stay closed"), Handler.ReopenQuestGiver());
    TestTrue(TEXT("Only the expected returns were dispatched"), Messages.Num() == 2 && Uses.Num() == 1);
    return true;
}
#endif
