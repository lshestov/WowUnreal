#pragma once

#include "CoreMinimal.h"
#include "Formats/Dbc/LightSkyboxDbc.h"

class FWowZoneLighting;

struct FWowSkyboxLayer
{
    FLightSkyboxDbcEntry Skybox;
    float Weight = 0.f;

    bool HasModel() const { return !Skybox.ModelPath.IsEmpty(); }
    bool ReplacesBase() const { return Weight > .99f && (Skybox.Flags & 2) == 0; }
};

struct FWowSkyboxDrawPlan
{
    TArray<FWowSkyboxLayer, TInlineAllocator<4>> Layers;
    bool bDrawBase = false;
};

// Exterior light-source selection. A renderer supplies scene visibility and model readiness.
struct WOWWORLD_API FWowSkyboxSelection
{
    TArray<FWowSkyboxLayer, TInlineAllocator<3>> AreaLayers;
    TOptional<FWowSkyboxLayer> Override;

    static FWowSkyboxSelection Select(const FWowZoneLighting& Lighting, int32 LightBand,
        uint32 OverrideLightParam, TFunctionRef<uint32(uint32)> FindSkyboxId,
        TFunctionRef<const FLightSkyboxDbcEntry*(uint32)> FindSkybox);

    FWowSkyboxDrawPlan BuildDrawPlan(bool bShowSky,
        TFunctionRef<bool(const FWowSkyboxLayer&)> IsDrawable) const;
};
