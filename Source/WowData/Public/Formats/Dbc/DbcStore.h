#pragma once
#include "CoreMinimal.h"
#include <atomic>
#include "Formats/Dbc/MapDbc.h"
#include "Formats/Dbc/AreaTableDbc.h"
#include "Formats/Dbc/LightDbc.h"
#include "Formats/Dbc/LightParamsDbc.h"
#include "Formats/Dbc/LightSkyboxDbc.h"
#include "Formats/Dbc/LightIntParamsDbc.h"
#include "Formats/Dbc/LiquidTypeDbc.h"
#include "Formats/Dbc/AnimationDataDbc.h"
#include "Formats/Dbc/ChrRacesDbc.h"
#include "Formats/Dbc/CharSectionsDbc.h"
#include "Formats/Dbc/CreatureDisplayInfoDbc.h"
#include "Formats/Dbc/CreatureDisplayInfoExtraDbc.h"
#include "Formats/Dbc/CreatureModelDataDbc.h"
#include "Formats/Dbc/CreatureFamilyDbc.h"
#include "Formats/Dbc/ItemDisplayInfoDbc.h"
#include "Formats/Dbc/ScreenEffectDbc.h"
#include "Formats/Dbc/SpellDbc.h"
#include "Formats/Dbc/SpellBookDbc.h"
#include "Formats/Dbc/SpellIconDbc.h"
#include "Formats/Dbc/SpellVisualDbc.h"
#include "Formats/Dbc/SpellVisualKitDbc.h"
#include "Formats/Dbc/SpellVisualEffectNameDbc.h"
#include "Formats/Dbc/SoundEntriesDbc.h"
#include "Formats/Dbc/LoadingScreensDbc.h"
#include "Formats/Dbc/GroundEffectTextureDbc.h"
#include "Formats/Dbc/EmotesTextDbc.h"
#include "Formats/Dbc/TalentDbc.h"
#include "Formats/Dbc/LightFloatParamsDbc.h"
#include "Formats/Dbc/TalentTabDbc.h"
#include "Formats/Dbc/ZoneMusicDbc.h"
#include "Formats/Dbc/SoundAmbienceDbc.h"
#include "Formats/Dbc/CharComponentTextureLayoutsDbc.h"
#include "Formats/Dbc/CharComponentTextureSectionsDbc.h"
#include "Formats/Dbc/CharHairGeosetsDbc.h"
#include "Formats/Dbc/CharacterFacialHairStylesDbc.h"
#include "Formats/Dbc/CharStartOutfitDbc.h"
#include "Formats/Dbc/CharacterCreationDbc.h"
#include "Formats/Dbc/BarberShopDbc.h"
#include "Formats/Dbc/WowHolidayDbc.h"
#include "Formats/Dbc/WowGMSurveyDbc.h"
#include "Formats/Dbc/TaxiNodesDbc.h"
#include "Formats/Dbc/ItemUiDbc.h"
#include "Formats/Dbc/MapUiDbc.h"
#include "Formats/Dbc/PvpUiDbc.h"
#include "Formats/Dbc/LfgUiDbc.h"
#include "Formats/Dbc/AchievementUiDbc.h"

class FMpqManager;

class WOWDATA_API FDbcStore
{
public:
    static FDbcStore& Get();

    bool LoadAll(FMpqManager& Mpq);
    void LoadDeferred(FMpqManager& Mpq);
    const FItemUiDbc& ItemUi() const { return ItemUiDbc; }
    const FString* RequiredAreaName(int32 AreaGroupId) const { return AreaTableDbc.RequiredAreaName(AreaGroupId); }
    uint32 SummonSlot(uint32 Id) const {const auto* Slot=SummonSlots.Find(Id); return Slot?*Slot:0;}
    float StatRatio(FName Table,uint32 Id) const { const auto* Values=StatRatios.Find(Table); const auto* Value=Values?Values->Find(Id):nullptr; return Value?*Value:0.f; }
    struct FTitle { uint32 Mask=0; FString Male,Female; };
    const FTitle* Title(uint32 Mask) const { return Titles.Find(Mask); }
    struct FCreatureReactionSounds { uint32 Alert, Aggro; };
    const FCreatureReactionSounds* CreatureReactionSounds(uint32 DisplayId) const;
    const FString* CreatureTypeName(uint32 Id) const { return CreatureTypeNames.Find(Id); }
    bool ExcludesNearestTarget(uint32 Id) const { return NonCyclingCreatureTypes.Contains(Id); }
    struct FRestState { FString Name; float Factor=0; };
    const FRestState* RestState(uint32 Id) const { return RestStates.Find(Id); }
    uint32 MaxTitleIndex() const { return TitleMax; }
    uint32 QuestXP(uint32 Level,uint32 Difficulty) const { const auto* Row=QuestXPValues.Find(Level); return Row && Row->IsValidIndex(Difficulty)?(*Row)[Difficulty]:0; }
    int32 QuestReputation(int32 ValueId) const { const auto* Value=QuestReputationValues.Find(ValueId); return Value?*Value:0; }
    const FTitle* TitleById(uint32 Id) const { const auto* Mask=TitleMasks.Find(Id); return Mask?Title(*Mask):nullptr; }
    using FWorldMapArea=FMapUiDbc::FArea;
    using FWorldMapOverlay=FMapUiDbc::FOverlay;
    const FMapUiDbc& MapUi() const {return MapUiDbc;}
    const FPvpUiDbc& PvpUi() const {return PvpUiDbc;}
    const FLfgUiDbc& LfgUi() const {return LfgUiDbc;}
    const FAchievementUiDbc& Achievements() const {return AchievementUiDbc;}
    const TArray<FWorldMapArea>& WorldMapAreas() const {return MapUiDbc.Areas();}
    const TArray<FWorldMapOverlay>& WorldMapOverlays() const {return MapUiDbc.Overlays();}
    struct WOWDATA_API FFaction
    {
        uint32 Id=0,Parent=0,Races[4]={},Classes[4]={}; int32 Index=-1,Base[4]={}; FString Name,Description;
        int32 BaseFor(uint8 Race,uint8 Class) const;
    };
    struct FCurrency { uint32 Item=0,Category=0,Bit=0; };
    struct FCurrencyCategory
    {
        uint32 Id = 0;
        uint32 Flags = 0;
        FString Name;
    };
    const TArray<FFaction>& Factions() const { return UiFactions; }
    const TArray<FCurrency>& Currencies() const { return UiCurrencies; }
    const TArray<FCurrencyCategory>& CurrencyCategories() const { return UiCurrencyCategories; }

    struct FGlyph { uint32 Spell=0,Type=0,Icon=0; };
    struct FGlyphSlot { uint32 Type=0,Tooltip=0; };
    const FGlyph* Glyph(uint32 Id) const { return GlyphProperties.Find(Id); }
    const FGlyphSlot* GlyphSlot(uint32 Id) const { return GlyphSlots.Find(Id); }
    FMapDbc& Maps() { return MapDbc; }
    FAreaTableDbc& AreaTable() { return AreaTableDbc; }
    FLightDbc& Lights() { return LightDbc; }
    FLightParamsDbc& LightParams() { return LightParamsDbc; }
    FLightIntParamsDbc& LightIntParams() { return LightIntParamsDbc; }
    FLightFloatParamsDbc& LightFloatParams() { return LightFloatParamsDbc; }
    FLiquidTypeDbc& LiquidTypes() { return LiquidTypeDbc; }
    FAnimationDataDbc& AnimationData() { return AnimationDataDbc; }
    struct FChatLanguage { uint32 Id = 0; FString Name; };
    const TArray<FChatLanguage>& ChatLanguages() const { return Languages; }
    using FChatLanguageWords = TMap<int32, TArray<FString>>;
    const FChatLanguageWords* ChatLanguageWords(uint32 Id) const { return LanguageWords.Find(Id); }
    const FChatLanguage* ChatLanguage(uint32 Id) const
    {
        return Languages.FindByPredicate([Id](const FChatLanguage& Language) { return Language.Id == Id; });
    }
    bool AreChatLanguagesReady() const { return IsDeferredLoaded() && !LanguageSpells.IsEmpty(); }
    const TArray<uint32>* ChatLanguageSpells(uint32 Id) const
    {
        return AreChatLanguagesReady() ? LanguageSpells.Find(Id) : nullptr;
    }

    FChrRacesDbc& ChrRaces() { return ChrRacesDbc; }
    FCharSectionsDbc& CharSections() { return CharSectionsDbc; }
    FCreatureDisplayInfoDbc& CreatureDisplayInfo() { return CreatureDisplayInfoDbc; }
    FCreatureModelDataDbc& CreatureModelData() { return CreatureModelDataDbc; }
    FItemDisplayInfoDbc& ItemDisplayInfo() { return ItemDisplayInfoDbc; }
    FSpellDbc& Spells() { return SpellDbc; }
    FSpellBookDbc& SpellBook() { return SpellBookDbc; }
    FSpellIconDbc& SpellIcons() { return SpellIconDbc; }
    FSpellVisualDbc& SpellVisuals() { return SpellVisualDbc; }
    FSpellVisualKitDbc& SpellVisualKits() { return SpellVisualKitDbc; }
    FSpellVisualEffectNameDbc& SpellVisualEffectNames() { return SpellVisualEffectNameDbc; }
    FSoundEntriesDbc& SoundEntries() { return SoundEntriesDbc; }
    FLoadingScreensDbc& LoadingScreens() { return LoadingScreensDbc; }
    FGroundEffectTextureDbc& GroundEffectTextures() { return GroundEffectTextureDbc; }
    FEmotesTextDbc& EmotesText() { return EmotesTextDbc; }
    FTalentDbc& Talents() { return TalentDbc; }
    FTalentTabDbc& TalentTabs() { return TalentTabDbc; }
    FZoneMusicDbc& ZoneMusic() { return ZoneMusicDbc; }
    FSoundAmbienceDbc& SoundAmbience() { return SoundAmbienceDbc; }
    FCharComponentTextureLayoutsDbc& CharComponentTextureLayouts() { return CharComponentTextureLayoutsDbc; }
    FCharComponentTextureSectionsDbc& CharComponentTextureSections() { return CharComponentTextureSectionsDbc; }
    FCharHairGeosetsDbc& CharHairGeosets() { return CharHairGeosetsDbc; }
    FCharacterFacialHairStylesDbc& CharacterFacialHairStyles() { return CharacterFacialHairStylesDbc; }
    FCharStartOutfitDbc& CharStartOutfit() { return CharStartOutfitDbc; }
    const FCharacterCreationDbc& CharacterCreation() const { return CharacterCreationDbc; }
    const FBarberShopDbc& BarberShop() const { return BarberShopDbc; }
    const FWowHolidayDbc& Holidays() const { return HolidayDbc; }
    const FWowGMSurveyDbc& GMSurveys() const { return GMSurveyDbc; }
    FTaxiNodesDbc& TaxiNodes() { return TaxiNodesDbc; }

    const FMapDbc& Maps() const { return MapDbc; }
    const FAreaTableDbc& AreaTable() const { return AreaTableDbc; }
    const FLightDbc& Lights() const { return LightDbc; }
    const FLightParamsDbc& LightParams() const { return LightParamsDbc; }
    const FLightSkyboxDbc& LightSkyboxes() const { return LightSkyboxDbc; }
    const FLightIntParamsDbc& LightIntParams() const { return LightIntParamsDbc; }
    const FLightFloatParamsDbc& LightFloatParams() const { return LightFloatParamsDbc; }
    const FLiquidTypeDbc& LiquidTypes() const { return LiquidTypeDbc; }
    const FAnimationDataDbc& AnimationData() const { return AnimationDataDbc; }
    const FChrRacesDbc& ChrRaces() const { return ChrRacesDbc; }
    const FCharSectionsDbc& CharSections() const { return CharSectionsDbc; }
    const FCreatureDisplayInfoDbc& CreatureDisplayInfo() const { return CreatureDisplayInfoDbc; }
    const FCreatureDisplayInfoExtraDbc& CreatureDisplayInfoExtra() const { return CreatureDisplayInfoExtraDbc; }
    const FCreatureModelDataDbc& CreatureModelData() const { return CreatureModelDataDbc; }
    const FCreatureFamilyDbc& CreatureFamilies() const { return CreatureFamilyDbc; }
    const FString* PetFoodName(uint32 Id) const { return PetFoodNames.Find(Id); }
    uint32 StableSlotPrice(uint32 Slot) const { return StableSlotPrices.FindRef(Slot); }
    struct FPetPersonality { uint32 Threshold[3] = {}; float Damage[3] = {}; };
    const FPetPersonality* HunterPetPersonality() const { return PetPersonality.IsSet() ? &PetPersonality.GetValue() : nullptr; }
    const FItemDisplayInfoDbc& ItemDisplayInfo() const { return ItemDisplayInfoDbc; }
    const FScreenEffectDbc& ScreenEffects() const { return ScreenEffectDbc; }
    const FSpellDbc& Spells() const { return SpellDbc; }
    const FSpellBookDbc& SpellBook() const { return SpellBookDbc; }
    const FSpellIconDbc& SpellIcons() const { return SpellIconDbc; }
    const FSpellVisualDbc& SpellVisuals() const { return SpellVisualDbc; }
    const FSpellVisualKitDbc& SpellVisualKits() const { return SpellVisualKitDbc; }
    const FSpellVisualEffectNameDbc& SpellVisualEffectNames() const { return SpellVisualEffectNameDbc; }
    const FSoundEntriesDbc& SoundEntries() const { return SoundEntriesDbc; }
    const FLoadingScreensDbc& LoadingScreens() const { return LoadingScreensDbc; }
    const FGroundEffectTextureDbc& GroundEffectTextures() const { return GroundEffectTextureDbc; }
    const FEmotesTextDbc& EmotesText() const { return EmotesTextDbc; }
    struct FEmoteAnimation { uint32 AnimationId=0, SpecialProcedure=0; };
    const FEmoteAnimation* EmoteAnimation(uint32 Id) const { return EmoteAnimations.Find(Id); }
    const FTalentDbc& Talents() const { return TalentDbc; }
    const FTalentTabDbc& TalentTabs() const { return TalentTabDbc; }
    const FZoneMusicDbc& ZoneMusic() const { return ZoneMusicDbc; }
    const FSoundAmbienceDbc& SoundAmbience() const { return SoundAmbienceDbc; }
    const FCharComponentTextureLayoutsDbc& CharComponentTextureLayouts() const { return CharComponentTextureLayoutsDbc; }
    const FCharComponentTextureSectionsDbc& CharComponentTextureSections() const { return CharComponentTextureSectionsDbc; }
    const FCharHairGeosetsDbc& CharHairGeosets() const { return CharHairGeosetsDbc; }
    const FCharacterFacialHairStylesDbc& CharacterFacialHairStyles() const { return CharacterFacialHairStylesDbc; }
    const FCharStartOutfitDbc& CharStartOutfit() const { return CharStartOutfitDbc; }
    const FTaxiNodesDbc& TaxiNodes() const { return TaxiNodesDbc; }

    bool IsLoaded() const { return bLoaded; }
    bool IsDeferredLoaded() const { return bDeferredLoaded.load(std::memory_order_acquire); }

private:
    FCharacterCreationDbc CharacterCreationDbc;
    FBarberShopDbc BarberShopDbc;
    FWowHolidayDbc HolidayDbc;
    FWowGMSurveyDbc GMSurveyDbc;
    FMapDbc MapDbc;
    FAreaTableDbc AreaTableDbc;
    FLightDbc LightDbc;
    FLightParamsDbc LightParamsDbc;
    FLightSkyboxDbc LightSkyboxDbc;
    FLightIntParamsDbc LightIntParamsDbc;
    FLightFloatParamsDbc LightFloatParamsDbc;
    FLiquidTypeDbc LiquidTypeDbc;
    FAnimationDataDbc AnimationDataDbc;
    FChrRacesDbc ChrRacesDbc;
    TArray<FChatLanguage> Languages;
    TMap<uint32, FChatLanguageWords> LanguageWords;
    TMap<uint32, TArray<uint32>> LanguageSpells;
    FCharSectionsDbc CharSectionsDbc;
    FCreatureDisplayInfoDbc CreatureDisplayInfoDbc;
    FCreatureDisplayInfoExtraDbc CreatureDisplayInfoExtraDbc;
    FCreatureModelDataDbc CreatureModelDataDbc;
    FCreatureFamilyDbc CreatureFamilyDbc;
    TMap<uint32, FString> PetFoodNames;
    TMap<uint32, uint32> StableSlotPrices;
    TOptional<FPetPersonality> PetPersonality;
    FItemDisplayInfoDbc ItemDisplayInfoDbc;
    FScreenEffectDbc ScreenEffectDbc;
    FSpellDbc SpellDbc;
    TMap<uint32,uint32> SummonSlots;
    FSpellBookDbc SpellBookDbc;
    TMap<FName,TMap<uint32,float>> StatRatios;
    TMap<uint32,FTitle> Titles;
    TMap<uint32,FCreatureReactionSounds> CreatureSounds;
    TMap<uint32,FString> CreatureTypeNames;
    TSet<uint32> NonCyclingCreatureTypes;
    TMap<uint32,FRestState> RestStates;
    TMap<uint32,uint32> TitleMasks;
    TMap<uint32,TArray<uint32>> QuestXPValues;
    TMap<int32,int32> QuestReputationValues;
    FMapUiDbc MapUiDbc;
    FPvpUiDbc PvpUiDbc;
    TArray<FFaction> UiFactions;
    TArray<FCurrency> UiCurrencies;
    TArray<FCurrencyCategory> UiCurrencyCategories;
    uint32 TitleMax=0;
    FSpellIconDbc SpellIconDbc;
    FSpellVisualDbc SpellVisualDbc;
    FSpellVisualKitDbc SpellVisualKitDbc;
    FSpellVisualEffectNameDbc SpellVisualEffectNameDbc;
    FSoundEntriesDbc SoundEntriesDbc;
    FLoadingScreensDbc LoadingScreensDbc;
    FGroundEffectTextureDbc GroundEffectTextureDbc;
    FEmotesTextDbc EmotesTextDbc;
    TMap<uint32,FEmoteAnimation> EmoteAnimations;
    FTalentDbc TalentDbc;
    FTalentTabDbc TalentTabDbc;
    FZoneMusicDbc ZoneMusicDbc;
    FSoundAmbienceDbc SoundAmbienceDbc;
    FCharComponentTextureLayoutsDbc CharComponentTextureLayoutsDbc;
    FCharComponentTextureSectionsDbc CharComponentTextureSectionsDbc;
    FCharHairGeosetsDbc CharHairGeosetsDbc;
    FCharacterFacialHairStylesDbc CharacterFacialHairStylesDbc;
    FCharStartOutfitDbc CharStartOutfitDbc;
    FTaxiNodesDbc TaxiNodesDbc;
    FItemUiDbc ItemUiDbc;
    FLfgUiDbc LfgUiDbc;
    FAchievementUiDbc AchievementUiDbc;
    TMap<uint32,FGlyph> GlyphProperties;
    TMap<uint32,FGlyphSlot> GlyphSlots;
    bool bLoaded = false;
    std::atomic<bool> bDeferredLoaded{false};
#if WITH_DEV_AUTOMATION_TESTS
    friend class FChatLanguagePackets;
#endif
};
