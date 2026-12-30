#include "Formats/Dbc/DbcStore.h"
#include "Mpq/MpqManager.h"
#include <initializer_list>

DEFINE_LOG_CATEGORY_STATIC(LogDbcStore, Log, All);

FDbcStore& FDbcStore::Get()
{
    static FDbcStore Instance;
    return Instance;
}

int32 FDbcStore::FFaction::BaseFor(uint8 Race,uint8 Class) const
{
    if(Race<1 || Race>32 || Class<1 || Class>32) return 0;
    const uint32 RaceMask=1u<<(Race-1),ClassMask=1u<<(Class-1);
    for(int32 I=0;I<4;++I)
        if(((Races[I]&RaceMask) || (!Races[I] && Classes[I])) && (!Classes[I] || (Classes[I]&ClassMask))) return Base[I];
    return 0;
}

const FDbcStore::FCreatureReactionSounds* FDbcStore::CreatureReactionSounds(uint32 DisplayId) const
{
    const auto* Display = CreatureDisplayInfoDbc.GetById(DisplayId);
    if (!Display) return nullptr;
    if (const auto* Override = CreatureSounds.Find(Display->SoundID)) return Override;
    const auto* Model = CreatureModelDataDbc.GetById(Display->ModelID);
    return Model ? CreatureSounds.Find(Model->SoundDataID) : nullptr;
}

static bool TryLoadSingleDbc(FMpqManager& Mpq, const TCHAR* DbcPath, FDbcParser& OutParser)
{
    TArray<uint8> Data;
    if (!Mpq.ReadFile(DbcPath, Data))
    {
        return false;
    }
    if (!OutParser.Parse(Data))
    {
        return false;
    }
    return true;
}

static bool LoadSingleDbc(FMpqManager& Mpq, const TCHAR* DbcPath, FDbcParser& OutParser)
{
    if (!TryLoadSingleDbc(Mpq, DbcPath, OutParser))
    {
        UE_LOG(LogDbcStore, Warning, TEXT("Failed to load %s"), DbcPath);
        return false;
    }

    return true;
}

static bool LoadOptionalAtlasDbc(FMpqManager& Mpq, const TCHAR* Path, FDbcParser& Parser)
{
    // Original build-12340 clients use the fixed character-atlas layout.
    // Accept supplied layout extensions, but still report corrupt present files.
    if (!Mpq.FileExists(Path))
    {
        UE_LOG(LogDbcStore, Log, TEXT("Optional %s absent; using the built-in WotLK character atlas layout"), Path);
        return false;
    }
    return LoadSingleDbc(Mpq, Path, Parser);
}

static bool LoadSingleDbcAny(FMpqManager& Mpq, std::initializer_list<const TCHAR*> Paths, FDbcParser& OutParser, FString& OutLoadedPath)
{
    for (const TCHAR* Path : Paths)
    {
        if (TryLoadSingleDbc(Mpq, Path, OutParser))
        {
            OutLoadedPath = Path;
            return true;
        }
    }

    FString Attempted;
    bool bFirst = true;
    for (const TCHAR* Path : Paths)
    {
        if (!bFirst)
        {
            Attempted += TEXT(", ");
        }
        Attempted += Path;
        bFirst = false;
    }

    UE_LOG(LogDbcStore, Warning, TEXT("Failed to load any of: %s"), *Attempted);
    return false;
}

bool FDbcStore::LoadAll(FMpqManager& Mpq)
{
    // Load Tier 1 (Essential) DBC tables for initial world display
    FDbcParser Parser;
    int32 Loaded = 0;

    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\Map.dbc"), Parser))
    {
        MapDbc.Load(Parser);
        ++Loaded;

        // Debug: print first 3 map entries
        for (int32 i = 0; i < FMath::Min(3, MapDbc.Num()); ++i)
        {
            const FMapDbcEntry& E = MapDbc.GetAll()[i];
            UE_LOG(LogDbcStore, Verbose, TEXT("Map[%d]: ID=%d Name='%s' Type=%d"), i, E.ID, *E.Name, E.MapType);
        }
    }

    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\MapDifficulty.dbc"), Parser) && MapDbc.LoadDifficulties(Parser))
        ++Loaded;

    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\AreaTable.dbc"), Parser))
    {
        AreaTableDbc.Load(Parser);
        ++Loaded;

        for (int32 i = 0; i < FMath::Min(3, AreaTableDbc.Num()); ++i)
        {
            const FAreaTableDbcEntry& E = AreaTableDbc.GetAll()[i];
            UE_LOG(LogDbcStore, Verbose, TEXT("Area[%d]: ID=%d MapID=%d Name='%s'"), i, E.ID, E.MapID, *E.Name);
        }
    }

    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\AreaGroup.dbc"), Parser) && AreaTableDbc.LoadAreaGroups(Parser))
        ++Loaded;

    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\Light.dbc"), Parser))
    {
        LightDbc.Load(Parser,&MapDbc);
        ++Loaded;

        for (int32 i = 0; i < FMath::Min(3, LightDbc.Num()); ++i)
        {
            const FLightDbcEntry& E = LightDbc.GetAll()[i];
            UE_LOG(LogDbcStore, Verbose, TEXT("Light[%d]: ID=%d MapID=%d Pos=(%.1f,%.1f,%.1f)"), i, E.ID, E.MapID, E.X, E.Y, E.Z);
        }
    }

    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\LightParams.dbc"), Parser))
    {
        LightParamsDbc.Load(Parser);
        ++Loaded;

        for (int32 i = 0; i < FMath::Min(3, LightParamsDbc.Num()); ++i)
        {
            const FLightParamsDbcEntry& E = LightParamsDbc.GetAll()[i];
            UE_LOG(LogDbcStore, Verbose, TEXT("LightParams[%d]: ID=%d SkyboxID=%d Glow=%.2f"), i, E.ID, E.SkyboxID, E.Glow);
        }
    }

    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\LightSkybox.dbc"), Parser) && LightSkyboxDbc.Load(Parser))
        ++Loaded;

    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\ScreenEffect.dbc"), Parser) && ScreenEffectDbc.Load(Parser))
        ++Loaded;

    FString LoadedPath;
    // WotLK stores these bands as LightIntBand.dbc; keep the wrapper name aligned with the project specs.
    if (LoadSingleDbcAny(Mpq, {TEXT("DBFilesClient\\LightIntParams.dbc"), TEXT("DBFilesClient\\LightIntBand.dbc")}, Parser, LoadedPath))
    {
        LightIntParamsDbc.Load(Parser);
        ++Loaded;

        for (int32 i = 0; i < FMath::Min(3, LightIntParamsDbc.Num()); ++i)
        {
            const FLightIntParamsDbcEntry& E = LightIntParamsDbc.GetAll()[i];
            UE_LOG(LogDbcStore, Verbose, TEXT("LightIntParams[%d]: ID=%d Entries=%d FirstTime=%d Source='%s'"),
                i, E.ID, E.EntryCount, E.Times[0], *LoadedPath);
        }
    }

    if (LoadSingleDbcAny(Mpq, {TEXT("DBFilesClient\\LightFloatParams.dbc"), TEXT("DBFilesClient\\LightFloatBand.dbc")}, Parser, LoadedPath))
    {
        LightFloatParamsDbc.Load(Parser);
        ++Loaded;

        for (int32 i = 0; i < FMath::Min(3, LightFloatParamsDbc.Num()); ++i)
        {
            const FLightFloatParamsDbcEntry& E = LightFloatParamsDbc.GetAll()[i];
            UE_LOG(LogDbcStore, Verbose, TEXT("LightFloatParams[%d]: ID=%d Entries=%d FirstTime=%d Source='%s'"),
                i, E.ID, E.EntryCount, E.Times[0], *LoadedPath);
        }
    }

    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\LiquidType.dbc"), Parser))
    {
        LiquidTypeDbc.Load(Parser);
        ++Loaded;

        for (int32 i = 0; i < FMath::Min(3, LiquidTypeDbc.Num()); ++i)
        {
            const FLiquidTypeDbcEntry& E = LiquidTypeDbc.GetAll()[i];
            UE_LOG(LogDbcStore, Verbose, TEXT("LiquidType[%d]: ID=%d Name='%s' Type=%d Spell=%d"),
                i, E.ID, *E.Name, E.Type, E.SpellID);
        }
    }

    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\AnimationData.dbc"), Parser))
    {
        AnimationDataDbc.Load(Parser);
        ++Loaded;

        for (int32 i = 0; i < FMath::Min(3, AnimationDataDbc.Num()); ++i)
        {
            const FAnimationDataDbcEntry& E = AnimationDataDbc.GetAll()[i];
            UE_LOG(LogDbcStore, Verbose, TEXT("AnimationData[%d]: ID=%d Name='%s' Flags=%d Fallback=%d"),
                i, E.ID, *E.Name, E.Flags, E.Fallback);
        }
    }

    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\ChrRaces.dbc"), Parser))
    {
        ChrRacesDbc.Load(Parser);
        ++Loaded;

        for (int32 i = 0; i < FMath::Min(3, ChrRacesDbc.Num()); ++i)
        {
            const FChrRacesDbcEntry& E = ChrRacesDbc.GetAll()[i];
            UE_LOG(LogDbcStore, Verbose, TEXT("ChrRaces[%d]: ID=%d Name='%s' Prefix='%s' Models=%d/%d"),
                i, E.ID, *E.Name, *E.ClientPrefix, E.MaleModelID, E.FemaleModelID);
        }
    }

    Languages.Reset();
    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\Languages.dbc"), Parser) && Parser.GetFieldCount() >= 18)
    {
        for (uint32 Row = 0; Row < Parser.GetRecordCount(); ++Row)
        {
            FString Name;
            for (uint32 Column = 1; Column <= 16 && Name.IsEmpty(); ++Column)
                Name = Parser.GetString(Row, Column);
            if (!Name.IsEmpty())
                Languages.Add({ Parser.GetUInt(Row, 0), MoveTemp(Name) });
        }
        ++Loaded;
    }

    LanguageWords.Reset();
    if (TryLoadSingleDbc(Mpq, TEXT("DBFilesClient\\LanguageWords.dbc"), Parser) && Parser.GetFieldCount() == 3)
    {
        for (uint32 Row = 0; Row < Parser.GetRecordCount(); ++Row)
        {
            FString Word = Parser.GetString(Row, 2);
            const int32 Bytes = FTCHARToUTF8(*Word).Length();
            if (Bytes > 0 && Bytes <= 18 && !Word.Contains(TEXT("|")))
                LanguageWords.FindOrAdd(Parser.GetUInt(Row, 1)).FindOrAdd(Bytes).Add(MoveTemp(Word));
        }
        ++Loaded;
    }

    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\CharSections.dbc"), Parser))
    {
        CharSectionsDbc.Load(Parser);
        ++Loaded;

        for (int32 i = 0; i < FMath::Min(3, CharSectionsDbc.Num()); ++i)
        {
            const FCharSectionsDbcEntry& E = CharSectionsDbc.GetAll()[i];
            UE_LOG(LogDbcStore, Verbose, TEXT("CharSections[%d]: ID=%d Race=%d Sex=%d Type=%d Variation=%d Color=%d"),
                i, E.ID, E.RaceID, E.SexID, E.Type, E.Variation, E.Color);
        }
    }

    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\CreatureDisplayInfo.dbc"), Parser))
    {
        CreatureDisplayInfoDbc.Load(Parser);
        ++Loaded;

        for (int32 i = 0; i < FMath::Min(3, CreatureDisplayInfoDbc.Num()); ++i)
        {
            const FCreatureDisplayInfoDbcEntry& E = CreatureDisplayInfoDbc.GetAll()[i];
            UE_LOG(LogDbcStore, Verbose, TEXT("CreatureDisplayInfo[%d]: ID=%d Model=%d Scale=%.2f Tex1='%s'"),
                i, E.ID, E.ModelID, E.Scale, *E.Texture1);
        }
    }

    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\Exhaustion.dbc"), Parser) && Parser.GetFieldCount()==23)
    {
        RestStates.Reset();
        for (uint32 Row=0; Row<Parser.GetRecordCount(); ++Row)
        {
            auto& State=RestStates.Add(Parser.GetUInt(Row,0));
            State.Factor=Parser.GetFloat(Row,2);
            for (uint32 Locale=5; Locale<21 && State.Name.IsEmpty(); ++Locale)
                State.Name=Parser.GetString(Row,Locale);
        }
        ++Loaded;
    }

    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\CreatureSoundData.dbc"), Parser) && Parser.GetFieldCount() > 13)
    {
        CreatureSounds.Reset();
        for (uint32 Row = 0; Row < Parser.GetRecordCount(); ++Row)
            CreatureSounds.Add(Parser.GetUInt(Row,0), FCreatureReactionSounds{Parser.GetUInt(Row,13), Parser.GetUInt(Row,10)});
        ++Loaded;
    }

    NonCyclingCreatureTypes.Reset();
    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\CreatureType.dbc"), Parser) && Parser.GetFieldCount()>=18)
    {
        for(uint32 Row=0; Row<Parser.GetRecordCount(); ++Row)
        {
            if (Parser.GetFieldCount() >= 19 && (Parser.GetUInt(Row, 18) & 1u)) NonCyclingCreatureTypes.Add(Parser.GetUInt(Row, 0));
            for(uint32 Locale=1; Locale<=16; ++Locale)
            {
                FString Name=Parser.GetString(Row,Locale);
                if(Name.IsEmpty()) continue;
                CreatureTypeNames.Add(Parser.GetUInt(Row,0),MoveTemp(Name));
                break;
            }
        }
        ++Loaded;
    }

    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\CreatureDisplayInfoExtra.dbc"), Parser))
    {
        CreatureDisplayInfoExtraDbc.Load(Parser);
        ++Loaded;
    }

    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\CreatureModelData.dbc"), Parser))
    {
        CreatureModelDataDbc.Load(Parser);
        ++Loaded;

        for (int32 i = 0; i < FMath::Min(3, CreatureModelDataDbc.Num()); ++i)
        {
            const FCreatureModelDataDbcEntry& E = CreatureModelDataDbc.GetAll()[i];
            UE_LOG(LogDbcStore, Verbose, TEXT("CreatureModelData[%d]: ID=%d Path='%s' SizeClass=%d Scale=%.2f"),
                i, E.ID, *E.ModelPath, E.SizeClass, E.Scale);
        }
    }

    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\CreatureFamily.dbc"), Parser))
    {
        CreatureFamilyDbc.Load(Parser);
        ++Loaded;
    }

    FDbcParser HolidaysParser;
    FDbcParser HolidayNamesParser;
    FDbcParser HolidayDescriptionsParser;
    HolidayDbc = {};
    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\Holidays.dbc"), HolidaysParser) &&
        LoadSingleDbc(Mpq, TEXT("DBFilesClient\\HolidayNames.dbc"), HolidayNamesParser) &&
        LoadSingleDbc(Mpq, TEXT("DBFilesClient\\HolidayDescriptions.dbc"), HolidayDescriptionsParser) &&
        !HolidayDbc.Load(HolidaysParser, HolidayNamesParser, HolidayDescriptionsParser))
    {
        UE_LOG(LogDbcStore, Warning, TEXT("Unexpected holiday DBC layout"));
    }

    FDbcParser SurveyCurrent, Surveys, SurveyQuestions, SurveyAnswers;
    GMSurveyDbc = {};
    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\GMSurveyCurrentSurvey.dbc"), SurveyCurrent) &&
        LoadSingleDbc(Mpq, TEXT("DBFilesClient\\GMSurveySurveys.dbc"), Surveys) &&
        LoadSingleDbc(Mpq, TEXT("DBFilesClient\\GMSurveyQuestions.dbc"), SurveyQuestions) &&
        LoadSingleDbc(Mpq, TEXT("DBFilesClient\\GMSurveyAnswers.dbc"), SurveyAnswers))
    {
        if (GMSurveyDbc.Load(SurveyCurrent, Surveys, SurveyQuestions, SurveyAnswers))
            ++Loaded;
    }

    bLoaded = Loaded > 0;
    UE_LOG(LogDbcStore, Log, TEXT("DbcStore: loaded %d essential DBC tables (Tier 1)"), Loaded);
    return bLoaded;
}

void FDbcStore::LoadDeferred(FMpqManager& Mpq)
{
    bDeferredLoaded.store(false, std::memory_order_release);
    // Load Tier 2 (Deferred) DBC tables that can wait
    FDbcParser Parser;
    int32 Loaded = 0;

    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\HelmetGeosetVisData.dbc"), Parser) && ItemDisplayInfoDbc.LoadHelmetVisibility(Parser))
        ++Loaded;
    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\ItemDisplayInfo.dbc"), Parser))
    {
        ItemDisplayInfoDbc.Load(Parser);
        ++Loaded;

        for (int32 i = 0; i < FMath::Min(3, ItemDisplayInfoDbc.Num()); ++i)
        {
            const FItemDisplayInfoDbcEntry& E = ItemDisplayInfoDbc.GetAll()[i];
            UE_LOG(LogDbcStore, Verbose, TEXT("ItemDisplayInfo[%d]: ID=%d Icon='%s' ModelL='%s' ModelR='%s'"),
                i, E.ID, *E.Icon1, *E.ModelNames[0], *E.ModelNames[1]);
        }
    }

    if(LoadSingleDbc(Mpq,TEXT("DBFilesClient\\SummonProperties.dbc"),Parser) && Parser.GetFieldCount()>=6)
    {SummonSlots.Reset(); for(uint32 I=0;I<Parser.GetRecordCount();++I) SummonSlots.Add(Parser.GetUInt(I,0),Parser.GetUInt(I,4));}
    if(LoadSingleDbc(Mpq,TEXT("DBFilesClient\\SpellDescriptionVariables.dbc"),Parser)) SpellDbc.LoadDescriptionVariables(Parser);
    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\SpellRange.dbc"), Parser)) SpellDbc.LoadRanges(Parser);
    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\SpellMissile.dbc"), Parser)) SpellDbc.LoadMissiles(Parser);
    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\SpellRadius.dbc"), Parser)) SpellDbc.LoadRadii(Parser);
    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\SpellCategory.dbc"), Parser)) SpellDbc.LoadCategoryFlags(Parser);
    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\SpellRuneCost.dbc"), Parser)) SpellDbc.LoadRuneCosts(Parser);
    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\Spell.dbc"), Parser))
    {
        SpellDbc.Load(Parser);
        ++Loaded;

        for (int32 i = 0; i < FMath::Min(3, SpellDbc.Num()); ++i)
        {
            const FSpellDbcEntry& E = SpellDbc.GetAll()[i];
            UE_LOG(LogDbcStore, Verbose, TEXT("Spell[%d]: ID=%d Name='%s' School=%d Level=%d"),
                i, E.ID, *E.SpellName, E.SchoolMask, E.SpellLevel);
        }
    }

    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\SpellIcon.dbc"), Parser))
    {
        SpellIconDbc.Load(Parser);
        ++Loaded;

        for (int32 i = 0; i < FMath::Min(3, SpellIconDbc.Num()); ++i)
        {
            const FSpellIconDbcEntry& E = SpellIconDbc.GetAll()[i];
            UE_LOG(LogDbcStore, Verbose, TEXT("SpellIcon[%d]: ID=%d Path='%s'"),
                i, E.ID, *E.TexturePath);
        }
    }

    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\SpellVisual.dbc"), Parser))
    {
        SpellVisualDbc.Load(Parser);
        ++Loaded;

        UE_LOG(LogDbcStore, Verbose, TEXT("SpellVisual: %d records"), SpellVisualDbc.Num());
    }

    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\SpellVisualKit.dbc"), Parser))
    {
        SpellVisualKitDbc.Load(Parser);
        ++Loaded;

        UE_LOG(LogDbcStore, Verbose, TEXT("SpellVisualKit: %d records"), SpellVisualKitDbc.Num());
    }

    if(LoadSingleDbc(Mpq,TEXT("DBFilesClient\\SpellVisualKitAreaModel.dbc"),Parser)) SpellVisualKitDbc.LoadAreaModels(Parser);

    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\SpellVisualEffectName.dbc"), Parser))
    {
        SpellVisualEffectNameDbc.Load(Parser);
        ++Loaded;

        for (int32 i = 0; i < FMath::Min(3, SpellVisualEffectNameDbc.Num()); ++i)
        {
            const FSpellVisualEffectNameDbcEntry& E = SpellVisualEffectNameDbc.GetAll()[i];
            UE_LOG(LogDbcStore, Verbose, TEXT("SpellVisualEffectName[%d]: ID=%d Name='%s' FilePath='%s' AreaEffectSize=%.2f Scale=%.2f"),
                i, E.ID, *E.Name, *E.FilePath, E.AreaEffectSize, E.Scale);
        }
    }

    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\SoundEntries.dbc"), Parser))
    {
        SoundEntriesDbc.Load(Parser);
        ++Loaded;

        for (int32 i = 0; i < FMath::Min(3, SoundEntriesDbc.Num()); ++i)
        {
            const FSoundEntriesDbcEntry& E = SoundEntriesDbc.GetAll()[i];
            UE_LOG(LogDbcStore, Verbose, TEXT("SoundEntries[%d]: ID=%d Name='%s' Type=%d"),
                i, E.ID, *E.Name, E.SoundType);
        }
    }

    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\LoadingScreens.dbc"), Parser))
    {
        LoadingScreensDbc.Load(Parser);
        ++Loaded;

        for (int32 i = 0; i < FMath::Min(3, LoadingScreensDbc.Num()); ++i)
        {
            const FLoadingScreensDbcEntry& E = LoadingScreensDbc.GetAll()[i];
            UE_LOG(LogDbcStore, Verbose, TEXT("LoadingScreens[%d]: ID=%d Name='%s' File='%s'"),
                i, E.ID, *E.Name, *E.FileName);
        }
    }

    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\GroundEffectTexture.dbc"), Parser))
    {
        GroundEffectTextureDbc.Load(Parser);
        ++Loaded;

        UE_LOG(LogDbcStore, Verbose, TEXT("GroundEffectTexture: %d records"), GroundEffectTextureDbc.Num());
    }

    if (LoadSingleDbc(Mpq,TEXT("DBFilesClient\\Emotes.dbc"),Parser) && Parser.GetFieldCount()>=7)
    {
        EmoteAnimations.Reset();
        for (uint32 Row=0; Row<Parser.GetRecordCount(); ++Row)
            EmoteAnimations.Add(Parser.GetUInt(Row,0),FEmoteAnimation{Parser.GetUInt(Row,2),Parser.GetUInt(Row,4)});
        ++Loaded;
    }
    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\EmotesText.dbc"), Parser))
    {
        EmotesTextDbc.Load(Parser);
        ++Loaded;

        for (int32 i = 0; i < FMath::Min(3, EmotesTextDbc.Num()); ++i)
        {
            const FEmotesTextDbcEntry& E = EmotesTextDbc.GetAll()[i];
            UE_LOG(LogDbcStore, Verbose, TEXT("EmotesText[%d]: ID=%d Name='%s' EmoteID=%d"),
                i, E.ID, *E.Name, E.EmoteID);
        }
    }

    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\EmotesTextData.dbc"), Parser) && EmotesTextDbc.LoadMessages(Parser))
        ++Loaded;

    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\Talent.dbc"), Parser))
    {
        TalentDbc.Load(Parser);
        ++Loaded;

        for (int32 i = 0; i < FMath::Min(3, TalentDbc.Num()); ++i)
        {
            const FTalentDbcEntry& E = TalentDbc.GetAll()[i];
            UE_LOG(LogDbcStore, Verbose, TEXT("Talent[%d]: ID=%d Tab=%d Row=%d Col=%d Rank0=%d"),
                i, E.TalentID, E.TalentTab, E.Row, E.Col, E.RankID[0]);
        }
    }

    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\TalentTab.dbc"), Parser))
    {
        TalentTabDbc.Load(Parser);
        ++Loaded;

        for (int32 i = 0; i < FMath::Min(3, TalentTabDbc.Num()); ++i)
        {
            const FTalentTabDbcEntry& E = TalentTabDbc.GetAll()[i];
            UE_LOG(LogDbcStore, Verbose, TEXT("TalentTab[%d]: ID=%d Name='%s' ClassMask=%d Page=%d"),
                i, E.TalentTabID, *E.Name, E.ClassMask, E.TabPage);
        }
    }

    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\ZoneMusic.dbc"), Parser))
    {
        ZoneMusicDbc.Load(Parser);
        ++Loaded;
    }

    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\SoundAmbience.dbc"), Parser))
    {
        SoundAmbienceDbc.Load(Parser);
        ++Loaded;
    }

    if (LoadOptionalAtlasDbc(Mpq, TEXT("DBFilesClient\\CharComponentTextureLayouts.dbc"), Parser))
    {
        CharComponentTextureLayoutsDbc.Load(Parser);
        ++Loaded;

        for (int32 i = 0; i < FMath::Min(3, CharComponentTextureLayoutsDbc.Num()); ++i)
        {
            const FCharComponentTextureLayoutsDbcEntry& E = CharComponentTextureLayoutsDbc.GetAll()[i];
            UE_LOG(LogDbcStore, Verbose, TEXT("CharComponentTextureLayouts[%d]: ID=%d Size=%dx%d"),
                i, E.ID, E.Width, E.Height);
        }
    }

    if (LoadOptionalAtlasDbc(Mpq, TEXT("DBFilesClient\\CharComponentTextureSections.dbc"), Parser))
    {
        CharComponentTextureSectionsDbc.Load(Parser);
        ++Loaded;

        for (int32 i = 0; i < FMath::Min(3, CharComponentTextureSectionsDbc.Num()); ++i)
        {
            const FCharComponentTextureSectionsDbcEntry& E = CharComponentTextureSectionsDbc.GetAll()[i];
            UE_LOG(LogDbcStore, Verbose, TEXT("CharComponentTextureSections[%d]: ID=%d LayoutID=%d Type=%d Rect=(%d,%d,%dx%d)"),
                i, E.ID, E.CharComponentTextureLayoutID, E.SectionType, E.X, E.Y, E.Width, E.Height);
        }
    }

    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\CharHairGeosets.dbc"), Parser))
    {
        CharHairGeosetsDbc.Load(Parser);
        ++Loaded;

        for (int32 i = 0; i < FMath::Min(3, CharHairGeosetsDbc.Num()); ++i)
        {
            const FCharHairGeosetsDbcEntry& E = CharHairGeosetsDbc.GetAll()[i];
            UE_LOG(LogDbcStore, Verbose, TEXT("CharHairGeosets[%d]: ID=%d Race=%d Sex=%d Variation=%d GeosetID=%d"),
                i, E.ID, E.RaceID, E.SexID, E.VariationID, E.GeosetID);
        }
    }

    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\CharacterFacialHairStyles.dbc"), Parser))
    {
        CharacterFacialHairStylesDbc.Load(Parser);
        ++Loaded;

        for (int32 i = 0; i < FMath::Min(3, CharacterFacialHairStylesDbc.Num()); ++i)
        {
            const FCharacterFacialHairStylesDbcEntry& E = CharacterFacialHairStylesDbc.GetAll()[i];
            UE_LOG(LogDbcStore, Verbose, TEXT("CharacterFacialHairStyles[%d]: Race=%d Sex=%d Variation=%d Geosets=[%d,%d,%d,%d,%d]"),
                i, E.RaceID, E.SexID, E.VariationID, E.Geosets[0], E.Geosets[1], E.Geosets[2], E.Geosets[3], E.Geosets[4]);
        }
    }

    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\CharBaseInfo.dbc"), Parser))
        CharacterCreationDbc.LoadBase(Parser);
    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\ChrClasses.dbc"), Parser))
        CharacterCreationDbc.LoadClasses(Parser);

    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\BarberShopStyle.dbc"), Parser) && BarberShopDbc.LoadStyles(Parser))
        ++Loaded;
    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\gtBarberShopCostBase.dbc"), Parser) && BarberShopDbc.LoadBaseCosts(Parser))
        ++Loaded;

    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\CharStartOutfit.dbc"), Parser))
    {
        CharStartOutfitDbc.Load(Parser);
        ++Loaded;

        for (int32 i = 0; i < FMath::Min(3, CharStartOutfitDbc.Num()); ++i)
        {
            const FCharStartOutfitDbcEntry& E = CharStartOutfitDbc.GetAll()[i];
            int32 ItemCount = 0;
            for (int32 j = 0; j < 24; ++j)
            {
                if (E.ItemDisplayIds[j] > 0) ItemCount++;
            }
            UE_LOG(LogDbcStore, Verbose, TEXT("CharStartOutfit[%d]: ID=%d Race=%d Class=%d Gender=%d Items=%d"),
                i, E.ID, E.RaceID, E.ClassID, E.GenderID, ItemCount);
        }
    }

    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\TaxiNodes.dbc"), Parser))
    {
        TaxiNodesDbc.Load(Parser);
        ++Loaded;

        for (int32 i = 0; i < FMath::Min(3, TaxiNodesDbc.Num()); ++i)
        {
            const FTaxiNodesDbcEntry& E = TaxiNodesDbc.GetAll()[i];
            UE_LOG(LogDbcStore, Verbose, TEXT("TaxiNode[%d]: ID=%d MapID=%d Pos=(%.1f,%.1f,%.1f) Name='%s'"),
                i, E.ID, E.MapID, E.X, E.Y, E.Z, *E.Name);
        }
    }

    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\TaxiPath.dbc"), Parser))
        TaxiNodesDbc.LoadPaths(Parser);

    const bool bLoadedSkills = LoadSingleDbc(Mpq, TEXT("DBFilesClient\\SkillLine.dbc"), Parser) && SpellBookDbc.LoadSkills(Parser);
    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\SkillLineCategory.dbc"), Parser)) SpellBookDbc.LoadSkillCategories(Parser);
    if(LoadSingleDbc(Mpq,TEXT("DBFilesClient\\SpellDuration.dbc"),Parser)) SpellDbc.LoadTimes(Parser,false);
    if(LoadSingleDbc(Mpq,TEXT("DBFilesClient\\SpellCastTimes.dbc"),Parser)) SpellDbc.LoadTimes(Parser,true);
    MapUiDbc.Load(Mpq);
    PvpUiDbc.Load(Mpq);
    LfgUiDbc.Load(Mpq);
    AchievementUiDbc.Load(Mpq);
    const bool bLoadedAbilities = LoadSingleDbc(Mpq, TEXT("DBFilesClient\\SkillLineAbility.dbc"), Parser) && SpellBookDbc.LoadAbilities(Parser);
    const bool bLoadedRaceClass = LoadSingleDbc(Mpq, TEXT("DBFilesClient\\SkillRaceClassInfo.dbc"), Parser) && SpellBookDbc.LoadRaceClassInfo(Parser);

    LanguageSpells.Reset();
    constexpr uint32 LanguageEffect = 39;
    if (bLoadedSkills && bLoadedAbilities && bLoadedRaceClass)
    {
        for (const FSpellDbcEntry& Spell : SpellDbc.GetAll())
        {
            const uint32 Language = uint32(Spell.EffectMiscValue[0]);
            if (Spell.Effect[0] == LanguageEffect && Language && ChatLanguage(Language))
                LanguageSpells.FindOrAdd(Language).Add(Spell.ID);
        }
    }
    if(LoadSingleDbc(Mpq,TEXT("DBFilesClient\\CreatureFamily.dbc"),Parser)) TalentTabDbc.LoadPetFamilies(Parser);
    PetFoodNames.Reset();
    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\ItemPetFood.dbc"), Parser) && Parser.GetFieldCount() == 18)
        for (uint32 Row = 0; Row < Parser.GetRecordCount(); ++Row)
            for (uint32 Locale = 0; Locale < 16; ++Locale)
            {
                FString Name = Parser.GetString(Row, 1 + Locale);
                if (Name.IsEmpty()) continue;
                PetFoodNames.Add(Parser.GetUInt(Row, 0), MoveTemp(Name));
                break;
            }
    StableSlotPrices.Reset();
    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\StableSlotPrices.dbc"), Parser) && Parser.GetFieldCount() == 2)
        for (uint32 Row = 0; Row < Parser.GetRecordCount(); ++Row)
            StableSlotPrices.Add(Parser.GetUInt(Row, 0), Parser.GetUInt(Row, 1));
    PetPersonality.Reset();
    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\PetPersonality.dbc"), Parser) && Parser.GetFieldCount() == 24)
        for (uint32 Row = 0; Row < Parser.GetRecordCount(); ++Row)
        {
            if (Parser.GetUInt(Row, 0) != 1) continue; // CGUnit_C::GetPetPersonality selects the hunter pet row.
            auto& Personality = PetPersonality.Emplace();
            for (uint32 Index = 0; Index < 3; ++Index)
            {
                Personality.Threshold[Index] = Parser.GetUInt(Row, 18 + Index);
                Personality.Damage[Index] = Parser.GetFloat(Row, 21 + Index);
            }
            break;
        }
    if(LoadSingleDbc(Mpq,TEXT("DBFilesClient\\GlyphProperties.dbc"),Parser) && Parser.GetFieldCount()>=4)
    { GlyphProperties.Reset(); for(uint32 I=0;I<Parser.GetRecordCount();++I) GlyphProperties.Add(Parser.GetUInt(I,0),{Parser.GetUInt(I,1),Parser.GetUInt(I,2),Parser.GetUInt(I,3)}); }
    if(LoadSingleDbc(Mpq,TEXT("DBFilesClient\\GlyphSlot.dbc"),Parser) && Parser.GetFieldCount()>=3)
    { GlyphSlots.Reset(); for(uint32 I=0;I<Parser.GetRecordCount();++I) GlyphSlots.Add(Parser.GetUInt(I,0),{Parser.GetUInt(I,1),Parser.GetUInt(I,2)}); }
    for(const TCHAR* Name:{TEXT("gtChanceToMeleeCrit"),TEXT("gtChanceToSpellCrit"),TEXT("gtOCTRegenHP"),TEXT("gtRegenHPPerSpt"),TEXT("gtRegenMPPerSpt"),TEXT("gtCombatRatings"),TEXT("gtOCTClassCombatRatingScalar")})
        if(LoadSingleDbc(Mpq,*(FString(TEXT("DBFilesClient\\"))+Name+TEXT(".dbc")),Parser) && Parser.GetFieldCount()>0)
        {
            // The one-float client game tables use their row number as an implicit ID.
            const bool bGeneratedId = Parser.GetFieldCount() == 1;
            auto& Values = StatRatios.FindOrAdd(FName(Name));
            Values.Reset();
            for (uint32 Row = 0; Row < Parser.GetRecordCount(); ++Row)
                Values.Add(bGeneratedId ? Row : Parser.GetUInt(Row, 0), Parser.GetFloat(Row, bGeneratedId ? 0 : 1));
        }
    if(LoadSingleDbc(Mpq,TEXT("DBFilesClient\\CharTitles.dbc"),Parser) && Parser.GetFieldCount()>=37)
        for(uint32 I=0; I<Parser.GetRecordCount(); ++I)
        {
            FTitle T; T.Male=Parser.GetString(I,2); T.Female=Parser.GetString(I,19); T.Mask=Parser.GetUInt(I,36);
            TitleMax=FMath::Max(TitleMax,T.Mask); TitleMasks.Add(Parser.GetUInt(I,0),T.Mask); Titles.Add(T.Mask,MoveTemp(T));
        }
    if(LoadSingleDbc(Mpq,TEXT("DBFilesClient\\QuestXP.dbc"),Parser) && Parser.GetFieldCount()>=11)
        for(uint32 I=0;I<Parser.GetRecordCount();++I) { auto& Values=QuestXPValues.FindOrAdd(Parser.GetUInt(I,0)); Values.Reset(); for(int32 N=1;N<=10;++N) Values.Add(Parser.GetUInt(I,N)); }
    if(LoadSingleDbc(Mpq,TEXT("DBFilesClient\\QuestFactionReward.dbc"),Parser) && Parser.GetFieldCount()>=11)
        for(uint32 I=0;I<Parser.GetRecordCount();++I) { const uint32 Id=Parser.GetUInt(I,0); for(int32 N=1;N<=9;++N) if(Id==1 || Id==2) QuestReputationValues.Add(Id==2?-N:N,int32(Parser.GetUInt(I,N))); }
    if(LoadSingleDbc(Mpq,TEXT("DBFilesClient\\Faction.dbc"),Parser) && Parser.GetFieldCount()>=57)
    {
        UiFactions.Reset();
        for(uint32 I=0;I<Parser.GetRecordCount();++I)
        {
            FFaction F; F.Id=Parser.GetUInt(I,0); F.Index=int32(Parser.GetUInt(I,1)); F.Parent=Parser.GetUInt(I,18); F.Name=Parser.GetString(I,23); F.Description=Parser.GetString(I,40);
            for(int32 N=0;N<4;++N) { F.Races[N]=Parser.GetUInt(I,2+N); F.Classes[N]=Parser.GetUInt(I,6+N); F.Base[N]=int32(Parser.GetUInt(I,10+N)); }
            if (F.Id && F.Index >= -1 && F.Index < 128) UiFactions.Add(MoveTemp(F));
        }
    }
    if(LoadSingleDbc(Mpq,TEXT("DBFilesClient\\CurrencyTypes.dbc"),Parser) && Parser.GetFieldCount()>=4)
    {
        UiCurrencies.Reset();
        for(uint32 I=0;I<Parser.GetRecordCount();++I) { FCurrency C; C.Item=Parser.GetUInt(I,1); C.Category=Parser.GetUInt(I,2); C.Bit=Parser.GetUInt(I,3); if(C.Bit>0 && C.Bit<=64) UiCurrencies.Add(C); }
    }
    if (LoadSingleDbc(Mpq, TEXT("DBFilesClient\\CurrencyCategory.dbc"), Parser) && Parser.GetFieldCount() >= 19)
    {
        UiCurrencyCategories.Reset();
        for (uint32 Row = 0; Row < Parser.GetRecordCount(); ++Row)
        {
            FCurrencyCategory& Category = UiCurrencyCategories.AddDefaulted_GetRef();
            Category.Id = Parser.GetUInt(Row, 0);
            Category.Flags = Parser.GetUInt(Row, 1);
            // The Lua UI currently reports enUS. Fall back when the archive has another locale only.
            for (uint32 Locale = 0; Locale < 16 && Category.Name.IsEmpty(); ++Locale)
                Category.Name = Parser.GetString(Row, 2 + Locale);
        }
        UiCurrencyCategories.StableSort([](const FCurrencyCategory& Left, const FCurrencyCategory& Right)
        {
            if ((Left.Flags & 1) != (Right.Flags & 1))
                return (Left.Flags & 1) == 0;
            return Left.Name.Compare(Right.Name, ESearchCase::IgnoreCase) < 0;
        });
    }
    ItemUiDbc.Load(Mpq);
    bDeferredLoaded.store(true,std::memory_order_release);
    UE_LOG(LogDbcStore, Log, TEXT("DbcStore: loaded %d/19 deferred DBC tables (Tier 2)"), Loaded);
}
