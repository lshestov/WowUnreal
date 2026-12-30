#include "WowGameplayController.h"
#include "WowPlayerCharacter.h"
#include "WowAnimationController.h"
#include "WowCharacterBuilder.h"
#include "WowConnectionManager.h"
#include "WowEntity.h"
#include "WowM2AnimInstance.h"
#include "Algo/AnyOf.h"
#include "Formats/Dbc/DbcStore.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

DEFINE_LOG_CATEGORY_STATIC(LogWowMountPresentation, Log, All);

namespace
{
constexpr auto RiderSeat = FWowEquipmentManager::EAttachmentPoint::ShieldInHand; // M2 attachment 0 on a mount.
constexpr int32 DefaultRiderPose = 91; // Original client ANIM_MOUNT.
constexpr uint32 MountedAuraType = 78;
constexpr uint32 LongitudinalFlight = WowMovementFlags::FORWARD | WowMovementFlags::BACKWARD;
constexpr uint32 LateralFlight = WowMovementFlags::STRAFE_LEFT | WowMovementFlags::STRAFE_RIGHT;
constexpr uint32 VerticalFlight = WowMovementFlags::ASCENDING | WowMovementFlags::DESCENDING;

int32 FindMountedRiderPose(const FWowEntity& Rider)
{
    const auto& Dbc = FDbcStore::Get();
    for (const auto& Aura : Rider.Auras)
    {
        if (!Aura.bActive) continue;
        const auto* Spell = Dbc.Spells().GetById(Aura.SpellId);
        if (!Spell || !Algo::AnyOf(Spell->EffectApplyAuraName, [](uint32 AuraType) { return AuraType == MountedAuraType; }))
            continue;
        // The mounted aura's state kit selects the rider's base pose independently of the mount model.
        const auto* Visual = Dbc.SpellVisuals().GetById(Spell->SpellVisual[0]);
        const auto* Kit = Visual ? Dbc.SpellVisualKits().GetById(Visual->StateKit) : nullptr;
        if (Kit && Kit->AnimID > 0) return Kit->AnimID;
    }
    return DefaultRiderPose;
}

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

double TargetMountPitch(uint32 Flags, double MovePitch, bool bLocal)
{
    if (!(Flags & LongitudinalFlight)) return 0.0;
    if (bLocal)
    {
        if (Flags & LateralFlight) return 0.0;
        if (Flags & VerticalFlight)
        {
            // Original active-mover animation pitches 45 degrees during a diagonal climb or dive.
            const double ClimbPitch = Flags & WowMovementFlags::ASCENDING ? UE_PI / 4.0 : -UE_PI / 4.0;
            return Flags & WowMovementFlags::BACKWARD ? -ClimbPitch : ClimbPitch;
        }
    }
    return FMath::IsFinite(MovePitch) ? FMath::UnwindRadians(FMath::Fmod(MovePitch, 2.0 * UE_PI)) : 0.0;
}

double SmoothMountPitch(double Current, double Target, double DeltaTime)
{
    const double Difference = FMath::UnwindRadians(Target - Current);
    if (FMath::Abs(Difference) < .01) return Target;
    const double Step = FMath::Clamp(DeltaTime, 1.0 / 90.0, 1.0 / 20.0);
    return FMath::UnwindRadians(Current + Difference * (4.0 * UE_PI) * Step);
}
}

void AWowGameplayController::ClearMountedActor(uint64 Guid)
{
    ClearVehicleRiderPresentation(Guid);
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
    VehicleRiderPresentations.GetKeys(Riders);
    for (const uint64 Guid : Riders) ClearVehicleRiderPresentation(Guid);
    Riders.Reset();
    MountedActors.GetKeys(Riders);
    for (const uint64 Guid : Riders) ClearMountedActor(Guid);
}

bool AWowGameplayController::UpdateMountedActor(const FWowEntity& Entity, AActor& Rider, UWowAnimationController& RiderAnimation)
{
    const bool bAlive = Entity.IsPlayer() && Entity.GetFieldByte(UnitField::BYTES_1, 0) != WowStandState::DEAD
        && (!Entity.GetMaxHealth() || Entity.GetHealth() > 0);
    if (bAlive && ConnectionManager && !Entity.Movement.bHasActiveSpline)
    {
        if (const auto* Vehicle = ConnectionManager->PacketHandler.GetRiddenVehicle(&Entity); Vehicle && Vehicle->Guid != Entity.Guid)
        {
            if (MountedActors.Contains(Entity.Guid)) ClearMountedActor(Entity.Guid);
            return UpdateVehicleRiderPresentation(Entity, *Vehicle, Rider, RiderAnimation);
        }
    }
    ClearVehicleRiderPresentation(Entity.Guid);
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
    const bool bNewMount = !Mounted;
    if (bNewMount)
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
    auto* MountMesh = Mounted->MountMesh.Get();
    if (!Mount || !MountMesh || RiderMesh->GetAttachParent() != MountMesh) return false;
    const FTransform Grounded = CurrentGroundedTransform(Mounted->GroundedRiderTransform, Mounted->CapsuleHalfHeight, &Rider);
    uint32 Flags = LocalCharacter ? LocalCharacter->GetHorizontalMovementInputFlags() : Entity.Movement.MoveFlags;
    const bool bFlying = LocalCharacter ? LocalCharacter->IsPlayerFlying() : (Flags & WowMovementFlags::FLYING) != 0;
    if (bFlying && LocalCharacter)
    {
        const int32 Vertical = int32(LocalCharacter->HasAscendInput()) - int32(LocalCharacter->HasDescendInput());
        if (Vertical > 0) Flags |= WowMovementFlags::ASCENDING;
        else if (Vertical < 0) Flags |= WowMovementFlags::DESCENDING;
    }
    const double MovePitch = LocalCharacter ? LocalCharacter->GetPlayerFlightPitch() : Entity.Movement.Pitch;
    const double TargetPitch = bFlying ? TargetMountPitch(Flags, MovePitch, LocalCharacter != nullptr) : 0.0;
    Mounted->VisualFlightPitch = bFlying && LocalCharacter
        ? SmoothMountPitch(Mounted->VisualFlightPitch, TargetPitch, GetWorld()->GetDeltaSeconds()) : TargetPitch;
    // M2 forward is +Y after basis conversion. Align the actual skinned mesh to
    // the rider's original model basis, then tilt that +Y around the model's X.
    const FQuat MeshTilt(FVector::ForwardVector, Mounted->VisualFlightPitch);
    const FQuat RootRotation = Grounded.GetRotation() * MeshTilt * MountMesh->GetRelativeRotation().Quaternion().Inverse();
    Mount->GetRootComponent()->SetRelativeLocationAndRotation(Grounded.GetLocation(), RootRotation);
    // The capsule-height order may also adjust the attached character mesh in this frame.
    RiderMesh->SetRelativeTransform(FTransform(FQuat::Identity, Mounted->SeatOffset, Mounted->MountedRiderScale));

    if (auto* Animation = FWowCharacterBuilder::GetAnimationController(Mount))
    {
        if (LocalCharacter && IsMountAuditEnabled())
        {
            const int32 Vertical = int32((Flags & WowMovementFlags::ASCENDING) != 0) - int32((Flags & WowMovementFlags::DESCENDING) != 0);
            const int32 PureVertical = bFlying && !(Flags & (LongitudinalFlight | LateralFlight)) ? Vertical : 0;
            const double Now = GetWorld()->GetTimeSeconds();
            if (PureVertical != Mounted->FlightOrientationDirection)
            {
                Mounted->FlightOrientationDirection = PureVertical;
                Mounted->FlightOrientationStarted = Now;
                Mounted->bFlightOrientationReported = false;
            }
            const double Elapsed = PureVertical ? Now - Mounted->FlightOrientationStarted : 0.0;
            const bool bGroundSample = !bFlying && !Mounted->bGroundOrientationReported;
            if (bGroundSample || (PureVertical && !Mounted->bFlightOrientationReported && Elapsed >= .75))
            {
                Mounted->bGroundOrientationReported |= bGroundSample;
                Mounted->bFlightOrientationReported |= !bGroundSample;
                const FTransform SeatWorld = MountMesh->GetSocketTransform(RiderMesh->GetAttachSocketName(), RTS_World);
                UE_LOG(LogWowMountPresentation, Log, TEXT("mount-flight-orientation local=1 vertical=%s elapsed=%.3f pawn-up-z=%.4f mount-up-z=%.4f seat-up-z=%.4f rider-up-z=%.4f"),
                    bGroundSample ? TEXT("ground") : PureVertical > 0 ? TEXT("ascending") : TEXT("descending"),
                    Elapsed, Rider.GetActorUpVector().Z, MountMesh->GetUpVector().Z, SeatWorld.GetUnitAxis(EAxis::Z).Z, RiderMesh->GetUpVector().Z);
            }
            const uint32 CombinedInput = bFlying && Vertical && (Flags & (LongitudinalFlight | LateralFlight))
                ? Flags & (LongitudinalFlight | LateralFlight | VerticalFlight) : 0;
            if (CombinedInput != Mounted->CombinedFlightInput)
            {
                Mounted->CombinedFlightInput = CombinedInput;
                Mounted->CombinedFlightStarted = Now;
                Mounted->bCombinedFlightReported = false;
            }
            const double CombinedElapsed = Now - Mounted->CombinedFlightStarted;
            if (CombinedInput && !Mounted->bCombinedFlightReported && CombinedElapsed >= .60)
            {
                Mounted->bCombinedFlightReported = true;
                const TCHAR* Direction = Flags & LateralFlight ? TEXT("strafe")
                    : Flags & WowMovementFlags::BACKWARD ? TEXT("backward") : TEXT("forward");
                const FVector ModelForward = MountMesh->GetRightVector();
                const double HeadingDot = FVector::DotProduct(ModelForward.GetSafeNormal2D(), Rider.GetActorForwardVector().GetSafeNormal2D());
                UE_LOG(LogWowMountPresentation, Log, TEXT("mount-flight-pitch local=1 movement=%s vertical=%s elapsed=%.3f forward-z=%.4f pawn-up-z=%.4f heading-dot=%.4f"),
                    Direction, Vertical > 0 ? TEXT("ascending") : TEXT("descending"), CombinedElapsed,
                    ModelForward.Z, Rider.GetActorUpVector().Z, HeadingDot);
            }
        }
        bool bFlightPose = false;
        if (bFlying)
        {
            // 12340 starts JumpStart on the flight transition, then selects the swimming clips when it ends.
            const auto* Runtime = Animation->GetRuntimeInstance();
            if (!bNewMount && !Mounted->bWasFlying && Runtime && Runtime->GetM2AnimationId() != int32(EWowAnimId::Fall))
                Animation->PlayStandPose(EWowAnimId::JumpStart, false);

            bFlightPose = Runtime && Runtime->GetM2AnimationId() == int32(EWowAnimId::JumpStart)
                && Runtime->GetM2Time() < Runtime->GetM2Duration();
            if (!bFlightPose)
            {
                EWowAnimId Clip = EWowAnimId::SwimIdle;
                if (Flags & WowMovementFlags::STRAFE_LEFT) Clip = EWowAnimId::SwimLeft;
                else if (Flags & WowMovementFlags::STRAFE_RIGHT) Clip = EWowAnimId::SwimRight;
                else if (Flags & WowMovementFlags::BACKWARD) Clip = EWowAnimId::SwimBackward;
                else if (Flags & WowMovementFlags::FORWARD) Clip = EWowAnimId::Swim;
                bFlightPose = Clip == EWowAnimId::SwimIdle ? Animation->PlayMountHoverPose() : Animation->PlayStandPose(Clip);
                if (bFlightPose && !Mounted->bFlightReported && IsMountAuditEnabled())
                    UE_LOG(LogWowMountPresentation, Log, TEXT("mount-flight display=%u animation=%d"), DisplayId, int32(Clip));
                Mounted->bFlightReported = bFlightPose;
            }
        }
        else Mounted->bFlightReported = false;
        Mounted->bWasFlying = bFlying;
        if (!bFlightPose)
        {
            if (LocalCharacter) Animation->UpdateLocalPlayerState(LocalCharacter, LocalCharacter->bIsWalking, false);
            else Animation->UpdateAnimationState(Entity.Movement);
        }
    }
    const int32 RequestedPose = FindMountedRiderPose(Entity);
    int32 PlayedPose = 0;
    if (RiderAnimation.PlayMountedRiderPose(RequestedPose)) PlayedPose = RequestedPose;
    else if (RequestedPose != DefaultRiderPose && RiderAnimation.PlayMountedRiderPose(DefaultRiderPose))
        PlayedPose = DefaultRiderPose;

    if (IsMountAuditEnabled() && Mounted->LastReportedRiderPose != PlayedPose)
    {
        Mounted->LastReportedRiderPose = PlayedPose;
        UE_LOG(LogWowMountPresentation, Log, TEXT("mount-attached display=%u local=%d attachment=0 pose=%d seat-z=%.2f"),
            DisplayId, LocalCharacter ? 1 : 0, PlayedPose, Mounted->SeatOffset.Z);
    }
    return PlayedPose != 0;
}

#if WITH_DEV_AUTOMATION_TESTS
#include "Coord/WowCoordinate.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Formats/Dbc/DbcStore.h"
#include "Formats/M2Parser.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Misc/AutomationTest.h"
#include "Mpq/MpqManager.h"
#include "WowAssetCache.h"
#include "WowSkeletalMeshBuilder.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowMountedActors, "WowUnreal.Animation.OriginalMountedActors",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowMountedActors::RunTest(const FString&)
{
    using namespace WowMovementFlags;
    const auto PitchMatches = [](uint32 Input, double ExpectedDegrees)
    {
        return FMath::IsNearlyEqual(FMath::RadiansToDegrees(TargetMountPitch(Input, .2, true)), ExpectedDegrees, .01);
    };
    TestTrue(TEXT("Original pure vertical and lateral flight leave the mount level"),
        PitchMatches(ASCENDING, 0.0) && PitchMatches(STRAFE_LEFT | ASCENDING, 0.0) && PitchMatches(FORWARD | STRAFE_LEFT | ASCENDING, 0.0));
    TestTrue(TEXT("Original combined flight gives 45-degree signed pitch and reverses it when backpedaling"),
        PitchMatches(FORWARD | ASCENDING, 45.0) && PitchMatches(BACKWARD | ASCENDING, -45.0)
        && PitchMatches(FORWARD | DESCENDING, -45.0) && PitchMatches(BACKWARD | DESCENDING, 45.0));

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
        Rider->SetActorRotation(FRotator(0.0, Guid == 1 ? 37.0 : -62.0, 0.0));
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
        TestTrue(TEXT("The mounted model inherits heading exactly once for local and remote riders"),
            FVector::DotProduct(MountMesh->GetRightVector(), Rider->GetActorForwardVector()) > .999);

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
        auto* LocalRider = Cast<AWowPlayerCharacter>(Rider);
        auto* Runtime = MountAnimation->GetRuntimeInstance();
        if (!TestNotNull(TEXT("The mount evaluates the original M2 sequences at runtime"), Runtime)) return;
        const auto* HoverBase = Model ? Model->Animations.FindByPredicate([](const FM2AnimSequence& Sequence)
            { return Sequence.AnimationId == 41 && Sequence.SubAnimationId == 0; }) : nullptr;
        const auto* HoverAlt = Model ? Model->Animations.FindByPredicate([](const FM2AnimSequence& Sequence)
            { return Sequence.AnimationId == 41 && Sequence.SubAnimationId == 1; }) : nullptr;
        if (!TestTrue(TEXT("Original 12340 gryphon has a 2 second 7:1 hover family with 150 ms blend and a terminating alternative"),
            HoverBase && HoverAlt && HoverBase->Length == 2000 && HoverAlt->Length == 2000 &&
            HoverBase->Frequency == 28672 && HoverAlt->Frequency == 4095 &&
            HoverBase->BlendTimeMs == 150 && HoverAlt->BlendTimeMs == 150 &&
            !(HoverBase->Flags & 1) && (HoverAlt->Flags & 1) &&
            HoverAlt->MinRepetitions == 0 && HoverAlt->MaxRepetitions == 0)) return;
        TestTrue(TEXT("The linked source variations consume the real 15-bit weight ranges, with base on the last roll"), [&]()
        {
            const auto Variant = [&](uint32 Roll)
            {
                const int32 Index = UWowM2AnimInstance::SelectM2Variation(*Model, 41, Roll);
                return Model->AnimationTracks.IsValidIndex(Index) ? int32(Model->AnimationTracks[Index].SubAnimationId) : -1;
            };
            return Variant(28671) == 0 && Variant(28672) == 1 && Variant(32766) == 1 && Variant(32767) == 0;
        }());
#if !UE_BUILD_SHIPPING
        Runtime->SetM2MountHoverSeed(0);
#endif
        if (!LocalRider)
        {
            const auto& Skeleton = MountMesh->GetSkeletalMeshAsset()->GetRefSkeleton();
            const int32 SeatIndex = Skeleton.FindBoneIndex(FWowSkeletalMeshBuilder::GetBoneName(60));
            const int32 LeftWing = Skeleton.FindBoneIndex(FWowSkeletalMeshBuilder::GetBoneName(34));
            const int32 RightWing = Skeleton.FindBoneIndex(FWowSkeletalMeshBuilder::GetBoneName(35));
            if (TestTrue(TEXT("Original gryphon has the seat and paired outer wing bones"),
                SeatIndex != INDEX_NONE && LeftWing != INDEX_NONE && RightWing != INDEX_NONE))
            {
                const auto VerifyMountPose = [&](int32 Clip, bool bAirborne)
                {
                    if (!TestTrue(TEXT("The reference M2 clip can be sampled"), Runtime->PlayM2Animation(Clip, true))) return;
                    Runtime->NativeUpdateAnimation(.2f); // Start after blending from the previous clip.
                    bool bAuthoredPose = true;
                    for (int32 Step = 0; Step < 20; ++Step)
                    {
                        TArray<FTransform> Pose;
                        Runtime->SampleLocalPose(Pose);
                        const auto ComponentBone = [&](int32 Bone)
                        {
                            FTransform Transform = Pose[Bone];
                            for (int32 Parent = Skeleton.GetParentIndex(Bone); Parent != INDEX_NONE; Parent = Skeleton.GetParentIndex(Parent))
                                Transform *= Pose[Parent];
                            return Transform;
                        };
                        const FVector Wings = (ComponentBone(LeftWing).GetLocation() - ComponentBone(RightWing).GetLocation()) / FWowCoordinate::SCALE;
                        const double WingSpan = FMath::Abs(Wings.X); // M2's lateral Y axis maps to Unreal X.
                        const double SeatUp = ComponentBone(SeatIndex).GetUnitAxis(EAxis::Z).Z;
                        // Independently sampling original MD20 gives seat up >= .942 on Stand and >= .958 on SwimIdle.
                        // The outer wing span changes from 2.05–2.15 yards to 4.31–6.69 yards; the tips remain level.
                        bAuthoredPose &= bAirborne ? SeatUp > .95 && WingSpan > 4.25 && WingSpan < 6.75 && FMath::Abs(Wings.Z) < .12
                            : SeatUp > .93 && WingSpan > 2.0 && WingSpan < 2.2 && FMath::Abs(Wings.Z) < .32;
                        Runtime->NativeUpdateAnimation(.1f);
                    }
                    TestTrue(bAirborne ? TEXT("Original hovering pose keeps the seat above the body and wing tips level")
                        : TEXT("Original standing pose keeps the seat up and wings folded symmetrically"), bAuthoredPose);
                };
                VerifyMountPose(0, false);
                VerifyMountPose(41, true);
            }
        }
        if (LocalRider)
        {
            LocalRider->SetRealmInputAllowed(true);
            LocalRider->GetCharacterMovement()->SetMovementMode(MOVE_Walking);
            LocalRider->SetFlightPermission(true);
            LocalRider->Jump();
            TestTrue(TEXT("A local jump with flight permission starts player flight"), LocalRider->IsPlayerFlying());
        }
        else
        {
            Entity.Movement.MoveFlags = WowMovementFlags::FLYING | WowMovementFlags::FORWARD;
            Entity.Movement.Pitch = .35f;
        }
        Controller->UpdateMountedActor(Entity, *Rider, *Animation);
        TestTrue(TEXT("Observed takeoff starts the original 667 ms gryphon jump clip"),
            Runtime->GetM2AnimationId() == 37 && FMath::IsNearlyEqual(Runtime->GetM2Duration(), .667f, .0001f));
        Runtime->NativeUpdateAnimation(.25f);
        Controller->UpdateMountedActor(Entity, *Rider, *Animation);
        TestTrue(TEXT("Polling flight keeps the takeoff clip and continues its clock"),
            Runtime->GetM2AnimationId() == 37 && FMath::IsNearlyEqual(Runtime->GetM2Time(), .25f));
        Runtime->NativeUpdateAnimation(.5f);
        Controller->UpdateMountedActor(Entity, *Rider, *Animation);
        const int32 FlightClip = LocalRider ? 41 : 42;
        TestTrue(TEXT("Takeoff plays once before the flight loop and the rider remains seated"),
            Runtime->GetM2AnimationId() == FlightClip && Animation->GetRuntimeInstance()
            && Animation->GetRuntimeInstance()->GetM2AnimationId() == 91);
        Runtime->NativeUpdateAnimation(.2f);
        Controller->UpdateMountedActor(Entity, *Rider, *Animation);
        TestTrue(TEXT("Continuing flight retains the wing phase"),
            Runtime->GetM2AnimationId() == FlightClip && FMath::IsNearlyEqual(Runtime->GetM2Time(), .2f));
        if (!LocalRider)
        {
            const FVector ObservedForward = MountMesh->GetRightVector();
            TestTrue(TEXT("Observer uses received pitch on the skinned model, keeping the rider actor upright"),
                FMath::IsNearlyEqual(ObservedForward.Z, FMath::Sin(.35), .001)
                && FVector::DotProduct(ObservedForward.GetSafeNormal2D(), Rider->GetActorForwardVector()) > .999
                && Rider->GetActorUpVector().Z > .999);
            Entity.Movement.MoveFlags = WowMovementFlags::FLYING | WowMovementFlags::ASCENDING;
            Controller->UpdateMountedActor(Entity, *Rider, *Animation);
            TestTrue(TEXT("An observer sees pure vertical flight level regardless of retained movement pitch"),
                FMath::IsNearlyZero(MountMesh->GetRightVector().Z, .001));
        }
#if !UE_BUILD_SHIPPING
        TestTrue(TEXT("Both local and observed stationary flight enter the first seeded base cycle"),
            Runtime->GetM2AnimationId() == 41 && Runtime->GetM2VariationId() == 0 && Runtime->GetM2Time() <= .25f);
        Runtime->NativeUpdateAnimation(.625f - Runtime->GetM2Time());
        TArray<FTransform> BasePose, VariantPose;
        Runtime->SampleLocalPose(BasePose);
        Runtime->NativeUpdateAnimation(1.25f);
        for (int32 Tick = 0; Tick < 12; ++Tick) Controller->UpdateMountedActor(Entity, *Rider, *Animation);
        TestTrue(TEXT("Polling the mount preserves the first cycle's variation and clock"),
            Runtime->GetM2VariationId() == 0 && FMath::IsNearlyEqual(Runtime->GetM2Time(), 1.875f, .001f));
        Runtime->NativeUpdateAnimation(.25f);
        TestTrue(TEXT("Crossing the cycle boundary selects the seeded rare variation and preserves 125 ms of elapsed time"),
            Runtime->GetM2VariationId() == 1 && FMath::IsNearlyEqual(Runtime->GetM2Time(), .125f, .001f));
        Runtime->NativeUpdateAnimation(.5f);
        Runtime->SampleLocalPose(VariantPose);
        const auto& MountSkeleton = MountMesh->GetSkeletalMeshAsset()->GetRefSkeleton();
        const int32 OuterWing = MountSkeleton.FindBoneIndex(FWowSkeletalMeshBuilder::GetBoneName(34));
        bool bDifferentWing = false;
        for (int32 Bone = OuterWing; BasePose.IsValidIndex(Bone) && VariantPose.IsValidIndex(Bone);
            Bone = MountSkeleton.GetParentIndex(Bone))
        {
            if (!BasePose[Bone].Equals(VariantPose[Bone], .01f)) bDifferentWing = true;
        }
        TestTrue(TEXT("At the same 625 ms wing phase the variants evaluate different authored bone poses"), bDifferentWing);
        Runtime->NativeUpdateAnimation(1.5f);
        Controller->UpdateMountedActor(Entity, *Rider, *Animation);
        TestTrue(TEXT("The rare play-once clip completes and base flight resumes at 125 ms"),
            Runtime->GetM2VariationId() == 0 && FMath::IsNearlyEqual(Runtime->GetM2Time(), .125f, .001f) &&
            Animation->GetRuntimeInstance()->GetM2AnimationId() == 91);
#endif
        const FVector RiderBefore = RiderMesh->GetComponentLocation();
        Rider->AddActorWorldOffset(FVector(100, 50, 30));
        TestTrue(TEXT("Mount and attached controls follow a moving actor without changing its authoritative root"),
            (RiderMesh->GetComponentLocation() - RiderBefore).Equals(FVector(100, 50, 30), 0.5));
        Entity.SetField(UnitField::MOUNTDISPLAYID, 0);
        TestFalse(TEXT("The cleared display switches off the presentation"), Controller->UpdateMountedActor(Entity, *Rider, *Animation));
        TestTrue(TEXT("Dismount restores the original rider mesh and removes the mount model"),
            RiderMesh->GetAttachParent() == GroundedParent && RiderMesh->GetRelativeTransform().Equals(GroundedTransform, .01)
            && (!IsValid(MountActor) || MountActor->IsActorBeingDestroyed()));

        Entity.SetField(UnitField::MOUNTDISPLAYID, 17697);
        Controller->UpdateMountedActor(Entity, *Rider, *Animation);
        const auto* AirborneMount = Controller->MountedActors.Find(Guid);
        const auto* AirborneAnimation = AirborneMount ? FWowCharacterBuilder::GetAnimationController(AirborneMount->Actor.Get()) : nullptr;
        const auto* AirborneRuntime = AirborneAnimation ? AirborneAnimation->GetRuntimeInstance() : nullptr;
        TestTrue(TEXT("An already airborne mount starts in its regular flight loop"),
            AirborneRuntime && AirborneRuntime->GetM2AnimationId() == 41);
        Controller->ClearMountedActor(Guid);
        if (LocalRider) LocalRider->SetFlightPermission(false);
    };
    VerifyRider(Local, Local->AnimationController, 1);
    VerifyRider(Remote, FWowCharacterBuilder::GetAnimationController(Remote), 2);

    const auto VerifyMountedAura = [&](AActor* Rider, UWowAnimationController* Animation, uint64 Guid,
        uint32 Display, uint32 Spell, int32 ExpectedPose, bool bAuraFirst)
    {
        if (!TestTrue(TEXT("The test rider has an M2 runtime"), Rider && Animation && Animation->GetRuntimeInstance())) return;
        FWowPlayerEntity Entity;
        Entity.Guid = Guid;
        Entity.VehicleId = (Display == 25870 || Display == 25871) ? 318 : 0;
        auto& Aura = Entity.Auras[0];
        Aura.SpellId = Spell;
        Aura.bActive = bAuraFirst;
        if (bAuraFirst)
            TestFalse(TEXT("Receiving an aura before the display does not attach a mount"),
                Controller->UpdateMountedActor(Entity, *Rider, *Animation));

        Entity.SetField(UnitField::MOUNTDISPLAYID, Display);
        if (!bAuraFirst)
            TestTrue(TEXT("The display alone starts the default rider pose while waiting for the aura"),
                Controller->UpdateMountedActor(Entity, *Rider, *Animation) &&
                Animation->GetRuntimeInstance()->GetM2AnimationId() == 91);
        Aura.bActive = true;
        const auto* Runtime = Animation->GetRuntimeInstance();
        TestTrue(FString::Printf(TEXT("Display %u with aura %u uses rider clip %d"), Display, Spell, ExpectedPose),
            Controller->UpdateMountedActor(Entity, *Rider, *Animation) && Runtime->GetM2AnimationId() == ExpectedPose);

        Aura.bActive = false;
        TestTrue(TEXT("A removed aura restores the default pose on the still-attached mount"),
            Controller->UpdateMountedActor(Entity, *Rider, *Animation) && Runtime->GetM2AnimationId() == 91);
        Aura.bActive = true;
        Controller->UpdateMountedActor(Entity, *Rider, *Animation);
        Entity.SetField(UnitField::MOUNTDISPLAYID, 0);
        TestFalse(TEXT("Clearing the display dismounts even if the aura is still present"),
            Controller->UpdateMountedActor(Entity, *Rider, *Animation));
        Animation->UpdateAnimationState(FWowMovementInfo{});
        TestEqual(TEXT("Ground locomotion replaces the mounted clip"), Runtime->GetM2AnimationId(), 0);
    };

    auto* RemoteAnimation = FWowCharacterBuilder::GetAnimationController(Remote);
    VerifyMountedAura(Local, Local->AnimationController, 1, 25870, 60424, 484, false);
    VerifyMountedAura(Remote, RemoteAnimation, 2, 25871, 55531, 484, true);
    VerifyMountedAura(Local, Local->AnimationController, 1, 2404, 458, 91, true);

    if (Remote && RemoteAnimation && RemoteAnimation->GetRuntimeModel())
    {
        auto ModelWithoutReclinedMount = MakeShared<FM2Data>(*RemoteAnimation->GetRuntimeModel());
        const int32 Removed = ModelWithoutReclinedMount->AnimationTracks.RemoveAll(
            [](const FM2AnimationData& Clip) { return Clip.AnimationId == 484; });
        if (TestTrue(TEXT("The fixture removed an original ReclinedMount clip"), Removed > 0))
        {
            RemoteAnimation->InitializeRuntime(RemoteAnimation->GetModelMesh(), ModelWithoutReclinedMount);
            VerifyMountedAura(Remote, RemoteAnimation, 2, 25871, 55531, 91, true);
        }
    }
    Controller->ClearMountedActors();
    World->DestroyWorld(false);
    GEngine->DestroyWorldContext(World);
    return true;
}
#endif
