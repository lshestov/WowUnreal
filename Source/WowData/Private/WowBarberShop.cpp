#include "WowBarberShop.h"
#include "Formats/Dbc/DbcStore.h"

namespace
{
constexpr int32 HairSlot = 1;
constexpr int32 ColorSlot = 2;
constexpr int32 FacialSlot = 3;
constexpr int32 SkinSlot = 4;

enum ESection
{
    SkinSection,
    FaceSection,
    FacialSection,
    HairSection,
    UnderwearSection
};

bool IsBarberSection(uint32 Flags, uint8 ClassId)
{
    // CharacterComponent's barber context selects the death knight palette separately.
    if (!(Flags & 0x3)) return false;
    return ClassId == 6 ? (Flags & 0x14) && !(Flags & 0x8) : !(Flags & 0xC);
}

uint8 ValueForSlot(const FWowBarberAppearance& Appearance, int32 Slot)
{
    switch (Slot)
    {
    case HairSlot: return Appearance.Hair;
    case ColorSlot: return Appearance.Color;
    case FacialSlot: return Appearance.Facial;
    case SkinSlot: return Appearance.Skin;
    default: return 0;
    }
}

uint8 Cycle(const TArray<uint8>& Options, uint8 Value, bool bBackward)
{
    if (Options.IsEmpty()) return Value;

    if (bBackward)
    {
        for (int32 Index = Options.Num() - 1; Index >= 0; --Index)
            if (Options[Index] < Value) return Options[Index];
        return Options.Last();
    }

    for (uint8 Option : Options)
        if (Option > Value) return Option;
    return Options[0];
}

void SortPalettes(TMap<uint8, TArray<uint8>>& Palettes, TArray<uint8>& Styles)
{
    for (auto& Pair : Palettes) Pair.Value.Sort();
    Palettes.GenerateKeyArray(Styles);
    Styles.Sort();
}
}

bool FWowBarberSelection::Initialize(uint8 Race, uint8 Gender, uint8 ClassId, uint32 Level,
                                   const FWowBarberAppearance& Appearance)
{
    const FWowBarberAppearance StartingAppearance = Appearance;
    *this = FWowBarberSelection{};
    Original = Current = StartingAppearance;

    const FDbcStore& Data = FDbcStore::Get();
    if (!Data.IsDeferredLoaded() || !ClassId || Gender > 1) return false;
    const FChrRacesDbcEntry* RaceInfo = Data.ChrRaces().GetById(Race);
    const FBarberShopDbc& Barber = Data.BarberShop();
    const float* Price = Barber.FindBaseCost(Level);
    if (!RaceInfo || !Price || !Barber.FindStyle(Race, Gender, HairSlot, Original.Hair) ||
        !Barber.FindStyle(Race, Gender, FacialSlot, Original.Facial)) return false;

    TSet<uint8> Skins;
    TSet<uint8> Underwear;
    TMap<uint8, TSet<uint8>> FacesBySkin;
    for (const FCharSectionsDbcEntry& Section : Data.CharSections().GetAll())
    {
        if (Section.RaceID != Race || Section.SexID != Gender ||
            Section.Variation > MAX_uint8 || Section.Color > MAX_uint8) continue;

        const uint8 Variation = uint8(Section.Variation);
        const uint8 Color = uint8(Section.Color);
        if (Section.Type == FacialSection)
        {
            // The original chooses the geoset path using the raw texture-table range.
            uint16& Limit = FacialColorLimits.FindOrAdd(Variation);
            Limit = FMath::Max(Limit, uint16(Color + 1));
        }
        if (!IsBarberSection(Section.Flags, ClassId)) continue;

        switch (Section.Type)
        {
        case HairSection:
            if (Barber.FindStyle(Race, Gender, HairSlot, Variation)) HairColors.FindOrAdd(Variation).AddUnique(Color);
            break;
        case FacialSection:
            if (Barber.FindStyle(Race, Gender, FacialSlot, Variation)) FacialColors.FindOrAdd(Variation).AddUnique(Color);
            break;
        case SkinSection:
            if (Variation == 0 && Barber.FindStyle(Race, Gender, SkinSlot, Color)) Skins.Add(Color);
            break;
        case FaceSection:
            FacesBySkin.FindOrAdd(Color).Add(Variation);
            break;
        case UnderwearSection:
            if (Variation == 0) Underwear.Add(Color);
            break;
        }
    }
    for (const FCharacterFacialHairStylesDbcEntry& Entry : Data.CharacterFacialHairStyles().GetAll())
    {
        if (Entry.RaceID == Race && Entry.SexID == Gender && Entry.VariationID <= MAX_uint8 &&
            Barber.FindStyle(Race, Gender, FacialSlot, uint8(Entry.VariationID)))
            FacialGeosets.AddUnique(uint8(Entry.VariationID));
    }
    SortPalettes(HairColors, HairStyles);
    SortPalettes(FacialColors, TexturedFacialStyles);
    FacialGeosets.Sort();
    if (HairStyles.IsEmpty() || (TexturedFacialStyles.IsEmpty() && FacialGeosets.IsEmpty())) return false;

    // The selection preserves the face. Keep only skins that support every face of the original skin.
    // The original DBC has identical face sets across the priced skins for each class and sex.
    const TSet<uint8>* OriginalFaces = FacesBySkin.Find(Original.Skin);
    if (Skins.Contains(Original.Skin) && Underwear.Contains(Original.Skin) && OriginalFaces)
    {
        for (uint8 Skin : Skins)
        {
            const TSet<uint8>* Faces = FacesBySkin.Find(Skin);
            if (!Faces || !Underwear.Contains(Skin)) continue;

            bool bPreservesFace = true;
            for (uint8 Face : *OriginalFaces)
            {
                if (Faces->Contains(Face)) continue;
                bPreservesFace = false;
                break;
            }
            if (bPreservesFace) SkinColors.Add(Skin);
        }
        SkinColors.Sort();
    }

    RaceId = Race;
    Sex = Gender;
    BaseCost = *Price;
    HairToken = RaceInfo->HairCustomization;
    FacialToken = Gender == 0 ? RaceInfo->FacialHairCustomization1 : RaceInfo->FacialHairCustomization2;
    bInitialized = true;
    return true;
}

bool FWowBarberSelection::CanAlterSkin() const
{
    return bInitialized && !SkinColors.IsEmpty();
}

bool FWowBarberSelection::Next(int32 Slot, bool bBackward)
{
    if (!bInitialized) return false;

    const FWowBarberAppearance Previous = Current;
    switch (Slot)
    {
    case HairSlot:
    {
        Current.Hair = Cycle(HairStyles, Current.Hair, bBackward);
        if (Current.Hair == Previous.Hair) break;

        const TArray<uint8>& Palette = HairColors.FindChecked(Current.Hair);
        if (!Palette.Contains(Current.Color))
        {
            Current.Color = Palette[0];
            if (Current.Color >= FacialColorLimits.FindRef(Current.Facial))
            {
                if (!FacialGeosets.IsEmpty()) Current.Facial = FacialGeosets[0];
            }
            else
            {
                for (uint8 Facial : TexturedFacialStyles)
                {
                    if (!FacialColors.FindChecked(Facial).Contains(Current.Color)) continue;
                    Current.Facial = Facial;
                    break;
                }
            }
        }
        break;
    }
    case ColorSlot:
        if (const TArray<uint8>* Palette = HairColors.Find(Current.Hair))
            Current.Color = Cycle(*Palette, Current.Color, bBackward);
        break;
    case FacialSlot:
    {
        const bool bUsesTexture = Current.Color < FacialColorLimits.FindRef(Current.Facial);
        Current.Facial = Cycle(bUsesTexture ? TexturedFacialStyles : FacialGeosets, Current.Facial, bBackward);
        if (bUsesTexture && Current.Facial != Previous.Facial)
        {
            const TArray<uint8>& Palette = FacialColors.FindChecked(Current.Facial);
            if (!Palette.Contains(Current.Color)) Current.Color = Palette[0];
        }
        break;
    }
    case SkinSlot:
        if (CanAlterSkin()) Current.Skin = Cycle(SkinColors, Current.Skin, bBackward);
        break;
    default:
        return false;
    }
    return !(Previous == Current);
}

void FWowBarberSelection::Reset()
{
    Current = Original;
}

bool FWowBarberSelection::IsCurrent(int32 Slot) const
{
    return !bInitialized || (Slot == SkinSlot && !CanAlterSkin()) ||
        ValueForSlot(Current, Slot) == ValueForSlot(Original, Slot);
}

const FWowBarberStyle* FWowBarberSelection::Style(int32 Slot) const
{
    if (!bInitialized || (Slot != HairSlot && Slot != FacialSlot && (Slot != SkinSlot || !CanAlterSkin())))
        return nullptr;
    return FDbcStore::Get().BarberShop().FindStyle(RaceId, Sex, uint8(Slot), ValueForSlot(Current, Slot));
}

FString FWowBarberSelection::Name(int32 Slot) const
{
    const FWowBarberStyle* Info = Style(Slot);
    return Info ? Info->Name : FString();
}

FString FWowBarberSelection::Description(int32 Slot) const
{
    const FWowBarberStyle* Info = Style(Slot);
    return Info ? Info->Description : FString();
}

uint32 FWowBarberSelection::Cost(int32 Slot) const
{
    if (bInitialized && Slot == ColorSlot) return uint32(BaseCost * 0.5f);
    const FWowBarberStyle* Info = Style(Slot);
    return Info ? uint32(BaseCost * Info->CostModifier) : 0;
}

uint32 FWowBarberSelection::TotalCost() const
{
    if (!bInitialized) return 0;

    // AzerothCore charges the skin rate and converts to copper after adding every service.
    float Price = 0.f;
    if (Original.Hair != Current.Hair) Price += BaseCost;
    else if (Original.Color != Current.Color) Price += BaseCost * 0.5f;
    if (Original.Facial != Current.Facial) Price += BaseCost * 0.75f;
    if (!IsCurrent(SkinSlot)) Price += BaseCost * 0.75f;
    return uint32(Price);
}

uint32 FWowBarberSelection::StyleId(int32 Slot) const
{
    if (bInitialized && Slot == ColorSlot) return Current.Color;
    const FWowBarberStyle* Info = Style(Slot);
    return Info ? Info->Id : 0;
}

FString FWowBarberSelection::HairLabel() const
{
    return HairToken;
}

FString FWowBarberSelection::FacialLabel() const
{
    return FacialToken;
}
