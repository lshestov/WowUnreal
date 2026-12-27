#pragma once
#include "CoreMinimal.h"
#include "Formats/WmoTypes.h"

class UStaticMeshComponent;

// A placement can be referenced by several streamed rooms. Any exterior-lit
// reference takes precedence, including one discovered after the mesh appears.
struct FWowWmoPropLight
{
    FColor Tint = FColor::Black;
    bool Interior = true;
    void UseOutdoorLight();
    void Bind(UStaticMeshComponent* Component, int32 Instance = INDEX_NONE);
private:
    TWeakObjectPtr<UStaticMeshComponent> Visual;
    int32 InstanceIndex = INDEX_NONE;
    void Update() const;
};

struct FWowWmoUnitLighting
{
    FLinearColor Ambient;
    FLinearColor Diffuse;
    float DiffuseScale;
};

/** WotLK vertex-light preparation. RGB is encoded light and A is outdoor weight. */
struct WOWWORLD_API FWowWmoLighting
{
    static bool UsesUnifiedExteriorLighting(const FWmoRootData& Root, const FWmoGroupData& Group);
    // Surface RGB is stored as the prepared MOCV bytes. The material applies
    // the stock factor of two after interpolation, independently of unit lighting.
    static TArray<FLinearColor> Prepare(const FWmoRootData& Root, const FWmoGroupData& Group,
        TArray<FLinearColor>* SurfaceColors = nullptr);
    static float PortalWeight(const FWmoRootData& Root,const FWmoGroupData& Group,const FVector& Position);
    static FLinearColor UnitAmbient(const FLinearColor& Floor);
    static FLinearColor UnitDiffuse(const FLinearColor& Floor);
    // Both band colours and the result use the original display-space RGB.
    static FWowWmoUnitLighting ResolveUnit(const FLinearColor& Floor, const FLinearColor& OutdoorAmbient,
        const FLinearColor& OutdoorDiffuse, float OutdoorWeight, float AreaScale);
};
