#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Misc/ScopeExit.h"
#include "WowPlayerCharacter.h"
#include "WowPlayerMovementComponent.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowMovementOrderPhysicsTest, "WowUnreal.Player.MovementOrderPhysics",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowMovementOrderPhysicsTest::RunTest(const FString&)
{
    UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Movement physics test world"), World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    ON_SCOPE_EXIT
    {
        World->DestroyWorld(false);
        GEngine->DestroyWorldContext(World);
    };

    auto* Pawn = World->SpawnActor<AWowPlayerCharacter>();
    if (!TestNotNull(TEXT("Local character pawn"), Pawn)) return false;
    auto* Mover = CastChecked<UWowPlayerMovementComponent>(Pawn->GetCharacterMovement());
    auto* Capsule = Pawn->GetCapsuleComponent();
    Mover->SetMovementMode(MOVE_Walking);
    Mover->Velocity = FVector(250.0, 0.0, 0.0);
    Pawn->SetServerMovementRooted(true);
    TestEqual(TEXT("The grounded pawn has the root flag"), Pawn->GetServerRootFlags(), 0x00000800u);
    TestTrue(TEXT("An applied root stops current movement"), Mover->Velocity.IsNearlyZero());
    Pawn->AddMovementInput(FVector::ForwardVector);
    Pawn->Jump();
    TestTrue(TEXT("Root blocks raw character input"), Pawn->GetPendingMovementInputVector().IsNearlyZero());
    TestTrue(TEXT("Root keeps the ground mode available"), Mover->IsMovingOnGround());
    Pawn->SetServerMovementRooted(false);
    TestFalse(TEXT("Unroot restores ordinary move input"), Pawn->IsMoveInputIgnored());

    Mover->SetMovementMode(MOVE_Falling);
    Mover->Velocity = FVector(70.0, 0.0, -180.0);
    Pawn->SetServerMovementRooted(true);
    TestEqual(TEXT("An airborne root remains pending"), Pawn->GetServerRootFlags(), 0x00100000u);
    TestEqual(TEXT("Pending root leaves ballistic movement intact"), Mover->Velocity, FVector(70.0, 0.0, -180.0));
    Mover->SetMovementMode(MOVE_Walking);
    TestEqual(TEXT("After landing the pending root becomes an applied root"), Pawn->GetServerRootFlags(), 0x00000800u);

    const auto FeetZ = [&] { return Pawn->GetActorLocation().Z - Capsule->GetScaledCapsuleHalfHeight(); };
    const double InitialFeetZ = FeetZ();
    const double InitialMeshZ = Pawn->GetMesh()->GetComponentLocation().Z;
    Pawn->SetServerCollisionHeight(2.75f);
    TestEqual(TEXT("The capsule's full world height follows the server"), Capsule->GetScaledCapsuleHalfHeight() * 2.0f, 275.0f);
    TestTrue(TEXT("Changing height preserves the protocol feet position"), FMath::IsNearlyEqual(FeetZ(), InitialFeetZ));
    TestTrue(TEXT("Changing height preserves the model position"), FMath::IsNearlyEqual(Pawn->GetMesh()->GetComponentLocation().Z, InitialMeshZ));
    Pawn->ResetServerMovementOrders();
    TestEqual(TEXT("Leaving the character restores ordinary collision height"), Capsule->GetScaledCapsuleHalfHeight() * 2.0f, 176.0f);
    TestEqual(TEXT("Leaving the character clears root state"), Pawn->GetServerRootFlags(), 0u);
    TestTrue(TEXT("Restoring height leaves feet in place"), FMath::IsNearlyEqual(FeetZ(), InitialFeetZ));

    const float FreeFallGravity = Mover->GetGravityZ();
    TestTrue(TEXT("A jump from walking takes off"), Mover->DoJump(false, 0.0f));
    TestTrue(TEXT("A successful ground jump records its start"), Mover->GetGroundJumpTime().IsSet());
    TestTrue(TEXT("Takeoff rises at 7.95555 yards per second"), FMath::IsNearlyEqual(Mover->Velocity.Z, 795.55473, 0.01));
    TestTrue(TEXT("The jumping character reaches an apex 1.64 yards above takeoff"),
        FMath::IsNearlyEqual(FMath::Square(Mover->Velocity.Z) / (-200.0 * Mover->GetGravityZ()), 1.64, 0.01));

    Pawn->ApplyRealmKnockback(FVector(520.0, 0.0, 650.0));
    TestFalse(TEXT("Knockback replaces the ground jump"), Mover->GetGroundJumpTime().IsSet());
    TestEqual(TEXT("Knockback uses its supplied velocity"), Mover->Velocity, FVector(520.0, 0.0, 650.0));
    TestEqual(TEXT("Knockback retains its existing gravity"), Mover->GetGravityZ(), FreeFallGravity);
    Mover->SetMovementMode(MOVE_Walking);
    Mover->SetMovementMode(MOVE_Falling);
    TestFalse(TEXT("Walking off support has no jump start"), Mover->GetGroundJumpTime().IsSet());

    Pawn->ApplyServerSpeeds(7.0f, 2.5f, 4.5f, 4.0f, 2.25f, 6.0f, 3.0f, 1.2f, 0.5f);
    TestEqual(TEXT("Run speed reaches physics in cm/s"), Mover->MaxWalkSpeed, 700.0f);
    TestEqual(TEXT("Swim speed reaches physics in cm/s"), Mover->MaxSwimSpeed, 400.0f);
    TestEqual(TEXT("Flight speed reaches physics in cm/s"), Mover->MaxFlySpeed, 600.0f);
    TestTrue(TEXT("Turn rate reaches physics in degrees/s"), FMath::IsNearlyEqual(Mover->RotationRate.Yaw, double(FMath::RadiansToDegrees(1.2f))));
    TestTrue(TEXT("Pitch rate reaches physics in degrees/s"), FMath::IsNearlyEqual(Mover->RotationRate.Pitch, double(FMath::RadiansToDegrees(0.5f))));
    return true;
}
#endif
