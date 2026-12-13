#pragma once
#include "CoreMinimal.h"
#include "Engine/AssetUserData.h"
#include "WowM2SectionData.generated.h"

/** M2 render flags indexed by the material slots that survived geoset filtering. */
UCLASS()
class WOWASSETS_API UWowM2SectionData : public UAssetUserData
{
    GENERATED_BODY()
public:
    UPROPERTY() TArray<uint16> RenderFlags;
};
