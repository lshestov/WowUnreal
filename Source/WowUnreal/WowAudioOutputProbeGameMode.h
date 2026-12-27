#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "WowAudioOutputProbeGameMode.generated.h"

class AWowAudioManager;

UCLASS()
class AWowAudioOutputProbeGameMode : public AGameModeBase
{
    GENERATED_BODY()

public:
    AWowAudioOutputProbeGameMode();
    virtual void BeginPlay() override;
    virtual void Tick(float DeltaSeconds) override;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
    UPROPERTY() TObjectPtr<AWowAudioManager> Audio;

#if PLATFORM_WINDOWS && !UE_BUILD_SHIPPING && !UE_BUILD_TEST
    void StartTone();
    void StartPhase();
    void WriteEvent(const TCHAR* Event, const TCHAR* Phase, TCHAR Expected, const TCHAR* Reason = TEXT(""));
    void Finish(bool bPassed, const TCHAR* Reason);

    FString Directory;
    FString Token;
    FString EndpointA;
    FString EndpointB;
    TArray<FString> Timeline;
    int32 PhaseIndex = 0;
    int32 AlternateIndex = 1;
    double Deadline = 0.0;
    double StableSince = 0.0;
    uint64 StableBytes = 0;
    uint32 WaveId = 0;
    float PreviousUnfocusedVolume = 0.0f;
    bool bVolumeChanged = false;
    bool bSwap = false;
    bool bReady = false;
    bool bRunning = false;
    bool bFinished = false;
#endif
};
