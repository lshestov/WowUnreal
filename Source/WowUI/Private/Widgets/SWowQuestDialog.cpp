#include "Widgets/SWowQuestDialog.h"
#include "WowQuestDialogActions.h"
#include "WowUpdateFields.h"
#include "WowQuestDialogText.h"
#include "WowQuestItemTooltip.h"
#include "WowQuestMenuUi.h"
#include "WowQuestRewardUi.h"
#include "WowUiText.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SOverlay.h"
#include "Brushes/SlateNoResource.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SSlider.h"
#include "Widgets/Text/STextBlock.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBar.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SScaleBox.h"
#include "Styling/CoreStyle.h"
#include "Fonts/FontCache.h"
#include "Fonts/FontMeasure.h"
#include "Framework/Application/SlateApplication.h"
#include "Rendering/SlateRenderer.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Engine/Texture2D.h"
#include "HAL/PlatformTime.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Components/Image.h"
#include "WowFrameManager.h"
#include "WowConnectionManager.h"
#include "WowUIManager.h"
#include "LuaApi/LuaApiRegistry.h"
#include "Formats/Dbc/DbcStore.h"
#include "Slate/DeferredCleanupSlateBrush.h"
#include "WowFontManager.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Layout/SConstraintCanvas.h"
#include "Widgets/Layout/SSpacer.h"
#include "Widgets/SNullWidget.h"

DEFINE_LOG_CATEGORY_STATIC(LogWowQuestDialog, Log, All);

namespace
{
// A non-focusable button can still transfer focus to a parent viewport on press.
// The stock modified-click handler needs the current edit box until mouse-up.
class SWowQuestLinkButton final : public SButton
{
public:
    virtual FReply OnMouseButtonDown(const FGeometry& Geometry, const FPointerEvent& Event) override
    {
        const auto Focus = FSlateApplication::Get().GetUserFocusedWidget(Event.GetUserIndex());
        FReply Reply = SButton::OnMouseButtonDown(Geometry, Event);
        if (Reply.IsEventHandled() && Focus.IsValid())
            Reply.SetUserFocus(Focus.ToSharedRef(), EFocusCause::Mouse);
        return Reply;
    }
};
}

static FSlateFontInfo WithQuestTracking(FSlateFontInfo Font)
{
    // The original client rounds unhinted glyph advances upwards. Slate's
    // full shaper adds trunc(LetterSpacing * point size / 1000) to each advance.
    Font.LetterSpacing = FMath::CeilToInt(1000.f / FMath::Max(1.f, Font.Size));
    return Font;
}

void SWowQuestDialog::Construct(const FArguments& InArgs)
{
    OnQuestAccept = InArgs._OnQuestAccept;
    OnQuestContinue = InArgs._OnQuestContinue;
    OnQuestComplete = InArgs._OnQuestComplete;
    OnQuestDecline = InArgs._OnQuestDecline;
    OnGossipQuest = InArgs._OnGossipQuest;
    OnGossipOption = InArgs._OnGossipOption;

    // FontStyles.xml declares the heading's brown shadow; Constants.lua supplies
    // parchment ink. Slate takes linear colours, while FrameXML specifies sRGB.
    TitleText.SetFont(WithQuestTracking(FCoreStyle::GetDefaultFontStyle("Regular",13.5f))).SetColorAndOpacity(FLinearColor::Black)
        .SetShadowOffset(FVector2D(1,1)).SetShadowColorAndOpacity(FLinearColor::FromSRGBColor(FColor(125,89,13)));
    BodyText.SetFont(WithQuestTracking(FCoreStyle::GetDefaultFontStyle("Regular",9.75f))).SetColorAndOpacity(FLinearColor::FromSRGBColor(FColor(46,31,15)))
        .SetShadowOffset(FVector2D::ZeroVector);
    RowText = BodyText;
    RowText.SetColorAndOpacity(FLinearColor::Black);
    CaptionText.SetFont(WithQuestTracking(FCoreStyle::GetDefaultFontStyle("Regular",9.f))).SetColorAndOpacity(FLinearColor::White)
        .SetShadowOffset(FVector2D(1,1)).SetShadowColorAndOpacity(FLinearColor::Black);
    RewardNumber.SetFont(FCoreStyle::GetDefaultFontStyle("Regular",12.f)).SetColorAndOpacity(FLinearColor::White);
    StackNumber = RewardNumber;
    SmallQuestText = BodyText;
    RowStyle.SetNormal(FSlateNoResource()).SetHovered(FSlateNoResource()).SetPressed(FSlateNoResource()).SetDisabled(FSlateNoResource());
    ItemStyle = RowStyle;
    ItemStyle.SetNormalPadding(FMargin(0)).SetPressedPadding(FMargin(0));
    RowStyle.SetNormalPadding(FMargin(0)).SetPressedPadding(FMargin(1,1,0,0));
    PanelStyle.SetNormalPadding(FMargin(0)).SetPressedPadding(FMargin(1,1,0,0));
    CloseStyle.SetNormalPadding(FMargin(0)).SetPressedPadding(FMargin(0));
    const auto Canvas=SNew(SConstraintCanvas);
    ChildSlot[Canvas];
    Canvas->AddSlot().Alignment(FVector2D::ZeroVector).Offset(FMargin(7,6,60,60))
        [SNew(SImage).Image_Lambda([this]() -> const FSlateBrush*
        {
            return Portrait.IsValid() && Portrait->GetVisibility()!=ESlateVisibility::Collapsed && Portrait->GetBrush().GetResourceObject()
                ? &Portrait->GetBrush() : &Book;
        })];
    // QuestFramePanelTemplate has 256/128 pixel columns and two 256 pixel rows.
    // Its hit rect omits 30 transparent pixels at the right and 70 at the bottom.
    for (int32 I=0;I<4;++I)
    {
        const int32 W=(I%2)?98:256, H=(I/2)?186:256;
        Background[I].DrawAs=ESlateBrushDrawType::Image;
        Background[I].SetUVRegion(FBox2f(FVector2f::ZeroVector,FVector2f(W/float(I%2?128:256),H/256.f)));
        Canvas->AddSlot().Alignment(FVector2D::ZeroVector).Offset(FMargin(I%2?256:0,I/2?256:0,W,H))
            [SNew(SImage).Image_Lambda([this,I]() -> const FSlateBrush* {
                return I == 3 && CurrentQuest.bAutoAccepted && !bIsRewardDialog && AutoAcceptBottomRight.GetResourceObject() ? &AutoAcceptBottomRight : &Background[I];
            }).Visibility(EVisibility::HitTestInvisible)];
    }
    for (int32 Index = 0; Index < 4; ++Index)
    {
        const bool bRight = (Index & 1) != 0;
        const bool bBottom = Index >= 2;
        Canvas->AddSlot().Alignment(FVector2D::ZeroVector).Offset(FMargin(bRight ? 260 : 21,
            bBottom ? 316 : 75, bRight ? 64 : 239, bBottom ? 128 : 241))
            [SNew(SImage).Image(&PageMaterialBrushes[Index]).Visibility_Lambda([this]
            {
                return RenderedPageMaterial.IsEmpty() ? EVisibility::Collapsed : EVisibility::HitTestInvisible;
            })];
    }
    Canvas->AddSlot().Alignment(FVector2D::ZeroVector).Offset_Lambda([this]() {
        return bUsesGossipFrame ? FMargin(77,20,249,20) : FMargin(74.5f,20,235,20);
    })
        [SNew(SBox).VAlign(VAlign_Center).Clipping(EWidgetClipping::ClipToBounds)
            [SAssignNew(NpcName,STextBlock).TextStyle(&CaptionText).Justification(ETextJustify::Center)
                .Tag(FName(TEXT("QuestGiverName")))
                .TextShapingMethod(ETextShapingMethod::FullShaping)
                .OverflowPolicy(ETextOverflowPolicy::Ellipsis)]];
    Canvas->AddSlot().Alignment(FVector2D::ZeroVector).Offset(FMargin(326,15,32,32))
        [PanelButton(FString(),FOnClicked::CreateSP(this,&SWowQuestDialog::OnDeclineClicked),32,true)];
    Canvas->AddSlot().Alignment(FVector2D::ZeroVector).Offset(FMargin(22,380,128,64))
        [SNew(SImage).Image(&GreetingFooter).Visibility_Lambda([this]()
        {
            return CurrentQuest.QuestId || !RenderedPageMaterial.IsEmpty() ? EVisibility::Hidden : EVisibility::HitTestInvisible;
        })];
    // Slate tracks the scroll range while the stock controls draw outside the parchment.
    const auto ScrollBar = SNew(SScrollBar).Orientation(Orient_Vertical);
    Canvas->AddSlot().Alignment(FVector2D::ZeroVector).Offset(FMargin(23,81,300,334))
        [SAssignNew(ContentArea,SScrollBox).Orientation(Orient_Vertical)
            .ExternalScrollbar(ScrollBar).Clipping(EWidgetClipping::ClipToBounds)];
    // Wrath parks the fixed-size thumb at the top when the parchment fits.
    for (int32 Index = 0; Index < 2; ++Index)
    {
        const auto Arrow = SNew(SButton).Tag(FName(Index == 0 ? TEXT("QuestScrollUp") : TEXT("QuestScrollDown")))
            .ButtonStyle(&ScrollArrowStyle[Index]).ContentPadding(0)
            .Visibility_Lambda([this] { return IsConfirming() ? EVisibility::Hidden : EVisibility::Visible; })
            .IsEnabled_Lambda([this,Index]
            {
                if (Index == 0) return ContentArea->GetScrollOffset() > .005f;
                return ContentArea->GetScrollOffsetOfEnd() - ContentArea->GetScrollOffset() > .005f;
            })
            .OnClicked_Lambda([this,Index]
            {
                const float Offset = ContentArea->GetScrollOffset() + (Index == 0 ? -151.f : 151.f);
                ContentArea->SetScrollOffset(FMath::Clamp(Offset,0.f,ContentArea->GetScrollOffsetOfEnd()));
                return FReply::Handled();
            });
        const TWeakPtr<SButton> Weak = Arrow;
        Arrow->SetContent(SNew(SImage).Image(&ScrollArrowHighlight[Index]).Visibility_Lambda([Weak]
        {
            const auto Button = Weak.Pin();
            return Button && Button->IsEnabled() && Button->IsHovered() ? EVisibility::HitTestInvisible : EVisibility::Hidden;
        }));
        Canvas->AddSlot().Alignment(FVector2D::ZeroVector).Offset(FMargin(328,Index == 0 ? 81 : 399,18,16))[Arrow];
    }
    auto HasRange = [this] { return !IsConfirming() && ContentArea->GetScrollOffsetOfEnd() >= 1.f; };
    auto Fraction = [this] { return FMath::Clamp(ContentArea->GetScrollOffset() / FMath::Max(1.f,ContentArea->GetScrollOffsetOfEnd()),0.f,1.f); };
    Canvas->AddSlot().Alignment(FVector2D::ZeroVector).Offset_Lambda([Fraction] { return FMargin(328,97 + Fraction() * 278,18,24); })
        [SNew(SImage).Image(&ScrollKnob)
            .Visibility_Lambda([this] { return IsConfirming() ? EVisibility::Hidden : EVisibility::HitTestInvisible; })];
    Canvas->AddSlot().Alignment(FVector2D::ZeroVector).Offset(FMargin(328,109,18,278))
        [SNew(SSlider).Orientation(Orient_Vertical).IndentHandle(false).IsFocusable(false).RenderOpacity(0)
            .Visibility_Lambda([HasRange] { return HasRange() ? EVisibility::Visible : EVisibility::Hidden; })
            .Value_Lambda([Fraction] { return 1.f - Fraction(); })
            .OnValueChanged_Lambda([this](float Value) { ContentArea->SetScrollOffset((1.f - Value) * ContentArea->GetScrollOffsetOfEnd()); })];
    // QuestFrame.xml positions the footer controls over cut-outs in the panel art.
    Canvas->AddSlot().Alignment(FVector2D::ZeroVector).Offset_Lambda([this](){
        if (bIsRewardDialog || CurrentQuest.RequestedItems.IsSet()) return FMargin(22,417,323,23);
        return FMargin(23,CurrentQuest.QuestId ? 418 : 417,322,22);
    })
        [SAssignNew(ButtonArea,SHorizontalBox)];

    Canvas->AddSlot().Alignment(FVector2D::ZeroVector).Offset(FMargin(23,81,322,358))
        [SAssignNew(ConfirmationArea,SBox).Visibility(EVisibility::Collapsed)];

    SetVisibility(EVisibility::Collapsed);
}

void SWowQuestDialog::SetPresentation(UWowUIManager& UI, const FString& Name, uint64 QuestUnitGuid, const FString* PageMaterial)
{
    ItemUI = &UI;
    auto& Frames = *UI.GetFrameManager();
    ApplyPageMaterial(Frames, PageMaterial);
    static const TCHAR* Tiles[]={TEXT("TopLeft"),TEXT("TopRight"),TEXT("BotLeft"),TEXT("BotRight")};
    for (int32 I=0;I<4;++I)
    {
        if (Background[I].GetResourceObject()) continue;
        const FString Path=FString(TEXT("Interface\\QuestFrame\\UI-QuestGreeting-"))+Tiles[I];
        if (auto* Texture=Frames.LoadUITexture(Path))
        {
            Artwork.Emplace(Texture);
            Background[I].SetResourceObject(Texture);
        }
    }
    auto Load=[&](FSlateBrush& Brush,const TCHAR* Path,bool bPanel=false,bool bAdditive=false)
    {
        if (Brush.GetResourceObject()) return;
        if (auto* Texture=Frames.LoadUITexture(Path))
        {
            UObject* Resource = Texture;
            if (bAdditive)
            {
                // These BLPs have black backgrounds. FrameXML renders them with alphaMode="ADD".
                auto* Base = LoadObject<UMaterialInterface>(nullptr,TEXT("/Game/Materials/M_WowUiAdditive.M_WowUiAdditive"));
                if (!Base) return;
                auto* Highlight = UMaterialInstanceDynamic::Create(Base,GetTransientPackage());
                Highlight->SetTextureParameterValue(TEXT("Image"),Texture);
                Resource = Highlight;
            }
            Artwork.Emplace(Resource);
            Brush.DrawAs=ESlateBrushDrawType::Image;
            Brush.SetResourceObject(Resource);
            if (bPanel) Brush.SetUVRegion(FBox2f(FVector2f::ZeroVector,FVector2f(.625f,.6875f)));
        }
    };
    Load(PanelStyle.Normal,TEXT("Interface\\Buttons\\UI-Panel-Button-Up"),true);
    PanelStyle.Hovered=PanelStyle.Normal;
    Load(PanelStyle.Pressed,TEXT("Interface\\Buttons\\UI-Panel-Button-Down"),true);
    Load(PanelStyle.Disabled,TEXT("Interface\\Buttons\\UI-Panel-Button-Disabled"),true);
    Load(PanelHighlight,TEXT("Interface\\Buttons\\UI-Panel-Button-Highlight"),true,true);
    Load(CloseStyle.Normal,TEXT("Interface\\Buttons\\UI-Panel-MinimizeButton-Up"));
    CloseStyle.Hovered=CloseStyle.Normal;
    Load(CloseStyle.Pressed,TEXT("Interface\\Buttons\\UI-Panel-MinimizeButton-Down"));
    Load(CloseHighlight,TEXT("Interface\\Buttons\\UI-Panel-MinimizeButton-Highlight"),false,true);
    Load(RowStyle.Hovered,TEXT("Interface\\QuestFrame\\UI-QuestTitleHighlight"),false,true);
    static_assert(UE_ARRAY_COUNT(AvailableQuestIcons) == UE_ARRAY_COUNT(WowQuestMenuUi::AvailableIcons));
    for (int32 Index = 0; Index < UE_ARRAY_COUNT(AvailableQuestIcons); ++Index)
        Load(AvailableQuestIcons[Index], WowQuestMenuUi::AvailableIcons[Index]);
    Load(ActiveIcon,TEXT("Interface\\GossipFrame\\ActiveQuestIcon"));
    Load(IncompleteIcon,TEXT("Interface\\GossipFrame\\IncompleteQuestIcon"));
    Load(GossipIcon,TEXT("Interface\\GossipFrame\\GossipGossipIcon"));
    Load(Book,TEXT("Interface\\QuestFrame\\UI-QuestLog-BookIcon"));
    Load(GreetingFooter,TEXT("Interface\\QuestFrame\\UI-Quest-BotLeftPatch"));
    Load(AutoAcceptBottomRight,TEXT("Interface\\QuestFrame\\UI-QuestGreeting-BotRight-blank"));
    AutoAcceptBottomRight.SetUVRegion(static_cast<FBox2f>(Background[3].GetUVRegion()));
    Load(SectionDivider,TEXT("Interface\\QuestFrame\\UI-HorizontalBreak"));
    Load(ItemNameFrame,TEXT("Interface\\QuestFrame\\UI-QuestItemNameFrame"));
    Load(SelectedItemHighlight,TEXT("Interface\\QuestFrame\\UI-QuestItemHighlight"),false,true);
    for (int32 Index = 0; Index < 2; ++Index)
    {
        const FString Prefix = Index == 0 ? TEXT("Interface\\Buttons\\UI-ScrollBar-ScrollUpButton-") : TEXT("Interface\\Buttons\\UI-ScrollBar-ScrollDownButton-");
        auto ArrowArt = [&](FSlateBrush& Brush,const TCHAR* Suffix,bool bAdditive = false)
        {
            Load(Brush, *(Prefix + Suffix), false, bAdditive);
            Brush.SetUVRegion(FBox2f(FVector2f(.2f,.25f),FVector2f(.8f,.75f)));
        };
        auto& Style = ScrollArrowStyle[Index];
        ArrowArt(Style.Normal,TEXT("Up"));
        Style.Hovered = Style.Normal;
        ArrowArt(Style.Pressed,TEXT("Down"));
        ArrowArt(Style.Disabled,TEXT("Disabled"));
        ArrowArt(ScrollArrowHighlight[Index],TEXT("Highlight"),true);
        Style.SetNormalPadding(FMargin(0)).SetPressedPadding(FMargin(0));
    }
    Load(ScrollKnob,TEXT("Interface\\Buttons\\UI-ScrollBar-Knob"));
    ScrollKnob.SetUVRegion(FBox2f(FVector2f(.2f,.125f),FVector2f(.8f,.875f)));
    for (int32 Index = 0; Index < 3; ++Index)
    {
        Load(MoneyIcons[Index],TEXT("Interface\\MoneyFrame\\UI-MoneyIcons"));
        MoneyIcons[Index].SetUVRegion(FBox2f(FVector2f(Index * .25f,0), FVector2f((Index+1) * .25f,1)));
    }
    if (auto* Fonts=Frames.GetFontManager(); Fonts && Fonts->IsInitialized())
    {
        auto Font = [Fonts](const TCHAR* Role)
        {
            return Fonts->GetFont(Role, Fonts->GetFontSize(Role), EFontHinting::None);
        };
        TitleText.SetFont(WithQuestTracking(Font(TEXT("QuestTitleFont"))));
        BodyText.SetFont(WithQuestTracking(Font(TEXT("QuestFont"))));
        RowText.SetFont(WithQuestTracking(Font(TEXT("QuestFontLeft"))));
        CaptionText.SetFont(WithQuestTracking(Font(TEXT("GameFontHighlight"))));
        RewardNumber.SetFont(Font(TEXT("NumberFontNormalLarge")));
        RewardNumber.Font.OutlineSettings.OutlineSize = 1;
        StackNumber.SetFont(Font(TEXT("NumberFontNormal")));
        StackNumber.Font.OutlineSettings.OutlineSize = 1;
        SmallQuestText.SetFont(WithQuestTracking(Font(TEXT("QuestFontNormalSmall"))));
        NpcName->SetFont(CaptionText.Font);
    }
    // QuestFrame_SetPortrait uses "questnpc". The target may change while the
    // conversation stays open, and object/item quests use the book artwork.
    if (QuestUnitGuid && Frames.OnPortrait)
    {
        if (!Portrait.IsValid()) Portrait.Reset(NewObject<UImage>());
        Frames.OnPortrait(TEXT("NativeQuestGiverPortrait"), Portrait.Get(), QuestUnitGuid);
    }
    else if (Portrait.IsValid()) Portrait->SetVisibility(ESlateVisibility::Collapsed);
    NpcName->SetText(FText::FromString(Name));
}

void SWowQuestDialog::PrepareItems(UWowUIManager& UI, UWowConnectionManager* Connection, const FWowQuestDetails& Quest)
{
    ItemUI = &UI;
    ItemConnection = Connection;
    ItemIcons.Reset();
    RewardSpellIcon.Reset();
    const auto Spell = WowQuestRewardUi::Spell(Quest.DisplaySpell, Quest.CastSpell);
    if (!Spell.Icon.IsEmpty())
        if (auto* Texture = UI.GetFrameManager()->LoadUITexture(Spell.Icon))
            RewardSpellIcon = FDeferredCleanupSlateBrush::CreateBrush(Texture);
    auto Prepare = [&](const TArray<FWowQuestRewardItem>& Items)
    {
        for (const auto& Item : Items)
        {
            if (Connection) Connection->RequestItemTemplate(Item.ItemId);
            if (ItemIcons.Contains(Item.DisplayId)) continue;
            const auto* Display = FDbcStore::Get().ItemDisplayInfo().GetById(Item.DisplayId);
            if (Display && !Display->Icon1.IsEmpty())
                if (auto* Texture = UI.GetFrameManager()->LoadUITexture(TEXT("Interface\\Icons\\") + Display->Icon1))
                    ItemIcons.Add(Item.DisplayId, FDeferredCleanupSlateBrush::CreateBrush(Texture));
        }
    };
    if (Quest.RequestedItems.IsSet()) Prepare(Quest.RequestedItems->Items);
    Prepare(Quest.RewardItems);
    Prepare(Quest.ChoiceRewards);
}

void SWowQuestDialog::ApplyPageMaterial(FWowFrameManager& Frames, const FString* Material)
{
    const FString Requested = Material && *Material != TEXT("Parchment") ? *Material : FString();
    if (Requested == RenderedPageMaterial) return;

    RenderedPageMaterial.Reset();
    for (int32 Index = 0; Index < 4; ++Index)
    {
        PageMaterialBrushes[Index].SetResourceObject(nullptr);
        PageMaterialTextures[Index].Reset();
    }

    if (!Requested.IsEmpty())
    {
        static const TCHAR* Tiles[] = { TEXT("TopLeft"), TEXT("TopRight"), TEXT("BotLeft"), TEXT("BotRight") };
        UTexture2D* Textures[4] = {};
        bool bAllLoaded = true;
        for (int32 Index = 0; Index < 4; ++Index)
        {
            Textures[Index] = Frames.LoadUITexture(FString::Printf(TEXT("Interface\\ItemTextFrame\\ItemText-%s-%s"),
                *Requested, Tiles[Index]));
            bAllLoaded &= Textures[Index] != nullptr;
        }
        if (bAllLoaded)
        {
            RenderedPageMaterial = Requested;
            for (int32 Index = 0; Index < 4; ++Index)
            {
                PageMaterialTextures[Index].Reset(Textures[Index]);
                PageMaterialBrushes[Index].DrawAs = ESlateBrushDrawType::Image;
                PageMaterialBrushes[Index].SetResourceObject(Textures[Index]);
            }
        }
    }

    TitleText.SetColorAndOpacity(WowQuestDialogText::InkColor(RenderedPageMaterial, true));
    BodyText.SetColorAndOpacity(WowQuestDialogText::InkColor(RenderedPageMaterial, false));
    SmallQuestText.SetColorAndOpacity(BodyText.ColorAndOpacity);
}

void SWowQuestDialog::SetQuestApiActive(bool bActive, uint64 MenuRevision)
{
    if (auto* VM = ItemUI.IsValid() ? ItemUI->GetLuaVM() : nullptr)
        if (auto* Context = VM->GetState() ? WowLuaApi::GetContext(VM->GetState()) : nullptr)
        {
            Context->bQuestDialogActive = bActive;
            Context->bQuestRewardPage = bActive && bIsRewardDialog;
            if (bActive) Context->ShownQuestDialogWidget = SharedThis(this);
            else Context->ShownQuestDialogWidget.Reset();
            Context->ShownQuestMenuRevision = MenuRevision;
            if (MenuRevision) Context->ShownQuestMenuWidget = SharedThis(this);
            else Context->ShownQuestMenuWidget.Reset();
        }
}

FString SWowQuestDialog::Label(const TCHAR* Key, const TCHAR* Fallback) const
{
    if (ItemUI.IsValid() && ItemUI->GetEventSystem())
    {
        const FString Localized = ItemUI->GetEventSystem()->ResolveText(Key);
        if (!Localized.IsEmpty() && Localized != Key) return Localized;
    }
    return Fallback;
}

TSharedRef<SWidget> SWowQuestDialog::ItemButton(const FWowQuestRewardItem& Item, EItemGroup Group, int32 Index)
{
    const TCHAR* Prefix = Group == EItemGroup::Required ? TEXT("QuestRequiredItem") :
        Group == EItemGroup::Choice ? TEXT("QuestChoice") : TEXT("QuestFixedItem");
    auto ItemTag = [Prefix,Index](const TCHAR* Part) { return FName(*FString::Printf(TEXT("%s%s%d"),Prefix,Part,Index)); };
    const auto Canvas = SNew(SConstraintCanvas);
    const auto Icon = ItemIcons.FindRef(Item.DisplayId);
    // The stock LargeItemButtonTemplate leaves transparent margins in its 128x64 name plate.
    const auto Tint = TAttribute<FSlateColor>::CreateLambda([this, Id = Item.ItemId, Group]() -> FSlateColor
    {
        if (Group != EItemGroup::Required && ItemUI.IsValid() && ItemUI->GetLuaVM() && ItemUI->GetLuaVM()->IsInitialized())
        {
            auto* Context = WowLuaApi::GetContext(ItemUI->GetLuaVM()->GetState());
            const auto* Data = ItemConnection.IsValid() ? ItemConnection->PacketHandler.ItemTemplates.Find(Id) : nullptr;
            if (Context && Data && !WowLuaApi::CanUseItem(Context,*Data))
                return FLinearColor::FromSRGBColor(FColor(230,0,0));
        }
        return FLinearColor::White;
    });
    Canvas->AddSlot().Alignment(FVector2D::ZeroVector).Offset(FMargin(0,0,39,39))
        [SNew(SImage).Tag(ItemTag(TEXT("Icon"))).Image_Lambda([Icon] { return FDeferredCleanupSlateBrush::TrySlateBrush(Icon); }).ColorAndOpacity(Tint)];
    Canvas->AddSlot().Alignment(FVector2D::ZeroVector).Offset(FMargin(29,-12.5f,128,64))
        [SNew(SImage).Tag(ItemTag(TEXT("NameFrame"))).Image(&ItemNameFrame).ColorAndOpacity(Tint)];
    const auto Name = WrappedText(FString(), CaptionText, 90.f);
    Name->SetTag(ItemTag(TEXT("Name")));
    Name->SetText(TAttribute<FText>::CreateLambda([this, Id = Item.ItemId]
    {
        const auto* Data = ItemConnection.IsValid() ? ItemConnection->PacketHandler.ItemTemplates.Find(Id) : nullptr;
        return FText::FromString(Data ? Data->Name : Label(TEXT("RETRIEVING_ITEM_INFO"),TEXT("Retrieving item information...")));
    }));
    // LargeItemButtonTemplate gives the name 90x36 units. Wrap at the full
    // width first. A long localized name can scale down uniformly to fit.
    Canvas->AddSlot().Alignment(FVector2D::ZeroVector).Offset(FMargin(46,1.5f,90,36))
        [SNew(SScaleBox).HAlign(HAlign_Left).VAlign(VAlign_Center)
            .Stretch(EStretch::ScaleToFit).StretchDirection(EStretchDirection::DownOnly)[Name]];
    if (Item.Count > 1)
        Canvas->AddSlot().Alignment(FVector2D::ZeroVector).Offset(FMargin(0,0,38,38))
            [SNew(SBox).HAlign(HAlign_Right).VAlign(VAlign_Bottom)
                [SNew(STextBlock).Tag(ItemTag(TEXT("Count"))).TextStyle(&StackNumber).Text(FText::AsNumber(Item.Count))]];

    if (Group == EItemGroup::Choice && bIsRewardDialog)
    {
        Canvas->AddSlot().Alignment(FVector2D::ZeroVector).Offset(FMargin(-8,-7,256,64))
            [SNew(SImage).Tag(ItemTag(TEXT("Selected"))).Image(&SelectedItemHighlight).Visibility_Lambda([this, Index]
                { return SelectedRewardChoice == Index ? EVisibility::HitTestInvisible : EVisibility::Hidden; })];
    }
    const auto Button = SNew(SWowQuestLinkButton).Tag(ItemTag(TEXT(""))).IsFocusable(false).ButtonStyle(&ItemStyle).ContentPadding(FMargin(0))
        .HAlign(HAlign_Fill).VAlign(VAlign_Fill)[Canvas];
    const TWeakPtr<SButton> Weak = Button;
    Button->SetOnHovered(FSimpleDelegate::CreateLambda([this,Weak,Id = Item.ItemId]
    {
        const auto Card = Weak.Pin();
        if (Card && ItemUI.IsValid()) WowQuestItemTooltip::Show(*ItemUI.Get(),Id,Card->GetCachedGeometry());
    }));
    Button->SetOnUnhovered(FSimpleDelegate::CreateLambda([this] { if (ItemUI.IsValid()) WowQuestItemTooltip::Hide(*ItemUI.Get()); }));
    Button->SetOnClicked(FOnClicked::CreateSP(this, &SWowQuestDialog::OnRewardItemClicked, Group, Index, Item.ItemId));
    return SNew(SBox).WidthOverride(147).HeightOverride(41)[Button];
}

void SWowQuestDialog::AddItemGrid(const TArray<FWowQuestRewardItem>& Items, EItemGroup Group, float Left, float Top)
{
    const bool bRequired = Group == EItemGroup::Required;
    for (int32 Index = 0; Index < Items.Num(); Index += 2)
    {
        const auto Row = SNew(SHorizontalBox);
        Row->AddSlot().AutoWidth()[ItemButton(Items[Index],Group,Index)];
        if (Items.IsValidIndex(Index + 1))
            Row->AddSlot().AutoWidth().Padding(bRequired ? 2.f : 1.f,0,0,0)[ItemButton(Items[Index+1],Group,Index+1)];
        ContentArea->AddSlot().HAlign(HAlign_Left).Padding(Left,Index == 0 ? Top : (bRequired ? 3.f : 2.f),0,0)[Row];
    }
}

TSharedRef<SWidget> SWowQuestDialog::MoneyAmount(uint32 Amount, bool bRequired)
{
    const auto Row = SNew(SHorizontalBox);
    const uint32 Coins[] = {Amount / 10000, Amount / 100 % 100, Amount % 100};
    const int32 IconSize = bRequired ? 13 : 19;
    for (int32 Index = 0; Index < 3; ++Index)
    {
        if (!Coins[Index]) continue;
        Row->AddSlot().AutoWidth().VAlign(VAlign_Center)
            [SNew(STextBlock).TextStyle(bRequired ? &StackNumber : &RewardNumber).Text(FText::AsNumber(Coins[Index]))
                .ColorAndOpacity_Lambda([this,bRequired,Amount]() -> FSlateColor
                {
                    const auto* Player = ItemConnection.IsValid() ? ItemConnection->PacketHandler.EntityManager.GetLocalPlayer() : nullptr;
                    return bRequired && Player && Player->GetCoinage() < Amount ? FLinearColor::Red : FLinearColor::White;
                })];
        Row->AddSlot().AutoWidth().VAlign(VAlign_Center).Padding(0,0,4,0)
            [SNew(SBox).WidthOverride(IconSize).HeightOverride(IconSize)[SNew(SImage).Image(&MoneyIcons[Index])]];
    }
    return Row;
}

TSharedRef<SWidget> SWowQuestDialog::PanelButton(const FString& Label,FOnClicked Action,float Width,bool bClose,TAttribute<bool> Enabled)
{
    const auto Button=SNew(SButton).Tag(bClose ? FName(TEXT("CloseButton")) : NAME_None).ButtonStyle(bClose?&CloseStyle:&PanelStyle)
        .ContentPadding(FMargin(0)).HAlign(HAlign_Fill).VAlign(VAlign_Fill).OnClicked(Action).IsEnabled(Enabled);
    const TWeakPtr<SButton> Weak=Button;
    const auto Content=SNew(SOverlay);
    Content->AddSlot()
        [SNew(SImage).Image(bClose?&CloseHighlight:&PanelHighlight).ColorAndOpacity(FLinearColor(1,1,1,.55f))
            .Visibility_Lambda([Weak]() {const auto B=Weak.Pin(); return B && B->IsEnabled() && B->IsHovered()?EVisibility::HitTestInvisible:EVisibility::Hidden;})];
    if (!bClose)
        Content->AddSlot().HAlign(HAlign_Center).VAlign(VAlign_Center)
            [SNew(STextBlock).TextStyle(&CaptionText).Text(FText::FromString(Label))
                .TextShapingMethod(ETextShapingMethod::FullShaping)
                .ColorAndOpacity_Lambda([Weak]() -> FSlateColor {
                    const auto Current = Weak.Pin();
                    if (Current && !Current->IsEnabled()) return FLinearColor::FromSRGBColor(FColor(128,128,128));
                    return Current && Current->IsHovered() ? FLinearColor::White : FLinearColor::FromSRGBColor(FColor(255,209,0));
                })];
    Button->SetContent(Content);
    return SNew(SBox).WidthOverride(Width).HeightOverride(bClose?32.f:22.f)[Button];
}

namespace
{
constexpr int32 OfferGradientLength = 30;
constexpr float OfferGlyphsPerSecond = 70.f;
constexpr float OfferFooterDuration = .5f;
constexpr float OfferDescriptionWidth = 285.f;

float QuestTextAspect()
{
    FVector2D ViewportSize(1024, 768);
    if (GEngine && GEngine->GameViewport) GEngine->GameViewport->GetViewportSize(ViewportSize);
    return ViewportSize.Y > 0 ? FMath::Max(1.0, ViewportSize.X * 0.75 / ViewportSize.Y) : 1.f;
}

float QuestTextLineHeight(const FTextBlockStyle& Style, float Scale)
{
    const auto Measure = FSlateApplication::Get().GetRenderer()->GetFontMeasureService();
    const int32 Height = Measure->GetMaxCharacterHeight(Style.Font, Scale)
        + FMath::RoundToInt(FMath::Abs(Style.ShadowOffset.Y) * Scale);
    const int32 Advance = FMath::Max(1, FMath::RoundToInt(Style.Font.Size * (96.f / 72.f) * Scale));
    return Height > 0 ? float(Advance) / Height : 1.f;
}

void ApplyQuestInkTransform(const TSharedRef<SWidget>& Widget, FVector2f Offset = FVector2f::ZeroVector)
{
    Widget->SetRenderTransformPivot(FVector2D::ZeroVector);
    Widget->SetRenderTransform(TAttribute<TOptional<FSlateRenderTransform>>::CreateLambda([Offset]() -> TOptional<FSlateRenderTransform>
    {
        return FSlateRenderTransform(FScale2D(QuestTextAspect(), 1.f), Offset);
    }));
}
}

TSharedRef<STextBlock> SWowQuestDialog::WrappedText(const FString& Text,const FTextBlockStyle& Style,float Width) const
{
    return SNew(STextBlock).TextStyle(&Style).Text(FText::FromString(Text))
        .TextShapingMethod(ETextShapingMethod::FullShaping)
        .WrapTextAt(Width).WrappingPolicy(ETextWrappingPolicy::AllowPerCharacterWrapping)
        .Justification(ETextJustify::Left)
        .LineHeightPercentage_Lambda([this,&Style]()
        {
            // 3.3.5a advances by the requested pixel height, whereas Slate uses
            // the font's ascent and descent. Account for pixel rounding on resize.
            return QuestTextLineHeight(Style, GetCachedGeometry().GetAccumulatedLayoutTransform().GetScale());
        });
}

TSharedRef<STextBlock> SWowQuestDialog::ParchmentText(const FString& Text,const FTextBlockStyle& Style,float Width,FVector2f InkOffset) const
{
    // Wrath's parchment glyphs widen with aspect while the pane follows viewport height.
    // Bind both the wrap width and ink scale so an open dialog follows window resizes.
    const auto Block = WrappedText(Text, Style, Width);
    Block->SetWrapTextAt(TAttribute<float>::CreateLambda([Width]() { return Width / QuestTextAspect(); }));
    ApplyQuestInkTransform(Block, InkOffset);
    return Block;
}

TSharedRef<SWidget> SWowQuestDialog::GossipRow(const FString& Label,const FSlateBrush* Icon,FOnClicked Action,
    bool bEnabled, float IconIntensity)
{
    return SNew(SButton).ButtonStyle(&RowStyle).ContentPadding(FMargin(0,1)).IsEnabled(bEnabled)
        .HAlign(HAlign_Fill).VAlign(VAlign_Center).OnClicked(Action)
        [SNew(SHorizontalBox)
            +SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Top).Padding(3,0,1,0)
                [SNew(SBox).WidthOverride(16).HeightOverride(16)
                    [SNew(SImage).Image(Icon).ColorAndOpacity(FLinearColor(IconIntensity,IconIntensity,IconIntensity))]]
            +SHorizontalBox::Slot().FillWidth(1.f)
                [ParchmentText(Label,RowText,275)]];
}

void SWowQuestDialog::ShowQuestDetails(const FWowQuestDetails& QuestDetails, bool bPvPRealm)
{
    const auto* Connection = ItemConnection.Get();
    const auto* Handler = Connection ? &Connection->PacketHandler : nullptr;
    QuestSourceMenuRevision = Handler && IsShowingGossip(Handler->GossipMenu.Revision) &&
        WowQuestDialogActions::CanReturnToSourceMenu(QuestDetails, Handler->GossipMenu,
            ShownGossipRevision, Handler->EntityManager.LocalPlayerGuid) ? ShownGossipRevision : 0;
    ContentArea->ScrollToStart();
    CurrentQuest = QuestDetails;
    bIsRewardDialog = false;
    bQuestDecisionSubmitted = false;
    QuestProgressRetryAt = 0.0;
    bPvPQuestNeedsConfirmation = WowQuestDialogActions::FlagsPvP(QuestDetails, bPvPRealm);
    SetQuestApiActive(true);
    SelectedRewardChoice = 0;

    RefreshContent();
    SetVisibility(EVisibility::Visible);

    UE_LOG(LogWowQuestDialog, Log, TEXT("Showing quest details: %s"), *QuestDetails.Title);
}

void SWowQuestDialog::ShowQuestReward(const FWowQuestDetails& QuestDetails)
{
    QuestSourceMenuRevision = 0;
    ContentArea->ScrollToStart();
    CurrentQuest = QuestDetails;
    bIsRewardDialog = true;
    bQuestDecisionSubmitted = false;
    QuestProgressRetryAt = 0.0;
    SetQuestApiActive(true);
    SelectedRewardChoice = QuestDetails.ChoiceRewards.IsEmpty() ? 0 : INDEX_NONE;

    RefreshContent();
    SetVisibility(EVisibility::Visible);

    UE_LOG(LogWowQuestDialog, Log, TEXT("Showing quest reward: %s"), *QuestDetails.Title);
}

void SWowQuestDialog::CloseDialog()
{
    ResetOfferReveal();
    ClearConfirmation();
    ShownGossipRevision = 0;
    QuestSourceMenuRevision = 0;
    QuestProgressRetryAt = 0.0;
    SetQuestApiActive(false);
    if (Portrait.IsValid()) Portrait->SetVisibility(ESlateVisibility::Collapsed);
    if (ItemUI.IsValid()) WowQuestItemTooltip::Hide(*ItemUI.Get());
    GreetingBlock.Reset();
    GreetingText.Reset();
    CurrentQuest = FWowQuestDetails();
    SetVisibility(EVisibility::Collapsed);

    UE_LOG(LogWowQuestDialog, Log, TEXT("Closed quest dialog"));
}

void SWowQuestDialog::AcceptCurrentQuest()
{
    if (!bIsRewardDialog && !CurrentQuest.RequestedItems.IsSet() && CurrentQuest.QuestId && GetVisibility()==EVisibility::Visible) OnAcceptClicked();
}

void SWowQuestDialog::ContinueCurrentQuest()
{
    OnContinueClicked();
}

void SWowQuestDialog::CompleteCurrentQuest()
{
    if (bIsRewardDialog && CurrentQuest.QuestId && GetVisibility()==EVisibility::Visible) OnCompleteClicked();
}

bool SWowQuestDialog::RequestQuestReward(int32 Choice)
{
    if (!CanSubmitQuestDecision() || !bIsRewardDialog) return true;
    if (CurrentQuest.ChoiceRewards.IsEmpty())
    {
        if (Choice > 0) return false;
        SelectedRewardChoice = 0;
    }
    else
    {
        if (!CurrentQuest.ChoiceRewards.IsValidIndex(Choice)) return false;
        SelectedRewardChoice = Choice;
    }
    OnCompleteClicked();
    return true;
}

void SWowQuestDialog::DismissCurrentQuest()
{
    OnDeclineClicked();
}

FReply SWowQuestDialog::DeclineCurrentQuest()
{
    auto* Connection = ItemConnection.Get();
    if (!Connection || !CanSubmitQuestDecision() || bIsRewardDialog)
    {
        return OnDeclineClicked();
    }

    auto& Handler = Connection->PacketHandler;
    const uint64 Guid = CurrentQuest.QuestGiverGuid;
    const auto* Source = Handler.EntityManager.Find(Guid);
    // Build 12340 resumes gossip before testing the autoLaunched flag.
    if (!Source || !Source->IsUnit() || Source->IsPlayer() ||
        !(Source->GetField(UnitField::NPC_FLAGS) & WowNpcFlags::GOSSIP) ||
        !WowQuestDialogActions::CanReturnToSourceMenu(CurrentQuest, Handler.GossipMenu,
            QuestSourceMenuRevision, Handler.EntityManager.LocalPlayerGuid))
    {
        return OnDeclineClicked();
    }

    bQuestDecisionSubmitted = true;
    CloseDialog();
    Connection->SendGossipHello(Guid);
    return FReply::Handled();
}

void SWowQuestDialog::ShowGossip(const FWowGossipMenu& Menu, int32 PlayerLevel)
{
    QuestSourceMenuRevision = 0;
    ResetOfferReveal();
    ClearConfirmation();
    ShownGossipRevision = Menu.Revision;
    SetQuestApiActive(false, Menu.Revision);
    if (ItemUI.IsValid()) WowQuestItemTooltip::Hide(*ItemUI.Get());
    ContentArea->ScrollToStart();
    CurrentQuest=FWowQuestDetails();
    bIsRewardDialog = false;
    bQuestDecisionSubmitted = false;
    QuestProgressRetryAt = 0.0;
    bUsesGossipFrame = !Menu.bQuestList;
    ContentArea->ClearChildren();  ButtonArea->ClearChildren();
    ContentArea->AddSlot()[SNew(SSpacer).Size(FVector2D(1,10))];
    GreetingText = ParchmentText(Menu.Greeting, Menu.bQuestList ? BodyText : RowText, 270);
    ContentArea->AddSlot()
        [SAssignNew(GreetingBlock,SBox).Padding(FMargin(10,0,20,Menu.bQuestList ? 0 : 20))
            [GreetingText.ToSharedRef()]];
    UpdateGossipGreeting(Menu.Greeting);

    auto AddQuestRow = [&](const FWowGossipQuest& Quest)
    {
        const bool bActive = Quest.IsActive();
        const bool bTrivial = WowQuestMenuUi::IsTrivial(Quest.Level, PlayerLevel);
        const FString Title = bTrivial ? WowUiPlainText(Label(TEXT("TRIVIAL_QUEST_DISPLAY"),
            TEXT("%s (low level)")).Replace(TEXT("%s"), *Quest.Title)) : Quest.Title;
        const auto* Icon = bActive ? (Quest.IsComplete() ? &ActiveIcon : &IncompleteIcon)
            : &AvailableQuestIcons[WowQuestMenuUi::AvailableIconIndex(Quest)];
        const float Intensity = WowQuestMenuUi::IconIntensity(bTrivial, bActive && Menu.bQuestList);
        ContentArea->AddSlot().Padding(0,0,0,Menu.bQuestList ? 2 : 3)
            [GossipRow(Title, Icon,
            FOnClicked::CreateLambda([this,Id=Quest.Id,Revision=Menu.Revision]()
            {
                SelectDisplayedQuest(Id, Revision);
                return FReply::Handled();
            }),
            true, Intensity)];
    };
    if (Menu.bQuestList)
    {
        auto AddSection = [&](const TCHAR* Heading,bool bActive)
        {
            auto IsInSection = [bActive](const FWowGossipQuest& Quest){ return Quest.IsActive() == bActive; };
            if (!Menu.Quests.ContainsByPredicate(IsInSection)) return false;
            ContentArea->AddSlot().Padding(10,10,20,5)
                [ParchmentText(Heading,TitleText,270)];
            for (const auto& Quest : Menu.Quests)
                if (IsInSection(Quest)) AddQuestRow(Quest);
            return true;
        };
        const bool bHasActive = AddSection(TEXT("Current Quests"),true);
        if (bHasActive && Menu.Quests.ContainsByPredicate([](const FWowGossipQuest& Quest){ return !Quest.IsActive(); }))
            ContentArea->AddSlot().HAlign(HAlign_Left).Padding(22,10,0,0)
                [SNew(SBox).WidthOverride(256).HeightOverride(32)[SNew(SImage).Image(&SectionDivider)]];
        AddSection(TEXT("Available Quests"),false);
    }
    else
    {
        for (const auto& Quest : Menu.Quests) AddQuestRow(Quest);
    }
    for (const auto& Option : Menu.Options)
        ContentArea->AddSlot().Padding(0,0,0,3)[GossipRow(Option.Text,&GossipIcon,
            FOnClicked::CreateLambda([this,Id=Option.Id,Revision=Menu.Revision]
            {
                SelectDisplayedOption(Id, Revision);
                return FReply::Handled();
            }), !Option.bCoded)];
    ButtonArea->AddSlot().FillWidth(1)[SNew(SSpacer)];
    ButtonArea->AddSlot().AutoWidth()[PanelButton(TEXT("Goodbye"),FOnClicked::CreateSP(this,&SWowQuestDialog::OnDeclineClicked))];
    SetVisibility(EVisibility::Visible);
}

void SWowQuestDialog::UpdateGossipGreeting(const FString& Greeting)
{
    if (GreetingText && GreetingBlock)
    {
        GreetingText->SetText(FText::FromString(Greeting));
        GreetingBlock->SetVisibility(Greeting.IsEmpty() ? EVisibility::Collapsed : EVisibility::HitTestInvisible);
    }
}

bool SWowQuestDialog::IsShowingGossip(uint64 Revision) const
{
    return Revision && ShownGossipRevision == Revision && GetVisibility().IsVisible();
}

void SWowQuestDialog::SelectDisplayedQuest(uint32 QuestId, uint64 Revision)
{
    if (IsShowingGossip(Revision) && !IsConfirming()) OnGossipQuest.ExecuteIfBound(QuestId);
}

void SWowQuestDialog::SelectDisplayedOption(uint32 OptionId, uint64 Revision)
{
    if (IsShowingGossip(Revision) && !IsConfirming()) OnGossipOption.ExecuteIfBound(OptionId, Revision);
}

bool SWowQuestDialog::IsConfirmingGossip() const
{
    return IsConfirming() && !bDeclineQuestOnCancel;
}

bool SWowQuestDialog::IsConfirming() const
{
    return ConfirmationArea && ConfirmationArea->GetVisibility().IsVisible();
}

bool SWowQuestDialog::CanSubmitQuestDecision() const
{
    if (!CurrentQuest.QuestId || !GetVisibility().IsVisible() || IsConfirming() || bQuestDecisionSubmitted) return false;
    const auto* Connection = ItemConnection.Get();
    if (!Connection) return true;
    const auto& Packet = Connection->PacketHandler.QuestDetails;
    return Connection->GetState() == EWowSessionState::WorldInGame &&
        Packet.QuestId == CurrentQuest.QuestId && Packet.QuestGiverGuid == CurrentQuest.QuestGiverGuid &&
        Packet.RequestedItems.IsSet() == CurrentQuest.RequestedItems.IsSet();
}

bool SWowQuestDialog::CanContinueQuest() const
{
    const auto* Connection = ItemConnection.Get();
    return Connection && CanSubmitQuestDecision() && FPlatformTime::Seconds() >= QuestProgressRetryAt &&
        Connection->PacketHandler.EntityManager.CanCompleteQuestRequest(CurrentQuest);
}

void SWowQuestDialog::ShowGossipConfirmation(const FString& Text, uint32 Money, FSimpleDelegate OnAccept)
{
    ShowConfirmation(Text, Money, Label(TEXT("ACCEPT"), TEXT("Accept")), MoveTemp(OnAccept), false);
}

void SWowQuestDialog::ShowConfirmation(const FString& Text, uint32 Money, const FString& AcceptLabel, FSimpleDelegate OnAccept, bool bDeclineQuest)
{
    ClearConfirmation();
    const uint64 Serial = ++ConfirmationSerial;
    bDeclineQuestOnCancel = bDeclineQuest;
    const auto Prompt = SNew(SVerticalBox);
    Prompt->AddSlot().AutoHeight().HAlign(HAlign_Left).Padding(10,14,20,0)
        [ParchmentText(Text, BodyText, 275)];
    if (Money)
    {
        Prompt->AddSlot().AutoHeight().HAlign(HAlign_Left).Padding(10,12,20,0)
            [SNew(SHorizontalBox)
                + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0,0,16,0)
                    [ParchmentText(Label(TEXT("REQUIRED_MONEY"), TEXT("Required Money:")), BodyText, 200)]
                + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
                    [MoneyAmount(Money, true)]];
    }
    Prompt->AddSlot().FillHeight(1.f)[SNew(SSpacer)];
    Prompt->AddSlot().AutoHeight()
        [SNew(SBox).HeightOverride(22.f)
            [SNew(SHorizontalBox)
                + SHorizontalBox::Slot().AutoWidth()
                    [PanelButton(AcceptLabel,
                        FOnClicked::CreateSP(this, &SWowQuestDialog::OnConfirmationAccepted, Serial, MoveTemp(OnAccept)),
                        bDeclineQuest && Money ? 120.f : 78.f)]
                + SHorizontalBox::Slot().FillWidth(1.f)[SNew(SSpacer)]
                + SHorizontalBox::Slot().AutoWidth()
                    [PanelButton(Label(TEXT("CANCEL"), TEXT("Cancel")),
                        FOnClicked::CreateSP(this, &SWowQuestDialog::OnConfirmationCancelled, Serial))]]];
    ContentArea->SetVisibility(EVisibility::Hidden);
    ButtonArea->SetVisibility(EVisibility::Hidden);
    ConfirmationArea->SetContent(Prompt);
    ConfirmationArea->SetVisibility(EVisibility::Visible);
}

FReply SWowQuestDialog::OnConfirmationAccepted(uint64 Serial, FSimpleDelegate OnAccept)
{
    if (Serial == ConfirmationSerial && ClearConfirmation()) OnAccept.ExecuteIfBound();
    return FReply::Handled();
}

FReply SWowQuestDialog::OnConfirmationCancelled(uint64 Serial)
{
    if (Serial == ConfirmationSerial) CancelConfirmation();
    return FReply::Handled();
}

bool SWowQuestDialog::CancelConfirmation()
{
    const bool bCloseQuest = bDeclineQuestOnCancel;
    if (!ClearConfirmation()) return false;
    if (bCloseQuest) OnDeclineClicked();
    return true;
}

bool SWowQuestDialog::ClearConfirmation()
{
    if (!IsConfirming()) return false;
    ++ConfirmationSerial;
    bDeclineQuestOnCancel = false;
    ConfirmationArea->SetVisibility(EVisibility::Collapsed);
    ConfirmationArea->SetContent(SNullWidget::NullWidget);
    ContentArea->SetVisibility(EVisibility::Visible);
    ButtonArea->SetVisibility(EVisibility::Visible);
    return true;
}

void SWowQuestDialog::BeginOfferReveal(const TSharedRef<STextBlock>& Description)
{
    OfferGradient.Reset(NewObject<UWowTextBlock>());
    OfferGradient->SetFont(BodyText.Font);
    OfferGradient->SetColorAndOpacity(BodyText.ColorAndOpacity);
    OfferGradient->SetShadowOffset(BodyText.ShadowOffset);
    OfferGradient->SetShadowColorAndOpacity(BodyText.ShadowColorAndOpacity);
    OfferGradient->SetNonSpaceWrapping(true);
    OfferGradient->SetVerticalJustification(TEXT("TOP"));
    FShapedTextOptions Shaping;
    Shaping.bOverride_TextShapingMethod = true;
    Shaping.TextShapingMethod = ETextShapingMethod::FullShaping;
    OfferGradient->SetShapedTextOptions(Shaping);
    // Native quest text has already been formatted and is rendered literally.
    OfferGradient->SetText(FText::FromString(CurrentQuest.Details.Replace(TEXT("|"), TEXT("||"))));
    OfferGradient->SetWrapTextAt(OfferDescriptionWidth / QuestTextAspect());
    OfferGradient->SetAlphaGradient(0, OfferGradientLength);
    const auto Gradient = OfferGradient->TakeWidget();
    ApplyQuestInkTransform(Gradient);

    OfferDescription = Description;
    Description->SetVisibility(EVisibility::Hidden);
    // Hidden text reserves the original row's size while the rich runs paint the reveal.
    OfferGradientWidget = SNew(SBox).WidthOverride(0.f).HeightOverride(0.f)
        .VAlign(VAlign_Top).Visibility(EVisibility::HitTestInvisible)[Gradient];
    ContentArea->AddSlot().HAlign(HAlign_Left).Padding(5, 5, 0, 0)
        [SAssignNew(OfferDescriptionLayer, SOverlay)
            + SOverlay::Slot()[Description]
            + SOverlay::Slot()[OfferGradientWidget.ToSharedRef()]];
    OfferFooterStart = ContentArea->NumSlots();
}

void SWowQuestDialog::UpdateOfferFooter(float Opacity)
{
    for (int32 Index = OfferFooterStart; Index < ContentArea->NumSlots(); ++Index)
    {
        const auto& Row = ContentArea->GetSlot(Index).GetWidget();
        Row->SetRenderOpacity(Opacity);
        Row->SetVisibility(Opacity <= 0.f ? EVisibility::Hidden : EVisibility::Visible);
    }
}

void SWowQuestDialog::ResetOfferReveal()
{
    if (OfferDescriptionLayer && OfferGradientWidget)
        OfferDescriptionLayer->RemoveSlot(OfferGradientWidget.ToSharedRef());
    if (OfferDescription) OfferDescription->SetVisibility(EVisibility::Visible);
    OfferDescriptionLayer.Reset();
    OfferGradientWidget.Reset();
    OfferDescription.Reset();
    OfferGradient.Reset();
    OfferFooterStart = INDEX_NONE;
    OfferGradientStart = 0;
    OfferRevealTime = 0.f;
    OfferFooterTime = 0.f;
}

void SWowQuestDialog::Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime)
{
    SCompoundWidget::Tick(AllottedGeometry, InCurrentTime, InDeltaTime);
    if (OfferFooterStart == INDEX_NONE || !ContentArea->GetVisibility().IsVisible()) return;

    if (OfferGradient.IsValid())
    {
        OfferGradient->SetWrapTextAt(OfferDescriptionWidth / QuestTextAspect());
        OfferGradient->SetLineHeightPercentage(QuestTextLineHeight(BodyText, AllottedGeometry.GetAccumulatedLayoutTransform().GetScale()));
        OfferRevealTime += InDeltaTime;
        const int32 Start = FMath::FloorToInt(OfferRevealTime * OfferGlyphsPerSecond);
        if (Start == OfferGradientStart) return;
        OfferGradientStart = Start;
        if (OfferGradient->SetAlphaGradient(Start, OfferGradientLength)) return;

        OfferDescriptionLayer->RemoveSlot(OfferGradientWidget.ToSharedRef());
        OfferDescription->SetVisibility(EVisibility::Visible);
        OfferDescriptionLayer.Reset();
        OfferGradientWidget.Reset();
        OfferDescription.Reset();
        OfferGradient.Reset();
        return;
    }

    OfferFooterTime += InDeltaTime;
    const float Opacity = FMath::Min(OfferFooterTime / OfferFooterDuration, 1.f);
    UpdateOfferFooter(Opacity);
    if (Opacity >= 1.f) ResetOfferReveal();
}

void SWowQuestDialog::RefreshContent()
{
    ResetOfferReveal();
    ClearConfirmation();
    ShownGossipRevision = 0;
    if (ItemUI.IsValid()) WowQuestItemTooltip::Hide(*ItemUI.Get());
    bUsesGossipFrame = false;
    GreetingBlock.Reset();
    GreetingText.Reset();
    ContentArea->ClearChildren();
    ButtonArea->ClearChildren();

    const bool bProgress = CurrentQuest.RequestedItems.IsSet();
    auto AddParagraph = [&](const FString& Text, const FTextBlockStyle& Style, float Top, float Width = 285.f)
    {
        // Keep the existing ink correction for the turn-in baseline.
        const FVector2f InkOffset = bProgress || bIsRewardDialog
            ? FVector2f(2.f, &Style == &TitleText ? -3.f : -2.f) : FVector2f::ZeroVector;
        const auto Paragraph = ParchmentText(Text,Style,Width,InkOffset);
        ContentArea->AddSlot().HAlign(HAlign_Left).Padding(5,Top,0,0)[Paragraph];
    };
    AddParagraph(CurrentQuest.Title, TitleText, 10);
    if (!CurrentQuest.Details.IsEmpty())
    {
        const auto* VM = ItemUI.IsValid() ? ItemUI->GetLuaVM() : nullptr;
        const bool bReveal = !bProgress && !bIsRewardDialog
            && !WowLuaApi::IsInstantQuestTextEnabled(VM ? VM->GetState() : nullptr)
            && !CurrentQuest.Details.TrimStartAndEnd().IsEmpty();
        if (bReveal)
            BeginOfferReveal(ParchmentText(CurrentQuest.Details, BodyText, OfferDescriptionWidth));
        else
            AddParagraph(CurrentQuest.Details, BodyText, 5, bProgress ? 275.f : OfferDescriptionWidth);
    }

    if (bProgress)
    {
        const auto& Request = CurrentQuest.RequestedItems.GetValue();
        if (!Request.Items.IsEmpty() || Request.Money)
            AddParagraph(Label(TEXT("TURN_IN_ITEMS"),TEXT("Required items:")), TitleText, 10, 295);
        if (Request.Money)
        {
            const auto* Player = ItemConnection.IsValid() ? ItemConnection->PacketHandler.EntityManager.GetLocalPlayer() : nullptr;
            const bool bHaveMoney = Player && Player->GetCoinage() >= Request.Money;
            ContentArea->AddSlot().HAlign(HAlign_Left).Padding(5,10,0,0)
                [SNew(SHorizontalBox)
                    +SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
                        [SNew(STextBlock).TextStyle(&SmallQuestText).Text(FText::FromString(Label(TEXT("REQUIRED_MONEY"),TEXT("Required Money:"))))
                            .ColorAndOpacity(bHaveMoney ? FLinearColor::FromSRGBColor(FColor(51,51,51)) : FLinearColor::Black)]
                    +SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(10,0,0,0)
                        [MoneyAmount(Request.Money,true)]];
        }
        AddItemGrid(Request.Items,EItemGroup::Required,Request.Money ? 5.f : 2.f,Request.Money ? 10.f : 5.f);
    }
    else
    {
        if (CurrentQuest.RequiredMoney)
        {
            ContentArea->AddSlot().HAlign(HAlign_Left).Padding(5,10,0,0)
                [SNew(SHorizontalBox)
                    +SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0,0,16,0)
                        [ParchmentText(Label(TEXT("REQUIRED_MONEY"),TEXT("Required Money:")), BodyText, 200)]
                    +SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
                        [MoneyAmount(CurrentQuest.RequiredMoney, true)]];
        }
        if (!CurrentQuest.Objectives.IsEmpty())
        {
            AddParagraph(Label(TEXT("QUEST_OBJECTIVES"),TEXT("Quest Objectives")),TitleText,10);
            AddParagraph(CurrentQuest.Objectives,BodyText,5);
        }
        if (!bIsRewardDialog && CurrentQuest.SuggestedPlayers)
        {
            const FString GroupSize = LexToString(CurrentQuest.SuggestedPlayers);
            AddParagraph(Label(TEXT("QUEST_SUGGESTED_GROUP_NUM"), TEXT("Suggested Players [%d]"))
                .Replace(TEXT("%d"), *GroupSize), BodyText, 10);
        }
        const bool bChoices = !CurrentQuest.ChoiceRewards.IsEmpty();
        const auto Spell = WowQuestRewardUi::Spell(CurrentQuest.DisplaySpell, CurrentQuest.CastSpell);
        const auto* Player = ItemConnection.IsValid() ? ItemConnection->PacketHandler.EntityManager.GetLocalPlayer() : nullptr;
        const FString Title = WowQuestRewardUi::Title(CurrentQuest.TitleId, Player && Player->GetGenderId() == 1,
            ItemConnection.IsValid() ? ItemConnection->GetCharacterName() : FString());
        const uint32 Honor = CurrentQuest.HonorTenths / 10;
        const bool bHasSpell = !Spell.Name.IsEmpty() && !Spell.Icon.IsEmpty();
        const uint32 RewardXP = ItemConnection.IsValid()
            ? ItemConnection->PacketHandler.EntityManager.GetQuestDialogRewardXP(CurrentQuest) : CurrentQuest.RewardXP;
        const bool bReceives = CurrentQuest.RewardMoney || RewardXP || Honor || CurrentQuest.ArenaPoints ||
            CurrentQuest.Talents || !Title.IsEmpty() || !CurrentQuest.RewardItems.IsEmpty();
        if (bChoices || bHasSpell || bReceives)
            AddParagraph(Label(TEXT("QUEST_REWARDS"),TEXT("Rewards")),TitleText,bIsRewardDialog ? 10 : 15);
        if (bChoices)
        {
            const FString ChooseText = bIsRewardDialog ? Label(TEXT("REWARD_CHOOSE"),TEXT("Choose your reward:")) :
                Label(TEXT("REWARD_CHOICES"),TEXT("You will be able to choose one of these rewards:"));
            AddParagraph(ChooseText,BodyText,5);
            AddItemGrid(CurrentQuest.ChoiceRewards,EItemGroup::Choice,2,5);
        }
        if (bHasSpell)
        {
            const FString Heading = Spell.bTradeskill ? Label(TEXT("REWARD_TRADESKILL_SPELL"), TEXT("You will learn how to create:")) :
                Spell.bLearned ? Label(TEXT("REWARD_SPELL"), TEXT("You will learn:")) :
                                 Label(TEXT("REWARD_AURA"), TEXT("The following spell will be cast on you:"));
            AddParagraph(Heading, BodyText, 5);
            const auto Card = SNew(SConstraintCanvas);
            const auto Icon = RewardSpellIcon;
            Card->AddSlot().Alignment(FVector2D::ZeroVector).Offset(FMargin(0,0,39,39))
                [SNew(SImage).Tag(TEXT("QuestRewardSpellIcon")).Image_Lambda([Icon] { return FDeferredCleanupSlateBrush::TrySlateBrush(Icon); })];
            Card->AddSlot().Alignment(FVector2D::ZeroVector).Offset(FMargin(29,-12.5f,128,64))[SNew(SImage).Image(&ItemNameFrame)];
            Card->AddSlot().Alignment(FVector2D::ZeroVector).Offset(FMargin(46,1.5f,90,36))
                [SNew(SBox).VAlign(VAlign_Center)[WrappedText(Spell.Name, CaptionText, 90.f)]];
            const auto Button = SNew(SWowQuestLinkButton).Tag(TEXT("QuestRewardSpell")).IsFocusable(false).ButtonStyle(&ItemStyle).ContentPadding(0)[Card];
            const TWeakPtr<SButton> Weak = Button;
            Button->SetOnHovered(FSimpleDelegate::CreateLambda([this, Weak, Id=CurrentQuest.DisplaySpell]
            {
                if (const auto Widget = Weak.Pin(); Widget && ItemUI.IsValid()) WowQuestItemTooltip::ShowSpell(*ItemUI.Get(), Id, Widget->GetCachedGeometry());
            }));
            Button->SetOnUnhovered(FSimpleDelegate::CreateLambda([this] { if (ItemUI.IsValid()) WowQuestItemTooltip::Hide(*ItemUI.Get()); }));
            Button->SetOnClicked(FOnClicked::CreateSP(this, &SWowQuestDialog::OnRewardSpellClicked, CurrentQuest.DisplaySpell));
            ContentArea->AddSlot().HAlign(HAlign_Left).Padding(2,5,0,0)
                [SNew(SBox).WidthOverride(147).HeightOverride(41)[Button]];
        }
        if (bReceives)
        {
            const FString ReceiveText = bChoices || bHasSpell ? Label(TEXT("REWARD_ITEMS"),TEXT("You will also receive:")) :
                Label(TEXT("REWARD_ITEMS_ONLY"),TEXT("You will receive:"));
            // QuestInfo.lua anchors the receive line to the last left-hand card, or directly to the header.
            const float Left = bChoices ? 5.f : 8.f;
            // These two FontStrings are vertically centered beside a MoneyFrame
            // or a number. Align their ink without moving the coin and XP widgets.
            auto RewardLabel = [&](const FString& Text, float Width)
            {
                const auto Block = WrappedText(Text, BodyText, Width);
                if (bIsRewardDialog) Block->SetRenderTransform(FSlateRenderTransform(FVector2f(2.f,-3.f)));
                return Block;
            };
            const auto Receive = SNew(SHorizontalBox)
                +SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[RewardLabel(ReceiveText,250)];
            if (CurrentQuest.RewardMoney)
                Receive->AddSlot().AutoWidth().VAlign(VAlign_Center).Padding(15,0,0,0)[MoneyAmount(CurrentQuest.RewardMoney,false)];
            ContentArea->AddSlot().HAlign(HAlign_Left).Padding(Left,5,0,0)[Receive];
            auto AddRewardAmount = [&](uint32 Amount, const TCHAR* Key, const TCHAR* Fallback, const TCHAR* RewardTag)
            {
                if (!Amount) return;
                ContentArea->AddSlot().HAlign(HAlign_Left).Padding(Left,5,0,0)
                    [SNew(SBox).WidthOverride(280).HeightOverride(20)
                        [SNew(SHorizontalBox)
                            +SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
                                [RewardLabel(Label(Key,Fallback),180)]
                            +SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(15,0,0,0)
                                [SNew(STextBlock).Tag(FName(RewardTag)).TextStyle(&RewardNumber).Text(FText::AsNumber(Amount))]]];
            };
            AddRewardAmount(RewardXP, TEXT("EXPERIENCE_COLON"), TEXT("Experience:"), TEXT("QuestRewardXP"));
            AddRewardAmount(Honor, TEXT("BONUS_HONOR"), TEXT("Bonus honor:"), TEXT("QuestRewardHonor"));
            AddRewardAmount(CurrentQuest.ArenaPoints, TEXT("BONUS_ARENA_POINTS"), TEXT("Bonus arena points:"), TEXT("QuestRewardArenaPoints"));
            AddRewardAmount(CurrentQuest.Talents, TEXT("BONUS_TALENTS"), TEXT("Bonus talents:"), TEXT("QuestRewardTalents"));
            if (!Title.IsEmpty())
            {
                AddParagraph(Label(TEXT("REWARD_TITLE"), TEXT("You shall be granted the title:")), BodyText, 5);
                AddParagraph(Title, BodyText, 5);
            }
            AddItemGrid(CurrentQuest.RewardItems,EItemGroup::Fixed,Left-3,5);
        }
        ContentArea->AddSlot().Padding(0,10,0,0)[SNew(SSpacer).Size(FVector2D(5,5))];
    }

    if (bIsRewardDialog || bProgress)
    {
        const auto Action = bProgress ? FOnClicked::CreateSP(this,&SWowQuestDialog::OnContinueClicked) :
            FOnClicked::CreateSP(this,&SWowQuestDialog::OnCompleteClicked);
        const FString Text = bProgress ? Label(TEXT("CONTINUE"),TEXT("Continue")) : Label(TEXT("COMPLETE_QUEST"),TEXT("Complete Quest"));
        ButtonArea->AddSlot().AutoWidth().VAlign(VAlign_Bottom)
            [PanelButton(Text,Action,120,false, TAttribute<bool>::CreateLambda([this,bProgress]
            {
                return !bProgress || CanContinueQuest();
            }))];
        ButtonArea->AddSlot().FillWidth(1)[SNew(SSpacer)];
        ButtonArea->AddSlot().AutoWidth().VAlign(VAlign_Top)
            [PanelButton(Label(TEXT("CANCEL"),TEXT("Cancel")),FOnClicked::CreateSP(this,&SWowQuestDialog::OnDeclineClicked))];
    }
    else
    {
        if (OfferFooterStart != INDEX_NONE) UpdateOfferFooter(0.f);
        ButtonArea->AddSlot().AutoWidth()
            [PanelButton(TEXT("Accept"), FOnClicked::CreateSP(this, &SWowQuestDialog::OnAcceptClicked), 77, false,
                TAttribute<bool>::CreateLambda([this] { return !OfferGradient.IsValid(); }))];
        ButtonArea->AddSlot().FillWidth(1)[SNew(SSpacer)];
        if (!CurrentQuest.bAutoAccepted)
            ButtonArea->AddSlot().AutoWidth()[PanelButton(TEXT("Decline"),FOnClicked::CreateSP(this,&SWowQuestDialog::DeclineCurrentQuest))];
    }
}

FReply SWowQuestDialog::OnAcceptClicked()
{
    if (!CanSubmitQuestDecision() || bIsRewardDialog || CurrentQuest.RequestedItems.IsSet() || OfferGradient.IsValid())
        return FReply::Handled();
    if (CurrentQuest.bAutoAccepted)
    {
        bQuestDecisionSubmitted = true;
        if (CurrentQuest.DividerGuid) OnQuestDecline.ExecuteIfBound();
        CloseDialog();
    }
    else if (bPvPQuestNeedsConfirmation)
    {
        ShowQuestConfirmation(EQuestConfirmationAction::Accept);
    }
    else SubmitQuestDecision(EQuestConfirmationAction::Accept);
    return FReply::Handled();
}

FReply SWowQuestDialog::OnContinueClicked()
{
    if (OnQuestContinue.IsBound() && CanContinueQuest() &&
        WowQuestDialogActions::TryBeginProgressRequest(FPlatformTime::Seconds(), QuestProgressRetryAt))
        OnQuestContinue.ExecuteIfBound(CurrentQuest.QuestGiverGuid, CurrentQuest.QuestId);
    return FReply::Handled();
}

FReply SWowQuestDialog::OnDeclineClicked()
{
    if (!GetVisibility().IsVisible() || bQuestDecisionSubmitted) return FReply::Handled();
    bQuestDecisionSubmitted = true;
    if (OnQuestDecline.IsBound())
    {
        OnQuestDecline.Execute();
    }
    CloseDialog();
    return FReply::Handled();
}

FReply SWowQuestDialog::OnCompleteClicked()
{
    if (!CanSubmitQuestDecision() || !bIsRewardDialog) return FReply::Handled();
    if (!CurrentQuest.ChoiceRewards.IsEmpty() && !CurrentQuest.ChoiceRewards.IsValidIndex(SelectedRewardChoice))
    {
        WowQuestDialogActions::ReportError(ItemUI.IsValid() ? ItemUI->GetEventSystem() : nullptr, TEXT("ERR_QUEST_MUST_CHOOSE"));
        return FReply::Handled();
    }
    if (CurrentQuest.RequiredMoney)
    {
        ShowQuestConfirmation(EQuestConfirmationAction::Complete);
        return FReply::Handled();
    }
    SubmitQuestDecision(EQuestConfirmationAction::Complete);
    return FReply::Handled();
}

void SWowQuestDialog::ShowQuestConfirmation(EQuestConfirmationAction Action)
{
    const bool bPaid = Action == EQuestConfirmationAction::Complete;
    const FString Text = bPaid
        ? Label(TEXT("CONFIRM_COMPLETE_EXPENSIVE_QUEST"),
            TEXT("Completing this quest requires the following amount of gold. Are you sure you want to complete this quest?"))
        : Label(TEXT("CONFIRM_ACCEPT_PVP_QUEST"),
            TEXT("Accepting this quest will flag you for PvP as long as the quest is in your log.  Do you wish to accept?"));
    const FString AcceptLabel = bPaid ? Label(TEXT("COMPLETE_QUEST"), TEXT("Complete Quest")) : Label(TEXT("ACCEPT"), TEXT("Accept"));
    const uint64 Target = ItemConnection.IsValid() ? uint64(ItemConnection->GetTargetGuid()) : 0;
    ShowConfirmation(Text, bPaid ? CurrentQuest.RequiredMoney : 0, AcceptLabel,
        FSimpleDelegate::CreateSP(this, &SWowQuestDialog::SubmitConfirmedQuest, Action, Target), true);
}

void SWowQuestDialog::SubmitConfirmedQuest(EQuestConfirmationAction Action, uint64 InitialTarget)
{
    const auto* Connection = ItemConnection.Get();
    if (!CanSubmitQuestDecision() || (Connection && uint64(Connection->GetTargetGuid()) != InitialTarget))
    {
        CloseDialog();
        return;
    }
    SubmitQuestDecision(Action);
}

void SWowQuestDialog::SubmitQuestDecision(EQuestConfirmationAction Action)
{
    const uint64 Giver = CurrentQuest.QuestGiverGuid;
    const uint32 Quest = CurrentQuest.QuestId;
    const int32 Reward = SelectedRewardChoice;
    if (Action == EQuestConfirmationAction::Complete && CurrentQuest.RequiredMoney)
    {
        const auto* Connection = ItemConnection.Get();
        const auto* Player = Connection ? Connection->PacketHandler.EntityManager.GetLocalPlayer() : nullptr;
        if (Connection && (!Player || Player->GetCoinage() < CurrentQuest.RequiredMoney))
        {
            WowQuestDialogActions::ReportError(ItemUI.IsValid() ? ItemUI->GetEventSystem() : nullptr,
                TEXT("ERR_QUEST_FAILED_NOT_ENOUGH_MONEY"));
            return;
        }
    }
    bQuestDecisionSubmitted = true;
    CloseDialog();
    if (Action == EQuestConfirmationAction::Complete)
        OnQuestComplete.ExecuteIfBound(Giver, Quest, Reward);
    else
        OnQuestAccept.ExecuteIfBound(Giver, Quest);
}

FReply SWowQuestDialog::OnRewardItemClicked(EItemGroup Group, int32 Index, uint32 ItemId)
{
    if (IsConfirming()) return FReply::Handled();
    const auto* Items = Group == EItemGroup::Required ?
        (CurrentQuest.RequestedItems.IsSet() ? &CurrentQuest.RequestedItems->Items : nullptr) :
        (Group == EItemGroup::Choice ? &CurrentQuest.ChoiceRewards : &CurrentQuest.RewardItems);
    if (!Items || !Items->IsValidIndex(Index) || (*Items)[Index].ItemId != ItemId) return FReply::Handled();

    const char* ItemType = Group == EItemGroup::Required ? "required" : Group == EItemGroup::Choice ? "choice" : "reward";
    auto* VM = ItemUI.IsValid() ? ItemUI->GetLuaVM() : nullptr;
    const bool bModified = VM && WowLuaApi::HandleQuestDialogModifiedClick(VM->GetState(), ItemType, Index + 1, ItemId);
    if (!bModified && Group == EItemGroup::Choice && bIsRewardDialog) SelectedRewardChoice = Index;
    return FReply::Handled();
}

FReply SWowQuestDialog::OnRewardSpellClicked(uint32 SpellId)
{
    if (!IsConfirming() && CurrentQuest.DisplaySpell == SpellId)
        if (auto* VM = ItemUI.IsValid() ? ItemUI->GetLuaVM() : nullptr)
            WowLuaApi::HandleQuestDialogModifiedClick(VM->GetState(), nullptr, 0, SpellId);
    return FReply::Handled();
}
