#if WITH_DEV_AUTOMATION_TESTS

#include "Components/CapsuleComponent.h"
#include "Components/SceneComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "Misc/AutomationTest.h"
#include "ProceduralMeshComponent.h"
#include "WowWmoArea.h"
#include "WowWorldCollision.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowOutdoorWmoArea, "WowUnreal.Collision.OutdoorWmoArea",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowOutdoorWmoArea::RunTest(const FString&)
{
    auto* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Test world"), World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    auto* Actor = World->SpawnActor<AActor>();
    auto* Root = NewObject<USceneComponent>(Actor);
    Actor->SetRootComponent(Root);
    Root->SetMobility(EComponentMobility::Static);
    Root->RegisterComponent();
    auto* Area = NewObject<UWowWmoAreaComponent>(Actor);
    Actor->AddInstanceComponent(Area);
    Area->RegisterComponent();
    Area->Groups.SetNum(2);
    auto& Plaza = Area->Groups[0];
    Plaza.Flags = 8; // Exterior MOGP group.
    Plaza.Bounds = FBox(FVector(-2,-2,0), FVector(2,2,.05));
    Plaza.Collision = FWowWorldCollision::Create(Root, TEXT("PlazaFloor"),
        {{-200,-200,0}, {200,-200,0}, {200,200,0}, {-200,200,0}}, {0,1,2,0,2,3});
    auto& Room = Area->Groups[1];
    Room.Bounds = FBox(FVector(-2,0,.60), FVector(2,2,.80));
    Room.Collision = FWowWorldCollision::Create(Root, TEXT("RoomFloor"),
        {{0,-200,60}, {200,-200,60}, {200,200,60}, {0,200,60}}, {0,1,2,0,2,3});

    const FName SupportTag(TEXT("WowGameObjectCollision"));
    const auto AddSupport = [Root, SupportTag](double X, double Y, double Z)
    {
        auto* Support = FWowWorldCollision::Create(Root, TEXT("ObjectSupport"),
            {{X-42,Y-42,Z}, {X+42,Y-42,Z}, {X+42,Y+42,Z}, {X-42,Y+42,Z}}, {0,1,2,0,2,3});
        Support->ComponentTags.Add(SupportTag);
        Support->SetCollisionObjectType(ECC_WorldDynamic);
        Support->SetCollisionResponseToAllChannels(ECR_Ignore);
        Support->SetCollisionResponseToChannel(ECC_Pawn, ECR_Block);
        return Support;
    };
    auto* Step = AddSupport(-100,0,70);
    auto* TallSupport = AddSupport(-100,120,105);
    auto* UpperSupport = AddSupport(100,0,92);

    const double Started = FPlatformTime::Seconds();
    ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, World, Actor, Started, Step, TallSupport, UpperSupport, SupportTag]()
    {
        const bool bReady = FWowWorldCollision::IsReady(Actor);
        if (!bReady && FPlatformTime::Seconds() - Started < 5) return false;
        TestTrue(TEXT("The WMO floors and object surfaces cooked"), bReady);
        const auto Locate = [World](double X, double Z)
        {
            return UWowWmoAreaComponent::Locate(World, FVector(X,0,Z), 571);
        };
        TestEqual(TEXT("Standing pawn above the thin plaza belongs to its exterior group"), Locate(-100,88).Group, 0);
        TestEqual(TEXT("A position high above the plaza keeps the fallback area"), Locate(-100,140).Group, INDEX_NONE);
        TestEqual(TEXT("The upper room remains the nearest eligible group"), Locate(100,90).Group, 1);
        TestEqual(TEXT("Above the room bounds, its floor still occludes the outdoor support probe"),
            Locate(100,110).Group, INDEX_NONE);

        auto* Controller = World->SpawnActor<APlayerController>();
        // This fixture does not run level startup, which registers the player controller.
        if (World->GetFirstPlayerController() != Controller) World->AddController(Controller);
        Controller->SetAsLocalPlayerController();
        TestTrue(TEXT("The test world resolves its local player controller"),
            World->GetFirstPlayerController() == Controller && Controller->IsLocalController());
        FActorSpawnParameters Params;
        Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
        auto* Player = World->SpawnActor<ACharacter>(FVector(-100,0,160), FRotator::ZeroRotator, Params);
        Controller->Possess(Player);
        Player->GetCapsuleComponent()->InitCapsuleSize(35,88);
        auto* Movement = Player->GetCharacterMovement();
        Movement->MaxStepHeight = 100;
        const auto Stand = [this, Player, Movement](const FVector& Center, const UPrimitiveComponent* Support)
        {
            Player->SetActorLocation(Center, false, nullptr, ETeleportType::TeleportPhysics);
            Movement->SetMovementMode(MOVE_Walking);
            Movement->FindFloor(Player->GetActorLocation(), Movement->CurrentFloor, false);
            TestTrue(TEXT("The capsule found the actual walkable object under it"),
                Movement->CurrentFloor.IsWalkableFloor() && Movement->CurrentFloor.HitResult.GetComponent() == Support);
        };
        const auto LocatePlayer = [World, Player]()
        {
            return UWowWmoAreaComponent::Locate(World, Player->GetActorLocation(), 571);
        };
        Stand(FVector(-100,0,160), Step);
        TestEqual(TEXT("Standing on a step-height object retains the plaza above the usual vertical limit"), LocatePlayer().Group, 0);
        TestEqual(TEXT("The grounded player's support does not extend an unrelated area sample"),
            Locate(-101,160).Group, INDEX_NONE);
        Step->ComponentTags.Remove(SupportTag);
        TestEqual(TEXT("Other collision under the player does not extend the plaza"), LocatePlayer().Group, INDEX_NONE);
        Step->ComponentTags.Add(SupportTag);
        Movement->SetMovementMode(MOVE_Falling);
        TestEqual(TEXT("Airborne above the same object does not extend the plaza"), LocatePlayer().Group, INDEX_NONE);
        Stand(FVector(-100,120,195), TallSupport);
        TestEqual(TEXT("A support taller than the maximum step does not extend the plaza"), LocatePlayer().Group, INDEX_NONE);
        Stand(FVector(100,0,182), UpperSupport);
        TestEqual(TEXT("A closer upper interior floor still occludes the outdoor plaza"), LocatePlayer().Group, INDEX_NONE);

        auto* Deck = World->SpawnActor<AActor>();
        Deck->Tags.Add(UWowWmoAreaComponent::TransportGeometryTag);
        auto* Station = Actor->FindComponentByClass<UWowWmoAreaComponent>();
        const FVector Rider(100,0,4350);
        TestFalse(TEXT("A floor far below the deck is not enough to claim the room"),
            UWowWmoAreaComponent::Locate(World, Rider, 571, Deck).Component.IsValid());
        Station->Groups[1].Bounds.Max.Z = 50;
        TestFalse(TEXT("The normal floor query stays local"), Locate(100,4350).Component.IsValid());
        TestEqual(TEXT("The deck parent query finds a containing room across a deep shaft"),
            UWowWmoAreaComponent::Locate(World, Rider, 571, Deck).Group, 1);
        TestFalse(TEXT("Outside the station footprint the deck has no parent room"),
            UWowWmoAreaComponent::Locate(World, FVector(-100,0,4350), 571, Deck).Component.IsValid());

        World->DestroyWorld(false);
        GEngine->DestroyWorldContext(World);
        return true;
    }));
    return true;
}

#endif
