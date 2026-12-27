#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "WowM2LightSubsystem.h"
#include "WowWmoLighting.h"
#include "Components/SceneComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowWmoEmitterSelectionTest, "WowUnreal.Lighting.WmoEmitterSelection",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowWmoEmitterSelectionTest::RunTest(const FString&)
{
    UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    auto* Subsystem = World->GetSubsystem<UWowM2LightSubsystem>();
    auto* Owner = World->SpawnActor<AActor>();
    const auto MakeComponent = [&]()
    {
        auto* Component = NewObject<USceneComponent>(Owner);
        Owner->AddInstanceComponent(Component);
        Component->RegisterComponent();
        return Component;
    };
    auto* Anchor = MakeComponent();
    auto* Visible = MakeComponent();
    auto* Hidden = MakeComponent();
    Hidden->SetHiddenInGame(true);

    const auto Add = [&](double Distance, USceneComponent* Component, bool bWmo)
    {
        auto& Source = Subsystem->WmoEmitters.AddDefaulted_GetRef();
        Source.Placement.Anchor = Anchor;
        Source.Placement.Local.SetTranslation(FVector(Distance, 0, 0));
        if (bWmo) Source.Placement.PropLight = MakeShared<FWowWmoPropLight>();
        Source.VisibilityComponent = Component;
        return Subsystem->WmoEmitters.Num() - 1;
    };

    const int32 KalidarDistance = Add(11800, Visible, true);
    const int32 NearLimit = Add(14999, Visible, true);
    const int32 AtLimit = Add(15000, Visible, true);
    const int32 HiddenNear = Add(100, Hidden, true);
    const int32 GameObjectOutsideRange = Add(5100, Visible, false);
    const int32 GameObjectInsideRange = Add(4900, Visible, false);
    const TArray<int32> Initial = Subsystem->SelectWmoEmitters(FVector::ZeroVector);
    TestTrue(TEXT("WMO emitters stay eligible out to the prop limit"),
        Initial.Contains(KalidarDistance) && Initial.Contains(NearLimit) && !Initial.Contains(AtLimit));
    TestFalse(TEXT("Hidden prop does not use a slot"), Initial.Contains(HiddenNear));
    TestTrue(TEXT("Standalone game object effects retain their existing range"),
        Initial.Contains(GameObjectInsideRange) && !Initial.Contains(GameObjectOutsideRange));

    TArray<int32> Expected;
    for (int32 I = 18; I > 0; --I)
    {
        const int32 Index = Add(1000 + I * 100, Visible, true);
        if (I <= 16) Expected.Insert(Index, 0);
    }
    const TArray<int32> Selected = Subsystem->SelectWmoEmitters(FVector::ZeroVector);
    TestEqual(TEXT("At most 16 visible effects share the budget"), Selected.Num(), 16);
    TestTrue(TEXT("The nearest 16 effects win regardless of registration order"), Selected == Expected);

    World->DestroyWorld(false);
    GEngine->DestroyWorldContext(World);
    return true;
}

#endif
