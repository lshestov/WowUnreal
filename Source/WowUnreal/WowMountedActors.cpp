#include "WowGameplayController.h"
#include "WowPlayerCharacter.h"
#include "WowAnimationController.h"
#include "WowCharacterBuilder.h"
#include "WowEntity.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

DEFINE_LOG_CATEGORY_STATIC(LogWowMountPresentation, Log, All);

namespace
{
constexpr auto RiderSeat = FWowEquipmentManager::EAttachmentPoint::ShieldInHand; // M2 attachment 0 on a mount.
constexpr auto RiderPose = static_cast<EWowAnimId>(91); // Original client ANIM_MOUNT.

bool IsMountAuditEnabled()
{
    static const bool bEnabled=FParse::Param(FCommandLine::Get(),TEXT("WowPacketAudit"));
    return bEnabled;
}

double CapsuleHalfHeight(const AActor* Rider)
{
    const auto* Character = Cast<ACharacter>(Rider);
    return Character ? Character->GetCapsuleComponent()->GetScaledCapsuleHalfHeight() : 0.0;
}

FTransform CurrentGroundedTransform(const FTransform& Grounded, double InitialHalfHeight, const AActor* Rider)
{
    FTransform Result = Grounded;
    Result.AddToTranslation(FVector(0.0, 0.0, InitialHalfHeight - CapsuleHalfHeight(Rider)));
    return Result;
}
}

void AWowGameplayController::ClearMountedActor(uint64 Guid)
{
    FMountedActor Mounted;
    if (!MountedActors.RemoveAndCopyValue(Guid, Mounted)) return;
    auto* Mount = Mounted.Actor.Get();
    if (!Mount) return;

    bool bRiderRestored = false;
    if (auto* Mesh = Mounted.RiderMesh.Get(); Mesh && Mesh->GetAttachParent() == Mounted.MountMesh.Get())
    {
        if (auto* Parent = Mounted.RiderParent.Get())
        {
            bRiderRestored = Mesh->AttachToComponent(Parent, FAttachmentTransformRules::KeepRelativeTransform, Mounted.RiderSocket);
            if (bRiderRestored)
                Mesh->SetRelativeTransform(CurrentGroundedTransform(Mounted.GroundedRiderTransform, Mounted.CapsuleHalfHeight, Mesh->GetOwner()));
        }
    }
    if (IsMountAuditEnabled())
        UE_LOG(LogWowMountPresentation, Log, TEXT("mount-removed display=%u rider-restored=%d"), Mounted.DisplayId, bRiderRestored ? 1 : 0);
    Mount->Destroy();
}

void AWowGameplayController::ClearMountedActors()
{
    TArray<uint64> Riders;
    MountedActors.GetKeys(Riders);
    for (const uint64 Guid : Riders) ClearMountedActor(Guid);
}

bool AWowGameplayController::UpdateMountedActor(const FWowEntity& Entity, AActor& Rider, UWowAnimationController& RiderAnimation)
{
    const bool bAlive = Entity.IsPlayer() && Entity.GetFieldByte(UnitField::BYTES_1, 0) != WowStandState::DEAD
        && (!Entity.GetMaxHealth() || Entity.GetHealth() > 0);
    const uint32 DisplayId = bAlive ? Entity.GetField(UnitField::MOUNTDISPLAYID) : 0;
    auto* RiderMesh = RiderAnimation.GetModelMesh();
    auto* Mounted = MountedActors.Find(Entity.Guid);
    if (Mounted && (Mounted->DisplayId != DisplayId || Mounted->RiderMesh.Get() != RiderMesh))
    {
        ClearMountedActor(Entity.Guid);
        Mounted = nullptr;
    }
    if (!DisplayId || !RiderMesh || !RiderMesh->GetSkeletalMeshAsset()) return false;

    auto* LocalCharacter = Cast<AWowPlayerCharacter>(&Rider);
    if (!Mounted)
    {
        auto* Parent = RiderMesh->GetAttachParent();
        if (!Parent || !GetWorld()) return false;
        CacheWorldResources();
        if (!CachedMpq || !CachedAssetCache) return false;

        FMountedActor State;
        State.DisplayId = DisplayId;
        State.RiderMesh = RiderMesh;
        State.RiderParent = Parent;
        State.RiderSocket = RiderMesh->GetAttachSocketName();
        State.GroundedRiderTransform = RiderMesh->GetRelativeTransform();
        State.CapsuleHalfHeight = CapsuleHalfHeight(&Rider);
        // Keep a failed asset lookup specific to this display and rider. The ordinary rider remains visible.
        Mounted = &MountedActors.Add(Entity.Guid, MoveTemp(State));
        auto* Mount = FWowCharacterBuilder::SpawnCreatureByDisplayId(GetWorld(), CachedMpq, CachedAssetCache,
            DisplayId, RiderMesh->GetComponentLocation(), RiderMesh->GetComponentRotation());
        if (!Mount) return false;
        auto* Animation = FWowCharacterBuilder::GetAnimationController(Mount);
        auto* MountMesh = Animation ? Animation->GetModelMesh() : nullptr;
        const auto Model = Animation ? Animation->GetRuntimeModel() : nullptr;
        const FName SeatBone = Model ? FWowEquipmentManager::GetAttachmentBoneName(*Model, RiderSeat) : NAME_None;
        if (!MountMesh || SeatBone.IsNone() || MountMesh->GetBoneIndex(SeatBone) == INDEX_NONE)
        {
            Mount->Destroy();
            return false;
        }

        Mount->SetActorEnableCollision(false);
        Mount->AttachToComponent(Parent, FAttachmentTransformRules::KeepRelativeTransform, Mounted->RiderSocket);
        Mount->GetRootComponent()->SetRelativeLocationAndRotation(Mounted->GroundedRiderTransform.GetLocation(),
            Mounted->GroundedRiderTransform.GetRotation());
        Mounted->SeatOffset = FWowEquipmentManager::GetAttachmentOffset(*Model, RiderSeat);
        // The original rider scale is independent of the mount's display scale.
        const FVector InverseMountScale = FTransform::GetSafeScaleReciprocal(MountMesh->GetRelativeScale3D());
        Mounted->MountedRiderScale = Mounted->GroundedRiderTransform.GetScale3D() * InverseMountScale;
        if (!RiderMesh->AttachToComponent(MountMesh, FAttachmentTransformRules::KeepRelativeTransform, SeatBone))
        {
            Mount->Destroy();
            return false;
        }
        Mounted->Actor = Mount;
        Mounted->MountMesh = MountMesh;
    }

    auto* Mount = Mounted->Actor.Get();
    if (!Mount || RiderMesh->GetAttachParent() != Mounted->MountMesh.Get()) return false;
    const FTransform Grounded = CurrentGroundedTransform(Mounted->GroundedRiderTransform, Mounted->CapsuleHalfHeight, &Rider);
    Mount->GetRootComponent()->SetRelativeLocationAndRotation(Grounded.GetLocation(), Grounded.GetRotation());
    // The capsule-height order may also adjust the attached character mesh in this frame.
    RiderMesh->SetRelativeTransform(FTransform(FQuat::Identity, Mounted->SeatOffset, Mounted->MountedRiderScale));

    if (auto* Animation = FWowCharacterBuilder::GetAnimationController(Mount))
    {
        const auto Flags = LocalCharacter ? LocalCharacter->GetHorizontalMovementInputFlags() : Entity.Movement.MoveFlags;
        const bool bFlying = LocalCharacter ? LocalCharacter->IsPlayerFlying() : (Flags & WowMovementFlags::FLYING) != 0;
        bool bFlightClip = false;
        if (bFlying)
        {
            // Player flight shares the original mount's swimming clips (stationary, then directional when moving).
            EWowAnimId Clip = EWowAnimId::SwimIdle;
            if (Flags & WowMovementFlags::STRAFE_LEFT) Clip = EWowAnimId::SwimLeft;
            else if (Flags & WowMovementFlags::STRAFE_RIGHT) Clip = EWowAnimId::SwimRight;
            else if (Flags & WowMovementFlags::BACKWARD) Clip = EWowAnimId::SwimBackward;
            else if (Flags & WowMovementFlags::FORWARD) Clip = EWowAnimId::Swim;
            bFlightClip = Animation->PlayStandPose(Clip);
            if (bFlightClip && !Mounted->bFlightReported && IsMountAuditEnabled())
                UE_LOG(LogWowMountPresentation, Log, TEXT("mount-flight display=%u animation=%d"), DisplayId, int32(Clip));
        }
        Mounted->bFlightReported = bFlightClip;
        if (!bFlightClip)
        {
            if (LocalCharacter) Animation->UpdateLocalPlayerState(LocalCharacter, LocalCharacter->bIsWalking, false);
            else Animation->UpdateAnimationState(Entity.Movement);
        }
    }
    const bool bPlayingPose = RiderAnimation.PlayStandPose(RiderPose);
    if (!Mounted->bPoseReported && IsMountAuditEnabled())
    {
        Mounted->bPoseReported = true;
        UE_LOG(LogWowMountPresentation, Log, TEXT("mount-attached display=%u local=%d attachment=0 pose=%d seat-z=%.2f"),
            DisplayId, LocalCharacter ? 1 : 0, bPlayingPose ? 91 : 0, Mounted->SeatOffset.Z);
    }
    return bPlayingPose;
}

#if WITH_DEV_AUTOMATION_TESTS
#include "Coord/WowCoordinate.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Formats/Dbc/DbcStore.h"
#include "Formats/M2Parser.h"
#include "Misc/AutomationTest.h"
#include "Mpq/MpqManager.h"
#include "WowAssetCache.h"
#include "WowM2AnimInstance.h"
#include "WowSkeletalMeshBuilder.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowMountedActors, "WowUnreal.Animation.OriginalMountedActors",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowMountedActors::RunTest(const FString&)
{
    FString DataPath;
    FMpqManager Mpq;
    if (!FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath) || !Mpq.Initialize(DataPath))
    {
        AddError(TEXT("Supply -wowdata=<original Data directory>"));
        return false;
    }
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
    if (!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);
    const auto* Display = Dbc.CreatureDisplayInfo().GetById(17697);
    const auto* ModelData = Display ? Dbc.CreatureModelData().GetById(Display->ModelID) : nullptr;
    if (!TestTrue(TEXT("Golden Gryphon display uses the original Gryphon_Mount model"),
        Display && ModelData && ModelData->ModelPath.Contains(TEXT("Gryphon_Mount")))) return false;

    FWowAssetCache Cache;
    auto* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!World) { AddError(TEXT("Test world could not be created")); return false; }
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    auto* Controller = World->SpawnActor<AWowGameplayController>();
    Controller->CachedMpq = &Mpq;
    Controller->CachedAssetCache = &Cache;
    auto* Local = World->SpawnActor<AWowPlayerCharacter>();
    Local->SetCharacterModel(World, &Mpq, &Cache, 1, 0);
    auto* Remote = FWowCharacterBuilder::SpawnCharacter(World, &Mpq, &Cache,
        FWowCharacterBuilder::ERace::Human, FWowCharacterBuilder::EGender::Male, FVector(900, 0, 0));

    const auto VerifyRider = [&](AActor* Rider, UWowAnimationController* Animation, uint64 Guid)
    {
        if (!TestTrue(TEXT("Original rider has an animation controller"), Rider && Animation && Animation->GetModelMesh())) return;
        auto* RiderMesh = Animation->GetModelMesh();
        auto* GroundedParent = RiderMesh->GetAttachParent();
        const FTransform GroundedTransform = RiderMesh->GetRelativeTransform();
        FWowPlayerEntity Entity;
        Entity.Guid = Guid;
        Entity.SetField(UnitField::MOUNTDISPLAYID, 17697);
        if (!TestTrue(TEXT("Display field starts the stock rider pose"), Controller->UpdateMountedActor(Entity, *Rider, *Animation))) return;
        auto* Mounted = Controller->MountedActors.Find(Guid);
        auto* MountActor = Mounted ? Mounted->Actor.Get() : nullptr;
        auto* MountMesh = Mounted ? Mounted->MountMesh.Get() : nullptr;
        auto* MountAnimation = FWowCharacterBuilder::GetAnimationController(MountActor);
        if (!TestTrue(TEXT("A new independent, skinned mount owns the seat"), MountMesh && MountAnimation)) return;

        const auto Model = MountAnimation->GetRuntimeModel();
        const auto* Seat = Model ? Model->Attachments.FindByPredicate([](const FM2Attachment& A) { return A.Id == 0; }) : nullptr;
        if (TestTrue(TEXT("Original gryphon M2 has an authored seat bone"), Seat && Model->Bones.IsValidIndex(Seat->Bone)))
        {
            const auto SeatBone = FWowSkeletalMeshBuilder::GetBoneName(Seat->Bone);
            const FVector Offset = FWowCoordinate::ModelToUE(Seat->Position - Model->Bones[Seat->Bone].PivotPoint);
            TestTrue(TEXT("Golden Gryphon seat is bone 60 at the original 1.568 yard pivot"), Seat->Bone == 60
                && Seat->Position.Equals(FVector(.224824667, 0, 1.56762099), .0001) && Offset.IsNearlyZero(.001));
            TestTrue(TEXT("Rider follows the actual animated bone and authored seat offset"),
                RiderMesh->GetAttachParent() == MountMesh && RiderMesh->GetAttachSocketName() == SeatBone
                && RiderMesh->GetRelativeLocation().Equals(Offset, .01));
        }
        TestTrue(TEXT("Actual rider animation ID is the stock looping mount clip"), Animation->GetRuntimeInstance()
            && Animation->GetRuntimeInstance()->GetM2AnimationId() == 91);
        if (!Cast<AWowPlayerCharacter>(Rider))
        {
            Entity.Movement.MoveFlags = WowMovementFlags::FLYING | WowMovementFlags::FORWARD;
            Controller->UpdateMountedActor(Entity, *Rider, *Animation);
            TestTrue(TEXT("Flying observer plays original wing movement in the mount while the rider stays seated"),
                MountAnimation->GetRuntimeInstance() && MountAnimation->GetRuntimeInstance()->GetM2AnimationId() == 42
                && Animation->GetRuntimeInstance() && Animation->GetRuntimeInstance()->GetM2AnimationId() == 91);
        }
        const FVector RiderBefore = RiderMesh->GetComponentLocation();
        Rider->AddActorWorldOffset(FVector(100, 50, 30));
        TestTrue(TEXT("Mount and attached controls follow a moving actor without changing its authoritative root"),
            (RiderMesh->GetComponentLocation() - RiderBefore).Equals(FVector(100, 50, 30), 0.5));
        Entity.SetField(UnitField::MOUNTDISPLAYID, 0);
        TestFalse(TEXT("The cleared display switches off the presentation"), Controller->UpdateMountedActor(Entity, *Rider, *Animation));
        TestTrue(TEXT("Dismount restores the original rider mesh and removes the mount model"),
            RiderMesh->GetAttachParent() == GroundedParent && RiderMesh->GetRelativeTransform().Equals(GroundedTransform, .01)
            && (!IsValid(MountActor) || MountActor->IsActorBeingDestroyed()));
    };
    VerifyRider(Local, Local->AnimationController, 1);
    VerifyRider(Remote, FWowCharacterBuilder::GetAnimationController(Remote), 2);
    Controller->ClearMountedActors();
    World->DestroyWorld(false);
    GEngine->DestroyWorldContext(World);
    return true;
}
#endif
