#pragma once

#include "GameFramework/SpringArmComponent.h"
#include "WowCameraBoomComponent.generated.h"

UCLASS()
class UWowCameraBoomComponent : public USpringArmComponent
{
    GENERATED_BODY()

public:
    void SetVehicle(AActor* Actor) { Vehicle = Actor; }

protected:
    virtual FVector BlendLocations(const FVector& Desired, const FVector& HitLocation, bool bHit, float DeltaTime) override;

private:
    TWeakObjectPtr<AActor> Vehicle;
};
