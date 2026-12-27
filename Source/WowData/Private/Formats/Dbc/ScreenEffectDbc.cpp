#include "Formats/Dbc/ScreenEffectDbc.h"

#include "Formats/DbcParser.h"

bool FScreenEffectDbc::Load(const FDbcParser& Parser)
{
    constexpr uint32 FieldCount = 10;
    if (!Parser.IsValid() || Parser.GetFieldCount() != FieldCount || Parser.GetRecordSize() != FieldCount * sizeof(uint32))
        return false;

    Entries.Reset();
    Entries.Reserve(Parser.GetRecordCount());
    for (uint32 Row = 0; Row < Parser.GetRecordCount(); ++Row)
    {
        FScreenEffectDbcEntry Entry;
        Entry.ID = Parser.GetUInt(Row, 0);
        Entry.Name = Parser.GetString(Row, 1);
        Entry.Effect = static_cast<int32>(Parser.GetUInt(Row, 2));
        for (int32 ParamIndex = 0; ParamIndex < UE_ARRAY_COUNT(Entry.Params); ++ParamIndex)
            Entry.Params[ParamIndex] = static_cast<int32>(Parser.GetUInt(Row, 3 + ParamIndex));
        Entry.LightParamsID = static_cast<int32>(Parser.GetUInt(Row, 7));
        Entry.SoundAmbienceID = static_cast<int32>(Parser.GetUInt(Row, 8));
        Entry.ZoneMusicID = static_cast<int32>(Parser.GetUInt(Row, 9));
        Entries.Add(Entry.ID, MoveTemp(Entry));
    }
    return true;
}
