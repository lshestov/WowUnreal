#if WITH_DEV_AUTOMATION_TESTS

#include "WowGameplayController.h"
#include "WowConnectionManager.h"
#include "WowUpdateFields.h"
#include "WowWorldManager.h"
#include "Coord/WowCoordinate.h"
#include "Components/BoxComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowRemotePlayerSpawnFloorTest, "WowUnreal.Movement.RemotePlayerSpawnFloor",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowRemotePlayerSpawnFloorTest::RunTest(const FString& Parameters)
{
    UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Test world"), World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    ON_SCOPE_EXIT
    {
        World->DestroyWorld(false);
        GEngine->DestroyWorldContext(World);
    };

    constexpr double LowerFloorZ = 100.0, UpperFloorZ = 500.0;
    const FVector PeerXY(200.0, 0.0, 0.0);
    const auto AddFloor = [&](AActor* Floor, double FloorZ)
    {
        auto* Box = NewObject<UBoxComponent>(Floor);
        Floor->SetRootComponent(Box);
        Box->SetBoxExtent(FVector(300.0, 300.0, 5.0));
        Box->SetCollisionObjectType(ECC_WorldStatic);
        Box->SetCollisionResponseToAllChannels(ECR_Block);
        Box->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
        Box->SetWorldLocation(PeerXY + FVector(0.0, 0.0, FloorZ - 5.0));
        Box->RegisterComponent();
    };
    AddFloor(World->SpawnActor<AActor>(), LowerFloorZ);
    AddFloor(World->SpawnActor<AActor>(), UpperFloorZ);

    auto* Controller = World->SpawnActor<AWowGameplayController>();
    Controller->ConnectionManager = NewObject<UWowConnectionManager>(Controller);
    auto& Handler = Controller->ConnectionManager->PacketHandler;
    auto& Entities = Handler.EntityManager;
    Entities.LocalPlayerGuid = 1;
    auto* Observer = World->SpawnActor<APawn>();
    auto* ObserverRoot = NewObject<USceneComponent>(Observer);
    Observer->SetRootComponent(ObserverRoot);
    ObserverRoot->RegisterComponent();
    Observer->SetActorLocation(PeerXY + FVector(0.0, 0.0, LowerFloorZ + 88.0));
    Controller->Possess(Observer);

    const auto MoveAt = [&](double Z, uint32 Flags)
    {
        FWowMovementInfo Move;
        Move.Position = FWowCoordinate::UEToWow(PeerXY + FVector(0.0, 0.0, Z));
        Move.MoveFlags = Flags;
        return Move;
    };
    const auto Write = [](TArray<uint8>& Packet, auto Value)
    {
        Packet.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value));
    };
    const auto Create = [&](uint8 Guid, FWowMovementInfo Move)
    {
        TArray<uint8> Packet;
        Write(Packet, uint32(1));
        Packet.Append({UpdateType::CREATE_OBJECT2, 1, Guid, 4}); // Packed one-byte GUID, TYPEID_PLAYER.
        Write(Packet, uint16(UpdateFlag::LIVING));
        const auto Movement = UWowConnectionManager::BuildMovementPacket(Guid, Move, 1000);
        Packet.Append(Movement.GetData() + 2, Movement.Num() - 2); // The block already carries the GUID.
        for (int32 Speed = 0; Speed < 9; ++Speed) Write(Packet, 7.0f);
        Write(Packet, uint8(1));
        Write(Packet, uint32((1u << ObjectField::TYPE) | (1u << UnitField::HEALTH)));
        Write(Packet, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
        Write(Packet, uint32(250));
        Handler.HandlePacket(WowOpcode::SMSG_UPDATE_OBJECT, Packet);
        return Entities.FindPlayer(Guid);
    };

    constexpr uint8 ArriverGuid = 2;
    const auto Saved = MoveAt(UpperFloorZ + 106.73, 0);
    const auto* Arriver = Create(ArriverGuid, Saved);
    if (!TestNotNull(TEXT("Player is created from a living object update"), Arriver)) return false;
    TestTrue(TEXT("The object update records where the position came from"), Arriver->Movement.bPositionFromCreate);
    auto* Model = World->SpawnActor<AActor>();
    auto* Root = NewObject<USceneComponent>(Model);
    Model->SetRootComponent(Root);
    Root->RegisterComponent();
    Controller->SpawnedEntityActors.Add(ArriverGuid, Model);
    const FVector SavedPosition = FWowCoordinate::WowToUE(Arriver->Movement.Position);
    Model->SetActorLocation(Controller->ResolveRemotePlayerSpawnPosition(*Arriver, SavedPosition));
    TestEqual(TEXT("Create renders on the peer's upper floor with the observer one floor below"),
        Model->GetActorLocation().Z, UpperFloorZ + 2.0, 0.1);
    for (int32 Frame = 0; Frame < 180; ++Frame) Controller->UpdateEntitySplineMovement(1.0f / 60.0f);
    TestEqual(TEXT("Three seconds without a relay keep the model on the peer's floor"),
        Model->GetActorLocation().Z, UpperFloorZ + 2.0, 0.1);
    TestEqual(TEXT("The visual correction leaves the saved server altitude intact"),
        FWowCoordinate::WowToUE(Arriver->Movement.Position).Z, SavedPosition.Z);

    Handler.HandlePacket(WowOpcode::MSG_MOVE_HEARTBEAT, UWowConnectionManager::BuildMovementPacket(ArriverGuid, Saved, 4000));
    TestFalse(TEXT("The first position relay retires the create pose even with identical coordinates"),
        Arriver->Movement.bPositionFromCreate);
    Controller->UpdateEntitySplineMovement(0.7f);
    TestEqual(TEXT("A subsequent authoritative position is never clamped to the spawn floor"),
        Model->GetActorLocation().Z, SavedPosition.Z, 0.2);

    using namespace WowMovementFlags;
    const auto Jump = MoveAt(UpperFloorZ + 160.0, FALLING);
    Handler.HandlePacket(WowOpcode::MSG_MOVE_JUMP, UWowConnectionManager::BuildMovementPacket(ArriverGuid, Jump, 4500));
    Controller->UpdateEntitySplineMovement(0.7f);
    TestEqual(TEXT("Remote jumping reaches the relayed airborne height"),
        Model->GetActorLocation().Z, UpperFloorZ + 160.0, 0.1);

    const auto CheckCreate = [&](uint8 Guid, double Z, uint32 Flags, double ExpectedZ, const TCHAR* Assertion)
    {
        const auto* Player = Create(Guid, MoveAt(Z, Flags));
        if (TestNotNull(TEXT("Neighboring player create"), Player))
            TestEqual(Assertion, Controller->ResolveRemotePlayerSpawnPosition(*Player,
                FWowCoordinate::WowToUE(Player->Movement.Position)).Z, ExpectedZ, 0.1);
    };
    Observer->SetActorLocation(PeerXY + FVector(0.0, 0.0, UpperFloorZ + 88.0));
    CheckCreate(3, LowerFloorZ + 106.73, 0, LowerFloorZ + 2.0, TEXT("An upstairs observer cannot pull a peer upstairs"));
    CheckCreate(4, UpperFloorZ + 2.0, 0, UpperFloorZ + 2.0, TEXT("An already correct create keeps its exact Z"));
    CheckCreate(5, UpperFloorZ + 140.0, 0, UpperFloorZ + 140.0, TEXT("No support in reach preserves the server altitude"));
    CheckCreate(6, UpperFloorZ + 100.0, FALLING, UpperFloorZ + 100.0, TEXT("Joining during a jump preserves the create height"));
    CheckCreate(7, UpperFloorZ + 100.0, FLYING, UpperFloorZ + 100.0, TEXT("Joining while flying preserves the create height"));
    CheckCreate(8, UpperFloorZ + 100.0, SWIMMING, UpperFloorZ + 100.0, TEXT("Joining while swimming preserves the create height"));
    CheckCreate(9, UpperFloorZ + 100.0, WATER_WALK, UpperFloorZ + 100.0, TEXT("Water-walking can keep a peer above terrain"));
    if (auto* Seated = Create(10, Saved))
    {
        Seated->SetField(UnitField::BYTES_1, WowStandState::SIT_HIGH);
        TestEqual(TEXT("An occupied chair retains its seat height even without a seat collision"),
            Controller->ResolveRemotePlayerSpawnPosition(*Seated, SavedPosition).Z, SavedPosition.Z);
    }
    else AddError(TEXT("Missing seated player"));

    auto* Manager = World->SpawnActor<AWowWorldManager>();
    Manager->WdtData = MakeUnique<FWdtData>();
    Manager->WdtData->Flags = 1;
    Manager->WdtData->bIsValid = true;
    Manager->bStreamingEnabled = true;
    Manager->SuspendStreaming(); // Login has selected the WDT but has not started the first group.

    constexpr double GlobalFloorZ = UpperFloorZ + 100.0;
    const auto GlobalSaved = MoveAt(GlobalFloorZ + 104.0, 0);
    const auto* LatePlayer = Create(11, GlobalSaved);
    if (!TestNotNull(TEXT("Player arrives before the world-entry streaming tick"), LatePlayer)) return false;
    const FVector LateSaved = FWowCoordinate::WowToUE(LatePlayer->Movement.Position);
    Controller->SpawnedEntityActors.Add(LatePlayer->Guid, Model);
    Controller->SpawnedEntityActors.Remove(ArriverGuid);
    Model->SetActorLocation(Controller->ResolveRemotePlayerSpawnPosition(*LatePlayer, LateSaved));
    TestEqual(TEXT("Create preserves the server pose while the global WMO is absent"),
        Model->GetActorLocation().Z, LateSaved.Z, 0.1);

    auto* Building = World->SpawnActor<AActor>();
    Manager->GlobalWmo = Building;
    Manager->LoadStreamingAt(LateSaved);
    auto& Pending = Manager->PendingWmoLoads.AddDefaulted_GetRef();
    Pending.Actor = Building;
    Pending.Order = {0, 1};
    auto* EarlierGroup = World->SpawnActor<AActor>();
    constexpr double EarlierGroupZ = GlobalFloorZ - 20.0;
    AddFloor(EarlierGroup, EarlierGroupZ);
    Controller->UpdateEntitySplineMovement(0.7f);
    TestEqual(TEXT("A partially loaded floor cannot replace the saved pose"),
        Model->GetActorLocation().Z, LateSaved.Z, 0.1);

    AddFloor(Building, GlobalFloorZ);
    Manager->PendingWmoLoads.Reset();
    TestTrue(TEXT("The global map is ready without an ADT tile"), Manager->IsInitialLoadComplete());
    Controller->UpdateEntitySplineMovement(0.7f);
    TestEqual(TEXT("The model settles on the completed WMO before any movement relay"),
        Model->GetActorLocation().Z, GlobalFloorZ + 2.0, 0.1);
    TestTrue(TEXT("The visual correction preserves the remote create"), LatePlayer->Movement.bPositionFromCreate);
    TestEqual(TEXT("The saved height remains the network height"),
        FWowCoordinate::WowToUE(LatePlayer->Movement.Position).Z, LateSaved.Z);
    return true;
}

#endif
