#pragma once
#include "CoreMinimal.h"
#include "Containers/ArrayView.h"
class FMpqManager;

/** Client-side item labels, vendor token costs and durability prices from 12340 DBCs. */
class WOWDATA_API FItemUiDbc
{
public:
    struct FWeaponSequences { uint8 Attack=16, Ready=25; };
    struct FItemModel
    {
        uint32 DisplayId = 0;
        uint32 InventoryType = 0;
        uint32 Sheath = 0;
        uint32 Class = 0;
        uint32 Subclass = 0;
    };
    const FItemModel* ItemModel(uint32 Entry) const { return ItemModels.Find(Entry); }
    FWeaponSequences MeleeSequences(uint32 Entry) const;
    FWeaponSequences MeleeSequencesForSubclass(uint32 Subclass) const { return WeaponSequences.FindRef(Subclass); }
    struct FExtendedCost { uint32 Honor=0,Arena=0,Bracket=0,Items[5]={},Counts[5]={},Rating=0,Group=0; };
    struct FStationery { uint32 Id=0,Item=0,Flags=0; FString Texture; };
    struct FPackage { uint32 Id=0,Cost=0; FString Icon,Name; };
    struct FEnchant { FString Name; uint32 Gem=0,Flags=0,Visual=0; };
    struct FRandomItemProperty
    {
        FString Name;
        uint32 Enchantments[5] = {};
        uint32 Allocation[5] = {};
    };
    struct FGem { uint32 Enchant=0, Color=0; };
    struct FChatChannel { uint32 Id=0,Flags=0; FString Pattern,Name; };
    struct FReactionTemplate {uint32 Faction=0,Flags=0,Group=0,FriendGroup=0,EnemyGroup=0,Enemies[4]={},Friends[4]={};};
    bool Load(FMpqManager& Mpq);
    const FExtendedCost* ExtendedCost(uint32 Id) const { return ExtendedCosts.Find(Id); }
    const FString* SpellFocusName(uint32 Id) const { return SpellFocusNames.Find(Id); }
    const FString* MechanicName(uint32 Id) const { return MechanicNames.Find(Id); }
    const FString* BagFamilyName(uint32 Id) const { return BagFamilyNames.Find(Id); }
    const FString* PageMaterialName(uint32 Id) const { return PageMaterials.Find(Id); }
    struct FTotemCategory { FString Name; uint32 Type = 0; uint32 Mask = 0; };
    const FTotemCategory* TotemCategory(uint32 Id) const { return TotemCategories.Find(Id); }
    // One item's DBC compatibility. AzerothCore also checks the item's skill requirement when casting.
    bool MatchesTotemCategory(uint32 ItemCategoryId, uint32 RequiredCategoryId) const;
    // Build 12340 combines masks from carried items of the required category type.
    bool MatchesTotemCategory(TConstArrayView<uint32> ItemCategoryIds, uint32 RequiredCategoryId) const;
    const FString* TotemCategoryName(uint32 Id) const
    {
        const auto* Category = TotemCategory(Id);
        return Category ? &Category->Name : nullptr;
    }
    const FString* SubclassMaskName(uint32 Class, uint32 Mask) const { return SubclassMaskNames.Find((uint64(Class)<<32)|Mask); }
    struct FItemLimit { FString Name; uint32 Quantity; };
    const FItemLimit* ItemLimit(uint32 Id) const { return ItemLimits.Find(Id); }
    struct FItemSet
    {
        struct FBonus { uint32 Spell = 0, Threshold = 0; };
        FString Name;
        TArray<uint32> Items;
        TArray<FBonus> Bonuses;
        uint32 Skill = 0, SkillRank = 0;
    };
    const FItemSet* ItemSet(uint32 Id) const { return ItemSets.Find(Id); }
    const FString* ClassName(uint32 Class) const { return Classes.Find(Class); }
    const FString* SubclassName(uint32 Class,uint32 Subclass) const { return Subclasses.Find((uint64(Class)<<32)|Subclass); }
    struct FAuctionSubclass { uint32 Id = 0, Flags = 0; FString Name; };
    const TArray<FAuctionSubclass>* AuctionSubclasses(uint32 Class) const { return AuctionSubclassRows.Find(Class); }
    uint32 AuctionDepositRate(uint32 House) const { return AuctionDepositRates.FindRef(House); }
    uint32 FactionForTemplate(uint32 Id) const { return FactionTemplates.FindRef(Id); }
    const FReactionTemplate* ReactionTemplate(uint32 Id) const {return ReactionTemplates.Find(Id);}
    int32 DefaultReaction(uint32 From,uint32 To) const;
    uint32 BankBagPrice(uint32 Slot) const { return BankBagPrices.FindRef(Slot); }
    const FEnchant* Enchant(uint32 Id) const { return Enchants.Find(Id); }
    const FRandomItemProperty* RandomItemProperty(int32 Id) const { return RandomItemProperties.Find(Id); }
    const TArray<FString>* WeaponVisual(uint32 Id) const { return WeaponVisuals.Find(Id); }
    uint32 ResolveWeaponVisual(uint32 DisplayVisual, uint32 VisibleEnchantments) const;
    const FGem* Gem(uint32 Id) const { return Gems.Find(Id); }
    const TArray<FChatChannel>& ChatChannels() const { return ChannelDefinitions; }
    const TArray<FStationery>& Stationeries() const { return MailStationeries; }
    const TArray<FPackage>& Packages() const { return MailPackages; }
    const FString* MailBody(uint32 Id) const { return MailBodies.Find(Id); }
    const FString* MailSubject(uint32 Id) const { return MailSubjects.Find(Id); }
    uint32 RepairCost(uint32 Level,uint32 Quality,uint32 Class,uint32 Subclass,uint32 Lost,float Discount=1) const;
private:
    TMap<uint32,FString> SpellFocusNames, MechanicNames;
    TMap<uint32,FTotemCategory> TotemCategories;
    TMap<uint32,FString> BagFamilyNames;
    TMap<uint32,FString> PageMaterials;
    TMap<uint64,FString> SubclassMaskNames;
    TMap<uint32,FItemLimit> ItemLimits;
    TMap<uint32,FItemSet> ItemSets;
    TMap<uint32,FItemModel> ItemModels;
    TMap<uint32,uint8> WeaponSubclasses;
    TMap<uint32,FWeaponSequences> WeaponSequences;
    TMap<uint32,FExtendedCost> ExtendedCosts;
    TMap<uint32,FString> Classes;
    TMap<uint64,FString> Subclasses;
    TMap<uint32,TArray<FAuctionSubclass>> AuctionSubclassRows;
    TMap<uint32,uint32> AuctionDepositRates;
    TMap<uint32,TArray<uint32>> DurabilityCosts;
    TMap<uint32,float> DurabilityQuality;
    TMap<uint32,uint32> FactionTemplates,BankBagPrices;
    TMap<uint32,FReactionTemplate> ReactionTemplates;
    TArray<FStationery> MailStationeries;
    TArray<FPackage> MailPackages;
    TMap<uint32,FString> MailBodies,MailSubjects;
    TMap<uint32,FEnchant> Enchants;
    TMap<int32,FRandomItemProperty> RandomItemProperties;
    TMap<uint32,TArray<FString>> WeaponVisuals;
    TMap<uint32,FGem> Gems;
    TArray<FChatChannel> ChannelDefinitions;
};
