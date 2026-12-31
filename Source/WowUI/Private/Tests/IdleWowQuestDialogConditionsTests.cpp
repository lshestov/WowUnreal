#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
#include "Engine/GameInstance.h"
#include "Layout/Children.h"
#include "Misc/ScopeExit.h"
#include "Types/SlateAttributeMetaData.h"
#include "UObject/StrongObjectPtr.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/SWowQuestDialog.h"
#include "Widgets/Text/STextBlock.h"
#include "WowConnectionManager.h"
#include "WowLuaVM.h"
#include "WowUIManager.h"
#include "../LuaApi/LuaApiRegistry.h"

namespace
{
void CollectQuestConditionText(const TSharedRef<SWidget>& Widget, TSet<FString>& Text)
{
    if (Widget->GetType() == TEXT("STextBlock"))
        Text.Add(StaticCastSharedRef<STextBlock>(Widget)->GetText().ToString());
    FChildren* Children = Widget->GetChildren();
    for (int32 Index = 0; Children && Index < Children->Num(); ++Index)
        CollectQuestConditionText(Children->GetChildAt(Index), Text);
}

TSharedPtr<SButton> FindQuestConditionContinue(const TSharedRef<SWidget>& Widget)
{
    if (Widget->GetType() == TEXT("SButton"))
    {
        TSet<FString> Text;
        CollectQuestConditionText(Widget, Text);
        if (Text.Contains(TEXT("Continue"))) return StaticCastSharedRef<SButton>(Widget);
    }
    FChildren* Children = Widget->GetChildren();
    for (int32 Index = 0; Children && Index < Children->Num(); ++Index)
        if (auto Button = FindQuestConditionContinue(Children->GetChildAt(Index))) return Button;
    return {};
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudQuestDialogConditions, "WowUnreal.Hud.QuestDialogConditions",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FHudQuestDialogConditions::RunTest(const FString&)
{
    const TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    const TStrongObjectPtr<UGameInstance> Instance(NewObject<UGameInstance>());
    const TStrongObjectPtr<UWowUIManager> UI(NewObject<UWowUIManager>(Instance.Get()));
    auto& Handler = Connection->PacketHandler;
    auto& Entities = Handler.EntityManager;
    constexpr uint64 PlayerGuid = 77;
    Entities.LocalPlayerGuid = PlayerGuid;
    auto& Player = Entities.PromoteToTyped(PlayerGuid, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Player.SetField(UnitField::LEVEL, 69);
    Player.SetField(PlayerField::MAX_LEVEL, 70);
    auto& Quest = Handler.QuestDetails;
    Quest.QuestId = 151;
    Quest.QuestGiverGuid = 238;
    Quest.Title = TEXT("Poor Old Blanchy");
    Quest.RewardXP = 240;
    Quest.RewardMoney = 320;

    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Initialize Lua for the quest dialog"), Lua.Initialize())) return false;
    FWowLuaContext Context;
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Entities;
    Context.bQuestDialogActive = true;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); };

    int32 ContinueClicks = 0;
    const auto Dialog = SNew(SWowQuestDialog).OnQuestContinue_Lambda([&](uint64, uint32) { ++ContinueClicks; });
    Dialog->PrepareItems(*UI.Get(), Connection.Get(), Quest);
    Dialog->ShowQuestReward(Quest);
    TSet<FString> Rows;
    CollectQuestConditionText(Dialog, Rows);
    TestTrue(TEXT("Below cap, XP and the server's coin amount are available"),
        Rows.Contains(TEXT("Experience:")) && Lua.ExecuteString(TEXT(
            "assert(GetRewardXP()==240 and GetRewardMoney()==320 and GetQuestMoneyToGet()==0)")));

    Player.SetField(UnitField::LEVEL, 70);
    Player.SetField(PlayerField::MAX_LEVEL, 0);
    Dialog->ShowQuestReward(Quest);
    Rows.Reset();
    CollectQuestConditionText(Dialog, Rows);
    TestTrue(TEXT("An unknown cap preserves the packet XP and the native row"),
        Rows.Contains(TEXT("Experience:")) && Lua.ExecuteString(TEXT("assert(GetRewardXP()==240)")));
    Player.SetField(PlayerField::MAX_LEVEL, 70);
    Dialog->ShowQuestReward(Quest);
    Rows.Reset();
    CollectQuestConditionText(Dialog, Rows);
    TestTrue(TEXT("At the realm's cap, the reward page omits XP but preserves the coin reward"),
        !Rows.Contains(TEXT("Experience:")) && Lua.ExecuteString(TEXT(
            "assert(GetRewardXP()==0 and GetRewardMoney()==320)")));
    Dialog->ShowQuestDetails(Quest);
    Rows.Reset();
    CollectQuestConditionText(Dialog, Rows);
    TestFalse(TEXT("The quest offer also omits XP at the same cap"), Rows.Contains(TEXT("Experience:")));

    auto& Request = Quest.RequestedItems.Emplace();
    Request.bCanComplete = true;
    Request.Items.Add({1528, 8, 0});
    Request.Money = 90;
    Quest.RewardMoney = 0;
    Quest.RewardXP = 0;
    constexpr uint32 StackA = 101, StackB = 102, OutsideBags = 103;
    auto& A = Entities.PromoteToTyped(StackA, WowTypeMask::OBJECT | WowTypeMask::ITEM);
    auto& B = Entities.PromoteToTyped(StackB, WowTypeMask::OBJECT | WowTypeMask::ITEM);
    auto& Outside = Entities.PromoteToTyped(OutsideBags, WowTypeMask::OBJECT | WowTypeMask::ITEM);
    A.SetField(ObjectField::ENTRY, 1528);
    B.SetField(ObjectField::ENTRY, 1528);
    Outside.SetField(ObjectField::ENTRY, 1528);
    A.SetField(ItemField::STACK_COUNT, 5);
    B.SetField(ItemField::STACK_COUNT, 3);
    Outside.SetField(ItemField::STACK_COUNT, 100);
    Player.SetField(PlayerField::PACK_SLOT_START, StackA);
    Player.SetField(PlayerField::PACK_SLOT_START + 2, StackB);
    Dialog->ShowQuestDetails(Quest);

    const auto Button = FindQuestConditionContinue(Dialog);
    if (!TestTrue(TEXT("Find the native Continue button"), Button.IsValid())) return false;
    const auto ContinueEnabled = [&Dialog]
    {
        const auto Current = FindQuestConditionContinue(Dialog);
        if (!Current) return false;
        // A detached test widget has no Slate invalidation root to refresh bound attributes.
        FSlateAttributeMetaData::UpdateAllAttributes(*Current, FSlateAttributeMetaData::EInvalidationPermission::AllowInvalidation);
        return Current->IsEnabled();
    };
    TestFalse(TEXT("Detached from the world, enough items do not allow submission"), ContinueEnabled());
    Connection->State = EWowSessionState::WorldInGame;
    TestTrue(TEXT("The current stacks satisfy the request"),
        ContinueEnabled() && Lua.ExecuteString(TEXT(
            "assert(IsQuestCompletable()==1 and GetQuestMoneyToGet()==90 and GetRewardMoney()==0 and GetRewardXP()==0)")));
    B.SetField(ItemField::STACK_COUNT, 2);
    Button->SimulateClick();
    TestEqual(TEXT("A click before Slate refresh cannot submit with a missing item"), ContinueClicks, 0);
    TestTrue(TEXT("Losing one item disables Continue on the existing panel"),
        !ContinueEnabled() && Lua.ExecuteString(TEXT(
            "assert(select('#',IsQuestCompletable())==1 and IsQuestCompletable()==nil)")));
    B.SetField(ItemField::STACK_COUNT, 3);
    TestTrue(TEXT("Restoring the stack enables the same button"),
        FindQuestConditionContinue(Dialog) == Button && ContinueEnabled());
    Button->SimulateClick();
    TestEqual(TEXT("Exactly one valid click reaches the send delegate"), ContinueClicks, 1);
    Dialog->ContinueCurrentQuest();
    TestEqual(TEXT("A repeated action cannot resubmit the same pending request"), ContinueClicks, 1);
    TestFalse(TEXT("Continue waits for the server response"), ContinueEnabled());

    Player.SetField(PlayerField::PACK_SLOT_START + 2, 0);
    Player.SetField(PlayerField::BANK_SLOT_START, StackB);
    Dialog->ShowQuestDetails(Quest);
    if (!TestTrue(TEXT("A fresh server page recreates the Continue control"), FindQuestConditionContinue(Dialog).IsValid())) return false;
    TestTrue(TEXT("Bank stacks present in the player fields count alongside carried stacks"), ContinueEnabled());

    constexpr uint32 ShirtGuid = 104;
    auto& Shirt = Entities.PromoteToTyped(ShirtGuid, WowTypeMask::OBJECT | WowTypeMask::ITEM);
    Shirt.SetField(ObjectField::ENTRY, 38);
    Shirt.SetField(ItemField::STACK_COUNT, 1);
    const uint16 ShirtSlot = PlayerField::INV_SLOT_HEAD + 2 * PlayerField::EQUIPMENT_SLOT_SHIRT;
    Player.SetField(ShirtSlot, ShirtGuid);
    Request.Items.Add({38, 1, 0});
    Dialog->ShowQuestDetails(Quest);
    TestTrue(TEXT("An equipped quest requirement counts with carried and banked items"),
        Lua.ExecuteString(TEXT("assert(IsQuestCompletable()==1)")));
    Player.SetField(ShirtSlot, 0);
    TestTrue(TEXT("An item entity no longer in any qualifying slot does not count"),
        Lua.ExecuteString(TEXT("assert(IsQuestCompletable()==nil)")));
    Player.SetField(ShirtSlot, ShirtGuid);

    Request.bCanComplete = false;
    Dialog->ShowQuestDetails(Quest);
    TestTrue(TEXT("Sufficient items cannot override the server's refusal"),
        Lua.ExecuteString(TEXT("assert(IsQuestCompletable()==nil)")));
    Quest.RequestedItems.Reset();
    Quest.RequiredMoney = 120000;
    Dialog->ShowQuestReward(Quest);
    TestTrue(TEXT("On the reward page a signed fee is distinct from reward money"),
        Lua.ExecuteString(TEXT("assert(GetQuestMoneyToGet()==120000 and GetRewardMoney()==0)")));
    Context.bQuestDialogActive = false;
    TestTrue(TEXT("Outside conversation the getters expose no stale values"),
        Lua.ExecuteString(TEXT("assert(GetQuestMoneyToGet()==0 and GetRewardXP()==0 and IsQuestCompletable()==nil)")));
    return true;
}
#endif
