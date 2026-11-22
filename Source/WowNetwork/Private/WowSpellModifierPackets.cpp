#include "WowPacketHandler.h"
#include "Formats/Dbc/SpellDbc.h"

void FWowPacketHandler::HandleFlatSpellModifier(FPacketReader& R)
{
    ReadSpellModifier(R, FlatSpellModifiers);
}

void FWowPacketHandler::HandlePercentSpellModifier(FPacketReader& R)
{
    ReadSpellModifier(R, PercentSpellModifiers);
}

void FWowPacketHandler::ReadSpellModifier(FPacketReader& R, TMap<uint16, int32>& Values)
{
    if (R.Remaining() != 6) return;
    const uint8 Group = R.ReadU8();
    const uint8 Operation = R.ReadU8();
    const int32 Value = static_cast<int32>(R.ReadU32());
    if (Group >= 96 || Operation > 30) return;
    const uint16 Index = Group * 32 + Operation;
    if (Value) Values.Add(Index, Value);
    else Values.Remove(Index);
}

double FWowPacketHandler::ApplySpellModifier(const FSpellDbcEntry& Spell, ESpellModifierOp Operation, double Value, bool bApplyFlat) const
{
    // Client class sets are the Wrath SpellFamilyName values. Death knights use 15.
    constexpr uint32 FamilyByClass[] = {0, 4, 10, 9, 8, 6, 15, 11, 3, 5, 0, 7};
    const auto* Player = EntityManager.GetLocalPlayer();
    const uint8 Class = Player ? Player->GetClassId() : 0;
    if (!Spell.SpellFamilyName || Class >= UE_ARRAY_COUNT(FamilyByClass)
        || FamilyByClass[Class] != Spell.SpellFamilyName || (Spell.AttributesEx3 & 0x20000000)) return Value;

    int64 Flat = 0;
    int64 Percent = 100;
    for (uint16 Group = 0; Group < 96; ++Group)
    {
        if (!(Spell.SpellFamilyFlags[Group / 32] & (1u << (Group % 32)))) continue;
        const uint16 Index = Group * 32 + static_cast<uint8>(Operation);
        if (bApplyFlat) Flat += FlatSpellModifiers.FindRef(Index);
        Percent += PercentSpellModifiers.FindRef(Index);
    }
    return (Value + Flat) * FMath::Max(int64(0), Percent) / 100.0;
}

void FWowPacketHandler::ResetSpellModifiers()
{
    FlatSpellModifiers.Reset();
    PercentSpellModifiers.Reset();
}

void FWowPacketHandler::HandlePetComboPoints(FPacketReader& R)
{
    const auto ReadPacked = [&R](uint64& Guid)
    {
        if (!R.CanRead(1) || !R.CanRead(1 + int32(FMath::CountBits(R.Data[R.Pos])))) return false;
        Guid = R.ReadPackedGuid();
        return true;
    };
    uint64 Pet = 0;
    uint64 Target = 0;
    if (!ReadPacked(Pet) || !ReadPacked(Target) || R.Remaining() != 1
        || !Pet || Pet != PetActionBar.PetGuid) return;
    PetActionBar.ComboTarget = Target;
    PetActionBar.ComboPoints = R.ReadU8();
    OnPetComboPointsUpdated.Broadcast();
}
