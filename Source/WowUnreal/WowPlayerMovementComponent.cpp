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
#include "ProceduralMeshComponent.h"

DEFINE_LOG_CATEGORY_STATIC(LogWowWmoStep, Log, All);
DEFINE_LOG_CATEGORY_STATIC(LogWowSurfaceMovement, Log, All);

namespace
{
    constexpr double SwimDepthFraction = 0.75;
    constexpr double SwimExitTolerance = 0.027777778 * FWowCoordinate::SCALE;
    constexpr double SlowFallTerminalSpeed = 7.0 * FWowCoordinate::SCALE;
    constexpr double NormalFallTerminalSpeed = 60.148003 * FWowCoordinate::SCALE;
    constexpr double HoverAdjustmentSpeed = 3.5 * FWowCoordinate::SCALE;
    constexpr uint8 SurfaceMovementMode = 1;

    void LogSurfaceSupport(bool bSupported, uint32 Flags, double FeetZ)
    {
        static const bool bAudit = FParse::Param(FCommandLine::Get(), TEXT("WowPacketAudit"));
        UE_CLOG(bAudit, LogWowSurfaceMovement, Log, TEXT("surface movement supported=%d flags=0x%08X feetZ=%.2f"),
            bSupported, Flags, FeetZ);
    }
}

void UWowPlayerMovementComponent::SetServerSurfaceEffects(uint32 Flags, float HoverHeight)
{
    using namespace WowMovementFlags;
    SurfaceEffects = Flags & WowMovementFlags::SurfaceEffects;
    HoverHeightCm = FMath::IsFinite(HoverHeight) && HoverHeight >= 0.0f ? HoverHeight * FWowCoordinate::SCALE : FWowCoordinate::SCALE;
    if (IsFalling() && (SurfaceEffects & SAFE_FALL)) Velocity.Z = FMath::Max(Velocity.Z, -SlowFallTerminalSpeed);
    if (IsSurfaceMovement() && !(SurfaceEffects & (WATER_WALK | HOVER)))
    {
        const double FeetZ = UpdatedComponent->GetComponentLocation().Z - CharacterOwner->GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
        LeaveOutdoorSwimming();
        LogSurfaceSupport(false, SurfaceEffects, FeetZ);
    }
}

bool UWowPlayerMovementComponent::IsSurfaceMovement() const
{
    return MovementMode == MOVE_Custom && CustomMovementMode == SurfaceMovementMode;
}

bool UWowPlayerMovementComponent::IsMovingOnGround() const
{
    return IsSurfaceMovement() || Super::IsMovingOnGround();
}

bool UWowPlayerMovementComponent::DoJump(bool bReplayingMoves, float DeltaTime)
{
    const bool bFromGround = IsMovingOnGround();
    if (!Super::DoJump(bReplayingMoves, DeltaTime)) return false;
    if (bFromGround) GroundJumpTime = 0.0;
    return true;
}

float UWowPlayerMovementComponent::GetGravityZ() const
{
    if (GroundJumpTime.IsSet() && GravityScale > 0.0f)
        return -GroundJumpGravity * FWowCoordinate::SCALE;
    return Super::GetGravityZ();
}

void UWowPlayerMovementComponent::OnMovementModeChanged(EMovementMode PreviousMovementMode, uint8 PreviousCustomMode)
{
    if (!IsFalling()) ClearGroundJump();
    Super::OnMovementModeChanged(PreviousMovementMode, PreviousCustomMode);
}

float UWowPlayerMovementComponent::GetMaxSpeed() const
{
    return IsSurfaceMovement() ? MaxWalkSpeed : Super::GetMaxSpeed();
}

void UWowPlayerMovementComponent::SetBase(UPrimitiveComponent* NewBase, FName BoneName, bool bNotifyActor)
{
    const auto* Controller = CharacterOwner ? Cast<AWowGameplayController>(CharacterOwner->GetController()) : nullptr;
    // Wrath keeps the transport reference during a jump within the ship's collision volume.
    // Follow UE's moving base in the air while its surface remains below the capsule.
    bStayBasedInAir = NewBase && Controller && Controller->GetTransportSurfaceGuid(NewBase->GetOwner());
    Super::SetBase(NewBase, BoneName, bNotifyActor);
}

FRotator UWowPlayerMovementComponent::ComputeOrientToMovementRotation(const FRotator& CurrentRotation,
    float DeltaTime, FRotator& DeltaRotation) const
{
    if (!IsFlying()) return Super::ComputeOrientToMovementRotation(CurrentRotation, DeltaTime, DeltaRotation);

    // Space and descend add vertical thrust independently of the mover's facing.
    const FVector HorizontalAcceleration(Acceleration.X, Acceleration.Y, 0.0);
    if (!HorizontalAcceleration.IsNearlyZero()) return HorizontalAcceleration.Rotation();
    if (bHasRequestedVelocity)
    {
        const FVector HorizontalRequest(RequestedVelocity.X, RequestedVelocity.Y, 0.0);
        if (!HorizontalRequest.IsNearlyZero()) return HorizontalRequest.Rotation();
    }
    return FRotator(0.0, CurrentRotation.Yaw, 0.0);
}

bool UWowPlayerMovementComponent::ShouldRemainVertical() const
{
    return IsFlying() || Super::ShouldRemainVertical();
}

void UWowPlayerMovementComponent::CalcVelocity(float DeltaTime, float Friction, bool bFluid, float BrakingDeceleration)
{
    const auto* Player = IsFlying() ? Cast<AWowPlayerCharacter>(CharacterOwner) : nullptr;
    if (Player && Player->IsPlayerFlying() && DeltaTime >= MIN_TICK_TIME && HasValidData() && !bHasRequestedVelocity
        && !HasAnimRootMotion() && !CurrentRootMotion.HasOverrideVelocity() && !CurrentRootMotion.HasAdditiveVelocity())
    {
        // 12340 applies the current flight speed to input immediately. With explicit ascent or
        // descent, a nonzero planar direction shares speed equally with the vertical direction.
        FVector Direction = Acceleration.GetSafeNormal();
        const int32 Vertical = int32(Player->HasAscendInput()) - int32(Player->HasDescendInput());
        if (Vertical && !Direction.IsNearlyZero())
            Direction = (Direction.GetSafeNormal2D() + FVector::UpVector * Vertical).GetSafeNormal();
        Velocity = Direction * (GetMaxSpeed() * ComputeAnalogInputModifier());
        return;
    }
    Super::CalcVelocity(DeltaTime, Friction, bFluid, BrakingDeceleration);
}

FVector UWowPlayerMovementComponent::NewFallVelocity(const FVector& InitialVelocity, const FVector& Gravity, float DeltaTime) const
{
    if (DeltaTime <= 0.0f) return InitialVelocity;
    const FVector NextVelocity = InitialVelocity + Gravity * DeltaTime;
    const FVector Down = Gravity.GetSafeNormal();
    const double Terminal = SurfaceEffects & WowMovementFlags::SAFE_FALL ? SlowFallTerminalSpeed : NormalFallTerminalSpeed;
    return NextVelocity - Down * FMath::Max(0.0, FVector::DotProduct(NextVelocity, Down) - Terminal);
}

void UWowPlayerMovementComponent::UpdateCharacterStateBeforeMovement(float DeltaSeconds)
{
    Super::UpdateCharacterStateBeforeMovement(DeltaSeconds);
    if (!HasValidData()) return;
    FeetBeforeMovementZ = UpdatedComponent->GetComponentLocation().Z - CharacterOwner->GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
    UpdateSurfaceMovement(FeetBeforeMovementZ, 0.0f);
    if (!IsSwimming() && !IsSurfaceMovement()) UpdateOutdoorSwimming(FDbcStore::Get());
}

namespace
{
// Some monuments are open underneath. Require an odd number of crossings
// in all four horizontal directions, not just a point inside a bounding box.
bool InsideObjectShell(UProceduralMeshComponent& Body, const FVector& Center)
{
    if (!Body.Bounds.GetBox().IsInside(Center)) return false;
    const auto* Section = Body.GetProcMeshSection(0);
    if (!Section) return false;
    const auto& Transform = Body.GetComponentTransform();
    const auto& Indices = Section->ProcIndexBuffer;
    const auto& Vertices = Section->ProcVertexBuffer;
    const FVector Start = Transform.InverseTransformPosition(Center);
    for (const FVector& Axis : {FVector::ForwardVector, -FVector::ForwardVector, FVector::RightVector, -FVector::RightVector})
    {
        const FVector End = Transform.InverseTransformPosition(Center + Axis * (2 * Body.Bounds.SphereRadius + 1));
        TArray<double, TInlineAllocator<8>> Crossings;
        for (int32 I = 0; I + 2 < Indices.Num(); I += 3)
        {
            FVector Point, Normal;
            if (!FMath::SegmentTriangleIntersection(Start, End, Vertices[Indices[I]].Position,
                Vertices[Indices[I+1]].Position, Vertices[Indices[I+2]].Position, Point, Normal)) continue;
            const double Distance = FVector::Distance(Point, Start);
            // Count a shared edge once.
            if (!Crossings.ContainsByPredicate([Distance](double D) { return FMath::Abs(D-Distance) < 0.01; }))
                Crossings.Add(Distance);
        }
        if (Crossings.Num() % 2 == 0) return false;
    }
    return true;
}

bool OccupiesObjectShell(UProceduralMeshComponent& Body, const UCapsuleComponent& Capsule)
{
    const FVector Center = Capsule.GetComponentLocation();
    return Body.Bounds.GetBox().Intersect(Capsule.Bounds.GetBox()) &&
        (InsideObjectShell(Body, Center) || Body.OverlapComponent(Center, Capsule.GetComponentQuat(), Capsule.GetCollisionShape()));
}
}

bool UWowPlayerMovementComponent::IsAtPendingTeleport() const
{
    return ArrivalDeadline > 0 && HasValidData() && WorldManager.IsValid() &&
        UpdatedComponent->GetComponentLocation().Equals(ArrivalCenter, 1.) &&
        FPlatformTime::Seconds() < ArrivalDeadline;
}

bool UWowPlayerMovementComponent::IsWaitingForTeleportGround() const
{
    return (IsMovingOnGround() || IsFalling()) && IsAtPendingTeleport();
}

void UWowPlayerMovementComponent::PerformMovement(float DeltaTime)
{
    if (ArrivalDeadline > 0)
    {
        // A same-map transfer can reach an unloaded tile. The first ADT
        // collision may be the ground underneath a tunnel or bridge. Allow
        // physics to resume as soon as the requested level has support.
        // Preserve the destination while stationary in flight. Moving away by
        // flight remains possible and clears the pending point on the next tick.
        if (IsFlying() && IsAtPendingTeleport())
        {
            Super::PerformMovement(DeltaTime);
            return;
        }
        if (IsWaitingForTeleportGround())
        {
            const FVector Feet = ArrivalCenter - FVector::UpVector * CharacterOwner->GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
            const FVector Step = FVector::UpVector * MaxStepHeight;
            FHitResult Floor;
            const bool bSupported = GetWorld()->LineTraceSingleByChannel(Floor, Feet + Step, Feet - Step, ECC_Pawn,
                FCollisionQueryParams(SCENE_QUERY_STAT(WowArrivalFloor), false, CharacterOwner)) && IsWalkable(Floor);
            const auto* Gameplay = Cast<AWowGameplayController>(CharacterOwner->GetController());
            if (!bSupported && (WorldManager->IsGroundSupportStreamingAt(Feet, MaxStepHeight) ||
                (Gameplay && Gameplay->IsTransportFloorPending(Feet, MaxStepHeight)))) return;
            UE_LOG(LogWowWmoStep, Log, TEXT("Ground transfer support=%s"), *GetNameSafe(Floor.GetComponent()));
        }
        ArrivalDeadline = 0;
        bForceNextFloorCheck = true;
    }
    Super::PerformMovement(DeltaTime);
}

void UWowPlayerMovementComponent::CheckTeleportEnclosure(const TMap<uint64, TObjectPtr<AActor>>& Entities, bool bWaitForGroundSupport)
{
    auto* Capsule = CharacterOwner->GetCapsuleComponent();
    for (const auto& Exit : ObjectExits)
        if (auto* Body = Exit.Get()) Capsule->IgnoreComponentWhenMoving(Body, false);
    ObjectExits.Reset();
    // The object's update and collision geometry can arrive after world entry.
    // Only the server placement can arm an escape for a newly loaded body.
    EnclosureArrivalCenter = Capsule->GetComponentLocation();
    ArrivalDeadline = 0;
    if (bWaitForGroundSupport)
    {
        CacheOutdoorLiquidManager();
        const FVector Feet = Capsule->GetComponentLocation() - FVector::UpVector * Capsule->GetScaledCapsuleHalfHeight();
        const auto* Gameplay = Cast<AWowGameplayController>(CharacterOwner->GetController());
        if (WorldManager.IsValid() && (WorldManager->IsGroundSupportStreamingAt(Feet, MaxStepHeight) ||
            (Gameplay && Gameplay->IsTransportFloorPending(Feet, MaxStepHeight))))
        {
            ArrivalCenter = Capsule->GetComponentLocation();
            ArrivalDeadline = FPlatformTime::Seconds() + 5.;
            CurrentFloor.Clear();
            UE_LOG(LogWowWmoStep, Log, TEXT("Ground transfer waiting for local collision at %s mode=%u"),
                *Feet.ToString(), uint32(MovementMode.GetValue()));
        }
    }
    for (const auto& Pair : Entities)
    {
        AActor* Object = Pair.Value.Get();
        if (!IsValid(Object)) continue;
        if (auto* Shell = FindObjectFast<UProceduralMeshComponent>(Object, TEXT("WowGameObjectCollision")))
            CheckArrivingGameObject(*Shell);
    }
}

bool UWowPlayerMovementComponent::IsAtEnclosureArrival() const
{
    if (!EnclosureArrivalCenter || !HasValidData()) return false;
    const FVector Center = CharacterOwner->GetCapsuleComponent()->GetComponentLocation();
    return FVector::DistSquared2D(Center, EnclosureArrivalCenter.GetValue()) <= 1.0 &&
        FMath::Abs(Center.Z - EnclosureArrivalCenter->Z) <= MaxStepHeight;
}

void UWowPlayerMovementComponent::CheckArrivingGameObject(UProceduralMeshComponent& Body)
{
    if (IsAtEnclosureArrival() &&
        InsideObjectShell(Body, EnclosureArrivalCenter.GetValue()) &&
        OccupiesObjectShell(Body, *CharacterOwner->GetCapsuleComponent()))
        AddObjectExit(Body);
}

void UWowPlayerMovementComponent::AllowExitFromClosingDoor(UProceduralMeshComponent& Door)
{
    if (HasValidData() && OccupiesObjectShell(Door, *CharacterOwner->GetCapsuleComponent()))
        AddObjectExit(Door);
}

void UWowPlayerMovementComponent::AddObjectExit(UProceduralMeshComponent& Body)
{
    CharacterOwner->GetCapsuleComponent()->IgnoreComponentWhenMoving(&Body, true);
    ObjectExits.AddUnique(&Body);
    bForceNextFloorCheck = true;
}

void AWowGameplayController::UpdateHiddenComponents(const FVector& ViewLocation, TSet<FPrimitiveComponentId>& HiddenComponents)
{
    Super::UpdateHiddenComponents(ViewLocation, HiddenComponents);
    const APawn* ViewPawn = GetPawn();
    if (!ViewPawn || GetViewTarget() != ViewPawn)
    {
        CameraOccludingSelection.Reset();
        return;
    }
    if (const auto* Movement = Cast<UWowPlayerMovementComponent>(ViewPawn->GetMovementComponent()))
        Movement->HideOccupiedObjects(HiddenComponents);

    if (CanHideCameraOccludingPlayer())
        HideCameraOccludingPlayer(ViewLocation, HiddenComponents);
    else
        CameraOccludingSelection.Reset();
}

void UWowPlayerMovementComponent::HideOccupiedObjects(TSet<FPrimitiveComponentId>& HiddenComponents) const
{
    // Let the owner see their way out while embedded. The collision body and
    // all other views stay intact. Unreal rebuilds this set for each view.
    for (const auto& Exit : ObjectExits)
    {
        const auto* Body = Exit.Get();
        if (!Body || Body->GetCollisionEnabled() == ECollisionEnabled::NoCollision) continue;
        const auto* Object = Body->GetOwner();
        const auto* Display = Object ? Cast<UPrimitiveComponent>(Object->GetRootComponent()) : nullptr;
        if (Display && Display != Body) HiddenComponents.Add(Display->GetPrimitiveSceneId());
    }
}

bool UWowPlayerMovementComponent::AddCameraEnclosureExclusions(FCollisionQueryParams& Query) const
{
    bool bExcluded = false;
    for (const auto& Exit : ObjectExits)
    {
        const auto* Body = Exit.Get();
        if (!Body || Body->GetCollisionEnabled() == ECollisionEnabled::NoCollision) continue;
        Query.AddIgnoredComponent(Body);
        bExcluded = true;
    }
    return bExcluded;
}

void UWowPlayerMovementComponent::UpdateCharacterStateAfterMovement(float DeltaSeconds)
{
    Super::UpdateCharacterStateAfterMovement(DeltaSeconds);
    auto* Capsule = CharacterOwner->GetCapsuleComponent();
    if (!IsAtEnclosureArrival()) EnclosureArrivalCenter.Reset();
    for (int32 Index = ObjectExits.Num() - 1; Index >= 0; --Index)
    {
        auto* Body = ObjectExits[Index].Get();
        if (Body && OccupiesObjectShell(*Body, *Capsule)) continue;
        if (Body) Capsule->IgnoreComponentWhenMoving(Body, false);
        ObjectExits.RemoveAtSwap(Index);
    }
    // The packet must describe the physics already applied to the reported pose.
    if (GroundJumpTime.IsSet()) GroundJumpTime.GetValue() += DeltaSeconds;
    UpdateSurfaceMovement(FeetBeforeMovementZ, DeltaSeconds);
    if (!IsSwimming() && !IsSurfaceMovement()) UpdateOutdoorSwimming(FDbcStore::Get());
}

void UWowPlayerMovementComponent::CacheOutdoorLiquidManager()
{
    if (!WorldManager.IsValid())
        WorldManager = Cast<AWowWorldManager>(UGameplayStatics::GetActorOfClass(this, AWowWorldManager::StaticClass()));
}

TOptional<double> UWowPlayerMovementComponent::FindSurfaceSupport(const FVector& Feet, double PreviousFeetZ) const
{
    const bool bHover = (SurfaceEffects & WowMovementFlags::HOVER) && HoverHeightCm > 0.0f;
    if ((SurfaceEffects & WowMovementFlags::WATER_WALK) && WorldManager.IsValid())
    {
        if (const auto LiquidZ = WorldManager->GetLiquidSurfaceZ(Feet))
        {
            const double Target = *LiquidZ + (bHover ? HoverHeightCm : 0.0f);
            const double Approach = bHover ? HoverHeightCm : 0.0;
            const bool bCrossesPlane = PreviousFeetZ >= *LiquidZ - MAX_FLOOR_DIST &&
                Feet.Z <= Target + MAX_FLOOR_DIST;
            const bool bContinuesOnSurface = IsSurfaceMovement() &&
                FMath::Abs(Feet.Z - Target) <= FMath::Max(double(MaxStepHeight), Approach + MAX_FLOOR_DIST);
            const bool bSurfacesFromSwimming = IsSwimming() && Feet.Z >= *LiquidZ - MAX_FLOOR_DIST &&
                Feet.Z <= *LiquidZ + MAX_FLOOR_DIST;
            if ((bCrossesPlane || bContinuesOnSurface || bSurfacesFromSwimming) && HasLiquidClearance(Feet, *LiquidZ))
                return Target;
        }
    }
    if (!bHover || IsSwimming()) return {};

    const float SearchDistance = 2.0f * HoverHeightCm + MAX_FLOOR_DIST;
    FFindFloorResult Floor;
    ComputeFloorDist(UpdatedComponent->GetComponentLocation(), SearchDistance, SearchDistance, Floor,
        CharacterOwner->GetCapsuleComponent()->GetScaledCapsuleRadius());
    if (Floor.IsWalkableFloor()) return Feet.Z - Floor.GetDistanceToFloor() + HoverHeightCm;
    return {};
}

void UWowPlayerMovementComponent::UpdateSurfaceMovement(double PreviousFeetZ, float DeltaSeconds)
{
    constexpr uint32 SupportEffects = WowMovementFlags::WATER_WALK | WowMovementFlags::HOVER;
    if (!HasValidData() || !(SurfaceEffects & SupportEffects) || (IsFalling() && Velocity.Z > 0.0)) return;
    if (!IsSurfaceMovement() && !IsMovingOnGround() && !IsFalling() && !IsSwimming()) return;
    if (!CanUseOutdoorLiquid(GetLocalPlayerEntity())) return;

    if (SurfaceEffects & WowMovementFlags::WATER_WALK) CacheOutdoorLiquidManager();
    const double HalfHeight = CharacterOwner->GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
    const FVector Feet = UpdatedComponent->GetComponentLocation() - FVector(0, 0, HalfHeight);
    const auto Support = FindSurfaceSupport(Feet, PreviousFeetZ);
    if (!Support)
    {
        if (IsSurfaceMovement())
        {
            LeaveOutdoorSwimming();
            LogSurfaceSupport(false, SurfaceEffects, Feet.Z);
        }
        return;
    }

    if (!IsSurfaceMovement())
    {
        SetMovementMode(MOVE_Custom, SurfaceMovementMode);
        Velocity.Z = 0.0;
        LogSurfaceSupport(true, SurfaceEffects, Feet.Z);
    }
    const double HeightDelta = *Support - Feet.Z;
    const double MaxAdjustment = SurfaceEffects & WowMovementFlags::HOVER
        ? HoverAdjustmentSpeed * DeltaSeconds : FMath::Abs(HeightDelta);
    const double Step = FMath::Clamp(HeightDelta, -MaxAdjustment, MaxAdjustment);
    if (FMath::Abs(Step) > UE_SMALL_NUMBER)
    {
        FHitResult Hit;
        SafeMoveUpdatedComponent(FVector(0, 0, Step), UpdatedComponent->GetComponentQuat(), true, Hit);
    }
}

void UWowPlayerMovementComponent::PhysCustom(float DeltaSeconds, int32 Iterations)
{
    if (!IsSurfaceMovement())
    {
        Super::PhysCustom(DeltaSeconds, Iterations);
        return;
    }
    if (DeltaSeconds < MIN_TICK_TIME || !HasValidData()) return;
    CalcVelocity(DeltaSeconds, GroundFriction, false, BrakingDecelerationWalking);
    Velocity.Z = 0.0;
    const FVector Delta = Velocity * DeltaSeconds;
    FHitResult Hit;
    SafeMoveUpdatedComponent(Delta, UpdatedComponent->GetComponentQuat(), true, Hit);
    if (Hit.IsValidBlockingHit())
    {
        HandleImpact(Hit, DeltaSeconds, Delta);
        if (HasValidData() && IsSurfaceMovement()) SlideAlongSurface(Delta, 1.0f - Hit.Time, Hit.Normal, Hit, true);
    }
}

const FWowEntity* UWowPlayerMovementComponent::GetLocalPlayerEntity() const
{
    const auto* Controller = Cast<AWowGameplayController>(CharacterOwner->GetController());
    return Controller && Controller->ConnectionManager ?
        Controller->ConnectionManager->PacketHandler.EntityManager.GetLocalPlayer() : nullptr;
}

double UWowPlayerMovementComponent::GetNativeCollisionHeight(const FDbcStore& Dbc) const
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
    return Height;
}

double UWowPlayerMovementComponent::GetSwimEntryDepth(const FDbcStore& Dbc) const
{
    return GetNativeCollisionHeight(Dbc) * SwimDepthFraction;
}

bool UWowPlayerMovementComponent::CanUseOutdoorLiquid(const FWowEntity* LocalPlayer, bool bWorldArrival) const
{
    if (!CharacterOwner->GetController() || !CharacterOwner->IsLocallyControlled() ||
        (!bWorldArrival && !CharacterOwner->GetActorEnableCollision()) || !CanEverSwim())
        return false;

    const auto* Controller = Cast<AWowGameplayController>(CharacterOwner->GetController());
    if (!Controller) return true;
    if (Controller->bDeferSpawnTeleport || Controller->bHasDeferredSpawn) return false;

    return !LocalPlayer || (!LocalPlayer->Movement.TransportGuid && !LocalPlayer->VehicleId &&
        !LocalPlayer->Movement.bHasActiveSpline);
}

TOptional<double> UWowPlayerMovementComponent::GetSwimmingLiquidDepth() const
{
    const auto* Manager = WorldManager.Get();
    if (!IsSwimming() || !Manager) return {};
    const FVector Feet = GetActorFeetLocation();
    const auto SurfaceZ = Manager->GetLiquidSurfaceZ(Feet);
    if (!SurfaceZ || !FMath::IsFinite(*SurfaceZ) || *SurfaceZ < Feet.Z) return {};
    return *SurfaceZ - Feet.Z;
}

bool UWowPlayerMovementComponent::CanArriveInLiquid(const AWowWorldManager& Manager, const FVector& Feet) const
{
    if (!HasValidData() || !CanUseOutdoorLiquid(GetLocalPlayerEntity(), true)) return false;
    const auto SurfaceZ = Manager.GetLiquidSurfaceZ(Feet);
    if (!SurfaceZ) return false;

    const bool bWaterWalk = (SurfaceEffects & WowMovementFlags::WATER_WALK) != 0;
    const double Support = *SurfaceZ + ((SurfaceEffects & WowMovementFlags::HOVER) ? HoverHeightCm : 0.0);
    return (Feet.Z <= *SurfaceZ || (bWaterWalk && FMath::Abs(Feet.Z - Support) <= MAX_FLOOR_DIST))
        && HasLiquidClearance(Feet, *SurfaceZ);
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
        CacheOutdoorLiquidManager();

        if (WorldManager.IsValid())
        {
            const auto* Capsule = CharacterOwner->GetCapsuleComponent();
            const FVector Feet = UpdatedComponent->GetComponentLocation() - FVector(0, 0, Capsule->GetScaledCapsuleHalfHeight());
            const auto SurfaceZ = WorldManager->GetLiquidSurfaceZ(Feet);
            if (SurfaceZ)
            {
                const double EntryDepth = GetSwimEntryDepth(Dbc);
                const double Depth = *SurfaceZ - Feet.Z;
                const double ExitDepth = SurfaceEffects & WowMovementFlags::WATER_WALK ? -MAX_FLOOR_DIST : EntryDepth - SwimExitTolerance;
                const bool bHasDepth = bWasSwimming ? Depth >= ExitDepth : Depth > EntryDepth;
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
        {
            const double SurfaceDepth = SurfaceEffects & WowMovementFlags::WATER_WALK ? 0.0 : EntryDepth;
            Delta.Z = FMath::Min(Delta.Z, FMath::Max(0.0, *SurfaceZ + HalfHeight - SurfaceDepth - Start.Z));
        }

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
        if (SurfaceEffects & WowMovementFlags::WATER_WALK)
            UpdateSurfaceMovement(Start.Z - HalfHeight, 0.0f);
        SurfaceZ = IsSwimming() ? UpdateOutdoorSwimming(Dbc) : TOptional<double>();
    }

    if (Remaining >= MIN_TICK_TIME && !IsSwimming()) StartNewPhysics(Remaining, Iterations);
}

bool UWowPlayerMovementComponent::StepUp(const FVector& Gravity, const FVector& Delta, const FHitResult& Hit,
    FStepDownResult* OutStepDownResult)
{
    const bool bLogStair = FParse::Param(FCommandLine::Get(), TEXT("WowStairDiagnostics")) ||
        (!ObjectExits.IsEmpty() && FParse::Param(FCommandLine::Get(), TEXT("WowPacketAudit")));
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
    // A separate low rim can surround the shell. It still needs a real
    // walkable landing and clear capsule sweeps in all three directions.
    const bool bObjectRim = !ObjectExits.IsEmpty() && Surface && Surface->ComponentHasTag(TEXT("WowGameObjectCollision"));
    if (!Surface || (!Surface->ComponentHasTag(TEXT("WowWmoCollision")) && !bObjectRim) || !IsMovingOnGround()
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
    AddCameraEnclosureExclusions(Query);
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
