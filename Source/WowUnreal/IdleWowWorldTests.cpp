#include "Misc/AutomationTest.h"
#include "Engine/World.h"
#include "Engine/Engine.h"
#include "WowGameplayController.h"
#include "WowConnectionManager.h"
#include "Net/WowWorldSocket.h"
#include "WowOpcodes.h"
#include "WowEntityManager.h"
#include "WowUpdateFields.h"
#include "WowWorldManager.h"
#include "Formats/Dbc/DbcStore.h"
#include "Components/SceneComponent.h"
#include "Components/BoxComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Coord/WowCoordinate.h"
#include "TimerManager.h"
#include "WowWmoRenderer.h"
#include "WowPlayerCharacter.h"
#include "WowPlayerMovementComponent.h"
#include "WowTerrainTile.h"
#include "Formats/AdtTypes.h"
#include "Formats/WmoParser.h"
#include "Formats/WdtParser.h"
#include "WowTerrainMaterial.h"
#include "WowWaterMaterial.h"
#include "WowWorldCollision.h"
#include "Materials/Material.h"
#include "UObject/GarbageCollection.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowMaterialLifetime,"WowUnreal.World.MaterialCacheLifetime",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FIdleWowMaterialLifetime::RunTest(const FString&)
{
    TWeakObjectPtr<UMaterial> Terrain=FWowTerrainMaterial::GetBaseMaterial(),Object=FWowTerrainMaterial::GetSimpleObjectMaterial(),Water=FWowWaterMaterial::GetWaterMaterial(),Lava=FWowWaterMaterial::GetLavaMaterial(),Slime=FWowWaterMaterial::GetSlimeMaterial();
    if(!TestTrue(TEXT("All runtime base materials are available"),Terrain.IsValid() && Object.IsValid() && Water.IsValid() && Lava.IsValid() && Slime.IsValid())) return false;
    // A dungeon transfer can remove every terrain/doodad reference before the
    // next map uses these caches. Raw static pointers do not participate in GC.
    CollectGarbage(RF_NoFlags);
    TestTrue(TEXT("Cached terrain material survives a map without terrain"),Terrain.IsValid()); TestTrue(TEXT("Cached object material survives a map without doodads"),Object.IsValid());
    TestTrue(TEXT("Cached water material survives collection"),Water.IsValid()); TestTrue(TEXT("Cached lava material survives collection"),Lava.IsValid()); TestTrue(TEXT("Cached slime material survives collection"),Slime.IsValid());
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowGlobalWmo,"WowUnreal.World.GlobalWmoMaps",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FIdleWowGlobalWmo::RunTest(const FString&)
{
    FString Path; if(!FParse::Value(FCommandLine::Get(),TEXT("wowdata="),Path)) return false; FMpqManager Mpq; if(!Mpq.Initialize(Path)) return false;
    TArray<uint8> Bytes; if(!Mpq.ReadFile(TEXT("World\\Maps\\StormwindJail\\StormwindJail.wdt"),Bytes)) return false;
    const auto Stockade=FWdtParser::Parse(Bytes);
    TestTrue(TEXT("Original global MODF retains names, zero-origin placement and doodad set"),Stockade.bIsValid && (Stockade.Flags&1) && Stockade.bHasGlobalWmoPlacement && Stockade.GlobalWmoPlacement.Position.IsZero() && Stockade.GlobalWmoPlacement.DoodadSet==0 && Stockade.GlobalWmoPath.EndsWith(TEXT("StormwindJail.wmo")));
    for(int32 N=0;N<Bytes.Num();++N) {const auto Cut=FWdtParser::Parse(TArray<uint8>(Bytes.GetData(),N)); if(Cut.bIsValid) {AddError(TEXT("Truncated global WDT published a usable placement")); break;}}
    auto Extra=Bytes; Extra.Add(0); TestFalse(TEXT("Incomplete trailing chunks cannot publish a WDT"),FWdtParser::Parse(Extra).bIsValid);
    TestTrue(TEXT("Global MODF zero origin matches the server's centered map coordinates"),FWowCoordinate::AdtToUE(FWowCoordinate::MAP_ORIGIN,0,FWowCoordinate::MAP_ORIGIN).Equals(FWowCoordinate::WowToUE(0,0,0)) && FWowCoordinate::WdtWmoToAdt(FVector::ZeroVector)==FVector(FWowCoordinate::MAP_ORIGIN,0,FWowCoordinate::MAP_ORIGIN));
    if(!Mpq.ReadFile(TEXT("World\\Maps\\DeadminesInstance\\DeadminesInstance.wdt"),Bytes)) return false; const auto Terrain=FWdtParser::Parse(Bytes); TestTrue(TEXT("Terrain dungeons keep their existing tile path"),Terrain.bIsValid && !(Terrain.Flags&1) && Terrain.GlobalWmoPath.IsEmpty());
    auto& D=FDbcStore::Get(); if(!D.IsLoaded()) D.LoadAll(Mpq);
    UWorld* World=UWorld::CreateWorld(EWorldType::Game,false); if(!World) return false; GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    auto* Manager=World->SpawnActor<AWowWorldManager>(); if(!Manager) {World->DestroyWorld(false); GEngine->DestroyWorldContext(World); return false;}
    Manager->SelectMap(34); Manager->MpqManager=MakeUnique<FMpqManager>(); Manager->MpqManager->Initialize(Path); Manager->AssetCache=MakeUnique<FWowAssetCache>(); Manager->WdtData=MakeUnique<FWdtData>(Stockade);
    TestFalse(TEXT("A global map is not ready before its model exists"),Manager->IsInitialLoadComplete());
    TestTrue(TEXT("Global map schedules model groups without inventing ADT tiles"),Manager->LoadGlobalWmo(FWowCoordinate::WowToUE(48,0,-16)) && Manager->LoadedTiles.IsEmpty() && Manager->InitialTilesQueued==0 && Manager->PendingWmoLoads.Num()==1);
    auto* Building=Manager->GlobalWmo.Get(); TestTrue(TEXT("The collision loading gate remains closed while model groups are pending"),Building && !Manager->IsInitialLoadComplete() && Manager->GetPendingWmoGroupCount()>0);
    TestTrue(TEXT("Repeated load requests reuse the model and bounded group job"),Manager->LoadGlobalWmo(FVector::ZeroVector) && Manager->GlobalWmo==Building && Manager->PendingWmoLoads.Num()==1);
    TestTrue(TEXT("Map transfer destroys the previous global building and pending work"),Manager->SelectMap(0) && !Manager->GlobalWmo && Manager->PendingWmoLoads.IsEmpty() && Building->IsActorBeingDestroyed());
    Manager->Destroy(); World->DestroyWorld(false); GEngine->DestroyWorldContext(World); return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowWmoPlacement, "WowUnreal.World.WmoPlacement",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FIdleWowWmoPlacement::RunTest(const FString&)
{
    UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Test world"), World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);

    FMpqManager Mpq;
    FWmoRootData Root;
    Root.bIsValid = true;
    Root.NumGroups = 1;

    const auto CheckVertex = [&](const TCHAR* Name, const FVector& Position, const FVector& Rotation,
        const FVector& ModelVertex, const FVector& ExpectedWorldVertex)
    {
        FAdtWmoPlacement Placement;
        Placement.Position = Position;
        Placement.Rotation = Rotation;
        Placement.Scale = 0;
        AActor* Wmo = FWowWmoRenderer::SpawnWmo(World, Name, Placement, &Mpq, nullptr, nullptr, &Root, 0, 0);
        if (!TestNotNull(Name, Wmo)) return;
        const FVector Vertex = Wmo->GetActorTransform().TransformPosition(FWowCoordinate::ModelToUE(ModelVertex));
        TestTrue(Name, FWowCoordinate::UEToWow(Vertex).Equals(ExpectedWorldVertex, 0.02));
    };

    // Original MODF #163164 and LargeTunnel group 15 floor vertex, transformed by CMap::CreateMapObjDef.
    CheckVertex(TEXT("LargeTunnel pitch and roll put its floor at the original position"),
        FVector(19559.88671875, 311.99761963, 23098.220703125), FVector(0.5, 218, 0.5),
        FVector(-3.32722235, 520.63458252, -73.02845764), FVector(-6355.5622, -2084.8848, 243.5469));
    // Original MODF #170633 and Az_Deadmines_B group 41 with yaw only.
    CheckVertex(TEXT("Deadmines retains its original yaw and floor position"),
        FVector(17718.26171875, 29.84957504, 17223.072265625), FVector(0, -91, 0),
        FVector(143.39985657, 124.60004425, 19.82274818), FVector(-278.4846, -506.0431, 49.6723));

    World->DestroyWorld(false);
    GEngine->DestroyWorldContext(World);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowLargeWmo,"WowUnreal.World.LargeWmoStreaming",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FIdleWowLargeWmo::RunTest(const FString&)
{
    FString Path; if(!FParse::Value(FCommandLine::Get(),TEXT("wowdata="),Path)) return false; FMpqManager Mpq; if(!Mpq.Initialize(Path)) return false;
    TArray<uint8> Bytes; if(!TestTrue(TEXT("Original Stormwind root is available from MPQ"),Mpq.ReadFile(TEXT("World\\WMO\\Azeroth\\Buildings\\Stormwind\\Stormwind.wmo"),Bytes))) return false;
    const auto City=FWmoParser::ParseRoot(Bytes); TestTrue(TEXT("The city is larger than the old 100-group skip and retains every MOGI bounding box"),City.bIsValid && City.NumGroups==286 && City.GroupBounds.Num()==286);
    const FVector Position=City.GroupBounds.IsEmpty()?FVector::ZeroVector:City.GroupBounds.Last().GetCenter(); const auto Order=FWowWmoRenderer::GroupLoadOrder(City,Position); TSet<int32> Unique(Order);
    TestTrue(TEXT("Every city room is scheduled once, with a containing room first"),Order.Num()==286 && Unique.Num()==286 && City.GroupBounds[Order[0]].ComputeSquaredDistanceToPoint(Position)==0);
    UWorld* World=UWorld::CreateWorld(EWorldType::Game,false); if(!World) return false; GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    auto* Manager=World->SpawnActor<AWowWorldManager>(); if(!Manager) {World->DestroyWorld(false); GEngine->DestroyWorldContext(World); return false;}
    Manager->InitialTilesQueued=Manager->InitialTilesLoaded=1; TestFalse(TEXT("Terrain alone cannot reveal the player before building collision was scanned"),Manager->IsInitialLoadComplete());
    Manager->InitialObjectTiles=1; FPendingWmoLoad Job; Job.Order={0,1}; auto* PendingActor=World->SpawnActor<AActor>(); Job.Actor=PendingActor; Manager->PendingWmoLoads.Add(MoveTemp(Job));
    TestFalse(TEXT("A city job holds the login loading gate until collision is ready"),Manager->IsInitialLoadComplete());
    PendingActor->Destroy(); Manager->UpdatePendingWmoLoads(); TestTrue(TEXT("Destroyed jobs are cancelled without loading or retaining stale geometry"),Manager->PendingWmoLoads.IsEmpty() && Manager->IsInitialLoadComplete());
    Manager->Destroy(); World->DestroyWorld(false); GEngine->DestroyWorldContext(World); return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowRapidWmoReplacement, "WowUnreal.World.RapidWmoReplacement",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FIdleWowRapidWmoReplacement::RunTest(const FString&)
{
    FString Path;
    if (!FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Path)) return false;
    auto* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Test world"), World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    auto* Manager = World->SpawnActor<AWowWorldManager>();
    Manager->MpqManager = MakeUnique<FMpqManager>();
    Manager->AssetCache = MakeUnique<FWowAssetCache>();
    const auto Cleanup = [World, Manager]()
    {
        for (auto& Job : Manager->PendingWmoLoads) for (auto& Read : Job.GroupReads) Read.Wait();
        for (auto& Read : Manager->RetiredWmoReads) if (Read.IsValid()) Read.Wait();
        World->DestroyWorld(false);
        GEngine->DestroyWorldContext(World);
    };
    if (!TestTrue(TEXT("Original archives initialized"), Manager->MpqManager->Initialize(Path)))
    {
        Cleanup();
        return false;
    }

    const FString Forge = TEXT("World\\Wmo\\Azeroth\\Buildings\\GoldshireBlacksmith\\GoldshireBlacksmith.wmo");
    const FString Farm = TEXT("World\\Wmo\\Azeroth\\Buildings\\Human_Farm\\Farm.wmo");
    auto* Initial = World->SpawnActor<AActor>();
    auto* Partial = Manager->StreamGameObjectWmo(Forge, FTransform::Identity, Initial, FName(TEXT("Forge")),
        [this](AActor&) { AddError(TEXT("Superseded forge activated")); return false; });
    if (!TestTrue(TEXT("The original forge starts a multigroup replacement"), Partial && Manager->GetPendingWmoGroupCount() == 2))
    {
        Cleanup();
        return false;
    }
    struct FReplacementRun
    {
        AActor* Final = nullptr;
        int32 Activations = 0;
    };
    const auto Run = MakeShared<FReplacementRun>();
    const FTransform LatestPose(FVector(1200, 0, 0));
    const double Deadline = FPlatformTime::Seconds() + 10.;
    ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Manager, Initial, Partial, Farm, LatestPose, Run, Deadline, Cleanup]()
    {
        Manager->StartPendingWmoReads();
        Manager->UpdatePendingWmoLoads();
        if (!Run->Final && Manager->GetPendingWmoGroupCount() == 1)
        {
            const TInlineComponentArray<UStaticMeshComponent*> Loaded(Partial);
            TestEqual(TEXT("One old group reached rendering before the update"), Loaded.Num(), 1);
            TestTrue(TEXT("Partial geometry is hidden with collision disabled"),
                Partial->IsHidden() && !Partial->GetActorEnableCollision() && Initial->GetActorEnableCollision());
            Manager->CancelGameObjectWmoReplacement(Initial);
            auto* Obsolete = Manager->StreamGameObjectWmo(Farm, FTransform::Identity, Initial, FName(TEXT("Obsolete")),
                [this](AActor&) { AddError(TEXT("Superseded farm activated")); return false; });
            const auto Activate = [Initial, WeakRun = TWeakPtr<FReplacementRun>(Run)](AActor& Actor)
            {
                if (auto State = WeakRun.Pin()) ++State->Activations;
                Initial->Destroy();
                Actor.SetActorHiddenInGame(false);
                Actor.SetActorEnableCollision(true);
                FWowWmoRenderer::SetGameObjectCollision(Actor, true, true);
                return true;
            };
            const auto* Final = Run->Final = Manager->StreamGameObjectWmo(Farm, FTransform::Identity, Initial, FName(TEXT("Farm")), Activate);
            TestTrue(TEXT("Rapid changes retire both stale replacements"),
                Obsolete && Obsolete->IsActorBeingDestroyed() && Partial->IsActorBeingDestroyed());
            TestTrue(TEXT("A position update reuses the pending final display"),
                Final && Manager->StreamGameObjectWmo(Farm, LatestPose, Initial, FName(TEXT("Farm")), Activate) == Final);
        }
        if (!Run->Activations && FPlatformTime::Seconds() < Deadline) return false;
        const auto* Final = Run->Final;
        TestTrue(TEXT("Only the complete most recent display activates"),
            Run->Activations == 1 && IsValid(Final) && Initial->IsActorBeingDestroyed() &&
            !Final->IsHidden() && Final->GetActorEnableCollision() && Final->GetActorTransform().Equals(LatestPose));
        if (IsValid(Final))
        {
            const TInlineComponentArray<UStaticMeshComponent*> Loaded(Final);
            TestEqual(TEXT("Both latest WMO groups reached rendering"), Loaded.Num(), 2);
            TestTrue(TEXT("Latest WMO collision is usable on activation"), FWowWorldCollision::IsReady(Final));
        }
        Cleanup();
        return true;
    }));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowWmoReadAhead, "WowUnreal.World.WmoReadAhead",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FIdleWowWmoReadAhead::RunTest(const FString&)
{
    UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Test world"), World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    auto* Manager = World->SpawnActor<AWowWorldManager>();
    Manager->LoadStreamingAt(FVector::ZeroVector);
    Manager->InitialTilesQueued = Manager->InitialTilesLoaded = Manager->InitialObjectTiles = 1;

    const auto AddBuilding = [World, Manager](double X)
    {
        auto* Actor = World->SpawnActor<AActor>();
        auto* Root = NewObject<USceneComponent>(Actor);
        Actor->SetRootComponent(Root);
        Root->RegisterComponent();
        Actor->SetActorLocation(FVector(X, 0, 0));

        auto& Job = Manager->PendingWmoLoads.AddDefaulted_GetRef();
        Job.Actor = Actor;
        Job.Order = {2, 0, 1, 3};
        Job.Root = MakeShared<FWmoRootData, ESPMode::ThreadSafe>();
        Job.Root->BoundingBox = FBox(FVector(-1), FVector(1));
        return Actor;
    };

    auto* Far = AddBuilding(1000);
    auto* Near = AddBuilding(10);
    TPromise<FWowPreparedTile> Terrain;
    Manager->PendingLoads.AddDefaulted_GetRef().Future = Terrain.GetFuture();
    Manager->StartPendingWmoReads();
    TestEqual(TEXT("A distant building gets its first read before the near building reads ahead"),
        Manager->PendingWmoLoads[0].GroupReads.Num(), 1);
    TestEqual(TEXT("A pending terrain read occupies a shared slot"),
        Manager->PendingWmoLoads[1].GroupReads.Num(), 1);
    Terrain.SetValue(FWowPreparedTile{});
    Manager->PendingLoads.Reset();
    Manager->StartPendingWmoReads();
    TestEqual(TEXT("The closest building can use a spare slot to read ahead"),
        Manager->PendingWmoLoads[1].GroupReads.Num(), 2);
    TestEqual(TEXT("Read-ahead leaves a slot for incoming terrain or buildings"), Manager->GetPreparedTileCount(), 3);

    Far->Destroy();
    Near->Destroy();
    Manager->UpdatePendingWmoLoads();
    TestTrue(TEXT("Destroyed buildings retire every queued result without applying it"),
        Manager->PendingWmoLoads.IsEmpty() && Manager->RetiredWmoReads.Num() == 3);
    for (auto& Read : Manager->RetiredWmoReads) Read.Wait();
    Manager->StartPendingWmoReads();

    auto* Partial = AddBuilding(10);
    using FGroupResult = TSharedPtr<FWowPreparedWmoGroup>;
    TPromise<FGroupResult> First, Second, Third;
    auto& Pending = Manager->PendingWmoLoads[0];
    Pending.GroupReads.Add(First.GetFuture());
    Pending.GroupReads.Add(Second.GetFuture());
    Pending.GroupReads.Add(Third.GetFuture());
    Second.SetValue(FGroupResult{});
    TestFalse(TEXT("A later ready result cannot pass the next group in GroupLoadOrder"), Manager->UpdatePendingWmoLoads());
    TestFalse(TEXT("Prepared groups do not release the world-entry gate"), Manager->IsInitialLoadComplete());
    First.SetValue(FGroupResult{});
    TestTrue(TEXT("The stream consumes one group at a time in order"), Manager->UpdatePendingWmoLoads() && Pending.Next == 1);
    TestTrue(TEXT("The next result already prepared can commit immediately"), Manager->UpdatePendingWmoLoads() && Pending.Next == 2);
    Partial->Destroy();
    Manager->UpdatePendingWmoLoads();
    Manager->StartPendingWmoReads();
    TestEqual(TEXT("A retired worker still counts against the shared cap"), Manager->GetPreparedTileCount(), 1);
    Third.SetValue(FGroupResult{});
    Manager->StartPendingWmoReads();
    TestEqual(TEXT("Completed retired workers release their slots"), Manager->GetPreparedTileCount(), 0);

    Manager->Destroy();
    World->DestroyWorld(false);
    GEngine->DestroyWorldContext(World);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowGroundArrivalBridge, "WowUnreal.Collision.GroundArrivalBridge",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FIdleWowGroundArrivalBridge::RunTest(const FString&)
{
    auto* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Test world"), World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    auto* Manager = World->SpawnActor<AWowWorldManager>();
    auto* Tile = World->SpawnActor<AWowTerrainTile>();
    auto* Player = World->SpawnActor<AWowPlayerCharacter>();
    World->SpawnActor<APlayerController>()->Possess(Player);
    auto* Movement = CastChecked<UWowPlayerMovementComponent>(Player->GetCharacterMovement());
    const FVector Feet(0, 0, 200);
    const FVector Center = Feet + FVector::UpVector * Player->GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
    Manager->bStreamingEnabled = true;
    Manager->LoadedTiles.Add(Manager->TileKey(32, 32), Tile);
    const auto AddSurface = [](AActor* Actor, double Height)
    {
        auto* Surface = NewObject<UBoxComponent>(Actor);
        Actor->SetRootComponent(Surface);
        Surface->InitBoxExtent(FVector(500, 500, 10));
        Surface->SetCollisionObjectType(ECC_WorldStatic);
        Surface->SetCollisionResponseToAllChannels(ECR_Block);
        Surface->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
        Surface->RegisterComponent();
        Actor->SetActorLocation(FVector(0, 0, Height - 10));
        return Surface;
    };
    AddSurface(Tile, 0);
    const auto PlacedBounds = [](double East)
    {
        return FBox(FVector(FWowCoordinate::ADT_CENTER_X + East - 5, 1.8, FWowCoordinate::ADT_CENTER_Z - 5),
            FVector(FWowCoordinate::ADT_CENTER_X + East + 5, 2.2, FWowCoordinate::ADT_CENTER_Z + 5));
    };
    auto& Distant = Tile->WmoPlacements.AddDefaulted_GetRef();
    Distant.UniqueId = 1;
    Distant.BoundingBox = PlacedBounds(100);
    TestFalse(TEXT("Unrelated object loading in the same tile cannot hold the pawn"),
        Manager->IsGroundSupportStreamingAt(Feet, Movement->MaxStepHeight));
    auto& Near = Tile->WmoPlacements.AddDefaulted_GetRef();
    Near.UniqueId = 2;
    Near.BoundingBox = PlacedBounds(0);

    const auto PlacePlayer = [&](EMovementMode Mode = MOVE_Walking)
    {
        Player->SetBase(nullptr);
        Player->SetActorLocation(Center, false, nullptr, ETeleportType::TeleportPhysics);
        Movement->StopMovementImmediately();
        Movement->SetMovementMode(Mode);
        Movement->CheckTeleportEnclosure({}, true);
    };
    PlacePlayer();
    Movement->PerformMovement(.2f);
    TestTrue(TEXT("Terrain exists below the player while the arriving pawn waits at deck height"),
        !Manager->NeedsTerrainAt(Feet) && Movement->ArrivalDeadline > 0 &&
        Player->GetActorLocation().Equals(Center, 1.));
    Movement->ArrivalDeadline = FPlatformTime::Seconds() - 1.;
    Movement->PerformMovement(.2f);
    TestEqual(TEXT("A missing deck cannot hold movement past the deadline"), Movement->ArrivalDeadline, 0.0);

    PlacePlayer(MOVE_Flying);
    Movement->PerformMovement(.05f);
    TestTrue(TEXT("Stationary flight keeps the destination armed for fly-off"),
        Movement->IsFlying() && Movement->ArrivalDeadline > 0. && Player->GetActorLocation().Equals(Center, 1.));
    Movement->SetMovementMode(MOVE_Falling);
    Movement->PerformMovement(.3f);
    TestTrue(TEXT("Fly-off at the arrival point waits at the server height"),
        Movement->IsWaitingForTeleportGround() && Player->GetActorLocation().Equals(Center, 1.) && Movement->Velocity.IsNearlyZero());

    auto* Bridge = World->SpawnActor<AActor>();
    auto* Deck = AddSurface(Bridge, Feet.Z);
    Tile->SpawnedWmos.Add(2, Bridge);
    Movement->PerformMovement(.05f);
    TestTrue(TEXT("Deck collision releases the hold and becomes the pawn's floor"),
        Movement->ArrivalDeadline == 0.0 && Movement->CurrentFloor.IsWalkableFloor() &&
        Movement->CurrentFloor.HitResult.GetComponent() == Deck && FMath::Abs(Player->GetActorLocation().Z - Center.Z) < 5.);
    Tile->SpawnedWmos.Remove(2);
    Bridge->Destroy();
    PlacePlayer(MOVE_Flying);
    Player->SetActorLocation(Center + FVector(100, 0, 0), false, nullptr, ETeleportType::TeleportPhysics);
    Movement->PerformMovement(.05f);
    TestTrue(TEXT("Flying away abandons the arrival barrier"),
        Movement->IsFlying() && Movement->ArrivalDeadline == 0.0);
    World->DestroyWorld(false);
    GEngine->DestroyWorldContext(World);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowServerMapSelection,"WowUnreal.World.ServerMapSelection",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FIdleWowServerMapSelection::RunTest(const FString&)
{
    FString Path; if(!FParse::Value(FCommandLine::Get(),TEXT("wowdata="),Path)) return false;
    FMpqManager Mpq; if(!Mpq.Initialize(Path)) return false; auto& D=FDbcStore::Get(); if(!D.IsLoaded()) D.LoadAll(Mpq);
    UWorld* World=UWorld::CreateWorld(EWorldType::Game,false); if(!World) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    auto* Manager=World->SpawnActor<AWowWorldManager>(); if(!Manager) {World->DestroyWorld(false); GEngine->DestroyWorldContext(World); return false;}
    TestTrue(TEXT("A Kalimdor login selects the server's map instead of the default Azeroth terrain"),Manager->SelectMap(1) && Manager->GetMapName()==TEXT("Kalimdor"));
    Manager->bStreamingEnabled=true;
    TestTrue(TEXT("An identical map keeps its existing stream"),Manager->SelectMap(1) && Manager->bStreamingEnabled);
    auto* Tile=World->SpawnActor<AWowTerrainTile>(); auto* Building=World->SpawnActor<AActor>();
    if(!Tile || !Building) {World->DestroyWorld(false); GEngine->DestroyWorldContext(World); return false;}
    Tile->SpawnedWmos.Add(123,Building); Manager->LoadedTiles.Add(Manager->TileKey(30,30),Tile);
    TestTrue(TEXT("Another continent resets streaming before new tiles are queued"),Manager->SelectMap(0) && Manager->GetMapName()==TEXT("Azeroth") && !Manager->bStreamingEnabled && Manager->GetInitialTilesQueued()==0);
    TestTrue(TEXT("Switching maps destroys the old tile's separately spawned WMO actors"),Building->IsActorBeingDestroyed() && Tile->IsActorBeingDestroyed() && Manager->LoadedTiles.IsEmpty());
    TestTrue(TEXT("Unknown map IDs cannot replace the current terrain"),!Manager->SelectMap(MAX_uint32) && Manager->GetMapName()==TEXT("Azeroth"));
    Manager->Destroy(); World->DestroyWorld(false); GEngine->DestroyWorldContext(World); return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowWorldPickTest, "WowUnreal.World.MouseSelectionRespectsOcclusion",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FIdleWowWorldPickTest::RunTest(const FString& Parameters)
{
    UWorld* World=UWorld::CreateWorld(EWorldType::Game,false);
    if (!TestNotNull(TEXT("Test world"),World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    auto* Controller=World->SpawnActor<AWowGameplayController>();
    auto Box=[World](float X,ECollisionChannel Channel)
    {
        AActor* Actor=World->SpawnActor<AActor>();
        auto* Shape=NewObject<UBoxComponent>(Actor);
        Actor->SetRootComponent(Shape);
        Shape->SetWorldLocation(FVector(X,0,0));
        Shape->SetBoxExtent(FVector(50));
        Shape->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
        Shape->SetCollisionObjectType(Channel);
        Shape->SetCollisionResponseToAllChannels(Channel==ECC_Pawn?ECR_Ignore:ECR_Block);
        Shape->SetCollisionResponseToChannel(ECC_Visibility,ECR_Block);
        Shape->RegisterComponent();
        return Actor;
    };
    constexpr uint64 Guid=0xF130000003000001ULL;
    Controller->SpawnedEntityActors.Add(Guid,Box(300,ECC_Pawn));
    Box(600,ECC_WorldStatic);
    TestEqual(TEXT("Unit in front of terrain can be selected even though it ignores pawn movement"),
        Controller->TraceWorldUnit(FVector::ZeroVector,FVector(900,0,0)),Guid);
    TestEqual(TEXT("Click alongside the model finds no unit"),
        Controller->TraceWorldUnit(FVector(0,100,0),FVector(900,100,0)),uint64(0));
    FWowUnitEntity Unit;
    Unit.Guid=Guid; Unit.Scale=1.5f;
    Controller->ApplyUnitScale(Controller->SpawnedEntityActors.FindRef(Guid),Unit);
    auto* HitBox=Controller->SpawnedEntityActors.FindRef(Guid)->FindComponentByClass<UBoxComponent>();
    TestTrue(TEXT("Server growth multiplies the existing selection geometry"), HitBox->GetScaledBoxExtent().Equals(FVector(75)));
    Unit.Scale=1; Controller->ApplyUnitScale(Controller->SpawnedEntityActors.FindRef(Guid),Unit);
    TestTrue(TEXT("Restoring scale uses the same original geometry"),HitBox->GetScaledBoxExtent().Equals(FVector(50)));
    Box(150,ECC_WorldStatic);
    TestEqual(TEXT("A wall in front of the same unit blocks selection"),
        Controller->TraceWorldUnit(FVector::ZeroVector,FVector(900,0,0)),uint64(0));
    World->DestroyWorld(false);
    GEngine->DestroyWorldContext(World);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowMouseTargetPolicyTest, "WowUnreal.World.MouseClickRetainsTarget",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FIdleWowMouseTargetPolicyTest::RunTest(const FString&)
{
    UWorld* World=UWorld::CreateWorld(EWorldType::Game,false);
    if(!TestNotNull(TEXT("Test world"),World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    auto* Controller=World->SpawnActor<AWowGameplayController>();
    Controller->ConnectionManager=NewObject<UWowConnectionManager>(Controller);
    auto& Entities=Controller->ConnectionManager->PacketHandler.EntityManager;
    constexpr uint64 First=0xF130000001000001ULL,Second=0xF130000001000002ULL;
    for(const uint64 Guid:{First,Second})
    {
        auto& Unit=Entities.PromoteToTyped(Guid,WowTypeMask::OBJECT|WowTypeMask::UNIT);
        Unit.SetField(UnitField::HEALTH,50);Unit.SetField(UnitField::MAXHEALTH,50);
    }
    const FVector2D Origin(100,100);
    Controller->GameplayProbePointer=Origin;
    Controller->SetTarget(First);
    Controller->bIsAutoAttacking=true;Controller->AutoAttackTargetGuid=First;

    Controller->OnRightClick();
    TestEqual(TEXT("Right press does not discard the selected unit"),Controller->TargetGuid,First);
    Controller->OnRightClickReleased();
    TestTrue(TEXT("Empty right click preserves selection and auto attack"),Controller->TargetGuid==First && Controller->bIsAutoAttacking);

    Controller->OnLeftClick();
    TestEqual(TEXT("Left press defers selection until a click is known"),Controller->TargetGuid,First);
    Controller->UpdateWorldMousePress(Controller->LeftWorldPress,Origin+FVector2D(20,0));
    Controller->OnLeftClickReleased();
    TestTrue(TEXT("A drag returning to its starting pixel cannot clear the target"),Controller->TargetGuid==First && Controller->bIsAutoAttacking);

    Controller->OnRightClick();Controller->RightWorldPress.Guid=Second;
    Controller->SetControlRotation(FRotator(0,10,0));
    Controller->OnRightClickReleased();
    TestEqual(TEXT("Camera rotation with a captured stationary pointer cannot retarget"),Controller->TargetGuid,First);

    Controller->OnLeftClick();Controller->OnRightClick();
    Controller->OnRightClickReleased();Controller->OnLeftClickReleased();
    TestEqual(TEXT("Two-button movement does not also clear selection"),Controller->TargetGuid,First);

    Controller->ApplyWorldClick(0,false,false);
    TestTrue(TEXT("Sticky targeting retains the target and combat on empty left click"),Controller->TargetGuid==First && Controller->bIsAutoAttacking);
    Controller->OnLeftClick();Controller->OnLeftClickReleased();
    TestTrue(TEXT("Ordinary empty left click clears only on release and stops combat"),Controller->TargetGuid==0 && !Controller->bIsAutoAttacking);
    TestEqual(TEXT("Network selection follows an intentional clear"),uint64(Controller->ConnectionManager->GetTargetGuid()),uint64(0));

    Controller->SetTarget(First);
    Controller->OnLeftClick();Controller->LeftWorldPress.Guid=Second;
    TestEqual(TEXT("A pressed unit does not replace the current target prematurely"),Controller->TargetGuid,First);
    Controller->OnLeftClickReleased();
    TestTrue(TEXT("Completed unit click selects the pressed unit in both views"),Controller->TargetGuid==Second && uint64(Controller->ConnectionManager->GetTargetGuid())==Second);
    Controller->OnLeftClick();Controller->LeftWorldPress.Guid=First;Entities.Remove(First);
    Controller->OnLeftClickReleased();
    TestEqual(TEXT("Despawn during a press cannot select a stale GUID or clear another target"),Controller->TargetGuid,Second);
    Controller->Destroy();World->DestroyWorld(false);GEngine->DestroyWorldContext(World);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowCorpseLootInteractionTest, "WowUnreal.World.ExhaustedCorpseDoesNotRequestLoot",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FIdleWowCorpseLootInteractionTest::RunTest(const FString&)
{
    UWorld* World=UWorld::CreateWorld(EWorldType::Game,false);
    if(!TestNotNull(TEXT("Test world"),World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    auto* Controller=World->SpawnActor<AWowGameplayController>();
    Controller->ConnectionManager=NewObject<UWowConnectionManager>(Controller);
    Controller->BindEntityEvents();
    auto& Connection=*Controller->ConnectionManager;
    // No Connect(), socket handle or worker thread: inspect the ordinary
    // outgoing packet queue without opening any network connection.
    Connection.State=EWowSessionState::WorldInGame;
    Connection.WorldSocket=MakeShared<FWowWorldSocket,ESPMode::ThreadSafe>();
    auto& Socket=*Connection.WorldSocket;
    auto& Handler=Connection.PacketHandler;
    constexpr uint64 Guid=0xF130000045000123ULL;
    auto& Corpse=Handler.EntityManager.PromoteToTyped(Guid,WowTypeMask::OBJECT|WowTypeMask::UNIT);
    Corpse.SetField(UnitField::HEALTH,0); Corpse.SetField(UnitField::MAXHEALTH,50);
    const auto ExpectPacket=[&](const TCHAR* Label,uint32 ExpectedOpcode,uint64 ExpectedTarget)
    {
        FWowWorldSocket::FQueuedPacket Queued;
        if(!TestTrue(Label,Socket.SendQueue.Dequeue(Queued) && Queued.Frame.Num()==14)) return;
        const TArray<uint8>& Packet=Queued.Frame;
        uint32 Opcode=0; uint64 Target=0;
        FMemory::Memcpy(&Opcode,Packet.GetData()+2,4); FMemory::Memcpy(&Target,Packet.GetData()+6,8);
        TestEqual(TEXT("Request uses the expected opcode"),Opcode,ExpectedOpcode);
        TestEqual(TEXT("Request contains the expected target GUID"),Target,ExpectedTarget);
        TestTrue(TEXT("The action sends only one request"),Socket.SendQueue.IsEmpty());
    };
    Controller->SetTarget(Guid);
    ExpectPacket(TEXT("Selecting the corpse sends CMSG_SET_SELECTION"),WowOpcode::CMSG_SET_SELECTION,Guid);
    for(const bool HasDeathMarker:{false,true})
    {
        if(HasDeathMarker) Controller->DeadEntityGuids.Add(Guid); else Controller->DeadEntityGuids.Remove(Guid);
        Corpse.SetField(UnitField::DYNAMIC_FLAGS,WowDynFlags::LOOTABLE);
        Controller->InteractWithTarget();
        ExpectPacket(TEXT("A lootable corpse still sends CMSG_LOOT"),WowOpcode::CMSG_LOOT,Guid);
        TestEqual(TEXT("A valid request is tracked until the server responds"),Handler.PendingLootGuid,Guid);

        // Eligibility does not bypass authoritative ownership/permission errors.
        TArray<uint8> Denied; Denied.SetNumZeroed(10); FMemory::Memcpy(Denied.GetData(),&Guid,8);
        const uint32 ErrorRevision=Handler.LootErrorRevision;
        Handler.HandlePacket(WowOpcode::SMSG_LOOT_RESPONSE,Denied);
        TestTrue(TEXT("A genuine permission denial remains visible to the UI"),
            Handler.LootErrorRevision==ErrorRevision+1 && Handler.LastLootErrorGuid==Guid && Handler.LastLootError==0 && Handler.PendingLootGuid==0);

        // The server clears LOOTABLE once the same corpse has been exhausted.
        Corpse.SetField(UnitField::DYNAMIC_FLAGS,0);
        Controller->InteractWithTarget(); Controller->InteractWithTarget();
        TestTrue(TEXT("Repeated clicks on an exhausted corpse send no loot or other command"),Socket.SendQueue.IsEmpty());
        TestTrue(TEXT("Empty corpse clicks preserve selection without creating another pending request/error"),
            Controller->TargetGuid==Guid && Handler.PendingLootGuid==0 && Handler.LootErrorRevision==ErrorRevision+1 && !Controller->bIsAutoAttacking);
    }
    Corpse.SetField(UnitField::HEALTH,50); Corpse.SetField(UnitField::NPC_FLAGS,WowNpcFlags::GOSSIP);
    Controller->InteractWithTarget();
    ExpectPacket(TEXT("A resurrected unit uses its live interaction despite a stale death marker"),WowOpcode::CMSG_GOSSIP_HELLO,Guid);

    Corpse.SetField(UnitField::HEALTH,0);
    Corpse.SetField(UnitField::DYNAMIC_FLAGS,WowDynFlags::LOOTABLE);
    Controller->GameplayProbePointer=FVector2D(100,100);
    Controller->OnRightClick();
    TestTrue(TEXT("The right-button press begins in the world"),Controller->RightWorldPress.Active);
    // Supply the picked unit because the fixture has no viewport for hit testing.
    Controller->RightWorldPress.Guid=Guid;
    Handler.EntityManager.Remove(Guid);
    ExpectPacket(TEXT("Removing the selected corpse clears the server selection"),WowOpcode::CMSG_SET_SELECTION,0);
    TestFalse(TEXT("Entity removal clears its death marker"),Controller->DeadEntityGuids.Contains(Guid));
    const uint32 ErrorRevision=Handler.LootErrorRevision;
    Controller->OnRightClickReleased();
    TestTrue(TEXT("Releasing over a removed corpse cannot reselect it or send a request"),
        Controller->TargetGuid==0 && Connection.GetTargetGuid()==0 && Socket.SendQueue.IsEmpty());
    TestTrue(TEXT("Releasing over a removed corpse leaves loot state unchanged"),
        Handler.PendingLootGuid==0 && Handler.LootErrorRevision==ErrorRevision);
    Connection.State=EWowSessionState::Disconnected;
    Controller->Destroy(); World->DestroyWorld(false); GEngine->DestroyWorldContext(World);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowDeathLifetimeTest, "WowUnreal.World.DeathPreservesEntityUntilServerDestroy",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FIdleWowDeathLifetimeTest::RunTest(const FString& Parameters)
{
    UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Test world"), World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    AWowGameplayController* Controller = World->SpawnActor<AWowGameplayController>();
    if (!TestNotNull(TEXT("Gameplay controller"), Controller))
    {
        World->DestroyWorld(false);
        GEngine->DestroyWorldContext(World);
        return false;
    }
    Controller->ConnectionManager = NewObject<UWowConnectionManager>(Controller);
    Controller->BindEntityEvents();
    FWowEntityManager& Entities = Controller->ConnectionManager->PacketHandler.EntityManager;
    Entities.LocalPlayerGuid = 1;
    constexpr uint64 NpcGuid = 0xF130000001000123ULL;
    FWowEntity& Npc = Entities.PromoteToTyped(NpcGuid, WowTypeMask::OBJECT | WowTypeMask::UNIT);
    Npc.SetField(UnitField::HEALTH, 50);
    Npc.SetField(UnitField::MAXHEALTH, 50);
    Entities.OnEntityUpdated.Broadcast(Npc);
    AActor* Model=World->SpawnActor<AActor>(); auto* Root=NewObject<USceneComponent>(Model); Model->SetRootComponent(Root); Root->RegisterComponent();
    Model->SetActorLocation(FVector(999,999,999)); Controller->SpawnedEntityActors.Add(NpcGuid,Model); Npc.Movement.Position=FVector(1,2,3);

    // Reproduce the fatal path: a positive-to-zero health update invokes death
    // handlers while OnEntityUpdated still holds a reference to the same object.
    Npc.SetField(UnitField::HEALTH, 0);
    Entities.OnEntityUpdated.Broadcast(Npc);
    TestTrue(TEXT("Death preserves the same server entity"), Entities.Find(NpcGuid) == &Npc);
    TestTrue(TEXT("The rendered corpse uses the current server position, not a stopped visual interpolation"),Model->GetActorLocation().Equals(FWowCoordinate::WowToUE(Npc.Movement.Position),.01));
    Npc.Movement.Position=FVector(1.5,2.5,3); Entities.OnEntityUpdated.Broadcast(Npc);
    TestTrue(TEXT("A final server stop correction still reaches a dead actor"),Model->GetActorLocation().Equals(FWowCoordinate::WowToUE(Npc.Movement.Position),.01));
    World->GetTimerManager().Tick(61.f);
    TestFalse(TEXT("A local minute-long timeout cannot remove a still-authoritative corpse"),Model->IsActorBeingDestroyed());
    if (FWowEntity* Corpse = Entities.Find(NpcGuid))
    {
        TestEqual(TEXT("Corpse can receive later updates"), Corpse->GetHealth(), 0);
        Corpse->SetField(UnitField::HEALTH, 50);
        Entities.OnEntityUpdated.Broadcast(*Corpse);
        TestEqual(TEXT("Server can restore health on the same entity"), Corpse->GetHealth(), 50);
        TestFalse(TEXT("Resurrection clears the death marker before the next mesh tick"), Controller->DeadEntityGuids.Contains(NpcGuid));
    }
    Npc.SetField(UnitField::HEALTH,0); Entities.OnEntityUpdated.Broadcast(Npc);
    Controller->TargetGuid=NpcGuid;
    Entities.Remove(NpcGuid);
    TestNull(TEXT("Explicit server removal still removes the entity"), Entities.Find(NpcGuid));
    TestTrue(TEXT("Server removal also destroys the corpse actor and clears its dead marker"),Model->IsActorBeingDestroyed() && !Controller->SpawnedEntityActors.Contains(NpcGuid) && !Controller->DeadEntityGuids.Contains(NpcGuid));
    TestEqual(TEXT("A removed corpse also clears its stale target frame"),Controller->TargetGuid,uint64(0));
    Controller->Destroy();
    World->DestroyWorld(false);
    GEngine->DestroyWorldContext(World);
    return true;
}
#endif
