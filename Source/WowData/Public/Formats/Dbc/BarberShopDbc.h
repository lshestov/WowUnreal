#pragma once

#include "CoreMinimal.h"

class FDbcParser;

struct FWowBarberStyle
{
    uint32 Id = 0;
    float CostModifier = 0;
    FString Name;
    FString Description;
};

class FBarberShopDbc
{
public:
    bool LoadStyles(const FDbcParser& Parser);
    bool LoadBaseCosts(const FDbcParser& Parser);
    const FWowBarberStyle* FindStyle(uint8 Race, uint8 Gender, uint8 Slot, uint8 Variation) const;
    const float* FindBaseCost(uint32 Level) const;

private:
    TMap<uint32, FWowBarberStyle> Styles;
    TArray<float> BaseCosts;
};
