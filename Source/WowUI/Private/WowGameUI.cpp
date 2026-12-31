#include "WowGameUI.h"
#include "WowUiText.h"
#include "WowQuestDialogActions.h"
#include "WowQuestDialogText.h"
#include "WowQuestMenuReadiness.h"
#include "Formats/Dbc/DbcStore.h"
#include "Widgets/SWowLootWindow.h"
#include "Widgets/SWowTradeWindow.h"
#include "Widgets/SWowVendorWindow.h"
#include "Widgets/SWowQuestDialog.h"
#include "WowUIManager.h"
#include "WowEventSystem.h"
#include "WowLuaVM.h"
#include "LuaApi/LuaApiRegistry.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "WowConnectionManager.h"
#include "Engine/Engine.h"
#include "HAL/PlatformTime.h"
#include "Engine/GameViewportClient.h"
#include "Widgets/Layout/SConstraintCanvas.h"
#include "Framework/Application/SlateApplication.h"
#include "Widgets/Layout/SDPIScaler.h"
#include "Engine/UserInterfaceSettings.h"

DEFINE_LOG_CATEGORY_STATIC(LogWowGameUI, Log, All);

static FString FormatNpcText(const FString& Text, UWowConnectionManager* Connection)
{
    const auto* Player = Connection ? Connection->PacketHandler.EntityManager.GetLocalPlayer() : nullptr;
    const auto* Race = Player ? FDbcStore::Get().ChrRaces().GetById(Player->GetRaceId()) : nullptr;
    return WowQuestText(Text, Connection ? Connection->GetCharacterName() : FString(),
        Player ? Player->GetClassId() : 0, Race ? Race->Name : FString(), Player && Player->GetGenderId() == 1);
}

static FWowQuestDetails FormatQuest(const FWowQuestDetails& Input, UWowConnectionManager* Connection)
{
    auto Quest = Input;
    for (auto* Text : {&Quest.Title, &Quest.Details, &Quest.Objectives})
        *Text = FormatNpcText(*Text, Connection);
    return Quest;
}

static void TriggerQuestCompletionTutorial(UWorld* World, const UWowConnectionManager* Connection)
{
    constexpr int32 QuestCompletionTutorial = 34;
    if (!World || !Connection || Connection->GetState() != EWowSessionState::WorldInGame) return;
    auto* GameInstance = World->GetGameInstance();
    auto* UI = GameInstance ? GameInstance->GetSubsystem<UWowUIManager>() : nullptr;
    if (UI && UI->IsUILoaded() && UI->GetLuaVM())
        WowLuaApi::TriggerTutorial(UI->GetLuaVM()->GetState(), QuestCompletionTutorial);
}

UWowGameUI::UWowGameUI()
{
    PrimaryComponentTick.bCanEverTick = false;
}

bool UWowGameUI::CloseActiveWindow()
{
    if(TradeWindow.IsValid() && TradeWindow->GetVisibility().IsVisible()) { OnCancelTrade(); return true; }
    if(VendorWindow.IsValid() && VendorWindow->GetVisibility().IsVisible()) { OnCloseVendor(); return true; }
    if(LootWindow.IsValid() && LootWindow->GetVisibility().IsVisible()) { OnCloseLoot(); return true; }
    if (QuestDialog.IsValid() && QuestDialog->GetVisibility().IsVisible())
    {
        if (QuestDialog->CancelConfirmation()) return true;
        QuestDialog->DismissCurrentQuest();
        return true;
    }
    return false;
}

void UWowGameUI::BeginPlay()
{
    Super::BeginPlay();
    CreateWidgets();
}

void UWowGameUI::EndPlay(const EEndPlayReason::Type Reason)
{
    RemoveWidgetsFromViewport(); Super::EndPlay(Reason);
}

void UWowGameUI::SetConnectionManager(UWowConnectionManager* InConnectionManager)
{
    ConnectionManager = InConnectionManager;
}

void UWowGameUI::ShowLootWindow(uint64 LootGuid, uint8 LootType, uint32 Gold, const TArray<FWowLootItem>& Items)
{
    CreateWidgets();
    if (LootWindow.IsValid())
    {
        auto DisplayItems=Items;
        if (ConnectionManager) for (auto& Item : DisplayItems)
        {
            ConnectionManager->RequestItemTemplate(Item.ItemId);
            if (const auto* Template=ConnectionManager->PacketHandler.ItemTemplates.Find(Item.ItemId)) { Item.Name=Template->Name; Item.Quality=Template->Quality; }
        }
        LootWindow->UpdateLoot(LootGuid, LootType, Gold, DisplayItems);
        UE_LOG(LogWowGameUI, Log, TEXT("Showing loot window"));
    }
}

void UWowGameUI::HideLootWindow()
{
    if (LootWindow.IsValid())
    {
        LootWindow->CloseLoot();
        UE_LOG(LogWowGameUI, Log, TEXT("Hiding loot window"));
    }
}

void UWowGameUI::ShowVendorWindow(uint64 VendorGuid, const TArray<FWowVendorItem>& Items)
{
    CreateWidgets();
    if (VendorWindow.IsValid())
    {
        VendorWindow->UpdateVendor(VendorGuid, Items);
        UE_LOG(LogWowGameUI, Log, TEXT("Showing vendor window"));
    }
}

void UWowGameUI::UpdateVendorPlayerInventory(const TArray<FWowItem>& Items)
{
    if (VendorWindow.IsValid())
    {
        VendorWindow->UpdatePlayerInventory(Items);
        UE_LOG(LogWowGameUI, Log, TEXT("Updated vendor player inventory"));
    }
}

void UWowGameUI::HideVendorWindow()
{
    if (VendorWindow.IsValid())
    {
        VendorWindow->CloseVendor();
        UE_LOG(LogWowGameUI, Log, TEXT("Hiding vendor window"));
    }
}

void UWowGameUI::PrepareQuestDialog(uint64 Guid, const FWowQuestDetails* Details, bool bQuestList)
{
    CreateWidgets();
    auto* GameInstance = GetWorld() ? GetWorld()->GetGameInstance() : nullptr;
    auto* UI = GameInstance ? GameInstance->GetSubsystem<UWowUIManager>() : nullptr;
    if (!UI || !UI->GetFrameManager() || !QuestDialog) return;
    const auto* Packets = ConnectionManager ? &ConnectionManager->PacketHandler : nullptr;
    const auto* Entity = Packets ? Packets->EntityManager.Find(Guid) : nullptr;
    FString Name;
    if (Packets)
    {
        if (Entity && !Entity->IsUnit())
        {
            if (const auto* ObjectName = WowQuestDialogText::ObjectName(*Packets, *Entity)) Name = *ObjectName;
        }
        else
        {
            if (const auto* Member = Packets->GroupInfo.FindMember(Guid)) Name = Member->Name;
            if (Name.IsEmpty()) Name = Packets->PlayerNameCache.FindRef(Guid);
            if (Name.IsEmpty() && Entity) Name = Packets->CreatureNameCache.FindRef(Entity->Entry);
        }
    }
    const auto* Material = Packets && (Details || bQuestList) ? WowQuestDialogText::BackgroundMaterial(*Packets, Guid) : nullptr;
    QuestDialog->SetPresentation(*UI,Name,Entity && Entity->IsUnit() ? Guid : 0,Material);
    if (Details) QuestDialog->PrepareItems(*UI, ConnectionManager, *Details);
}

void UWowGameUI::ShowQuestDialog(const FWowQuestDetails& QuestDetails)
{
    const uint64 Sharer = ConnectionManager
        ? QuestDetails.GetSharingPlayer(ConnectionManager->PacketHandler.EntityManager.LocalPlayerGuid) : 0;
    PrepareQuestDialog(Sharer ? Sharer : QuestDetails.QuestGiverGuid, &QuestDetails);
    if (QuestDialog.IsValid())
    {
        const bool bPvPRealm = WowQuestDialogActions::IsPvPRealm(ConnectionManager);
        QuestDialog->ShowQuestDetails(FormatQuest(QuestDetails,ConnectionManager), bPvPRealm);
        UE_LOG(LogWowGameUI, Log, TEXT("Showing quest dialog"));
    }
}

void UWowGameUI::ShowQuestRewardDialog(const FWowQuestDetails& QuestDetails)
{
    PrepareQuestDialog(QuestDetails.QuestGiverGuid, &QuestDetails);
    if (QuestDialog.IsValid())
    {
        QuestDialog->ShowQuestReward(FormatQuest(QuestDetails,ConnectionManager));
        UE_LOG(LogWowGameUI, Log, TEXT("Showing quest reward dialog"));
    }
}

void UWowGameUI::HideQuestDialog()
{
    if (ConnectionManager) ConnectionManager->PacketHandler.CancelExpectedGossipMenu();
    if (QuestDialog.IsValid())
    {
        QuestDialog->CloseDialog();
        UE_LOG(LogWowGameUI, Log, TEXT("Hiding quest dialog"));
    }
}

void UWowGameUI::ShowGossip(const FWowGossipMenu& Menu)
{
    PrepareQuestDialog(Menu.Guid, nullptr, Menu.bQuestList);
    if (!QuestDialog) return;
    auto DisplayMenu = Menu;
    DisplayMenu.Greeting = FormatNpcText(Menu.Greeting, ConnectionManager);
    if (ConnectionManager)
        for (auto& Row : DisplayMenu.Quests)
            if (Row.IsActive()) Row.Icon = WowQuestMenuUi::IsComplete(ConnectionManager->PacketHandler, Row.Id) ? 4 : 3;
    const auto* Player = ConnectionManager ? ConnectionManager->PacketHandler.EntityManager.GetLocalPlayer() : nullptr;
    QuestDialog->ShowGossip(DisplayMenu, Player ? Player->GetLevel() : 0);
    TryAutoSelectGossipOption(Menu.Revision);
}

void UWowGameUI::UpdateGossipGreeting(const FString& Text)
{
    if (QuestDialog && QuestDialog->GetVisibility().IsVisible() && QuestDialog->GetCurrentQuestId() == 0)
    {
        QuestDialog->UpdateGossipGreeting(FormatNpcText(Text, ConnectionManager));
        if (ConnectionManager) TryAutoSelectGossipOption(ConnectionManager->PacketHandler.GossipMenu.Revision);
    }
}

void UWowGameUI::TryAutoSelectGossipOption(uint64 Revision)
{
    if (!ConnectionManager || !QuestDialog || !QuestDialog->IsShowingGossip(Revision) ||
        (WindowRoot && !WindowRoot->GetVisibility().IsVisible())) return;
    const auto Option = ConnectionManager->PacketHandler.GetAutomaticGossipOption(
        Revision, uint64(ConnectionManager->GetTargetGuid()), FPlatformTime::Seconds());
    if (Option.IsSet()) OnGossipOption(Option.GetValue(), Revision);
}

void UWowGameUI::SelectGossipQuest(uint32 Id)
{
    if (!ConnectionManager || ConnectionManager->GetState() != EWowSessionState::WorldInGame ||
        !QuestDialog || QuestDialog->IsConfirmingGossip()) return;
    auto& Handler = ConnectionManager->PacketHandler;
    const auto& Menu = Handler.GossipMenu;
    if (!QuestDialog->IsShowingGossip(Menu.Revision)) return;
    const auto* Quest = Handler.ClaimGossipQuestSelection(Menu.Revision, Id, FPlatformTime::Seconds());
    if (!Quest) return;
    if (Quest->IsActive() || (!Menu.bQuestList && Quest->Icon == 0))
    {
        ConnectionManager->SendQuestComplete(Menu.Guid, Id);
        TriggerQuestCompletionTutorial(GetWorld(), ConnectionManager);
    }
    else ConnectionManager->SendQuestQuery(Menu.Guid, Id);
}

void UWowGameUI::SelectGossipOption(uint32 Id)
{
    if (ConnectionManager) OnGossipOption(Id, ConnectionManager->PacketHandler.GossipMenu.Revision);
}

void UWowGameUI::OnGossipOption(uint32 Id, uint64 Revision)
{
    if (!ConnectionManager || ConnectionManager->GetState() != EWowSessionState::WorldInGame ||
        !QuestDialog || !QuestDialog->IsShowingGossip(Revision) || QuestDialog->IsConfirmingGossip()) return;
    const auto& Menu = ConnectionManager->PacketHandler.GossipMenu;
    if (!Menu.CanSelectRow(Revision, FPlatformTime::Seconds())) return;
    const auto* Option = Menu.Options.FindByPredicate([Id](const FWowGossipOption& Row) { return Row.Id == Id; });
    if (!Option || Option->bCoded) return;

    if (Option->RequiresConfirmation())
    {
        const auto& Text = Option->Confirmation.IsEmpty() ? Option->Text : Option->Confirmation;
        QuestDialog->ShowGossipConfirmation(FormatNpcText(Text, ConnectionManager), Option->Money,
            FSimpleDelegate::CreateUObject(this, &UWowGameUI::SubmitGossipOption, Id, Revision, true));
        return;
    }
    SubmitGossipOption(Id, Revision, false);
}

void UWowGameUI::SubmitGossipOption(uint32 Id, uint64 Revision, bool bConfirmed)
{
    if (!ConnectionManager || ConnectionManager->GetState() != EWowSessionState::WorldInGame ||
        !QuestDialog || !QuestDialog->IsShowingGossip(Revision)) return;

    const auto Result = ConnectionManager->PacketHandler.SubmitGossipOption(Revision, Id, bConfirmed);
    if (Result == EWowGossipSelectionResult::Sent && QuestDialog->IsShowingGossip(Revision))
    {
        // Hide the consumed chooser and keep its GUID for service replies.
        HideQuestDialog();
    }
    else if (Result == EWowGossipSelectionResult::NotEnoughMoney)
    {
        auto* GameInstance = GetWorld() ? GetWorld()->GetGameInstance() : nullptr;
        auto* UI = GameInstance ? GameInstance->GetSubsystem<UWowUIManager>() : nullptr;
        if (auto* Events = UI ? UI->GetEventSystem() : nullptr)
            Events->FireEvent(TEXT("UI_ERROR_MESSAGE"), {Events->ResolveText(TEXT("ERR_NOT_ENOUGH_MONEY"))});
    }
}

void UWowGameUI::AcceptQuest() { if (QuestDialog.IsValid()) QuestDialog->AcceptCurrentQuest(); }
void UWowGameUI::CompleteQuest() { if (QuestDialog.IsValid()) QuestDialog->CompleteCurrentQuest(); }
uint32 UWowGameUI::GetShownQuestId() const { return QuestDialog.IsValid()?QuestDialog->GetCurrentQuestId():0; }
void UWowGameUI::LootAll() { OnLootAll(); }
void UWowGameUI::CloseLoot() { OnCloseLoot(); HideLootWindow(); }

bool UWowGameUI::IsPointerOverWindow(FVector2D DesktopPosition) const
{
    if (!WindowRoot || !WindowRoot->GetVisibility().IsVisible()) return false;
    for (const TSharedPtr<SWidget>& Widget : {TSharedPtr<SWidget>(QuestDialog),TSharedPtr<SWidget>(LootWindow),TSharedPtr<SWidget>(VendorWindow),TSharedPtr<SWidget>(TradeWindow)})
        if (Widget.IsValid() && Widget->GetVisibility().IsVisible() && Widget->GetCachedGeometry().IsUnderLocation(DesktopPosition)) return true;
    return false;
}

void UWowGameUI::ShowTradeWindow(const FWowTradeState& TradeState)
{
    CreateWidgets();
    if (TradeWindow.IsValid())
    {
        TradeWindow->UpdateTrade(TradeState);
        UE_LOG(LogWowGameUI, Log, TEXT("Showing trade window"));
    }
}

void UWowGameUI::HideTradeWindow()
{
    if (TradeWindow.IsValid())
    {
        TradeWindow->CloseTrade();
        UE_LOG(LogWowGameUI, Log, TEXT("Hiding trade window"));
    }
}

void UWowGameUI::CreateWidgets()
{
    if (bWidgetsCreated) return;

    // Create loot window
    LootWindow = SNew(SWowLootWindow)
        .OnLootItem_UObject(this, &UWowGameUI::OnLootItem)
        .OnLootAll_UObject(this, &UWowGameUI::OnLootAll)
        .OnCloseLoot_UObject(this, &UWowGameUI::OnCloseLoot);

    // Create vendor window
    VendorWindow = SNew(SWowVendorWindow)
        .OnBuyItem_UObject(this, &UWowGameUI::OnBuyItem)
        .OnSellItem_UObject(this, &UWowGameUI::OnSellItem)
        .OnCloseVendor_UObject(this, &UWowGameUI::OnCloseVendor);

    // Create quest dialog
    QuestDialog = SNew(SWowQuestDialog)
        .OnQuestAccept_UObject(this, &UWowGameUI::OnQuestAccept)
        .OnQuestContinue_Lambda([this](uint64 Guid, uint32 Quest)
        {
            if (ConnectionManager)
            {
                TriggerQuestCompletionTutorial(GetWorld(), ConnectionManager);
                ConnectionManager->SendQuestRequestReward(Guid, Quest);
            }
        })
        .OnQuestComplete_UObject(this, &UWowGameUI::OnQuestComplete)
        .OnQuestDecline_UObject(this, &UWowGameUI::OnQuestDecline)
        .OnGossipQuest_UObject(this,&UWowGameUI::SelectGossipQuest)
        .OnGossipOption_UObject(this,&UWowGameUI::OnGossipOption);

    TradeWindow = SNew(SWowTradeWindow)
        .OnTradeAccept_UObject(this, &UWowGameUI::OnAcceptTrade)
        .OnTradeCancel_UObject(this, &UWowGameUI::OnCancelTrade);

    AddWidgetsToViewport();
    bWidgetsCreated = true;

    UE_LOG(LogWowGameUI, Log, TEXT("Created WoW game UI widgets"));
}

void UWowGameUI::SetCinematicMode(bool bActive)
{
    if (bActive && ConnectionManager) ConnectionManager->PacketHandler.CancelExpectedGossipMenu();
    if (WindowRoot) WindowRoot->SetVisibility(bActive ? EVisibility::Collapsed : EVisibility::SelfHitTestInvisible);
}

void UWowGameUI::AddWidgetsToViewport()
{
    if (!GEngine || !GEngine->GameViewport || WindowRoot.IsValid()) return;
    WindowRoot=SNew(SDPIScaler)
        .Visibility(EVisibility::SelfHitTestInvisible)
        .DPIScale_Lambda([]()->float
        {
            FVector2D Viewport;
            if (!GEngine || !GEngine->GameViewport) return 1.f;
            GEngine->GameViewport->GetViewportSize(Viewport);
            if (Viewport.Y<100) return 1.f;
            const float Dpi=GetDefault<UUserInterfaceSettings>()->GetDPIScaleBasedOnSize(FIntPoint(Viewport.X,Viewport.Y));
            return Viewport.Y/768.f/FMath::Max(Dpi,.01f);
        })
        [
            SNew(SConstraintCanvas).Visibility(EVisibility::SelfHitTestInvisible)
            +SConstraintCanvas::Slot().Anchors(FAnchors(.5f,.35f)).Alignment(FVector2D::ZeroVector).Offset(FMargin(-200,-100,400,300))[LootWindow.ToSharedRef()]
            +SConstraintCanvas::Slot().Anchors(FAnchors(.2f,.5f)).Alignment(FVector2D::ZeroVector).Offset(FMargin(-150,-200,300,400))[VendorWindow.ToSharedRef()]
            +SConstraintCanvas::Slot().Anchors(FAnchors(0,0)).Alignment(FVector2D::ZeroVector).Offset(FMargin(0,104,354,442))[QuestDialog.ToSharedRef()]
            +SConstraintCanvas::Slot().Anchors(FAnchors(.5f,.45f)).Alignment(FVector2D::ZeroVector).Offset(FMargin(-240,-170,480,340))[TradeWindow.ToSharedRef()]
        ];
    GEngine->GameViewport->AddViewportWidgetContent(WindowRoot.ToSharedRef(),90);
}

void UWowGameUI::RemoveWidgetsFromViewport()
{
    if (GEngine && GEngine->GameViewport && WindowRoot.IsValid())
        GEngine->GameViewport->RemoveViewportWidgetContent(WindowRoot.ToSharedRef());
    WindowRoot.Reset(); bWidgetsCreated=false;
}

void UWowGameUI::OnLootItem(int32 LootSlot)
{
    if (ConnectionManager)
    {
        ConnectionManager->SendLootItem(LootSlot);
        UE_LOG(LogWowGameUI, Log, TEXT("Looting item slot %d"), LootSlot);
    }
}

void UWowGameUI::OnLootAll()
{
    if (ConnectionManager)
    {
        const auto Items=ConnectionManager->PacketHandler.Loot.Items;
        ConnectionManager->SendLootMoney();
        for (const auto& Item : Items)
            if (Item.CanLoot()) ConnectionManager->SendLootItem(Item.Index);
        UE_LOG(LogWowGameUI, Log, TEXT("Loot all clicked"));
    }
}

void UWowGameUI::OnCloseLoot()
{
    UE_LOG(LogWowGameUI, Log, TEXT("Loot window closed by user"));
    if (ConnectionManager && ConnectionManager->PacketHandler.Loot.Guid)
        ConnectionManager->SendLootRelease(ConnectionManager->PacketHandler.Loot.Guid);
}

void UWowGameUI::OnBuyItem(uint64 VendorGuid, uint32 ItemId, int32 Count)
{
    if (ConnectionManager)
    {
        ConnectionManager->SendBuyItem(VendorGuid, ItemId, Count);
        UE_LOG(LogWowGameUI, Log, TEXT("Buying item %u (count=%d) from vendor %llu"), ItemId, Count, VendorGuid);
    }
}

void UWowGameUI::OnAcceptTrade(bool bBeginTrade)
{
    if (!ConnectionManager)
    {
        return;
    }

    if (bBeginTrade)
    {
        ConnectionManager->SendBeginTrade();
        UE_LOG(LogWowGameUI, Log, TEXT("Accepting incoming trade request"));
    }
    else
    {
        ConnectionManager->SendAcceptTrade();
        UE_LOG(LogWowGameUI, Log, TEXT("Accepting current trade contents"));
    }
}

void UWowGameUI::OnCancelTrade()
{
    if (ConnectionManager)
    {
        ConnectionManager->SendCancelTrade();
        UE_LOG(LogWowGameUI, Log, TEXT("Canceling trade"));
    }
}

void UWowGameUI::OnSellItem(uint64 VendorGuid, uint64 ItemGuid, uint8 Count)
{
    if (ConnectionManager)
    {
        ConnectionManager->SendSellItem(VendorGuid, ItemGuid, Count);
        UE_LOG(LogWowGameUI, Log, TEXT("Selling item %llu (count=%d) to vendor %llu"), ItemGuid, Count, VendorGuid);
    }
}

void UWowGameUI::OnCloseVendor()
{
    UE_LOG(LogWowGameUI, Log, TEXT("Vendor window closed by user"));
    // The vendor window is already hidden by the widget itself
}

void UWowGameUI::OnQuestAccept(uint64 QuestGiverGuid, uint32 QuestId)
{
    if (ConnectionManager)
    {
        const auto& Packets = ConnectionManager->PacketHandler;
        if (!Packets.QuestLog.ContainsByPredicate([QuestId](const auto& Q){return Q.QuestId==QuestId;}))
        {
            ConnectionManager->SendQuestAccept(QuestGiverGuid, QuestId);
            if (Packets.QuestDetails.GetSharingPlayer(Packets.EntityManager.LocalPlayerGuid) &&
                Packets.QuestDetails.QuestId == QuestId && Packets.QuestDetails.bShareResponseSent)
                NotifySharedQuestClosed();
        }
        UE_LOG(LogWowGameUI, Log, TEXT("Accepting quest %u from questgiver %llu"), QuestId, QuestGiverGuid);
    }
}

void UWowGameUI::OnQuestComplete(uint64 QuestGiverGuid, uint32 QuestId, int32 RewardChoice)
{
    if (ConnectionManager)
    {
        TriggerQuestCompletionTutorial(GetWorld(), ConnectionManager);
        ConnectionManager->SendQuestChooseReward(QuestGiverGuid, QuestId, RewardChoice);
        UE_LOG(LogWowGameUI, Log, TEXT("Completing quest %u with reward choice %d from questgiver %llu"), QuestId, RewardChoice, QuestGiverGuid);
    }
}

void UWowGameUI::OnQuestDecline()
{
    if (ConnectionManager)
    {
        ConnectionManager->PacketHandler.CancelExpectedGossipMenu();
        if (ConnectionManager->SendSharedQuestDecline(GetShownQuestId())) NotifySharedQuestClosed();
    }
    UE_LOG(LogWowGameUI, Log, TEXT("Quest declined by user"));
}

void UWowGameUI::NotifySharedQuestClosed()
{
    auto* GameInstance = GetWorld() ? GetWorld()->GetGameInstance() : nullptr;
    auto* UI = GameInstance ? GameInstance->GetSubsystem<UWowUIManager>() : nullptr;
    if (auto* Events = UI ? UI->GetEventSystem() : nullptr) Events->FireEvent(TEXT("QUEST_FINISHED"));
}
