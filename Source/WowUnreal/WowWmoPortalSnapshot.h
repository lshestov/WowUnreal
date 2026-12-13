#pragma once

#include "CoreMinimal.h"

class APlayerController;
class FJsonObject;

TSharedPtr<FJsonObject> WowWmoPortalSnapshot(APlayerController& Controller, uint32 MapId, const FJsonObject& Step);

#if !UE_BUILD_SHIPPING
class UStaticMeshComponent;

class FWowWmoRenderMask
{
public:
    ~FWowWmoRenderMask();
    FString Apply(APlayerController& Controller, uint32 MapId, const FJsonObject& Step);
    void Restore();

private:
    struct FMeshState
    {
        TWeakObjectPtr<UStaticMeshComponent> Mesh;
        bool bMainPass;
        bool bDepthPass;
    };
    TArray<FMeshState> Saved;
};
#endif
