#pragma once
#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "Async/Future.h"
#include "AudioDeviceHandle.h"
#include "WowAudioManager.generated.h"

class USoundWave;
class UAudioComponent;
class UWowPcmSoundWave;
class FMpqManager;
struct FWowOutputQuery;

#if PLATFORM_WINDOWS && !UE_BUILD_SHIPPING && !UE_BUILD_TEST
struct FWowOutputProbeTopology
{
    TArray<FString> VisibleEndpoints;
    FString DefaultEndpoint;
};
#endif

/**
 * Manages WoW audio: zone music, ambient sounds, and sound effects.
 * Loads MP3/WAV from MPQ archives into USoundWave, handles crossfading.
 */
UCLASS()
class WOWWORLD_API AWowAudioManager : public AActor
{
    GENERATED_BODY()
public:
    AWowAudioManager();
    virtual void BeginPlay() override;
    virtual void Tick(float DeltaTime) override;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;
    void SetGlueMode(bool Enabled, const FString& MusicOverride = FString());
    void PlayGlueEffect(uint32 SoundEntryId, double ElapsedSeconds = 0.0);
    void StopGlueEffects();
    void PlayCinematicSound(uint32 SoundEntryId);
    void StopCinematicSound();
    uint64 GetCinematicGeneratedBytes() const;
    bool IsGlueMusicPlaying() const;
    const FString& GetGlueMusicPath() const { return GlueMusicPath; }
    uint64 GetGlueGeneratedBytes() const;
    float GetMusicGain() const;
    int32 GetGlueEffectCount() const {return GlueEffects.Num();}

    /** Set the MPQ manager for loading audio files */
    void SetMpqManager(FMpqManager* InMpq) { Mpq = InMpq; }

    /** Update the current zone (triggers music/ambience change) */
    void SetCurrentZone(uint32 ZoneId, uint32 AreaId);
    void SetScreenEffectSounds(uint32 AmbienceId, uint32 MusicId);
    uint32 GetActiveZoneMusicId() const { return PendingZoneMusicId; }
    uint32 GetActiveAmbienceId() const { return PendingAmbienceId; }

    /** Play a sound effect by SoundEntries.dbc ID (one-shot) */
    void PlaySoundEffect(uint32 SoundEntryId, TOptional<FVector> Location = {}, uint64 ReactionSource = 0, bool bFromPacket = false);
    bool GetUiOption(const FString& Name,FString& Value) const;
    bool SetUiOption(const FString& Name,const FString& Value);
    int32 GetNumOutputDrivers() const;
    FString GetOutputDriverName(int32 Index) const;
    void RestartOutputDevice();
    FString GetCurrentOutputDeviceId() const { return CurrentOutputDeviceId; }
    bool IsSelectedOutputDeviceActive() const;
    uint64 GetWorldGeneratedBytes() const;
    uint32 GetWorldPlaybackId() const;

    /** Master volume (0-1) */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Audio")
    float MasterVolume = 1.0f;

    /** Music volume (0-1) */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Audio")
    float MusicVolume = 0.5f;

    /** Ambient volume (0-1) */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Audio")
    float AmbienceVolume = 0.5f;
    float EffectsVolume=1;
    bool bSoundEnabled=true,bMusicEnabled=true,bAmbienceEnabled=true,bEffectsEnabled=true;

    /** Is it currently daytime? (affects music/ambience variant) */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Audio")
    bool bIsDaytime = true;

    /** Crossfade duration in seconds */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Audio")
    float CrossfadeDuration = 3.0f;

private:
    friend class FIdleWowGlueAudio;
#if PLATFORM_WINDOWS && !UE_BUILD_SHIPPING && !UE_BUILD_TEST
    friend class AWowAudioOutputProbeGameMode;
    TArray<FString> GetProbeEndpoints() const;
    TOptional<FWowOutputProbeTopology> OutputProbeTopology;
    FString ProbeHardwareEndpoint;
#endif
    FMpqManager* Mpq = nullptr;

    /** Load an audio file from MPQ into a USoundWave */
    USoundWave* LoadSoundFromMpq(const FString& FilePath,bool bLoop=false);

    /** Get a random sound file path from a SoundEntries.dbc entry */
    FString GetSoundFilePath(uint32 SoundEntryId);

    /** Start playing music for the current zone */
    void UpdateMusic();

    /** Start playing ambient sounds for the current zone */
    void UpdateAmbience();
    void ApplyVolumes();
    void UpdateGlue();
    bool ApplyMixerOption(const FString& Name, const FString& Value);
    void LoadAudioPreferences();
    void SaveAudioPreference(const FString& Name, const FString& Value);
    void UpdateOutputDevice();
    void CancelOutputQuery();
    bool GetOutputDriverOption(const FString& Name, FString& Value) const;
    bool SetOutputDriverOption(const FString& Name, const FString& Value);
    const UWowPcmSoundWave* GetWorldPlayback() const;

    FString SelectedOutputDriverId;
    FString AppliedOutputDriverId;
    FString CurrentOutputDeviceId;
    FString LastOutputSwapTarget;
    double NextOutputSwapRetryTime = 0.0;
    double NextOutputQueryTime = 0.0;
    bool bForceNextOutputSwap = false;
    // The game thread must release the device before the engine shuts down its mixer.
    FAudioDeviceHandle OutputDeviceLease;
    TSharedPtr<FWowOutputQuery, ESPMode::ThreadSafe> PendingOutputQuery;

    /** Current zone/area */
    uint32 CurrentZoneId = 0;
    TMap<uint64,TWeakObjectPtr<UAudioComponent>> CreatureReactionAudio;
    uint32 CurrentAreaId = 0;
    uint32 PendingZoneMusicId = 0;
    uint32 PendingAmbienceId = 0;
    uint32 ZoneMusicId = 0;
    uint32 ZoneAmbienceId = 0;
    uint32 OverrideMusicId = 0;
    uint32 OverrideAmbienceId = 0;
    void ApplyZoneSounds();

    /** Music playback */
    UPROPERTY()
    TObjectPtr<UAudioComponent> MusicComponentA;

    UPROPERTY()
    TObjectPtr<UAudioComponent> MusicComponentB;

    bool bMusicAActive = true;
    float CrossfadeProgress = 1.0f; // 1.0 = fully faded, no fade in progress

    /** Ambient playback */
    UPROPERTY()
    TObjectPtr<UAudioComponent> AmbienceComponent;

    struct FDecodedSound
    {
        TSharedPtr<const TArray<uint8>,ESPMode::ThreadSafe> Pcm;
        uint32 Rate=0;
        uint16 Channels=0;
    };
    TMap<FString,FDecodedSound> SoundCache;
    static FDecodedSound DecodeSound(const TArray<uint8>& Raw);
    TMap<FString, TFuture<FDecodedSound>> GlueDecodes;
    TSet<FString> GlueMusicPaths;
    FString GlueMusicOverride;
    FString GlueMusicPath;
    bool bGlueMode=false,bGlueRequested=false;
    float GlueMusicGain=1,GlueAmbienceGain=1;
    UPROPERTY() TObjectPtr<UAudioComponent> CinematicSound;
    float CinematicGain = 1.f;
    UPROPERTY() TArray<TObjectPtr<UAudioComponent>> GlueEffects;
    TArray<double> GlueEffectDeadlines;
    TArray<float> GlueEffectGains;
};
