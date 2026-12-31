#pragma once

#include "CoreMinimal.h"

class AActor;
class AWowGameplayController;
class FJsonObject;

struct FWowViewDepthSnapshot
{
    static TSharedPtr<FJsonObject> Capture(AWowGameplayController& Controller, const FVector2D& Pointer,
        const TMap<const AActor*, FString>& Entities, bool bCompareLighting, bool bApplyCameraOcclusion = false);
};
