#pragma once
#include "CoreMinimal.h"

struct WOWDATA_API FWmoMaterial
{
    uint32 Flags = 0;
    uint32 Shader = 0;
    uint32 BlendMode = 0;
    FString TexturePath1;
    FString TexturePath2;
    FColor DiffuseColor = FColor::White;
    FColor EmissiveColor = FColor::Black;
};

/** MLIQ liquid vertex (8 bytes): flow/UV data + height */
struct WOWDATA_API FWmoLiquidVertex
{
    float Height = 0.0f;
    uint8 Flow1 = 0;    // Water depth, or low byte of magma S
    uint8 Flow2 = 0;    // Water flow, or high byte of magma S
    uint8 FlowPct = 0;
    uint8 Filler = 0;
};

/** Parsed MLIQ liquid data from a WMO group */
struct WOWDATA_API FWmoLiquidData
{
    static constexpr double TileSize = 25.0 / 6.0;

    uint32 XVerts = 0;     // vertex grid width
    uint32 YVerts = 0;     // vertex grid height
    FVector Position = FVector::ZeroVector;  // base position offset
    uint32 XTiles = 0;
    uint32 YTiles = 0;
    uint16 MaterialId = 0; // Index into the WMO root's MOMT table
    TArray<FWmoLiquidVertex> Vertices;
    TArray<uint8> TileFlags;

    static bool IsWet(uint8 Flags) { return (Flags & 0x0F) != 0x0F; }
    bool HasLiquid() const { return XTiles > 0 && YTiles > 0 && !TileFlags.IsEmpty(); }
    TOptional<double> SampleHeight(double ModelX, double ModelY) const;
};

struct FWmoFogBand
{
    float End = 0.0f;
    float StartMultiplier = 0.0f;
    FColor Color = FColor::Black;
};

struct FWmoFog
{
    uint32 Flags = 0;
    FWmoFogBand Underwater;
};

struct WOWDATA_API FWmoGroupData
{
    TArray<FVector> Vertices;
    TArray<FVector> Normals;
    TArray<FVector2D> TexCoords;
    TArray<FVector2D> SecondaryTexCoords;
    TArray<uint16> Indices;
    struct FTriangleMaterial { uint8 Flags = 0; uint8 Material = 0; };
    TArray<FTriangleMaterial> TriangleMaterials;
    TArray<uint16> BspFaceRefs;
    bool HasCollision(int32 Triangle) const
    {
        if (!TriangleMaterials.IsValidIndex(Triangle)) return true;
        const auto& Face = TriangleMaterials[Triangle];
        return (Face.Flags & 0x08) || ((Face.Flags & 0x20) && !(Face.Flags & 0x04)) || Face.Material == 0xFF;
    }
    TArray<FColor> VertexColors;
    TArray<uint8> CompositeBlendWeights;
    struct FBatch { uint32 IndexStart=0; uint16 IndexCount=0; uint16 VertexStart=0; uint16 VertexEnd=0; uint8 MaterialIndex=0; };
    TArray<FBatch> Batches;
    FBox BoundingBox = FBox(ForceInit);
    uint32 Flags = 0;
    uint32 GroupId = 0;
    uint32 GroupLiquid = 0;
    uint16 PortalStart = 0, PortalCount = 0;
    uint16 TransitionBatchCount = 0, InteriorBatchCount = 0, ExteriorBatchCount = 0;
    TArray<uint16> DoodadRefs;
    FWmoLiquidData Liquid;
    uint32 ResolveLiquidType(uint32 RootFlags) const;
    bool bIsValid = false;
};

struct WOWDATA_API FWmoRootData
{
    TArray<FWmoMaterial> Materials;
    TArray<FWmoFog> Fogs;
    uint32 NumGroups = 0;
    TArray<FBox> GroupBounds;
    TArray<uint32> GroupFlags;
    FColor AmbientColor = FColor::Black;
    uint32 RootId = 0;
    struct FPortal { uint16 Start=0, Count=0; FVector Normal=FVector::ZeroVector; float Distance=0; };
    struct FPortalRef { uint16 Portal=0, Group=0; int16 Side=0; };
    TArray<FVector> PortalVertices;
    TArray<FPortal> Portals;
    TArray<FPortalRef> PortalRefs;
    TArray<FString> DoodadPaths;
    struct FDoodadSet {uint32 First=0,Count=0;};
    struct FDoodad
    {
        FString Path;
        uint32 NameOffset=0;
        uint8 Flags=0;
        FVector Position=FVector::ZeroVector;
        FQuat Rotation=FQuat::Identity;
        float Scale=1;
        FColor Color=FColor::White;
    };
    TArray<FDoodadSet> DoodadSets;
    TArray<FDoodad> Doodads;
    bool IsDoodadInSet(int32 Index,int32 Selected) const
    {
        const auto Contains=[&](int32 Set){return DoodadSets.IsValidIndex(Set) && Index>=int64(DoodadSets[Set].First) && uint64(Index)<uint64(DoodadSets[Set].First)+DoodadSets[Set].Count;};
        return Index>=0 && (Contains(0) || (Selected!=0 && Contains(Selected)));
    }
    FBox BoundingBox = FBox(ForceInit);
    uint32 Flags = 0;
    bool bIsValid = false;
};
