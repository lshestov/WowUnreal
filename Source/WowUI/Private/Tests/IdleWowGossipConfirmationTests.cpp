#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && !UE_BUILD_SHIPPING

#include "Layout/Children.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/SWowQuestDialog.h"
#include "Widgets/Text/STextBlock.h"

namespace
{
TSharedPtr<SWidget> FindGossipText(const TSharedRef<SWidget>& Widget, const FString& Text)
{
    if (!Widget->GetVisibility().IsVisible()) return nullptr;
    if (Widget->GetType() == TEXT("STextBlock") && StaticCastSharedRef<STextBlock>(Widget)->GetText().ToString() == Text)
        return Widget;
    FChildren* Children = Widget->GetChildren();
    for (int32 Index = 0; Index < Children->Num(); ++Index)
        if (auto Found = FindGossipText(Children->GetChildAt(Index), Text)) return Found;
    return nullptr;
}

TSharedPtr<SButton> FindGossipButton(const TSharedRef<SWidget>& Widget, const FString& Text)
{
    for (auto Parent = FindGossipText(Widget, Text); Parent; Parent = Parent->GetParentWidget())
        if (Parent->GetType() == TEXT("SButton") && Parent->IsEnabled()) return StaticCastSharedPtr<SButton>(Parent);
    return nullptr;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowGossipConfirmationTest, "WowUnreal.UI.GossipConfirmation",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowGossipConfirmationTest::RunTest(const FString&)
{
    const FString Question(TEXT("Change this setting?"));
    int32 Accepts = 0;
    TSharedPtr<SWowQuestDialog> Dialog;
    SAssignNew(Dialog, SWowQuestDialog).OnGossipOption_Lambda([&](uint32 Option, uint64 Revision)
    {
        TestTrue(TEXT("The row supplies its wire ID and displayed menu revision"), Option == 3 && Revision == 1);
        Dialog->ShowGossipConfirmation(Question, 100000, FSimpleDelegate::CreateLambda([&] { ++Accepts; }));
    });
    FWowGossipMenu Menu;
    Menu.Revision = 1;
    Menu.Options.Add({3, 0, false, 100000, TEXT("Change setting"), Question});
    Dialog->ShowGossip(Menu);

    const auto Row = FindGossipButton(Dialog.ToSharedRef(), TEXT("Change setting"));
    if (!TestTrue(TEXT("The paid option is an enabled menu row"), Row.IsValid())) return false;
    Row->SimulateClick();
    const auto Cancel = FindGossipButton(Dialog.ToSharedRef(), TEXT("Cancel"));
    const auto StaleAccept = FindGossipButton(Dialog.ToSharedRef(), TEXT("Accept"));
    if (!TestTrue(TEXT("Confirmation shows the question, price and both choices"), Cancel && StaleAccept &&
        FindGossipText(Dialog.ToSharedRef(), Question) && FindGossipText(Dialog.ToSharedRef(), TEXT("10")))) return false;
    Cancel->SimulateClick();
    TestTrue(TEXT("Cancel reveals the same menu without consent"), Accepts == 0 && !Dialog->IsConfirmingGossip() &&
        FindGossipButton(Dialog.ToSharedRef(), TEXT("Change setting")) == Row);

    Row->SimulateClick();
    StaleAccept->SimulateClick();
    TestTrue(TEXT("A dismissed confirmation cannot accept a newer prompt"), Accepts == 0 && Dialog->IsConfirmingGossip());
    const auto Accept = FindGossipButton(Dialog.ToSharedRef(), TEXT("Accept"));
    if (!TestTrue(TEXT("The current prompt still has an Accept button"), Accept.IsValid())) return false;
    Accept->SimulateClick();
    Accept->SimulateClick();
    TestTrue(TEXT("Accept acts once and dismisses its prompt"), Accepts == 1 && !Dialog->IsConfirmingGossip());

    Row->SimulateClick();
    const auto ReplacedAccept = FindGossipButton(Dialog.ToSharedRef(), TEXT("Accept"));
    Menu.Revision = 2;
    Dialog->ShowGossip(Menu);
    if (ReplacedAccept) ReplacedAccept->SimulateClick();
    TestTrue(TEXT("A new menu discards the old confirmation"), Accepts == 1 && Dialog->IsShowingGossip(2) && !Dialog->IsConfirmingGossip());
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowQuestConfirmationTest, "WowUnreal.UI.QuestConfirmation",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowQuestConfirmationTest::RunTest(const FString&)
{
    int32 Completed = 0;
    int32 Declined = 0;
    int32 Accepted = 0;
    TSharedPtr<SWowQuestDialog> Dialog;
    SAssignNew(Dialog, SWowQuestDialog)
        .OnQuestComplete_Lambda([&](uint64 Giver, uint32 Quest, int32 Choice)
        {
            TestTrue(TEXT("Completion preserves giver, quest and choice"), Giver == 34210 && Quest == 13846 && Choice == 0);
            ++Completed;
        })
        .OnQuestDecline_Lambda([&] { ++Declined; })
        .OnQuestAccept_Lambda([&](uint64 Giver, uint32 Quest)
        {
            TestTrue(TEXT("PvP acceptance preserves giver and quest"), Giver == 27120 && Quest == 12170);
            ++Accepted;
        });

    FWowQuestDetails Paid;
    Paid.QuestGiverGuid = 34210;
    Paid.QuestId = 13846;
    Paid.RequiredMoney = 100000;
    Paid.Title = TEXT("Contributin' To The Cause");
    const auto FindButton = [&](const TCHAR* Caption) { return FindGossipButton(Dialog.ToSharedRef(), Caption); };
    const auto FindText = [&](const TCHAR* Caption) { return FindGossipText(Dialog.ToSharedRef(), Caption); };
    Dialog->ShowQuestReward(Paid);
    TestTrue(TEXT("The reward page displays a fee and no false payout"),
        FindText(TEXT("Required Money:")) && FindText(TEXT("10")) && !FindText(TEXT("You will receive:")));
    const auto Complete = FindButton(TEXT("Complete Quest"));
    if (!TestTrue(TEXT("The reward page has its Complete Quest action"), Complete.IsValid())) return false;
    Complete->SimulateClick();
    const auto OldConfirm = FindButton(TEXT("Complete Quest"));
    const auto Cancel = FindButton(TEXT("Cancel"));
    if (!TestTrue(TEXT("The first click opens a ten-gold prompt without spending"),
        OldConfirm && OldConfirm != Complete && Cancel && FindText(TEXT("10")) && Completed == 0)) return false;
    Cancel->SimulateClick();
    OldConfirm->SimulateClick();
    TestTrue(TEXT("Cancel closes the offer and invalidates its confirmation"),
        Declined == 1 && Completed == 0 && !Dialog->GetVisibility().IsVisible());

    Dialog->ShowQuestReward(Paid);
    Dialog->CompleteCurrentQuest();
    TestTrue(TEXT("Escape uses the same cancellation as the button"), Dialog->CancelConfirmation() && Declined == 2);
    Dialog->ShowQuestReward(Paid);
    Dialog->CompleteCurrentQuest();
    const auto WrongGiver = FindButton(TEXT("Complete Quest"));
    FWowQuestDetails Replacement = Paid;
    Replacement.QuestGiverGuid = 12;
    Dialog->ShowQuestReward(Replacement);
    if (!TestTrue(TEXT("The replaced prompt had a confirmation button"), WrongGiver.IsValid())) return false;
    WrongGiver->SimulateClick();
    TestEqual(TEXT("A new giver invalidates the old purchase"), Completed, 0);

    Dialog->ShowQuestReward(Paid);
    Dialog->CompleteCurrentQuest();
    const auto Confirm = FindButton(TEXT("Complete Quest"));
    if (!TestTrue(TEXT("The current offer is confirmable"), Confirm.IsValid())) return false;
    Confirm->SimulateClick();
    Confirm->SimulateClick();
    TestTrue(TEXT("A valid confirmation completes exactly once and closes"), Completed == 1 && !Dialog->GetVisibility().IsVisible());

    Paid.RequiredMoney = 0;
    Dialog->ShowQuestReward(Paid);
    Dialog->CompleteCurrentQuest();
    TestEqual(TEXT("Free quests complete on the first click"), Completed, 2);

    FWowQuestDetails PvP;
    PvP.QuestGiverGuid = 27120;
    PvP.QuestId = 12170;
    PvP.Flags = 0x2000;
    Dialog->ShowQuestDetails(PvP, false);
    Dialog->AcceptCurrentQuest();
    const auto ConfirmPvP = FindButton(TEXT("Accept"));
    if (!TestTrue(TEXT("A PvE realm requires consent for the PvP quest"), ConfirmPvP && Accepted == 0 &&
        FindText(TEXT("Accepting this quest will flag you for PvP as long as the quest is in your log.  Do you wish to accept?")))) return false;
    ConfirmPvP->SimulateClick();
    TestEqual(TEXT("The PvP prompt accepts once"), Accepted, 1);
    Dialog->ShowQuestDetails(PvP, true);
    Dialog->AcceptCurrentQuest();
    TestEqual(TEXT("On PvP realms the first click accepts"), Accepted, 2);

    FWowGossipMenu Menu;
    Menu.Revision = 2;
    Menu.bQuestList = true;
    Menu.Quests.Add({40, 3, 0, 10, false, TEXT("Incomplete quest")});
    Menu.Quests.Add({41, 2, 0, 10, false, TEXT("Available quest")});
    Dialog->ShowGossip(Menu);
    TestTrue(TEXT("An icon 3 quest belongs to the current section without being complete"),
        Menu.Quests[0].IsActive() && !Menu.Quests[0].IsComplete() && FindText(TEXT("Current Quests")) &&
        FindText(TEXT("Available Quests")));
    return true;
}

#endif
