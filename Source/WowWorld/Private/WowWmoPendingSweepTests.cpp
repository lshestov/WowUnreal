#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "WowM2LightSubsystem.h"
#include "WowAssetCache.h"
#include "WowRenderSettings.h"
#include "WowWmoLighting.h"
#include "Components/SceneComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "Mpq/MpqManager.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowWmoPendingSweepTest, "WowUnreal.Lighting.WmoPendingSweep",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowWmoPendingSweepTest::RunTest(const FString&)
{
    auto* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Test world"), World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    ON_SCOPE_EXIT
    {
        World->DestroyWorld(false);
        GEngine->DestroyWorldContext(World);
    };
    auto* Subsystem = World->GetSubsystem<UWowM2LightSubsystem>();
    auto* Settings = World->GetSubsystem<UWowRenderSettings>();
    if (!TestNotNull(TEXT("WMO model queue"), Subsystem) || !TestNotNull(TEXT("Render settings"), Settings)) return false;

    FMpqManager Mpq;
    FWowAssetCache Cache;
    auto* Owner = World->SpawnActor<AActor>();
    auto* Anchor = NewObject<USceneComponent>(Owner);
    Owner->SetRootComponent(Anchor);
    Anchor->SetMobility(EComponentMobility::Movable);
    Anchor->RegisterComponent();

    const FString Model = TEXT("wmo-queue-test-missing.m2");
    auto& Known = Subsystem->WmoModelVisibility.Add(Model);
    Known.LocalBounds = FBox(FVector(-500), FVector(500));
    const FVector Focus = FVector::ZeroVector;
    const auto Queue = [&]()
    {
        Subsystem->QueueWmoModel(Anchor, Model, FTransform(FVector(15000, 0, 0)), &Mpq, &Cache,
            MakeShared<FWowWmoPropLight>());
    };

    Settings->SetEnvironmentDetail(.5f);
    Queue();
    Subsystem->ProcessPending(Focus);
    TestTrue(TEXT("A stable miss can be reused"), Subsystem->CanReusePendingMiss(Focus, .5f));
    TestFalse(TEXT("Camera movement invalidates the miss without waiting for a cell change"),
        Subsystem->CanReusePendingMiss(FVector(1, 0, 0), .5f));
    Subsystem->ProcessPending(Focus);
    TestEqual(TEXT("A reused miss leaves the pending placement intact"), Subsystem->GetPendingCount(), 1);

    Queue();
    TestFalse(TEXT("Enqueue invalidates even a miss in the same cell"), Subsystem->CanReusePendingMiss(Focus, .5f));
    Subsystem->ProcessPending(Focus);
    TestEqual(TEXT("Both placements share one scan transform for their anchor"), Subsystem->PendingScanAnchors.Num(), 1);

    // The test archive is intentionally empty. Admitting a now-eligible placement
    // consumes it on the ordinary missing-asset path, with no rendering needed.
    Anchor->SetWorldLocation(FVector(-6000, 0, 0));
    TestFalse(TEXT("Moving a WMO invalidates at the same camera pose"), Subsystem->CanReusePendingMiss(Focus, .5f));
    Subsystem->ProcessPending(Focus);
    TestEqual(TEXT("Moving the anchor wakes one placement within its new range"), Subsystem->GetPendingCount(), 1);
    Subsystem->ProcessPending(Focus);
    TestEqual(TEXT("The second eligible placement is consumed on the next tick"), Subsystem->GetPendingCount(), 0);

    Anchor->SetWorldLocation(FVector::ZeroVector);
    Queue();
    Subsystem->ProcessPending(Focus);
    TestTrue(TEXT("A new out-of-range placement leaves a completed miss"), Subsystem->CanReusePendingMiss(Focus, .5f));
    Settings->SetEnvironmentDetail(1.f);
    Subsystem->ProcessPending(Focus);
    TestEqual(TEXT("Increasing detail wakes the queue at an unchanged camera and anchor"), Subsystem->GetPendingCount(), 0);

    Settings->SetEnvironmentDetail(.5f);
    Queue();
    Subsystem->ProcessPending(Focus);
    Anchor->DestroyComponent();
    Subsystem->Tick(2.f);
    TestEqual(TEXT("Periodic pruning still removes the destroyed anchor's pending placement"), Subsystem->GetPendingCount(), 0);
    return true;
}

#endif
