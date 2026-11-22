#if WITH_DEV_AUTOMATION_TESTS

#include "WowPlayerCharacter.h"
#include "WowPlayerMovementComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowFlyingBodyOrientationTest, "WowUnreal.Movement.FlyingBodyOrientation",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowFlyingBodyOrientationTest::RunTest(const FString&)
{
    auto* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Flight physics can run in a test world"), World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    auto* Player = World->SpawnActor<AWowPlayerCharacter>();
    auto* Movement = CastChecked<UWowPlayerMovementComponent>(Player->GetCharacterMovement());
    Movement->bRunPhysicsWithNoController = true;
    Movement->SetMovementMode(MOVE_Flying);
    Movement->RotationRate = FRotator(180.0, 180.0, 0.0); // A realm can set a nonzero pitch rate.

    // CGUnit_C::Animate chooses a level world transform without forward or
    // backward motion. Space and descend alone change elevation, not heading.
    Player->SetActorRotation(FRotator(0.0, 73.0, 0.0));
    Movement->Acceleration = FVector(0.0, 0.0, 1500.0);
    for (int32 Frame = 0; Frame < 54; ++Frame) Movement->PhysicsRotation(1.f / 60.f);
    TestTrue(TEXT("Vertical ascent preserves heading and the capsule remains upright"),
        Player->GetActorRotation().Equals(FRotator(0.0, 73.0, 0.0), 0.01));

    Movement->Acceleration = FVector(0.0, 0.0, -1500.0);
    for (int32 Frame = 0; Frame < 54; ++Frame) Movement->PhysicsRotation(1.f / 60.f);
    TestTrue(TEXT("Vertical descent also preserves heading and up"),
        Player->GetActorRotation().Equals(FRotator(0.0, 73.0, 0.0), 0.01));

    Movement->Acceleration = FVector(300.0, 300.0, 1500.0);
    for (int32 Frame = 0; Frame < 54; ++Frame) Movement->PhysicsRotation(1.f / 60.f);
    TestTrue(TEXT("An ascending turn follows the horizontal input direction"),
        Player->GetActorRotation().Equals(FRotator(0.0, 45.0, 0.0), 0.01));

    World->DestroyWorld(false);
    GEngine->DestroyWorldContext(World);
    return true;
}

#endif
