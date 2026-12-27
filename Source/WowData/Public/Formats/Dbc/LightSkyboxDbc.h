#pragma once

#include "CoreMinimal.h"
#include "Formats/DbcParser.h"

struct FLightSkyboxDbcEntry
{
    uint32 ID = 0;
    FString ModelPath;
    uint32 Flags = 0;
};

class WOWDATA_API FLightSkyboxDbc
{
public:
    bool Load(const FDbcParser& Parser);
    const FLightSkyboxDbcEntry* GetById(uint32 ID) const { return Entries.Find(ID); }

private:
    TMap<uint32, FLightSkyboxDbcEntry> Entries;
};
