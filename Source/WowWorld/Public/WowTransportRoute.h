#pragma once
#include "CoreMinimal.h"

class FMpqManager;

/** World-coordinate motion shared by every instance of a transport template. Times are milliseconds. */
struct WOWWORLD_API FWowTransportRoute
{
    bool Load(FMpqManager& Mpq, uint32 Entry, uint32 Path, uint32 MoveSpeed, uint32 Acceleration, bool IsShip);
    bool Sample(uint32 Phase, uint32 Map, const FVector& Origin, double Facing, double PathRotation,
        FVector& Position, double& Orientation) const;
    uint32 Period = 0;

private:
    struct FKey
    {
        FVector Position = FVector::ZeroVector;
        FVector StartTangent = FVector::ZeroVector, EndTangent = FVector::ZeroVector;
        double Facing = 0;
        float Length = 0, SinceStop = 0, UntilStop = 0, TimeFrom = 0, TimeTo = 0;
        uint32 Arrive = 0, Depart = 0, Map = 0, Delay = 0;
        bool Stop = false, Teleport = false;
    };
    struct FRotation { uint32 Time; double Angle; };
    TArray<FKey> Keys;
    TArray<FRotation> Rotations;
    float Speed = 0, Accel = 0;
    bool Ship = false;
};
