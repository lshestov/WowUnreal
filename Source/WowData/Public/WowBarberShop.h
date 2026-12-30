#pragma once

#include "CoreMinimal.h"

struct FWowBarberStyle;

struct WOWDATA_API FWowBarberAppearance
{
    uint8 Skin = 0;
    uint8 Hair = 0;
    uint8 Color = 0;
    uint8 Facial = 0;

    bool operator==(const FWowBarberAppearance& Other) const
    {
        return Skin == Other.Skin && Hair == Other.Hair && Color == Other.Color && Facial == Other.Facial;
    }
};

struct WOWDATA_API FWowBarberSelection
{
    FWowBarberAppearance Original;
    FWowBarberAppearance Current;

    bool Initialize(uint8 Race, uint8 Gender, uint8 ClassId, uint32 Level, const FWowBarberAppearance& Appearance);
    bool CanAlterSkin() const;
    bool Next(int32 Slot, bool bBackward);
    void Reset();
    bool IsCurrent(int32 Slot) const;
    FString Name(int32 Slot) const;
    FString Description(int32 Slot) const;
    uint32 Cost(int32 Slot) const;
    uint32 TotalCost() const;
    uint32 StyleId(int32 Slot) const;
    FString HairLabel() const;
    FString FacialLabel() const;

private:
    const FWowBarberStyle* Style(int32 Slot) const;

    uint8 RaceId = 0;
    uint8 Sex = 0;
    float BaseCost = 0;
    bool bInitialized = false;
    FString HairToken = TEXT("NORMAL");
    FString FacialToken = TEXT("NORMAL");
    TArray<uint8> HairStyles;
    TArray<uint8> TexturedFacialStyles;
    TArray<uint8> FacialGeosets;
    TArray<uint8> SkinColors;
    TMap<uint8, TArray<uint8>> HairColors;
    TMap<uint8, TArray<uint8>> FacialColors;
    TMap<uint8, uint16> FacialColorLimits;
};
