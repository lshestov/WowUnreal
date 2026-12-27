#include "Formats/Dbc/LightSkyboxDbc.h"

DEFINE_LOG_CATEGORY_STATIC(LogLightSkyboxDbc, Log, All);

bool FLightSkyboxDbc::Load(const FDbcParser& Parser)
{
    Entries.Reset();
    if (!Parser.IsValid() || Parser.GetFieldCount() != 3 || Parser.GetRecordSize() != 12)
        return false;

    Entries.Reserve(Parser.GetRecordCount());
    for (uint32 Index = 0; Index < Parser.GetRecordCount(); ++Index)
    {
        FLightSkyboxDbcEntry Entry;
        Entry.ID = Parser.GetUInt(Index, 0);
        Entry.ModelPath = Parser.GetString(Index, 1);
        Entry.Flags = Parser.GetUInt(Index, 2);
        Entry.ModelPath.ReplaceInline(TEXT("/"), TEXT("\\"));
        if (Entry.ModelPath.EndsWith(TEXT(".mdx")) || Entry.ModelPath.EndsWith(TEXT(".mdl")))
            Entry.ModelPath = Entry.ModelPath.LeftChop(4) + TEXT(".m2");
        Entries.Add(Entry.ID, MoveTemp(Entry));
    }

    UE_LOG(LogLightSkyboxDbc, Log, TEXT("Loaded LightSkybox.dbc: %d records"), Entries.Num());
    return true;
}
