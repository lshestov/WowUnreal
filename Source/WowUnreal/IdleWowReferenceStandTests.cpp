#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Engine/Engine.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"
#include "Components/SkeletalMeshComponent.h"
#include "Formats/M2Parser.h"
#include "Mpq/MpqManager.h"
#include "WowAnimationController.h"
#include "WowM2AnimInstance.h"
#include "WowPlayerCharacter.h"
#include "WowSkeletalMeshBuilder.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowReferenceStand, "WowUnreal.Animation.ReferenceStand",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowReferenceStand::RunTest(const FString&)
{
    FString DataPath;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open original data"), FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath)
        && Mpq.Initialize(DataPath))) return false;

    const FString Base = TEXT("Creature\\Object\\WoodenDummy");
    const FString Path = Base + TEXT(".m2");
    TArray<uint8> Bytes, Skin;
    if (!TestTrue(TEXT("Open the training dummy"), Mpq.ReadFile(Path, Bytes)
        && Mpq.ReadFile(Base + TEXT("00.skin"), Skin))) return false;
    const auto Model = MakeShared<FM2Data>(FM2Parser::Parse(Bytes, Skin, &Mpq, Path));
    const auto* Stand = Model->Animations.FindByPredicate([](const auto& S) { return S.AnimationId == 0; });
    if (!TestTrue(TEXT("The embedded 167 ms Stand uses the reference pose"),
        Stand && Stand->Length == 167 && Stand->bUsesReferencePose)) return false;
    TestFalse(TEXT("The model has no combat-ready sequence"),
        Model->Animations.ContainsByPredicate([](const auto& S) { return S.AnimationId == 25; }));

    UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    auto* Skeleton = FWowSkeletalMeshBuilder::CreateSkeleton(*Model, TEXT("TrainingDummyStand"));
    auto* Mesh = FWowSkeletalMeshBuilder::CreateSkeletalMesh(*Model, Skeleton, TEXT("TrainingDummyStand"),
        nullptr, nullptr, nullptr, nullptr, true);
    auto* Actor = World->SpawnActor<AWowPlayerCharacter>();
    Actor->GetMesh()->SetSkeletalMesh(Mesh);
    auto* Controller = NewObject<UWowAnimationController>(Actor);
    Controller->InitializeRuntime(Actor->GetMesh(), Model);
    if (auto* Anim = Controller->GetRuntimeInstance())
    {
        TestEqual(TEXT("Initialization selects Stand"), Anim->GetM2AnimationId(), 0);
        TestTrue(TEXT("The clock uses the original 167 ms duration"),
            FMath::IsNearlyEqual(Anim->GetM2Duration(), .167f, .0001f));
        TestFalse(TEXT("Generic playback still requires bone keys"), Anim->PlayM2Animation(0, true));
        Anim->NativeUpdateAnimation(.08f);
        TestTrue(TEXT("Combat stance preserves the existing static loop and clock"),
            Controller->PlayAnimationById(EWowAnimId::ReadyUnarmed) &&
            Anim->GetM2AnimationId() == 0 && FMath::IsNearlyEqual(Anim->GetM2Time(), .08f));
        TestTrue(TEXT("Taking a hit can still play a keyed reaction"),
            Controller->PlayAnimationById(EWowAnimId::CombatWound, false) && Anim->GetM2AnimationId() == 9);
        Anim->NativeUpdateAnimation(.18f);
        TestTrue(TEXT("Stand replaces a keyed reaction"), Controller->PlayAnimationById(EWowAnimId::Stand));
        Anim->NativeUpdateAnimation(.5f);
        TArray<FTransform> Pose;
        Anim->SampleLocalPose(Pose);
        const auto& Reference = Mesh->GetRefSkeleton().GetRefBonePose();
        bool bMatches = !Pose.IsEmpty() && Pose.Num() == Reference.Num();
        for (int32 I = 0; bMatches && I < Pose.Num(); ++I) bMatches = Pose[I].Equals(Reference[I], .001);
        TestTrue(TEXT("Every bone returns to the authored resting pose"), bMatches);
        TestFalse(TEXT("A missing non-stand animation still fails"), Anim->PlayM2Animation(25, true));
    }
    else AddError(TEXT("Missing training dummy animation instance"));
    World->DestroyWorld(false);
    GEngine->DestroyWorldContext(World);
    return true;
}

#endif
