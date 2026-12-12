#include "WowGameplayController.h"
#include "Components/CapsuleComponent.h"
#include "Coord/WowCoordinate.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "WowConnectionManager.h"
#include "WowOpcodes.h"
#include "WowPlayerCharacter.h"

namespace
{
void ApplyControlledUnitPose(AWowPlayerCharacter& MovingPawn, const FWowMovementInfo& Move)
{
    const FVector Feet = FWowCoordinate::WowToUE(Move.Position);
    const FVector Center = Feet + FVector(0, 0, MovingPawn.GetCapsuleComponent()->GetScaledCapsuleHalfHeight());
    const FRotator Facing(0, -FMath::RadiansToDegrees(Move.Orientation), 0);
    MovingPawn.SetActorLocationAndRotation(Center, Facing, false, nullptr, ETeleportType::TeleportPhysics);
}
}

void AWowGameplayController::ClearControlledUnitMovement(bool bNotifyRealm)
{
    if (!ControlledUnitGuid) return;
    if (auto* Hunter = Cast<AWowPlayerCharacter>(GetPawn()))
        Hunter->SetControlledUnitMovement(nullptr);
    SetControlRotation(PlayerCameraRotationBeforeControl);
    if (auto* MovingPawn = ControlledUnitMover.Get()) MovingPawn->Destroy();
    ControlledUnitMover.Reset();
    ControlledUnitGuid = 0;
    bControlledUnitInputAllowed = false;
    LastSentMovementFlags = 0;
    LastMovementPacketTime = 0;
    if (bNotifyRealm && ConnectionManager)
        ConnectionManager->SendRawPacket(WowOpcode::CMSG_FAR_SIGHT, {0});
}

void AWowGameplayController::UpdateControlledUnitMovement()
{
    auto* Hunter = Cast<AWowPlayerCharacter>(GetPawn());
    if (!Hunter || !ConnectionManager || ConnectionManager->GetState() != EWowSessionState::WorldInGame)
    {
        ClearControlledUnitMovement(false);
        return;
    }
    auto& Packets = ConnectionManager->PacketHandler;
    const auto* LocalPlayer = Packets.EntityManager.GetLocalPlayer();
    const uint64 ViewGuid = LocalPlayer ? LocalPlayer->GetField64(PlayerField::FARSIGHT) : 0;
    const auto* Unit = ViewGuid ? Packets.EntityManager.FindUnit(ViewGuid) : nullptr;
    auto* Visual = SpawnedEntityActors.FindRef(ViewGuid).Get();
    const bool bActive = ViewGuid && Packets.GetActiveMover() == ViewGuid;
    if (ControlledUnitGuid && (ControlledUnitGuid != ViewGuid || !Unit || !IsValid(Visual) || !ControlledUnitMover.IsValid()))
        ClearControlledUnitMovement(true);
    if (!Unit || !IsValid(Visual) || !LocalPlayer || ViewGuid == LocalPlayer->Guid || Unit->VehicleId || Packets.GetRiddenVehicle(LocalPlayer)) return;
    const bool bPossessed = LocalPlayer->GetField64(UnitField::CHARM) == ViewGuid ||
        Unit->GetField64(UnitField::CHARMEDBY) == LocalPlayer->Guid;
    if (!ControlledUnitGuid && (!bPossessed || Unit->Movement.Position.ContainsNaN())) return;

    if (!ControlledUnitGuid && bActive && bHasServerPosition && !bDeferSpawnTeleport && !bHasDeferredSpawn)
    {
        FActorSpawnParameters Parameters;
        Parameters.Owner = Hunter;
        Parameters.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
        auto* MovingPawn = GetWorld()->SpawnActor<AWowPlayerCharacter>(AWowPlayerCharacter::StaticClass(),
            FTransform(FWowCoordinate::WowToUE(Unit->Movement.Position)), Parameters);
        if (!MovingPawn) return;
        MovingPawn->SetActorHiddenInGame(true);
        auto* Movement = MovingPawn->GetCharacterMovement();
        Movement->bRunPhysicsWithNoController = true;
        const float Radius = FMath::Clamp(Unit->GetFieldFloat(UnitField::BOUNDINGRADIUS) * FWowCoordinate::SCALE, 12.f, 100.f);
        MovingPawn->GetCapsuleComponent()->SetCapsuleSize(Radius, FMath::Max(Radius, 50.f));
        MovingPawn->GetCapsuleComponent()->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
        MovingPawn->GetCapsuleComponent()->SetCollisionResponseToChannel(ECC_Visibility, ECR_Ignore);
        ApplyControlledUnitPose(*MovingPawn, Unit->Movement);
        // The unpossessed pawn has already spawned. Initialize physics at its authoritative feet position.
        Movement->SetDefaultMovementMode();
        ControlledUnitMover = MovingPawn;
        ControlledUnitGuid = ViewGuid;
        Hunter->SetRealmInputAllowed(false);
        Hunter->SetControlledUnitMovement(MovingPawn);
        PlayerCameraRotationBeforeControl = GetControlRotation();
        SetControlRotation(FRotator(PlayerCameraRotationBeforeControl.Pitch, MovingPawn->GetActorRotation().Yaw, 0));
        LastSentMovementFlags = 0;
        LastMovementPacketTime = 0;
        ConnectionManager->SendRawPacket(WowOpcode::CMSG_FAR_SIGHT, {1});
    }

    auto* MovingPawn = ControlledUnitMover.Get();
    if (!MovingPawn) return;
    const auto& Move = Unit->Movement;
    if (bControlledUnitInputAllowed != bActive)
    {
        bControlledUnitInputAllowed = bActive;
        MovingPawn->SetRealmInputAllowed(bActive);
    }
    MovingPawn->ApplyServerSpeeds(Move.RunSpeed, Move.WalkSpeed, Move.RunBackSpeed, Move.SwimSpeed, Move.SwimBackSpeed,
        Move.FlightSpeed, Move.FlightBackSpeed, Move.TurnRate, Move.PitchRate);
    MovingPawn->SetServerMovementRooted((Move.MoveFlags & WowMovementFlags::ROOT) || (Unit->GetField(UnitField::FLAGS) & 4u));
    if (!bActive || Move.bHasActiveSpline || MovingPawn->IsServerSplineMovement())
        ApplyControlledUnitPose(*MovingPawn, Move);
    MovingPawn->SetServerSplineMovement(Move.bHasActiveSpline);

    if (bActive && !Move.bHasActiveSpline)
    {
        if (IsInputKeyDown(EKeys::RightMouseButton) && !MovingPawn->IsMoveInputIgnored())
            MovingPawn->SetActorRotation(FRotator(0, GetControlRotation().Yaw, 0));
        const double FeetZ = MovingPawn->GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
        const FVector Feet = MovingPawn->GetActorLocation() - FVector(0, 0, FeetZ);
        Visual->SetActorLocationAndRotation(Feet + FVector(0, 0, NpcGroundOffsets.FindRef(ViewGuid)), MovingPawn->GetActorRotation());
    }
    Hunter->UpdateControlledUnitCamera();
}
