#include "WowSkyboxSelection.h"
#include "WowZoneLighting.h"

FWowSkyboxSelection FWowSkyboxSelection::Select(const FWowZoneLighting& Lighting, int32 LightBand,
    uint32 OverrideLightParam, TFunctionRef<uint32(uint32)> FindSkyboxId,
    TFunctionRef<const FLightSkyboxDbcEntry*(uint32)> FindSkybox)
{
    if (LightBand < 0 || LightBand >= static_cast<int32>(UE_ARRAY_COUNT(FLightDbcEntry::ParamIDs)))
        return {};
    struct FBlend
    {
        uint32 ID;
        float Weight;
    };
    TArray<FBlend, TInlineAllocator<3>> Blends;
    bool bHasAreaLights = false;
    Lighting.VisitLayers([&](const FLightDbcEntry& Light, float Weight)
    {
        bHasAreaLights = true;
        // The last global record is the base slot in DayNight::LightLoad.
        if (Light.IsGlobal()) Blends.Reset();
        const uint32 Param = Light.ParamIDs[LightBand];
        const uint32 ID = Param ? FindSkyboxId(Param) : 0;
        if (!ID || Weight <= 0.f) return;

        if (FBlend* Blend = Blends.FindByPredicate([ID](const FBlend& Entry) { return Entry.ID == ID; }))
            Blend->Weight = FMath::Min(Blend->Weight + Weight, 1.f);
        else if (Blends.Num() < 3)
            Blends.Add({ID, Weight});
    });

    FWowSkyboxSelection Selection;
    for (const FBlend& Blend : Blends)
    {
        if (const auto* Skybox = FindSkybox(Blend.ID))
        {
            FWowSkyboxLayer Layer{*Skybox, Blend.Weight};
            if (Layer.ReplacesBase()) Selection.AreaLayers.Reset();
            Selection.AreaLayers.Add(MoveTemp(Layer));
        }
    }
    if (bHasAreaLights && OverrideLightParam)
    {
        const uint32 ID = FindSkyboxId(OverrideLightParam);
        if (const auto* Skybox = ID ? FindSkybox(ID) : nullptr)
            Selection.Override = FWowSkyboxLayer{*Skybox, 1.f};
    }
    return Selection;
}

FWowSkyboxDrawPlan FWowSkyboxSelection::BuildDrawPlan(bool bShowSky,
    TFunctionRef<bool(const FWowSkyboxLayer&)> IsDrawable) const
{
    FWowSkyboxDrawPlan Plan;
    if (!bShowSky) return Plan;

    Plan.bDrawBase = true;
    // At full weight, a model request skips the area draws even while it loads.
    const bool bHasOverride = Override.IsSet() && Override->HasModel();
    const bool bDrawArea = !bHasOverride || Override->Weight < 1.f;
    for (const FWowSkyboxLayer& Layer : AreaLayers)
    {
        if (!Layer.HasModel() || !IsDrawable(Layer)) continue;
        if (Layer.ReplacesBase()) Plan.bDrawBase = false;
        if (bDrawArea) Plan.Layers.Add(Layer);
    }
    if (bHasOverride && Override->Weight > 0.f && IsDrawable(*Override))
    {
        if (Override->Weight > .99f) Plan.bDrawBase = false;
        Plan.Layers.Add(*Override);
    }
    return Plan;
}
