#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Components/SkeletalMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Formats/M2Types.h"
#include "Misc/ScopeExit.h"
#include "WowAnimationController.h"
#include "WowConnectionManager.h"
#include "WowGameplayController.h"
#include "WowM2AnimInstance.h"
#include "WowPlayerCharacter.h"
#include "WowSkeletalMeshBuilder.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowFeignDeathPoseTest, "WowUnreal.Animation.FeignDeathPose",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowFeignDeathPoseTest::RunTest(const FString&)
{
    auto* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Test world"), World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    ON_SCOPE_EXIT { World->DestroyWorld(false); GEngine->DestroyWorldContext(World); };

    auto* Controller = World->SpawnActor<AWowGameplayController>();
    auto* Local = World->SpawnActor<AWowPlayerCharacter>();
    auto* Remote = World->SpawnActor<AWowPlayerCharacter>(FVector(400.f, 0.f, 0.f), FRotator::ZeroRotator);
    if (!TestTrue(TEXT("Spawn a controller and two independent character actors"), Controller && Local && Remote))
        return false;
    Controller->ConnectionManager = NewObject<UWowConnectionManager>(Controller);
    Controller->Possess(Local);
    // This fixture has no landscape. Keep the character in its ground movement
    // mode so an unrelated falling loop cannot replace the restored stand pose.
    Local->GetCharacterMovement()->SetMovementMode(MOVE_Walking);
    Remote->GetCharacterMovement()->SetMovementMode(MOVE_Walking);

    // HumanMale has Stand and Death but no authored Dead loop. The last Death key is its held pose.
    auto Model = MakeShared<FM2Data>();
    Model->Bones.SetNum(1);
    Model->Bones[0].ParentBone = -1;
    Model->Vertices.SetNum(3);
    Model->Vertices[1].Position = FVector(1, 0, 0);
    Model->Vertices[2].Position = FVector(0, 0, 1);
    for (auto& Vertex : Model->Vertices)
    {
        Vertex.BoneWeights[0] = 255;
        Vertex.Normal = FVector(0, 1, 0);
    }
    Model->Indices = {0, 1, 2};
    Model->BoundingBox = FBox(FVector::ZeroVector, FVector(1, 1, 1));
    for (int32 Id : {0, 1, 16, 60})
    {
        FM2AnimationData Clip;
        Clip.AnimationId = Id;
        Clip.Duration = Id == 1 ? 2000 : 1000;
        Clip.BoneTracks.SetNum(1);
        auto& Bone = Clip.BoneTracks[0];
        Bone.RotTimestamps = {0, Clip.Duration};
        Bone.RotValues = {FQuat::Identity, FQuat(FVector::RightVector, Id == 1 ? PI / 2.f : 0.f)};
        Model->AnimationTracks.Add(MoveTemp(Clip));
    }
    auto* Skeleton = FWowSkeletalMeshBuilder::CreateSkeleton(*Model, TEXT("FeignDeathTest"));
    auto* Mesh = FWowSkeletalMeshBuilder::CreateSkeletalMesh(*Model, Skeleton, TEXT("FeignDeathTest"),
        nullptr, nullptr, nullptr, nullptr, true);
    if (!TestNotNull(TEXT("Create an M2 fixture with a death clip"), Mesh)) return false;

    const auto SetUpAnimation = [&](AWowPlayerCharacter* Character)
    {
        Character->GetMesh()->SetSkeletalMesh(Mesh);
        auto* Animation = NewObject<UWowAnimationController>(Character);
        Character->AddInstanceComponent(Animation);
        Animation->RegisterComponent();
        Animation->InitializeRuntime(Character->GetMesh(), Model);
        Character->SetupAnimationController(Animation);
        return Animation;
    };
    auto* LocalAnimation = SetUpAnimation(Local);
    auto* RemoteAnimation = SetUpAnimation(Remote);
    auto* LocalRuntime = LocalAnimation->GetRuntimeInstance();
    auto* RemoteRuntime = RemoteAnimation->GetRuntimeInstance();
    if (!TestTrue(TEXT("Initialize both native animation runtimes"), LocalRuntime && RemoteRuntime))
        return false;

    constexpr uint64 LocalGuid = 21;
    constexpr uint64 RemoteGuid = 22;
    constexpr int32 Health = 449;
    auto& Entities = Controller->ConnectionManager->PacketHandler.EntityManager;
    Entities.LocalPlayerGuid = LocalGuid;
    const auto MakePlayer = [&](uint64 Guid) -> FWowUnitEntity&
    {
        auto& Unit = Entities.PromoteToTyped(Guid, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
        Unit.SetField(UnitField::HEALTH, Health);
        Unit.SetField(UnitField::MAXHEALTH, Health);
        return static_cast<FWowUnitEntity&>(Unit);
    };
    auto& Self = MakePlayer(LocalGuid);
    auto& Other = MakePlayer(RemoteGuid);
    Controller->SpawnedEntityActors.Add(RemoteGuid, Remote);
    const auto UpdatePose = [&]
    {
        Controller->UpdatePlayerAnimations();
        Controller->UpdateEntityAnimations();
    };
    const auto BothPlay = [&](EWowAnimId Id)
    {
        return LocalRuntime->GetM2AnimationId() == int32(Id) && RemoteRuntime->GetM2AnimationId() == int32(Id);
    };

    UpdatePose();
    if (!TestTrue(TEXT("Local and remote players start standing with positive health"), BothPlay(EWowAnimId::Stand)))
        return false;
    TestTrue(TEXT("Foreground melee can play before the flag arrives"), LocalAnimation->PlayAttackAnimation());
    // Each field can arrive first. Neither path depends on a spell visual, class or faction.
    Self.SetField(UnitField::FLAGS_2, 1);
    Other.SetField(UnitField::DYNAMIC_FLAGS, WowDynFlags::DEAD);
    UpdatePose();
    if (!TestTrue(TEXT("Both flag entry paths play the death clip without creating a corpse"),
        BothPlay(EWowAnimId::Death) && Self.GetHealth() == Health && Other.GetHealth() == Health &&
        !Self.IsDead() && !Other.IsDead() && !Local->IsAwaitingSpiritRelease() &&
        !Controller->DeadEntityGuids.Contains(LocalGuid) && !Controller->DeadEntityGuids.Contains(RemoteGuid)))
        return false;
    Self.SetField(UnitField::DYNAMIC_FLAGS, WowDynFlags::DEAD);
    Other.SetField(UnitField::FLAGS_2, 1);
    LocalRuntime->NativeUpdateAnimation(2.5f);
    RemoteRuntime->NativeUpdateAnimation(2.5f);
    UpdatePose();
    TestTrue(TEXT("Animation ticks hold the authored last frame while health remains positive"),
        BothPlay(EWowAnimId::Death) &&
        LocalRuntime->GetM2Time() == LocalRuntime->GetM2Duration() &&
        RemoteRuntime->GetM2Time() == RemoteRuntime->GetM2Duration());
    TestTrue(TEXT("A subsequent attack or emote cannot stand up a feigning character"),
        !LocalAnimation->PlayAttackAnimation() && RemoteAnimation->PlayEmoteSequence(60) == 0.f &&
        BothPlay(EWowAnimId::Death));

    Self.SetField(UnitField::DYNAMIC_FLAGS, 0);
    Other.SetField(UnitField::FLAGS_2, 0);
    UpdatePose();
    TestTrue(TEXT("Clearing only one field does not stand either player up"), BothPlay(EWowAnimId::Death));

    Self.SetField(UnitField::FLAGS_2, 0);
    Other.SetField(UnitField::DYNAMIC_FLAGS, 0);
    UpdatePose();
    TestTrue(TEXT("Clearing Feign Death restores living animation for both players"), BothPlay(EWowAnimId::Stand));
    Other.SetField(UnitField::HEALTH, 0);
    UpdatePose();
    return TestTrue(TEXT("A genuine subsequent death still uses the normal remote corpse path"),
        LocalRuntime->GetM2AnimationId() == int32(EWowAnimId::Stand) &&
        RemoteRuntime->GetM2AnimationId() == int32(EWowAnimId::Death) &&
        Controller->DeadEntityGuids.Contains(RemoteGuid));
}
#endif
