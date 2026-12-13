#include "WowWorldCollision.h"
#include "Formats/WmoTypes.h"
#include "Formats/M2Types.h"
#include "Coord/WowCoordinate.h"
#include "ProceduralMeshComponent.h"
#include "Components/SceneComponent.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "PhysicsEngine/BodySetup.h"
#include "UObject/UObjectGlobals.h"

UProceduralMeshComponent* FWowWorldCollision::Create(USceneComponent* Parent, FName Name,
    const TArray<FVector>& Vertices, const TArray<int32>& Indices)
{
    if (!Parent || Vertices.IsEmpty() || Indices.Num() < 3) return nullptr;
    auto* Collision = NewObject<UProceduralMeshComponent>(Parent->GetOwner(),
        MakeUniqueObjectName(Parent->GetOwner(), UProceduralMeshComponent::StaticClass(), Name));
    Collision->SetupAttachment(Parent);
    if (Parent->Mobility == EComponentMobility::Static) Collision->SetMobility(EComponentMobility::Static);
    Collision->bUseAsyncCooking = true;
    Collision->bUseComplexAsSimpleCollision = true;
    Collision->GetBodySetup()->bDoubleSidedGeometry = true;
    Collision->SetCollisionObjectType(ECC_WorldStatic);
    Collision->SetCollisionResponseToAllChannels(ECR_Block);
    Collision->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
    Collision->SetGenerateOverlapEvents(false);
    Collision->SetVisibility(false);
    Collision->SetHiddenInGame(true);
    Collision->ComponentTags.Add(TEXT("WowGroundSurface"));
    // Register the empty body first. Registering populated pending-async data
    // can synchronously cook a second body while creating its physics state.
    Collision->RegisterComponent();
    Collision->CreateMeshSection(0, Vertices, Indices, TArray<FVector>(), TArray<FVector2D>(), TArray<FColor>(), TArray<FProcMeshTangent>(), true);
    return Collision;
}

bool FWowWorldCollision::IsReady(const AActor* Actor)
{
    if(!Actor) return true;
    TInlineComponentArray<UProceduralMeshComponent*> Components(Actor);
    for(auto* C:Components) if(C->GetCollisionEnabled()!=ECollisionEnabled::NoCollision && C->ContainsPhysicsTriMeshData(true) && !C->BodyInstance.IsValidBodyInstance()) return false;
    return true;
}

void FWowWorldCollision::DestroyChildren(USceneComponent* Parent)
{
    if (!Parent) return;
    const auto Children = Parent->GetAttachChildren();
    for (const auto& Child : Children)
        if (Child && Child->ComponentHasTag(TEXT("WowGroundSurface"))) Child->DestroyComponent();
}

UProceduralMeshComponent* FWowWorldCollision::AddWmo(USceneComponent* Parent, FName Name, const FWmoGroupData& Group,
    TBitArray<>* OutdoorLightFaces)
{
    if (OutdoorLightFaces) OutdoorLightFaces->Reset();
    TArray<FVector> Vertices;
    for (const FVector& V : Group.Vertices) Vertices.Add(FVector(V.Y, V.X, V.Z) * FWowCoordinate::SCALE);
    TArray<int32> Indices;
    for (int32 I = 0; I + 2 < Group.Indices.Num(); I += 3)
    {
        if (!Group.HasCollision(I / 3)) continue;
        if (!Vertices.IsValidIndex(Group.Indices[I]) || !Vertices.IsValidIndex(Group.Indices[I + 1]) || !Vertices.IsValidIndex(Group.Indices[I + 2])) continue;
        // Keep the same clockwise order as the rendered mesh. The axis swap
        // already converts the handedness; reversing again inverts sweep normals.
        Indices.Append({Group.Indices[I], Group.Indices[I + 1], Group.Indices[I + 2]});
        if (OutdoorLightFaces)
        {
            const auto* Face = Group.TriangleMaterials.IsValidIndex(I / 3) ? &Group.TriangleMaterials[I / 3] : nullptr;
            OutdoorLightFaces->Add(Face && (Face->Flags & 1));
        }
    }
    UProceduralMeshComponent* Component = Create(Parent, Name, Vertices, Indices);
    if (Component) Component->ComponentTags.Add(TEXT("WowWmoCollision"));
    return Component;
}

void FWowWorldCollision::AppendM2(const FM2Data& Model, const FTransform& Transform,
    TArray<FVector>& Vertices, TArray<int32>& Indices)
{
    const int32 Base = Vertices.Num();
    for (const FVector& V : Model.CollisionVertices)
        Vertices.Add(Transform.TransformPosition(FVector(V.Y, V.X, V.Z) * FWowCoordinate::SCALE));
    for (int32 I = 0; I + 2 < Model.CollisionIndices.Num(); I += 3)
    {
        if (!Model.CollisionVertices.IsValidIndex(Model.CollisionIndices[I]) || !Model.CollisionVertices.IsValidIndex(Model.CollisionIndices[I + 1]) || !Model.CollisionVertices.IsValidIndex(Model.CollisionIndices[I + 2])) continue;
        Indices.Append({Base + Model.CollisionIndices[I], Base + Model.CollisionIndices[I + 1], Base + Model.CollisionIndices[I + 2]});
    }
}

namespace
{
// The bottom hemisphere must clear the plane by one radius along its normal.
// On a slope, raising the capsule by the radius vertically leaves it embedded.
double CapsuleSlopeLift(double Radius, double NormalZ)
{
    return NormalZ > UE_SMALL_NUMBER ? Radius * (1.0 / NormalZ - 1.0) : 0.0;
}
}

FVector FWowWorldCollision::CapsuleCenterOnFloor(const FHitResult& Floor, float Radius, float HalfHeight)
{
    return Floor.ImpactPoint + FVector::UpVector * (HalfHeight + 2.0 + CapsuleSlopeLift(Radius, Floor.ImpactNormal.Z));
}

FVector FWowWorldCollision::ResolveGroundTeleport(UWorld* World, const FVector& Feet,
    const AActor* Ignore, float Radius, float HalfHeight)
{
    if (!World || Radius <= 0 || HalfHeight < Radius) return Feet;
    const FVector Up = FVector::UpVector;
    const FCollisionObjectQueryParams Objects(ECC_WorldStatic);
    FCollisionQueryParams Query(SCENE_QUERY_STAT(WowGroundTeleport), true, Ignore);
    // Keep supported destinations on their own level, including under bridges or low ceilings.
    constexpr float Clearance = 2.f;
    const FVector Sole = Feet + Up * Clearance;
    FHitResult Support;
    if (World->LineTraceSingleByObjectType(Support, Sole, Feet - Up * 500, Objects, Query)) return Feet;

    // A server point just below a thin floor can put the capsule on its underside.
    // A steep face can support a slide even when it is too steep for FindFloor.
    FHitResult Surface;
    const float Height = 2 * HalfHeight;
    if (!World->LineTraceSingleByObjectType(Surface, Feet + Up * Height, Sole, Objects, Query) ||
        !Surface.GetComponent() || !Surface.GetComponent()->ComponentHasTag(TEXT("WowGroundSurface")) ||
        Surface.ImpactNormal.Z <= UE_SMALL_NUMBER)
        return Feet;

    const double Rise = Surface.ImpactPoint.Z - Feet.Z + CapsuleSlopeLift(Radius, Surface.ImpactNormal.Z);
    if (Rise <= 0 || Rise > Height) return Feet;
    const auto Capsule = FCollisionShape::MakeCapsule(Radius, HalfHeight);
    // At a crease the capsule rim can still cut into an adjacent, steeper face.
    // Limit the search to one more capsule height above this contact. Never cross
    // another floor or ceiling on the way out.
    const FVector Contact = Surface.ImpactPoint + Up * Clearance;
    for (int32 Step = 0; Step <= 4; ++Step)
    {
        const FVector Candidate = Feet + Up * (Rise + Clearance + Step * Radius);
        if (Candidate.Z - Contact.Z > Height) break;
        if (World->OverlapAnyTestByObjectType(Candidate + Up * HalfHeight, FQuat::Identity, Objects, Capsule, Query))
            continue;
        if (World->LineTraceSingleByObjectType(Support, Contact, Candidate + Up * Height, Objects, Query)) break;
        return Candidate;
    }
    return Feet;
}

bool FWowWorldCollision::FindFloor(UWorld* World, const FVector& Feet, const AActor* Ignore,
    FHitResult& OutHit, float MaxRise, float MaxDrop, float CapsuleRadius, float CapsuleHalfHeight)
{
    if (!World) return false;
    FCollisionQueryParams Query(SCENE_QUERY_STAT(WowFloor), true);
    if (Ignore) Query.AddIgnoredActor(Ignore);
    FCollisionObjectQueryParams Objects(ECC_WorldStatic);
    FVector Start = Feet + FVector(0, 0, MaxRise);
    const FVector End = Feet - FVector(0, 0, MaxDrop);
    // NPC support needs a single local probe. Layer/clearance recovery is
    // reserved for the player's initial capsule placement.
    if (CapsuleHalfHeight <= 0)
        return World->LineTraceSingleByObjectType(OutHit, Start, End, Objects, Query) && OutHit.ImpactNormal.Z >= 0.5;
    double BestDistance = TNumericLimits<double>::Max();
    double FallbackDistance = TNumericLimits<double>::Max();
    FHitResult Fallback;
    bool Found = false;
    // Descend through nearby layers; do not pick a roof high above an indoor spawn.
    for (int32 Layer = 0; Layer < 12 && Start.Z > End.Z; ++Layer)
    {
        FHitResult Hit;
        if (!World->LineTraceSingleByObjectType(Hit, Start, End, Objects, Query)) break;
        if (Hit.ImpactNormal.Z >= 0.5)
        {
            const double Distance = FMath::Abs(Hit.ImpactPoint.Z - Feet.Z);
            if (Distance < FallbackDistance) { Fallback = Hit; FallbackDistance = Distance; }
            bool Clear = true;
            if (CapsuleHalfHeight > 0 && CapsuleRadius > 0)
                Clear = !World->OverlapAnyTestByObjectType(CapsuleCenterOnFloor(Hit, CapsuleRadius, CapsuleHalfHeight), FQuat::Identity,
                    Objects, FCollisionShape::MakeCapsule(CapsuleRadius, CapsuleHalfHeight), Query);
            if (Clear && Distance < BestDistance) { OutHit = Hit; BestDistance = Distance; Found = true; }
        }
        Start.Z = Hit.ImpactPoint.Z - 0.5;
    }
    if (!Found && FallbackDistance < TNumericLimits<double>::Max()) { OutHit = Fallback; Found = true; }
    return Found;
}
