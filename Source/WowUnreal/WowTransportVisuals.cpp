#include "WowGameplayController.h"
#include "Components/StaticMeshComponent.h"
#include "Coord/WowCoordinate.h"
#include "Engine/World.h"
#include "Formats/AdtTypes.h"
#include "Formats/M2Types.h"
#include "WowConnectionManager.h"
#include "WowDoodadManager.h"
#include "WowTransportRoute.h"
#include "WowWmoRenderer.h"
#include "WowWorldCollision.h"

DEFINE_LOG_CATEGORY_STATIC(LogWowTransportVisuals,Log,All);

bool AWowGameplayController::IsTransportFloorPending(const FVector& Feet, float MaxRise) const
{
    // At an unbased arrival the nearest deck can still be cooking, even
    // though the static floor many yards below it already passes a trace.
    for (const auto& Entry : TransportSurfaceGuids)
    {
        const AActor* Surface = Entry.Key.Get();
        if (!Surface || !Surface->GetActorEnableCollision() || Surface->IsHidden()) continue;
        const FBox Bounds = Surface->GetComponentsBoundingBox(true);
        if (Bounds.IsValid && Bounds.ExpandBy(FVector(1., 1., MaxRise)).IsInsideOrOn(Feet) &&
            !FWowWorldCollision::IsReady(Surface))
            return true;
    }
    return false;
}

void AWowGameplayController::SyncTransportRoute(const FWowGameObjectEntity& Entity)
{
    if (!ConnectionManager || !Entity.GameObjectTransportProgress.IsSet()) return;
    auto& Playback = TransportPlayback.FindOrAdd(Entity.Guid);
    if (Playback.SampleReceivedAt != Entity.GameObjectTransportReceivedAt)
    {
        Playback.Origin = Entity.Movement.Position;
        Playback.Facing = Entity.Movement.Orientation;
        Playback.SampleReceivedAt = Entity.GameObjectTransportReceivedAt;
    }
    if (Playback.Route.IsValid()) return;
    auto& Packets = ConnectionManager->PacketHandler;
    const auto* Template = Packets.GameObjectTemplates.Find(Entity.Entry);
    if (!Template)
    {
        Packets.RequestGameObjectTemplate(Entity.Entry, Entity.Guid);
        return;
    }
    CacheWorldResources();
    if (!CachedMpq || !CachedAssetCache) return;
    ReadGameObjectDisplayModels();
    const auto* Model = GameObjectDisplayModels.Find(Entity.GetGameObjectDisplayId());
    if (!Model) return;
    Playback.Model = *Model;
    auto& Route = TransportRoutes.FindOrAdd(Entity.Entry);
    if (!Route.IsValid())
    {
        Route = MakeShared<FWowTransportRoute>();
        const bool Ship = Entity.GetGameObjectType() == WowGameObjectType::MO_TRANSPORT;
        Route->Load(*CachedMpq, Entity.Entry, Template->Data[0], Template->Data[1], Template->Data[2], Ship);
    }
    Playback.Route = Route;
}

AActor* AWowGameplayController::SpawnTransportVisual(const FString& Path, const FTransform& Transform)
{
    auto* World = GetWorld();
    if (Path.EndsWith(TEXT(".wmo")))
        return FWowWmoRenderer::SpawnWmo(World, Path, FAdtWmoPlacement{}, CachedMpq, CachedAssetCache,
            nullptr, nullptr, 0, MAX_int32, nullptr, &Transform);

    const auto Model = FWowDoodadManager::GetOrParseM2(Path, CachedMpq);
    auto* Mesh = Model ? FWowDoodadManager::GetOrCreateStaticMesh(Path, CachedMpq, CachedAssetCache) : nullptr;
    if (!Mesh) return nullptr;
    auto* Actor = World->SpawnActor<AActor>();
    if (!Actor) return nullptr;
    auto* Root = NewObject<USceneComponent>(Actor, TEXT("TransportRoot"));
    Actor->SetRootComponent(Root);
    Root->RegisterComponent();
    Actor->SetActorTransform(Transform);
    auto* Display = NewObject<UStaticMeshComponent>(Actor, TEXT("TransportGeometry"));
    Actor->AddInstanceComponent(Display);
    Display->SetupAttachment(Root);
    Display->SetRelativeRotation(FRotator(0,-90,0));
    Display->SetStaticMesh(Mesh);
    Display->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Display->RegisterComponent();
    TArray<FVector> Vertices;
    TArray<int32> Triangles;
    FWowWorldCollision::AppendM2(*Model, FTransform::Identity, Vertices, Triangles);
    FWowWorldCollision::Create(Display, TEXT("TransportFloor"), Vertices, Triangles);
    return Actor;
}

void AWowGameplayController::TickTransportVisuals()
{
    if (!ConnectionManager || TransportPlayback.IsEmpty()) return;
    auto& Packets = ConnectionManager->PacketHandler;
    const double Now = FPlatformTime::Seconds();
    const auto* RiderPawn = GetPawn().Get();
    const auto* PlayerEntity = Packets.EntityManager.GetLocalPlayer();
    for (auto It = TransportPlayback.CreateIterator(); It; ++It)
    {
        auto* Entity = Packets.EntityManager.FindGameObject(It.Key());
        if (!Entity || !Entity->IsTransportSurface()) { It.RemoveCurrent(); continue; }
        auto& Playback = It.Value();
        if (!Playback.Route.IsValid()) SyncTransportRoute(*Entity);
        if (!Playback.Route.IsValid() || !Playback.Route->Period) continue;
        const auto* Template = Packets.GameObjectTemplates.Find(Entity->Entry);
        if (!Template || !Entity->GameObjectTransportProgress.IsSet()) continue;
        const bool Ship = Entity->GetGameObjectType() == WowGameObjectType::MO_TRANSPORT;
        const uint32 Period = Ship && Entity->GetGameObjectLevel() > 0 ? Entity->GetGameObjectLevel() : Playback.Route->Period;
        const uint32 Pause = Ship ? 0 : FMath::Min(Template->Data[0], Period);
        const bool Ready = Entity->GetFieldByte(GameObjectField::BYTES_1, 0) == 1;
        uint32 Progress = Entity->GameObjectTransportProgress.GetValue();
        double Sample = Entity->GameObjectTransportReceivedAt;
        if (Pause && Entity->GameObjectTransportDynamicReceivedAt > Sample)
        {
            const double Fraction = double(Entity->GetField(GameObjectField::DYNAMIC) >> 16) / 65535;
            Progress = Ready ? Pause + FMath::RoundToInt(Fraction * (Period - Pause)) : FMath::RoundToInt(Fraction * Pause);
            Sample = Entity->GameObjectTransportDynamicReceivedAt;
        }
        const uint32 Delta = static_cast<uint32>(FMath::Max(0., Now - Sample) * 1000.);
        if (Pause)
        {
            if (Ready)
            {
                const uint64 Next = uint64(FMath::Max(Pause, Progress)) + Delta;
                Progress = Progress && Next < Period ? static_cast<uint32>(Next) : 0;
            }
            else Progress = FMath::Min(Pause, (Progress > Pause ? 0 : Progress) + Delta);
        }
        else if (!Ship || !Template->Data[8] || !Ready) Progress += Delta;
        const uint32 Phase = uint64(Progress % Period) * Playback.Route->Period / Period;
        const double PathRotation = (Entity->GetParentRotationComponent(2) < 0 ? -2. : 2.) * FMath::Acos(Entity->GetParentRotationComponent(3));
        FVector Position;
        double Facing = 0;
        AActor* Actor = SpawnedEntityActors.FindRef(Entity->Guid).Get();
        if (!Playback.Route->Sample(Phase, Packets.CurrentMapId, Playback.Origin, Playback.Facing, PathRotation, Position, Facing))
        {
            if (IsValid(Actor)) { Actor->SetActorHiddenInGame(true); Actor->SetActorEnableCollision(false); }
            continue;
        }
        Entity->Movement.Position = Position;
        Entity->Movement.Orientation = Facing;
        Entity->Movement.TransportTime = Ship ? Progress : Progress % Period;
        const FVector Location = FWowCoordinate::WowToUE(Position);
        const FTransform Pose(FRotator(0, -FMath::RadiansToDegrees(Facing), 0), Location,
            FVector(Entity->Scale > 0 && FMath::IsFinite(Entity->Scale) ? Entity->Scale : 1.f));
        if (!IsValid(Actor))
        {
            // Continent ships are sent map-wide. Load their actual models when they approach the player.
            const bool Aboard = PlayerEntity && PlayerEntity->Movement.TransportGuid == Entity->Guid;
            if (Playback.FailedVisual || (!Aboard && (!RiderPawn || FVector::DistSquared(RiderPawn->GetActorLocation(), Location) > FMath::Square(500. * FWowCoordinate::SCALE)))) continue;
            Actor = SpawnTransportVisual(Playback.Model, Pose);
            Playback.FailedVisual = !IsValid(Actor);
            if (!Actor) continue;
            SpawnedEntityActors.Add(Entity->Guid, Actor);
            RegisterTransportSurface(Entity->Guid, *Actor);
            UE_LOG(LogWowTransportVisuals, Log, TEXT("Transport visual guid=%llu entry=%u model=%s period=%u phase=%u position=%s facing=%.3f"),
                Entity->Guid, Entity->Entry, *Playback.Model, Period, Phase, *Position.ToString(), Facing);
        }
        if (Actor->IsHidden()) { Actor->SetActorHiddenInGame(false); Actor->SetActorEnableCollision(true); }
        if (!Actor->GetActorTransform().Equals(Pose)) Actor->SetActorTransform(Pose);
    }
}
