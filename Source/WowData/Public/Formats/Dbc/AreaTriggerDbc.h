#pragma once

#include "CoreMinimal.h"

class FDbcParser;

struct FAreaTriggerDbcEntry
{
    uint32 Id = 0;
    FVector Center = FVector::ZeroVector;
    float Radius = 0.0f;
    FVector HalfExtent = FVector::ZeroVector;
    float YawRadians = 0.0f;

    WOWDATA_API bool Contains(const FVector& Position) const;
};

class WOWDATA_API FAreaTriggerDbc
{
public:
    bool Load(const FDbcParser& Parser);

    // Retain the current volume until exit, matching the original client even
    // when multiple volumes overlap. Return only a newly entered trigger.
    uint32 Update(uint32 MapId, const FVector& Position, uint32& ActiveId) const;

private:
    TMap<uint32, TArray<FAreaTriggerDbcEntry>> EntriesByMap;
};
