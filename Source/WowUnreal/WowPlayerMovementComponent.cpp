#include "WowPlayerMovementComponent.h"

#include "CollisionQueryParams.h"
#include "Components/CapsuleComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Engine/ScopedMovementUpdate.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

DEFINE_LOG_CATEGORY_STATIC(LogWowWmoStep, Log, All);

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
