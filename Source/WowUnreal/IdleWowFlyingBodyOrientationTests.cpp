#if WITH_DEV_AUTOMATION_TESTS

#include "WowPlayerCharacter.h"
#include "WowPlayerMovementComponent.h"
#include "WowConnectionManager.h"
#include "WowLocalMovementTransitions.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "InputActionValue.h"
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

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowFlightMouseLookTest, "WowUnreal.Movement.FlightMouseLookPitch",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowFlightMouseLookTest::RunTest(const FString&)
{
    using namespace WowMovementFlags;
    auto* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Flight input can run in a test world"), World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    auto* Controller = World->SpawnActor<APlayerController>();
    auto* Player = World->SpawnActor<AWowPlayerCharacter>();
    Controller->Possess(Player);
    auto* Motion = CastChecked<UWowPlayerMovementComponent>(Player->GetCharacterMovement());
    Motion->SetMovementMode(MOVE_Walking);
    Player->SetFlightPermission(true);
    Player->Jump();
    Player->StopJumping();

    // A real mouselook input queues a sample after the controller updates the camera.
    Controller->SetControlRotation(FRotator(30.0, 0.0, 0.0));
    Player->bFlightPitchFromLookPending = true;
    Player->SampleFlightLookPitch();
    const float AimedPitch = Player->GetPlayerFlightPitch();
    TestTrue(TEXT("An airborne mouse-look changes the mover pitch while hovering"),
        Player->IsPlayerFlying() && FMath::IsNearlyEqual(AimedPitch, UE_PI / 6.0f, .001f)
        && Player->ConsumeMovementInputVector().IsNearlyZero());
    TestTrue(TEXT("Stock 00DB triggers while stationary, only when the flight pitch has moved by 0.1 radians"),
        WowLocalMovement::NeedsFlightPitchUpdate(FLYING, 0.0f, AimedPitch)
        && !WowLocalMovement::NeedsFlightPitchUpdate(FLYING, 0.0f, .09f)
        && !WowLocalMovement::NeedsFlightPitchUpdate(FORWARD, 0.0f, AimedPitch));

    Controller->SetControlRotation(FRotator(-12.0, 0.0, 0.0));
    Player->SampleFlightLookPitch();
    Player->OnMove(FInputActionValue(FVector2D(0.0, 1.0)));
    const FVector Forward = Player->ConsumeMovementInputVector();
    TestTrue(TEXT("After release, forward uses the retained 30-degree physical vector rather than the camera"),
        Player->GetPlayerFlightPitch() == AimedPitch && Forward.Equals(FVector(FMath::Sqrt(.75), 0.0, .5), .001));

    Player->OnMove(FInputActionValue(FVector2D(0.0, -1.0)));
    TestTrue(TEXT("Backpedaling reverses the pitched longitudinal drive"),
        Player->ConsumeMovementInputVector().Equals(-Forward, .001));
    Player->OnMove(FInputActionValue(FVector2D(1.0, 0.0)));
    TestTrue(TEXT("Strafing alone remains horizontal"),
        Player->ConsumeMovementInputVector().Equals(FVector::RightVector, .001));
    Player->Jump();
    Player->OnMove(FInputActionValue(FVector2D(0.0, 1.0)));
    TestTrue(TEXT("Explicit Space has its own thrust without changing the stored wire pitch"),
        Player->ConsumeMovementInputVector().Equals(FVector::ForwardVector, .001)
        && Player->GetPlayerFlightPitch() == AimedPitch);
    Player->StopJumping();

    Player->OnMove(FInputActionValue(FVector2D::ZeroVector));
    Motion->Acceleration = FVector::ZeroVector;
    Motion->Velocity = Forward * 500.0;
    const FVector HoverLocation = Player->GetActorLocation();
    Motion->PhysFlying(1.f / 60.f, 0);
    TestTrue(TEXT("Released movement is stationary, while the next start still uses the aimed pitch"),
        Motion->Velocity.IsNearlyZero() && Player->GetActorLocation().Equals(HoverLocation, .01)
        && Player->GetPlayerFlightPitch() == AimedPitch);

    FWowMovementInfo Info;
    Info.MoveFlags = FLYING;
    Info.Pitch = AimedPitch;
    const auto Body = UWowConnectionManager::BuildMovementPacket(1, Info, 1000);
    FPacketReader Reader(Body);
    Reader.ReadPackedGuid();
    TestEqual(TEXT("The ordinary movement body retains FLYING while the mover is stationary"), Reader.ReadU32(), FLYING);
    Reader.ReadU16();
    Reader.ReadU32();
    for (int32 Field = 0; Field < 4; ++Field) Reader.ReadFloat(); // World position and facing.
    TestTrue(TEXT("The optional pitch f32 in the real outgoing movement writer contains the retained angle"),
        FMath::IsNearlyEqual(Reader.ReadFloat(), AimedPitch, .0001f));

    Player->ResetPlayerFlightPitch();
    Player->ApplyServerSpeeds(7.f, 2.5f, 4.5f, 4.722f, 2.5f, 17.5f, 6.25f);
    constexpr float Step = 1.f / 60.f;
    const auto FlyFrame = [&](const FVector2D& Horizontal)
    {
        Player->OnMove(FInputActionValue(Horizontal));
        Player->Tick(Step);
        Motion->Acceleration = Motion->ScaleInputAcceleration(Player->ConsumeMovementInputVector());
        Motion->PhysFlying(Step, 0);
    };

    Player->Jump();
    const FVector BeforeAscent = Player->GetActorLocation();
    FlyFrame(FVector2D::ZeroVector);
    TestTrue(TEXT("The first ascent step uses the realm's full flight speed"),
        Motion->Velocity.Equals(FVector(0, 0, 1750), .1));
    for (int32 Frame = 1; Frame < 30; ++Frame) FlyFrame(FVector2D::ZeroVector);
    TestTrue(TEXT("A half second of Shattrath ascent covers the stock 8.75 yards"),
        (Player->GetActorLocation() - BeforeAscent).Equals(FVector(0, 0, 875), .1));

    FlyFrame(FVector2D(1, 1));
    TestTrue(TEXT("Holding forward and strafe during ascent still splits flight speed equally between plane and height"),
        Motion->Velocity.Equals(FVector(875.0, 875.0, 1750.0 / FMath::Sqrt(2.0)), .1));
    Player->StopJumping();
    FlyFrame(FVector2D(0, 1));
    TestTrue(TEXT("Releasing ascent while holding forward immediately levels the flight path"),
        Motion->Velocity.Equals(FVector(1750, 0, 0), .1));

    Player->SetDescendInput(true);
    FlyFrame(FVector2D(0, -1));
    const double BackwardDescentSpeed = 625.0 / FMath::Sqrt(2.0);
    TestTrue(TEXT("Backpedaling plus descent splits the independent realm backpedal speed"),
        Motion->Velocity.Equals(FVector(-BackwardDescentSpeed, 0, -BackwardDescentSpeed), .1));
    FlyFrame(FVector2D::ZeroVector);
    TestTrue(TEXT("Releasing backpedal leaves a straight descent at full flight speed"),
        Motion->Velocity.Equals(FVector(0, 0, -1750), .1));
    Player->SetDescendInput(false);
    const FVector AfterDescent = Player->GetActorLocation();
    FlyFrame(FVector2D::ZeroVector);
    TestTrue(TEXT("Releasing descent stops displacement in the first hover frame"),
        Motion->Velocity.IsNearlyZero() && Player->GetActorLocation().Equals(AfterDescent, .01));

    Player->SetFlightPermission(false);
    TestTrue(TEXT("Leaving flight clears the next mover's starting pitch"),
        !Player->IsPlayerFlying() && Player->GetPlayerFlightPitch() == 0.0f);
    World->DestroyWorld(false);
    GEngine->DestroyWorldContext(World);
    return true;
}

#endif
