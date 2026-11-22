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

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowOriginalHumanSit, "WowUnreal.Animation.OriginalHumanGroundSit",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowOriginalHumanSit::RunTest(const FString&)
{
    FString DataPath;
    if (!TestTrue(TEXT("Original 12340 data path is provided"), FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath)))
        return false;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Original 12340 archives open"), Mpq.Initialize(DataPath))) return false;

    const FString Base = TEXT("Character\\Human\\Male\\HumanMale");
    const FString ModelPath = Base + TEXT(".m2");
    TArray<uint8> ModelBytes;
    TArray<uint8> SkinBytes;
    if (!TestTrue(TEXT("Original HumanMale model and skin open"),
        Mpq.ReadFile(ModelPath, ModelBytes) && Mpq.ReadFile(Base + TEXT("00.skin"), SkinBytes))) return false;

    const auto IsSit = [](const FM2AnimationData& Clip)
    {
        return Clip.AnimationId == 97 && Clip.SubAnimationId == 0;
    };
    const auto ModelOnly = FM2Parser::Parse(ModelBytes, SkinBytes);
    TestFalse(TEXT("A missing sidecar must not make offsets in the model header playable"), ModelOnly.AnimationTracks.ContainsByPredicate(IsSit));
    const auto Model = MakeShared<FM2Data>(FM2Parser::Parse(ModelBytes, SkinBytes, &Mpq, ModelPath));
    const auto* Sit = Model->AnimationTracks.FindByPredicate(IsSit);
    if (!TestTrue(TEXT("Original external SitGround clip loads with its 3 s duration"),
        Sit && Sit->Duration == 3000 && Sit->bIsLooping && Sit->BoneTracks.IsValidIndex(16))) return false;
    const auto& Pelvis = Sit->BoneTracks[1];
    const auto& Head = Sit->BoneTracks[16];
    TestTrue(TEXT("The sidecar's first pelvis key starts at time zero and lowers the hips by 1.016 yd"),
        Pelvis.TransTimestamps == TArray<uint32>{0} && Pelvis.TransValues.Num() == 1
        && Pelvis.TransValues[0].Equals(FVector(-0.04544799, 0, -1.01569653), 0.0001));
    TestTrue(TEXT("The head receives the external rotation key"),
        Head.RotTimestamps.Num() == 4 && Head.RotValues.Num() == 4 && Head.RotTimestamps[0] == 0
        && Head.RotValues[0].Equals(FQuat(0, -0.13773003, 0, 0.99044771), 0.0001));

    UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    auto* Skeleton = FWowSkeletalMeshBuilder::CreateSkeleton(*Model, TEXT("HumanGroundSit"));
    auto* Mesh = FWowSkeletalMeshBuilder::CreateSkeletalMesh(*Model, Skeleton, TEXT("HumanGroundSit"), nullptr, nullptr, nullptr, nullptr, true);
    auto* Player = World->SpawnActor<AWowPlayerCharacter>();
    Player->GetMesh()->SetSkeletalMesh(Mesh);
    auto* Controller = NewObject<UWowAnimationController>(Player);
    Controller->InitializeRuntime(Player->GetMesh(), Model);
    auto* Animation = Controller->GetRuntimeInstance();
    if (TestNotNull(TEXT("HumanMale has native skeletal playback"), Animation)
        && TestTrue(TEXT("The stand-pose wrapper starts ground sit"), Controller->PlayStandPose(EWowAnimId::SitGround)))
    {
        Animation->NativeUpdateAnimation(0.5f);
        TestTrue(TEXT("Polling the server stand pose keeps the correct sequence and 500 ms sample"),
            Controller->PlayStandPose(EWowAnimId::SitGround)
            && Animation->GetM2AnimationId() == 97 && FMath::IsNearlyEqual(Animation->GetM2Time(), .5f));
        TArray<FTransform> LocalPose;
        Animation->SampleLocalPose(LocalPose);
        const auto& Ref = Mesh->GetRefSkeleton();
        TArray<FTransform> ComponentPose;
        ComponentPose.SetNum(LocalPose.Num());
        for (int32 Index = 0; Index < LocalPose.Num(); ++Index)
        {
            const int32 Parent = Ref.GetParentIndex(Index);
            ComponentPose[Index] = Parent == INDEX_NONE ? LocalPose[Index] : LocalPose[Index] * ComponentPose[Parent];
        }
        const auto CheckBone = [&](const TCHAR* Description, int32 M2Index, const FVector& Expected)
        {
            const int32 Index = Ref.FindBoneIndex(FWowSkeletalMeshBuilder::GetBoneName(M2Index));
            TestTrue(Description, ComponentPose.IsValidIndex(Index)
                && ComponentPose[Index].GetTranslation().Equals(Expected, 0.25));
        };
        // Positions are derived independently from the original parent pivots
        // and sidecar keys at 500 ms, then converted to UE axes and centimetres.
        CheckBone(TEXT("Seated pelvis is 20.61 cm above the model origin"), 1, FVector(0, -4.545, 20.613));
        CheckBone(TEXT("Seated head stays above and in front of the pelvis"), 16, FVector(0, 9.473, 78.605));
        CheckBone(TEXT("Left wrist is separate from the torso"), 36, FVector(27.669, 40.863, 42.807));
        CheckBone(TEXT("Right wrist is separate from the torso"), 38, FVector(-28.755, 39.871, 42.933));
    }
    World->DestroyWorld(false);
    GEngine->DestroyWorldContext(World);
    return true;
}

#endif
