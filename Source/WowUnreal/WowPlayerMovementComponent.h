#pragma once

#include "GameFramework/CharacterMovementComponent.h"
#include "WowPlayerMovementComponent.generated.h"

class AWowWorldManager;
class FDbcStore;
struct FWowEntity;

UCLASS()
class UWowPlayerMovementComponent : public UCharacterMovementComponent
{
    GENERATED_BODY()

protected:
    virtual void UpdateCharacterStateBeforeMovement(float DeltaSeconds) override;
    virtual void UpdateCharacterStateAfterMovement(float DeltaSeconds) override;
    virtual void PhysSwimming(float DeltaSeconds, int32 Iterations) override;
    virtual bool StepUp(const FVector& Gravity, const FVector& Delta, const FHitResult& Hit,
        FStepDownResult* OutStepDownResult) override;

private:
    friend class FIdleWowOutdoorSwimmingTest;

    TOptional<double> UpdateOutdoorSwimming(const FDbcStore& Dbc);
    const FWowEntity* GetLocalPlayerEntity() const;
    double GetSwimEntryDepth(const FDbcStore& Dbc) const;
    bool CanUseOutdoorLiquid(const FWowEntity* LocalPlayer) const;
    bool HasLiquidClearance(const FVector& Feet, double SurfaceZ) const;
    void LeaveOutdoorSwimming();

    TWeakObjectPtr<AWowWorldManager> WorldManager;
};
