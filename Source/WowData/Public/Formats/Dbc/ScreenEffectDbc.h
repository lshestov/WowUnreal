#pragma once

#include "CoreMinimal.h"

class FDbcParser;

struct FScreenEffectDbcEntry
{
    uint32 ID = 0;
    FString Name;
    int32 Effect = 0;
    int32 Params[4] = {};
    int32 LightParamsID = -1;
    int32 SoundAmbienceID = 0;
    int32 ZoneMusicID = 0;
};

class WOWDATA_API FScreenEffectDbc
{
public:
    bool Load(const FDbcParser& Parser);
    const FScreenEffectDbcEntry* GetById(uint32 ID) const { return Entries.Find(ID); }

private:
    TMap<uint32, FScreenEffectDbcEntry> Entries;
};
