#include "WowWmoArea.h"
#include "Coord/WowCoordinate.h"
#include "Formats/Dbc/DbcStore.h"
#include "Components/CapsuleComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "ProceduralMeshComponent.h"

namespace
{
constexpr double OutdoorSupportDistance = 1.25 * FWowCoordinate::SCALE;
constexpr double AreaFloorTraceDepth = 12. * FWowCoordinate::SCALE;
const FVector AreaFloorTraceStartOffset(0, 0, 10);
const FName GameObjectCollisionTag(TEXT("WowGameObjectCollision"));

FVector3f ToWmoVertex(const FVector& Local)
{
    return FVector3f(Local.Y / FWowCoordinate::SCALE, Local.X / FWowCoordinate::SCALE,
        Local.Z / FWowCoordinate::SCALE);
}

struct FObjectSupport
{
    double Distance;
    double MaxStep;
};

TOptional<FObjectSupport> GetObjectSupport(UWorld& World, const FVector& Position)
{
    const auto* Controller = World.GetFirstPlayerController();
    const auto* Player = Controller && Controller->IsLocalController() ? Cast<ACharacter>(Controller->GetPawn()) : nullptr;
    if (!Player || !Position.Equals(Player->GetActorLocation())) return {};

    const auto* Movement = Player->GetCharacterMovement();
    if (!Movement || Movement->MovementMode != MOVE_Walking || !Movement->CurrentFloor.IsWalkableFloor()) return {};

    const auto& Floor = Movement->CurrentFloor.HitResult;
    const auto* Support = Floor.GetComponent();
    if (!Support || !Support->IsQueryCollisionEnabled() || !Support->ComponentHasTag(GameObjectCollisionTag) ||
        Support->GetCollisionResponseToChannel(ECC_Pawn) != ECR_Block)
        return {};

    const double Distance = Position.Z - Floor.ImpactPoint.Z;
    if (Distance < 0 || Distance > OutdoorSupportDistance) return {};
    const double Radius = Player->GetCapsuleComponent()->GetScaledCapsuleRadius();
    if (FVector::DistSquaredXY(Position, Floor.ImpactPoint) > FMath::Square(Radius)) return {};
    return FObjectSupport{Distance, FMath::Min<double>(Movement->MaxStepHeight, FWowCoordinate::SCALE)};
}

const FMapUiDbc::FWmoArea* Area(uint32 Root,uint32 NameSet,uint32 Group)
{
    for(const auto& A:FDbcStore::Get().MapUi().WmoAreas()) if(A.Root==Root && A.NameSet==NameSet && A.Group==Group) return &A;
    return nullptr;
}
uint32 Outcode(const FVector& P,const FBox& B)
{
    return (P.X<B.Min.X?1:0)|(P.X>B.Max.X?2:0)|(P.Y<B.Min.Y?4:0)|(P.Y>B.Max.Y?8:0)|(P.Z<B.Min.Z?16:0)|(P.Z>B.Max.Z?32:0);
}
}
const FName UWowWmoAreaComponent::TransportGeometryTag(TEXT("WowTransportWmo"));

static FTransform ModelTransform(const AActor& Owner)
{
    if (Owner.ActorHasTag(UWowWmoAreaComponent::TransportGeometryTag))
        return FTransform(FRotator(0,-90,0)) * Owner.GetActorTransform();
    return Owner.GetActorTransform();
}

FVector UWowWmoAreaComponent::ToLocal(const FVector& Position) const
{
    const auto Transform = ModelTransform(*GetOwner());
    const auto P=Transform.InverseTransformPosition(Position)/FWowCoordinate::SCALE; return FVector(P.Y,P.X,P.Z);
}
FVector UWowWmoAreaComponent::ToWorld(const FVector& Position) const
{
    const auto Transform = ModelTransform(*GetOwner());
    return Transform.TransformPosition(FVector(Position.Y,Position.X,Position.Z)*FWowCoordinate::SCALE);
}
float UWowWmoAreaComponent::InteriorFogWeight(int32 Group, const FVector& Position) const
{
    if (Groups[Group].Flags & 0x48) return 0.f;
    struct FRoomVisit { int32 Index; int32 Depth; };
    TArray<FRoomVisit, TInlineAllocator<16>> Queue;
    Queue.Add({Group, 0});
    TSet<int32> Visited;
    Visited.Add(Group);
    constexpr double BlendDistance = 25.0;
    double ClosestSq = FMath::Square(BlendDistance);
    for (int32 I = 0; I < Queue.Num(); ++I)
    {
        const auto Visit = Queue[I];
        const auto& Room = Groups[Visit.Index];
        for (int32 R = Room.PortalStart; R < Room.PortalStart + Room.PortalCount && PortalRefs.IsValidIndex(R); ++R)
        {
            const auto& Ref = PortalRefs[R];
            if (!Groups.IsValidIndex(Ref.Group)) continue;
            if (!(Groups[Ref.Group].Flags & 0x48))
            {
                if (Visit.Depth == 3 || Visited.Contains(Ref.Group)) continue;
                Visited.Add(Ref.Group);
                Queue.Add({Ref.Group, Visit.Depth + 1});
                continue;
            }
            if (!Portals.IsValidIndex(Ref.Portal)) continue;
            const auto& Portal = Portals[Ref.Portal];
            const int32 End = Portal.Start + Portal.Count;
            if (Portal.Count < 3 || !PortalVertices.IsValidIndex(End - 1)) continue;
            const FVector& Corner = PortalVertices[Portal.Start];
            for (int32 V = Portal.Start + 1; V + 1 < End; ++V)
            {
                const FVector Closest = FMath::ClosestPointOnTriangleToPoint(Position, Corner, PortalVertices[V], PortalVertices[V + 1]);
                ClosestSq = FMath::Min(ClosestSq, FVector::DistSquared(Closest, Position));
            }
        }
    }
    return float(FMath::Sqrt(ClosestSq) / BlendDistance);
}
TOptional<FWowLiquidSurface> UWowWmoAreaComponent::FindLiquidSurface(const FVector& Position, bool bSubmerged) const
{
    const FVector Local = ToLocal(Position);
    TOptional<FWowLiquidSurface> Nearest;
    int32 NearestGroup = INDEX_NONE;
    for (const auto& Pair : Liquids)
    {
        const FGroup& Group = Groups[Pair.Key];
        // A roof, balcony, or tunnel in the same XY column belongs to a different room.
        if (Local.Z < Group.Bounds.Min.Z - .25) continue;
        const auto& Liquid = Pair.Value;
        const auto Height = Liquid.Data.SampleHeight(Local.X, Local.Y);
        if (!Height || (bSubmerged && Local.Z >= *Height)) continue;
        const double Z = ToWorld(FVector(Local.X, Local.Y, *Height)).Z;
        if (!Nearest || FMath::Abs(Z - Position.Z) < FMath::Abs(Nearest->Z - Position.Z))
        {
            Nearest = FWowLiquidSurface{Z, Liquid.Type, true};
            NearestGroup = Pair.Key;
        }
    }
    if (Nearest && bSubmerged && DefaultLiquidFog)
    {
        Nearest->WmoFog = DefaultLiquidFog;
        Nearest->WmoFogWeight = InteriorFogWeight(NearestGroup, Local);
    }
    return Nearest;
}
FWowWmoLocation UWowWmoAreaComponent::Locate(UWorld* World,const FVector& Position,uint32 MapId,
    const AActor* ExteriorDeck, FString* ParentProbe)
{
    FWowWmoLocation Result; if(!World) return Result;
    TArray<FHitResult> Hits; const FCollisionObjectQueryParams Objects(ECC_WorldStatic); FCollisionQueryParams Query(SCENE_QUERY_STAT(WowWmoArea),true);
    Query.bReturnFaceIndex=true;
    // Only the minimap's parent-room query can look down a shaft past a deck.
    // The usual floor search, lighting and movement keep their short range.
    if (ExteriorDeck) Query.AddIgnoredActor(ExteriorDeck);
    const double Depth = ExteriorDeck ? 128. * FWowCoordinate::SCALE : AreaFloorTraceDepth;
    const FVector Start = Position + AreaFloorTraceStartOffset;
    const FVector End = Position - FVector(0, 0, Depth);
    World->LineTraceMultiByObjectType(Hits, Start, End, Objects, Query);
    if (ParentProbe) *ParentProbe = FString::Printf(TEXT("hits=%d"), Hits.Num());
    double Best=MAX_dbl,Terrain=MAX_dbl,ClosestGroupFloor=MAX_dbl;
    bool bUsesOutdoorSupport = false;
    for(const auto& Hit:Hits)
    {
        if (ParentProbe)
            *ParentProbe += FString::Printf(TEXT(" [component=%s impactZ=%.2f normalZ=%.3f face=%d]"),
                *GetNameSafe(Hit.GetComponent()), Hit.ImpactPoint.Z, Hit.ImpactNormal.Z, Hit.FaceIndex);
        const bool bFloorFacing = Hit.ImpactNormal.Z >= .5;
        // A parent-room query identifies the enclosure around a moving deck.
        // Upward-facing slopes may identify that WMO even when they are not floors.
        const bool bParentFacing = ExteriorDeck && Hit.ImpactNormal.Z > UE_KINDA_SMALL_NUMBER;
        if(!Hit.Component.IsValid() || !(bFloorFacing || bParentFacing)) continue;
        const auto* Component=Hit.Component.Get(); const auto* Actor=Component->GetOwner(); if(!Actor) continue;
        const double Distance=Position.Z-Hit.ImpactPoint.Z;
        if(bFloorFacing && Component->GetName().StartsWith(TEXT("TerrainCollision"))) Terrain=FMath::Min(Terrain,Distance);
        auto* Meta=Actor->FindComponentByClass<UWowWmoAreaComponent>(); if(!Meta || Distance>=Best) continue;
        for(int32 I=0;I<Meta->Groups.Num();++I) if(Meta->Groups[I].Collision.Get()==Component)
        {
            const auto& Room=Meta->Groups[I];
            ClosestGroupFloor=FMath::Min(ClosestGroupFloor,Distance);
            const FBox Bounds=Room.Bounds.ExpandBy(.25);
            const FVector LocalPosition = Meta->ToLocal(Position);
            const bool bOutsideBounds = !Bounds.IsInsideOrOn(LocalPosition);
            if (ExteriorDeck)
            {
                const bool bMoving = Actor->ActorHasTag(TransportGeometryTag);
                if (ParentProbe)
                    *ParentProbe += FString::Printf(TEXT(" [root=%u group=%d floorDistanceCm=%.2f rejected=%s local=%s min=%s max=%s]"),
                        Meta->RootId, I, Distance, bOutsideBounds ? TEXT("bounds") : bMoving ? TEXT("moving") : TEXT("no"),
                        *LocalPosition.ToString(), *Bounds.Min.ToString(), *Bounds.Max.ToString());
                if (bOutsideBounds || bMoving) break;
            }
            // An exterior plaza can be thinner than the height of the pawn's
            // query point. Its nearby floor still identifies the area.
            if (bOutsideBounds && (!(Room.Flags & 8) || Distance < 0 ||
                !Bounds.IsInsideOrOn(Meta->ToLocal(Hit.ImpactPoint)))) break;
            const bool bNeedsRaisedSupport = bOutsideBounds && Distance > OutdoorSupportDistance;
            if (bNeedsRaisedSupport)
            {
                if (Distance > OutdoorSupportDistance + FWowCoordinate::SCALE) break;
                const auto ObjectSupport = GetObjectSupport(*World, Position);
                if (!ObjectSupport || Distance <= ObjectSupport->Distance ||
                    Distance - ObjectSupport->Distance > ObjectSupport->MaxStep) break;
            }
            auto Location = Meta->Location(I,Position,MapId);
            if (bNeedsRaisedSupport && Location.Indoors) break;
            Result=MoveTemp(Location); Best=Distance;
            bUsesOutdoorSupport = bOutsideBounds;
            Result.Lighting=Room.FallbackLight;
            Result.UnitFloor=Result.Lighting;
            // WMOAreaTable overrides area identity, while the group itself chooses unit lighting.
            Result.bUsesWmoLighting=!(Room.Flags&0x48);
            Result.OutdoorLight=Result.bUsesWmoLighting?0.f:1.f;
            const auto* Proc=Cast<UProceduralMeshComponent>(Component);
            const auto* Section=Proc?const_cast<UProceduralMeshComponent*>(Proc)->GetProcMeshSection(0):nullptr;
            if(Section && Hit.FaceIndex>=0 && Section->ProcIndexBuffer.IsValidIndex(Hit.FaceIndex*3+2))
            {
                const int32 A=Section->ProcIndexBuffer[Hit.FaceIndex*3],B=Section->ProcIndexBuffer[Hit.FaceIndex*3+1],C=Section->ProcIndexBuffer[Hit.FaceIndex*3+2];
                if (Room.Lighting.IsValidIndex(A) && Room.Lighting.IsValidIndex(B) && Room.Lighting.IsValidIndex(C)
                    && Section->ProcVertexBuffer.IsValidIndex(A) && Section->ProcVertexBuffer.IsValidIndex(B)
                    && Section->ProcVertexBuffer.IsValidIndex(C))
                {
                    const FVector P=Component->GetComponentTransform().InverseTransformPosition(Hit.ImpactPoint);
                    FVector W=FMath::ComputeBaryCentric2D(P,Section->ProcVertexBuffer[A].Position,Section->ProcVertexBuffer[B].Position,Section->ProcVertexBuffer[C].Position);
                    if(!W.ContainsNaN())
                    {
                        W=W.ComponentMax(FVector::ZeroVector); W/=FMath::Max(SMALL_NUMBER,W.X+W.Y+W.Z);
                        Result.Lighting = Room.Lighting.RoomColor(A) * W.X + Room.Lighting.RoomColor(B) * W.Y
                            + Room.Lighting.RoomColor(C) * W.Z;
                        Result.UnitFloor = Result.Lighting;
                        if (Result.bUsesWmoLighting && Room.OutdoorLightFaces.IsValidIndex(Hit.FaceIndex) &&
                            Room.OutdoorLightFaces[Hit.FaceIndex])
                            Result.OutdoorLight=FMath::Clamp(Result.Lighting.A,0.f,1.f);
                    }
                }
            }
            break;
        }
    }
    const bool bRejectedBySupport = Terrain+2<Best || (bUsesOutdoorSupport && ClosestGroupFloor+2<Best);
    if (ParentProbe && bRejectedBySupport)
        *ParentProbe += FString::Printf(TEXT(" rejectedBySupport terrainCm=%.2f chosenCm=%.2f"), Terrain, Best);
    return bRejectedBySupport ? FWowWmoLocation() : Result;
}

FWowWmoLocation UWowWmoAreaComponent::LocateUnitFloor(UWorld* World, const FVector& Position, uint32 MapId)
{
    FWowWmoLocation Result = Locate(World, Position, MapId);
    if (!Result.bUsesWmoLighting) return Result;
    if (const auto* Meta = Result.Component.Get())
    {
        const FVector Start = Position + AreaFloorTraceStartOffset;
        const FVector End = Position - FVector(0, 0, AreaFloorTraceDepth);
        Meta->SampleUnitFloor(Result, Start, End, Position);
    }
    return Result;
}

void UWowWmoAreaComponent::SampleUnitFloor(FWowWmoLocation& Location, const FVector& Start,
    const FVector& End, const FVector& Mid) const
{
    // Collision and interior identity still come from Locate. The lighting ray
    // sees ground-only BSP triangles as well, including faces without movement collision.
    const FVector3f LocalStart(ToLocal(Start)), LocalEnd(ToLocal(End));
    const FVector LocalMid = ToLocal(Mid);
    const FLinearColor Fallback = Groups[Location.Group].FallbackLight.CopyWithNewOpacity(0.f);
    Location.UnitFloor = Fallback;
    float Nearest = 1.f;
    for (int32 Index = 0; Index < Groups.Num(); ++Index)
    {
        const FGroup& Group = Groups[Index];
        if (Group.GroundLink.IsEmpty() || (Group.Flags & 0x410080)
            || (!(Group.Flags & 8) && !Group.Bounds.ExpandBy(.25).IsInsideOrOn(LocalMid))) continue;

        const auto* Proc = Cast<UProceduralMeshComponent>(Group.Collision.Get());
        const auto* Section = Proc ? const_cast<UProceduralMeshComponent*>(Proc)->GetProcMeshSection(0) : nullptr;
        if (!Section && Group.GroundLink.LocalVertices.IsEmpty()) continue;
        const auto VertexAt = [&](uint16 Index)
        {
            return Section ? ToWmoVertex(Section->ProcVertexBuffer[Index].Position) : Group.GroundLink.LocalVertices[Index];
        };
        const auto Ground = Group.GroundLink.Find(LocalStart, LocalEnd, VertexAt, Nearest);
        if (!Ground) continue;
        Nearest = Ground->Time;
        Location.UnitGroundGroup = Index;
        Location.UnitGroundFace = Ground->Face;
        Location.UnitFloor = Fallback;
        if (Group.Flags & 0x48) continue;

        const auto Indices = Ground->Vertices;
        const auto Sample = Group.Lighting.SampleUnitFloor(Indices, Ground->Point,
            VertexAt(uint16(Indices.X)), VertexAt(uint16(Indices.Y)), VertexAt(uint16(Indices.Z)));
        if (Sample)
        {
            Location.UnitFloor = FLinearColor(Sample->R / 255.f, Sample->G / 255.f, Sample->B / 255.f, Sample->A / 255.f);
        }
    }
}

FWowWmoLocation UWowWmoAreaComponent::Location(int32 Index,const FVector& Position,uint32 MapId) const
{
    FWowWmoLocation L; if(!Groups.IsValidIndex(Index)) return L;
    L.Component=const_cast<UWowWmoAreaComponent*>(this); L.Group=Index; L.LocalPosition=ToLocal(Position);
    const auto& G=Groups[Index]; const auto* Root=Area(RootId,NameSet,MAX_uint32); const auto* Room=Area(RootId,NameSet,G.Id);
    L.AreaId=Room && Room->AreaId?Room->AreaId:Root?Root->AreaId:0;
    if(const auto* A=FDbcStore::Get().AreaTable().GetById(L.AreaId); !A || A->MapID!=MapId) L.AreaId=0;
    if(Root) L.ZoneName=Root->Name; if(Room) L.SubzoneName=Room->Name;
    const bool bInteriorGroup = !(G.Flags & 8);
    L.Indoors=bInteriorGroup; const uint32 Flags=Room?Room->Flags:Root?Root->Flags:0;
    if(Flags&2) L.Indoors=true; if(Flags&4) L.Indoors=false;
    const bool bRootHasWholeAtlas = Root && (Root->Flags & 0x18);
    L.WholeMap = bRootHasWholeAtlas && (G.Flags & 0x48);
    // A room outside the root's map-wide atlas groups keeps the geographic map.
    // MinimapFrame queries the physical interior independently of the area's
    // gameplay override. An exterior deck may count as indoors but lack room art.
    L.Minimap = !(Flags & 0x60) && (bRootHasWholeAtlas ? L.WholeMap : bInteriorGroup || (Root && (Root->Flags & 1)));
    L.FloorId=FDbcStore::Get().MapUi().FloorAt(MapId,G.Id,FWowCoordinate::UEToWow(Position).Z);
    return L;
}
TArray<FWowWmoMapQuad> UWowWmoAreaComponent::GroupQuads(const FBox& B,int32 Group)
{
    TArray<FWowWmoMapQuad> Out; if(!B.IsValid || B.GetSize().X<=0 || B.GetSize().Y<=0) return Out;
    const int32 NX=FMath::Clamp(FMath::CeilToInt32(B.GetSize().X/128),1,256),NY=FMath::Clamp(FMath::CeilToInt32(B.GetSize().Y/128),1,256);
    const auto Step=[](double Size){return FMath::Clamp(FMath::RoundUpToPowerOfTwo(uint32(FMath::Max(1,FMath::CeilToInt32(Size*2)))),32u,256u)*.5;};
    const double SX=Step(B.GetSize().X),SY=Step(B.GetSize().Y),Z=B.GetCenter().Z;
    for(int32 Y=0;Y<NY && Out.Num()<256;++Y) for(int32 X=0;X<NX && Out.Num()<256;++X)
    {
        FWowWmoMapQuad Q; Q.Group=Group; Q.X=X; Q.Y=Y;
        Q.Bounds=FBox(FVector(B.Min.X+X*SX-(X==0?1:0),B.Min.Y+Y*SY-(Y==0?1:0),Z),FVector(B.Min.X+(X+1)*SX+(X==NX-1?1:0),B.Min.Y+(Y+1)*SY+(Y==NY-1?1:0),Z)); Out.Add(Q);
    }
    return Out;
}
TArray<FWowWmoMapQuad> UWowWmoAreaComponent::MapQuads(const FWowWmoLocation& L,float Radius,int32 MaxDepth) const
{
    TArray<FWowWmoMapQuad> Out; if(!Groups.IsValidIndex(L.Group) || !L.Minimap) return Out;
    const auto& Current=Groups[L.Group]; const double R=Radius*2.5/FMath::Max(.001,GetOwner()->GetActorScale3D().GetMin());
    const FBox Query(L.LocalPosition-FVector(R,R,Radius*1.5),FVector(L.LocalPosition.X+R,L.LocalPosition.Y+R,Current.Bounds.Max.Z));
    const auto Add=[&](const FBox& B,int32 Index){for(auto& Q:GroupQuads(B,Index)) if(Q.Bounds.Max.X>=Query.Min.X && Q.Bounds.Min.X<=Query.Max.X && Q.Bounds.Max.Y>=Query.Min.Y && Q.Bounds.Min.Y<=Query.Max.Y && Out.Num()<256) Out.Add(MoveTemp(Q));};
    if(L.WholeMap) {Add(Bounds,Groups.Num()); return Out;}
    const bool bInteriorGroup = !(Current.Flags & 8);
    struct FVisit {int32 Index,Depth;}; TArray<FVisit> Pending={{L.Group,0}}; TSet<int32> Seen; const uint32 Mask=bInteriorGroup?(Current.Flags&0x40):8;
    while(Pending.Num() && Out.Num()<256)
    {
        const auto Visit=Pending.Pop(EAllowShrinking::No); if(!Groups.IsValidIndex(Visit.Index) || Seen.Contains(Visit.Index)) continue; Seen.Add(Visit.Index);
        const auto& G=Groups[Visit.Index]; if((G.Flags&(bInteriorGroup?0x48:8))!=Mask || G.Bounds.Max.X<Query.Min.X || G.Bounds.Min.X>Query.Max.X || G.Bounds.Max.Y<Query.Min.Y || G.Bounds.Min.Y>Query.Max.Y) continue;
        Add(G.Bounds,Visit.Index); if(G.Id==23015 || G.Id==23016 || Visit.Depth>=FMath::Clamp(MaxDepth,0,99)) continue;
        for(int32 I=G.PortalStart;I<int32(G.PortalStart)+G.PortalCount;++I)
        {
            if(!PortalRefs.IsValidIndex(I)) break; const auto& Ref=PortalRefs[I];
            if(!Groups.IsValidIndex(Ref.Group) || (Groups[Ref.Group].Flags&0x80) || !Portals.IsValidIndex(Ref.Portal)) continue;
            const auto& Portal=Portals[Ref.Portal]; if(!Portal.Count || int32(Portal.Start)+Portal.Count>PortalVertices.Num()) continue;
            uint32 Outside=63; for(int32 V=Portal.Start;V<int32(Portal.Start)+Portal.Count;++V) Outside&=Outcode(PortalVertices[V],Query);
            if(!Outside && Groups[Ref.Group].Id!=23015 && Groups[Ref.Group].Id!=23016) Pending.Add({Ref.Group,Visit.Depth+1});
        }
    }
    Out.Sort([&](const auto& A,const auto& B){const double AZ=A.Group==L.Group?MAX_dbl:A.Bounds.GetCenter().Z,BZ=B.Group==L.Group?MAX_dbl:B.Bounds.GetCenter().Z; return AZ==BZ?A.Group<B.Group:AZ<BZ;});
    return Out;
}
