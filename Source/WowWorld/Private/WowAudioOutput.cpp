#include "WowAudioManager.h"

#include "AudioDeviceManager.h"
#include "AudioMixerDevice.h"
#include "AudioThread.h"
#include "Components/AudioComponent.h"
#include "Engine/World.h"
#include "HAL/FileManager.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/Paths.h"
#include "WowAudioOutputRoute.h"
#include "WowPcmSoundWave.h"

DEFINE_LOG_CATEGORY_STATIC(LogWowAudioOutput, Log, All);

namespace
{
constexpr const TCHAR* DefaultDriverName = TEXT("System Default");
constexpr const TCHAR* DriverIdKey = TEXT("OutputDriverId");
constexpr double OutputQueryInterval = 0.25;
constexpr double OutputAcceptedRetryInterval = 5.0;
constexpr double OutputRejectedRetryInterval = 1.0;

Audio::IAudioMixerPlatformInterface* GetPlatform(const UWorld* World)
{
    if (!World) return nullptr;
    auto* Mixer = FAudioDeviceManager::GetAudioMixerDeviceFromWorldContext(World);
    return Mixer ? Mixer->GetAudioMixerPlatform() : nullptr;
}

TArray<Audio::FAudioPlatformDeviceInfo> GetOutputDrivers(const UWorld* World)
{
    auto* Platform = GetPlatform(World);
    const auto* Cache = Platform ? Platform->GetDeviceInfoCache() : nullptr;
    if (!Cache) return {};

    auto Drivers = Cache->GetAllActiveOutputDevices();
    Drivers.Sort([](const auto& A, const auto& B)
    {
        if (A.bIsSystemDefault != B.bIsSystemDefault) return A.bIsSystemDefault != 0;
        return A.DeviceId.Compare(B.DeviceId, ESearchCase::CaseSensitive) < 0;
    });
    return Drivers;
}

FString AudioSettingsPath()
{
    return FPaths::ProjectSavedDir() / TEXT("Config/WowAudio.ini");
}
}

int32 AWowAudioManager::GetNumOutputDrivers() const
{
    const int32 Count = GetOutputDrivers(GetWorld()).Num();
    return Count ? Count + 1 : 0;
}

#if PLATFORM_WINDOWS && !UE_BUILD_SHIPPING && !UE_BUILD_TEST
TArray<FString> AWowAudioManager::GetProbeEndpoints() const
{
    const auto* Platform = GetPlatform(GetWorld());
    TArray<FString> Endpoints;
    if (Platform && Platform->GetPlatformApi() == TEXT("XAudio2"))
        for (const auto& Driver : GetOutputDrivers(GetWorld()))
            if (!Driver.DeviceId.IsEmpty())
                Endpoints.AddUnique(Driver.DeviceId);
    return Endpoints;
}
#endif

FString AWowAudioManager::GetOutputDriverName(int32 Index) const
{
    const auto Drivers = GetOutputDrivers(GetWorld());
    if (Index == 0 && !Drivers.IsEmpty()) return DefaultDriverName;
    return Index > 0 && Drivers.IsValidIndex(Index - 1) ? Drivers[Index - 1].Name : FString();
}

bool AWowAudioManager::IsSelectedOutputDeviceActive() const
{
    if (CurrentOutputDeviceId.IsEmpty()) return false;
    if (!SelectedOutputDriverId.IsEmpty()) return CurrentOutputDeviceId == SelectedOutputDriverId;

    const auto* Platform = GetPlatform(GetWorld());
    const auto* Cache = Platform ? Platform->GetDeviceInfoCache() : nullptr;
    const auto DefaultOutput = Cache ? Cache->FindDefaultOutputDevice() : TOptional<Audio::FAudioPlatformDeviceInfo>();
    return DefaultOutput.IsSet() && CurrentOutputDeviceId == DefaultOutput->DeviceId;
}

bool AWowAudioManager::GetOutputDriverOption(const FString& Name, FString& Value) const
{
    const bool bByIndex = Name == TEXT("sound_outputdriverindex");
    if (!bByIndex && Name != TEXT("sound_outputdrivername")) return false;

    const auto Drivers = GetOutputDrivers(GetWorld());
    const int32 Index = Drivers.IndexOfByPredicate([this](const auto& Driver)
    {
        return Driver.DeviceId == SelectedOutputDriverId;
    });
    if (bByIndex) Value = FString::FromInt(Index + 1);
    else Value = Index == INDEX_NONE ? DefaultDriverName : Drivers[Index].Name;
    return true;
}

bool AWowAudioManager::SetOutputDriverOption(const FString& Name, const FString& Value)
{
    const auto Drivers = GetOutputDrivers(GetWorld());
    int32 Index = 0;
    if (Name == TEXT("sound_outputdriverindex"))
    {
        TCHAR* End = nullptr;
        Index = FCString::Strtoi(*Value, &End, 10);
        if (End == *Value || *End || Index < 0 || Index > Drivers.Num()) return false;
    }
    else if (Value != DefaultDriverName && Value != TEXT("Primary Sound Driver"))
    {
        const auto* Selected = Drivers.FindByPredicate([this](const auto& Driver)
        {
            return Driver.DeviceId == SelectedOutputDriverId;
        });
        if (Selected && Selected->Name == Value) return true;
        Index = Drivers.IndexOfByPredicate([&Value](const auto& Driver) { return Driver.Name == Value; }) + 1;
        if (Index == 0) return false;
    }

    SelectedOutputDriverId = Index ? Drivers[Index - 1].DeviceId : FString();
    return true;
}

void AWowAudioManager::LoadAudioPreferences()
{
    FConfigFile Config;
    Config.Read(AudioSettingsPath());
    const TCHAR* Options[] = {
        TEXT("sound_mastervolume"), TEXT("sound_musicvolume"), TEXT("sound_ambiencevolume"), TEXT("sound_sfxvolume"),
        TEXT("sound_enableall"), TEXT("sound_enablemusic"), TEXT("sound_enableambience"), TEXT("sound_enablesfx")
    };
    for (const TCHAR* Name : Options)
    {
        FString Value;
        if (Config.GetString(TEXT("Audio"), Name, Value)) ApplyMixerOption(Name, Value);
    }
    Config.GetString(TEXT("Audio"), DriverIdKey, SelectedOutputDriverId);
    AppliedOutputDriverId = SelectedOutputDriverId;
}

void AWowAudioManager::SaveAudioPreference(const FString& Name, const FString& Value)
{
    const FString Path = AudioSettingsPath();
    FConfigFile Config;
    Config.Read(Path);
    Config.SetString(TEXT("Audio"), *Name, *Value);
    if (!IFileManager::Get().MakeDirectory(*FPaths::GetPath(Path), true) || !Config.Write(Path, false))
        UE_LOG(LogWowAudioOutput, Warning, TEXT("Unable to save audio preferences"));
}

void AWowAudioManager::RestartOutputDevice()
{
    SaveAudioPreference(DriverIdKey, SelectedOutputDriverId);

    CancelOutputQuery();
    AppliedOutputDriverId = SelectedOutputDriverId;
    LastOutputSwapTarget.Reset();
    NextOutputSwapRetryTime = 0.0;
    NextOutputQueryTime = 0.0;
    bForceNextOutputSwap = true;
    UpdateOutputDevice();
}

// Only this work item can outlive EndPlay. A queued audio command may never run
// during shutdown. In particular it must not own an FAudioDeviceHandle or rely
// on a final game-thread callback to release one.
struct FWowOutputQuery
{
    FCriticalSection Access;
    Audio::IAudioMixerPlatformInterface* Platform = nullptr;
    FString Preference;
    FString LastTarget;
    double RetryAt = 0.0;
    bool bForce = false;
    FString ActiveId;
    FString DesiredId;
    bool bAttempted = false;
    bool bAccepted = false;
    TAtomic<bool> bComplete{false};
#if PLATFORM_WINDOWS && !UE_BUILD_SHIPPING && !UE_BUILD_TEST
    TOptional<FWowOutputProbeTopology> ProbeTopology;
    FString HardwareEndpoint;
#endif

    void Run()
    {
        FScopeLock Lock(&Access);
        if (!Platform) return;
        const auto DeviceInfo = Platform->GetPlatformDeviceInfo();
        if (const auto* Cache = Platform->GetDeviceInfoCache())
        {
            const auto FindActive = [&](const FString& Id)
            {
#if PLATFORM_WINDOWS && !UE_BUILD_SHIPPING && !UE_BUILD_TEST
                if (ProbeTopology.IsSet() && !ProbeTopology->VisibleEndpoints.Contains(Id))
                    return TOptional<Audio::FAudioPlatformDeviceInfo>();
#endif
                return Id.IsEmpty() ? TOptional<Audio::FAudioPlatformDeviceInfo>()
                    : Cache->FindActiveOutputDevice(FName(*Id));
            };
#if PLATFORM_WINDOWS && !UE_BUILD_SHIPPING && !UE_BUILD_TEST
            if (ProbeTopology.IsSet() && DeviceInfo.NumChannels > 0 && !DeviceInfo.DeviceId.IsEmpty()
                && Cache->FindActiveOutputDevice(FName(*DeviceInfo.DeviceId)).IsSet())
                HardwareEndpoint = DeviceInfo.DeviceId;
#endif
            if (DeviceInfo.NumChannels > 0 && FindActive(DeviceInfo.DeviceId).IsSet())
                ActiveId = DeviceInfo.DeviceId;

            const auto ExplicitOutput = FindActive(Preference);
            FString DefaultId;
            if (!ExplicitOutput.IsSet())
            {
#if PLATFORM_WINDOWS && !UE_BUILD_SHIPPING && !UE_BUILD_TEST
                if (ProbeTopology.IsSet()) DefaultId = ProbeTopology->DefaultEndpoint;
                else
#endif
                if (const auto DefaultOutput = Cache->FindDefaultOutputDevice(); DefaultOutput.IsSet())
                    DefaultId = DefaultOutput->DeviceId;
                if (!FindActive(DefaultId).IsSet()) DefaultId.Reset();
            }
            const FWowAudioOutputRoute Route = FWowAudioOutputRoute::Resolve(
                ExplicitOutput.IsSet() ? ExplicitOutput->DeviceId : FString(), DefaultId);
            DesiredId = Route.EndpointId;
            if (Route.ShouldRequest(ActiveId, LastTarget, FPlatformTime::Seconds(), RetryAt))
            {
                bAttempted = true;
                const FString& SwapId =
#if PLATFORM_WINDOWS && !UE_BUILD_SHIPPING && !UE_BUILD_TEST
                    // Resolve only the simulated default alias before entering the real backend.
                    ProbeTopology.IsSet() && Route.SwapId.IsEmpty() ? Route.EndpointId :
#endif
                    Route.SwapId;
                bAccepted = Platform->RequestDeviceSwap(SwapId, bForce, TEXT("WoW sound output routing"));
            }
        }
        Platform = nullptr;
        bComplete.Store(true);
    }

    void Cancel()
    {
        // Wait only for active mixer access. An unstarted command will see null.
        FScopeLock Lock(&Access);
        Platform = nullptr;
    }
};

void AWowAudioManager::CancelOutputQuery()
{
    if (PendingOutputQuery)
    {
        PendingOutputQuery->Cancel();
        PendingOutputQuery.Reset();
        OutputDeviceLease.Reset();
    }
}

void AWowAudioManager::UpdateOutputDevice()
{
    const double Now = FPlatformTime::Seconds();
    if (PendingOutputQuery)
    {
        if (!PendingOutputQuery->bComplete.Load()) return;
        auto Result = MoveTemp(PendingOutputQuery);
        OutputDeviceLease.Reset();
        if (CurrentOutputDeviceId != Result->ActiveId && !Result->ActiveId.IsEmpty())
            UE_LOG(LogWowAudioOutput, Log, TEXT("Audio mixer output opened"));
        CurrentOutputDeviceId = MoveTemp(Result->ActiveId);
#if PLATFORM_WINDOWS && !UE_BUILD_SHIPPING && !UE_BUILD_TEST
        ProbeHardwareEndpoint = MoveTemp(Result->HardwareEndpoint);
#endif

        if (Result->DesiredId.IsEmpty() || Result->DesiredId == CurrentOutputDeviceId)
        {
            LastOutputSwapTarget.Reset();
            NextOutputSwapRetryTime = 0.0;
        }
        else if (Result->bAttempted)
        {
            LastOutputSwapTarget = MoveTemp(Result->DesiredId);
            NextOutputSwapRetryTime = Now + (Result->bAccepted ? OutputAcceptedRetryInterval : OutputRejectedRetryInterval);
        }
    }

    if (Now < NextOutputQueryTime || !GetWorld() || !HasActorBegunPlay() || IsEngineExitRequested()) return;
    NextOutputQueryTime = Now + OutputQueryInterval;

    FAudioDeviceHandle Device = GetWorld()->GetAudioDevice();
    auto* Platform = Device.IsValid() ? GetPlatform(GetWorld()) : nullptr;
    if (!Platform || !Platform->GetDeviceInfoCache())
    {
        CurrentOutputDeviceId.Reset();
        return;
    }

    OutputDeviceLease = MoveTemp(Device);
    PendingOutputQuery = MakeShared<FWowOutputQuery, ESPMode::ThreadSafe>();
    PendingOutputQuery->Platform = Platform;
    PendingOutputQuery->Preference = AppliedOutputDriverId;
    PendingOutputQuery->LastTarget = LastOutputSwapTarget;
    PendingOutputQuery->RetryAt = NextOutputSwapRetryTime;
    PendingOutputQuery->bForce = bForceNextOutputSwap;
#if PLATFORM_WINDOWS && !UE_BUILD_SHIPPING && !UE_BUILD_TEST
    PendingOutputQuery->ProbeTopology = OutputProbeTopology;
#endif
    bForceNextOutputSwap = false;
    FAudioThread::RunCommandOnAudioThread([Query = PendingOutputQuery]() { Query->Run(); });
}

const UWowPcmSoundWave* AWowAudioManager::GetWorldPlayback() const
{
    if (bGlueMode || !bSoundEnabled || MasterVolume <= 0.0f) return nullptr;
    const auto* Music = bMusicAActive ? MusicComponentA.Get() : MusicComponentB.Get();
    if (bMusicEnabled && MusicVolume > 0.0f && Music && Music->IsPlaying())
        return Cast<UWowPcmSoundWave>(Music->Sound);
    if (bAmbienceEnabled && AmbienceVolume > 0.0f && AmbienceComponent && AmbienceComponent->IsPlaying())
        return Cast<UWowPcmSoundWave>(AmbienceComponent->Sound);
    return nullptr;
}

uint64 AWowAudioManager::GetWorldGeneratedBytes() const
{
    const auto* Playback = GetWorldPlayback();
    return Playback ? Playback->GeneratedBytes.Load() : 0;
}

uint32 AWowAudioManager::GetWorldPlaybackId() const
{
    const auto* Playback = GetWorldPlayback();
    return Playback ? Playback->GetUniqueID() : 0;
}
