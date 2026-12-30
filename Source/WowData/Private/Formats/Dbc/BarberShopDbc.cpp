#include "Formats/Dbc/BarberShopDbc.h"
#include "Formats/DbcParser.h"

namespace
{
uint32 StyleKey(uint8 Race, uint8 Gender, uint8 Slot, uint8 Variation)
{
    return (uint32(Race) << 24) | (uint32(Gender) << 16) | (uint32(Slot) << 8) | Variation;
}
}

bool FBarberShopDbc::LoadStyles(const FDbcParser& Parser)
{
    Styles.Reset();
    if (!Parser.IsValid() || Parser.GetFieldCount() != 40) return false;

    TMap<uint32, FWowBarberStyle> Parsed;
    for (uint32 Row = 0; Row < Parser.GetRecordCount(); ++Row)
    {
        const uint32 Type = Parser.GetUInt(Row, 1);
        if (Type != 0 && Type != 2 && Type != 3) continue;

        const uint32 Id = Parser.GetUInt(Row, 0);
        const uint32 Race = Parser.GetUInt(Row, 37);
        const uint32 Gender = Parser.GetUInt(Row, 38);
        const uint32 Variation = Parser.GetUInt(Row, 39);
        const float Modifier = Parser.GetFloat(Row, 36);
        if (!Id || !Race || Race > MAX_uint8 || Gender > 1 || Variation > MAX_uint8 ||
            !FMath::IsFinite(Modifier) || Modifier < 0.f || Modifier > 1.f)
            return false;

        const uint32 Key = StyleKey(uint8(Race), uint8(Gender), uint8(Type + 1), uint8(Variation));
        if (Parsed.Contains(Key)) return false;
        FWowBarberStyle& Style = Parsed.FindOrAdd(Key);
        Style.Id = Id;
        Style.CostModifier = Modifier;
        Style.Name = Parser.GetString(Row, 2);
        Style.Description = Parser.GetString(Row, 19);
    }

    Styles = MoveTemp(Parsed);
    return !Styles.IsEmpty();
}

bool FBarberShopDbc::LoadBaseCosts(const FDbcParser& Parser)
{
    BaseCosts.Reset();
    if (!Parser.IsValid() || Parser.GetFieldCount() != 1) return false;

    TArray<float> Parsed;
    Parsed.Reserve(Parser.GetRecordCount());
    for (uint32 Row = 0; Row < Parser.GetRecordCount(); ++Row)
    {
        const float Cost = Parser.GetFloat(Row, 0);
        // All three charged styles together must fit the server's signed money delta.
        if (!FMath::IsFinite(Cost) || Cost < 0.f || double(Cost) * 2.5 > double(MAX_int32)) return false;
        Parsed.Add(Cost);
    }
    BaseCosts = MoveTemp(Parsed);
    return !BaseCosts.IsEmpty();
}

const FWowBarberStyle* FBarberShopDbc::FindStyle(uint8 Race, uint8 Gender, uint8 Slot, uint8 Variation) const
{
    return Styles.Find(StyleKey(Race, Gender, Slot, Variation));
}

const float* FBarberShopDbc::FindBaseCost(uint32 Level) const
{
    if (!Level || BaseCosts.IsEmpty()) return nullptr;
    return &BaseCosts[FMath::Min(Level, uint32(BaseCosts.Num())) - 1];
}
