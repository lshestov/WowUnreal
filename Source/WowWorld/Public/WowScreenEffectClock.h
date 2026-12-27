#pragma once

#include "CoreTypes.h"

struct FWowScreenEffectApplication
{
    uint32 Id = 0;
    double AuraUpdatedAt = 0.;

    bool operator==(const FWowScreenEffectApplication& Other) const
    {
        return Id == Other.Id && AuraUpdatedAt == Other.AuraUpdatedAt;
    }
};

// Assignment identifies a new application; visibility only gates Advance.
class FWowScreenEffectClock
{
public:
    bool SetApplication(FWowScreenEffectApplication Application)
    {
        if (Application == Current) return false;
        Current = Application;
        ActiveSeconds = 0.f;
        return true;
    }

    float GetActiveSeconds() const { return ActiveSeconds; }

    bool Advance(float DeltaSeconds)
    {
        if (!Current.Id || !(DeltaSeconds > 0.f)) return false;
        ActiveSeconds += DeltaSeconds;
        return true;
    }

private:
    FWowScreenEffectApplication Current;
    float ActiveSeconds = 0.f;
};
