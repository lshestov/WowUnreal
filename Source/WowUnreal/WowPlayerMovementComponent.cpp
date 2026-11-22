#include "WowPlayerMovementComponent.h"

#include "Coord/WowCoordinate.h"
#include "Formats/Dbc/DbcStore.h"
#include "WowConnectionManager.h"
#include "WowGameplayController.h"
#include "WowPlayerCharacter.h"
#include "WowWorldManager.h"
#include "CollisionQueryParams.h"
#include "Components/CapsuleComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Engine/ScopedMovementUpdate.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

DEFINE_LOG_CATEGORY_STATIC(LogWowWmoStep, Log, All);

namespace
{
    constexpr double SwimDepthFraction = 0.75;
    constexpr double SwimExitTolerance = 0.027777778 * FWowCoordinate::SCALE;
}

void UWowPlayerMovementComponent::UpdateCharacterStateBeforeMovement(float DeltaSeconds)
{
    Super::UpdateCharacterStateBeforeMovement(DeltaSeconds);
    if (!IsSwimming()) UpdateOutdoorSwimming(FDbcStore::Get());
}

void UWowPlayerMovementComponent::UpdateCharacterStateAfterMovement(float DeltaSeconds)
{
    Super::UpdateCharacterStateAfterMovement(DeltaSeconds);
    if (!IsSwimming()) UpdateOutdoorSwimming(FDbcStore::Get());
}

const FWowEntity* UWowPlayerMovementComponent::GetLocalPlayerEntity() const
{
    const auto* Controller = Cast<AWowGameplayController>(CharacterOwner->GetController());
    return Controller && Controller->ConnectionManager ?
        Controller->ConnectionManager->PacketHandler.EntityManager.GetLocalPlayer() : nullptr;
}

double UWowPlayerMovementComponent::GetSwimEntryDepth(const FDbcStore& Dbc) const
{
    double Height = CharacterOwner->GetCapsuleComponent()->GetScaledCapsuleHalfHeight() * 2.0;
    if (const auto* Player = GetLocalPlayerEntity())
    {
        const auto* Display = Dbc.CreatureDisplayInfo().GetById(Player->GetNativeDisplayId());
        const auto* Model = Display ? Dbc.CreatureModelData().GetById(Display->ModelID) : nullptr;
        if (Model && FMath::IsFinite(Model->CollisionHeight) && Model->CollisionHeight > 0.f)
        {
            // The native collision box uses the display's race/sex scale, its
            // display and model scales, and the server object's scale (at least 1).
            double ModelScale = double(Display->Scale) * Model->Scale;
            if (const auto* Extra = Dbc.CreatureDisplayInfoExtra().GetById(Display->ExtendedDisplayInfoID);
                Extra && Extra->Gender <= 1)
            {
                if (const auto* Race = Dbc.ChrRaces().GetById(Extra->Race))
                {
                    if (const auto* RaceDisplay = Dbc.CreatureDisplayInfo().GetById(Extra->Gender == 0 ? Race->MaleModelID : Race->FemaleModelID))
                        ModelScale *= RaceDisplay->Scale;
                }
            }
            if (!FMath::IsFinite(ModelScale) || ModelScale <= 0.0) ModelScale = 1.0;
            const double ObjectScale = FMath::IsFinite(Player->Scale) ? FMath::Max(1.0, double(Player->Scale)) : 1.0;
            Height = Model->CollisionHeight * ModelScale * ObjectScale * FWowCoordinate::SCALE;
        }
    }
    return Height * SwimDepthFraction;
}

bool UWowPlayerMovementComponent::CanUseOutdoorLiquid(const FWowEntity* LocalPlayer) const
{
    if (!CharacterOwner->GetController() || !CharacterOwner->IsLocallyControlled() ||
        !CharacterOwner->GetActorEnableCollision() || !CanEverSwim())
        return false;

    const auto* Controller = Cast<AWowGameplayController>(CharacterOwner->GetController());
    if (!Controller) return true;
    if (Controller->bDeferSpawnTeleport || Controller->bHasDeferredSpawn) return false;

    return !LocalPlayer || (!LocalPlayer->Movement.TransportGuid && !LocalPlayer->VehicleId &&
        !LocalPlayer->Movement.bHasActiveSpline);
}

bool UWowPlayerMovementComponent::HasLiquidClearance(const FVector& Feet, double SurfaceZ) const
{
    // Exterior water can share XY with a tunnel. A solid surface between the
    // feet and the liquid separates those two spaces.
    FCollisionQueryParams Query(SCENE_QUERY_STAT(WowOutdoorLiquidClearance), true, CharacterOwner);
    return !GetWorld()->LineTraceTestByChannel(FVector(Feet.X, Feet.Y, SurfaceZ), Feet,
        UpdatedPrimitive->GetCollisionObjectType(), Query,
        FCollisionResponseParams(UpdatedPrimitive->GetCollisionResponseToChannels()));
}

TOptional<double> UWowPlayerMovementComponent::UpdateOutdoorSwimming(const FDbcStore& Dbc)
{
    if (!HasValidData()) return {};
    const bool bWasSwimming = IsSwimming();
    if (!bWasSwimming && !IsMovingOnGround() && !IsFalling()) return {};

    if (CanUseOutdoorLiquid(GetLocalPlayerEntity()))
    {
        if (!WorldManager.IsValid())
            WorldManager = Cast<AWowWorldManager>(UGameplayStatics::GetActorOfClass(this, AWowWorldManager::StaticClass()));

        if (WorldManager.IsValid())
        {
            const auto* Capsule = CharacterOwner->GetCapsuleComponent();
            const FVector Feet = UpdatedComponent->GetComponentLocation() - FVector(0, 0, Capsule->GetScaledCapsuleHalfHeight());
            const auto SurfaceZ = WorldManager->GetOutdoorLiquidSurfaceZ(Feet);
            if (SurfaceZ)
            {
                const double EntryDepth = GetSwimEntryDepth(Dbc);
                const double Depth = *SurfaceZ - Feet.Z;
                const bool bHasDepth = bWasSwimming ? Depth >= EntryDepth - SwimExitTolerance : Depth > EntryDepth;
                if (bHasDepth && (bWasSwimming || !IsFalling() || Velocity.Z <= 0.0) && HasLiquidClearance(Feet, *SurfaceZ))
                {
                    if (!bWasSwimming)
                    {
                        Velocity.Z = 0.0;
                        Velocity = Velocity.GetClampedToMaxSize(MaxSwimSpeed);
                        SetMovementMode(MOVE_Swimming);
                    }
                    return SurfaceZ;
                }
            }
        }
    }

    if (bWasSwimming) LeaveOutdoorSwimming();
    return {};
}

void UWowPlayerMovementComponent::LeaveOutdoorSwimming()
{
    FFindFloorResult Floor;
    FindFloor(UpdatedComponent->GetComponentLocation(), Floor, false);
    if (Floor.IsWalkableFloor() && Floor.GetDistanceToFloor() <= MAX_FLOOR_DIST)
        SetMovementMode(MOVE_Walking);
    else
        SetMovementMode(MOVE_Falling);
}

void UWowPlayerMovementComponent::PhysSwimming(float DeltaSeconds, int32 Iterations)
{
    if (DeltaSeconds < MIN_TICK_TIME || !HasValidData()) return;

    const auto& Dbc = FDbcStore::Get();
    auto SurfaceZ = UpdateOutdoorSwimming(Dbc);
    const auto* Player = CastChecked<AWowPlayerCharacter>(CharacterOwner);
    const auto* Capsule = Player->GetCapsuleComponent();
    const double HalfHeight = Capsule->GetScaledCapsuleHalfHeight();
    const double EntryDepth = GetSwimEntryDepth(Dbc);

    float Remaining = DeltaSeconds;
    while (SurfaceZ && Remaining >= MIN_TICK_TIME && Iterations < MaxSimulationIterations)
    {
        ++Iterations;
        const float StepTime = GetSimulationTimeStep(Remaining, Iterations);
        Remaining -= StepTime;

        // Apply pitch to longitudinal input. Strafing stays horizontal, and
        // Space adds vertical thrust independently of camera pitch.
        {
            const FVector Forward = Player->GetActorForwardVector();
            const float Pitch = Player->GetOutdoorSwimPitch();
            const FVector Pitched = Forward * FMath::Cos(Pitch) + FVector::UpVector * FMath::Sin(Pitch);
            FVector SwimInput = Acceleration + (Pitched - Forward) * FVector::DotProduct(Acceleration, Forward);
            if (Player->HasAscendInput()) SwimInput.Z += GetMaxAcceleration();
            if (Player->HasDescendInput()) SwimInput.Z -= GetMaxAcceleration();
            const TGuardValue<FVector> SwimAcceleration(Acceleration, SwimInput.GetClampedToMaxSize(GetMaxAcceleration()));
            const TGuardValue<float> SwimInputModifier(AnalogInputModifier, ComputeAnalogInputModifier());
            CalcVelocity(StepTime, 2.0f, true, BrakingDecelerationSwimming);
        }
        Velocity = Velocity.GetClampedToMaxSize(MaxSwimSpeed);

        const FVector Start = UpdatedComponent->GetComponentLocation();
        FVector Delta = Velocity * StepTime;
        if (Delta.Z > 0.0)
            Delta.Z = FMath::Min(Delta.Z, FMath::Max(0.0, *SurfaceZ + HalfHeight - EntryDepth - Start.Z));

        bJustTeleported = false;
        const FQuat Rotation = UpdatedComponent->GetComponentQuat();
        FHitResult Hit(1.f);
        SafeMoveUpdatedComponent(Delta, Rotation, true, Hit);
        if (Hit.IsValidBlockingHit())
        {
            HandleImpact(Hit, StepTime, Delta);
            if (!HasValidData() || !IsSwimming()) return;
            SlideAlongSurface(Delta, 1.0f - Hit.Time, Hit.Normal, Hit, true);
        }
        if (!HasValidData() || !IsSwimming()) return;

        if (!bJustTeleported)
            Velocity = ((UpdatedComponent->GetComponentLocation() - Start) / StepTime).GetClampedToMaxSize(MaxSwimSpeed);
        SurfaceZ = UpdateOutdoorSwimming(Dbc);
    }

    if (Remaining >= MIN_TICK_TIME && !IsSwimming()) StartNewPhysics(Remaining, Iterations);
}

bool UWowPlayerMovementComponent::StepUp(const FVector& Gravity, const FVector& Delta, const FHitResult& Hit,
    FStepDownResult* OutStepDownResult)
{
    const bool bLogStair = FParse::Param(FCommandLine::Get(), TEXT("WowStairDiagnostics"));
    const bool bRegularStep = Super::StepUp(Gravity, Delta, Hit, OutStepDownResult);
    if (bRegularStep)
        return true;

    UPrimitiveComponent* Surface = Hit.GetComponent();
    const FVector Up = -Gravity;
    const FVector Forward = FVector::VectorPlaneProject(Delta, Up).GetSafeNormal();
    UE_CLOG(bLogStair, LogWowWmoStep, Display,
        TEXT("Rejected ordinary step: capsule=%s delta=%s gravity=%s impact=%s normal=%s surface=%s tagged=%d grounded=%d canStep=%d currentFloor=%d walkableImpact=%d"),
        *UpdatedComponent->GetComponentLocation().ToString(), *Delta.ToString(), *Gravity.ToString(), *Hit.ImpactPoint.ToString(),
        *Hit.ImpactNormal.ToString(), *GetNameSafe(Surface), Surface && Surface->ComponentHasTag(TEXT("WowWmoCollision")),
        IsMovingOnGround(), CanStepUp(Hit), CurrentFloor.IsWalkableFloor(), IsWalkable(Hit));
    if (!Surface || !Surface->ComponentHasTag(TEXT("WowWmoCollision")) || !IsMovingOnGround()
        || !CanStepUp(Hit) || !CurrentFloor.IsWalkableFloor() || Forward.IsNearlyZero()
        || FVector::DotProduct(Hit.ImpactNormal, Up) <= KINDA_SMALL_NUMBER || IsWalkable(Hit))
        return false;

    // A short WMO stair proxy can be steeper than the walkable floor angle. A
    // per-frame step stops on the proxy before reaching its walkable landing.
    const float Reach = CharacterOwner->GetCapsuleComponent()->GetScaledCapsuleRadius() * 2.0f;
    const FVector Feet = UpdatedComponent->GetComponentLocation()
        - Up * CharacterOwner->GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
    const FVector Ahead = Feet + Forward * Reach;
    const double FloorOffset = FMath::Min(0.0, FVector::DotProduct(CurrentFloor.HitResult.ImpactPoint - Feet, Up));
    const FVector Base = Ahead + Up * FloorOffset;
    FCollisionQueryParams Query(SCENE_QUERY_STAT(WowWmoStairLanding), true, CharacterOwner);
    FHitResult Landing;
    const bool bLandingHit = GetWorld()->LineTraceSingleByChannel(Landing, Base + Up * MaxStepHeight, Base,
        UpdatedPrimitive->GetCollisionObjectType(), Query);
    UE_CLOG(bLogStair, LogWowWmoStep, Display, TEXT("Landing ray %s to %s hit=%d point=%s normal=%s walkable=%d"),
        *(Base + Up * MaxStepHeight).ToString(), *Base.ToString(), bLandingHit,
        *Landing.ImpactPoint.ToString(), *Landing.ImpactNormal.ToString(), IsWalkable(Landing));
    if (!bLandingHit || Landing.GetComponent() != Surface || !IsWalkable(Landing))
        return false;

    const double Rise = FVector::DotProduct(Landing.ImpactPoint - Base, Up);
    if (Rise <= MAX_FLOOR_DIST || Rise > MaxStepHeight)
        return false;

    // The ordinary step also validates the steep impact against its original
    // per-frame step geometry. Use the verified landing and sweep the full
    // capsule in each direction before committing the move.
    FScopedMovementUpdate Step(UpdatedComponent, EScopedUpdate::DeferredUpdates);
    const FQuat Rotation = UpdatedComponent->GetComponentQuat();
    const FVector Lift = Up * (Rise + MAX_FLOOR_DIST);
    FHitResult Sweep;
    MoveUpdatedComponent(Lift, Rotation, true, &Sweep);
    UE_CLOG(bLogStair, LogWowWmoStep, Display, TEXT("Lift %s blocked=%d penetration=%d by %s"),
        *Lift.ToString(), Sweep.bBlockingHit, Sweep.bStartPenetrating, *GetNameSafe(Sweep.GetComponent()));
    if (!Sweep.bBlockingHit)
    {
        MoveUpdatedComponent(Forward * Reach, Rotation, true, &Sweep);
        UE_CLOG(bLogStair, LogWowWmoStep, Display, TEXT("Forward %s blocked=%d penetration=%d by %s"),
            *(Forward * Reach).ToString(), Sweep.bBlockingHit, Sweep.bStartPenetrating, *GetNameSafe(Sweep.GetComponent()));
    }
    if (!Sweep.bBlockingHit)
    {
        MoveUpdatedComponent(-Lift, Rotation, true, &Sweep);
        UE_CLOG(bLogStair, LogWowWmoStep, Display, TEXT("Down blocked=%d penetration=%d by %s point=%s normal=%s walkable=%d"),
            Sweep.bBlockingHit, Sweep.bStartPenetrating, *GetNameSafe(Sweep.GetComponent()),
            *Sweep.ImpactPoint.ToString(), *Sweep.ImpactNormal.ToString(), IsWalkable(Sweep));
        if (Sweep.GetComponent() == Surface && IsWalkable(Sweep))
        {
            FFindFloorResult Floor;
            FindFloor(UpdatedComponent->GetComponentLocation(), Floor, false, &Sweep);
            UE_CLOG(bLogStair, LogWowWmoStep, Display, TEXT("Result floor walkable=%d distance=%f"),
                Floor.IsWalkableFloor(), Floor.GetDistanceToFloor());
            if (Floor.IsWalkableFloor())
            {
                if (OutStepDownResult)
                {
                    OutStepDownResult->FloorResult = Floor;
                    OutStepDownResult->bComputedFloor = true;
                }
                bJustTeleported = true;
                return true;
            }
        }
    }
    Step.RevertMove();
    return false;
}
