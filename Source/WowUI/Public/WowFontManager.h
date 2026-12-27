#pragma once
#include "CoreMinimal.h"
#include "Fonts/CompositeFont.h"
#include "Fonts/SlateFontInfo.h"

class FMpqManager;
class FWowFontMetrics;

/**
 * Resolves FrameXML font names and loads fonts from the game archives or loose addon files.
 */
class WOWUI_API FWowFontManager
{
public:
	FWowFontManager();
	~FWowFontManager();

	/** Initialize the font manager and load the stock UI faces. */
	bool Initialize(FMpqManager* InMpq, const FString& InLooseDataPath = FString());

	/** Shutdown and cleanup */
	void Shutdown();

	/** Get a font info for a WoW font name and size */
	FSlateFontInfo GetFont(const FString& WowFontName, float Size = 12, EFontHinting Hinting = EFontHinting::Default) const;

	/** Load a font by resource path, without falling back to another face. */
	TOptional<FSlateFontInfo> TryGetFontFile(const FString& ResourcePath, float Size = 12,
		EFontHinting Hinting = EFontHinting::Default) const;

	/** Get the default UI font */
	FSlateFontInfo GetDefaultFont(float Size = 12, EFontHinting Hinting = EFontHinting::Default) const;

	/** Register a WoW font name mapping from FrameXML */
	void RegisterFontMapping(const FString& WowFontName, const FString& InheritsFrom, int32 DefaultSize, const FString& FontFile = FString());
	int32 GetFontSize(const FString& Name) const { const auto* Size=DefaultSizes.Find(Name); return Size?*Size:Name.Contains(TEXT("Small"))?10:12; }

	/** Check if fonts are available */
	bool IsInitialized() const { return bInitialized; }
	FWowFontMetrics* GetMetrics() const { return Metrics.Get(); }

private:
	const FString* FindOrLoadFontFile(const FString& ResourcePath) const;

	/** Create a font info from a local TTF file path */
	FSlateFontInfo CreateFontFromFile(const FString& FilePath, float Size, EFontHinting Hinting) const;

	/** Set up the default WoW font mappings */
	void SetupFontMappings();

	// Font mappings from WoW font names to TTF file names
	TMap<FString, FString> FontMappings;
	TMap<FString,int32> DefaultSizes;

	// Directory where fonts are extracted
	FString FontsDirectory;

	// Validated runtime paths, keyed by complete game-relative resource path.
	mutable TMap<FString, FString> AvailableFonts;
	FMpqManager* Mpq = nullptr;
	FString LooseDataPath;

	TUniquePtr<FWowFontMetrics> Metrics;
	bool bInitialized = false;
};
