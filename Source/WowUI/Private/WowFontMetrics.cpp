#include "WowFontMetrics.h"

#include "Fonts/CompositeFont.h"
#include "Fonts/SlateFontInfo.h"
#include "Misc/FileHelper.h"

THIRD_PARTY_INCLUDES_START
#include <ft2build.h>
#include FT_FREETYPE_H
THIRD_PARTY_INCLUDES_END

namespace WowStringMetrics
{
struct FGlyph
{
    FT_UInt Index;
    int32 Advance;
    int32 Right;
};

struct FFace
{
    TArray<uint8> Bytes;
    FT_Face Face = nullptr;
    TMap<uint32, FGlyph> Glyphs;
    TMap<uint64, int32> Kern;

    ~FFace() { if (Face) FT_Done_Face(Face); }

    bool Lookup(TCHAR Ch, int32 Size, FGlyph& Result)
    {
        const uint32 Key = (uint32(Size) << 16) | uint32(Ch);
        if (const auto* Cached = Glyphs.Find(Key))
        {
            Result = *Cached;
            return true;
        }

        const FT_UInt Index = FT_Get_Char_Index(Face, Ch);
        if (!Index || FT_Load_Glyph(Face, Index, FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP | FT_LOAD_LINEAR_DESIGN | FT_LOAD_PEDANTIC))
            return false;
        const auto Slot = Face->glyph;
        if (FT_Render_Glyph(Slot, FT_RENDER_MODE_NORMAL)) return false;
        // The last character contributes the right edge of its bitmap, not
        // another advance. Blank glyphs reserve a quarter of the font cell.
        const int32 Ink = Slot->bitmap.width && Slot->bitmap.rows ? int32(Slot->bitmap.width) : (Size + 3) / 4;
        Result = { Index, int32(Slot->metrics.horiAdvance / 64) + 1,
            FMath::CeilToInt(float(Slot->metrics.horiBearingX) / 64) + Ink };
        Glyphs.Add(Key, Result);
        return true;
    }

    int32 Step(const FGlyph& A, const FGlyph& B, int32 Size)
    {
        if (!FT_HAS_KERNING(Face) || !Face->units_per_EM) return A.Advance;
        const uint64 Pair = (uint64(A.Index) << 32) | B.Index;
        const int32* Found = Kern.Find(Pair);
        if (!Found)
        {
            FT_Vector Value{};
            FT_Get_Kerning(Face, A.Index, B.Index, FT_KERNING_UNSCALED, &Value);
            if (Kern.Num() >= 8192) Kern.Reset();
            Found = &Kern.Add(Pair, FMath::Min(0, int32(Value.x)));
        }
        // Round each pair up after applying negative kerning. Rounding just
        // once at the end of the string loses a pixel on many small glyphs.
        return A.Advance + (*Found * Size) / Face->units_per_EM;
    }
};
}

struct FWowFontMetrics::FCache
{
    FT_Library Library = nullptr;
    TMap<FString, TUniquePtr<WowStringMetrics::FFace>> Faces;
    explicit FCache(const TMap<FString, FString>& Files)
    {
        if (FT_Init_FreeType(&Library)) return;
        for (const auto& Pair : Files) Faces.Add(Pair.Value);
    }
    ~FCache()
    {
        Faces.Empty();
        if (Library) FT_Done_FreeType(Library);
    }

    WowStringMetrics::FFace* Find(const FSlateFontInfo& Info)
    {
        const FCompositeFont* Font = Info.GetCompositeFont();
        if (!Library || !Font || Font->DefaultTypeface.Fonts.Num() != 1) return nullptr;
        const FString& File = Font->DefaultTypeface.Fonts[0].Font.GetFontFilename();
        auto* Entry = Faces.Find(File);
        if (!Entry) return nullptr;
        if (!*Entry)
        {
            *Entry = MakeUnique<WowStringMetrics::FFace>();
            auto& Data = **Entry;
            if (!FFileHelper::LoadFileToArray(Data.Bytes, *File) ||
                FT_New_Memory_Face(Library, Data.Bytes.GetData(), Data.Bytes.Num(), 0, &Data.Face))
                return nullptr;
        }
        return (*Entry)->Face ? Entry->Get() : nullptr;
    }
};

FWowFontMetrics::FWowFontMetrics(const TMap<FString, FString>& Files) : Cache(MakeUnique<FCache>(Files)) {}
FWowFontMetrics::~FWowFontMetrics() = default;

TOptional<FWowStringLayout> FWowFontMetrics::Measure(const FSlateFontInfo& Font, const FString& Text, float Height,
    float PixelsPerUnit, float ShadowX, float Outline, float Spacing, FVector2D PixelBounds, bool bWrap, bool bNonSpaceWrap)
{
    using namespace WowStringMetrics;
    FWowStringLayout Result;
    if (Text.IsEmpty()) return Result;
    if (!FMath::IsFinite(PixelsPerUnit) || PixelsPerUnit < .001f || PixelsPerUnit > 100 || !FMath::IsFinite(Height) || Height <= 0)
        return {};
    auto* Face = Cache->Find(Font);
    if (!Face) return {};
    // FrameXML's one-to-one flag uses the raster cell as its line height.
    // The logical font size remains unchanged for GetFont().
    const float RequestedPixels = Height * PixelsPerUnit;
    const int32 Size = FMath::Clamp(FMath::RoundToInt(RequestedPixels), 2, 32);
    if (RequestedPixels > 32.f) Result.PaintScaleY = 32.f / RequestedPixels;
    if (Face->Face->size->metrics.x_ppem != Size && FT_Set_Pixel_Sizes(Face->Face, Size, 0)) return {};

    const int32 Padding = 2 * FMath::RoundToInt(Outline);
    const int32 Shadow = FMath::Max(0, FMath::RoundToInt(ShadowX * PixelsPerUnit));
    const int32 Gap = FMath::Max(1 - Size, FMath::CeilToInt(Spacing * PixelsPerUnit));
    const int32 Width = PixelBounds.X > 0 ? FMath::Max(1, FMath::CeilToInt(PixelBounds.X)) : MAX_int32;
    const int32 MaxLines = PixelBounds.X > 0 && PixelBounds.Y > 0
        ? FMath::Max(1, FMath::FloorToInt((PixelBounds.Y + Gap + .001) / (Size + Gap))) : MAX_int32;

    // Keep Slate's own shaping for fallback glyphs, complex scripts and
    // controls. Never measure a replacement glyph with a different typeface.
    TArray<FGlyph, TInlineAllocator<96>> Glyphs;
    Glyphs.SetNumZeroed(Text.Len());
    for (int32 I = 0; I < Text.Len(); ++I)
    {
        if (Text[I] == '\n') continue;
        if (Text[I] < 32 || uint32(Text[I]) >= 0xd800 || !Face->Lookup(Text[I], Size, Glyphs[I])) return {};
    }
    const auto Step = [&](int32 I) { return Face->Step(Glyphs[I], Glyphs[I + 1], Size) + (Padding == 4 ? 1 : 0); };
    const auto Extent = [&](int32 Start, int32 End)
    {
        if (End <= Start) return 0;
        int32 Pixels = Padding * 2 + Shadow + Glyphs[End - 1].Right;
        for (int32 I = Start; I + 1 < End; ++I) Pixels += Step(I);
        return Pixels;
    };

    int32 StringWidth = 0, PaintWidth = 0;
    int32 Start = 0, LastGlyph = INDEX_NONE;
    bool bAcceptBreak = true;
    while (Start <= Text.Len())
    {
        int32 End = Start;
        while (End < Text.Len() && Text[End] != '\n') ++End;
        // A hard line break resets the pen, but 12340 retains the previous
        // glyph for the first pair of the next line when reporting width.
        const int32 Carry = End > Start && LastGlyph != INDEX_NONE
            ? Face->Step(Glyphs[LastGlyph], Glyphs[Start], Size) - Shadow - Padding : 0;
        int32 Natural = Extent(Start, End);
        if (End > Start) LastGlyph = End - 1;
        int32 Line = Start;
        do
        {
            int32 Stop = End;
            int32 Next = End;
            bool bForcedEnd = !bWrap && MaxLines != MAX_int32 && Natural > Width;
            if (bWrap && Natural > Width && Result.Lines + 1 < MaxLines)
            {
                int32 LastBreak = INDEX_NONE;
                int32 X = Padding * 2 + Shadow;
                for (int32 I = Line; I < End; ++I)
                {
                    // After a forced split, the first boundary ends a word
                    // fragment. In the default mode it cannot start a new line.
                    if (I > Line && (Text[I - 1] == '-' || Text[I - 1] == '/' || Text[I - 1] == ';' ||
                        (!FChar::IsWhitespace(Text[I - 1]) && FChar::IsWhitespace(Text[I]))))
                    {
                        if (bAcceptBreak) LastBreak = I;
                        bAcceptBreak = true;
                    }
                    // Only the last glyph contributes its ink edge. Earlier
                    // characters use the advance to the following glyph.
                    const int32 Advance = I + 1 < End ? Step(I) : Glyphs[I].Right;
                    if (X + Advance > Width && I > Line)
                    {
                        if (LastBreak == INDEX_NONE)
                        {
                            bAcceptBreak = bNonSpaceWrap;
                            bForcedEnd = !bNonSpaceWrap && MaxLines != MAX_int32;
                        }
                        Stop = LastBreak > Line ? LastBreak : I;
                        Next = Stop;
                        while (Next < End && FChar::IsWhitespace(Text[Next])) ++Next;
                        break;
                    }
                    X += Advance;
                }
            }

            if (Result.Lines > 0) Result.DisplayText.AppendChar('\n');
            ++Result.Lines;
            const int32 Used = Extent(Line, Stop);
            if (bForcedEnd || (Result.Lines == MaxLines && (Stop < End || End < Text.Len() || Used > Width)))
            {
                FGlyph Dot{};
                if (!Face->Lookup('.', Size, Dot)) return {};
                const int32 Dots = Padding * 2 + Shadow + 2 * Face->Step(Dot, Dot, Size) + Dot.Right;
                int32 Pos = Line, X = 0;
                int32 Fitted = Dots;
                while (Pos < End)
                {
                    const int32 Candidate = X + Face->Step(Glyphs[Pos], Dot, Size) + Dots;
                    if (Candidate > Width) break;
                    Fitted = Candidate;
                    if (Pos + 1 < End) X += Step(Pos);
                    ++Pos;
                }
                Result.DisplayText.AppendChars(*Text + Line, Pos - Line);
                Result.DisplayText += TEXT("...");
                PaintWidth = FMath::Max(PaintWidth, Fitted);
                // GetStringWidth ignores soft breaks, but measures only the
                // retained prefix on the final line, including its ellipsis.
                Natural = Fitted;
                for (int32 I = Start; I < Line; ++I)
                    Natural += I + 1 == Pos ? Face->Step(Glyphs[I], Dot, Size) : Step(I);
                break;
            }
            Result.DisplayText.AppendChars(*Text + Line, Stop - Line);
            PaintWidth = FMath::Max(PaintWidth, Used);
            Line = Next;
        } while (Line < End);
        StringWidth = FMath::Max(StringWidth, Natural + Carry);
        if (!bWrap || Result.Lines >= MaxLines || Line < End) break;
        Start = End + 1;
    }
    Result.Size = FVector2D(StringWidth, Size * Result.Lines + Gap * (Result.Lines - 1)) / PixelsPerUnit;
    Result.PaintWidth = PaintWidth / PixelsPerUnit;
    return Result;
}
