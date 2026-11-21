#include "Formats/Dbc/AreaTriggerDbc.h"
#include "Formats/DbcParser.h"

bool FAreaTriggerDbcEntry::Contains(const FVector& Position) const
{
    const FVector Offset = Position - Center;
    if (Radius > 0.0f)
        return Offset.SizeSquared() <= FMath::Square(Radius);

    if (FMath::Abs(Offset.Z) >= HalfExtent.Z)
        return false;

    const FVector Local = Offset.RotateAngleAxisRad(-YawRadians, FVector::UpVector);
    return FMath::Abs(Local.X) < HalfExtent.X && FMath::Abs(Local.Y) < HalfExtent.Y;
}

bool FAreaTriggerDbc::Load(const FDbcParser& Parser)
{
    EntriesByMap.Reset();
    if (!Parser.IsValid() || Parser.GetFieldCount() != 10 || Parser.GetRecordSize() != 40)
        return false;

    for (uint32 Index = 0; Index < Parser.GetRecordCount(); ++Index)
    {
        FAreaTriggerDbcEntry Entry;
        Entry.Id = Parser.GetUInt(Index, 0);
        Entry.Center = FVector(Parser.GetFloat(Index, 2), Parser.GetFloat(Index, 3), Parser.GetFloat(Index, 4));
        Entry.Radius = Parser.GetFloat(Index, 5);
        Entry.HalfExtent = FVector(Parser.GetFloat(Index, 6), Parser.GetFloat(Index, 7), Parser.GetFloat(Index, 8)) * 0.5;
        Entry.YawRadians = Parser.GetFloat(Index, 9);
        EntriesByMap.FindOrAdd(Parser.GetUInt(Index, 1)).Add(Entry);
    }
    return true;
}

uint32 FAreaTriggerDbc::Update(uint32 MapId, const FVector& Position, uint32& ActiveId) const
{
    const auto* Entries = EntriesByMap.Find(MapId);
    if (Entries && ActiveId != 0)
    {
        const auto* Active = Entries->FindByPredicate([ActiveId](const FAreaTriggerDbcEntry& Entry) { return Entry.Id == ActiveId; });
        if (Active && Active->Contains(Position))
            return 0;
    }

    ActiveId = 0;
    if (Entries)
    {
        const auto* Entered = Entries->FindByPredicate([&Position](const FAreaTriggerDbcEntry& Entry) { return Entry.Contains(Position); });
        if (Entered)
            ActiveId = Entered->Id;
    }
    return ActiveId;
}
