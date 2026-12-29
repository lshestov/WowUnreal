#pragma once
#include "CoreMinimal.h"
#include "Engine/AssetUserData.h"
#include "WowPortraitCameraData.generated.h"

/** Authored M2 portrait and paper doll views in component coordinates. */
UCLASS()
class WOWASSETS_API UWowPortraitCameraData : public UAssetUserData
{
    GENERATED_BODY()
public:
    UPROPERTY() FVector Position=FVector::ZeroVector;
    UPROPERTY() FVector Target=FVector::ZeroVector;
    UPROPERTY() float SquareFovDegrees=0;
    UPROPERTY() FVector PaperDollPosition=FVector::ZeroVector;
    UPROPERTY() FVector PaperDollTarget=FVector::ZeroVector;
    UPROPERTY() float PaperDollFov=0; // Original angle in radians, before aspect conversion.
    UPROPERTY() TArray<int32> PreserveMaterialSlots;
};
