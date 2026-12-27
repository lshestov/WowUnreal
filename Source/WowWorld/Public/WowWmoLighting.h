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

/** One prepared MOCV per vertex, with group-wide ambient and transition metadata. */
struct WOWWORLD_API FWowWmoVertexLighting
{
    int32 Num() const { return VertexCount; }
    bool IsValidIndex(int32 Index) const { return Index >= 0 && Index < VertexCount; }
    FLinearColor SurfaceColor(int32 Index) const;
    FLinearColor RoomColor(int32 Index) const;
    TOptional<FColor> SampleUnitFloor(const FIntVector& Face, const FVector3f& Point,
        const FVector3f& A, const FVector3f& B, const FVector3f& C) const;

private:
    friend struct FWowWmoLighting;
    FColor VertexColor(int32 Index) const;
    float OutdoorWeight(int32 Index, uint8 Alpha) const;
    TArray<FColor> Vertices;
    FColor Ambient = FColor::Black;
    int32 VertexCount = 0;
    int32 FirstExterior = 0;
    bool bExterior = false;
    bool bUnifiedExterior = false;
};

/** WotLK vertex-light preparation. RGB is encoded light and A is outdoor weight. */
struct WOWWORLD_API FWowWmoLighting
{
    static bool UsesUnifiedExteriorLighting(const FWmoRootData& Root, const FWmoGroupData& Group);
    static FWowWmoVertexLighting PrepareVertices(const FWmoRootData& Root, const FWmoGroupData& Group);
    static TArray<FLinearColor> Prepare(const FWmoRootData& Root, const FWmoGroupData& Group);
    static float PortalWeight(const FWmoRootData& Root,const FWmoGroupData& Group,const FVector& Position);
    static FLinearColor UnitAmbient(const FLinearColor& Floor);
    static FLinearColor UnitDiffuse(const FLinearColor& Floor);
    // Both band colours and the result use the original display-space RGB.
    static FWowWmoUnitLighting ResolveUnit(const FLinearColor& Floor, const FLinearColor& OutdoorAmbient,
        const FLinearColor& OutdoorDiffuse, float OutdoorWeight, float AreaScale);
};
