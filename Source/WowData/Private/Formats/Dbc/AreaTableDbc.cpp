#include "Formats/Dbc/AreaTableDbc.h"

DEFINE_LOG_CATEGORY_STATIC(LogAreaTableDbc, Log, All);

bool FAreaTableDbc::Load(const FDbcParser& Parser)
{
    if (!Parser.IsValid()) return false;

    Entries.Reserve(Parser.GetRecordCount());
    for (uint32 i = 0; i < Parser.GetRecordCount(); ++i)
    {
        FAreaTableDbcEntry E;
        E.ID           = Parser.GetUInt(i, 0);
        E.MapID        = Parser.GetUInt(i, 1);
        E.ParentAreaID = Parser.GetUInt(i, 2);
        E.ExploreFlag  = Parser.GetUInt(i, 3);
        E.Flags        = Parser.GetUInt(i, 4);
        E.AmbienceID   = Parser.GetUInt(i, 7);
        E.ZoneMusicID  = Parser.GetUInt(i, 8);
        E.IntroMusicID = Parser.GetUInt(i, 9);
        E.AreaLevel    = static_cast<int32>(Parser.GetUInt(i, 10));
        E.Name         = Parser.GetString(i, 11);
        E.Team         = Parser.GetUInt(i, 28);
        E.AmbientMultiplier = Parser.GetFloat(i, 34);
        IdIndex.Add(E.ID, Entries.Num());
        Entries.Add(MoveTemp(E));
    }

    UE_LOG(LogAreaTableDbc, Log, TEXT("Loaded AreaTable.dbc: %d records"), Entries.Num());
    return true;
}

bool FAreaTableDbc::LoadAreaGroups(const FDbcParser& Parser)
{
    if (!Parser.IsValid() || Parser.GetFieldCount() != 8) return false;

    FirstAreaByGroup.Reset();
    FirstAreaByGroup.Reserve(Parser.GetRecordCount());
    for (uint32 Row = 0; Row < Parser.GetRecordCount(); ++Row)
    {
        const uint32 GroupId = Parser.GetUInt(Row, 0);
        const uint32 FirstAreaId = Parser.GetUInt(Row, 1);
        if (GroupId && FirstAreaId) FirstAreaByGroup.Add(GroupId, FirstAreaId);
    }
    return true;
}

const FString* FAreaTableDbc::RequiredAreaName(int32 AreaGroupId) const
{
    if (AreaGroupId <= 0) return nullptr;

    // The trade-skill label is the first area even when the group also contains other valid areas.
    const uint32* AreaId = FirstAreaByGroup.Find(static_cast<uint32>(AreaGroupId));
    const FAreaTableDbcEntry* Area = AreaId ? GetById(*AreaId) : nullptr;
    return Area ? &Area->Name : nullptr;
}

const FAreaTableDbcEntry* FAreaTableDbc::GetById(uint32 ID) const
{
    const int32* Idx = IdIndex.Find(ID);
    return Idx ? &Entries[*Idx] : nullptr;
}

float FAreaTableDbc::GetCharacterAmbientScale(uint32 AreaId) const
{
    const FAreaTableDbcEntry* Area = GetById(AreaId);
    if (Area && Area->ParentAreaID && !(Area->Flags & 0x2000))
        Area = GetById(Area->ParentAreaID);
    return Area ? 1.f + 2.f * Area->AmbientMultiplier : 1.f;
}
