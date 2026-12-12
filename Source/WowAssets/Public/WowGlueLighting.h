#pragma once

#include "CoreMinimal.h"

/** Login model lighting in the same local space as the skinned vertices. */
struct WOWASSETS_API FWowGlueLighting
{
    struct FPoint
    {
        FVector Position;
        FLinearColor Color;
    };

    FLinearColor Ambient = FLinearColor::Black;
    FLinearColor Diffuse = FLinearColor::Black;
    FVector Direction = FVector::DownVector;
    TArray<FPoint, TInlineAllocator<4>> Points;

    FLinearColor Shade(const FVector& Position, const FVector& Normal) const;
};
