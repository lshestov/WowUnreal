#pragma once

#include "CoreMinimal.h"

struct FWowAudioOutputRoute
{
    FString EndpointId;
    FString SwapId;

    static FWowAudioOutputRoute Resolve(const FString& ActivePreference, const FString& ActiveDefault)
    {
        if (ActivePreference.IsEmpty())
            return {ActiveDefault, FString()};
        return {ActivePreference, ActivePreference};
    }

    bool ShouldRequest(const FString& ActiveId, const FString& LastTarget, double Now, double RetryAt) const
    {
        return !EndpointId.IsEmpty() && EndpointId != ActiveId && (EndpointId != LastTarget || Now >= RetryAt);
    }
};
