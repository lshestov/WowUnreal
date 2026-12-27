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
        Component->ConfigureWorldAnimation();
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

    // The tram pipes carry two Idle sequences and a high-rate particle curve
    // in the second one. Use nonconsecutive rows to exercise the source links.
    constexpr int32 Idle = 1;
    constexpr int32 Burst = 3;
    Model->Animations.SetNum(4);
    Model->Animations[0].AnimationId = 19;
    Model->Animations[2].AnimationId = 97;
    auto& IdleSequence = Model->Animations[Idle];
    IdleSequence.Length = 3333;
    IdleSequence.Flags = 0x20;
    IdleSequence.Frequency = 29491;
    IdleSequence.NextAnimation = Burst;
    auto& BurstSequence = Model->Animations[Burst];
    BurstSequence.SubAnimationId = 1;
    BurstSequence.Length = 6600;
    BurstSequence.Flags = 0x20;
    BurstSequence.Frequency = 3276;
    Emitter.RateTrack.Interpolation = 1;
    Emitter.RateTrack.Sequences.SetNum(4);
    Emitter.RateTrack.Sequences[Idle].Times = {0};
    Emitter.RateTrack.Sequences[Idle].Values = {25.f};
    Emitter.RateTrack.Sequences[Burst].Times = {0, 2266, 2300, 4933, 6333, 6600};
    Emitter.RateTrack.Sequences[Burst].Values = {0.f, 0.f, 200.f, 20.f, 0.f, 0.f};

    auto* Calm = Capture(6000, 12340);
    auto* Steam = Capture(6000, 500);
    TestEqual(TEXT("The base Idle is looked up by animation ID"), Calm->GetCaptureSequenceIndex(), Idle);
    TestEqual(TEXT("The original six-second capture retains its clip phase"), Calm->GetCaptureSequenceTimeMs(), 2667.f);
    TestEqual(TEXT("The second selection can start a particle-only variation"), Steam->GetCaptureSequenceIndex(), Burst);
    TestEqual(TEXT("Changing sequences carries the elapsed part of the frame"), Steam->GetCaptureSequenceTimeMs(), 2667.f);
    TestEqual(TEXT("The model clock continues across the variation boundary"), Steam->ModelAgeMs, 6000.f);
    TestTrue(TEXT("The alternate track creates more steam"), Steam->GetParticleCount() > Calm->GetParticleCount());
    TestEqual(TEXT("The last base roll chooses the first Idle"), Steam->SelectWorldIdleVariation(29490), Idle);
    TestEqual(TEXT("The first burst roll follows the source link"), Steam->SelectWorldIdleVariation(29491), Burst);
    TestEqual(TEXT("The last burst roll still chooses the variation"), Steam->SelectWorldIdleVariation(32766), Burst);
    TestEqual(TEXT("The uncovered roll falls back to the first Idle"), Steam->SelectWorldIdleVariation(32767), Idle);

    auto* Timeline = Capture(3332, 500);
    TestEqual(TEXT("The base clip plays through its final millisecond"), Timeline->GetCaptureSequenceIndex(), Idle);
    Timeline->AnimateBones(3333);
    TestEqual(TEXT("Playback rerolls at the base clip boundary"), Timeline->GetCaptureSequenceIndex(), Burst);
    TestEqual(TEXT("The alternate clip begins at local zero"), Timeline->GetCaptureSequenceTimeMs(), 0.f);
    Timeline->AnimateBones(5633);
    TestEqual(TEXT("The source burst key reaches 200 particles per second"), Timeline->SampleTrack(Emitter.RateTrack), 200.f);
    Timeline->AnimateBones(9932);
    TestEqual(TEXT("The alternate retains its own duration"), Timeline->GetCaptureSequenceTimeMs(), 6599.f);
    Timeline->AnimateBones(9950);
    TestEqual(TEXT("At the alternate boundary playback rerolls from the base"), Timeline->GetCaptureSequenceIndex(), Idle);
    TestEqual(TEXT("The next clip carries 17 milliseconds beyond the boundary"), Timeline->GetCaptureSequenceTimeMs(), 17.f);
    TestEqual(TEXT("The initial selection can also start the alternate Idle"), Capture(0, 1000)->GetCaptureSequenceIndex(), Burst);

    BurstSequence.Length = 6633;
    auto* Longer = Capture(9950, 500);
    TestEqual(TEXT("A longer alternate does not switch on the shorter clip's schedule"), Longer->GetCaptureSequenceIndex(), Burst);
    TestEqual(TEXT("The longer alternate is still at its own local phase"), Longer->GetCaptureSequenceTimeMs(), 6617.f);

    // G_FlyingMachine's single Idle hides the emitters that run on clip zero.
    Model->Animations.SetNum(2);
    Model->Animations[0].AnimationId = 157;
    Model->Animations[0].Length = 4000;
    Model->Animations[1].Length = 266;
    Model->Animations[1].Flags = 0x21;
    Model->Animations[1].NextAnimation = -1;
    auto* Stateful = Capture(900, 500);
    TestEqual(TEXT("An unlinked Idle preserves the active clip"), Stateful->GetCaptureSequenceIndex(), 0);
    TestEqual(TEXT("The active effect keeps its own clock"), Stateful->GetCaptureSequenceTimeMs(), 900.f);
    TestTrue(TEXT("The original rate still emits particles"), Stateful->GetParticleCount() > 0);

    World->DestroyWorld(false);
    GEngine->DestroyWorldContext(World);
    return true;
}

#endif
