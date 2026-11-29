#pragma once

#include "CoreMinimal.h"

struct FWowVehicleSpellTrajectory
{
    FVector Source = FVector::ZeroVector, Destination = FVector::ZeroVector;
    float Pitch = 0.f, Speed = 0.f;
};
