#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/SpringArmComponent.h"
#include "InputActionValue.h"
#include "Misc/ScopeExit.h"
#include "WowCameraOptions.h"
#include "WowPlayerCharacter.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowCameraWheelPreference, "WowUnreal.Player.CameraWheelPreference",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowCameraWheelPreference::RunTest(const FString&)
{
    auto* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Test world"), World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    ON_SCOPE_EXIT
    {
        World->DestroyWorld(false);
        GEngine->DestroyWorldContext(World);
    };
    auto* CameraOptions = World->GetSubsystem<UWowCameraOptions>();
    auto* Pawn = World->SpawnActor<AWowPlayerCharacter>();
    if (!TestNotNull(TEXT("World camera settings"), CameraOptions) || !TestNotNull(TEXT("Pawn"), Pawn)) return false;
    const auto ZoomOut = [&]() { Pawn->OnZoom(FInputActionValue(-100.f)); return Pawn->CameraBoom->TargetArmLength; };
    TestEqual(TEXT("The pre-existing foot limit is 30 yards by default"), ZoomOut(), 3000.f);
    CameraOptions->SetZoomFactor(1.f);
    Pawn->ApplyCameraZoomPreference();
    TestEqual(TEXT("A lower slider limit immediately clamps an existing zoom"), Pawn->CameraBoom->TargetArmLength, 1500.f);
    TestEqual(TEXT("The minimum slider endpoint is 15 yards"), ZoomOut(), 1500.f);
    CameraOptions->SetZoomFactor(1.5f);
    Pawn->ApplyCameraZoomPreference();
    TestEqual(TEXT("Increasing the cap does not move the camera"), Pawn->CameraBoom->TargetArmLength, 1500.f);
    TestEqual(TEXT("The middle of the slider yields 22.5 yards"), ZoomOut(), 2250.f);
    Pawn->SetVehicleCamera(99999, 0, nullptr);
    TestEqual(TEXT("Unconstrained seats share the ordinary zoom cap"), ZoomOut(), 2250.f);
    Pawn->SeatMaxDistanceOverride = 5000.f;
    TestEqual(TEXT("The separate vehicle mode retains its 50-yard limit"), ZoomOut(), 5000.f);
    CameraOptions->SetZoomFactor(1.f);
    Pawn->ApplyCameraZoomPreference();
    TestEqual(TEXT("Reducing the foot cap leaves the explicit seat zoom untouched"), Pawn->CameraBoom->TargetArmLength, 5000.f);
    Pawn->SeatMaxDistanceOverride = 1800.f;
    TestEqual(TEXT("An authored seat maximum still has priority over the slider"), ZoomOut(), 1800.f);
    Pawn->SetVehicleCamera(0, -1, nullptr);
    TestEqual(TEXT("Dismount restores foot zoom clamped to the new preference"), Pawn->CameraBoom->TargetArmLength, 1500.f);
    return true;
}
#endif
