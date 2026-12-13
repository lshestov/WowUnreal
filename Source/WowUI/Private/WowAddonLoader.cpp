#include "WowAddonLoader.h"
#include "Mpq/MpqManager.h"
#include "WowLuaVM.h"
#include "WowFrameXmlParser.h"
#include "WowSavedVariables.h"
#include "WowFrameManager.h"
#include "WowEventSystem.h"
#include "WowConnectionManager.h"
#include "LuaApi/LuaApiRegistry.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "HAL/FileManager.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#endif

DEFINE_LOG_CATEGORY_STATIC(LogWowAddon, Log, All);

namespace WowLuaApi
{
	void MarkAddonLoaded(const FString& AddonName);
}

namespace
{
TSet<FString> LoadedAddonNames;

FString NormalizeWowPath(const FString& InPath)
{
	FString Normalized = InPath;
	Normalized.ReplaceInline(TEXT("/"), TEXT("\\"));

	while (Normalized.Contains(TEXT("\\\\")))
	{
		Normalized.ReplaceInline(TEXT("\\\\"), TEXT("\\"));
	}

	TArray<FString> Segments;
	Normalized.ParseIntoArray(Segments, TEXT("\\"), true);

	TArray<FString> CleanSegments;
	for (const FString& Segment : Segments)
	{
		if (Segment.IsEmpty() || Segment == TEXT("."))
		{
			continue;
		}

		if (Segment == TEXT(".."))
		{
			if (CleanSegments.Num() > 0)
			{
				CleanSegments.Pop();
			}
			continue;
		}

		CleanSegments.Add(Segment);
	}

	return FString::Join(CleanSegments, TEXT("\\"));
}

FString GetWowDirectory(const FString& InPath)
{
	const FString Normalized = NormalizeWowPath(InPath);
	int32 SlashIndex = INDEX_NONE;
	if (Normalized.FindLastChar(TEXT('\\'), SlashIndex))
	{
		return Normalized.Left(SlashIndex + 1);
	}

	return FString();
}

FString ResolveWowPath(const FString& BaseDirectory, const FString& RelativePath)
{
	const FString Candidate = NormalizeWowPath(RelativePath);
	if (Candidate.StartsWith(TEXT("Interface\\"), ESearchCase::IgnoreCase))
	{
		return Candidate;
	}

	// A leading ".." only has meaning relative to the file that contains the include.
	const FString Resolved = NormalizeWowPath(BaseDirectory + RelativePath);
	return Resolved.StartsWith(TEXT("Interface\\"), ESearchCase::IgnoreCase) ? Resolved : FString();
}

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowAddonRelativePathTest, "WowUnreal.Hud.AddonRelativePaths",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FWowAddonRelativePathTest::RunTest(const FString&)
{
	const FString Base = TEXT("Interface\\AddOns\\Blizzard_GuildBankUI\\");
	TestEqual(TEXT("Stock shared include"), ResolveWowPath(Base, TEXT("..\\..\\FrameXML\\UIPanelTemplates.xml")),
		FString(TEXT("Interface\\FrameXML\\UIPanelTemplates.xml")));
	TestEqual(TEXT("Local script"), ResolveWowPath(Base + TEXT("Views\\"), TEXT("../Bank.lua")), Base + TEXT("Bank.lua"));
	TestEqual(TEXT("Rooted include"), ResolveWowPath(Base, TEXT("Interface/FrameXML/ItemButtonTemplate.xml")),
		FString(TEXT("Interface\\FrameXML\\ItemButtonTemplate.xml")));
	TestTrue(TEXT("No loose file outside Interface"), ResolveWowPath(Base, TEXT("../../../Outside.lua")).IsEmpty());
	return true;
}
#endif

struct FAddonFiles
{
	FMpqManager* Mpq;
	FString LooseRoot;

	bool IsValid() const { return Mpq || !LooseRoot.IsEmpty(); }
};

FAddonFiles AddonFilesFromMpq(FMpqManager* Mpq)
{
	return {Mpq, Mpq ? Mpq->GetDataPath() : FString()};
}

bool TryReadWowFile(const FAddonFiles& Files, const FString& InPath, TArray<uint8>& OutData)
{
	if (!Files.IsValid() || InPath.IsEmpty())
	{
		return false;
	}

	TArray<FString> Candidates;
	const FString Normalized = NormalizeWowPath(InPath);
	Candidates.AddUnique(Normalized);
	Candidates.AddUnique(Normalized.ToLower());
	Candidates.AddUnique(Normalized.Replace(TEXT("\\"), TEXT("/")));
	Candidates.AddUnique(Normalized.ToLower().Replace(TEXT("\\"), TEXT("/")));

	for (const FString& Candidate : Candidates)
	{
		if (Files.Mpq && Files.Mpq->ReadFile(Candidate, OutData))
		{
			return true;
		}
	}

	for (const FString& Candidate : Candidates)
	{
		const FString FileSystemPath = FPaths::Combine(Files.LooseRoot, Candidate.Replace(TEXT("\\"), TEXT("/")));
		if (FPaths::FileExists(FileSystemPath) && FFileHelper::LoadFileToArray(OutData, *FileSystemPath))
		{
			return true;
		}
	}

	return false;
}

bool IsAddonLoaded(const FString& AddonName)
{
	return LoadedAddonNames.Contains(AddonName.ToLower());
}

void MarkAddonLoadedInternal(const FString& AddonName)
{
	LoadedAddonNames.Add(AddonName.ToLower());
	WowLuaApi::MarkAddonLoaded(AddonName);
}

bool ProcessXmlDirectivesRecursive(
	const FString& XmlPath,
	const FAddonFiles& Files,
	FWowLuaVM* LuaVM,
	FWowFrameManager* FrameManager,
	TSet<FString>& VisitedXmlFiles)
{
	FString NormalizedXmlPath = NormalizeWowPath(XmlPath);
    // Stock addons use unqualified common FrameXML includes (for example the
    // inspect window's PVPFrameTemplates.xml). Resolve that shared search root
    // only after checking the addon-local file, preserving local overrides.
    TArray<FString> Parts; NormalizedXmlPath.ParseIntoArray(Parts,TEXT("\\"),true);
    if(Files.Mpq && Parts.Num()==4 && Parts[0].Equals(TEXT("Interface"),ESearchCase::IgnoreCase) && Parts[1].Equals(TEXT("AddOns"),ESearchCase::IgnoreCase)
        && !Files.Mpq->FileExists(NormalizedXmlPath) && !IFileManager::Get().FileExists(*FPaths::Combine(Files.LooseRoot,NormalizedXmlPath.Replace(TEXT("\\"),TEXT("/")))))
    {
        const FString Common=TEXT("Interface\\FrameXML\\")+Parts[3]; if(Files.Mpq->FileExists(Common)) NormalizedXmlPath=Common;
    }
	const FString VisitKey = NormalizedXmlPath.ToLower();
	if (VisitedXmlFiles.Contains(VisitKey))
	{
		UE_LOG(LogWowAddon, Verbose, TEXT("Skipping already processed addon XML include: %s"), *NormalizedXmlPath);
		return true;
	}

	VisitedXmlFiles.Add(VisitKey);

	TArray<uint8> FileData;
	if (!TryReadWowFile(Files, NormalizedXmlPath, FileData))
	{
		UE_LOG(LogWowAddon, Warning, TEXT("  Could not load: %s"), *NormalizedXmlPath);
		return false;
	}

	const FString BaseDirectory = GetWowDirectory(NormalizedXmlPath);
	const TArray<FWowXmlDirective> Directives = FWowFrameXmlParser::ParseXml(FileData, NormalizedXmlPath);

	for (const FWowXmlDirective& Dir : Directives)
	{
		switch (Dir.Type)
		{
		case FWowXmlDirective::EType::Script:
			if (!Dir.FilePath.IsEmpty())
			{
				const FString ScriptPath = ResolveWowPath(BaseDirectory, Dir.FilePath);
				TArray<uint8> ScriptData;
				if (TryReadWowFile(Files, ScriptPath, ScriptData))
				{
					LuaVM->ExecuteBuffer(ScriptData, ScriptPath);
				}
				else
				{
					UE_LOG(LogWowAddon, Warning, TEXT("  Could not load script: %s"), *ScriptPath);
				}
			}
			else if(!Dir.ScriptCode.IsEmpty()) LuaVM->ExecuteString(Dir.ScriptCode,NormalizedXmlPath+TEXT(":inline"));
			break;

		case FWowXmlDirective::EType::Include:
			if (!Dir.FilePath.IsEmpty())
			{
				ProcessXmlDirectivesRecursive(ResolveWowPath(BaseDirectory, Dir.FilePath), Files, LuaVM, FrameManager, VisitedXmlFiles);
			}
			break;

		case FWowXmlDirective::EType::Frame:
			if (FrameManager)
			{
				FrameManager->CreateFrame(Dir.FrameDef);
			}
			break;

		case FWowXmlDirective::EType::Texture:
            if(FrameManager) FrameManager->LoadTextureDefinition(Dir.TextureDef,Dir.TextureParent);
            break;
		case FWowXmlDirective::EType::FontStringTemplate:
			if (FrameManager) FrameManager->RegisterFontStringTemplate(Dir.FontStringDef);
			break;
        case FWowXmlDirective::EType::Font:
            FWowEventSystem::RegisterFontDefinition(LuaVM,FrameManager?FrameManager->GetFontManager():nullptr,Dir);
			break;
		}
	}

	return true;
}

bool LoadAddonInternal(
	const FString& AddonName,
	const FAddonFiles& Files,
	FWowLuaVM* LuaVM,
	FWowFrameManager* FrameManager,
	FWowEventSystem* EventSystem,
	TSet<FString>& LoadingStack);
}

// Well-known Blizzard addon names from WoW 3.3.5 (those shipped inside MPQ)
static const char* BlizzardAddons[] =
{
	"Blizzard_AchievementUI",
	"Blizzard_ArenaUI",
	"Blizzard_AuctionUI",
	"Blizzard_BarbershopUI",
	"Blizzard_BattlefieldMinimap",
	"Blizzard_BindingUI",
	"Blizzard_Calendar",
	"Blizzard_CombatLog",
	"Blizzard_CombatText",
	"Blizzard_DebugTools",
	"Blizzard_GlyphUI",
	"Blizzard_GMChatUI",
	"Blizzard_GMSurveyUI",
	"Blizzard_GuildBankUI",
	"Blizzard_InspectUI",
	"Blizzard_ItemSocketingUI",
	"Blizzard_MacroUI",
	"Blizzard_RaidUI",
	"Blizzard_TalentUI",
	"Blizzard_TimeManager",
	"Blizzard_TokenUI",
	"Blizzard_TradeSkillUI",
	"Blizzard_TrainerUI",
	nullptr
};

FWowTocData FWowAddonLoader::ParseToc(const TArray<uint8>& Data)
{
	FWowTocData Toc;

	FString Content;
	if (Data.Num() >= 3 && Data[0] == 0xEF && Data[1] == 0xBB && Data[2] == 0xBF)
	{
		FUTF8ToTCHAR Conv((const ANSICHAR*)Data.GetData() + 3, Data.Num() - 3);
		Content = FString(Conv.Length(), Conv.Get());
	}
	else
	{
		FUTF8ToTCHAR Conv((const ANSICHAR*)Data.GetData(), Data.Num());
		Content = FString(Conv.Length(), Conv.Get());
	}

	TArray<FString> Lines;
	Content.ParseIntoArrayLines(Lines);

	for (const FString& Line : Lines)
	{
		FString Trimmed = Line.TrimStartAndEnd();
		if (Trimmed.IsEmpty())
		{
			continue;
		}

		// Metadata line: ## Key: Value
		if (Trimmed.StartsWith(TEXT("##")))
		{
			FString MetaLine = Trimmed.Mid(2).TrimStartAndEnd();
			FString Key, Value;
			if (MetaLine.Split(TEXT(":"), &Key, &Value))
			{
				Key = Key.TrimStartAndEnd();
				Value = Value.TrimStartAndEnd();

				if (Key.Equals(TEXT("Title"), ESearchCase::IgnoreCase))
				{
					Toc.Title = Value;
				}
				else if (Key.Equals(TEXT("Notes"), ESearchCase::IgnoreCase))
				{
					Toc.Notes = Value;
				}
				else if (Key.Equals(TEXT("Author"), ESearchCase::IgnoreCase))
				{
					Toc.Author = Value;
				}
				else if (Key.Equals(TEXT("Version"), ESearchCase::IgnoreCase))
				{
					Toc.Version = Value;
				}
				else if (Key.Equals(TEXT("Interface"), ESearchCase::IgnoreCase))
				{
					Toc.Interface = FCString::Atoi(*Value);
				}
				else if (Key.Equals(TEXT("RequiredDeps"), ESearchCase::IgnoreCase) ||
				         Key.Equals(TEXT("Dependencies"), ESearchCase::IgnoreCase))
				{
					Value.ParseIntoArray(Toc.RequiredDeps, TEXT(","));
					for (FString& Dep : Toc.RequiredDeps)
					{
						Dep = Dep.TrimStartAndEnd();
					}
				}
				else if (Key.Equals(TEXT("OptionalDeps"), ESearchCase::IgnoreCase))
				{
					Value.ParseIntoArray(Toc.OptionalDeps, TEXT(","));
					for (FString& Dep : Toc.OptionalDeps)
					{
						Dep = Dep.TrimStartAndEnd();
					}
				}
				else if (Key.Equals(TEXT("SavedVariables"), ESearchCase::IgnoreCase))
				{
					Value.ParseIntoArray(Toc.SavedVariables, TEXT(","));
					for (FString& SV : Toc.SavedVariables)
					{
						SV = SV.TrimStartAndEnd();
					}
				}
				else if (Key.Equals(TEXT("SavedVariablesPerCharacter"), ESearchCase::IgnoreCase))
				{
					Value.ParseIntoArray(Toc.SavedVariablesPerCharacter, TEXT(","));
					for (FString& SV : Toc.SavedVariablesPerCharacter)
					{
						SV = SV.TrimStartAndEnd();
					}
				}
				else if (Key.Equals(TEXT("LoadOnDemand"), ESearchCase::IgnoreCase))
				{
					Toc.bLoadOnDemand = Value.Equals(TEXT("1")) || Value.Equals(TEXT("true"), ESearchCase::IgnoreCase);
				}
				else if (Key.Equals(TEXT("Disabled"), ESearchCase::IgnoreCase))
				{
					Toc.bDisabled = Value.Equals(TEXT("1")) || Value.Equals(TEXT("true"), ESearchCase::IgnoreCase);
				}
			}
			continue;
		}

		// Comment lines starting with # (but not ##)
		if (Trimmed.StartsWith(TEXT("#")))
		{
			continue;
		}

		// File entry - normalize path separators
		FString FilePath = Trimmed.Replace(TEXT("/"), TEXT("\\"));
		Toc.Files.Add(FilePath);
	}

	return Toc;
}

namespace
{
TArray<FString> DiscoverAddonsInternal(const FAddonFiles& Files)
{
	TArray<FString> AddonNames;

	if (!Files.IsValid())
	{
		return AddonNames;
	}

	// Check filesystem for addon directories
	FString AddOnsPath = FPaths::Combine(Files.LooseRoot, TEXT("Interface"), TEXT("AddOns"));
	IFileManager& FM = IFileManager::Get();

	TArray<FString> Directories;
	FM.FindFiles(Directories, *FPaths::Combine(AddOnsPath, TEXT("*")), false, true);

	for (const FString& Dir : Directories)
	{
		FString AddonName = FPaths::GetCleanFilename(Dir);
		// Verify a .toc file exists
		FString TocPath = FString::Printf(TEXT("Interface\\AddOns\\%s\\%s.toc"), *AddonName, *AddonName);
		TArray<uint8> IgnoredData;
		if (TryReadWowFile(Files, TocPath, IgnoredData) || FM.FileExists(*FPaths::Combine(AddOnsPath, AddonName, AddonName + TEXT(".toc"))))
		{
			AddonNames.AddUnique(AddonName);
		}
	}

	// Check well-known Blizzard addons from MPQ
	for (int32 i = 0; BlizzardAddons[i]; i++)
	{
		FString Name = UTF8_TO_TCHAR(BlizzardAddons[i]);
		if (AddonNames.Contains(Name)) continue;

		FString TocPath = FString::Printf(TEXT("Interface\\AddOns\\%s\\%s.toc"), *Name, *Name);
		TArray<uint8> IgnoredData;
		if (TryReadWowFile(Files, TocPath, IgnoredData))
		{
			AddonNames.AddUnique(Name);
		}
	}

	UE_LOG(LogWowAddon, Log, TEXT("Discovered %d addons"), AddonNames.Num());
	return AddonNames;
}
}

TArray<FString> FWowAddonLoader::DiscoverAddons(FMpqManager* Mpq)
{
	return DiscoverAddonsInternal(AddonFilesFromMpq(Mpq));
}

TArray<FString> FWowAddonLoader::ResolveLoadOrder(FMpqManager* Mpq, const TArray<FString>& AddonNames)
{
	if (!Mpq) return AddonNames;
	const FAddonFiles Files = AddonFilesFromMpq(Mpq);

	// Parse all TOC files to build dependency graph
	TMap<FString, FWowTocData> TocMap;
	for (const FString& Name : AddonNames)
	{
		FString TocPath = FString::Printf(TEXT("Interface\\AddOns\\%s\\%s.toc"), *Name, *Name);
		TArray<uint8> TocData;

		if (TryReadWowFile(Files, TocPath, TocData))
		{
			TocMap.Add(Name, ParseToc(TocData));
		}
	}

	// Topological sort using Kahn's algorithm
	TSet<FString> Available(AddonNames);
	TMap<FString, TSet<FString>> InDeps; // addon -> set of unresolved required dependencies

	for (const FString& Name : AddonNames)
	{
		FWowTocData* Toc = TocMap.Find(Name);
		if (!Toc) continue;
		if (Toc->bDisabled || Toc->bLoadOnDemand) continue;

		TSet<FString>& Deps = InDeps.FindOrAdd(Name);
		for (const FString& Dep : Toc->RequiredDeps)
		{
			if (Available.Contains(Dep) && Dep != Name)
			{
				Deps.Add(Dep);
			}
		}
		// Optional deps: if available, add as soft dependency for ordering
		for (const FString& Dep : Toc->OptionalDeps)
		{
			if (Available.Contains(Dep) && Dep != Name)
			{
				Deps.Add(Dep);
			}
		}
	}

	TArray<FString> Sorted;
	TSet<FString> Visited;

	// Repeatedly find addons with no unresolved deps
	while (Sorted.Num() < AddonNames.Num())
	{
		bool bProgress = false;

		for (const FString& Name : AddonNames)
		{
			if (Visited.Contains(Name)) continue;

			FWowTocData* Toc = TocMap.Find(Name);
			if (Toc && (Toc->bDisabled || Toc->bLoadOnDemand))
			{
				Visited.Add(Name);
				continue;
			}

			TSet<FString>* Deps = InDeps.Find(Name);
			bool bReady = true;
			if (Deps)
			{
				for (const FString& Dep : *Deps)
				{
					if (!Visited.Contains(Dep))
					{
						bReady = false;
						break;
					}
				}
			}

			if (bReady)
			{
				Sorted.Add(Name);
				Visited.Add(Name);
				bProgress = true;
			}
		}

		if (!bProgress)
		{
			// Circular dependency or missing deps — add remaining addons
			for (const FString& Name : AddonNames)
			{
				if (!Visited.Contains(Name))
				{
					FWowTocData* Toc = TocMap.Find(Name);
					if (Toc && !Toc->bDisabled && !Toc->bLoadOnDemand)
					{
						UE_LOG(LogWowAddon, Warning, TEXT("Unresolved deps for addon: %s"), *Name);
						Sorted.Add(Name);
					}
					Visited.Add(Name);
				}
			}
			break;
		}
	}

	UE_LOG(LogWowAddon, Log, TEXT("Resolved load order for %d addons"), Sorted.Num());
	return Sorted;
}

bool FWowAddonLoader::LoadAddon(const FString& AddonName, FMpqManager* Mpq, FWowLuaVM* LuaVM,
	FWowFrameManager* FrameManager, FWowEventSystem* EventSystem)
{
	TSet<FString> LoadingStack;
	return LoadAddonInternal(AddonName, AddonFilesFromMpq(Mpq), LuaVM, FrameManager, EventSystem, LoadingStack);
}

namespace
{
bool LoadAddonInternal(
	const FString& AddonName,
	const FAddonFiles& Files,
	FWowLuaVM* LuaVM,
	FWowFrameManager* FrameManager,
	FWowEventSystem* EventSystem,
	TSet<FString>& LoadingStack)
{
	if (!Files.IsValid() || !LuaVM)
	{
		UE_LOG(LogWowAddon, Error, TEXT("LoadAddon %s: missing addon files or Lua VM"), *AddonName);
		return false;
	}

    if (AddonName.IsEmpty() || AddonName.Contains(TEXT("/")) || AddonName.Contains(TEXT("\\"))
        || AddonName.Contains(TEXT(":")) || AddonName == TEXT(".") || AddonName == TEXT("..")) return false;
    const auto* Context = WowLuaApi::GetContext(LuaVM->GetState());
    const auto* RealmRules = Context && Context->ConnectionManager
        ? &Context->ConnectionManager->PacketHandler.RealmAddonRules : nullptr;
    if (RealmRules && RealmRules->IsAwaitingReply()) return false;

	const FString LoadingKey = AddonName.ToLower();
	if (IsAddonLoaded(AddonName))
	{
		return true;
	}

	if (LoadingStack.Contains(LoadingKey))
	{
		UE_LOG(LogWowAddon, Warning, TEXT("Circular addon dependency detected while loading %s"), *AddonName);
		return false;
	}

	LoadingStack.Add(LoadingKey);

	// Read the TOC file
	FString TocPath = FString::Printf(TEXT("Interface\\AddOns\\%s\\%s.toc"), *AddonName, *AddonName);
	TArray<uint8> TocData;

	if (!TryReadWowFile(Files, TocPath, TocData))
	{
		UE_LOG(LogWowAddon, Warning, TEXT("Could not find TOC for addon: %s"), *AddonName);
		LoadingStack.Remove(LoadingKey);
		return false;
	}

	FWowTocData Toc = FWowAddonLoader::ParseToc(TocData);

    if (RealmRules && RealmRules->HasRestrictions())
    {
        if (RealmRules->IsBanned(AddonName, Toc.Version))
        {
            LoadingStack.Remove(LoadingKey);
            return false;
        }
        // File lookup is case-insensitive. Compare the installed module spelling as well.
        for (const FString& Installed : DiscoverAddonsInternal(Files))
        {
            if (Installed.Equals(AddonName, ESearchCase::IgnoreCase) && !Installed.Equals(AddonName, ESearchCase::CaseSensitive)
                && RealmRules->IsBanned(Installed, Toc.Version))
            {
                LoadingStack.Remove(LoadingKey);
                return false;
            }
        }
    }

	if (Toc.bDisabled)
	{
		UE_LOG(LogWowAddon, Log, TEXT("Addon %s is disabled, skipping"), *AddonName);
		LoadingStack.Remove(LoadingKey);
		return false;
	}

	for (const FString& Dep : Toc.RequiredDeps)
	{
		if (Dep.IsEmpty())
		{
			continue;
		}

		if (!LoadAddonInternal(Dep, Files, LuaVM, FrameManager, EventSystem, LoadingStack))
		{
			UE_LOG(LogWowAddon, Warning, TEXT("Required dependency %s for addon %s failed to load"), *Dep, *AddonName);
			LoadingStack.Remove(LoadingKey);
			return false;
		}
	}

	for (const FString& Dep : Toc.OptionalDeps)
	{
		if (Dep.IsEmpty() || IsAddonLoaded(Dep))
		{
			continue;
		}

		LoadAddonInternal(Dep, Files, LuaVM, FrameManager, EventSystem, LoadingStack);
	}

	UE_LOG(LogWowAddon, Log, TEXT("Loading addon: %s (%s) - %d files"), *AddonName, *Toc.Title, Toc.Files.Num());

	// Load saved variables before addon code runs
	FWowSavedVariables::LoadForAddon(LuaVM->GetState(), AddonName, Toc);
	FWowSavedVariables::RegisterAddon(AddonName, Toc);

	FString BasePath = FString::Printf(TEXT("Interface\\AddOns\\%s\\"), *AddonName);
	TSet<FString> VisitedXmlFiles;
	if (EventSystem)
	{
		EventSystem->BeginOnLoadBatch();
	}

	for (const FString& File : Toc.Files)
	{
		const FString FullPath = ResolveWowPath(BasePath, File);
		TArray<uint8> FileData;
		const bool bLoaded = TryReadWowFile(Files, FullPath, FileData);

		if (!bLoaded)
		{
			UE_LOG(LogWowAddon, Warning, TEXT("  Could not load: %s"), *FullPath);
			continue;
		}

		if (File.EndsWith(TEXT(".lua"), ESearchCase::IgnoreCase))
		{
			LuaVM->ExecuteBuffer(FileData, FullPath);
		}
		else if (File.EndsWith(TEXT(".xml"), ESearchCase::IgnoreCase))
		{
			ProcessXmlDirectivesRecursive(FullPath, Files, LuaVM, FrameManager, VisitedXmlFiles);
		}
	}

	if (EventSystem)
	{
		const double Started=FPlatformTime::Seconds();
		EventSystem->EndOnLoadBatch();
		UE_LOG(LogWowAddon,Log,TEXT("Addon %s OnLoad batch: %.1f ms"),*AddonName,(FPlatformTime::Seconds()-Started)*1000);
	}

    if (AddonName.Equals(TEXT("Blizzard_Calendar"), ESearchCase::IgnoreCase))
        WowLuaApi::InstallCalendarMenus(*LuaVM);
    if (AddonName.Equals(TEXT("Blizzard_GuildBankUI"), ESearchCase::IgnoreCase))
        WowLuaApi::InstallGuildBankPanel(*LuaVM);

	MarkAddonLoadedInternal(AddonName);
	if (EventSystem)
	{
		EventSystem->FireEvent(TEXT("ADDON_LOADED"), { AddonName });
	}

	LoadingStack.Remove(LoadingKey);
	UE_LOG(LogWowAddon, Log, TEXT("Addon %s loaded successfully"), *AddonName);
	return true;
}
} // namespace

#if WITH_DEV_AUTOMATION_TESTS
bool LoadLooseAddonForAutomation(const FString& AddonName, const FString& Root, FWowLuaVM& Lua)
{
	TSet<FString> LoadingStack;
	return LoadAddonInternal(AddonName, {nullptr, Root}, &Lua, nullptr, nullptr, LoadingStack);
}
#endif

void FWowAddonLoader::LoadAllAddons(FMpqManager* Mpq, FWowLuaVM* LuaVM,
	FWowFrameManager* FrameManager, FWowEventSystem* EventSystem)
{
	if (!Mpq || !LuaVM)
	{
		UE_LOG(LogWowAddon, Error, TEXT("LoadAllAddons: null MPQ or Lua VM"));
		return;
	}

	TArray<FString> Discovered = DiscoverAddons(Mpq);
	TArray<FString> Ordered = ResolveLoadOrder(Mpq, Discovered);
	LoadedAddonNames.Reset();

	int32 Loaded = 0;
	for (const FString& AddonName : Ordered)
	{
		if (LoadAddon(AddonName, Mpq, LuaVM, FrameManager, EventSystem))
		{
			Loaded++;
		}
	}

	UE_LOG(LogWowAddon, Log, TEXT("Loaded %d/%d addons"), Loaded, Ordered.Num());
}
