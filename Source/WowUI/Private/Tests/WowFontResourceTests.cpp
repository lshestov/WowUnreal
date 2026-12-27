#if WITH_DEV_AUTOMATION_TESTS

#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Mpq/MpqManager.h"
#include "WowFontManager.h"
#include "../WowFontMetrics.h"

THIRD_PARTY_INCLUDES_START
#include <ft2build.h>
#include FT_FREETYPE_H
THIRD_PARTY_INCLUDES_END

namespace
{
const TCHAR* StockFont = TEXT("Fonts/FRIZQT__.TTF");
const TCHAR* Arial = TEXT("Fonts/ARIALN.TTF");
const TCHAR* Morpheus = TEXT("Fonts/MORPHEUS.TTF");
const TCHAR* Skurri = TEXT("Fonts/SKURRI.TTF");

bool OpenStockData(FAutomationTestBase& Test, FMpqManager& Mpq)
{
    FString Path;
    return Test.TestTrue(TEXT("Open stock archives from -wowdata"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Path) && Mpq.Initialize(Path));
}

FString NewFixtureRoot()
{
    return FPaths::ProjectSavedDir() / TEXT("Automation") / FGuid::NewGuid().ToString(EGuidFormats::Digits);
}

bool WriteFixture(const FString& Path, const TArray<uint8>& Bytes)
{
    return IFileManager::Get().MakeDirectory(*FPaths::GetPath(Path), true) &&
        FFileHelper::SaveArrayToFile(Bytes, *Path);
}

FString FacePath(const FSlateFontInfo& Info)
{
    const FCompositeFont* Font = Info.GetCompositeFont();
    return Font && Font->DefaultTypeface.Fonts.Num() == 1
        ? Font->DefaultTypeface.Fonts[0].Font.GetFontFilename() : FString();
}

bool HasFileBytes(const FString& Path, const TArray<uint8>& Expected)
{
    TArray<uint8> Found;
    return FFileHelper::LoadFileToArray(Found, *Path) && Found == Expected;
}

TOptional<FWowStringLayout> Measure(FWowFontManager& Manager, const FSlateFontInfo& Font)
{
    return Manager.GetMetrics()->Measure(Font, TEXT("Wandering smith 47"), 21, 1, 0, 0, 0, FVector2D::ZeroVector, true, false);
}

int32 ReadU16(const TArray<uint8>& Bytes, int32 At)
{
    return (int32(Bytes[At]) << 8) | Bytes[At + 1];
}

uint32 ReadU32(const TArray<uint8>& Bytes, int32 At)
{
    return (uint32(ReadU16(Bytes, At)) << 16) | ReadU16(Bytes, At + 2);
}

int32 FindSfntEntry(const TArray<uint8>& Bytes, const ANSICHAR* Tag)
{
    if (Bytes.Num() < 12) return INDEX_NONE;
    const int32 Count = ReadU16(Bytes, 4);
    if (Bytes.Num() < 12 + Count * 16) return INDEX_NONE;
    for (int32 Index = 0; Index < Count; ++Index)
    {
        const int32 Entry = 12 + Index * 16;
        if (FMemory::Memcmp(Bytes.GetData() + Entry, Tag, 4) == 0) return Entry;
    }
    return INDEX_NONE;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowFontProfileIsolation, "WowUnreal.Hud.FontProfileIsolation",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FWowFontProfileIsolation::RunTest(const FString&)
{
    FMpqManager Mpq;
    if (!OpenStockData(*this, Mpq)) return false;
    const FString Root = NewFixtureRoot();
    ON_SCOPE_EXIT { IFileManager::Get().DeleteDirectory(*Root, false, true); };
    const FString AData = Root / TEXT("A/Data");
    const FString BClient = Root / TEXT("B");
    const FString AOverride = AData / StockFont;
    TArray<uint8> ArialBytes, MorpheusBytes, SkurriBytes;
    if (!TestTrue(TEXT("Stage distinct stock overrides at Data and client roots"),
        Mpq.ReadFile(Arial, ArialBytes) && Mpq.ReadFile(Morpheus, MorpheusBytes) && Mpq.ReadFile(Skurri, SkurriBytes) &&
        WriteFixture(AOverride, ArialBytes) && WriteFixture(BClient / StockFont, MorpheusBytes))) return false;

    FWowFontManager A, B;
    if (!TestTrue(TEXT("Load profile A"), A.Initialize(&Mpq, AData))) return false;
    const FSlateFontInfo FirstA = A.GetFont(TEXT("GameFontNormal"), 21);
    const FString FirstAPath = FacePath(FirstA);
    if (!TestTrue(TEXT("Load profile B while A's Slate face is still live"), B.Initialize(&Mpq, BClient / TEXT("Data")))) return false;
    const FSlateFontInfo FirstB = B.GetFont(TEXT("GameFontNormal"), 21);
    const FString FirstBPath = FacePath(FirstB);
    const auto AWidth = Measure(A, FirstA);
    const auto BWidth = Measure(B, FirstB);
    const auto ArialWidth = Measure(A, A.GetFont(Arial, 21));
    const auto MorpheusWidth = Measure(B, B.GetFont(Morpheus, 21));
    TestTrue(TEXT("Both stock paths address their own bytes when Slate loads them lazily"),
        FirstAPath != FirstBPath && HasFileBytes(FirstAPath, ArialBytes) && HasFileBytes(FirstBPath, MorpheusBytes));
    TestTrue(TEXT("Both profiles measure their own override at the same size"), AWidth && BWidth && ArialWidth && MorpheusWidth &&
        AWidth->Size == ArialWidth->Size && BWidth->Size == MorpheusWidth->Size && AWidth->Size.X != BWidth->Size.X);

    if (!TestTrue(TEXT("Replace profile A's source while both profiles are active"), WriteFixture(AOverride, SkurriBytes))) return false;
    TestEqual(TEXT("Existing widgets keep the face for their UI generation"), FacePath(A.GetFont(TEXT("GameFontNormal"), 21)), FirstAPath);
    A.Shutdown();
    if (!TestTrue(TEXT("Reinitialize the font manager as on ReloadUI"), A.Initialize(&Mpq, AData))) return false;
    const FSlateFontInfo SecondA = A.GetFont(TEXT("GameFontNormal"), 21);
    const FString SecondAPath = FacePath(SecondA);
    const auto SecondAWidth = Measure(A, SecondA);
    const auto SkurriWidth = Measure(A, A.GetFont(Skurri, 21));
    TestTrue(TEXT("Reload creates a new Slate face for the new data"), SecondAPath != FirstAPath && SecondAPath != FirstBPath &&
        HasFileBytes(SecondAPath, SkurriBytes) && SecondAWidth && SkurriWidth && SecondAWidth->Size == SkurriWidth->Size);
    TestTrue(TEXT("Reload preserves the previous Slate face and the other profile's bytes"),
        HasFileBytes(FirstAPath, ArialBytes) && HasFileBytes(FirstBPath, MorpheusBytes));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowInvalidFontTables, "WowUnreal.Hud.InvalidFontTables",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FWowInvalidFontTables::RunTest(const FString&)
{
    FMpqManager Mpq;
    if (!OpenStockData(*this, Mpq)) return false;
    TArray<uint8> Valid;
    if (!TestTrue(TEXT("Read a valid stock TrueType face"), Mpq.ReadFile(Arial, Valid))) return false;
    const int32 HeadEntry = FindSfntEntry(Valid, "head");
    const int32 CmapEntry = FindSfntEntry(Valid, "cmap");
    const int32 PostEntry = FindSfntEntry(Valid, "post");
    if (!TestTrue(TEXT("Locate the TrueType tables to mutate"), HeadEntry >= 0 && CmapEntry >= 0 && PostEntry >= 0)) return false;
    const uint32 Cmap = ReadU32(Valid, CmapEntry + 8);
    const uint32 Post = ReadU32(Valid, PostEntry + 8);
    if (!TestTrue(TEXT("Read the cmap and post headers"), Cmap <= uint32(Valid.Num() - 4) && Post <= uint32(Valid.Num() - 4))) return false;
    const int32 Charmaps = ReadU16(Valid, Cmap + 2);
    if (!TestTrue(TEXT("The cmap has complete encoding records"), Charmaps > 0 && Cmap + 4 + Charmaps * 8 <= uint32(Valid.Num()))) return false;

    // Break the required head table without truncating the surrounding font.
    TArray<uint8> Malformed = Valid;
    FMemory::Memset(Malformed.GetData() + HeadEntry + 8, 0xff, 4);

    // Use a single Mac Roman encoding record and omit PostScript glyph names,
    // so the face still loads and FreeType cannot synthesize a Unicode cmap.
    TArray<uint8> NonUnicode = Valid;
    NonUnicode[Cmap + 2] = 0;
    NonUnicode[Cmap + 3] = 1;
    NonUnicode[Cmap + 4] = 0;
    NonUnicode[Cmap + 5] = 1;
    NonUnicode[Cmap + 6] = 0;
    NonUnicode[Cmap + 7] = 0;
    NonUnicode[Post] = 0;
    NonUnicode[Post + 1] = 3;
    NonUnicode[Post + 2] = 0;
    NonUnicode[Post + 3] = 0;

    FT_Library Library = nullptr;
    if (!TestTrue(TEXT("Initialize FreeType for the independent face probes"), FT_Init_FreeType(&Library) == 0)) return false;
    ON_SCOPE_EXIT { FT_Done_FreeType(Library); };
    FT_Face Face = nullptr;
    TestTrue(TEXT("Malformed head table fails face initialization"), FT_New_Memory_Face(Library, Malformed.GetData(), Malformed.Num(), 0, &Face) != 0);
    if (Face) FT_Done_Face(Face);
    Face = nullptr;
    if (!TestTrue(TEXT("The face with no Unicode cmap still initializes"), FT_New_Memory_Face(Library, NonUnicode.GetData(), NonUnicode.Num(), 0, &Face) == 0)) return false;
    TestTrue(TEXT("Only the Apple Roman charmap is selectable"), FT_Select_Charmap(Face, FT_ENCODING_APPLE_ROMAN) == 0 &&
        FT_Select_Charmap(Face, FT_ENCODING_UNICODE) != 0);
    FT_Done_Face(Face);

    const FString Root = NewFixtureRoot();
    ON_SCOPE_EXIT { IFileManager::Get().DeleteDirectory(*Root, false, true); };
    const FString Data = Root / TEXT("Data");
    const FString BadFile = TEXT("Fonts/MalformedHead.ttf");
    const FString NonUnicodeFile = TEXT("Fonts/AppleRoman.ttf");
    if (!TestTrue(TEXT("Stage the independent rejection cases"), WriteFixture(Data / BadFile, Malformed) &&
        WriteFixture(Data / NonUnicodeFile, NonUnicode))) return false;

    FWowFontManager Fonts;
    if (!TestTrue(TEXT("Load stock fonts for the rejection tests"), Fonts.Initialize(&Mpq, Data))) return false;
    TestFalse(TEXT("Reject a font with a malformed head table"), Fonts.TryGetFontFile(BadFile).IsSet());
    TestFalse(TEXT("Reject a valid face without a Unicode charmap"), Fonts.TryGetFontFile(NonUnicodeFile).IsSet());
    if (!TestTrue(TEXT("Replace both rejected files with valid Unicode data"), WriteFixture(Data / BadFile, Valid) &&
        WriteFixture(Data / NonUnicodeFile, Valid))) return false;
    TestTrue(TEXT("The rejected resource names can be loaded after repair"), Fonts.TryGetFontFile(BadFile).IsSet() &&
        Fonts.TryGetFontFile(NonUnicodeFile).IsSet());
    return true;
}

#endif
