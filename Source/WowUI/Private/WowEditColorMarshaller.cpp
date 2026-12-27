#include "WowEditColorMarshaller.h"

#include "Framework/Text/SlateTextRun.h"
#include "Framework/Text/TextLayout.h"

namespace
{
enum class EEditEscape : uint8 { Color, Reset, Pipe };

struct FEditEscape
{
    EEditEscape Type = EEditEscape::Reset;
    int32 Length = 0;
    uint32 Color = 0;
};

FEditEscape EscapeAt(const FString& Text, int32 At)
{
    if (At + 1 >= Text.Len() || Text[At] != TCHAR('|')) return {};
    const TCHAR Code = Text[At + 1];
    if (Code == TCHAR('|')) return {EEditEscape::Pipe, 2};
    if (Code == TCHAR('r') || Code == TCHAR('R')) return {EEditEscape::Reset, 2};
    if ((Code != TCHAR('c') && Code != TCHAR('C')) || At + 9 >= Text.Len()) return {};

    uint32 Arg = 0;
    for (int32 Index = At + 2; Index < At + 10; ++Index)
    {
        const TCHAR Digit = FChar::ToLower(Text[Index]);
        if (!FChar::IsHexDigit(Digit)) return {};
        Arg = (Arg << 4) | (Digit <= TCHAR('9') ? Digit - TCHAR('0') : Digit - TCHAR('a') + 10);
    }
    return {EEditEscape::Color, 10, Arg};
}

// Keep the raw characters in Slate's line model for UTF-8 Lua positions,
// native editing/undo and exact text round trips. Only their layout is hidden.
class FWowHiddenEditRun final : public FSlateTextRun
{
public:
    FWowHiddenEditRun(const TSharedRef<FString>& InText, const FTextBlockStyle& InStyle, const FTextRange& InRange)
        : FSlateTextRun(FRunInfo(TEXT("wow_edit_escape")), InText, InStyle, InRange) {}

    TSharedRef<IRun> Clone() const override { return MakeShared<FWowHiddenEditRun>(*this); }
    FVector2D Measure(int32, int32, float Scale, const FRunTextContext&) const override
    {
        return FVector2D(0, GetMaxHeight(Scale));
    }
    int8 GetKerning(int32, float, const FRunTextContext&) const override { return 0; }
    FVector2d GetOutlineSize(int32, int32, float) const override { return FVector2d::ZeroVector; }
    FVector2d GetShadowSize(int32, int32, float) const override { return FVector2d::ZeroVector; }
    int32 GetTextIndexAt(const TSharedRef<ILayoutBlock>&, const FVector2D&, float, ETextHitPoint*) const override
    {
        return INDEX_NONE;
    }
    FVector2D GetLocationAt(const TSharedRef<ILayoutBlock>& Block, int32, float) const override
    {
        return Block->GetLocationOffset();
    }
    int32 OnPaint(const FPaintArgs&, const FTextArgs&, const FGeometry&, const FSlateRect&,
        FSlateWindowElementList&, int32 Layer, const FWidgetStyle&, bool) const override
    {
        return Layer;
    }
};
}

void FWowEditColorMarshaller::SetText(const FString& Source, FTextLayout& Layout)
{
    // Leave uncoded fields on the native plain marshaller, including its
    // exact handling of normal line breaks and empty lines.
    if (!Source.Contains(TEXT("|"), ESearchCase::CaseSensitive))
    {
        FPlainTextLayoutMarshaller::SetText(Source, Layout);
        return;
    }

    TArray<FTextRange> Lines;
    FTextRange::CalculateLineRangesFromString(Source, Lines);
    TArray<FTextLayout::FNewLineData> NewLines;
    FTextBlockStyle RunStyle = Style;
    for (const FTextRange& LineRange : Lines)
    {
        auto Line = MakeShared<FString>(Source.Mid(LineRange.BeginIndex, LineRange.Len()));
        TArray<TSharedRef<IRun>> Runs;
        int32 Begin = 0;
        const auto AddText = [&](int32 End)
        {
            if (Begin < End)
                Runs.Add(FSlateTextRun::Create(FRunInfo(), Line, RunStyle, FTextRange(Begin, End)));
        };
        for (int32 At = 0; At < Line->Len();)
        {
            const FEditEscape Escape = EscapeAt(*Line, At);
            if (!Escape.Length)
            {
                ++At;
                continue;
            }
            AddText(At);
            const int32 VisibleBegin = At + (Escape.Type == EEditEscape::Pipe ? 1 : Escape.Length);
            Runs.Add(MakeShared<FWowHiddenEditRun>(Line, RunStyle, FTextRange(At, VisibleBegin)));
            if (Escape.Type == EEditEscape::Color)
            {
                // The build-12340 Gxu font renderer reads AARRGGBB but uses
                // opaque inline color. Keep the widget's normal opacity path.
                const uint32 C = Escape.Color;
                RunStyle.SetColorAndOpacity(FLinearColor(float((C >> 16) & 255) / 255.f,
                    float((C >> 8) & 255) / 255.f, float(C & 255) / 255.f));
            }
            else if (Escape.Type == EEditEscape::Reset)
            {
                RunStyle = Style;
            }
            Begin = VisibleBegin;
            At += Escape.Length;
        }
        AddText(Line->Len());
        if (Runs.IsEmpty()) Runs.Add(FSlateTextRun::Create(FRunInfo(), Line, RunStyle));
        NewLines.Emplace(Line, MoveTemp(Runs));
    }
    Layout.ClearLines();
    Layout.AddLines(NewLines);
    ClearDirty();
}

FString FWowEditColorMarshaller::WithoutFormatting(const FString& Source)
{
    FString Result;
    Result.Reserve(Source.Len());
    for (int32 At = 0; At < Source.Len();)
    {
        const FEditEscape Escape = EscapeAt(Source, At);
        if (!Escape.Length) Result.AppendChar(Source[At++]);
        else
        {
            if (Escape.Type == EEditEscape::Pipe) Result.AppendChar(TCHAR('|'));
            At += Escape.Length;
        }
    }
    return Result;
}
