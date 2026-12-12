#if WITH_DEV_AUTOMATION_TESTS

#include "Components/SceneComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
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

    const double Started = FPlatformTime::Seconds();
    ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, World, Actor, Started]()
    {
        const bool bReady = FWowWorldCollision::IsReady(Actor);
        if (!bReady && FPlatformTime::Seconds() - Started < 5) return false;
        TestTrue(TEXT("Both WMO collision floors cooked"), bReady);
        const auto Locate = [World](double X, double Z)
        {
            return UWowWmoAreaComponent::Locate(World, FVector(X,0,Z), 571);
        };
        TestEqual(TEXT("Standing pawn above the thin plaza belongs to its exterior group"), Locate(-100,88).Group, 0);
        TestEqual(TEXT("A position high above the plaza keeps the fallback area"), Locate(-100,140).Group, INDEX_NONE);
        TestEqual(TEXT("The upper room remains the nearest eligible group"), Locate(100,90).Group, 1);
        TestEqual(TEXT("Above the room bounds, its floor still occludes the outdoor support probe"),
            Locate(100,110).Group, INDEX_NONE);
        World->DestroyWorld(false);
        GEngine->DestroyWorldContext(World);
        return true;
    }));
    return true;
}

#endif
