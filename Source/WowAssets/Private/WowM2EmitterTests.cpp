#include "WowM2EmitterComponent.h"

#if WITH_DEV_AUTOMATION_TESTS && UE_BUILD_DEVELOPMENT

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Formats/M2Types.h"
#include "GameFramework/Actor.h"
#include "Misc/AutomationTest.h"
#include "ProceduralMeshComponent.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowM2WorldEmitterCapture, "WowUnreal.Assets.WorldEmitterCapture",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowM2WorldEmitterCapture::RunTest(const FString& Parameters)
{
    UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    AActor* Owner = World->SpawnActor<AActor>();
    auto Model = MakeShared<FM2Data>();
    auto& Emitter = Model->ParticleEmitters.AddDefaulted_GetRef();
    Emitter.EmitterType = 1;
    Emitter.Flags = 0x20000;
    Emitter.BlendMode = 2;
    Emitter.RateTrack.Sequences.AddDefaulted();
    Emitter.RateTrack.Sequences[0].Times = {0};
    Emitter.RateTrack.Sequences[0].Values = {25.f};
    Emitter.WidthTrack.Sequences.AddDefaulted();
    Emitter.WidthTrack.Sequences[0].Times = {0};
    Emitter.WidthTrack.Sequences[0].Values = {2.f};

    const auto MakeEmitter = [&]()
    {
        auto* Component = NewObject<UWowM2EmitterComponent>(Owner);
        Owner->AddInstanceComponent(Component);
        Component->RegisterComponent();
        Component->Model = Model;
        Component->ActiveEmitters = {0};
        Component->Accumulators = {0};
        Component->PerEmitterCapacity = 32;
        Component->Mesh = NewObject<UProceduralMeshComponent>(Component);
        Component->Materials.Add(nullptr);
        return Component;
    };
    const auto Capture = [&](int32 Phase, int32 Seed)
    {
        auto* Component = MakeEmitter();
        Component->WorldCapturePhaseMs = Phase;
        Component->WorldCaptureSeed = Seed;
        Component->CaptureWorldEmitterPhase();
        return Component;
    };

    auto* Initial = Capture(0, 12340);
    auto* First = Capture(251, 12340);
    auto* Repeat = Capture(251, 12340);
    auto* DifferentSeed = Capture(251, 12341);
    TestEqual(TEXT("Phase zero has no particles"), Initial->GetParticleCount(), 0);
    TestEqual(TEXT("Pre-roll includes the partial fixed step"), First->ModelAgeMs, 251.f);
    TestEqual(TEXT("Authored rate produces six particles"), First->GetParticleCount(), 6);
    TestEqual(TEXT("Same phase produces the same number of particles"), Repeat->GetParticleCount(), First->GetParticleCount());
    if (First->GetParticleCount() == 6 && Repeat->GetParticleCount() == 6 && DifferentSeed->GetParticleCount() == 6)
    {
        for (int32 Index = 0; Index < First->GetParticleCount(); ++Index)
        {
            TestEqual(TEXT("Repeat preserves each particle position"), Repeat->Particles[Index].Position, First->Particles[Index].Position);
            TestEqual(TEXT("Repeat preserves each particle age"), Repeat->Particles[Index].Age, First->Particles[Index].Age);
        }
        TestFalse(TEXT("Changing seed changes the particle positions"), DifferentSeed->Particles[0].Position.Equals(First->Particles[0].Position));
        const float Age = First->Particles[0].Age;
        First->TickComponent(.5f, LEVELTICK_All, &First->PrimaryComponentTick);
        TestEqual(TEXT("A subsequent frame preserves the phase"), First->ModelAgeMs, 251.f);
        TestEqual(TEXT("A subsequent frame preserves particle age"), First->Particles[0].Age, Age);
    }

    auto* Live = MakeEmitter();
    Live->StartedAt = Live->LastAt = FPlatformTime::Seconds() - .2;
    Live->EmitUntil = Live->StartedAt + 5;
    Live->TickComponent(.2f, LEVELTICK_All, &Live->PrimaryComponentTick);
    TestTrue(TEXT("A live emitter continues to simulate without a capture phase"), Live->GetParticleCount() > 0);

    auto* Draw = MakeEmitter();
    Draw->SetCaptureView(FVector::ZeroVector, FRotator::ZeroRotator);
    Draw->Particles.AddDefaulted(2);
    Draw->Particles[0].Position = FVector(100, 500, 0);
    Draw->Particles[1].Position = FVector(200, 0, 0);
    Emitter.Flags |= 0x2;
    Draw->Render();
    if (const auto* Section = Draw->Mesh->GetProcMeshSection(0))
    {
        TestEqual(TEXT("Opted-in sprites draw by view depth, independent of straight-line distance"), Section->ProcVertexBuffer[0].Position.X, 200.0);
        Emitter.Flags &= ~0x2u;
        Draw->Render();
        TestEqual(TEXT("Unflagged sprites retain simulation order"), Section->ProcVertexBuffer[0].Position.X, 100.0);
        Draw->SetWorldScale3D(FVector(.5, 2, .5));
        const auto Diameter = [&]()
        {
            Draw->Render();
            return Draw->GetComponentTransform().TransformVector(
                Section->ProcVertexBuffer[0].Position - Section->ProcVertexBuffer[1].Position).Size();
        };
        TestEqual(TEXT("Unflagged steam retains its world diameter"), Diameter(), 200.0);
        Emitter.Flags |= 0x20;
        TestEqual(TEXT("Flagged sprite scales along the emitter axis"), Diameter(), 100.0);
        Emitter.Bone = 0;
        Draw->BoneTransforms.Add(FTransform(FQuat::Identity, FVector::ZeroVector, FVector(3, 1, 1)));
        TestEqual(TEXT("Sprite scale includes the animated bone"), Diameter(), 300.0);
    }
    else
        AddError(TEXT("No sprite section was rendered"));

    Emitter.EmitterType = 2;
    Emitter.Flags = 0x20039;
    Emitter.LengthTrack = Emitter.WidthTrack;
    Emitter.SpeedTrack = Emitter.WidthTrack;
    Emitter.Position = FVector(3, 5, 7);
    auto* Portal = MakeEmitter();
    Portal->Emit(0, 0.f);
    TestEqual(TEXT("Zero longitude rotates the radius but keeps the authored origin"),
        Portal->Particles[0].Position, FVector(700, 300, 700));
    TestEqual(TEXT("The launch velocity uses the same quarter turn"),
        Portal->Particles[0].Velocity, FVector(200, 0, 0));

    World->DestroyWorld(false);
    GEngine->DestroyWorldContext(World);
    return true;
}

#endif
