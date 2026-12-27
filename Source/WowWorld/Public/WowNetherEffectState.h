#pragma once

#include "Math/Color.h"

struct FWowScreenEffectApplication
{
    uint32 Id = 0;
    double AuraUpdatedAt = 0.;

    bool operator==(const FWowScreenEffectApplication& Other) const
    {
        return Id == Other.Id && AuraUpdatedAt == Other.AuraUpdatedAt;
    }
};

// SetScreenEffect samples the master CVar once. The shader clock only advances
// while the selected Nether effect is rendered.
class FWowNetherEffectState
{
public:
    void SetApplication(FWowScreenEffectApplication Application, bool bFullScreenEffects)
    {
        if (Application == Current) return;
        Current = Application;
        FogColor = (!Current.Id || bFullScreenEffects) ? FLinearColor::White
            : FLinearColor::FromSRGBColor(FColor(0x4c, 0x4c, 0x63));
        ActiveSeconds = 0.f;
    }

    FLinearColor GetFogColor() const { return FogColor; }
    float GetActiveSeconds() const { return ActiveSeconds; }
    void Advance(float DeltaSeconds) { ActiveSeconds += DeltaSeconds; }

private:
    FWowScreenEffectApplication Current;
    FLinearColor FogColor = FLinearColor::White;
    float ActiveSeconds = 0.f;
};
