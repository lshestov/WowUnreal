#include "WowGameplayController.h"
#include "WowConnectionManager.h"
#include "WowWorldCollision.h"
#include "Coord/WowCoordinate.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "Engine/World.h"

void AWowGameplayController::UpdateEntityGrounding()
{
    if (!ConnectionManager || !GetWorld() || SpawnedEntityActors.IsEmpty()) return;
    const double Started = FPlatformTime::Seconds();
    TArray<uint64> Guids;
    SpawnedEntityActors.GetKeys(Guids);
    for (int32 Probe = 0; Probe < FMath::Min(16, Guids.Num()); ++Probe)
    {
        NpcGroundCursor %= Guids.Num();
        const uint64 Guid = Guids[NpcGroundCursor++];
        auto* Entity = ConnectionManager->PacketHandler.EntityManager.Find(Guid);
        AActor* Actor = SpawnedEntityActors.FindRef(Guid);
        // Animated doors and scenery have skeletal meshes too. Their origins
        // are authored placements, not feet to project onto a walkable floor.
        if (!Entity || !Entity->IsUnit() || Entity->IsPlayer() || !IsValid(Actor) || DeadEntityGuids.Contains(Guid)) continue;
        // Liquid support, hover, swimming and airborne routes retain their server altitude.
        constexpr uint32 PreservedAltitude = WowMovementFlags::DISABLE_GRAVITY | WowMovementFlags::HOVER | WowMovementFlags::WATER_WALK |
            WowMovementFlags::FLYING | WowMovementFlags::SWIMMING | WowMovementFlags::FALLING | WowMovementFlags::FALLING_FAR;
        auto& Movement = Entity->Movement;
        const bool bLanding = Movement.SplineFlightFallStartedAt > 0 && !Movement.bHasActiveSpline
            && (Movement.MoveFlags & WowMovementFlags::FALLING);
        const uint32 Retain = bLanding ? PreservedAltitude & ~(WowMovementFlags::FALLING | WowMovementFlags::FALLING_FAR) : PreservedAltitude;
        if ((Movement.MoveFlags & Retain)
            || (Entity->Movement.bHasActiveSpline && (Entity->Movement.SplineFlags & (0x00002000 | 0x00000800 | 0x00000200))))
        {
            if (NpcGroundOffsets.Remove(Guid))
            {
                FVector Visual = Actor->GetActorLocation();
                Visual.Z = FWowCoordinate::WowToUE(Entity->Movement.Position).Z;
                Actor->SetActorLocation(Visual);
            }
            continue;
        }
        auto* Mesh = Actor->FindComponentByClass<USkeletalMeshComponent>();
        if (!Mesh || !Mesh->GetSkeletalMeshAsset()) continue;
        if (!NpcReferenceFeet.Contains(Guid))
        {
            // Use only vertices in the actual visible geosets, in reference pose.
            float Lowest = 0;
            const auto* Render = Mesh->GetSkeletalMeshAsset()->GetResourceForRendering();
            if (Render && !Render->LODRenderData.IsEmpty())
            {
                const auto& Positions = Render->LODRenderData[0].StaticVertexBuffers.PositionVertexBuffer;
                if (Positions.GetVertexData() && Positions.GetNumVertices())
                {
                    Lowest = TNumericLimits<float>::Max();
                    for (uint32 Vertex = 0; Vertex < Positions.GetNumVertices(); ++Vertex)
                        Lowest = FMath::Min(Lowest, Positions.VertexPosition(Vertex).Z);
                }
            }
            NpcReferenceFeet.Add(Guid, Lowest * Mesh->GetComponentScale().Z + Mesh->GetRelativeLocation().Z * Actor->GetActorScale3D().Z);
        }
        const FVector Server = FWowCoordinate::WowToUE(Entity->Movement.Position);
        const float FootOffset = NpcReferenceFeet.FindRef(Guid);
        const FVector ExpectedFeet(Actor->GetActorLocation().X, Actor->GetActorLocation().Y, Server.Z + FootOffset);
        FHitResult Floor;
        const double FallDistance = bLanding ? Movement.GetSplineFlightFallDistance(Started) * FWowCoordinate::SCALE : 0;
        const float SearchDepth = static_cast<float>(FMath::Clamp(FallDistance + 100.0, 1000.0, 50000.0));
        if (!FWowWorldCollision::FindFloor(GetWorld(), ExpectedFeet, Actor, Floor, 75, SearchDepth)) continue;
        double RootZ = Floor.ImpactPoint.Z + 2.0 - FootOffset;
        if (bLanding)
        {
            const double AirborneZ = Server.Z - FallDistance;
            if (AirborneZ > RootZ) RootZ = AirborneZ;
            else
            {
                Movement.SplineFlightFallStartedAt = 0;
                Movement.MoveFlags &= ~(WowMovementFlags::FALLING | WowMovementFlags::FALLING_FAR);
            }
        }
        NpcGroundOffsets.Add(Guid, RootZ - Server.Z);
        FVector Visual = Actor->GetActorLocation();
        Visual.Z = RootZ;
        if (!FMath::IsNearlyEqual(Actor->GetActorLocation().Z, Visual.Z, 0.5)) Actor->SetActorLocation(Visual);
    }
    NpcGroundingMilliseconds = (FPlatformTime::Seconds() - Started) * 1000;
}
