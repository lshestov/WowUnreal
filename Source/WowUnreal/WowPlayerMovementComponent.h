#pragma once

#include "GameFramework/CharacterMovementComponent.h"
#include "WowPlayerMovementComponent.generated.h"

UCLASS()
class UWowPlayerMovementComponent : public UCharacterMovementComponent
{
    GENERATED_BODY()

protected:
    virtual bool StepUp(const FVector& Gravity, const FVector& Delta, const FHitResult& Hit,
        FStepDownResult* OutStepDownResult) override;
};
