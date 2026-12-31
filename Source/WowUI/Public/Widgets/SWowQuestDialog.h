#pragma once
#include "CoreMinimal.h"
#include "Components/Image.h"
#include "Widgets/SCompoundWidget.h"
#include "Framework/SlateDelegates.h"
#include "Styling/SlateTypes.h"
#include "UObject/StrongObjectPtr.h"
#include "WowEntity.h"
#include "WowTextBlock.h"

class SScrollBox;
class SButton;
class SHorizontalBox;

DECLARE_DELEGATE_TwoParams(FOnQuestDialogAccept, uint64 /*QuestGiverGuid*/, uint32 /*QuestId*/);
DECLARE_DELEGATE_ThreeParams(FOnQuestDialogComplete, uint64 /*QuestGiverGuid*/, uint32 /*QuestId*/, int32 /*RewardChoice*/);
DECLARE_DELEGATE(FOnQuestDialogDecline);
DECLARE_DELEGATE_OneParam(FOnGossipQuestSelected, uint32);
DECLARE_DELEGATE_TwoParams(FOnGossipOptionSelected, uint32 /*OptionId*/, uint64 /*MenuRevision*/);

/**
 * WoW-style quest dialog widget
 * Shows quest details with title, description, objectives, and rewards
 * Has Accept/Decline buttons or Complete Quest button depending on mode
 */
class WOWUI_API SWowQuestDialog : public SCompoundWidget
{
public:
    SLATE_BEGIN_ARGS(SWowQuestDialog) {}
        SLATE_EVENT(FOnQuestDialogAccept, OnQuestAccept)
        SLATE_EVENT(FOnQuestDialogAccept, OnQuestContinue)
        SLATE_EVENT(FOnQuestDialogComplete, OnQuestComplete)
        SLATE_EVENT(FOnQuestDialogDecline, OnQuestDecline)
        SLATE_EVENT(FOnGossipQuestSelected, OnGossipQuest)
        SLATE_EVENT(FOnGossipOptionSelected, OnGossipOption)
    SLATE_END_ARGS()

    void Construct(const FArguments& InArgs);
    virtual void Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime) override;
    void SetPresentation(class UWowUIManager& UI, const FString& Name, uint64 QuestUnitGuid, const FString* PageMaterial = nullptr);
    void PrepareItems(class UWowUIManager& UI, class UWowConnectionManager* Connection, const FWowQuestDetails& Quest);

    /** Show quest details dialog (for new quest) */
    void ShowQuestDetails(const FWowQuestDetails& QuestDetails, bool bPvPRealm = false);

    /** Show quest reward dialog (for quest completion) */
    void ShowQuestReward(const FWowQuestDetails& QuestDetails);

    /** Hide the quest dialog */
    void CloseDialog();
    void ShowGossip(const FWowGossipMenu& Menu, int32 PlayerLevel = 0);
    void UpdateGossipGreeting(const FString& Greeting);
    bool IsShowingGossip(uint64 Revision) const;
    void SelectDisplayedQuest(uint32 QuestId, uint64 Revision);
    void SelectDisplayedOption(uint32 OptionId, uint64 Revision);
    void ShowGossipConfirmation(const FString& Text, uint32 Money, FSimpleDelegate OnAccept);
    bool CancelConfirmation();
    bool IsConfirmingGossip() const;
    void AcceptCurrentQuest();
    void ContinueCurrentQuest();
    void CompleteCurrentQuest();
    bool RequestQuestReward(int32 Choice);
    void DismissCurrentQuest();
    FReply DeclineCurrentQuest();
    uint32 GetCurrentQuestId() const { return CurrentQuest.QuestId; }

private:
    FSlateBrush Background[4];
    FSlateBrush PageMaterialBrushes[4];
    TStrongObjectPtr<UObject> PageMaterialTextures[4];
    FString RenderedPageMaterial;
    void ApplyPageMaterial(class FWowFrameManager& Frames, const FString* Material);
    FSlateBrush AutoAcceptBottomRight;
    FSlateBrush PanelHighlight, CloseHighlight, ActiveIcon, IncompleteIcon, Book, GreetingFooter, SectionDivider;
    FSlateBrush GossipIcons[10];
    const FSlateBrush* GetGossipIcon(uint8 Icon);
    FSlateBrush AvailableQuestIcons[3];
    FSlateBrush ItemNameFrame, SelectedItemHighlight, MoneyIcons[3];
    FSlateBrush ScrollKnob, ScrollArrowHighlight[2];
    FButtonStyle ScrollArrowStyle[2];
    FButtonStyle PanelStyle, CloseStyle, RowStyle, ItemStyle;
    TSharedRef<SWidget> PanelButton(const FString& Label, FOnClicked Action, float Width = 78.f, bool bClose = false, TAttribute<bool> Enabled = true);
    TSharedRef<SWidget> GossipRow(const FString& Label, const FSlateBrush* Icon, FOnClicked Action,
        bool bEnabled = true, float IconIntensity = 1.f);
    enum class EItemGroup { Required, Choice, Fixed };
    TSharedRef<SWidget> ItemButton(const FWowQuestRewardItem& Item, EItemGroup Group, int32 Index);
    void AddItemGrid(const TArray<FWowQuestRewardItem>& Items, EItemGroup Group, float Left, float Top);
    TSharedRef<SWidget> MoneyAmount(uint32 Amount, bool bRequired);
    FString Label(const TCHAR* Key, const TCHAR* Fallback) const;
    TMap<uint32,TSharedPtr<class FDeferredCleanupSlateBrush>> ItemIcons;
    TSharedPtr<class FDeferredCleanupSlateBrush> RewardSpellIcon;
    void SetQuestApiActive(bool bActive, uint64 MenuRevision = 0);
    TWeakObjectPtr<class UWowUIManager> ItemUI;
    TWeakObjectPtr<class UWowConnectionManager> ItemConnection;
    TSharedRef<class STextBlock> WrappedText(const FString& Text,const FTextBlockStyle& Style,float Width) const;
    TSharedRef<class STextBlock> ParchmentText(const FString& Text,const FTextBlockStyle& Style,float Width,
        FVector2f InkOffset = FVector2f::ZeroVector) const;
    TArray<TStrongObjectPtr<UObject>> Artwork;
    FTextBlockStyle TitleText, BodyText, RowText, CaptionText, RewardNumber, StackNumber, SmallQuestText;
    TSharedPtr<class STextBlock> NpcName;
    TSharedPtr<class SBox> GreetingBlock;
    TSharedPtr<class STextBlock> GreetingText;
    TStrongObjectPtr<UImage> Portrait;
    FOnQuestDialogAccept OnQuestAccept;
    FOnQuestDialogAccept OnQuestContinue;
    FOnQuestDialogComplete OnQuestComplete;
    FOnQuestDialogDecline OnQuestDecline;
    FOnGossipQuestSelected OnGossipQuest;
    FOnGossipOptionSelected OnGossipOption;

    TSharedPtr<SScrollBox> ContentArea;
    TSharedPtr<SHorizontalBox> ButtonArea;
    TSharedPtr<class SBox> ConfirmationArea;

    FWowQuestDetails CurrentQuest;
    bool bUsesGossipFrame = false;
    bool bIsRewardDialog = false;
    uint64 ShownGossipRevision = 0;

    uint64 ConfirmationSerial = 0;
    bool bDeclineQuestOnCancel = false;
    bool bPvPQuestNeedsConfirmation = false;
    bool bQuestDecisionSubmitted = false;
    double QuestProgressRetryAt = 0.0;
    int32 SelectedRewardChoice = 0;

    enum class EQuestConfirmationAction { Accept, Complete };
    bool IsConfirming() const;
    bool CanSubmitQuestDecision() const;
    bool CanContinueQuest() const;
    bool ClearConfirmation();
    void ShowConfirmation(const FString& Text, uint32 Money, const FString& AcceptLabel, FSimpleDelegate OnAccept, bool bDeclineQuest);
    void ShowQuestConfirmation(EQuestConfirmationAction Action);
    void SubmitConfirmedQuest(EQuestConfirmationAction Action, uint64 InitialTarget);
    void SubmitQuestDecision(EQuestConfirmationAction Action);
    FReply OnConfirmationAccepted(uint64 Serial, FSimpleDelegate OnAccept);
    FReply OnConfirmationCancelled(uint64 Serial);
    FReply OnAcceptClicked();
    FReply OnContinueClicked();
    FReply OnDeclineClicked();
    FReply OnCompleteClicked();
    FReply OnRewardItemClicked(EItemGroup Group, int32 Index, uint32 ItemId);
    FReply OnRewardSpellClicked(uint32 SpellId);

    TStrongObjectPtr<UWowTextBlock> OfferGradient;
    TSharedPtr<class SOverlay> OfferDescriptionLayer;
    TSharedPtr<SWidget> OfferGradientWidget;
    TSharedPtr<class STextBlock> OfferDescription;
    int32 OfferFooterStart = INDEX_NONE;
    int32 OfferGradientStart = 0;
    float OfferRevealTime = 0.f;
    float OfferFooterTime = 0.f;
    void BeginOfferReveal(const TSharedRef<STextBlock>& Description);
    void UpdateOfferFooter(float Opacity);
    void ResetOfferReveal();

    /** Generate quest text content */
    void RefreshContent();
};
