#pragma once

#include "CoreMinimal.h"
#include "Formats/Dbc/LightDbc.h"

// One ordered stack drives the sky, fog, water and unit light bands.
class WOWWORLD_API FWowZoneLighting
{
public:
    void Resolve(int32 MapId, TConstArrayView<const FLightDbcEntry*> Lights,
        FVector Camera, FVector Reference);

    void VisitLayers(TFunctionRef<void(const FLightDbcEntry&, float)> Visit) const
    {
        for (const FLayer& Layer : Layers)
            Visit(*Layer.Light, Layer.Weight);
    }

    template<typename T, typename Sampler>
    TOptional<T> Sample(int32 Band, Sampler Read) const
    {
        TOptional<T> Value;
        for (const FLayer& Layer : Layers)
        {
            const uint32 Param = Layer.Light->ParamIDs[Band];
            if (!Param) continue;
            const T Source = Read(Param);
            Value = Value.IsSet() ? FMath::Lerp(Value.GetValue(), Source, Layer.Weight) : Source;
        }
        return Value;
    }

private:
    struct FLayer
    {
        const FLightDbcEntry* Light;
        float Weight;
    };
    TArray<FLayer, TInlineAllocator<8>> Layers;
};
