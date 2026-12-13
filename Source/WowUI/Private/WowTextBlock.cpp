#include "WowTextBlock.h"
#include "WowFrameManager.h"
#include "Application/SlateApplicationBase.h"
#include "Engine/Texture2D.h"
#include "Fonts/FontMeasure.h"
#include "Framework/Text/ITextDecorator.h"
#include "Framework/Text/SlateImageRun.h"
#include "Framework/Text/SlateTextRun.h"
#include "Framework/Text/SlateTextLayout.h"
#include "Framework/Text/SlateWidgetRun.h"
#include "Framework/Text/TextLayout.h"
#include "Framework/Text/ILayoutBlock.h"
#include "Internationalization/BreakIterator.h"
#include "Rendering/SlateRenderer.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Text/SRichTextBlock.h"
#include "Widgets/Text/STextBlock.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Styling/CoreStyle.h"
#endif

namespace
{
FString EscapeLabel(FString Text)
{
    return Text.Replace(TEXT("&"),TEXT("&amp;")).Replace(TEXT("<"),TEXT("&lt;")).Replace(TEXT(">"),TEXT("&gt;"));
}

FLinearColor ToSlateTextColor(const FLinearColor& Color)
{
    FLinearColor Linear = FLinearColor::FromSRGBColor(Color.ToFColor(false));
    Linear.A = Color.A;
    return Linear;
}
}

void UWowTextBlock::SetWowTextColor(UTextBlock& Widget, const FLinearColor& Color)
{
    // FrameXML and Lua use display RGB. Keep their numbers for GetTextColor
    // and only convert to linear when handing a color to Slate.
    if (auto* Label = Cast<UWowTextBlock>(&Widget)) Label->WowTextColor = Color;
    Widget.SetColorAndOpacity(ToSlateTextColor(Color));
}

FLinearColor UWowTextBlock::GetWowTextColor(const UTextBlock& Widget)
{
    if (const auto* Label = Cast<UWowTextBlock>(&Widget)) return Label->WowTextColor;
    const FLinearColor Linear = Widget.GetColorAndOpacity().GetSpecifiedColor();
    FLinearColor Color = Linear.ToFColorSRGB().ReinterpretAsLinear();
    Color.A = Linear.A;
    return Color;
}
FWowLabelMarkup UWowTextBlock::ParseMarkup(const FString& Text)
{
    FWowLabelMarkup Result; FString Pending,Color; int32 Link=-1;
    auto Flush=[&]()
    {
        Result.Plain+=Pending;
        if(Color.IsEmpty() && Link<0) Result.Rich+=EscapeLabel(Pending);
        else if(!Pending.IsEmpty())
        {
            // Slate's rich-text parser treats runs as single-line spans. Split
            // a WoW colour/link that crosses paragraphs into per-line runs.
            TArray<FString> Lines; Pending.ParseIntoArray(Lines,TEXT("\n"),false);
            for(int32 I=0;I<Lines.Num();++I)
            {
                if(I) Result.Rich.AppendChar('\n');
                if(!Lines[I].IsEmpty()) Result.Rich+=FString::Printf(TEXT("<wowtext c=\"%s\" l=\"%d\">%s</>"),*Color,Link,*EscapeLabel(Lines[I]));
            }
        }
        Pending.Empty();
    };
    for(int32 I=0;I<Text.Len();++I)
    {
        if(Text[I]!='|' || I+1>=Text.Len()) { Pending.AppendChar(Text[I]); continue; }
        const TCHAR Code=Text[I+1];
        if(Code=='|') { Pending.AppendChar('|'); ++I; continue; }
        if(Code=='n') { Pending.AppendChar('\n'); ++I; continue; }
        if(Code=='4')
        {
            const int32 End=Text.Find(TEXT(";"),ESearchCase::CaseSensitive,ESearchDir::FromStart,I+2);
            if(End>=0)
            {
                TArray<FString> Forms; Text.Mid(I+2,End-I-2).ParseIntoArray(Forms,TEXT(":"),false);
                if(Forms.Num()==2 || Forms.Num()==3)
                {
                    // WoW grammar selects a form using the last visible number.
                    const FString Before=Result.Plain+Pending; int32 Last=Before.Len()-1;
                    while(Last>=0 && !FChar::IsDigit(Before[Last])) --Last;
                    int32 First=Last; while(First>=0 && (FChar::IsDigit(Before[First]) || Before[First]=='.')) --First;
                    const double Number=Last>=0?FCString::Atod(*Before.Mid(First+1,Last-First)):0;
                    int32 Form=Number==1?0:1;
                    if(Forms.Num()==3)
                    {
                        const int64 Whole=int64(FMath::Clamp(FMath::IsFinite(Number)?Number:0.,0.,double(MAX_int32))); const int32 Tens=int32(Whole%100),Ones=int32(Whole%10);
                        Form=Number!=double(Whole)?2:Ones==1 && Tens!=11?0:Ones>=2 && Ones<=4 && (Tens<12 || Tens>14)?1:2;
                    }
                    Pending+=Forms[Form]; I=End; continue;
                }
            }
        }
        if(Code=='c' && I+9<Text.Len())
        {
            const FString Hex=Text.Mid(I+2,8);
            bool Valid=true; for(TCHAR C:Hex) Valid&=FChar::IsHexDigit(C);
            if(Valid) { Flush(); Color=Hex; I+=9; Result.Formatted=true; continue; }
        }
        if(Code=='r') { Flush(); Color.Empty(); ++I; Result.Formatted=true; continue; }
        if(Code=='H')
        {
            const int32 End=Text.Find(TEXT("|h"),ESearchCase::CaseSensitive,ESearchDir::FromStart,I+2);
            const int32 Close=End>=0?Text.Find(TEXT("|h"),ESearchCase::CaseSensitive,ESearchDir::FromStart,End+2):-1;
            if(End>I+2 && End-I<=2048 && Close>=0 && Result.Links.Num()<128)
            {
                Flush(); FWowLabelMarkup::FLink Value; Value.Data=Text.Mid(I+2,End-I-2); Value.Text=Text.Mid(I,Close+2-I);
                if(!Color.IsEmpty()) Value.Text=TEXT("|c")+Color+Value.Text+TEXT("|r");
                Link=Result.Links.Add(MoveTemp(Value)); Result.Formatted=true; I=End+1; continue;
            }
        }
        if(Code=='h') {Flush(); Link=-1; ++I; continue;}
        if(Code=='T')
        {
            const int32 End=Text.Find(TEXT("|t"),ESearchCase::CaseSensitive,ESearchDir::FromStart,I+2);
            if(End>=0)
            {
                Flush(); TArray<FString> Parts; Text.Mid(I+2,End-I-2).ParseIntoArray(Parts,TEXT(":"),false);
                if(Parts.Num() && !Parts[0].IsEmpty() && Result.Icons.Num()<64)
                {
                    FWowInlineIcon Icon; Icon.Path=Parts[0];
                    auto Number=[&](int32 N) { const float V=Parts.IsValidIndex(N)?FCString::Atof(*Parts[N]):0; return FMath::IsFinite(V)?V:0.f; };
                    Icon.Height=Number(1); Icon.Width=Number(2); Icon.OffsetX=Number(3); Icon.OffsetY=Number(4);
                    const float W=Number(5),H=Number(6);
                    if(W>0 && H>0 && Parts.Num()>=11) Icon.Crop=FVector4f(Number(7)/W,Number(9)/H,Number(8)/W,Number(10)/H);
                    Result.Rich+=FString::Printf(TEXT("<wowimage i=\"%d\" l=\"%d\"/>"),Result.Icons.Num(),Link); Result.Icons.Add(Icon);
                }
                Result.Formatted=true; I=End+1; continue;
            }
        }
        Pending.AppendChar(Text[I]);
    }
    Flush(); return Result;
}

namespace
{
class FWowIndentedTextLayout : public FSlateTextLayout
{
public:
    FWowIndentedTextLayout(SWidget* Owner,const FTextBlockStyle& Style,float InIndent)
        : FSlateTextLayout(Owner,Style),LayoutOwner(Owner),Indent(InIndent)
    {
    }

    void SetIndent(float Value)
    {
        if(Indent==Value) return;
        Indent=Value;
        DirtyLayout();
    }

    void UpdateIfNeeded() override
    {
        const bool Reflow=(DirtyFlags & ETextLayoutDirtyState::Layout)!=0;
        FSlateTextLayout::UpdateIfNeeded();
        if(!Reflow) return;
        Continuation.Reset();
        if(Indent<=0 || WrappingWidth<=0 || LineViews.Num()<2) return;

        // Wrap the first line across the full row. Reflow the remainder through
        // Slate with the continuation inset, preserving styled and linked runs.
        const FLineView& First=LineViews[0];
        const int32 FirstModel=First.ModelIndex;
        const int32 FirstEnd=First.Range.EndIndex;
        const double Top=First.Offset.Y+First.Size.Y;
        TArray<FNewLineData> Tail;
        TArray<FIntPoint> TailSources;
        for(int32 Index=FirstModel;Index<LineModels.Num();++Index)
        {
            const FLineModel& Line=LineModels[Index];
            int32 Start=0;
            if(Index==FirstModel)
            {
                Start=FirstEnd;
                while(Start<Line.Text->Len() && FChar::IsWhitespace((*Line.Text)[Start])) ++Start;
                if(Start>=Line.Text->Len()) continue;
            }
            const auto Text=MakeShared<FString>(Line.Text->Mid(Start));
            TArray<TSharedRef<IRun>> Runs;
            for(const FRunModel& Model:Line.Runs)
            {
                const FTextRange Range=Model.GetTextRange();
                if(Range.EndIndex<=Start) continue;
                auto Run=Model.GetRun()->Clone();
                Run->Move(Text,FTextRange(FMath::Max(Start,Range.BeginIndex)-Start,Range.EndIndex-Start));
                Runs.Add(MoveTemp(Run));
            }
            if(Runs.IsEmpty()) Runs.Add(CreateDefaultTextRun(Text,FTextRange(0,0)));
            Tail.Emplace(Text,MoveTemp(Runs));
            TailSources.Emplace(Index,Start);
        }
        if(Tail.IsEmpty()) return;

        Continuation=MakeShared<FWowIndentedTextLayout>(LayoutOwner,DefaultTextStyle,0);
        Continuation->SetScale(Scale);
        Continuation->SetWrappingWidth(FMath::Max(1.f,WrappingWidth-Indent));
        Continuation->SetWrappingPolicy(WrappingPolicy);
        Continuation->SetTextShapingMethod(TextShapingMethod);
        Continuation->SetTextFlowDirection(TextFlowDirection);
        Continuation->SetLineHeightPercentage(LineHeightPercentage);
        Continuation->SetApplyLineHeightToBottomLine(ApplyLineHeightToBottomLine);
        Continuation->SetJustification(Justification);
        Continuation->AddLines(Tail);
        Continuation->UpdateIfNeeded();

        const double X=Justification==ETextJustify::Left?Indent*Scale:0;
        const FVector2D Offset(X,Top);
        LineViews.SetNum(1);
        for(FLineView Line:Continuation->GetLineViews())
        {
            const FIntPoint Source = TailSources[Line.ModelIndex];
            const FLineModel& SourceLine = LineModels[Source.X];
            Line.ModelIndex = Source.X;
            Line.Range.BeginIndex += Source.Y;
            Line.Range.EndIndex += Source.Y;
            Line.Offset += Offset;

            for (auto& Block : Line.Blocks)
            {
                const FVector2D Position = Block->GetLocationOffset() + Offset;
                if (Source.Y != 0)
                {
                    // Slate shapes the full line during paint and then extracts
                    // the block. Both ranges must index the same backing text.
                    auto Run = Block->GetRun()->Clone();
                    const FTextRange RunRange = Run->GetTextRange();
                    Run->Move(SourceLine.Text, FTextRange(RunRange.BeginIndex + Source.Y, RunRange.EndIndex + Source.Y));
                    const FTextRange BlockRange = Block->GetTextRange();
                    FLayoutBlockTextContext Context = Block->GetTextContext();
                    Context.ShapedTextCache = SourceLine.ShapedTextCache;
                    Block = Run->CreateBlock(BlockRange.BeginIndex + Source.Y, BlockRange.EndIndex + Source.Y,
                        Block->GetSize(), Context, Block->GetRenderer());
                }
                Block->SetLocationOffset(Position);
            }
            LineViews.Add(MoveTemp(Line));
        }
        TextLayoutSize.DrawWidth=FMath::Max(float(LineViews[0].Size.X),float(X+Continuation->TextLayoutSize.DrawWidth));
        TextLayoutSize.WrappedWidth=FMath::Max(float(LineViews[0].Size.X),float(X+Continuation->TextLayoutSize.WrappedWidth));
        TextLayoutSize.Height=Top+Continuation->TextLayoutSize.Height;
        OverHeight=Continuation->OverHeight;
        AggregateChildren();
    }

private:
    SWidget* const LayoutOwner;
    float Indent=0;
    TSharedPtr<FWowIndentedTextLayout> Continuation;
};
}

struct FWowRichLabelState
{
    TWeakPtr<FTextLayout> Layout;
    TWeakPtr<FWowIndentedTextLayout> IndentedLayout;
    FTextBlockStyle Style;
    float Scale=0;
    float Wrap=-1;
    bool AutoWrap=false;
    ETextOverflowPolicy Overflow=ETextOverflowPolicy::Clip;
    ETextJustify::Type Justification=ETextJustify::Left;
    TArray<FSlateBrush> Brushes;
    TArray<int16> Baselines;
    TArray<float> Offsets;
};
class FWowLabelDecorator : public ITextDecorator
{
    TSharedRef<FWowRichLabelState> State;
public:
    explicit FWowLabelDecorator(TSharedRef<FWowRichLabelState> In):State(In) {}
    virtual bool Supports(const FTextRunParseResults& Run,const FString&) const override { return Run.Name==TEXT("wowimage") || Run.Name==TEXT("wowtext"); }
    virtual TSharedRef<ISlateRun> Create(const TSharedRef<FTextLayout>& Layout,const FTextRunParseResults& Run,const FString& Original,const TSharedRef<FString>& Model,const ISlateStyle*) override
    {
        auto Meta=[&](const TCHAR* Key) { const auto* Range=Run.MetaData.Find(Key); return Range?Original.Mid(Range->BeginIndex,Range->Len()):FString(); };
        const int32 Begin=Model->Len(); FRunInfo Info(Run.Name);
        State->Layout=Layout;
        const FString Link=Meta(TEXT("l")); if(!Link.IsEmpty() && FCString::Atoi(*Link)>=0) Info.MetaData.Add(TEXT("wowLink"),Link);
        if(Run.Name==TEXT("wowimage"))
        {
            const int32 Index=FCString::Atoi(*Meta(TEXT("i"))); Model->AppendChar(TCHAR(0x200B));
            if(State->Brushes.IsValidIndex(Index))
            {
                if(State->Offsets[Index]!=0)
                {
                    const auto Image=SNew(SImage).Image(&State->Brushes[Index]).RenderTransform(FSlateRenderTransform(FVector2D(State->Offsets[Index],0)));
                    return FSlateWidgetRun::Create(Layout,Info,Model,FSlateWidgetRun::FWidgetRunInfo(Image,TAttribute<int16>(State->Baselines[Index]),FVector2D(State->Brushes[Index].ImageSize)),FTextRange(Begin,Model->Len()));
                }
                return FSlateImageRun::Create(Info,Model,&State->Brushes[Index],TAttribute<int16>(State->Baselines[Index]),FTextRange(Begin,Model->Len()));
            }
        }
        else Model->Append(Original.Mid(Run.ContentRange.BeginIndex,Run.ContentRange.Len()));
        FTextBlockStyle Style=State->Style;
        const FString Hex=Meta(TEXT("c"));
        if(Hex.Len()==8)
        {
            const uint32 Value=FCString::Strtoui64(*Hex,nullptr,16);
            Style.SetColorAndOpacity(FLinearColor::FromSRGBColor(FColor((Value>>16)&255,(Value>>8)&255,Value&255,Value>>24)));
        }
        return FSlateTextRun::Create(Info,Model,Style,FTextRange(Begin,Model->Len()));
    }
};

void UWowTextBlock::InitializeLabel(FWowFrameManager* InFrames,float Scale) { Frames=InFrames; UnitScale=Scale; }
TArray<FWowHyperlinkRect> UWowTextBlock::HyperlinkRects() const
{
    TArray<FWowHyperlinkRect> Result; const auto Layout=RichState.IsValid()?RichState->Layout.Pin():nullptr; if(!Layout) return Result;
    const float Scale=FMath::Max(.001f,Layout->GetScale());
    for(const auto& Line:Layout->GetLineViews()) for(const auto& Block:Line.Blocks)
    {
        const auto* Index=Block->GetRun()->GetRunInfo().MetaData.Find(TEXT("wowLink")); if(!Index) continue;
        const int32 Id=FCString::Atoi(**Index); if(!Parsed.Links.IsValidIndex(Id)) continue;
        const auto Position=Block->GetLocationOffset()/Scale,Size=Block->GetSize()/Scale;
        if(Size.X>0 && Size.Y>0) Result.Add({Parsed.Links[Id],FVector4(Position.X,Position.Y,Size.X,Size.Y)});
    }
    return Result;
}
TOptional<FWowLabelMarkup::FLink> UWowTextBlock::HyperlinkAt(FVector2D Local) const
{
    for(const auto& Hit:HyperlinkRects()) if(Local.X>=Hit.Rect.X && Local.X<Hit.Rect.X+Hit.Rect.Z && Local.Y>=Hit.Rect.Y && Local.Y<Hit.Rect.Y+Hit.Rect.W) return Hit.Link;
    return {};
}
void UWowTextBlock::SetText(FText InText)
{
    const FString Raw=InText.ToString(); if(HasOriginal && Raw==OriginalText) return;
    HasOriginal=true; OriginalText=Raw; Parsed=ParseMarkup(Raw);
    Super::SetText(FText::FromString(Parsed.Plain)); IconTextures.Reset();
    for(const auto& Icon:Parsed.Icons) IconTextures.Add(Frames?Frames->LoadUITexture(Icon.Path):nullptr);
    RebuildContent();
}
void UWowTextBlock::RebuildContent()
{
    if(!Host.IsValid()) return;
    if(!Parsed.Formatted && ContinuationIndent==0)
    {
        RichWidget.Reset();
        RichState.Reset();
        Host->SetContent(PlainWidget.ToSharedRef());
        UpdateUnitNameDisplayText();
        return;
    }
    RichState=MakeShared<FWowRichLabelState>();
    TArray<TSharedRef<ITextDecorator>> Decorators; Decorators.Add(MakeShared<FWowLabelDecorator>(RichState.ToSharedRef()));
    RichWidget=SNew(SRichTextBlock).Text(FText::FromString(Parsed.Rich)).Decorators(Decorators).Clipping(EWidgetClipping::Inherit)
        .CreateSlateTextLayout(FCreateSlateTextLayout::CreateLambda(
            [State=RichState,Indent=ContinuationIndent](SWidget* Owner,const FTextBlockStyle& Style)->TSharedRef<FSlateTextLayout>
            {
                const auto Layout=MakeShared<FWowIndentedTextLayout>(Owner,Style,Indent);
                State->Layout=Layout;
                State->IndentedLayout=Layout;
                return Layout;
            }));
    RefreshRichStyle(); Host->SetContent(RichWidget.ToSharedRef()); SetNonSpaceWrapping(NonSpaceWrapping); SetPixelSpacing(PixelSpacing);
}
void UWowTextBlock::RefreshRichStyle(float Scale)
{
    if(Scale>0) UnitScale=Scale;
    if(!RichWidget.IsValid() || !RichState.IsValid()) return;
    FTextBlockStyle Style; Style.SetFont(GetFont()); Style.SetColorAndOpacity(GetColorAndOpacity());
    Style.SetShadowColorAndOpacity(GetShadowColorAndOpacity()); Style.SetShadowOffset(GetShadowOffset());
    const bool Changed=!Style.IsIdenticalTo(RichState->Style) || RichState->Scale!=UnitScale || RichState->Brushes.Num()!=Parsed.Icons.Num();
    if(Changed)
    {
        RichState->Style=Style; RichState->Scale=UnitScale; RichState->Brushes.Reset(); RichState->Baselines.Reset(); RichState->Offsets.Reset();
        for(int32 I=0;I<Parsed.Icons.Num();++I)
        {
            const auto& Icon=Parsed.Icons[I]; const float H=Icon.Height>0?Icon.Height*UnitScale:GetFont().Size*4.f/3;
            const float W=Icon.Width>0?Icon.Width*UnitScale:H;
            FSlateBrush Brush; Brush.SetResourceObject(IconTextures.IsValidIndex(I)?IconTextures[I]:nullptr); Brush.ImageSize=FVector2D(W,H);
            Brush.SetUVRegion(FBox2f(FVector2f(Icon.Crop.X,Icon.Crop.Y),FVector2f(Icon.Crop.Z,Icon.Crop.W)));
            if(!Brush.GetResourceObject()) Brush.DrawAs=ESlateBrushDrawType::NoDrawType;
            RichState->Brushes.Add(Brush); RichState->Baselines.Add(FMath::RoundToInt(-GetFont().Size*.2f+Icon.OffsetY*UnitScale));
            RichState->Offsets.Add(Icon.OffsetX*UnitScale);
        }
        RichWidget->SetTextStyle(Style); RichWidget->Refresh();
    }
    if(RichState->Wrap!=GetWrapTextAt()) { RichState->Wrap=GetWrapTextAt(); RichWidget->SetWrapTextAt(RichState->Wrap); }
    if(RichState->AutoWrap!=GetAutoWrapText()) { RichState->AutoWrap=GetAutoWrapText(); RichWidget->SetAutoWrapText(RichState->AutoWrap); }
    if(RichState->Overflow!=GetTextOverflowPolicy()) { RichState->Overflow=GetTextOverflowPolicy(); RichWidget->SetOverflowPolicy(RichState->Overflow); }
    if(RichState->Justification!=LabelJustification) { RichState->Justification=LabelJustification; RichWidget->SetJustification(LabelJustification); }
}
FVector2D UWowTextBlock::MeasureRenderedText(float LayoutScale)
{
    TakeWidget();
    TSharedPtr<SWidget> ContentWidget=RichWidget.IsValid()?StaticCastSharedPtr<SWidget>(RichWidget):PlainWidget;
    if(!ContentWidget) return FVector2D::ZeroVector;
    // A font's hinted advances and wrapping depend on the viewport DPI. The
    // SBox can still cache the unwrapped size when a tooltip changes in one frame.
    ContentWidget->Invalidate(EInvalidateWidgetReason::Layout | EInvalidateWidgetReason::Prepass);
    ContentWidget->SlatePrepass(LayoutScale);
    return ContentWidget->GetDesiredSize();
}
float UWowTextBlock::GetMinimumLineHeight() const
{
    const auto* Renderer = FSlateApplicationBase::IsInitialized() ? FSlateApplicationBase::Get().GetRenderer() : nullptr;
    if (!Renderer) return 0;
    const auto Measure = Renderer->GetFontMeasureService();
    return Measure->GetMaxCharacterHeight(GetFont()) + FMath::Abs(GetShadowOffset().Y);
}
void UWowTextBlock::SetUnitNameDisplayWidth(float Width)
{
    if (!bUnitNameEllipsis) return;
    UnitNameDisplayWidth = Width;
    UpdateUnitNameDisplayText();
}

TOptional<float> UWowTextBlock::MeasureFullUnitNameWidth() const
{
    if (!bUnitNameEllipsis || Parsed.Formatted || !FSlateApplicationBase::IsInitialized()) return {};
    const auto* Renderer = FSlateApplicationBase::Get().GetRenderer();
    if (!Renderer) return {};
    const auto Measure = Renderer->GetFontMeasureService();
    return float(Measure->Measure(FStringView(Parsed.Plain), GetFont()).X + FMath::Abs(GetShadowOffset().X));
}

void UWowTextBlock::UpdateUnitNameDisplayText()
{
    if (!bUnitNameEllipsis || !MyTextBlock.IsValid() || Parsed.Formatted) return;
    FString Display = Parsed.Plain;
    const auto FullWidth = MeasureFullUnitNameWidth();
    if (UnitNameDisplayWidth > 0 && FullWidth.IsSet() && FullWidth.GetValue() > UnitNameDisplayWidth)
    {
        // Wrath fits a prefix and a trailing ellipsis before applying center alignment.
        const auto Measure = FSlateApplicationBase::Get().GetRenderer()->GetFontMeasureService();
        const float Available = UnitNameDisplayWidth - float(FMath::Abs(GetShadowOffset().X));
        if (Measure->Measure(FStringView(TEXT("...")), GetFont()).X > Available)
        {
            Display.Reset();
        }
        else
        {
            auto Characters = FBreakIterator::CreateCharacterBoundaryIterator();
            Characters->SetStringRef(Parsed.Plain);
            Characters->ResetToEnd();
            for (int32 End = Characters->MoveToPrevious(); End != INDEX_NONE; End = Characters->MoveToPrevious())
            {
                Display = Parsed.Plain.Left(End) + TEXT("...");
                if (Measure->Measure(FStringView(Display), GetFont()).X <= Available) break;
            }
        }
    }

    if (MyTextBlock->GetText().ToString() != Display)
        MyTextBlock->SetText(FText::FromString(Display));
}

void UWowTextBlock::SetVerticalJustification(const FString& Value)
{
    VerticalJustification=Value;
    if(Host) Host->SetVAlign(Value==TEXT("TOP")?VAlign_Top:Value==TEXT("BOTTOM")?VAlign_Bottom:VAlign_Center);
}
void UWowTextBlock::SetNonSpaceWrapping(bool Value)
{
    NonSpaceWrapping=Value; SetWrappingPolicy(Value?ETextWrappingPolicy::AllowPerCharacterWrapping:ETextWrappingPolicy::DefaultWrapping);
    if(RichWidget) RichWidget->SetWrappingPolicy(Value?ETextWrappingPolicy::AllowPerCharacterWrapping:ETextWrappingPolicy::DefaultWrapping);
}
void UWowTextBlock::SetContinuationIndent(float Value)
{
    if(ContinuationIndent==Value) return;
    const bool NeedsNewContent=!Parsed.Formatted && (ContinuationIndent==0 || Value==0);
    ContinuationIndent=Value;
    if(NeedsNewContent) RebuildContent();
    else if(RichState)
        if(const auto Layout=RichState->IndentedLayout.Pin()) Layout->SetIndent(Value);
}
void UWowTextBlock::SetPixelSpacing(float Value)
{
    PixelSpacing=Value; const float Percentage=FMath::Max(.1f,1+Value*UnitScale/FMath::Max(1.f,GetFont().Size*4.f/3));
    SetLineHeightPercentage(Percentage); if(RichWidget) RichWidget->SetLineHeightPercentage(Percentage);
}
TSharedRef<SWidget> UWowTextBlock::RebuildWidget()
{
    PlainWidget=Super::RebuildWidget(); Host=SNew(SBox); RebuildContent(); SetVerticalJustification(VerticalJustification); SetNonSpaceWrapping(NonSpaceWrapping); SetPixelSpacing(PixelSpacing); return Host.ToSharedRef();
}
void UWowTextBlock::SynchronizeProperties()
{
    Super::SynchronizeProperties();
    RefreshRichStyle();
    UpdateUnitNameDisplayText();
}
void UWowTextBlock::ReleaseSlateResources(bool Children) { Super::ReleaseSlateResources(Children); Host.Reset(); PlainWidget.Reset(); RichWidget.Reset(); RichState.Reset(); }
void UWowTextBlock::OnWrapTextAtChanged(float Value) { Super::OnWrapTextAtChanged(Value); RefreshRichStyle(); }
void UWowTextBlock::OnAutoWrapTextChanged(bool Value) { Super::OnAutoWrapTextChanged(Value); RefreshRichStyle(); }
void UWowTextBlock::OnJustificationChanged(ETextJustify::Type Value) { Super::OnJustificationChanged(Value); LabelJustification=Value; RefreshRichStyle(); }

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowIndentedTextRanges, "WowUnreal.Hud.IndentedTextRanges",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowIndentedTextRanges::RunTest(const FString&)
{
    const FString Prefix = TEXT("The diagnostic prefix is long ");
    const FString Label = TEXT("link");
    const auto Text = MakeShared<FString>(Prefix + Label);
    const auto Owner = SNew(SBox);
    FTextBlockStyle Style;
    Style.SetFont(FCoreStyle::GetDefaultFontStyle(TEXT("Regular"), 12.0f));
    const auto Measure = FSlateApplicationBase::Get().GetRenderer()->GetFontMeasureService();
    const double PrefixWidth = Measure->Measure(Prefix, Style.Font).X;
    const double FullWidth = Measure->Measure(*Text, Style.Font).X;
    constexpr float Indent = 24.0f;
    const auto Layout = MakeShared<FWowIndentedTextLayout>(&Owner.Get(), Style, Indent);
    Layout->SetWrappingWidth(static_cast<float>((PrefixWidth + FullWidth) / 2.0));

    FRunInfo Hyperlink;
    Hyperlink.MetaData.Add(TEXT("wowLink"), TEXT("0"));
    TArray<TSharedRef<IRun>> Runs;
    Runs.Add(FSlateTextRun::Create(FRunInfo(), Text, Style, FTextRange(0, Prefix.Len())));
    Runs.Add(FSlateTextRun::Create(Hyperlink, Text, Style, FTextRange(Prefix.Len(), Text->Len())));
    Layout->AddLine(FTextLayout::FNewLineData(Text, MoveTemp(Runs)));
    Layout->UpdateIfNeeded();

    const auto& Lines = Layout->GetLineViews();
    if (!TestEqual(TEXT("The short link wraps within the same source line"), Lines.Num(), 2)) return false;
    const auto& Wrapped = Lines[1];
    if (!TestEqual(TEXT("The continuation contains the linked tail"), Wrapped.Blocks.Num(), 1)) return false;
    const auto& Block = Wrapped.Blocks[0];
    const FTextRange Range = Block->GetTextRange();
    TestTrue(TEXT("The paint line and run block index the same slice of source text"),
        Wrapped.ModelIndex == 0 && Wrapped.Range.BeginIndex == Prefix.Len() &&
        Wrapped.Range.EndIndex == Text->Len() && Range.BeginIndex == Wrapped.Range.BeginIndex &&
        Range.EndIndex == Wrapped.Range.EndIndex);
    TestTrue(TEXT("The block uses the source line's shaped text cache"),
        Block->GetTextContext().ShapedTextCache == Layout->GetLineModels()[0].ShapedTextCache);
    const auto Run = Block->GetRun();
    FString PaintedText;
    Run->AppendTextTo(PaintedText, Range);
    TestEqual(TEXT("The rebased run still paints the linked label"), PaintedText, Label);
    TestTrue(TEXT("Link metadata and the hanging indent survive rebasing"),
        Run->GetRunInfo().MetaData.Contains(TEXT("wowLink")) &&
        FMath::IsNearlyEqual(Block->GetLocationOffset().X, double(Indent), 0.1));
    return true;
}
#endif
