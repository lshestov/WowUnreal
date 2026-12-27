#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "WowM2LightSubsystem.h"
#include "WowAssetCache.h"
#include "WowRenderSettings.h"
#include "WowWmoLighting.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Materials/MaterialInterface.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/ScopeExit.h"
#include "Mpq/MpqManager.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowWmoPropDistanceTest, "WowUnreal.Lighting.WmoPropDistance",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowWmoPropDistanceTest::RunTest(const FString&)
{
    FString DataPath;
    if (!TestTrue(TEXT("Supply existing -wowdata"), FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath))) return false;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open client archives"), Mpq.Initialize(DataPath))) return false;
    FWowAssetCache Cache;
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
    if (!TestNotNull(TEXT("WMO model queue"), Subsystem) || !TestNotNull(TEXT("World render settings"), Settings)) return false;
    auto* Owner = World->SpawnActor<AActor>();
    auto* Anchor = NewObject<USceneComponent>(Owner);
    Owner->SetRootComponent(Anchor);
    Anchor->SetMobility(EComponentMobility::Static);
    Anchor->RegisterComponent();

    const FString Model = TEXT("world\\expansion02\\doodads\\scholazar\\shipwreck_d\\shipwreck_sails.m2");
    Subsystem->QueueWmoModel(Anchor, Model, FTransform::Identity, &Mpq, &Cache, MakeShared<FWowWmoPropLight>());
    Subsystem->QueueWmoModel(Anchor, Model, FTransform(FQuat::Identity, FVector::ZeroVector, FVector(.1)),
        &Mpq, &Cache, MakeShared<FWowWmoPropLight>());
    TestEqual(TEXT("Both original and scaled placements start pending"), Subsystem->GetPendingCount(), 2);

    // No prior visit has populated this anchor's visual cache within the old 150-yard gate.
    Subsystem->ProcessPending(FVector(17500, 0, 0));
    const auto* ByPath = Subsystem->WmoVisuals.Find(Anchor);
    const auto* Bands = ByPath ? ByPath->Find(Model) : nullptr;
    auto* Large = Bands ? Bands->Band[3].Get() : nullptr;
    if (!TestNotNull(TEXT("A cold view at 175 yards creates the full-size WMO sail"), Large)) return false;
    TestEqual(TEXT("Only the full-size sail is admitted at 175 yards"), Large->GetInstanceCount(), 1);
    TestEqual(TEXT("The small placement remains pending at 175 yards"), Subsystem->GetPendingCount(), 1);
    const auto EndDistance = [](const UInstancedStaticMeshComponent& Visual)
    {
        int32 Start = 0, End = 0;
        Visual.GetCullDistances(Start, End);
        return End;
    };
    TestEqual(TEXT("A 37-yard prop uses the 750-yard visual band"), EndDistance(*Large), 75000);
    TestTrue(TEXT("The sail material remains the existing two-sided AlphaKey material"),
        Large->GetMaterial(0) && Large->GetMaterial(0)->GetBlendMode() == BLEND_Masked && Large->GetMaterial(0)->IsTwoSided());
    Settings->SetEnvironmentDetail(.5f);
    TestEqual(TEXT("An existing WMO visual updates when detail decreases"), EndDistance(*Large), 37500);
    Subsystem->ProcessPending(FVector(8000, 0, 0));
    TestEqual(TEXT("Low detail leaves the small prop at 80 yards pending"), Subsystem->GetPendingCount(), 1);
    Settings->SetEnvironmentDetail(1.f);
    Subsystem->ProcessPending(FVector(8000, 0, 0));
    auto* Small = Subsystem->WmoVisuals.FindChecked(Anchor).FindChecked(Model).Band[1].Get();
    if (!TestNotNull(TEXT("The same view admits the small prop when detail is raised"), Small)) return false;
    TestTrue(TEXT("Scaled and full-size placements use separate instance ranges"), Small != Large &&
        Small->GetInstanceCount() == 1 && Large->GetInstanceCount() == 1 && EndDistance(*Small) == 10000);
    TestEqual(TEXT("The queued placements are each consumed once"), Subsystem->GetPendingCount(), 0);
    TestEqual(TEXT("Borrowing visual distance does not create local lights in a sail"), Subsystem->GetSourceCount(), 0);
    return true;
}
#endif
