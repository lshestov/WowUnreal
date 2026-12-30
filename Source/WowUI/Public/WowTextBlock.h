#pragma once
#include "CoreMinimal.h"
#include "Components/TextBlock.h"
#include "WowTextBlock.generated.h"

class FWowFrameManager;
class SWowLabelHost;
class SRichTextBlock;
class UTexture2D;
struct FWowRichLabelState;
struct FWowInlineIcon
{
    FString Path;
    float Height=0,Width=0,OffsetX=0,OffsetY=0;
    FVector4f Crop=FVector4f(0,0,1,1);
};
struct FWowLabelMarkup
{
    struct FLink { FString Data,Text; };
    FString Plain,Rich;
    TArray<FWowInlineIcon> Icons;
    TArray<FLink> Links;
    bool Formatted=false;
};
struct FWowHyperlinkRect { FWowLabelMarkup::FLink Link; FVector4 Rect; };

/** Keeps the native TextBlock API while laying out WoW color/image runs. */
UCLASS()
class WOWUI_API UWowTextBlock : public UTextBlock
{
    GENERATED_BODY()
public:
    void InitializeLabel(FWowFrameManager* Frames,float Scale);
    virtual void SetText(FText InText) override;
    void RefreshRichStyle(float Scale=0);
    TOptional<FVector2D> UpdateFontLayout(float OwnerScale, FVector2D Bounds);
    TOptional<FVector2D> GetStringExtent() const { return StringExtent; }
    FVector2D MeasureRenderedText(float LayoutScale);
    float GetMinimumLineHeight() const;
    void EnableUnitNameEllipsis() { bUnitNameEllipsis = true; }
    void SetUnitNameDisplayWidth(float Width);
    TOptional<float> MeasureFullUnitNameWidth() const;
    void SetVerticalJustification(const FString& Value);
    const FString& GetVerticalJustification() const { return VerticalJustification; }
    ETextJustify::Type GetHorizontalJustification() const { return Justification; }
    void SetWordWrapping(bool Value) { WordWrapping=Value; }
    bool CanWordWrap() const { return WordWrapping; }
    void SetNonSpaceWrapping(bool Value);
    void SetContinuationIndent(float Value);
    bool CanNonSpaceWrap() const { return NonSpaceWrapping; }
    void SetPixelSpacing(float Value);
    float GetPixelSpacing() const { return PixelSpacing; }
    static FWowLabelMarkup ParseMarkup(const FString& Text, int32 GradientStart = INDEX_NONE, int32 GradientLength = 0);
    bool SetAlphaGradient(int32 Start, int32 Length);
    static void SetWowTextColor(UTextBlock& Widget, const FLinearColor& Color);
    static FLinearColor GetWowTextColor(const UTextBlock& Widget);
    const FWowLabelMarkup& Markup() const { return Parsed; }
    bool HasSourceText(const FString& Value) const
    {
        return HasOriginal && OriginalText.Equals(Value, ESearchCase::CaseSensitive);
    }
    bool HasDisplayContent() const { return !GetText().IsEmpty() || !Parsed.Icons.IsEmpty(); }
    TArray<FWowHyperlinkRect> HyperlinkRects() const;
    TOptional<FWowLabelMarkup::FLink> HyperlinkAt(FVector2D Local) const;
    virtual void SynchronizeProperties() override;
    virtual void ReleaseSlateResources(bool ReleaseChildren) override;
protected:
    virtual TSharedRef<SWidget> RebuildWidget() override;
    virtual void OnWrapTextAtChanged(float Value) override;
    virtual void OnAutoWrapTextChanged(bool Value) override;
    virtual void OnJustificationChanged(ETextJustify::Type Value) override;
    virtual void OnLineHeightPercentageChanged(float Value) override;
    virtual void OnShapedTextOptionsChanged(FShapedTextOptions Value) override;
private:
    FWowFrameManager* Frames=nullptr;
    float UnitScale=1;
    ETextJustify::Type LabelJustification=ETextJustify::Left;
    FWowLabelMarkup Parsed;
    FString OriginalText;
    FLinearColor WowTextColor = FLinearColor::White;
    bool HasOriginal=false;
    FString VerticalJustification=TEXT("MIDDLE");
    bool WordWrapping=true,NonSpaceWrapping=false;
    float PixelSpacing=0;
    float ContinuationIndent=0;
    float UnitNameDisplayWidth = 0;
    bool bUnitNameEllipsis = false;
    UPROPERTY(Transient) TArray<TObjectPtr<UTexture2D>> IconTextures;
    TSharedPtr<FWowRichLabelState> RichState;
    TOptional<FVector2D> StringExtent;
    TOptional<FString> GradientLayoutText;
    FIntPoint AlphaGradient = FIntPoint(INDEX_NONE, 0);
    TSharedPtr<SWowLabelHost> Host;
    TSharedPtr<SWidget> PlainWidget;
    TSharedPtr<SRichTextBlock> RichWidget;
    void RebuildContent();
    FString GradientMarkup() const;
    void UpdateGradientMarkup();
    void UpdateUnitNameDisplayText();
};
