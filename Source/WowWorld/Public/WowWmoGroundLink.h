#pragma once

#include "CoreMinimal.h"
#include "Templates/Function.h"

struct FWmoGroupData;

/** Lightweight color-query BVH over MOPY ground faces in the WMO's BSP. */
struct WOWWORLD_API FWowWmoGroundLink
{
    struct FHit
    {
        uint16 Face = 0;
        FIntVector Vertices = FIntVector::ZeroValue;
        FVector3f Point = FVector3f::ZeroVector;
        float Time = 1.f;
    };

    static FWowWmoGroundLink Build(const FWmoGroupData& Group);
    bool IsEmpty() const { return Faces.IsEmpty(); }
    TOptional<FHit> Find(const FVector3f& Start, const FVector3f& End,
        TFunctionRef<FVector3f(uint16)> VertexAt, float MaxTime = 1.f) const;

    // A group with no movement collision cannot borrow its procedural vertices.
    TArray<FVector3f> LocalVertices;

private:
    struct FFace
    {
        uint16 A, B, C, SourceIndex;
    };
    struct FNode
    {
        FBox3f Bounds = FBox3f(ForceInit);
        int32 Index = 0;
        int32 Count = 0; // A branch stores its right child in Index.
    };
    TArray<FFace> Faces;
    TArray<FNode> Nodes;
};
