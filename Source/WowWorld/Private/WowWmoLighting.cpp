#include "WowWmoLighting.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/World.h"

void FWowWmoPropLight::UseOutdoorLight()
{
    if (!Interior) return;
    Interior = false;
    Update();
}

void FWowWmoPropLight::Bind(UStaticMeshComponent* Component, int32 Instance)
{
    Visual = Component;
    InstanceIndex = Instance;
    Update();
    // Keep the 12340 loop origin per placement even when the mesh is instanced.
    constexpr int32 BillboardEpochIndex = 4;
    if (auto* Instances = Cast<UInstancedStaticMeshComponent>(Component))
    {
        if (Instances->NumCustomDataFloats > BillboardEpochIndex && Instances->GetWorld())
            Instances->SetCustomDataValue(Instance, BillboardEpochIndex, Instances->GetWorld()->GetTimeSeconds(), true);
    }
}

void FWowWmoPropLight::Update() const
{
    UStaticMeshComponent* Component = Visual.Get();
    if (!Component) return;
    const float Values[] = {Tint.R / 255.f, Tint.G / 255.f, Tint.B / 255.f, Interior ? 1.f : 0.f};
    if (InstanceIndex == INDEX_NONE)
        Component->SetCustomPrimitiveDataFloatArray(0, MakeArrayView(Values));
    else if (auto* Instances = Cast<UInstancedStaticMeshComponent>(Component))
    {
        if (Instances->NumCustomDataFloats == UE_ARRAY_COUNT(Values))
        {
            Instances->SetCustomData(InstanceIndex, MakeArrayView(Values), true);
        }
        else
        {
            // A tint update may be triggered by an adjacent room after binding.
            // Update only the lighting slots so the billboard phase stays put.
            for (int32 Index = 0; Index < UE_ARRAY_COUNT(Values); ++Index)
                Instances->SetCustomDataValue(InstanceIndex, Index, Values[Index], Index == UE_ARRAY_COUNT(Values) - 1);
        }
    }
}

FLinearColor FWowWmoLighting::UnitAmbient(const FLinearColor& Floor)
{
    const float Bright=FMath::Max3(Floor.R,Floor.G,Floor.B);
    if(Bright<=SMALL_NUMBER) return FLinearColor::Black;
    FLinearColor Result=Floor*FMath::Min(1.f,(96.f/255.f)/Bright);
    Result.A=1; return Result;
}
FLinearColor FWowWmoLighting::UnitDiffuse(const FLinearColor& Floor)
{
    const float Bright=FMath::Max3(Floor.R,Floor.G,Floor.B);
    if(Bright<=SMALL_NUMBER) return FLinearColor::Black;
    FLinearColor Result=Floor*FMath::Max(1.f,(168.f/255.f)/Bright);
    Result.A=1; return Result;
}

FWowWmoUnitLighting FWowWmoLighting::ResolveUnit(const FLinearColor& Floor, const FLinearColor& OutdoorAmbient,
    const FLinearColor& OutdoorDiffuse, float OutdoorWeight, float AreaScale)
{
    // QueryInteriorLighting blends the bands before CMapEntity::Light scales ambient.
    const FLinearColor Ambient = (FMath::Lerp(UnitAmbient(Floor), OutdoorAmbient, OutdoorWeight) * AreaScale).GetClamped();
    const FLinearColor Diffuse = FMath::Lerp(UnitDiffuse(Floor), OutdoorDiffuse, OutdoorWeight);
    // CMap::UpdateEntity increases directional light towards the exterior of a portal.
    return {Ambient, Diffuse, FMath::Lerp(1.f, 2.5f, OutdoorWeight)};
}

float FWowWmoLighting::PortalWeight(const FWmoRootData& Root,const FWmoGroupData& Group,const FVector& Position)
{
    float Weight=0;
    for(int32 I=Group.PortalStart; I<int32(Group.PortalStart)+Group.PortalCount; ++I)
    {
        if(!Root.PortalRefs.IsValidIndex(I)) break;
        const auto& Ref=Root.PortalRefs[I]; if(!Root.Portals.IsValidIndex(Ref.Portal) || !Root.GroupFlags.IsValidIndex(Ref.Group)) continue;
        const auto& Portal=Root.Portals[Ref.Portal];
        if(Portal.Count<3 || int32(Portal.Start)+Portal.Count>Root.PortalVertices.Num() || Portal.Normal.IsNearlyZero() || Portal.Normal.ContainsNaN() || !FMath::IsFinite(Portal.Distance)) continue;
        const FVector N=Portal.Normal.GetSafeNormal();
        const double Signed=FVector::DotProduct(N,Position)+Portal.Distance/Portal.Normal.Size();
        const FVector Projected=Position-N*Signed;
        bool Inside=true; double Winding=0,EdgeDistance=MAX_dbl;
        for(int32 J=0; J<Portal.Count; ++J)
        {
            const FVector A=Root.PortalVertices[Portal.Start+J],B=Root.PortalVertices[Portal.Start+(J+1)%Portal.Count];
            const double Side=FVector::DotProduct(FVector::CrossProduct(B-A,Projected-A),N);
            if(FMath::Abs(Side)>1.e-6) {if(Winding && Winding*Side<0) Inside=false; Winding=Side;}
            EdgeDistance=FMath::Min(EdgeDistance,FMath::PointDistToSegment(Position,A,B));
        }
        const double Distance=Inside?Signed*(Ref.Side==1?1:-1):EdgeDistance;
        if(Root.GroupFlags[Ref.Group]&0x48) Weight+=FMath::Max(0.,1.-FMath::Max(0.,Distance)*.15);
        else if(Distance>-1 && Distance<1) return 0;
    }
    return FMath::Clamp(Weight,0.f,1.f);
}

bool FWowWmoLighting::UsesUnifiedExteriorLighting(const FWmoRootData& Root, const FWmoGroupData& Group)
{
    return (Root.Flags & 0x2) && (Group.Flags & 0x48) && Group.TransitionBatchCount == 0 &&
        Group.InteriorBatchCount + Group.ExteriorBatchCount == Group.Batches.Num();
}

FColor FWowWmoVertexLighting::VertexColor(int32 Index) const
{
    return Vertices.IsEmpty() ? FColor(0, 0, 0, 0) : Vertices[Index];
}

float FWowWmoVertexLighting::OutdoorWeight(int32 Index, uint8 Alpha) const
{
    return Index < FirstExterior ? Alpha / 255.f : (bExterior ? 1.f : 0.f);
}

FLinearColor FWowWmoVertexLighting::SurfaceColor(int32 Index) const
{
    // The WMO material applies the factor of two after interpolation.
    const FColor Color = VertexColor(Index);
    return FLinearColor(Color.R / 255.f, Color.G / 255.f, Color.B / 255.f, OutdoorWeight(Index, Color.A));
}

FLinearColor FWowWmoVertexLighting::RoomColor(int32 Index) const
{
    const FColor Color = VertexColor(Index);
    const FColor RoomAmbient = bUnifiedExterior ? FColor::Black : Ambient;
    const auto Channel = [](uint8 Value, uint8 AmbientValue)
    {
        return FMath::Min(255, 2 * int32(Value) + int32(AmbientValue)) / 255.f;
    };
    return FLinearColor(Channel(Color.R, RoomAmbient.R), Channel(Color.G, RoomAmbient.G),
        Channel(Color.B, RoomAmbient.B), OutdoorWeight(Index, Color.A));
}

TOptional<FColor> FWowWmoVertexLighting::SampleUnitFloor(const FIntVector& Face, const FVector3f& Point,
    const FVector3f& A, const FVector3f& B, const FVector3f& C) const
{
    if (!Vertices.IsValidIndex(Face.X) || !Vertices.IsValidIndex(Face.Y) || !Vertices.IsValidIndex(Face.Z))
        return {};

    // CMapObjGroup::QueryLighting projects onto the two axes perpendicular to the dominant normal.
    const FVector3f EdgeB = B - A;
    const FVector3f EdgeC = C - A;
    const FVector3f Delta = Point - A;
    const FVector3f Normal = FVector3f::CrossProduct(EdgeB, EdgeC).GetAbs();
    const int32 Axis = Normal.X <= Normal.Y
        ? (Normal.Y > Normal.Z ? 1 : 2)
        : (Normal.X > Normal.Z ? 0 : 2);
    const int32 I = (Axis + 1) % 3;
    const int32 J = (Axis + 2) % 3;
    const float Determinant = EdgeC[J] * EdgeB[I] - EdgeB[J] * EdgeC[I];
    if (Determinant == 0.f || !FMath::IsFinite(Determinant)) return {};
    const float Inverse = 1.f / Determinant;
    const float ScaledB = (EdgeC[J] * Delta[I] - EdgeC[I] * Delta[J]) * Inverse * 256.f;
    const float ScaledC = Inverse * (EdgeB[I] * Delta[J] - Delta[I] * EdgeB[J]) * 256.f;
    // Keep a malformed or nearly degenerate hit out of fixed-point arithmetic.
    if (!FMath::IsFinite(ScaledB) || !FMath::IsFinite(ScaledC)
        || FMath::Abs(ScaledB) > 32767.f || FMath::Abs(ScaledC) > 32767.f) return {};

    int64 WeightB = int32(ScaledB);
    int64 WeightC = int32(ScaledC);
    int64 WeightA = 256 - WeightB - WeightC;
    const auto MoveOntoEdge = [](int64& Negative, int64& Along, int64& Other)
    {
        if (Negative >= 0) return;
        const int64 Shift = Along * Negative / (Along + Other);
        Other += Negative - Shift;
        Along += Shift;
        Negative = 0;
    };
    MoveOntoEdge(WeightB, WeightC, WeightA);
    MoveOntoEdge(WeightC, WeightB, WeightA);
    MoveOntoEdge(WeightA, WeightB, WeightC);

    const FColor& AColor = Vertices[Face.X];
    const FColor& BColor = Vertices[Face.Y];
    const FColor& CColor = Vertices[Face.Z];
    const auto InterpolateByte = [&](uint8 X, uint8 Y, uint8 Z)
    {
        return int32((WeightA * X + WeightB * Y + WeightC * Z) >> 8);
    };
    const auto Channel = [&](uint8 X, uint8 Y, uint8 Z, uint8 AmbientByte)
    {
        return uint8(FMath::Min(255, 2 * InterpolateByte(X, Y, Z) + AmbientByte));
    };
    // MOHD bit 0x2 selects ambient for the floor independently of UnifiedRender.
    return FColor(Channel(AColor.R, BColor.R, CColor.R, Ambient.R),
        Channel(AColor.G, BColor.G, CColor.G, Ambient.G),
        Channel(AColor.B, BColor.B, CColor.B, Ambient.B),
        uint8(InterpolateByte(AColor.A, BColor.A, CColor.A)));
}

FWowWmoVertexLighting FWowWmoLighting::PrepareVertices(const FWmoRootData& Root, const FWmoGroupData& Group)
{
    FWowWmoVertexLighting Out;
    Out.bExterior = (Group.Flags & 0x48) != 0;
    if (Group.VertexColors.IsEmpty() && !Out.bExterior)
    {
        Out.VertexCount = Group.Vertices.Num();
        Out.Ambient = Root.AmbientColor;
        return Out;
    }
    if (Group.VertexColors.Num() != Group.Vertices.Num()) return Out;
    Out.VertexCount = Group.Vertices.Num();
    Out.Ambient = (Root.Flags & 2) ? Root.AmbientColor : FColor::Black;
    Out.bUnifiedExterior = UsesUnifiedExteriorLighting(Root, Group);
    const int32 Trans = FMath::Min(int32(Group.TransitionBatchCount), Group.Batches.Num());
    Out.FirstExterior = Trans ? int32(Group.Batches[Trans - 1].VertexEnd) + 1 : 0;
    Out.Vertices.Reserve(Out.VertexCount);
    for (int32 Index = 0; Index < Out.VertexCount; ++Index)
    {
        FColor Color = Group.VertexColors[Index];
        const bool bTransition = Index < Out.FirstExterior;
        // CMapObjGroup::FixColorVertexAlpha.
        if (!(Root.Flags & 8))
        {
            const auto Fix = [&](uint8 Value)
            {
                return uint8(bTransition ? Value >> 1
                    : FMath::Min(255u, (uint32(Value) + ((uint32(Color.A) * Value) >> 6)) >> 1));
            };
            Color.R = Fix(Color.R);
            Color.G = Fix(Color.G);
            Color.B = Fix(Color.B);
            if (!bTransition) Color.A = 255;
        }
        if (bTransition && !(Root.Flags & 1))
        {
            const float Alpha = PortalWeight(Root, Group, Group.Vertices[Index]);
            Color.R = uint8(FMath::Lerp(float(Color.R), 127.f, Alpha));
            Color.G = uint8(FMath::Lerp(float(Color.G), 127.f, Alpha));
            Color.B = uint8(FMath::Lerp(float(Color.B), 127.f, Alpha));
            Color.A = uint8(Alpha * 255);
        }
        Out.Vertices.Add(Color);
    }
    return Out;
}

TArray<FLinearColor> FWowWmoLighting::Prepare(const FWmoRootData& Root, const FWmoGroupData& Group)
{
    const auto Packed = PrepareVertices(Root, Group);
    TArray<FLinearColor> Lighting;
    Lighting.Reserve(Packed.Num());
    for (int32 Index = 0; Index < Packed.Num(); ++Index)
    {
        Lighting.Add(Packed.RoomColor(Index));
    }
    return Lighting;
}
