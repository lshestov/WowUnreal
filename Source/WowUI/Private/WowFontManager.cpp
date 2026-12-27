#include "WowFontManager.h"
#include "WowFontMetrics.h"
#include "Algo/AnyOf.h"
#include "Hash/Blake3.h"
#include "Mpq/MpqManager.h"
#include "HAL/PlatformFilemanager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Fonts/CompositeFont.h"
#include "Styling/CoreStyle.h"

DEFINE_LOG_CATEGORY_STATIC(LogWowFont, Log, All);

FWowFontManager::FWowFontManager()
{
	// Set up the fonts directory in the project's Saved folder
	FontsDirectory = FPaths::ProjectSavedDir() / TEXT("Fonts");
}

FWowFontManager::~FWowFontManager()
{
	Shutdown();
}

namespace
{
const TCHAR* StockFonts[] = {
    TEXT("Fonts/FRIZQT__.TTF"),
    TEXT("Fonts/ARIALN.TTF"),
    TEXT("Fonts/MORPHEUS.TTF"),
    TEXT("Fonts/SKURRI.TTF")
};

bool CacheFontFile(const FString& Path, const TArray<uint8>& Bytes)
{
    IPlatformFile& Files = FPlatformFileManager::Get().GetPlatformFile();
    const auto HasExpectedBytes = [&]
    {
        TArray<uint8> Existing;
        return FFileHelper::LoadFileToArray(Existing, *Path) && Existing == Bytes;
    };
    if (Files.FileExists(*Path)) return HasExpectedBytes();

    const FString Directory = FPaths::GetPath(Path);
    if (!Files.CreateDirectoryTree(*Directory) && !Files.DirectoryExists(*Directory)) return false;

    // Slate can load the face long after we return. Publish a complete file and
    // leave it untouched, including when another process caches the same face.
    const FString Temporary = FPaths::CreateTempFilename(*Directory, TEXT("font-"));
    ON_SCOPE_EXIT { Files.DeleteFile(*Temporary); };
    return FFileHelper::SaveArrayToFile(Bytes, *Temporary) &&
        (Files.MoveFile(*Path, *Temporary) || HasExpectedBytes());
}
}

bool FWowFontManager::Initialize(FMpqManager* InMpq, const FString& InLooseDataPath)
{
    if (bInitialized) return true;
    if (!InMpq || !InMpq->IsInitialized())
    {
        UE_LOG(LogWowFont, Error, TEXT("Cannot initialize font manager: Invalid MPQ manager"));
        return false;
    }

    Mpq = InMpq;
    LooseDataPath = FPaths::ConvertRelativePathToFull(InLooseDataPath.IsEmpty() ? Mpq->GetDataPath() : InLooseDataPath);
    FPaths::NormalizeDirectoryName(LooseDataPath);
    Metrics = MakeUnique<FWowFontMetrics>();
    SetupFontMappings();
    bInitialized = true;

    for (const TCHAR* Resource : StockFonts)
    {
        if (!FindOrLoadFontFile(Resource))
            UE_LOG(LogWowFont, Warning, TEXT("Unable to load stock font %s"), Resource);
    }
    return true;
}

void FWowFontManager::Shutdown()
{
    if (bInitialized)
    {
        Metrics.Reset();
        FontMappings.Empty();
        DefaultSizes.Empty();
        AvailableFonts.Empty();
        Mpq = nullptr;
        bInitialized = false;
        UE_LOG(LogWowFont, Log, TEXT("WoW font manager shutdown"));
    }
}

FSlateFontInfo FWowFontManager::GetFont(const FString& WowFontName, float Size, EFontHinting Hinting) const
{
    const FString* Resource = FontMappings.Find(WowFontName);
    const auto Font = TryGetFontFile(Resource ? *Resource : WowFontName, Size, Hinting);
    return Font ? Font.GetValue() : GetDefaultFont(Size, Hinting);
}

TOptional<FSlateFontInfo> FWowFontManager::TryGetFontFile(const FString& ResourcePath, float Size, EFontHinting Hinting) const
{
    if (const FString* OnDisk = FindOrLoadFontFile(ResourcePath))
        return CreateFontFromFile(*OnDisk, Size, Hinting);
    return {};
}

FSlateFontInfo FWowFontManager::GetDefaultFont(float Size, EFontHinting Hinting) const
{
    // Keep fallback order deterministic even when a stock face is unavailable.
    for (const TCHAR* Resource : StockFonts)
    {
        if (const FString* OnDisk = AvailableFonts.Find(Resource))
            return CreateFontFromFile(*OnDisk, Size, Hinting);
    }
    return FCoreStyle::GetDefaultFontStyle(TEXT("Regular"), FMath::Max(1.f, Size * .75f));
}

const FString* FWowFontManager::FindOrLoadFontFile(const FString& ResourcePath) const
{
    if (!Mpq || ResourcePath.IsEmpty() || ResourcePath.Contains(TEXT(":"))) return nullptr;
    FString Path = ResourcePath;
    FPaths::NormalizeFilename(Path);
    if (!FPaths::IsRelative(Path)) return nullptr;
    TArray<FString> Parts;
    Path.ParseIntoArray(Parts, TEXT("/"));
    if (Parts.Contains(TEXT(".."))) return nullptr;
    Parts.Remove(TEXT("."));
    Path = FString::Join(Parts, TEXT("/"));
    if (Path.IsEmpty()) return nullptr;
    if (const FString* Found = AvailableFonts.Find(Path)) return Found;

    TArray<uint8> Bytes;
    bool bRead = false;
    if (Path.StartsWith(TEXT("Interface/")) || Path.StartsWith(TEXT("Fonts/")))
    {
        // The stock file layer accepts loose resources under the client and Data roots.
        for (const FString& Root : {LooseDataPath, FPaths::GetPath(LooseDataPath)})
        {
            const FString Candidate = Root / Path;
            if (FPaths::FileExists(Candidate))
            {
                bRead = FFileHelper::LoadFileToArray(Bytes, *Candidate);
                if (!bRead) return nullptr;
                break;
            }
        }
    }
    if (!bRead && !Mpq->ReadFile(Path, Bytes)) return nullptr;

    const bool bStock = Algo::AnyOf(StockFonts, [&](const TCHAR* Stock) { return Path.Equals(Stock, ESearchCase::IgnoreCase); });
    const FString Basename = FPaths::GetCleanFilename(Path);
    const FString LocalPath = FontsDirectory / TEXT("Resources") /
        LexToString(FBlake3::HashBuffer(Bytes.GetData(), Bytes.Num())) / (bStock ? Basename.ToUpper() : Basename);
    if (!Metrics->RegisterFace(LocalPath, Bytes)) return nullptr;

    if (!CacheFontFile(LocalPath, Bytes))
    {
        UE_LOG(LogWowFont, Warning, TEXT("Cannot cache UI font: %s"), *Path);
        return nullptr;
    }
    return &AvailableFonts.Add(Path, LocalPath);
}

FSlateFontInfo FWowFontManager::CreateFontFromFile(const FString& FilePath, float Size, EFontHinting Hinting) const
{
	// Create a font info using UE5.7's new API
	FSlateFontInfo FontInfo;

	// Set the size first
	// WoW specifies pixel heights; Slate font sizes are typographic points.
	FontInfo.Size = FMath::Max(1.f,Size*.75f);

	// Create a composite font with the TTF file
	TSharedPtr<FCompositeFont> CompositeFont = MakeShared<FCompositeFont>();

	FTypefaceEntry TypefaceEntry;
	FString FontName = FPaths::GetBaseFilename(FilePath);
	TypefaceEntry.Name = FName(*FontName);

	TypefaceEntry.Font = FFontData(FilePath, Hinting, EFontLoadingPolicy::LazyLoad);

	CompositeFont->DefaultTypeface.Fonts.Add(TypefaceEntry);
	// enUS MPQ fonts omit Cyrillic. Use the engine's packaged font for missing
	// glyphs so user text remains readable without replacing the WoW typeface.
	CompositeFont->FallbackTypeface.Typeface=FCoreStyle::GetDefaultFont()->DefaultTypeface;

	FontInfo.CompositeFont = CompositeFont;
	FontInfo.TypefaceFontName = FName(*FontName);

	UE_LOG(LogWowFont, Verbose, TEXT("Created font info: %s (size %.2f) from file: %s"),
		*FontName, Size, *FilePath);

	return FontInfo;
}

void FWowFontManager::SetupFontMappings()
{
	// Map common WoW font object names to TTF files
	// These are the names used in FrameXML and Lua code

	// FRIZQT__ is the main UI font used for most interface elements
	FontMappings.Add(TEXT("GameFontNormal"), TEXT("Fonts/FRIZQT__.TTF"));
	FontMappings.Add(TEXT("GameFontNormalSmall"), TEXT("Fonts/FRIZQT__.TTF"));
	FontMappings.Add(TEXT("GameFontNormalLarge"), TEXT("Fonts/FRIZQT__.TTF"));
	FontMappings.Add(TEXT("GameFontHighlight"), TEXT("Fonts/FRIZQT__.TTF"));
	FontMappings.Add(TEXT("GameFontHighlightSmall"), TEXT("Fonts/FRIZQT__.TTF"));
	FontMappings.Add(TEXT("GameFontHighlightLarge"), TEXT("Fonts/FRIZQT__.TTF"));
	FontMappings.Add(TEXT("GameFontDisable"), TEXT("Fonts/FRIZQT__.TTF"));
	FontMappings.Add(TEXT("GameFontDisableSmall"), TEXT("Fonts/FRIZQT__.TTF"));
	FontMappings.Add(TEXT("GameFontWhite"), TEXT("Fonts/FRIZQT__.TTF"));
	FontMappings.Add(TEXT("GameFontRed"), TEXT("Fonts/FRIZQT__.TTF"));
	FontMappings.Add(TEXT("GameFontGreen"), TEXT("Fonts/FRIZQT__.TTF"));
	FontMappings.Add(TEXT("SystemFont"), TEXT("Fonts/FRIZQT__.TTF"));

	// ARIALN for smaller text and tooltips
	FontMappings.Add(TEXT("GameTooltipText"), TEXT("Fonts/ARIALN.TTF"));
	FontMappings.Add(TEXT("GameTooltipTextSmall"), TEXT("Fonts/ARIALN.TTF"));
	FontMappings.Add(TEXT("TooltipFont"), TEXT("Fonts/ARIALN.TTF"));
	FontMappings.Add(TEXT("QuestFont"), TEXT("Fonts/ARIALN.TTF"));
	FontMappings.Add(TEXT("QuestFontNormalSmall"), TEXT("Fonts/ARIALN.TTF"));

	// MORPHEUS for headers and titles
	FontMappings.Add(TEXT("GameFontNormalHuge"), TEXT("Fonts/MORPHEUS.TTF"));
	FontMappings.Add(TEXT("GameFontHighlightHuge"), TEXT("Fonts/MORPHEUS.TTF"));
	FontMappings.Add(TEXT("ErrorFont"), TEXT("Fonts/MORPHEUS.TTF"));
	FontMappings.Add(TEXT("ZoneTextFont"), TEXT("Fonts/MORPHEUS.TTF"));
	FontMappings.Add(TEXT("SubZoneTextFont"), TEXT("Fonts/MORPHEUS.TTF"));

	// SKURRI for combat text and special effects
	FontMappings.Add(TEXT("CombatTextFont"), TEXT("Fonts/SKURRI.TTF"));
	FontMappings.Add(TEXT("ChatFont"), TEXT("Fonts/SKURRI.TTF"));

	UE_LOG(LogWowFont, Log, TEXT("Set up %d font mappings"), FontMappings.Num());
}

void FWowFontManager::RegisterFontMapping(const FString& WowFontName, const FString& InheritsFrom, int32 DefaultSize, const FString& FontFile)
{
	if (!bInitialized)
	{
		UE_LOG(LogWowFont, Warning, TEXT("Cannot register font mapping: font manager not initialized"));
		return;
	}

	if (DefaultSize > 0 && !FontFile.IsEmpty() && FindOrLoadFontFile(FontFile))
	{
		DefaultSizes.Add(WowFontName, DefaultSize);
		FontMappings.Add(WowFontName, FontFile);
		return;
	}

	// A derived font without its own available file keeps the parent's face.
	const bool bNamedFont = FontMappings.Contains(FontFile);
	const FString& ParentName = bNamedFont ? FontFile : InheritsFrom;
	const bool bSizeOverride = DefaultSize > 0 && (FontFile.IsEmpty() || bNamedFont);
	DefaultSizes.Add(WowFontName, bSizeOverride ? DefaultSize : GetFontSize(ParentName));
	if (!ParentName.IsEmpty())
	{
		const FString* ParentTtf = FontMappings.Find(ParentName);
		if (ParentTtf)
		{
			UE_LOG(LogWowFont, Verbose, TEXT("Registered font mapping: %s -> %s (inherited from %s)"),
				*WowFontName, **ParentTtf, *ParentName);
			const FString ParentFile = *ParentTtf;
			FontMappings.Add(WowFontName, ParentFile);
		}
		else
		{
			// Parent not found, use default font
			FontMappings.Add(WowFontName, TEXT("Fonts/FRIZQT__.TTF"));
			UE_LOG(LogWowFont, Warning, TEXT("Font %s inherits from unknown font %s, using default"),
				*WowFontName, *ParentName);
		}
	}
	else
	{
		// No inheritance, use default font
		FontMappings.Add(WowFontName, TEXT("Fonts/FRIZQT__.TTF"));
		UE_LOG(LogWowFont, Verbose, TEXT("Registered font mapping: %s -> FRIZQT__.TTF (no inheritance)"), *WowFontName);
	}
}
