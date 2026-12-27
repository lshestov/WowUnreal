#include "WowTextBlock.h"
#include "WowFrameManager.h"
#include "WowFontManager.h"
#include "WowFontMetrics.h"
#include "Layout/ArrangedChildren.h"
#include "Application/SlateApplicationBase.h"
#include "Containers/StringConv.h"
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

int32 NextGradientCharacter(const FString& Text, int32 Index)
{
    return Index + (StringConv::IsHighSurrogate(Text[Index]) && Index + 1 < Text.Len()
        && StringConv::IsLowSurrogate(Text[Index + 1]) ? 2 : 1);
}

int32 GradientGlyphCount(const FString& Text)
{
    int32 Count = 0;
    for (int32 I = 0; I < Text.Len(); I = NextGradientCharacter(Text, I))
        if (Text[I] != '\n' && Text[I] != '\r') ++Count;
    return Count;
}

FLinearColor ToSlateTextColor(const FLinearColor& Color)
{
    FLinearColor Linear = FLinearColor::FromSRGBColor(Color.ToFColor(false));
    Linear.A = Color.A;
    return Linear;
}
}

// Keep the paint box aligned with the same advances that Lua and anchors
// use. Slate still rasterizes and colors the original font. Its own measured
// run may be narrower or wider, especially with a fractional parent scale.
class SWowLabelHost : public SBox
{
public:
    void SetRunBounds(FVector2D InSize, ETextJustify::Type H, EVerticalAlignment V, float InScaleY = 1.f)
    {
        if (RunSize.Equals(InSize, .001) && H == Horizontal && V == Vertical && InScaleY == PaintScaleY) return;
        PaintScaleY = InScaleY;
        RunSize = InSize;
        Horizontal = H;
        Vertical = V;
        Invalidate(EInvalidateWidgetReason::Layout);
    }

    virtual void OnArrangeChildren(const FGeometry& Geometry, FArrangedChildren& Children) const override
    {
        const auto Child = ChildSlot.GetWidget();
        const FVector2D Natural = Child->GetDesiredSize();
        if (RunSize.X <= 0 || Natural.X <= 0 || Natural.Y <= 0)
        {
            SBox::OnArrangeChildren(Geometry, Children);
            return;
        }

        const FVector2D Box = Geometry.GetLocalSize();
        const double Height = Natural.Y * PaintScaleY;
        const double X = (Box.X - RunSize.X) * (Horizontal == ETextJustify::Left ? 0 : Horizontal == ETextJustify::Center ? .5 : 1);
        const double Y = (Box.Y - RunSize.Y) * (Vertical == VAlign_Top ? 0 : Vertical == VAlign_Center ? .5 : 1)
            + .5 * (RunSize.Y - Height);
        const FSlateRenderTransform Fit(FScale2f(float(RunSize.X / Natural.X), PaintScaleY));
        const auto ChildGeometry = Geometry.MakeChild(Natural, FSlateLayoutTransform(FVector2f(X, Y)), Fit, FVector2f::ZeroVector);
        Children.AddWidget(FArrangedWidget(Child, ChildGeometry));
    }

private:
    FVector2D RunSize = FVector2D::ZeroVector;
    float PaintScaleY = 1.f;
    ETextJustify::Type Horizontal = ETextJustify::Left;
    EVerticalAlignment Vertical = VAlign_Center;
};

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
FWowLabelMarkup UWowTextBlock::ParseMarkup(const FString& Text, int32 GradientStart, int32 GradientLength)
{
    FWowLabelMarkup Result; FString Pending,Color; int32 Link=-1;
    const bool bGradient = GradientStart >= 0 && GradientLength > 0;
    const int32 Fade = bGradient ? 255 / GradientLength : 0;
    int64 Glyph = 0;
    auto Flush=[&]()
    {
        Result.Plain+=Pending;
        if (bGradient)
        {
            // Keep the entire sequence in the layout. Alpha belongs to the paint spans.
            // 12340 decreases the vertex alpha twice per glyph. Slate uses one tint
            // per span, so sample at the middle of those two halves of the glyph.
            const auto Append = [&](int32 First, int32 End, int32 Alpha)
            {
                if (First == End) return;
                const FString Segment = EscapeLabel(Pending.Mid(First, End - First));
                if (Alpha == 255 && Color.IsEmpty() && Link < 0) Result.Rich += Segment;
                else Result.Rich += FString::Printf(TEXT("<wowtext c=\"%s\" l=\"%d\" a=\"%d\">%s</>"),
                    *Color, Link, Alpha, *Segment);
            };
            int32 Begin = 0, RunAlpha = 255;
            for (int32 Index = 0; Index < Pending.Len(); Index = NextGradientCharacter(Pending, Index))
            {
                if (Pending[Index] == '\n' || Pending[Index] == '\r')
                {
                    Append(Begin, Index, RunAlpha);
                    Result.Rich.AppendChar(Pending[Index]);
                    Begin = Index + 1;
                    continue;
                }
                const int32 Alpha = Glyph >= GradientStart
                    ? int32(FMath::Max<int64>(0, 255 - Fade * (2 * (Glyph - GradientStart) + 1) / 2))
                    : 255;
                if (Alpha != RunAlpha)
                {
                    Append(Begin, Index, RunAlpha);
                    Begin = Index;
                    RunAlpha = Alpha;
                }
                ++Glyph;
            }
            Append(Begin, Pending.Len(), RunAlpha);
        }
        else if(Color.IsEmpty() && Link<0) Result.Rich+=EscapeLabel(Pending);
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
        const FString Alpha = Meta(TEXT("a"));
        if (!Alpha.IsEmpty())
        {
            const float Opacity = FMath::Clamp(FCString::Atoi(*Alpha), 0, 255) / 255.f;
            const auto Apply = [Opacity](FLinearColor Color) { Color.A *= Opacity; return Color; };
            Style.SetColorAndOpacity(Apply(Style.ColorAndOpacity.GetSpecifiedColor()));
            Style.SetShadowColorAndOpacity(Apply(Style.ShadowColorAndOpacity));
        }
        return FSlateTextRun::Create(Info,Model,Style,FTextRange(Begin,Model->Len()));
    }
};

void UWowTextBlock::InitializeLabel(FWowFrameManager* InFrames,float Scale)
{
    Frames = InFrames;
    UnitScale = Scale;
    // A bare FontString has no shadow. An inherited font or an explicit
    // SetShadowOffset may supply one later, even without changing its color.
    SetShadowOffset(FVector2D::ZeroVector);
}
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
    StringExtent.Reset();
    GradientLayoutText.Reset();
    if (Host) Host->SetRunBounds(FVector2D::ZeroVector, Justification, VAlign_Center);
    if (MyTextBlock)
    {
        MyTextBlock->SetWrapTextAt(GetWrapTextAt());
        SetPixelSpacing(PixelSpacing);
    }
    HasOriginal=true; OriginalText=Raw; Parsed=ParseMarkup(Raw);
    Super::SetText(FText::FromString(Parsed.Plain)); IconTextures.Reset();
    for(const auto& Icon:Parsed.Icons) IconTextures.Add(Frames?Frames->LoadUITexture(Icon.Path):nullptr);
    RebuildContent();
}
FString UWowTextBlock::GradientMarkup() const
{
    const FString Display = GradientLayoutText.IsSet()
        ? GradientLayoutText.GetValue().Replace(TEXT("|"), TEXT("||")) : OriginalText;
    return ParseMarkup(Display, AlphaGradient.X, AlphaGradient.Y).Rich;
}

void UWowTextBlock::UpdateGradientMarkup()
{
    if (!RichWidget || AlphaGradient.X < 0) return;
    RichWidget->SetText(FText::FromString(GradientMarkup()));
    RefreshRichStyle();
}

bool UWowTextBlock::SetAlphaGradient(int32 Start, int32 Length)
{
    if (Start < 0 || Length < 0) return false;
    const bool bMeasured = !Parsed.Formatted && StringExtent.IsSet() && MyTextBlock.IsValid();
    const FString Display = bMeasured ? MyTextBlock->GetText().ToString() : Parsed.Plain;
    const int32 Glyphs = GradientGlyphCount(Display);
    const bool bMore = Glyphs == 0 || Start < Glyphs;
    const FIntPoint Next = Start < Glyphs && Length > 0 ? FIntPoint(Start, Length) : FIntPoint(INDEX_NONE, 0);
    if (Next == AlphaGradient) return bMore;

    const bool bRebuild = (Next.X < 0) != (AlphaGradient.X < 0);
    const bool bChangingMeasuredText = Next.X >= 0 && bMeasured;
    if (bChangingMeasuredText) GradientLayoutText = Display;
    else GradientLayoutText.Reset();
    AlphaGradient = Next;
    if (bRebuild)
    {
        RebuildContent();
        if (Frames) Frames->InvalidateTextLayout();
    }
    else UpdateGradientMarkup();
    return bMore;
}

void UWowTextBlock::RebuildContent()
{
    if(!Host.IsValid()) return;
    if(!Parsed.Formatted && ContinuationIndent==0 && AlphaGradient.X < 0)
    {
        RichWidget.Reset();
        RichState.Reset();
        Host->SetContent(PlainWidget.ToSharedRef());
        UpdateUnitNameDisplayText();
        return;
    }
    RichState=MakeShared<FWowRichLabelState>();
    TArray<TSharedRef<ITextDecorator>> Decorators; Decorators.Add(MakeShared<FWowLabelDecorator>(RichState.ToSharedRef()));
    const FString Display = AlphaGradient.X >= 0 ? GradientMarkup() : Parsed.Rich;
    RichWidget=SNew(SRichTextBlock).Text(FText::FromString(Display)).Decorators(Decorators).Clipping(EWidgetClipping::Inherit)
        .CreateSlateTextLayout(FCreateSlateTextLayout::CreateLambda(
            [State=RichState,Indent=ContinuationIndent](SWidget* Owner,const FTextBlockStyle& Style)->TSharedRef<FSlateTextLayout>
            {
                const auto Layout=MakeShared<FWowIndentedTextLayout>(Owner,Style,Indent);
                State->Layout=Layout;
                State->IndentedLayout=Layout;
                return Layout;
            }));
    ShapedTextOptions.SynchronizeShapedTextProperties(*RichWidget);
    RefreshRichStyle(); Host->SetContent(RichWidget.ToSharedRef()); SetNonSpaceWrapping(NonSpaceWrapping); SetPixelSpacing(PixelSpacing);
}
void UWowTextBlock::RefreshRichStyle(float Scale)
{
    if (Scale > 0 && !FMath::IsNearlyEqual(UnitScale, Scale))
    {
        // Existing and newly created labels must use the same local font
        // height after a viewport DPI change.
        const float Ratio = Scale / FMath::Max(UnitScale, .001f);
        UnitScale = Scale;
        auto Info = GetFont();
        Info.Size *= Ratio;
        SetFont(Info);
        SetShadowOffset(GetShadowOffset() * Ratio);
    }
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
    const bool bUseMeasuredLines = AlphaGradient.X >= 0 && GradientLayoutText.IsSet();
    const float Wrap = bUseMeasuredLines ? 0.f : GetWrapTextAt();
    const bool bAutoWrap = !bUseMeasuredLines && GetAutoWrapText();
    if (RichState->Wrap != Wrap) { RichState->Wrap = Wrap; RichWidget->SetWrapTextAt(Wrap); }
    if (RichState->AutoWrap != bAutoWrap) { RichState->AutoWrap = bAutoWrap; RichWidget->SetAutoWrapText(bAutoWrap); }
    if(RichState->Overflow!=GetTextOverflowPolicy()) { RichState->Overflow=GetTextOverflowPolicy(); RichWidget->SetOverflowPolicy(RichState->Overflow); }
    if(RichState->Justification!=LabelJustification) { RichState->Justification=LabelJustification; RichWidget->SetJustification(LabelJustification); }
}
TOptional<FVector2D> UWowTextBlock::UpdateFontLayout(float OwnerScale, FVector2D Bounds)
{
    const auto* Fonts = Frames ? Frames->GetFontManager() : nullptr;
    auto* Metrics = Fonts ? Fonts->GetMetrics() : nullptr;
    // Icon runs, link hit boxes and hanging indents share Slate's text
    // layout. Preserve that path, including fallback fonts for user text.
    const bool bSimple = Metrics && Parsed.Icons.IsEmpty() && Parsed.Links.IsEmpty() && ContinuationIndent == 0;
    const auto& Info = GetFont();
    const float Scale = FMath::Max(UnitScale, .001f);
    TOptional<FWowStringLayout> Layout;
    if (bSimple)
    {
        const float PixelsPerUnit = Frames->GetScreenScale() * OwnerScale;
        FVector2D PixelBounds = Bounds * PixelsPerUnit;
        const FVector2D View = Frames->GetLayoutViewport();
        if (Bounds.X > 0 && View.X > 0 && View.Y > 0)
        {
            // FrameXML stores a region's width in normalized diagonal units.
            // Keep the single-precision conversions before rounding up the
            // pixel budget. Rounding just the logical width can lose a pixel.
            const float Horizontal = View.X / View.Size();
            const float UiWidth = View.X / Frames->GetScreenScale();
            const float RegionWidth = (float(Bounds.X) / UiWidth) * Horizontal;
            const float Normalized = (RegionWidth * OwnerScale) / Horizontal;
            PixelBounds.X = Normalized * float(View.X);
        }
        Layout = Metrics->Measure(Info, Parsed.Plain, Info.Size * (4.f / 3.f) / Scale,
            PixelsPerUnit, GetShadowOffset().X / Scale, Info.OutlineSettings.OutlineSize / Scale,
            PixelSpacing, PixelBounds, WordWrapping, NonSpaceWrapping);
        // Rich runs cannot be split by inserting characters into their plain
        // text without losing run offsets. Leave wrapped rich text to Slate.
        if (Layout && Parsed.Formatted && Layout->DisplayText != Parsed.Plain) Layout.Reset();
    }

    if (!Layout)
    {
        if (Host && StringExtent)
        {
            Host->SetRunBounds(FVector2D::ZeroVector, Justification, VAlign_Center);
            if (MyTextBlock && !Parsed.Formatted)
            {
                MyTextBlock->SetText(FText::FromString(Parsed.Plain));
                MyTextBlock->SetWrapTextAt(GetWrapTextAt());
                SetPixelSpacing(PixelSpacing);
                UpdateUnitNameDisplayText();
            }
        }
        if (GradientLayoutText.IsSet())
        {
            GradientLayoutText.Reset();
            UpdateGradientMarkup();
        }
        StringExtent.Reset();
        return {};
    }
    if (AlphaGradient.X >= 0 && !Parsed.Formatted
        && (!GradientLayoutText.IsSet() || GradientLayoutText.GetValue() != Layout->DisplayText))
    {
        GradientLayoutText = Layout->DisplayText;
        UpdateGradientMarkup();
    }
    StringExtent = Layout->Size;
    if (Host)
    {
        if (MyTextBlock && !Parsed.Formatted)
        {
            if (MyTextBlock->GetText().ToString() != Layout->DisplayText)
                MyTextBlock->SetText(FText::FromString(Layout->DisplayText));
            MyTextBlock->SetWrapTextAt(0);
            // Change the baseline interval, keeping the glyphs themselves at
            // their native height. The last line has no following gap.
            if (Layout->Lines > 1)
            {
                const float Dpi = Frames->GetScreenScale() / Scale;
                const auto Measure = FSlateApplicationBase::Get().GetRenderer()->GetFontMeasureService();
                const float LinePixels = Measure->GetMaxCharacterHeight(Info, Dpi) + FMath::Abs(GetShadowOffset().Y) * Dpi;
                const float PixelsPerUnit = OwnerScale * Frames->GetScreenScale();
                const float Gap = FMath::CeilToFloat(PixelSpacing * PixelsPerUnit);
                const float Step = (Layout->Size.Y * PixelsPerUnit + Gap) / (Layout->Lines * OwnerScale);
                MyTextBlock->SetApplyLineHeightToBottomLine(false);
                const float Height = FMath::Max(.1f, Step / FMath::Max(1.f, LinePixels * Layout->PaintScaleY));
                MyTextBlock->SetLineHeightPercentage(Height);
                if (RichWidget && AlphaGradient.X >= 0)
                {
                    RichWidget->SetApplyLineHeightToBottomLine(false);
                    RichWidget->SetLineHeightPercentage(Height);
                }
            }
            else
            {
                MyTextBlock->SetLineHeightPercentage(1.f);
                if (RichWidget && AlphaGradient.X >= 0) RichWidget->SetLineHeightPercentage(1.f);
            }
        }
        const auto V = VerticalJustification == TEXT("TOP") ? VAlign_Top :
            VerticalJustification == TEXT("BOTTOM") ? VAlign_Bottom : VAlign_Center;
        Host->SetRunBounds(FVector2D(Layout->PaintWidth, Layout->Size.Y) * Scale, Justification, V, Layout->PaintScaleY);
    }
    return StringExtent;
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
    SetLineHeightPercentage(Percentage);
    // Measured layouts may override the Slate value without changing the UMG property.
    if (RichWidget) RichWidget->SetLineHeightPercentage(Percentage);
}
TSharedRef<SWidget> UWowTextBlock::RebuildWidget()
{
    PlainWidget=Super::RebuildWidget(); Host=SNew(SWowLabelHost); RebuildContent(); SetVerticalJustification(VerticalJustification); SetNonSpaceWrapping(NonSpaceWrapping); SetPixelSpacing(PixelSpacing); return Host.ToSharedRef();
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
void UWowTextBlock::OnLineHeightPercentageChanged(float Value)
{
    Super::OnLineHeightPercentageChanged(Value);
    if (RichWidget) RichWidget->SetLineHeightPercentage(Value);
}
void UWowTextBlock::OnShapedTextOptionsChanged(FShapedTextOptions Value)
{
    Super::OnShapedTextOptionsChanged(Value);
    if (RichWidget) Value.SynchronizeShapedTextProperties(*RichWidget);
}

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowFontStringAlphaGradient, "WowUnreal.Hud.FontStringAlphaGradient",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowFontStringAlphaGradient::RunTest(const FString&)
{
    auto* Label = NewObject<UWowTextBlock>();
    Label->SetText(FText::FromString(TEXT("Quest one\nQuest two")));
    TestTrue(TEXT("Reveal continues while glyphs remain"), Label->SetAlphaGradient(0, 3));
    TestTrue(TEXT("Current glyph offset remains within the second line"), Label->SetAlphaGradient(17, 3));
    TestFalse(TEXT("Newlines consume no glyphs and the end reports completion"), Label->SetAlphaGradient(18, 3));
    TestTrue(TEXT("Zero length clears the managed gradient"), Label->SetAlphaGradient(0, 0));
    TestFalse(TEXT("Negative gradient has no valid geometry"), Label->SetAlphaGradient(-1, 3));

    const FString Text = TEXT("AB |cff00cc11CDEF|r\nGH");
    const auto Plain = UWowTextBlock::ParseMarkup(Text);
    const auto Faded = UWowTextBlock::ParseMarkup(Text, 1, 3);
    TestEqual(TEXT("Gradient does not remove any glyphs or line breaks"), Faded.Plain, Plain.Plain);
    TestTrue(TEXT("Gradient includes transparent suffix and preserves color markup"),
        Faded.Rich.Contains(TEXT("c=\"ff00cc11\"")) && Faded.Rich.Contains(TEXT("a=\"0\"")));
    TestEqual(TEXT("Text and its measurement input are never truncated"),
        Label->GetText().ToString(), FString(TEXT("Quest one\nQuest two")));
    return true;
}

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
