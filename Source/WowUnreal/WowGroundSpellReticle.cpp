#include "WowGameplayController.h"

#include "Chaos/TriangleMeshImplicitObject.h"
#include "CollisionQueryParams.h"
#include "CollisionShape.h"
#include "Components/CapsuleComponent.h"
#include "Coord/WowCoordinate.h"
#include "Engine/OverlapResult.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "Formats/Dbc/DbcStore.h"
#include "GameFramework/Character.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "PhysicsEngine/BodySetup.h"
#include "ProceduralMeshComponent.h"
#include "WowConnectionManager.h"
#include "WowFrameManager.h"
#include "WowTerrainMaterial.h"
#include "WowUIManager.h"

DEFINE_LOG_CATEGORY_STATIC(LogWowGroundSpell, Log, All);

namespace
{
constexpr double ProjectionHeight = 2.0 * FWowCoordinate::SCALE;
constexpr double ProjectionOffset = 2.0;
constexpr float DefaultRadius = 1.3888888f;
constexpr float MaxRadius = 20.0f;
using FPolygon = TArray<FVector, TInlineAllocator<12>>;

void Clip(FPolygon& Points, int32 Axis, double Limit, double Direction)
{
    if (Points.IsEmpty()) return;
    FPolygon Clipped;
    FVector Last = Points.Last();
    double LastDistance = (Last[Axis] - Limit) * Direction;
    for (const FVector& Point : Points)
    {
        const double Distance = (Point[Axis] - Limit) * Direction;
        if ((LastDistance < 0.0) != (Distance < 0.0))
        {
            Clipped.Add(FMath::Lerp(Last, Point, LastDistance / (LastDistance - Distance)));
        }
        if (Distance >= 0.0) Clipped.Add(Point);
        Last = Point;
        LastDistance = Distance;
    }
    Points = MoveTemp(Clipped);
}

struct FGroundSpellProjection
{
    TArray<FVector> Vertices;
    TArray<FVector2D> UV;
    TArray<FColor> Colors;
    TArray<int32> Indices;

    void AddPolygon(const FPolygon& Points, double Radius)
    {
        if (Points.Num() < 3) return;
        const int32 First = Vertices.Num();
        for (const FVector& Point : Points)
        {
            Vertices.Add(Point + FVector(0, 0, ProjectionOffset));
            UV.Add(FVector2D(.5 + Point.X / (2 * Radius), .5 + Point.Y / (2 * Radius)));
            const double Fade = FMath::Clamp(1.0 - FMath::Abs(Point.Z) / ProjectionHeight, 0.0, 1.0);
            Colors.Add(FColor(255, 255, 255, FMath::RoundToInt(Fade * 255)));
        }
        for (int32 Corner = 2; Corner < Points.Num(); ++Corner)
        {
            Indices.Append({First, First + Corner - 1, First + Corner});
        }
    }

    void AddTriangle(const Chaos::FTriangle& Triangle, double Radius)
    {
        const FVector Normal = FVector::CrossProduct(Triangle[1] - Triangle[0], Triangle[2] - Triangle[0]).GetSafeNormal();
        if (FMath::Abs(Normal.Z) < .5) return;

        FPolygon Outline{Triangle[0], Triangle[1], Triangle[2]};
        Clip(Outline, 0, -Radius, 1);
        Clip(Outline, 0, Radius, -1);
        Clip(Outline, 1, -Radius, 1);
        Clip(Outline, 1, Radius, -1);
        Clip(Outline, 2, -ProjectionHeight, 1);
        Clip(Outline, 2, ProjectionHeight, -1);
        if (Outline.Num() < 3) return;

        // Split at the center height so the fade interpolates on large WMO triangles, too.
        FPolygon Upper = Outline;
        Clip(Upper, 2, 0, 1);
        Clip(Outline, 2, 0, -1);
        if (Upper.ContainsByPredicate([](const FVector& Point) { return Point.Z > 0.0; })) AddPolygon(Upper, Radius);
        AddPolygon(Outline, Radius);
    }
};

FGroundSpellProjection ProjectToWorld(UWorld& World, const FHitResult& Floor, double Radius, const AActor* Pawn)
{
    const FVector Center = Floor.ImpactPoint;
    const FVector Extent(Radius, Radius, ProjectionHeight);
    const FBox Bounds(Center - Extent, Center + Extent);
    const FCollisionObjectQueryParams Objects(ECC_WorldStatic);
    FCollisionQueryParams Params(SCENE_QUERY_STAT(WowGroundSpellProjection), true, Pawn);
    // Broadphase only. Each body's triangle tree and the six clip planes determine the receiver.
    Params.bSkipNarrowPhase = true;
    TArray<FOverlapResult> Overlaps;
    World.OverlapMultiByObjectType(Overlaps, Center, FQuat::Identity, Objects, FCollisionShape::MakeBox(Extent), Params);
    TSet<UPrimitiveComponent*> Receivers;
    Receivers.Add(Floor.GetComponent());
    for (const FOverlapResult& Overlap : Overlaps) Receivers.Add(Overlap.GetComponent());

    FGroundSpellProjection Projection;
    for (UPrimitiveComponent* Receiver : Receivers)
    {
        const UBodySetup* Body = IsValid(Receiver) ? Receiver->GetBodySetup() : nullptr;
        if (!Body) continue;
        const FTransform& WorldTransform = Receiver->GetComponentTransform();
        const FBox LocalBounds = Bounds.InverseTransformBy(WorldTransform);
        FTransform RelativeTransform = WorldTransform;
        RelativeTransform.AddToTranslation(-Center);
        for (const auto& TriMesh : Body->TriMeshGeometries)
        {
            if (!TriMesh) continue;
            TriMesh->VisitTriangles(Chaos::FAABB3(LocalBounds.Min, LocalBounds.Max), Chaos::FRigidTransform3(RelativeTransform),
                [&Projection, Radius](const Chaos::FTriangle& Triangle, int32, int32, int32, int32)
                {
                    Projection.AddTriangle(Triangle, Radius);
                });
        }
    }
    return Projection;
}

void GroundSpellRange(const FWowPacketHandler& Packets, const FWowEntity& Caster,
    const FSpellDbcEntry& Spell, double& Min, double& Max)
{
    if (Spell.IsNextMeleeSwing()) { Max = 100.0; return; }
    const auto* Range = FDbcStore::Get().Spells().GetRange(Spell.RangeIndex);
    if (!Range) return;

    const int32 Side = Spell.UsesFriendlyRange() ? 1 : 0;
    const double Reach = FMath::Max(5.0, 2.0 * Caster.GetFieldFloat(UnitField::COMBATREACH) + 1.3333334);
    Min = (Range->Flags & 1) ? 0.0 : Range->Min[Side] + ((Range->Flags & 2) ? Reach : 0.0);
    Max = Packets.ApplySpellModifier(Spell, FWowPacketHandler::ESpellModifierOp::Range, Range->Max[Side]);
    if (Range->Flags & 1) Max += Reach;
}
}

bool AWowGameplayController::TraceGroundSpellSurface(const FVector2D& Pointer, FHitResult& Hit) const
{
    FVector Origin, Direction;
    UWorld* World = GetWorld();
    if (!World || !DeprojectScreenPositionToWorld(Pointer.X, Pointer.Y, Origin, Direction)) return false;
    const FCollisionQueryParams Params(SCENE_QUERY_STAT(WowGroundSpellSurface), true, GetPawn());
    const FCollisionObjectQueryParams Objects(ECC_WorldStatic);
    return World->LineTraceSingleByObjectType(Hit, Origin, Origin + Direction * (1000.0 * FWowCoordinate::SCALE), Objects, Params)
        && !Hit.bStartPenetrating;
}

void AWowGameplayController::SetGroundSpellReticleState(EGroundSpellReticle State, uint32 Spell, uint64 Caster,
    float Radius, double Distance)
{
    if (State == EGroundSpellReticle::Hidden && GroundSpellReticleState != EGroundSpellReticle::Hidden && GroundSpellReticle)
    {
        GroundSpellReticle->SetVisibility(false);
        GroundSpellReticleSurface.Reset();
    }

    if (GroundSpellReticleState == State && GroundSpellReticleSpell == Spell && GroundSpellReticleCaster == Caster) return;
    if (GroundSpellReticleSpell || Spell)
    {
        const TCHAR* Label = State == EGroundSpellReticle::Valid ? TEXT("valid") :
            State == EGroundSpellReticle::OutOfRange ? TEXT("out-of-range") : TEXT("hidden");
        const uint32 LoggedSpell = Spell ? Spell : GroundSpellReticleSpell;
        const uint64 LoggedCaster = Caster ? Caster : GroundSpellReticleCaster;
        if (GameplayProbe.IsValid())
        {
            UE_LOG(LogWowGroundSpell, Display, TEXT("Ground spell reticle: %s spell=%u caster=%llu radius=%.2f distance=%.2f"),
                Label, LoggedSpell, LoggedCaster, Radius, Distance);
        }
        else
        {
            UE_LOG(LogWowGroundSpell, Verbose, TEXT("Ground spell reticle: %s spell=%u caster=%llu radius=%.2f distance=%.2f"),
                Label, LoggedSpell, LoggedCaster, Radius, Distance);
        }
    }
    GroundSpellReticleState = State;
    GroundSpellReticleSpell = Spell;
    GroundSpellReticleCaster = Caster;
}

void AWowGameplayController::UpdateGroundSpellReticle()
{
    if (!ConnectionManager || !ConnectionManager->HasPendingGroundSpell())
    {
        SetGroundSpellReticleState(EGroundSpellReticle::Hidden);
        return;
    }

    const uint32 SpellId = ConnectionManager->PendingGroundSpell;
    const uint64 CasterGuid = ConnectionManager->GetPendingGroundSpellCasterGuid();
    const auto& Packets = ConnectionManager->PacketHandler;
    const auto* Caster = Packets.EntityManager.Find(CasterGuid);
    const auto& Spells = FDbcStore::Get().Spells();
    const auto* Spell = Spells.GetById(SpellId);
    const auto* Frames = UIManager ? UIManager->GetFrameManager() : nullptr;
    FVector2D Pointer;
    FHitResult Floor;
    if (!Caster || !Caster->IsUnit() || !Spell || !GetPawn() || IsPointerOverNativeWindow(&Pointer) || Pointer.GetMin() < 0.0 ||
        (Frames && Frames->HitTestFrames(Pointer.X, Pointer.Y) >= 0) || !TraceGroundSpellSurface(Pointer, Floor))
    {
        SetGroundSpellReticleState(EGroundSpellReticle::Hidden, SpellId, CasterGuid);
        return;
    }

    FVector Source = Caster->Movement.Position;
    if (CasterGuid == Packets.EntityManager.LocalPlayerGuid)
    {
        // The local capsule moves ahead of the last location sent to the server.
        if (const auto* LocalAvatar = Cast<ACharacter>(GetPawn()))
        {
            const FVector Feet = LocalAvatar->GetActorLocation() - FVector(0, 0, LocalAvatar->GetCapsuleComponent()->GetScaledCapsuleHalfHeight());
            Source = FWowCoordinate::UEToWow(Feet);
        }
    }

    double Min = 0.0, Max = 0.0;
    GroundSpellRange(Packets, *Caster, *Spell, Min, Max);
    const double DistanceSquared = FVector::DistSquared(Source, FWowCoordinate::UEToWow(Floor.ImpactPoint));
    const double Distance = FMath::Sqrt(DistanceSquared);
    if (DistanceSquared > FMath::Square(4.0 * Max))
    {
        SetGroundSpellReticleState(EGroundSpellReticle::Hidden, SpellId, CasterGuid, 0.0f, Distance);
        return;
    }
    const bool bValid = DistanceSquared >= FMath::Square(Min) && DistanceSquared <= FMath::Square(Max);
    const auto State = bValid ? EGroundSpellReticle::Valid : EGroundSpellReticle::OutOfRange;
    const double ModifiedRadius = bValid ? Packets.ApplySpellModifier(*Spell, FWowPacketHandler::ESpellModifierOp::Radius,
        Spells.GroundTargetRadius(SpellId, Caster->GetLevel())) : 0.0;
    const float Radius = ModifiedRadius > 0.0 ? static_cast<float>(FMath::Min(ModifiedRadius, double(MaxRadius))) : DefaultRadius;
    const double Now = GetWorld()->GetTimeSeconds();
    if (GroundSpellReticleState == State && GroundSpellReticleSpell == SpellId && GroundSpellReticleCaster == CasterGuid &&
        Radius == GroundSpellReticleRadius && GroundSpellReticleSurface.Get() == Floor.GetComponent() &&
        GroundSpellReticleCenter.Equals(Floor.ImpactPoint, 1.0) && Now < NextGroundSpellProjection)
    {
        return;
    }

    CacheWorldResources();
    const int32 TextureIndex = bValid ? 0 : 1;
    auto& Texture = bValid ? GroundSpellReticleValidTexture : GroundSpellReticleInvalidTexture;
    if (CachedMpq && !(GroundSpellReticleTexturesLoaded & (1 << TextureIndex)))
    {
        const TCHAR* Path = bValid ? TEXT("Interface\\SpellShadow\\Spell-Shadow-Acceptable.blp") :
            TEXT("Interface\\SpellShadow\\Spell-Shadow-Unacceptable.blp");
        Texture = FWowTerrainMaterial::LoadBlpTexture(Path, CachedMpq, CachedAssetCache, true, 0);
        GroundSpellReticleTexturesLoaded |= 1 << TextureIndex;
    }
    if (!Texture)
    {
        SetGroundSpellReticleState(EGroundSpellReticle::Hidden, SpellId, CasterGuid, Radius, Distance);
        return;
    }

    const auto Projection = ProjectToWorld(*GetWorld(), Floor, double(Radius) * FWowCoordinate::SCALE, GetPawn());
    if (Projection.Indices.IsEmpty())
    {
        SetGroundSpellReticleState(EGroundSpellReticle::Hidden, SpellId, CasterGuid, Radius, Distance);
        return;
    }

    if (!IsValid(GroundSpellReticle))
    {
        auto* Parent = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Materials/M_WowParticleAlpha.M_WowParticleAlpha"));
        if (!Parent) return;

        // A controller is hidden in game. Give the preview its own visible, non-replicated actor.
        FActorSpawnParameters Params;
        Params.ObjectFlags |= RF_Transient;
        Params.Owner = this;
        auto* Preview = GetWorld()->SpawnActor<AActor>(Params);
        if (!Preview) return;
        GroundSpellReticle = NewObject<UProceduralMeshComponent>(Preview, TEXT("GroundSpellReticle"));
        Preview->SetRootComponent(GroundSpellReticle);
        GroundSpellReticle->SetHiddenInSceneCapture(true);
        GroundSpellReticle->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        GroundSpellReticle->SetCastShadow(false);
        GroundSpellReticle->bReceivesDecals = false;
        GroundSpellReticle->SetMaterial(0, UMaterialInstanceDynamic::Create(Parent, GroundSpellReticle));
        GroundSpellReticle->RegisterComponent();
    }

    auto* Material = CastChecked<UMaterialInstanceDynamic>(GroundSpellReticle->GetMaterial(0));
    Material->SetTextureParameterValue(TEXT("ParticleTexture"), Texture);
    GroundSpellReticle->SetWorldLocation(Floor.ImpactPoint);
    GroundSpellReticle->CreateMeshSection(0, Projection.Vertices, Projection.Indices, {}, Projection.UV, Projection.Colors, {}, false);
    GroundSpellReticle->SetVisibility(true);
    GroundSpellReticleCenter = Floor.ImpactPoint;
    GroundSpellReticleSurface = Floor.GetComponent();
    GroundSpellReticleRadius = Radius;
    NextGroundSpellProjection = Now + .1;
    SetGroundSpellReticleState(State, SpellId, CasterGuid, Radius, Distance);
}
