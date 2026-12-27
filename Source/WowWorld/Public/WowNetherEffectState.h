#pragma once

#include "WowScreenEffectClock.h"
#include "Math/Color.h"
#include "Math/UnrealMathUtility.h"

// SetScreenEffect samples the master CVar once. The shader clock only advances
// while the selected Nether effect is rendered.
class FWowNetherEffectState
{
public:
    void SetApplication(FWowScreenEffectApplication Application, bool bFullScreenEffects)
    {
        if (!Clock.SetApplication(Application)) return;
        FogColor = (!Application.Id || bFullScreenEffects) ? FLinearColor::White
            : FLinearColor::FromSRGBColor(FColor(0x4c, 0x4c, 0x63));
    }

    FLinearColor GetFogColor() const { return FogColor; }
    float GetActiveSeconds() const { return Clock.GetActiveSeconds(); }
    float GetMotionSeconds() const { return static_cast<float>(MotionSeconds); }

    void Advance(float DeltaSeconds)
    {
        if (!Clock.Advance(DeltaSeconds)) return;
        // The original blur phase outlives End(). This period also closes the
        // current material's 1 and 0.75 rad/s spatial approximation.
        MotionSeconds = FMath::Fmod(MotionSeconds + DeltaSeconds, 8. * UE_DOUBLE_PI);
    }

private:
    FWowScreenEffectClock Clock;
    FLinearColor FogColor = FLinearColor::White;
    double MotionSeconds = 0.;
};
