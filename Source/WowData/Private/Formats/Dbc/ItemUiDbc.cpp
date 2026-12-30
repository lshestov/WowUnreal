#include "Formats/Dbc/ItemUiDbc.h"
#include "Formats/DbcParser.h"
#include "Mpq/MpqManager.h"

uint32 FItemUiDbc::ResolveWeaponVisual(uint32 DisplayVisual, uint32 VisibleEnchantments) const
{
    // VisibleItem_C first preserves an intrinsic display, followed by the two public enchant slots.
    if (DisplayVisual && WeaponVisual(DisplayVisual)) return DisplayVisual;
    const auto* Permanent = Enchant(VisibleEnchantments & 0xffffu);
    if (Permanent && Permanent->Visual) return Permanent->Visual;
    const auto* Temporary = Enchant(VisibleEnchantments >> 16);
    return Temporary ? Temporary->Visual : 0;
}

FItemUiDbc::FWeaponSequences FItemUiDbc::MeleeSequences(uint32 Entry) const
{
    const uint8* Subclass = WeaponSubclasses.Find(Entry);
    return Subclass ? MeleeSequencesForSubclass(*Subclass) : FWeaponSequences{};
}

bool FItemUiDbc::MatchesTotemCategory(uint32 ItemCategoryId, uint32 RequiredCategoryId) const
{
    return MatchesTotemCategory(TConstArrayView<uint32>(&ItemCategoryId, 1), RequiredCategoryId);
}

bool FItemUiDbc::MatchesTotemCategory(TConstArrayView<uint32> ItemCategoryIds, uint32 RequiredCategoryId) const
{
    if (!RequiredCategoryId) return true;

    const FTotemCategory* Required = TotemCategory(RequiredCategoryId);
    if (!Required) return false;

    uint32 MissingMask = Required->Mask;
    for (uint32 ItemCategoryId : ItemCategoryIds)
    {
        const FTotemCategory* Item = ItemCategoryId ? TotemCategory(ItemCategoryId) : nullptr;
        if (!Item || Item->Type != Required->Type) continue;

        MissingMask &= ~Item->Mask;
        if (!MissingMask) return true;
    }
    return false;
}

int32 FItemUiDbc::DefaultReaction(uint32 From,uint32 To) const
{
    const auto* A=ReactionTemplates.Find(From); const auto* B=ReactionTemplates.Find(To); if(!A || !B) return 0;
    if(A->EnemyGroup&B->Group) return 2;
    for(uint32 Id:A->Enemies) {if(!Id) break; if(Id==B->Faction) return 2;}
    if(A->FriendGroup&B->Group) return 5;
    for(uint32 Id:A->Friends) {if(!Id) break; if(Id==B->Faction) return 5;}
    if(B->FriendGroup&A->Group) return 5;
    for(uint32 Id:B->Friends) {if(!Id) break; if(Id==A->Faction) return 5;}
    return (A->Flags&0x2000)?2:4;
}

bool FItemUiDbc::Load(FMpqManager& Mpq)
{
    FDbcParser Parser; bool Complete=true;
    const auto Read=[&](const TCHAR* File,uint32 Fields)
    {
        TArray<uint8> Bytes; const bool Valid=Mpq.ReadFile(FString(TEXT("DBFilesClient\\"))+File,Bytes) && Parser.Parse(Bytes) && Parser.GetFieldCount()>=Fields;
        if(!Valid) { UE_LOG(LogTemp,Warning,TEXT("Missing item UI DBC: %s"),File); Complete=false; } return Valid;
    };
    const auto Localized = [&](uint32 Row, uint32 First)
    {
        for (uint32 Column = First; Column < First + 16; ++Column)
        {
            FString Name = Parser.GetString(Row, Column);
            if (!Name.IsEmpty()) return Name;
        }
        return FString();
    };
    const auto ReadNames = [&](const TCHAR* Path, TMap<uint32,FString>& Names)
    {
        if (!Read(Path,18)) return;
        Names.Reset();
        for (uint32 Row = 0; Row < Parser.GetRecordCount(); ++Row)
            Names.Add(Parser.GetUInt(Row,0), Localized(Row,1));
    };
    ReadNames(TEXT("SpellFocusObject.dbc"), SpellFocusNames);
    ReadNames(TEXT("SpellMechanic.dbc"), MechanicNames);
    ReadNames(TEXT("ItemBagFamily.dbc"), BagFamilyNames);
    PageMaterials.Reset();
    if (Read(TEXT("PageTextMaterial.dbc"), 2))
        for (uint32 Row = 0; Row < Parser.GetRecordCount(); ++Row)
            PageMaterials.Add(Parser.GetUInt(Row, 0), Parser.GetString(Row, 1));
    TotemCategories.Reset();
    if (Read(TEXT("TotemCategory.dbc"),20))
        for (uint32 Row = 0; Row < Parser.GetRecordCount(); ++Row)
            TotemCategories.Add(Parser.GetUInt(Row,0), FTotemCategory{Localized(Row,1), Parser.GetUInt(Row,18), Parser.GetUInt(Row,19)});
    if (Read(TEXT("ItemSubClassMask.dbc"),19))
    {
        SubclassMaskNames.Reset();
        for (uint32 Row = 0; Row < Parser.GetRecordCount(); ++Row)
            SubclassMaskNames.Add((uint64(Parser.GetUInt(Row,0))<<32)|Parser.GetUInt(Row,1), Localized(Row,2));
    }
    if (Read(TEXT("ItemLimitCategory.dbc"),20))
    {
        ItemLimits.Reset();
        for (uint32 Row = 0; Row < Parser.GetRecordCount(); ++Row)
            ItemLimits.Add(Parser.GetUInt(Row,0), FItemLimit{Localized(Row,1), Parser.GetUInt(Row,18)});
    }
    if (Read(TEXT("ItemSet.dbc"), 53))
    {
        ItemSets.Reset();
        for (uint32 Row = 0; Row < Parser.GetRecordCount(); ++Row)
        {
            FItemSet Set;
            Set.Name = Localized(Row, 1);
            for (uint32 Column = 18; Column < 35; ++Column)
                if (const uint32 Item = Parser.GetUInt(Row, Column)) Set.Items.Add(Item);
            for (uint32 Index = 0; Index < 8; ++Index)
                if (const uint32 Spell = Parser.GetUInt(Row, 35 + Index))
                    Set.Bonuses.Add({Spell, Parser.GetUInt(Row, 43 + Index)});
            Set.Bonuses.StableSort([](const FItemSet::FBonus& A, const FItemSet::FBonus& B)
            {
                return A.Threshold < B.Threshold;
            });
            Set.Skill = Parser.GetUInt(Row, 51);
            Set.SkillRank = Parser.GetUInt(Row, 52);
            ItemSets.Add(Parser.GetUInt(Row, 0), MoveTemp(Set));
        }
    }
    if(Read(TEXT("ItemExtendedCost.dbc"),16))
    {
        ExtendedCosts.Empty(); for(uint32 I=0;I<Parser.GetRecordCount();++I)
        {
            FExtendedCost Cost; Cost.Honor=Parser.GetUInt(I,1); Cost.Arena=Parser.GetUInt(I,2); Cost.Bracket=Parser.GetUInt(I,3);
            for(uint32 N=0;N<5;++N) { Cost.Items[N]=Parser.GetUInt(I,4+N); Cost.Counts[N]=Parser.GetUInt(I,9+N); }
            Cost.Rating=Parser.GetUInt(I,14); Cost.Group=Parser.GetUInt(I,15); ExtendedCosts.Add(Parser.GetUInt(I,0),Cost);
        }
    }
    if(Read(TEXT("ItemClass.dbc"),20)) { Classes.Empty(); for(uint32 I=0;I<Parser.GetRecordCount();++I) Classes.Add(Parser.GetUInt(I,0),Parser.GetString(I,3)); }
    if (Read(TEXT("Item.dbc"),8))
    {
        ItemModels.Reset();
        WeaponSubclasses.Reset();
        for (uint32 I=0; I<Parser.GetRecordCount(); ++I)
        {
            const uint32 Entry = Parser.GetUInt(I,0);
            const uint32 Class = Parser.GetUInt(I,1);
            const uint32 Subclass = Parser.GetUInt(I,2);
            ItemModels.Add(Entry, {Parser.GetUInt(I,5), Parser.GetUInt(I,6), Parser.GetUInt(I,7), Class, Subclass});
            if (Class==2) WeaponSubclasses.Add(Entry,Subclass);
        }
    }
    if (Read(TEXT("ItemSubClass.dbc"),44))
    {
        Subclasses.Reset();
        AuctionSubclassRows.Reset();
        WeaponSequences.Reset();
        for (uint32 I=0; I<Parser.GetRecordCount(); ++I)
        {
            const uint32 Class=Parser.GetUInt(I,0), Subclass=Parser.GetUInt(I,1);
            Subclasses.Add((uint64(Class)<<32)|Subclass,Parser.GetString(I,10));
            if (!(Parser.GetUInt(I,5) & 2))
            {
                FString Name = Localized(I,27);
                if (Name.IsEmpty()) Name = Localized(I,10);
                AuctionSubclassRows.FindOrAdd(Class).Add({Subclass, Parser.GetUInt(I,4), MoveTemp(Name)});
            }
            if (Class!=2) continue;
            // ItemSubClass ready/attack selectors are indices, not AnimationData IDs.
            // Ranged weapon selectors have no melee swing; use the unarmed sequence.
            constexpr uint8 ReadyIds[] = {27,28,26};
            constexpr uint8 AttackIds[] = {18,19,16,17};
            const uint32 Ready=Parser.GetUInt(I,7), Attack=Parser.GetUInt(I,8);
            FWeaponSequences Sequences;
            if (Ready<UE_ARRAY_COUNT(ReadyIds)) Sequences.Ready=ReadyIds[Ready];
            if (Attack<UE_ARRAY_COUNT(AttackIds)) Sequences.Attack=AttackIds[Attack];
            WeaponSequences.Add(Subclass,Sequences);
        }
    }
    if (Read(TEXT("AuctionHouse.dbc"),21))
    {
        AuctionDepositRates.Reset();
        for (uint32 Row = 0; Row < Parser.GetRecordCount(); ++Row)
            AuctionDepositRates.Add(Parser.GetUInt(Row,0), Parser.GetUInt(Row,2));
    }
    if(Read(TEXT("DurabilityCosts.dbc"),30))
    {
        DurabilityCosts.Empty(); for(uint32 I=0;I<Parser.GetRecordCount();++I) { TArray<uint32> Values; for(uint32 N=1;N<30;++N) Values.Add(Parser.GetUInt(I,N)); DurabilityCosts.Add(Parser.GetUInt(I,0),MoveTemp(Values)); }
    }
    if(Read(TEXT("DurabilityQuality.dbc"),2)) { DurabilityQuality.Empty(); for(uint32 I=0;I<Parser.GetRecordCount();++I) DurabilityQuality.Add(Parser.GetUInt(I,0),Parser.GetFloat(I,1)); }
    if(Read(TEXT("FactionTemplate.dbc"),14)) { FactionTemplates.Empty(); ReactionTemplates.Empty(); for(uint32 I=0;I<Parser.GetRecordCount();++I) {const uint32 Id=Parser.GetUInt(I,0); FReactionTemplate T; T.Faction=Parser.GetUInt(I,1); T.Flags=Parser.GetUInt(I,2); T.Group=Parser.GetUInt(I,3); T.FriendGroup=Parser.GetUInt(I,4); T.EnemyGroup=Parser.GetUInt(I,5); for(int32 J=0;J<4;++J) {T.Enemies[J]=Parser.GetUInt(I,6+J); T.Friends[J]=Parser.GetUInt(I,10+J);} FactionTemplates.Add(Id,T.Faction); ReactionTemplates.Add(Id,T);} }
    if(Read(TEXT("BankBagSlotPrices.dbc"),2)) { BankBagPrices.Empty(); for(uint32 I=0;I<Parser.GetRecordCount();++I) BankBagPrices.Add(Parser.GetUInt(I,0),Parser.GetUInt(I,1)); }
    if(Read(TEXT("Stationery.dbc"),4)) { MailStationeries.Empty(); for(uint32 I=0;I<Parser.GetRecordCount();++I) { FStationery Row; Row.Id=Parser.GetUInt(I,0); Row.Item=Parser.GetUInt(I,1); Row.Texture=Parser.GetString(I,2); Row.Flags=Parser.GetUInt(I,3); MailStationeries.Add(MoveTemp(Row)); } }
    if(Read(TEXT("Package.dbc"),20)) { MailPackages.Empty(); for(uint32 I=0;I<Parser.GetRecordCount();++I) { FPackage Row; Row.Id=Parser.GetUInt(I,0); Row.Icon=Parser.GetString(I,1); Row.Cost=Parser.GetUInt(I,2); Row.Name=Parser.GetString(I,3); MailPackages.Add(MoveTemp(Row)); } }
    if(Read(TEXT("MailTemplate.dbc"),35))
    {
        MailBodies.Empty(); MailSubjects.Empty();
        for(uint32 I=0;I<Parser.GetRecordCount();++I) { const uint32 Id=Parser.GetUInt(I,0); MailBodies.Add(Id,Parser.GetString(I,18)); MailSubjects.Add(Id,Parser.GetString(I,1)); }
    }
    if(Read(TEXT("SpellItemEnchantment.dbc"),38))
    {
        Enchants.Empty(); for(uint32 I=0;I<Parser.GetRecordCount();++I) { FEnchant Row; Row.Name=Localized(I,14); Row.Visual=Parser.GetUInt(I,31); Row.Gem=Parser.GetUInt(I,33); Row.Flags=Parser.GetUInt(I,32); Enchants.Add(Parser.GetUInt(I,0),MoveTemp(Row)); }
    }
    RandomItemProperties.Reset();
    if (Read(TEXT("ItemRandomProperties.dbc"), 24))
    {
        for (uint32 Row = 0; Row < Parser.GetRecordCount(); ++Row)
        {
            FRandomItemProperty Entry;
            Entry.Name = Localized(Row, 7);
            for (int32 Index = 0; Index < UE_ARRAY_COUNT(Entry.Enchantments); ++Index)
                Entry.Enchantments[Index] = Parser.GetUInt(Row, 2 + Index);
            RandomItemProperties.Add(int32(Parser.GetUInt(Row, 0)), MoveTemp(Entry));
        }
    }
    if (Read(TEXT("ItemRandomSuffix.dbc"), 29))
    {
        for (uint32 Row = 0; Row < Parser.GetRecordCount(); ++Row)
        {
            FRandomItemProperty Entry;
            Entry.Name = Localized(Row, 1);
            for (int32 Index = 0; Index < UE_ARRAY_COUNT(Entry.Enchantments); ++Index)
            {
                Entry.Enchantments[Index] = Parser.GetUInt(Row, 19 + Index);
                Entry.Allocation[Index] = Parser.GetUInt(Row, 24 + Index);
            }
            RandomItemProperties.Add(-int32(Parser.GetUInt(Row, 0)), MoveTemp(Entry));
        }
    }
    TMap<uint32,FString> EffectModels;
    if (Read(TEXT("ItemVisualEffects.dbc"), 2))
    {
        for (uint32 Row = 0; Row < Parser.GetRecordCount(); ++Row)
        {
            FString Model = Parser.GetString(Row, 1);
            if (Model.EndsWith(TEXT(".mdx"))) Model = Model.LeftChop(4) + TEXT(".m2");
            EffectModels.Add(Parser.GetUInt(Row, 0), MoveTemp(Model));
        }
    }
    if (Read(TEXT("ItemVisuals.dbc"), 6))
    {
        WeaponVisuals.Reset();
        for (uint32 Row = 0; Row < Parser.GetRecordCount(); ++Row)
        {
            auto& Models = WeaponVisuals.Add(Parser.GetUInt(Row, 0));
            for (uint32 Slot = 0; Slot < 5; ++Slot)
                Models.Add(EffectModels.FindRef(Parser.GetUInt(Row, Slot + 1)));
        }
    }
    if (Read(TEXT("GemProperties.dbc"), 5))
    {
        Gems.Empty();
        for (uint32 Row=0; Row<Parser.GetRecordCount(); ++Row)
            Gems.Add(Parser.GetUInt(Row, 0), FGem{Parser.GetUInt(Row, 1), Parser.GetUInt(Row, 4)});
    }
    if(Read(TEXT("ChatChannels.dbc"),37))
    {
        ChannelDefinitions.Empty(); for(uint32 I=0;I<Parser.GetRecordCount();++I)
        {FChatChannel Row; Row.Id=Parser.GetUInt(I,0); Row.Flags=Parser.GetUInt(I,1); Row.Pattern=Parser.GetString(I,3); Row.Name=Parser.GetString(I,20); if(Row.Id && !Row.Name.IsEmpty()) ChannelDefinitions.Add(MoveTemp(Row));}
    }
    return Complete;
}
uint32 FItemUiDbc::RepairCost(uint32 Level,uint32 Quality,uint32 Class,uint32 Subclass,uint32 Lost,float Discount) const
{
    if(!Lost) return 0;
    const int32 Column=Class==2 && Subclass<21?int32(Subclass):Class==4 && Subclass<8?21+int32(Subclass):-1;
    const auto* Costs=DurabilityCosts.Find(Level); const auto* Modifier=DurabilityQuality.Find((Quality+1)*2);
    if(Column<0 || !Costs || !Costs->IsValidIndex(Column) || !Modifier) return 0;
    const uint32 Base=uint32(FMath::Min(double(Lost)*(*Costs)[Column]*(*Modifier),double(MAX_uint32)));
    const double Discounted=float(Base)*FMath::Clamp(Discount,0.f,1.f);
    return FMath::Max(1u,uint32(FMath::Min(Discounted,double(MAX_uint32))));
}
