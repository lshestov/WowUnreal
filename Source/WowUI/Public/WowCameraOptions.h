#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "WowCameraOptions.generated.h"

/** Camera preferences loaded from the active character's FrameXML settings. */
UCLASS()
class WOWUI_API UWowCameraOptions : public UWorldSubsystem
{
    GENERATED_BODY()
public:
    static constexpr float ZoomFactorMin = 1.f;
    static constexpr float ZoomFactorMax = 2.f;
    // Keep the 30-yard default existing clients used before the slider was wired.
    static constexpr float DefaultZoomFactor = ZoomFactorMax;

    bool bWaterCollision = true;
    bool bInvertPitch = false;

    float GetZoomFactor() const { return ZoomFactor; }
    void SetZoomFactor(float Value)
    {
        ZoomFactor = FMath::IsFinite(Value) ? FMath::Clamp(Value, ZoomFactorMin, ZoomFactorMax) : DefaultZoomFactor;
    }
    float GetMousePitchInput(float VerticalDelta) const { return bInvertPitch ? VerticalDelta : -VerticalDelta; }

private:
    float ZoomFactor = DefaultZoomFactor;
};
