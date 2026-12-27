#include "WowWmoGroundLink.h"
#include "Formats/WmoTypes.h"

namespace
{
constexpr float EdgeTolerance = .002f;

bool IsGroundFace(uint8 Flags)
{
    // BspQuery_SegmentLink gives ground priority to 0x20, then tests
    // interior-only 0x08 before the independent ground flag 0x04.
    return !(Flags & 0x82) && ((Flags & 0x20) || ((Flags & 0x04) && !(Flags & 0x08)));
}
}

FWowWmoGroundLink FWowWmoGroundLink::Build(const FWmoGroupData& Group)
{
    FWowWmoGroundLink Result;
    struct FBuildFace
    {
        FFace Face;
        FBox3f Bounds;
    };
    TArray<FBuildFace> Pending;
    TBitArray<> Seen(false, Group.Indices.Num() / 3);
    for (uint16 SourceIndex : Group.BspFaceRefs)
    {
        if (!Seen.IsValidIndex(SourceIndex) || Seen[SourceIndex] || !Group.TriangleMaterials.IsValidIndex(SourceIndex))
            continue;
        Seen[SourceIndex] = true;
        if (!IsGroundFace(Group.TriangleMaterials[SourceIndex].Flags)) continue;
        const int32 Offset = int32(SourceIndex) * 3;
        const FFace Face{Group.Indices[Offset], Group.Indices[Offset + 1], Group.Indices[Offset + 2], SourceIndex};
        if (!Group.Vertices.IsValidIndex(Face.A) || !Group.Vertices.IsValidIndex(Face.B)
            || !Group.Vertices.IsValidIndex(Face.C)) continue;
        const FVector3f A(Group.Vertices[Face.A]), B(Group.Vertices[Face.B]), C(Group.Vertices[Face.C]);
        if (A.ContainsNaN() || B.ContainsNaN() || C.ContainsNaN()) continue;
        FBox3f Bounds(ForceInit);
        Bounds += A;
        Bounds += B;
        Bounds += C;
        // The BSP ray accepts a small barycentric margin on triangle edges.
        Pending.Add({Face, Bounds.ExpandBy(Bounds.GetSize().GetMax() * (2.f * EdgeTolerance))});
    }

    if (Pending.IsEmpty()) return Result;
    const auto BuildNode = [&](auto&& Self, int32 Begin, int32 Count) -> int32
    {
        FBox3f Bounds(ForceInit);
        for (int32 Index = Begin; Index < Begin + Count; ++Index) Bounds += Pending[Index].Bounds;
        const int32 Node = Result.Nodes.Num();
        Result.Nodes.Add({Bounds, Begin, Count});
        if (Count > 8)
        {
            const FVector3f Size = Bounds.GetSize();
            const int32 Axis = Size.X >= Size.Y && Size.X >= Size.Z ? 0 : (Size.Y >= Size.Z ? 1 : 2);
            MakeArrayView(Pending).Slice(Begin, Count).Sort([Axis](const FBuildFace& A, const FBuildFace& B)
            {
                return A.Bounds.GetCenter()[Axis] < B.Bounds.GetCenter()[Axis];
            });
            const int32 LeftCount = Count / 2;
            Self(Self, Begin, LeftCount);
            const int32 Right = Self(Self, Begin + LeftCount, Count - LeftCount);
            Result.Nodes[Node].Index = Right;
            Result.Nodes[Node].Count = 0;
        }
        return Node;
    };
    BuildNode(BuildNode, 0, Pending.Num());
    Result.Faces.Reserve(Pending.Num());
    for (const auto& Entry : Pending) Result.Faces.Add(Entry.Face);
    return Result;
}

TOptional<FWowWmoGroundLink::FHit> FWowWmoGroundLink::Find(const FVector3f& Start, const FVector3f& End,
    TFunctionRef<FVector3f(uint16)> VertexAt, float MaxTime) const
{
    const FVector3f Delta = End - Start;
    const float Length = Delta.Size();
    if (Nodes.IsEmpty() || Length <= UE_SMALL_NUMBER) return {};
    const FVector3f Direction = Delta / Length;

    TOptional<FHit> Best;
    TArray<int32, TInlineAllocator<32>> Pending{0};
    while (!Pending.IsEmpty())
    {
        const int32 NodeIndex = Pending.Pop(EAllowShrinking::No);
        const FNode& Node = Nodes[NodeIndex];
        const FVector3f EndOfSearch = Start + Delta * MaxTime;
        const FBox3f SegmentBounds(Start.ComponentMin(EndOfSearch), Start.ComponentMax(EndOfSearch));
        if (!Node.Bounds.Intersect(SegmentBounds)) continue;
        if (Node.Count == 0)
        {
            Pending.Add(Node.Index);
            Pending.Add(NodeIndex + 1);
            continue;
        }
        for (int32 Index = Node.Index; Index < Node.Index + Node.Count; ++Index)
        {
            const auto& Face = Faces[Index];
            const FVector3f A = VertexAt(Face.A), B = VertexAt(Face.B), C = VertexAt(Face.C);
            const FVector3f EdgeB = B - A, EdgeC = C - A;
            const FVector3f Cross = FVector3f::CrossProduct(Direction, EdgeC);
            const float Determinant = FVector3f::DotProduct(EdgeB, Cross);
            if (FMath::Abs(Determinant) < 1.e-6f) continue;
            const float Inverse = 1.f / Determinant;
            const FVector3f Offset = Start - A;
            const float BaryB = FVector3f::DotProduct(Offset, Cross) * Inverse;
            if (BaryB < -EdgeTolerance || BaryB > 1.f + EdgeTolerance) continue;
            const FVector3f Other = FVector3f::CrossProduct(Offset, EdgeB);
            const float BaryC = FVector3f::DotProduct(Direction, Other) * Inverse;
            if (BaryC < -EdgeTolerance || BaryB + BaryC > 1.f + EdgeTolerance) continue;
            const float Time = (FVector3f::DotProduct(EdgeC, Other) * Inverse) / Length;
            if (Time < 0.f || Time > MaxTime) continue;
            if (Best && Time == MaxTime && Face.SourceIndex >= Best->Face) continue;
            MaxTime = Time;
            Best = FHit{Face.SourceIndex, FIntVector(Face.A, Face.B, Face.C), Start + Delta * Time, Time};
        }
    }
    return Best;
}
