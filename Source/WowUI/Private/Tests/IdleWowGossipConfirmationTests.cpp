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

#endif
