#include "WowSkyGeometry.h"

#if !UE_BUILD_SHIPPING
#include "CollisionQueryParams.h"
#include "Coord/WowCoordinate.h"
#include "Engine/World.h"
#include "Formats/WdtTypes.h"
#include "HAL/PlatformTime.h"
#include "ProceduralMeshComponent.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "WowDoodadManager.h"
#include "WowTerrainTile.h"
#include "WowWmoArea.h"
#include "WowWorldCollision.h"
#include "WowWorldManager.h"

namespace
{
FBox SkyColumnEyeBounds(const FAdtWmoPlacement& Placement)
{
    const FBox& Bounds = Placement.BoundingBox;
    if (!Bounds.IsValid || (Placement.Flags & 1)) return FBox(ForceInit);
    // Include the floor search used by UWowWmoAreaComponent::Locate as well as the roof ray.
    constexpr double FloorDepthYards = 12.0;
    constexpr double MarginYards = 0.25;
    return FBox(Bounds.Min - FVector(MarginYards, WowSkyGeometry::RoofTraceCm / FWowCoordinate::SCALE + MarginYards, MarginYards),
        Bounds.Max + FVector(MarginYards, FloorDepthYards + MarginYards, MarginYards));
}
FBox WorldColumnEyeBounds(const FBox& Bounds)
{
    if (!Bounds.IsValid || Bounds.Min.ContainsNaN() || Bounds.Max.ContainsNaN())
        return FBox(ForceInit);
    // Match the upward roof ray and the lower extent of the WMO floor query.
    constexpr double Margin = .25 * FWowCoordinate::SCALE;
    return FBox(Bounds.Min - FVector(Margin, Margin, WowSkyGeometry::RoofTraceCm + Margin),
        Bounds.Max + FVector(Margin, Margin, 12. * FWowCoordinate::SCALE + Margin));
}

bool HasRoof(UWorld& World, const FVector& Eye)
{
    TRACE_CPUPROFILER_EVENT_SCOPE(WowSkyRoofTrace);
    // An asynchronous collision cook can install the roof between ticks even if the eye has not moved.
    return World.LineTraceTestByObjectType(Eye, Eye + FVector(0., 0., WowSkyGeometry::RoofTraceCm),
        FCollisionObjectQueryParams(ECC_WorldStatic), FCollisionQueryParams(SCENE_QUERY_STAT(WowSkyM2Roof), true));
}
}

bool WowSkyGeometry::IsCoveredEye(UWorld& World, const FVector& Eye, uint32 MapId)
{
    if (HasRoof(World, Eye)) return true;
    TRACE_CPUPROFILER_EVENT_SCOPE(WowSkyFloorTrace);
    const auto Area = UWowWmoAreaComponent::Locate(&World, Eye, MapId);
    return Area.Indoors || Area.bUsesWmoLighting;
}

void WowSkyGeometry::FSample::BuildDoodadCandidates(const AWowTerrainTile& Tile, FTileWork& Work, const FVector& Eye)
{
    TRACE_CPUPROFILER_EVENT_SCOPE(WowSkyDoodadCandidates);
    const FVector Margin(8., 8., 4.);
    Work.DoodadRegion = FBox(Eye - Margin * FWowCoordinate::SCALE, Eye + Margin * FWowCoordinate::SCALE);
    Work.Doodads.Reset();
    Work.FirstUnknownJob = INDEX_NONE;
    Work.UnknownModel.Reset();
    for (int32 Job = Work.DoodadJobs.Num(); Job < Tile.PendingDoodads.Num(); ++Job)
    {
        const auto& Placements = Tile.PendingDoodads[Job];
        const int32 NameIndex = Placements.IsEmpty() ? INDEX_NONE : Placements[0].NameIndex;
        const auto Model = Tile.DoodadPaths.IsValidIndex(NameIndex)
            ? FWowDoodadManager::FindParsedM2ForSky(Tile.DoodadPaths[NameIndex]) : nullptr;
        if (!Model)
        {
            // The MDDF origin alone does not bound authored physics. Jobs pop
            // from the end, so the first unknown still blocks until consumed.
            Work.FirstUnknownJob = Job;
            if (Tile.DoodadPaths.IsValidIndex(NameIndex)) Work.UnknownModel = Tile.DoodadPaths[NameIndex];
            Work.NextUnknownCheck = FPlatformTime::Seconds() + .1;
            break;
        }
        if (Model->CollisionVertices.IsEmpty() || Model->CollisionIndices.Num() < 3)
        {
            Work.DoodadJobs.Emplace();
            continue;
        }

        FPendingDoodadJob JobBounds;
        JobBounds.Instances.Reserve(Placements.Num());
        FBox LocalBounds(ForceInit);
        for (const FVector& Vertex : Model->CollisionVertices)
        {
            if (Vertex.ContainsNaN())
            {
                Work.FirstUnknownJob = Job;
                break;
            }
            LocalBounds += FWowCoordinate::ModelToUE(Vertex);
        }
        if (Work.FirstUnknownJob != INDEX_NONE) break;
        for (const auto& Placement : Placements)
        {
            if (!Tile.DoodadPaths.IsValidIndex(Placement.NameIndex) ||
                Tile.DoodadPaths[Placement.NameIndex] != Tile.DoodadPaths[NameIndex] ||
                Placement.Position.ContainsNaN() || Placement.Rotation.ContainsNaN())
            {
                Work.FirstUnknownJob = Job;
                break;
            }
            const FVector Origin = FWowCoordinate::AdtToUE(Placement.Position.X, Placement.Position.Y, Placement.Position.Z);
            const FTransform Instance(FWowCoordinate::WowRotationToUE(Placement.Rotation.X, Placement.Rotation.Y, Placement.Rotation.Z),
                Origin, FVector(Placement.GetScaleFloat()));
            const FBox Bounds = WorldColumnEyeBounds(LocalBounds.TransformBy(Instance));
            if (!Bounds.IsValid)
            {
                Work.FirstUnknownJob = Job;
                break;
            }
            JobBounds.EyeBounds += Bounds;
            JobBounds.Instances.Add(Bounds);
        }
        if (Work.FirstUnknownJob != INDEX_NONE) break;
        Work.DoodadJobs.Add(MoveTemp(JobBounds));
    }
    for (int32 Job = 0; Job < Work.DoodadJobs.Num(); ++Job)
    {
        const auto& Bounds = Work.DoodadJobs[Job];
        if (!Bounds.EyeBounds.IsValid || !Bounds.EyeBounds.Intersect(Work.DoodadRegion)) continue;
        for (const auto& Instance : Bounds.Instances)
            if (Instance.Intersect(Work.DoodadRegion)) Work.Doodads.Add({Instance, Job});
    }
}

WowSkyGeometry::EStatus WowSkyGeometry::FSample::EvaluateTile(AWowTerrainTile& Tile, const FVector& Eye)
{
    auto& Work = TileWork.FindOrAdd(&Tile);
    if (Work.BuildRevision != Tile.SkyGeometryBuildRevision)
    {
        Work = FTileWork{};
        Work.BuildRevision = Tile.SkyGeometryBuildRevision;
    }
    const int32 Pending = Tile.PendingDoodads.Num();
    if (Pending < Work.DoodadJobs.Num())
        Work.DoodadJobs.SetNum(Pending, EAllowShrinking::No);
    if (Pending > 0)
    {
        if (Pending > Work.DoodadJobCount || !Work.DoodadRegion.IsInsideOrOn(Eye))
            BuildDoodadCandidates(Tile, Work, Eye);
        else if (Pending < Work.DoodadJobCount)
            Work.Doodads.RemoveAll([Pending](const auto& Entry) { return Entry.JobIndex >= Pending; });
        if (Work.FirstUnknownJob != INDEX_NONE && Work.FirstUnknownJob < Pending &&
            !Work.UnknownModel.IsEmpty() && FPlatformTime::Seconds() >= Work.NextUnknownCheck)
        {
            Work.NextUnknownCheck = FPlatformTime::Seconds() + .1;
            if (FWowDoodadManager::FindParsedM2ForSky(Work.UnknownModel))
                BuildDoodadCandidates(Tile, Work, Eye);
        }
        if ((Work.FirstUnknownJob != INDEX_NONE && Work.FirstUnknownJob < Pending) ||
            Work.Doodads.ContainsByPredicate([&](const auto& Entry) { return Entry.EyeBounds.IsInsideOrOn(Eye); }))
        {
            Work.DoodadJobCount = Pending;
            return EStatus::Doodads;
        }
    }
    Work.DoodadJobCount = Pending;

    if (Work.CollisionScanCount != Pending)
    {
        TRACE_CPUPROFILER_EVENT_SCOPE(WowSkyDoodadPhysics);
        // The only new cooks on this already loaded tile come from completing
        // a doodad job. The terrain cook was installed when the tile was built.
        Work.CollisionScanCount = Pending;
        Work.Cooks.Reset();
        TInlineComponentArray<UProceduralMeshComponent*> Components(&Tile);
        for (auto* Component : Components)
        {
            if (Component->GetCollisionEnabled() == ECollisionEnabled::NoCollision ||
                Component->BodyInstance.IsValidBodyInstance() || !Component->ContainsPhysicsTriMeshData(true))
                continue;
            FBox Bounds(ForceInit);
            for (int32 Index = 0; Index < Component->GetNumSections(); ++Index)
            {
                const auto* Section = Component->GetProcMeshSection(Index);
                if (!Section || !Section->bEnableCollision) continue;
                if (!Section->SectionLocalBox.IsValid || Section->SectionLocalBox.Min.ContainsNaN() ||
                    Section->SectionLocalBox.Max.ContainsNaN())
                {
                    Bounds = FBox(ForceInit);
                    break;
                }
                Bounds += Section->SectionLocalBox;
            }
            Work.Cooks.Add({Component, WorldColumnEyeBounds(Bounds.IsValid
                ? Bounds.TransformBy(Component->GetComponentTransform()) : Bounds)});
        }
    }
    Work.Cooks.RemoveAll([](const auto& Cook)
    {
        const auto* Component = Cook.Component.Get();
        return !Component || Component->GetCollisionEnabled() == ECollisionEnabled::NoCollision ||
            Component->BodyInstance.IsValidBodyInstance();
    });
    if (Work.Cooks.ContainsByPredicate([&](const auto& Cook)
        { return !Cook.EyeBounds.IsValid || Cook.EyeBounds.IsInsideOrOn(Eye); }))
        return EStatus::TileCollision;
    return EStatus::Ready;
}

void WowSkyGeometry::FSample::UpdatePlacements(AWowWorldManager& World, const FVector& AdtEye, FTiles&& Tiles)
{
    const bool bSameWorld = PreviousWorld.Get() == &World && PreviousGeneration == World.MapGeneration;
    if (bSameWorld && PreviousEyeRegion.IsInsideOrOn(AdtEye) && PreviousTiles == Tiles)
        return;

    if (!bSameWorld) Placements.Reset();
    const auto OldPlacements = MoveTemp(Placements);
    PreviousWorld = &World;
    PreviousGeneration = World.MapGeneration;
    PreviousTiles = MoveTemp(Tiles);
    // Keep a small candidate region, then test each candidate against the actual eye every frame.
    const FVector Margin(8., 4., 8.);
    PreviousEyeRegion = FBox(AdtEye - Margin, AdtEye + Margin);
    for (const auto& TileRef : PreviousTiles)
    {
        const auto* Tile = TileRef.Get();
        for (const auto& Modf : Tile->WmoPlacements)
        {
            const FBox EyeBounds = SkyColumnEyeBounds(Modf);
            if (!EyeBounds.IsValid || !EyeBounds.Intersect(PreviousEyeRegion) || Modf.Position.ContainsNaN() ||
                !Tile->WmoPaths.IsValidIndex(Modf.NameIndex) || Tile->WmoPaths[Modf.NameIndex].IsEmpty())
                continue;

            auto& Placement = Placements.AddDefaulted_GetRef();
            Placement.Tile = TileRef;
            Placement.Id = Modf.UniqueId;
            Placement.Origin = FWowCoordinate::AdtToUE(Modf.Position.X, Modf.Position.Y, Modf.Position.Z);
            Placement.EyeBounds = EyeBounds;
            Placement.PathKey = Tile->WmoPaths[Modf.NameIndex].ToLower();
            if (const auto* Old = OldPlacements.FindByPredicate([&](const auto& Entry) { return Entry.Id == Placement.Id; }))
            {
                Placement.Actor = Old->Actor;
                Placement.bCollisionReady = Old->bCollisionReady;
            }
        }
    }
}

WowSkyGeometry::EStatus WowSkyGeometry::FSample::Evaluate(AWowWorldManager& World, const FVector& Eye)
{
    TRACE_CPUPROFILER_EVENT_SCOPE(WowSkyLocalGeometry);
    if (!World.bStreamingEnabled || World.bStreamingSuspended || !World.WdtData || !World.WdtData->bIsValid ||
        (World.WdtData->Flags & 1) || Eye.ContainsNaN())
        return EStatus::WorldUnavailable;

    const FIntPoint Center = FWowCoordinate::WorldToTile(Eye);
    if (Center.X < 0 || Center.X >= 64 || Center.Y < 0 || Center.Y >= 64)
        return EStatus::WorldUnavailable;
    World.bTrackSkyWmoRequests = true;

    // Placements can extend into the next tile. Inspect that ring of full-detail
    // ADTs, independently of the wider terrain rings and their work queues.
    FTiles Tiles;
    for (int32 X = FMath::Max(0, Center.X - 1); X <= FMath::Min(63, Center.X + 1); ++X)
    {
        for (int32 Y = FMath::Max(0, Center.Y - 1); Y <= FMath::Min(63, Center.Y + 1); ++Y)
        {
            if (!World.WdtData->TileExists[X][Y]) continue;
            auto* Tile = World.LoadedTiles.FindRef(World.TileKey(X, Y)).Get();
            if (!IsValid(Tile)) return EStatus::Terrain;
            Tiles.Emplace(Tile);
        }
    }

    const FVector AdtEye(Eye.Y / FWowCoordinate::SCALE + FWowCoordinate::ADT_CENTER_X,
        Eye.Z / FWowCoordinate::SCALE, -Eye.X / FWowCoordinate::SCALE + FWowCoordinate::ADT_CENTER_Z);
    if (WorkTiles != Tiles)
    {
        WorkTiles = Tiles;
        for (auto It = TileWork.CreateIterator(); It; ++It)
            if (!WorkTiles.Contains(It.Key())) It.RemoveCurrent();
    }
    for (const auto& Tile : Tiles)
    {
        const EStatus TileStatus = EvaluateTile(*Tile.Get(), Eye);
        if (TileStatus != EStatus::Ready) return TileStatus;
    }
    UpdatePlacements(World, AdtEye, MoveTemp(Tiles));
    if (Placements.IsEmpty()) return EStatus::Ready;

    const FVector StreamFocus = World.StreamingPosition(Eye);
    const float RadiusSq = FMath::Square(World.WmoRadius);
    for (auto& Placement : Placements)
    {
        if (!Placement.EyeBounds.IsInsideOrOn(AdtEye)) continue;
        const auto* Tile = Placement.Tile.Get();
        const bool bSpawned = World.SpawnedWmoIds.Contains(Placement.Id);
        AActor* Wmo = bSpawned ? Placement.Actor.Get() : nullptr;
        if (!Wmo)
        {
            Wmo = Tile->SpawnedWmos.FindRef(Placement.Id).Get();
            if (!IsValid(Wmo) && bSpawned)
            {
                // A duplicated MODF may belong to a different tile. Cache the live owner.
                for (const auto& Other : World.LoadedTiles)
                {
                    if (!IsValid(Other.Value)) continue;
                    Wmo = Other.Value->SpawnedWmos.FindRef(Placement.Id).Get();
                    if (IsValid(Wmo)) break;
                }
            }
            if (!IsValid(Wmo)) Wmo = nullptr;
            Placement.Actor = Wmo;
            Placement.bCollisionReady = false;
        }

        if (Wmo)
        {
            // Terrain WMO groups only grow through the actor's initial load job.
            // Commit the positive cache after the final group and collision cook.
            if (Placement.bCollisionReady) continue;
            if (World.PendingWmoLoads.ContainsByPredicate([Wmo](const auto& Job)
                {
                    return Job.Actor.Get() == Wmo && Job.Next < Job.Order.Num();
                }) || !FWowWorldCollision::IsReady(Wmo))
                return EStatus::Wmo;
            Placement.bCollisionReady = true;
            continue;
        }

        if (float(FVector::DistSquared(StreamFocus, Placement.Origin)) > RadiusSq ||
            World.ActiveWmoGroupCount >= World.MaxActiveWmoGroups)
            continue;
        const uint32* GroupCount = World.WmoGroupCounts.Find(Placement.PathKey);
        if (GroupCount && (!*GroupCount || *GroupCount > uint32(World.MaxActiveWmoGroups - World.ActiveWmoGroupCount)))
            continue;

        // A missing actor by itself is not a request. The last scan may have
        // exhausted this column while other tiles still have scheduled work.
        if (!Tile->bSkyObjectScanComplete || !World.SkyObjectScanFocus.IsSet() ||
            float(FVector::DistSquared(World.SkyObjectScanFocus.GetValue(), Placement.Origin)) > RadiusSq ||
            World.SkyWmosWaitingToStart.Contains(Placement.Id))
            return EStatus::Wmo;
    }
    return EStatus::Ready;
}

#if WITH_DEV_AUTOMATION_TESTS
#include "Components/BoxComponent.h"
#include "Engine/Engine.h"
#include "Components/SceneComponent.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/ScopeExit.h"
#include "PhysicsEngine/BodySetup.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowSkyLocalGeometry, "WowUnreal.World.SkyLocalGeometry",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowSkyLocalGeometry::RunTest(const FString&)
{
    using E = WowSkyGeometry::EStatus;
    auto* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Test world"), World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    auto* Manager = World->SpawnActor<AWowWorldManager>();
    Manager->bStreamingEnabled = true;
    Manager->WdtData = MakeUnique<FWdtData>();
    Manager->WdtData->bIsValid = true;
    Manager->WdtData->TileExists[32][32] = true;
    Manager->WdtData->TileExists[33][32] = true;
    Manager->WdtData->TileExists[37][38] = true;

    // Choose a fixed eye near a tile edge. The roof below is authored in the adjacent tile.
    const FVector Eye = FWowCoordinate::AdtToUE(33 * FWowCoordinate::TILE_SIZE - 3, 100,
        32.5f * FWowCoordinate::TILE_SIZE);
    const FVector AdtEye(33 * FWowCoordinate::TILE_SIZE - 3, 100, 32.5f * FWowCoordinate::TILE_SIZE);
    const FBox RoofBounds(AdtEye + FVector(-4, 1, -3), AdtEye + FVector(12, 4, 3));
    WowSkyGeometry::FSample Sample;
    const auto Local = [&]() { return Sample.Evaluate(*Manager, Eye); };
    const auto AddTile = [&](int32 X, int32 Y)
    {
        auto* Tile = World->SpawnActor<AWowTerrainTile>();
        Manager->LoadedTiles.Add(Manager->TileKey(X, Y), Tile);
        return Tile;
    };
    const auto AddPlacement = [&](AWowTerrainTile& Tile, uint32 Id, int32 NameIndex, const FVector& Position, const FBox& Bounds)
    {
        auto& Placement = Tile.WmoPlacements.Emplace_GetRef();
        Placement.UniqueId = Id;
        Placement.NameIndex = NameIndex;
        Placement.Position = Position;
        Placement.BoundingBox = Bounds;
    };
    AddTile(32, 32);
    TestTrue(TEXT("Missing neighboring ADT can still contain the roof placement"), Local() == E::Terrain);
    auto* Adjacent = AddTile(33, 32);
    Manager->PendingTileKeys.Add(Manager->TileKey(37, 38));
    Manager->PendingLod1Keys.Add(Manager->TileKey(39, 38));
    Manager->PendingWdlKeys.Add(Manager->TileKey(40, 39));
    TestFalse(TEXT("The terrain streaming queue is busy"), Manager->IsStreamingWorkIdle());

    Adjacent->WmoPaths = {TEXT(""), TEXT("MissingRoot.wmo"), TEXT("Distant.wmo"), TEXT("SideRoof.wmo")};
    Manager->WmoGroupCounts.Add(TEXT("missingroot.wmo"), 0);
    AddPlacement(*Adjacent, 310, INDEX_NONE, AdtEye, RoofBounds);
    AddPlacement(*Adjacent, 311, 0, AdtEye, RoofBounds);
    AddPlacement(*Adjacent, 312, 1, AdtEye, RoofBounds);
    AddPlacement(*Adjacent, 313, 2, AdtEye, RoofBounds.ShiftBy(FVector(60, 0, 0)));
    AddPlacement(*Adjacent, 315, 2, AdtEye + FVector(100000, 0, 0), RoofBounds);
    AddPlacement(*Adjacent, 316, 3, AdtEye, RoofBounds.ShiftBy(FVector(0, 0, 6)));
    TestTrue(TEXT("Bad path, absent root, different column and out-of-range origin do not hold the sky"), Local() == E::Ready);
    TestTrue(TEXT("Moving within the cache region still checks an adjoining valid column"),
        Sample.Evaluate(*Manager, Eye - FVector(4. * FWowCoordinate::SCALE, 0, 0)) == E::Wmo);

    // Replace a tile without moving the eye to exercise invalidation of the cached column.
    Adjacent->Destroy();
    Adjacent = AddTile(33, 32);
    Adjacent->WmoPaths.Add(TEXT("Roof.wmo"));
    AddPlacement(*Adjacent, 314, INDEX_NONE, AdtEye, RoofBounds);
    AddPlacement(*Adjacent, 314, 0, AdtEye, RoofBounds);
    Adjacent->PendingDoodads.Emplace();
    TestTrue(TEXT("A local unfinished doodad list keeps the local gate closed"), Local() == E::Doodads);
    Adjacent->PendingDoodads.Reset();
    TestTrue(TEXT("The valid duplicate waits for its first scan despite the earlier bad path"), Local() == E::Wmo);
    Adjacent->bSkyObjectScanComplete = true;
    Manager->SkyObjectScanFocus = Eye + FVector(1.e7, 0, 0);
    TestTrue(TEXT("A column that has just come into streaming range waits for a new scan"), Local() == E::Wmo);
    Manager->SkyObjectScanFocus = Eye;
    Manager->SkyWmosWaitingToStart.Add(314);
    Manager->SkyWmosWaitingToStart.Add(900);
    Manager->PendingObjectGroups = 2;
    TestTrue(TEXT("A locally deferred valid WMO keeps the gate closed"), Local() == E::Wmo);
    Manager->SkyWmosWaitingToStart.Remove(314);
    TestTrue(TEXT("An exhausted local scan ignores other pending objects and terrain"), Local() == E::Ready);
    Manager->SkyWmosWaitingToStart.Add(314);
    Manager->ActiveWmoGroupCount = Manager->MaxActiveWmoGroups;
    TestTrue(TEXT("A placement that the group cap prevents from starting does not hold the sky"), Local() == E::Ready);
    Manager->ActiveWmoGroupCount = 0;
    Manager->SkyWmosWaitingToStart.Remove(314);

    auto* Roof = World->SpawnActor<AActor>();
    auto* OwnerTile = AddTile(37, 38);
    OwnerTile->SpawnedWmos.Add(314, Roof);
    Manager->SpawnedWmoIds.Add(314);
    auto& Load = Manager->PendingWmoLoads.Emplace_GetRef();
    Load.Actor = Roof;
    Load.Order.Add(0);
    TestTrue(TEXT("A live group job stays pending even when the actor belongs to a different tile"), Local() == E::Wmo);
    Manager->PendingWmoLoads.Reset();
    TestTrue(TEXT("The local gate opens with the far queues still active"), Local() == E::Ready);
    TestFalse(TEXT("The fixed eye starts uncovered"), WowSkyGeometry::IsCoveredEye(*World, Eye, 530));

    auto* Blocker = NewObject<UBoxComponent>(Roof);
    Roof->SetRootComponent(Blocker);
    Blocker->SetBoxExtent(FVector(300, 300, 40));
    Blocker->SetCollisionObjectType(ECC_WorldStatic);
    Blocker->SetCollisionResponseToAllChannels(ECR_Block);
    Blocker->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
    Blocker->SetWorldLocation(Eye + FVector(0, 0, 250));
    Blocker->RegisterComponent();
    TestTrue(TEXT("Newly registered roof detected on the next sample at the exact same eye"),
        WowSkyGeometry::IsCoveredEye(*World, Eye, 530));
    Blocker->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    TestFalse(TEXT("Removing the roof also works at the same eye"), WowSkyGeometry::IsCoveredEye(*World, Eye, 530));

    auto* FloorActor = World->SpawnActor<AActor>();
    auto* Floor = NewObject<UBoxComponent>(FloorActor);
    FloorActor->SetRootComponent(Floor);
    Floor->SetBoxExtent(FVector(300, 300, 40));
    Floor->SetCollisionObjectType(ECC_WorldStatic);
    Floor->SetCollisionResponseToAllChannels(ECR_Block);
    Floor->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Floor->SetWorldLocation(Eye - FVector(0, 0, 250));
    Floor->RegisterComponent();
    auto* Area = NewObject<UWowWmoAreaComponent>(FloorActor);
    Area->RootId = MAX_uint32 - 1;
    auto& Room = Area->Groups.Emplace_GetRef();
    Room.Bounds = FBox(FVector(-4), FVector(4));
    Room.Collision = Floor;
    Area->RegisterComponent();
    TestFalse(TEXT("An untracked WMO floor starts without collision"), WowSkyGeometry::IsCoveredEye(*World, Eye, 530));
    Floor->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
    TestFalse(TEXT("The untracked floor is below the eye rather than a roof"), HasRoof(*World, Eye));
    TestTrue(TEXT("New WMO floor collision suppresses the custom sky at the same eye"),
        WowSkyGeometry::IsCoveredEye(*World, Eye, 530));
    Floor->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    TestFalse(TEXT("Removing WMO floor collision restores eligibility at the same eye"),
        WowSkyGeometry::IsCoveredEye(*World, Eye, 530));
    FloorActor->Destroy();

    OwnerTile->SpawnedWmos.Remove(314);
    Manager->SpawnedWmoIds.Remove(314);
    Roof->Destroy();
    Manager->SkyWmosWaitingToStart.Add(314);
    TestTrue(TEXT("A departed owner does not leave ready collision cached for the next actor"), Local() == E::Wmo);
    Manager->SkyWmosWaitingToStart.Remove(314);

    auto* NewRoof = World->SpawnActor<AActor>();
    OwnerTile->SpawnedWmos.Add(314, NewRoof);
    Manager->SpawnedWmoIds.Add(314);
    auto& NewLoad = Manager->PendingWmoLoads.Emplace_GetRef();
    NewLoad.Actor = NewRoof;
    NewLoad.Order.Add(0);
    TestTrue(TEXT("The new owner of the same MODF still waits for its own groups"), Local() == E::Wmo);
    Manager->SuspendStreaming();
    TestTrue(TEXT("A suspended world never reuses a ready sample"), Local() == E::WorldUnavailable);

    World->DestroyWorld(false);
    GEngine->DestroyWorldContext(World);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowSkyDoodadColumns, "WowUnreal.World.SkyDoodadColumns",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowSkyDoodadColumns::RunTest(const FString&)
{
    using E = WowSkyGeometry::EStatus;
    FString Path;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open the local M2 archives"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Path) && Mpq.Initialize(Path))) return false;

    const FString Fence = TEXT("World\\Expansion01\\Doodads\\HellfirePeninsula\\DraeneiFence\\DR_POST_HELLFIRE_RUIN.M2");
    const auto Model = FWowDoodadManager::GetOrParseM2(Fence, &Mpq);
    if (!TestTrue(TEXT("The real fence has authored collision separate from its visual mesh"),
        Model && Model->CollisionVertices.Num() == 71 && Model->CollisionIndices.Num() == 366)) return false;

    auto* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Test world"), World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    ON_SCOPE_EXIT { World->DestroyWorld(false); GEngine->DestroyWorldContext(World); };
    auto* Manager = World->SpawnActor<AWowWorldManager>();
    auto* Tile = World->SpawnActor<AWowTerrainTile>();
    Manager->bStreamingEnabled = true;
    Manager->WdtData = MakeUnique<FWdtData>();
    Manager->WdtData->bIsValid = true;
    Manager->WdtData->TileExists[32][32] = true;
    Manager->LoadedTiles.Add(Manager->TileKey(32, 32), Tile);

    const FVector Origin(32.5f * FWowCoordinate::TILE_SIZE, 100, 32.5f * FWowCoordinate::TILE_SIZE);
    const FVector Eye = FWowCoordinate::AdtToUE(Origin.X, Origin.Y, Origin.Z);
    const FVector AdjacentEye = Eye + FVector(0, 4.5 * FWowCoordinate::SCALE, 0);
    Tile->DoodadPaths = {Fence, TEXT("World\\WowSkyTestUnknownM2.m2")};
    const auto AddJob = [&](int32 NameIndex, const FVector& Position)
    {
        auto& Placement = Tile->PendingDoodads.Emplace_GetRef().Emplace_GetRef();
        Placement.NameIndex = NameIndex;
        Placement.Position = Position;
        Placement.Scale = 2048;
    };
    AddJob(0, Origin + FVector(65, 5, 0));
    AddJob(0, Origin + FVector(4.5, 5, 0));
    WowSkyGeometry::FSample Sample;
    TestTrue(TEXT("Known pending instances away from the column do not prevent the sky"),
        Tile->HasPendingDoodads() && Sample.Evaluate(*Manager, Eye) == E::Ready);
    TestTrue(TEXT("The next eye stays inside the cache region but waits for a scaled M2 above it"),
        Sample.Evaluate(*Manager, AdjacentEye) == E::Doodads);
    AddJob(1, Origin + FVector(150, 5, 0));
    TestTrue(TEXT("Even a far origin stays pending without source collision extents"),
        Sample.Evaluate(*Manager, Eye) == E::Doodads);

    // Advance the queue while retaining the same camera and cached region.
    Tile->PendingDoodads.Pop();
    Tile->PendingDoodads.Pop();
    TestTrue(TEXT("The removed jobs no longer block a fixed eye"),
        Sample.Evaluate(*Manager, AdjacentEye) == E::Ready);

    const auto AddCook = [&](const FVector& Center)
    {
        auto* Component = NewObject<UProceduralMeshComponent>(Tile);
        Component->SetupAttachment(Tile->GetRootComponent());
        Component->bUseAsyncCooking = false;
        Component->bUseComplexAsSimpleCollision = true;
        Component->GetBodySetup()->bDoubleSidedGeometry = true;
        Component->SetCollisionObjectType(ECC_WorldStatic);
        Component->SetCollisionResponseToAllChannels(ECR_Block);
        Component->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
        Component->RegisterComponent();
        Component->CreateMeshSection(0, {Center + FVector(-200, -200, 0), Center + FVector(200, -200, 0),
            Center + FVector(0, 200, 0)}, {0, 2, 1}, {}, {}, {}, {}, true);
        // Keep the triangle and bounds, withhold the query body deterministically.
        Component->DestroyPhysicsState();
        return Component;
    };
    AddCook(Eye + FVector(0, 6500, 500));
    auto* LocalCook = AddCook(AdjacentEye + FVector(0, 0, 500));
    Tile->PendingDoodads.Pop();
    TestTrue(TEXT("The newly queued collision bodies are unresolved"), !FWowWorldCollision::IsReady(Tile));
    TestTrue(TEXT("An unfinished cook outside the column does not prevent the sky"),
        Sample.Evaluate(*Manager, Eye) == E::Ready);
    TestTrue(TEXT("An unfinished cook intersecting the new column still prevents the sky"),
        Sample.Evaluate(*Manager, AdjacentEye) == E::TileCollision);
    TestFalse(TEXT("The withheld physics body cannot already be traced"),
        WowSkyGeometry::IsCoveredEye(*World, AdjacentEye, 530));
    LocalCook->RecreatePhysicsState();
    TestTrue(TEXT("The actual roof trace prevents sky publication as soon as the body is installed"),
        Sample.Evaluate(*Manager, AdjacentEye) == E::Ready &&
        WowSkyGeometry::IsCoveredEye(*World, AdjacentEye, 530));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowSkyWmoFailedStartBudget, "WowUnreal.World.SkyWmoFailedStartBudget",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowSkyWmoFailedStartBudget::RunTest(const FString&)
{
    using E = WowSkyGeometry::EStatus;
    FString Path;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open the original WMO archive for the streaming fixture"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Path) && Mpq.Initialize(Path))) return false;

    auto* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Test world"), World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    ON_SCOPE_EXIT { World->DestroyWorld(false); GEngine->DestroyWorldContext(World); };
    auto* Manager = World->SpawnActor<AWowWorldManager>();
    auto* Tile = World->SpawnActor<AWowTerrainTile>();
    auto* Controller = World->SpawnActor<APlayerController>();
    if (!TestNotNull(TEXT("Streaming player controller"), Controller)) return false;
    // This isolated world hasn't started play. Register the camera just as BeginPlay would.
    if (World->GetFirstPlayerController() != Controller) World->AddController(Controller);
    if (!TestTrue(TEXT("The object streamer can resolve the fixture camera"),
        UGameplayStatics::GetPlayerController(Manager, 0) == Controller)) return false;

    Manager->bStreamingEnabled = true;
    Manager->WdtData = MakeUnique<FWdtData>();
    Manager->WdtData->bIsValid = true;
    Manager->WdtData->TileExists[32][32] = true;
    Manager->LoadedTiles.Add(Manager->TileKey(32, 32), Tile);
    Manager->AssetCache = MakeUnique<FWowAssetCache>();
    Manager->MaxActiveWmoGroups = 16;
    // The test supplies placements directly, skipping normal ADT initialization.
    Tile->GetRootComponent()->SetMobility(EComponentMobility::Static);
    Tile->CachedMpq = &Mpq;
    Tile->CachedCache = Manager->AssetCache.Get();
    Tile->WmoPaths = {
        TEXT("World\\WMO\\Azeroth\\Buildings\\Stormwind\\Stormwind.wmo"),
        TEXT("World\\WMO\\WowUnrealQaMissingSkyRoot.wmo"),
        TEXT("World\\WMO\\WowUnrealQaUnreadableSkyRoot.wmo"),
        TEXT("World\\Wmo\\Azeroth\\Buildings\\GoldshireBlacksmith\\GoldshireBlacksmith.wmo"),
        TEXT("World\\Wmo\\Azeroth\\Buildings\\Human_Farm\\Farm.wmo")
    };
    Manager->WmoGroupCounts.Add(Tile->WmoPaths[2].ToLower(), 1);

    const FVector Origin(32.5f * FWowCoordinate::TILE_SIZE, 100, 32.5f * FWowCoordinate::TILE_SIZE);
    const FVector Eye = FWowCoordinate::AdtToUE(Origin.X, Origin.Y, Origin.Z);
    Manager->StreamingLoadPosition = Eye;
    for (int32 Index = 0; Index < Tile->WmoPaths.Num(); ++Index)
    {
        auto& Placement = Tile->WmoPlacements.Emplace_GetRef();
        Placement.UniqueId = 400 + Index;
        Placement.NameIndex = Index;
        Placement.Position = Origin;
        const FVector Center = Index >= 3 ? Origin : Origin + FVector(80, 0, 0);
        Placement.BoundingBox = FBox(Center - FVector(8), Center + FVector(8));
    }

    WowSkyGeometry::FSample Sample;
    const auto ScanDefersRoof = [&]()
    {
        return Manager->UpdateObjectStreaming() && Manager->SkyWmosWaitingToStart.Contains(403) &&
            !Tile->SpawnedWmos.Contains(403) && Sample.Evaluate(*Manager, Eye) == E::Wmo;
    };
    TestTrue(TEXT("The local sky starts waiting on the unscanned fixture"), Sample.Evaluate(*Manager, Eye) == E::Wmo);
    TestTrue(TEXT("The group cap found after reading Stormwind still defers the valid local roof"),
        ScanDefersRoof() && Manager->WmoGroupCounts.FindRef(Tile->WmoPaths[0].ToLower()) > 16u);
    TestTrue(TEXT("A failed first group-count read still defers the valid local roof"),
        ScanDefersRoof() && Manager->WmoGroupCounts.Contains(Tile->WmoPaths[1].ToLower()));
    TestTrue(TEXT("An unreadable root with a cached count still defers the valid local roof"),
        ScanDefersRoof() && Manager->SkyWmoStartsToRetry.Contains(Tile->WmoPaths[2].ToLower()));
    TestTrue(TEXT("A repeatedly unreadable root yields the next start to the Goldshire roof"),
        Manager->UpdateObjectStreaming() && Tile->SpawnedWmos.Contains(403) &&
        Manager->PendingWmoLoads.Num() == 1 && Sample.Evaluate(*Manager, Eye) == E::Wmo);
    TestTrue(TEXT("The failed root also yields to the next admissible farm placement"),
        Manager->UpdateObjectStreaming() && Tile->SpawnedWmos.Contains(404) && Manager->PendingWmoLoads.Num() == 2);
    for (const auto& Entry : Tile->SpawnedWmos)
        TestTrue(TEXT("Streamed buildings attach to their owning terrain tile"),
            IsValid(Entry.Value) && Entry.Value->GetAttachParentActor() == Tile);
    Manager->NextObjectScan = 0.;
    TestTrue(TEXT("An exhausted round clears the failed-start retry set"),
        !Manager->UpdateObjectStreaming() && Manager->SkyWmoStartsToRetry.IsEmpty());
    Manager->NextObjectScan = 0.;
    TestTrue(TEXT("The failed root can be attempted again after the other placements"),
        Manager->UpdateObjectStreaming() && Manager->SkyWmoStartsToRetry.Contains(Tile->WmoPaths[2].ToLower()));
    Manager->SuspendStreaming();
    return true;
}
#endif
#endif
