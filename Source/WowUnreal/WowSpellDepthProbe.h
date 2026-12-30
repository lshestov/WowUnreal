#pragma once

#include "CoreMinimal.h"

class AActor;
class AWowGameplayController;
class FJsonObject;
class UWowM2EmitterComponent;

struct FWowSpellDepthProbe
{
    static UWowM2EmitterComponent* Find(AActor& Actor, uint32 Spell, const FString& FileName);
    static TSharedPtr<FJsonObject> Capture(AWowGameplayController& Controller, const UWowM2EmitterComponent& Effect);
};

struct FWowSpellAlphaSamples
{
    bool Add(const UWowM2EmitterComponent& Effect, double Now);
    TSharedRef<FJsonObject> Report(double Now) const;
    int32 GetAdditiveSections() const { return Sections.Num(); }
    int32 GetMaxAlphaSpan() const;
    int32 GetMaxAlpha() const;
    int32 GetSampleCount() const { return SampleCount; }
    double GetFirstSampleTime() const { return FirstSampleTime; }

private:
    struct FSectionAlpha
    {
        uint8 Minimum = 255;
        uint8 Maximum = 0;
    };
    TMap<uint64, FSectionAlpha> Sections;
    uint32 EffectId = 0;
    int32 SampleCount = 0;
    double FirstSampleTime = 0.;
};
