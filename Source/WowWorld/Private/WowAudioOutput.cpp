#include "WowAudioManager.h"

#include "AudioDeviceManager.h"
#include "AudioMixerDevice.h"
#include "AudioThread.h"
#include "Components/AudioComponent.h"
#include "Engine/World.h"
#include "HAL/FileManager.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/Paths.h"
#include "WowPcmSoundWave.h"

DEFINE_LOG_CATEGORY_STATIC(LogWowAudioOutput, Log, All);

namespace
{
constexpr const TCHAR* DefaultDriverName = TEXT("System Default");
constexpr const TCHAR* DriverIdKey = TEXT("OutputDriverId");
constexpr double OutputQueryInterval = 0.25;
constexpr double OutputSwapTimeout = 5.0;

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
    if (!SelectedOutputDriverId.IsEmpty())
    {
        OutputDriverToApply = SelectedOutputDriverId;
        OutputRequestDeadline = FPlatformTime::Seconds() + OutputSwapTimeout;
    }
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

    OutputDriverToApply = SelectedOutputDriverId;
    OutputRequestDeadline = FPlatformTime::Seconds() + OutputSwapTimeout;
    NextOutputQueryTime = 0.0;
    UpdateOutputDevice();
}

void AWowAudioManager::UpdateOutputDevice()
{
    const double Now = FPlatformTime::Seconds();
    if (bOutputQueryInFlight || Now < NextOutputQueryTime || !GetWorld()) return;
    NextOutputQueryTime = Now + OutputQueryInterval;

    if (OutputEndpointInFlight.IsSet() && Now >= OutputSwapDeadline)
    {
        OutputEndpointInFlight.Reset();
        UE_LOG(LogWowAudioOutput, Warning, TEXT("Timed out waiting for the audio mixer to open the requested output"));
    }
    if (OutputDriverToApply.IsSet() && Now >= OutputRequestDeadline)
    {
        OutputDriverToApply.Reset();
        UE_LOG(LogWowAudioOutput, Warning, TEXT("The audio mixer did not accept the requested output"));
    }

    FAudioDeviceHandle Device = GetWorld()->GetAudioDevice();
    auto* Platform = Device.IsValid() ? GetPlatform(GetWorld()) : nullptr;
    if (!Platform || !Platform->GetDeviceInfoCache()) return;

    bOutputQueryInFlight = true;
    const TOptional<FString> Request = OutputEndpointInFlight.IsSet() ? TOptional<FString>() : OutputDriverToApply;
    const TWeakObjectPtr<AWowAudioManager> WeakThis(this);

    // Keep the mixer alive through its audio-thread command. The only actor access
    // is on the game thread, and the callback releases the handle there as well.
    FAudioThread::RunCommandOnAudioThread([Device = MoveTemp(Device), Platform, Request, WeakThis]() mutable
    {
        const auto DeviceInfo = Platform->GetPlatformDeviceInfo();
        FString ActiveId = DeviceInfo.NumChannels > 0 ? DeviceInfo.DeviceId : FString();
        FString EndpointId;
        bool bAccepted = false;
        if (Request.IsSet())
        {
            const auto* Cache = Platform->GetDeviceInfoCache();
            const auto ExplicitOutput = Request->IsEmpty()
                ? TOptional<Audio::FAudioPlatformDeviceInfo>()
                : Cache->FindActiveOutputDevice(FName(**Request));
            const auto Output = ExplicitOutput.IsSet() ? ExplicitOutput : Cache->FindDefaultOutputDevice();
            if (Output.IsSet())
            {
                EndpointId = Output->DeviceId;
                bAccepted = EndpointId == ActiveId || Platform->RequestDeviceSwap(
                    ExplicitOutput.IsSet() ? EndpointId : FString(), true, TEXT("WoW sound output settings"));
            }
        }

        FAudioThread::RunCommandOnGameThread([Device = MoveTemp(Device), Request, WeakThis,
            ActiveId = MoveTemp(ActiveId), EndpointId = MoveTemp(EndpointId), bAccepted]() mutable
        {
            Device.Reset();
            auto* Self = WeakThis.Get();
            if (!Self || !Self->HasActorBegunPlay()) return;

            Self->bOutputQueryInFlight = false;
            if (Self->CurrentOutputDeviceId != ActiveId && !ActiveId.IsEmpty())
                UE_LOG(LogWowAudioOutput, Log, TEXT("Audio mixer output opened"));
            Self->CurrentOutputDeviceId = MoveTemp(ActiveId);

            if (Self->OutputEndpointInFlight.IsSet() && *Self->OutputEndpointInFlight == Self->CurrentOutputDeviceId)
                Self->OutputEndpointInFlight.Reset();
            if (bAccepted)
            {
                if (Self->OutputDriverToApply == Request) Self->OutputDriverToApply.Reset();
                if (EndpointId != Self->CurrentOutputDeviceId)
                {
                    Self->OutputEndpointInFlight = MoveTemp(EndpointId);
                    Self->OutputSwapDeadline = FPlatformTime::Seconds() + OutputSwapTimeout;
                }
            }
        });
    });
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
