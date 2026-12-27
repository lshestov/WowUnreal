#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "InputActionValue.h"
#include "Misc/ScopeExit.h"
#include "WowConnectionManager.h"
#include "WowGameplayController.h"
#include "WowPlayerCharacter.h"
#include "WowPlayerMovementComponent.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowAutoFollowTest, "WowUnreal.World.GroundAutoFollow",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowAutoFollowTest::RunTest(const FString&)
{
    auto* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Test world"), World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    ON_SCOPE_EXIT { World->DestroyWorld(false); GEngine->DestroyWorldContext(World); };
    auto* Controller = World->SpawnActor<AWowGameplayController>();
    auto* Local = World->SpawnActor<AWowPlayerCharacter>();
    auto* Remote = World->SpawnActor<AWowPlayerCharacter>(FVector(800, 0, 0), FRotator::ZeroRotator);
    if (!Controller || !Local || !Remote) return false;
    Controller->Possess(Local);
    Local->GetCharacterMovement()->SetMovementMode(MOVE_Walking);
    Controller->ConnectionManager = NewObject<UWowConnectionManager>(Controller);
    Controller->BindEntityEvents();
    Controller->bHasServerPosition = true;
    auto& Entities = Controller->ConnectionManager->PacketHandler.EntityManager;
    constexpr uint64 LocalGuid = 1, RemoteGuid = 2;
    constexpr uint32 PlayerMask = WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER;
    Entities.LocalPlayerGuid = LocalGuid;
    Entities.PromoteToTyped(LocalGuid, PlayerMask).SetField(UnitField::HEALTH, 100);
    auto& Target = Entities.PromoteToTyped(RemoteGuid, PlayerMask);
    Target.SetField(UnitField::HEALTH, 100);
    Controller->SpawnedEntityActors.Add(RemoteGuid, Remote);

    Controller->ConnectionManager->FollowUnit.Execute(RemoteGuid);
    TestEqual(TEXT("Follow the requested GUID"), Controller->AutoFollowGuid, RemoteGuid);
    TestEqual(TEXT("The heartbeat reports forward movement through the normal pawn path"),
        Local->GetHorizontalMovementInputFlags(), WowMovementFlags::FORWARD);

    Remote->SetActorLocation(FVector(200, 0, 0));
    Controller->UpdateAutoFollow();
    TestEqual(TEXT("Stop inside three yards and keep tracking"), Controller->AutoFollowGuid, RemoteGuid);
    TestEqual(TEXT("No forward movement inside stopping distance"), Local->GetHorizontalMovementInputFlags(), 0u);
    Remote->SetActorLocation(FVector(400, 0, 0));
    Controller->UpdateAutoFollow();
    TestEqual(TEXT("Wait for the restart threshold"), Local->GetHorizontalMovementInputFlags(), 0u);
    Remote->SetActorLocation(FVector(0, 600, 0));
    Controller->UpdateAutoFollow();
    TestTrue(TEXT("Resume toward the new rendered position"),
        Local->AutoFollowDirection.Equals(FVector(0, 1, 0)));

    Local->OnMove(FInputActionValue(FVector2D(0, -1)));
    TestEqual(TEXT("Actual pawn input cancels following"), Controller->AutoFollowGuid, uint64(0));
    TestEqual(TEXT("Manual backpedalling owns the same movement report"),
        Local->GetHorizontalMovementInputFlags(), WowMovementFlags::BACKWARD);
    Local->OnMove(FInputActionValue(FVector2D::ZeroVector));
    Controller->StartAutoFollow(RemoteGuid);
    Remote->SetActorLocation(FVector(3050, 0, 0));
    Controller->UpdateAutoFollow();
    TestEqual(TEXT("Leaving the 30-yard range terminates following"), Controller->AutoFollowGuid, uint64(0));

    Remote->SetActorLocation(FVector(800, 0, 0));
    Controller->StartAutoFollow(RemoteGuid);
    Entities.Remove(RemoteGuid);
    TestEqual(TEXT("Authoritative entity removal stops tracking immediately"), Controller->AutoFollowGuid, uint64(0));
    TestEqual(TEXT("The next movement report has no tracking input"), Local->GetHorizontalMovementInputFlags(), 0u);
    TestTrue(TEXT("Tracking removal cleared the movement vector"), Local->AutoFollowDirection.IsZero());
    return true;
}
#endif
