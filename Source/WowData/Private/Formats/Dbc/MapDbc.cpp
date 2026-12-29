#include "Formats/Dbc/MapDbc.h"

DEFINE_LOG_CATEGORY_STATIC(LogMapDbc, Log, All);

bool FMapDbc::Load(const FDbcParser& Parser)
{
    if (!Parser.IsValid() || Parser.GetFieldCount() != 66) return false;

    Entries.Reserve(Parser.GetRecordCount());
    for (uint32 i = 0; i < Parser.GetRecordCount(); ++i)
    {
        FMapDbcEntry E;
        E.ID           = Parser.GetUInt(i, 0);
        E.InternalName = Parser.GetString(i, 1);
        E.MapType      = Parser.GetUInt(i, 2);
        E.Flags        = Parser.GetUInt(i, 3);
        E.Name         = Parser.GetString(i, 5);
        E.LoadingScreenID = Parser.GetUInt(i, 57);
        E.MinimapIconScale = Parser.GetFloat(i, 58);
        E.LinkedZone   = Parser.GetUInt(i, 22);
        E.TimeOfDayOverride = static_cast<int32>(Parser.GetUInt(i, 62));
        E.ExpansionID  = Parser.GetUInt(i, 63);
        E.MaxPlayers   = Parser.GetUInt(i, 65);
        IdIndex.Add(E.ID, Entries.Num());
        Entries.Add(MoveTemp(E));
    }

    UE_LOG(LogMapDbc, Log, TEXT("Loaded Map.dbc: %d records"), Entries.Num());
    return true;
}

const FMapDbcEntry* FMapDbc::GetById(uint32 ID) const
{
    const int32* Idx = IdIndex.Find(ID);
    return Idx ? &Entries[*Idx] : nullptr;
}

bool FMapDbc::LoadDifficulties(const FDbcParser& Parser)
{
    if (!Parser.IsValid() || Parser.GetFieldCount()!=23) return false;
    Difficulties.Reset();
    for (uint32 Row=0; Row<Parser.GetRecordCount(); ++Row)
    {
        const uint64 Key = (uint64(Parser.GetUInt(Row,1)) << 32) | Parser.GetUInt(Row,2);
        Difficulties.Add(Key, {Parser.GetString(Row,22), Parser.GetUInt(Row,21), Parser.GetUInt(Row,20)});
    }
    return true;
}

const FMapDbc::FDifficulty* FMapDbc::GetDifficulty(uint32 MapId,uint32 Difficulty) const
{
    return Difficulties.Find((uint64(MapId) << 32) | Difficulty);
}
