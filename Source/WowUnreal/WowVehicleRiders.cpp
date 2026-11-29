#include "WowGameplayController.h"

#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Coord/WowCoordinate.h"
#include "Formats/Dbc/DbcStore.h"
#include "Formats/M2Types.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "WowAnimationController.h"
#include "WowCharacterBuilder.h"
#include "WowConnectionManager.h"
#include "WowM2AnimInstance.h"
#include "WowPlayerCharacter.h"

DEFINE_LOG_CATEGORY_STATIC(LogWowVehicleRider, Log, All);

namespace
{
constexpr uint32 RiderAnimations = 0x2;
constexpr uint32 VehicleRideAnimations = 0x00020000;
constexpr int32 NoRideAnimation = 506;

bool IsVehicleRiderAuditEnabled()
{
    static const bool bEnabled = FParse::Param(FCommandLine::Get(), TEXT("WowPacketAudit"));
    return bEnabled;
}

uint32 SeatModelAttachment(int32 SeatAttachment)
{
    // VehicleSeat indices are translated before resolving M2 attachments.
    constexpr uint32 Attachments[] = {20, 34, 19, 21, 22, 17, 23, 24, 25, 15, 16, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 0};
    return SeatAttachment >= 0 && SeatAttachment < UE_ARRAY_COUNT(Attachments) ? Attachments[SeatAttachment] : MAX_uint32;
}

double VehicleRiderCapsuleHalfHeight(const AActor* Actor)
{
    const auto* Character = Cast<ACharacter>(Actor);
    return Character ? Character->GetCapsuleComponent()->GetScaledCapsuleHalfHeight() : 0.;
}

bool PlayRidePose(UWowAnimationController& Animation, int32 Id)
{
    if (Id < 0 || Id >= NoRideAnimation) return false;
    if (auto* Runtime = Animation.GetRuntimeInstance()) return Runtime->PlayM2Animation(Id, true);
    return Id <= MAX_uint8 && Animation.PlayStandPose(static_cast<EWowAnimId>(Id));
}
}

void AWowGameplayController::ClearVehicleRiderPresentation(uint64 Guid)
{
    FVehicleRiderPresentation Previous;
    if (!VehicleRiderPresentations.RemoveAndCopyValue(Guid, Previous)) return;
    if (auto* Animation = Previous.SeatAnimation.Get()) Animation->ClearM2KeyBoneLoop(Guid);
    auto* Mesh = Previous.RiderMesh.Get();
    auto* GroundParent = Previous.GroundParent.Get();
    if (!Mesh || !GroundParent || (Mesh->GetAttachParent() && Mesh->GetAttachParent() != Previous.SeatMesh.Get())) return;
    if (Mesh->AttachToComponent(GroundParent, FAttachmentTransformRules::KeepRelativeTransform, Previous.GroundSocket))
    {
        Previous.GroundTransform.AddToTranslation(FVector(0, 0, Previous.CapsuleHalfHeight - VehicleRiderCapsuleHalfHeight(Mesh->GetOwner())));
        Mesh->SetRelativeTransform(Previous.GroundTransform);
    }
}

bool AWowGameplayController::UpdateVehicleRiderPresentation(const FWowEntity& Rider, const FWowEntity& Vehicle,
    AActor& Actor, UWowAnimationController& Animation)
{
    const auto* Seat = FDbcStore::Get().MapUi().Seat(Vehicle.VehicleId, Rider.Movement.TransportSeat);
    auto* RiderMesh = Animation.GetModelMesh();
    if (!Seat || !RiderMesh || !RiderMesh->GetSkeletalMeshAsset())
    {
        ClearVehicleRiderPresentation(Rider.Guid);
        return false;
    }

    AActor* VehicleActor = nullptr;
    const FMountedActor* MountedDriver = nullptr;
    if (Vehicle.IsPlayer() && Vehicle.GetField(UnitField::MOUNTDISPLAYID))
    {
        MountedDriver = MountedActors.Find(Vehicle.Guid);
        if (MountedDriver) VehicleActor = MountedDriver->Actor.Get();
    }
    else if (Vehicle.Guid == ConnectionManager->PacketHandler.EntityManager.LocalPlayerGuid) VehicleActor = GetPawn();
    else if (const auto* ActorPtr = SpawnedEntityActors.Find(Vehicle.Guid)) VehicleActor = ActorPtr->Get();

    const auto* VehicleAnimation = FWowCharacterBuilder::GetAnimationController(VehicleActor);
    auto* VehicleMesh = VehicleAnimation ? VehicleAnimation->GetModelMesh() : nullptr;
    const auto Model = VehicleAnimation ? VehicleAnimation->GetRuntimeModel() : nullptr;
    const uint32 AttachmentId = SeatModelAttachment(Seat->Attachment);
    const auto Attachment = static_cast<FWowEquipmentManager::EAttachmentPoint>(AttachmentId);
    FName Bone;
    if (Model && VehicleMesh && VehicleMesh != RiderMesh && AttachmentId != MAX_uint32 &&
        Model->Attachments.ContainsByPredicate([AttachmentId](const FM2Attachment& Point) { return Point.Id == AttachmentId && Point.Bone >= 0; }))
        Bone = FWowEquipmentManager::GetAttachmentBoneName(*Model, Attachment);
    if (!Bone.IsNone() && VehicleMesh->GetBoneIndex(Bone) == INDEX_NONE) Bone = NAME_None;

    auto* Presentation = VehicleRiderPresentations.Find(Rider.Guid);
    if (Presentation && (Presentation->RiderMesh.Get() != RiderMesh || Presentation->SeatMesh.Get() != VehicleMesh || Bone.IsNone()))
    {
        ClearVehicleRiderPresentation(Rider.Guid);
        Presentation = nullptr;
    }
    if (!Bone.IsNone() && RiderMesh->GetAttachParent() &&
        (RiderMesh->GetAttachParent() != VehicleMesh || RiderMesh->GetAttachSocketName() != Bone))
    {
        FVehicleRiderPresentation Grounded;
        if (Presentation) Grounded = *Presentation;
        else
        {
            Grounded.RiderMesh = RiderMesh;
            Grounded.SeatMesh = VehicleMesh;
            Grounded.GroundParent = RiderMesh->GetAttachParent();
            Grounded.GroundSocket = RiderMesh->GetAttachSocketName();
            Grounded.GroundTransform = RiderMesh->GetRelativeTransform();
            Grounded.CapsuleHalfHeight = VehicleRiderCapsuleHalfHeight(&Actor);
        }
        if (RiderMesh->AttachToComponent(VehicleMesh, FAttachmentTransformRules::KeepRelativeTransform, Bone))
        {
            Grounded.ReportPoseAt = IsVehicleRiderAuditEnabled() ? FPlatformTime::Seconds() + 0.25 : 0.;
            Presentation = &VehicleRiderPresentations.Add(Rider.Guid, MoveTemp(Grounded));
            if (IsVehicleRiderAuditEnabled())
                UE_LOG(LogWowVehicleRider, Log, TEXT("vehicle-seat-visual kit=%u seat=%d attachment=%u ride=%d local=%d"),
                    Vehicle.VehicleId, Rider.Movement.TransportSeat, AttachmentId, Seat->RideLoop, Cast<AWowPlayerCharacter>(&Actor) ? 1 : 0);
        }
    }

    if (Presentation && !Bone.IsNone() && RiderMesh->GetAttachParent() == VehicleMesh && RiderMesh->GetAttachSocketName() == Bone)
    {
        auto* BaseRuntime = VehicleAnimation->GetRuntimeInstance();
        if (auto* Previous = Presentation->SeatAnimation.Get(); Previous && Previous != BaseRuntime)
            Previous->ClearM2KeyBoneLoop(Rider.Guid);
        Presentation->SeatAnimation.Reset();
        if (BaseRuntime)
        {
            if ((Seat->Flags & VehicleRideAnimations) && Seat->VehicleRideLoop >= 0 && Seat->VehicleRideLoop < NoRideAnimation &&
                BaseRuntime->SetM2KeyBoneLoop(Rider.Guid, Seat->VehicleAnimationBone, Seat->VehicleRideLoop))
                Presentation->SeatAnimation = BaseRuntime;
            else BaseRuntime->ClearM2KeyBoneLoop(Rider.Guid);
        }
        const auto* GroundParent = Presentation->GroundParent.Get();
        const FVector GroundScale = GroundParent ? GroundParent->GetSocketTransform(Presentation->GroundSocket, RTS_World).GetScale3D() : FVector::OneVector;
        const FVector SeatScale = VehicleMesh->GetSocketTransform(Bone, RTS_World).GetScale3D();
        const FVector Scale = Presentation->GroundTransform.GetScale3D() * GroundScale * FTransform::GetSafeScaleReciprocal(SeatScale);
        const FVector Offset = FWowEquipmentManager::GetAttachmentOffset(*Model, Attachment) +
            FVector(Seat->AttachmentOffset.Y, Seat->AttachmentOffset.X, Seat->AttachmentOffset.Z) * FWowCoordinate::SCALE;
        // M2's X/Y basis exchange reverses the signed rotations when mapped to UE.
        const FQuat Rotation = FQuat(FVector::UpVector, Seat->PassengerYaw - Rider.Movement.TransportOrientation)
            * FQuat(FVector::RightVector, -Seat->PassengerRoll) * FQuat(FVector::ForwardVector, -Seat->PassengerPitch);
        if (!Offset.ContainsNaN() && !Rotation.ContainsNaN()) RiderMesh->SetRelativeTransform(FTransform(Rotation, Offset, Scale));

        if (Presentation->ReportPoseAt && FPlatformTime::Seconds() >= Presentation->ReportPoseAt)
        {
            Presentation->ReportPoseAt = 0.;
            const FVector RiderPosition = FWowCoordinate::UEToWow(RiderMesh->GetComponentLocation());
            const auto* DriverMesh = MountedDriver ? MountedDriver->RiderMesh.Get() : nullptr;
            const FVector DriverPosition = DriverMesh ? FWowCoordinate::UEToWow(DriverMesh->GetComponentLocation()) : Vehicle.Movement.Position;
            const FVector Local = VehicleMesh->GetComponentTransform().InverseTransformPosition(RiderMesh->GetComponentLocation()) / FWowCoordinate::SCALE;
            const int32 BaseLoop = Presentation->SeatAnimation.IsValid() ? Seat->VehicleRideLoop : INDEX_NONE;
            UE_LOG(LogWowVehicleRider, Log, TEXT("vehicle-seat-world kit=%u seat=%d attachment=%u base-loop=%d rider=(%.3f,%.3f,%.3f) driver=(%.3f,%.3f,%.3f) model=(%.3f,%.3f,%.3f) up-z=%.3f"),
                Vehicle.VehicleId, Rider.Movement.TransportSeat, AttachmentId, BaseLoop, RiderPosition.X, RiderPosition.Y, RiderPosition.Z,
                DriverPosition.X, DriverPosition.Y, DriverPosition.Z, Local.X, Local.Y, Local.Z, RiderMesh->GetUpVector().Z);
        }
    }

    return (Seat->Flags & RiderAnimations) != 0 && PlayRidePose(Animation, Seat->RideLoop);
}
