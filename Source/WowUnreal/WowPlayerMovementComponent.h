#pragma once

#include "GameFramework/CharacterMovementComponent.h"
#include "WowPlayerMovementComponent.generated.h"

class AWowWorldManager;
class FDbcStore;
struct FCollisionQueryParams;
class UProceduralMeshComponent;
struct FWowEntity;

UCLASS()
class UWowPlayerMovementComponent : public UCharacterMovementComponent
{
    GENERATED_BODY()

public:
    static constexpr float GroundJumpFallSpeed = -7.9555473f; // yards/s, positive down on the wire
    static constexpr float GroundJumpGravity = 19.291105f; // yards/s²

    void SetServerSurfaceEffects(uint32 Flags, float HoverHeight);
    uint32 GetSurfaceEffects() const { return SurfaceEffects; }
    bool CanArriveInLiquid(const AWowWorldManager& Manager, const FVector& Feet) const;
    double GetNativeCollisionHeight(const FDbcStore& Dbc) const;
    /** Depth from the swimmer's feet to the physical liquid surface, in Unreal units. */
    TOptional<double> GetSwimmingLiquidDepth() const;
    TOptional<double> GetGroundJumpTime() const { return GroundJumpTime; }
    void ClearGroundJump() { GroundJumpTime.Reset(); }
    void CheckTeleportEnclosure(const TMap<uint64, TObjectPtr<AActor>>& Entities, bool bWaitForGroundSupport);
    bool IsWaitingForTeleportGround() const;
    void CheckArrivingGameObject(UProceduralMeshComponent& Body);
    void AllowExitFromClosingDoor(UProceduralMeshComponent& Door);
    bool AddCameraEnclosureExclusions(FCollisionQueryParams& Query) const;
    void HideOccupiedObjects(TSet<FPrimitiveComponentId>& HiddenComponents) const;
    virtual void PerformMovement(float DeltaTime) override;
    virtual bool DoJump(bool bReplayingMoves, float DeltaTime) override;
    virtual float GetGravityZ() const override;
    virtual bool IsMovingOnGround() const override;
    virtual float GetMaxSpeed() const override;
    virtual void CalcVelocity(float DeltaTime, float Friction, bool bFluid, float BrakingDeceleration) override;
    virtual void SetBase(UPrimitiveComponent* NewBase, FName BoneName = NAME_None, bool bNotifyActor = true) override;

protected:
    virtual void OnMovementModeChanged(EMovementMode PreviousMovementMode, uint8 PreviousCustomMode) override;
    virtual FRotator ComputeOrientToMovementRotation(const FRotator& CurrentRotation, float DeltaTime,
        FRotator& DeltaRotation) const override;
    virtual bool ShouldRemainVertical() const override;
    virtual void UpdateCharacterStateBeforeMovement(float DeltaSeconds) override;
    virtual void UpdateCharacterStateAfterMovement(float DeltaSeconds) override;
    virtual void PhysSwimming(float DeltaSeconds, int32 Iterations) override;
    virtual void PhysCustom(float DeltaSeconds, int32 Iterations) override;
    virtual FVector NewFallVelocity(const FVector& InitialVelocity, const FVector& Gravity, float DeltaTime) const override;
    virtual bool StepUp(const FVector& Gravity, const FVector& Delta, const FHitResult& Hit,
        FStepDownResult* OutStepDownResult) override;

private:
    TArray<TWeakObjectPtr<UProceduralMeshComponent>, TInlineAllocator<2>> ObjectExits;
    TOptional<FVector> EnclosureArrivalCenter;
    FVector ArrivalCenter = FVector::ZeroVector;
    double ArrivalDeadline = 0;
    bool IsAtEnclosureArrival() const;
    bool IsAtPendingTeleport() const;
    void AddObjectExit(UProceduralMeshComponent& Body);
    friend class FIdleWowFlyingBodyOrientationTest;
    friend class FIdleWowFlightMouseLookTest;
    friend class FIdleWowOutdoorSwimmingTest;
    friend class FIdleWowSurfaceEffectPhysicsTest;
    friend class FIdleWowGroundArrivalBridge;

    bool IsSurfaceMovement() const;
    void UpdateSurfaceMovement(double PreviousFeetZ, float DeltaSeconds);
    TOptional<double> FindSurfaceSupport(const FVector& Feet, double PreviousFeetZ) const;
    void CacheOutdoorLiquidManager();
    TOptional<double> UpdateOutdoorSwimming(const FDbcStore& Dbc);
    const FWowEntity* GetLocalPlayerEntity() const;
    double GetSwimEntryDepth(const FDbcStore& Dbc) const;
    bool CanUseOutdoorLiquid(const FWowEntity* LocalPlayer, bool bWorldArrival = false) const;
    bool HasLiquidClearance(const FVector& Feet, double SurfaceZ) const;
    void LeaveOutdoorSwimming();

    TWeakObjectPtr<AWowWorldManager> WorldManager;
    TOptional<double> GroundJumpTime;
    uint32 SurfaceEffects = 0;
    float HoverHeightCm = 100.0f;
    double FeetBeforeMovementZ = 0.0;
};
