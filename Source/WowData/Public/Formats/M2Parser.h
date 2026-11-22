#pragma once
#include "CoreMinimal.h"
#include "Formats/M2Types.h"

class FMpqManager;

class WOWDATA_API FM2Parser
{
public:
    static bool HasLightTable(const TArray<uint8>& Data);
    static FM2Data Parse(const TArray<uint8>& M2Data, const TArray<uint8>& SkinData,
        const FMpqManager* Mpq = nullptr, const FString& ModelPath = FString());
};
