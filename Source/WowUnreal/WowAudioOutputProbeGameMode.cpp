#include "WowAudioOutputProbeGameMode.h"

#include "Components/AudioComponent.h"
#include "Engine/World.h"
#include "HAL/PlatformProcess.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "WowAudioManager.h"
#include "WowPcmSoundWave.h"

DEFINE_LOG_CATEGORY_STATIC(LogWowAudioOutputProbe, Log, All);

AWowAudioOutputProbeGameMode::AWowAudioOutputProbeGameMode()
{
    bStartPlayersAsSpectators = true;
    PrimaryActorTick.bCanEverTick = true;
    PrimaryActorTick.TickInterval = 0.05f;
}

#if PLATFORM_WINDOWS && !UE_BUILD_SHIPPING && !UE_BUILD_TEST
namespace
{
struct FPhase
{
    const TCHAR* Name;
    bool bHideA;
    bool bDefaultB;
    bool bSelectDefault;
    bool bExpectB;
    bool bKeepCurrentOutput;
    double StableSeconds;
};

constexpr FPhase ControlPhase{TEXT("continuous"), false, false, false, false, true, 7.0};
constexpr FPhase SwapPhases[] = {
    {TEXT("baseline"), false, false, false, false, true, 1.0},
    {TEXT("explicit-default-changed"), false, true, false, false, true, 1.0},
    {TEXT("explicit-removed"), true, true, false, true, false, 1.0},
    {TEXT("explicit-returned"), false, true, false, false, false, 1.0},
    {TEXT("follow-default"), false, false, true, false, true, 1.0},
    {TEXT("default-changed"), false, true, false, true, false, 1.0},
    {TEXT("default-restored"), false, false, false, false, false, 1.0},
};
}
#endif

void AWowAudioOutputProbeGameMode::BeginPlay()
{
    Super::BeginPlay();
#if PLATFORM_WINDOWS && !UE_BUILD_SHIPPING && !UE_BUILD_TEST
    const TCHAR* CommandLine = FCommandLine::Get();
    FString Mode;
    FGuid TokenGuid;
    if (!FParse::Value(CommandLine, TEXT("WowAudioProbeDir="), Directory)
        || !FPaths::DirectoryExists(Directory) || FPaths::FileExists(Directory / TEXT("probe.ready"))
        || FPaths::FileExists(Directory / TEXT("probe.start"))
        || !FParse::Value(CommandLine, TEXT("WowAudioProbeToken="), Token)
        || !FGuid::ParseExact(Token, EGuidFormats::Digits, TokenGuid)
        || !FParse::Value(CommandLine, TEXT("WowAudioProbeMode="), Mode)
        || (Mode != TEXT("control") && Mode != TEXT("swap")))
    {
        Directory.Reset();
        Finish(false, TEXT("fresh probe directory, token and control or swap mode required"));
        return;
    }
    FParse::Value(CommandLine, TEXT("WowAudioProbeAlternate="), AlternateIndex);
    if (AlternateIndex < 1)
    {
        Finish(false, TEXT("alternate output index must be positive"));
        return;
    }
    bSwap = Mode == TEXT("swap");
    PreviousUnfocusedVolume = FApp::GetUnfocusedVolumeMultiplier();
    FApp::SetUnfocusedVolumeMultiplier(1.0f);
    bVolumeChanged = true;
    Audio = GetWorld()->SpawnActor<AWowAudioManager>();
    if (!Audio)
    {
        Finish(false, TEXT("could not spawn the audio manager"));
        return;
    }
    Deadline = FPlatformTime::Seconds() + 15.0;
#else
    UE_LOG(LogWowAudioOutputProbe, Error, TEXT("The XAudio2 output probe requires a Windows Development build"));
    FPlatformMisc::RequestExitWithStatus(false, 1, TEXT("WowAudioOutputProbeDisabled"));
#endif
}

void AWowAudioOutputProbeGameMode::EndPlay(const EEndPlayReason::Type Reason)
{
#if PLATFORM_WINDOWS && !UE_BUILD_SHIPPING && !UE_BUILD_TEST
    if (bVolumeChanged) FApp::SetUnfocusedVolumeMultiplier(PreviousUnfocusedVolume);
#endif
    Super::EndPlay(Reason);
}

void AWowAudioOutputProbeGameMode::Tick(float DeltaSeconds)
{
    Super::Tick(DeltaSeconds);
#if PLATFORM_WINDOWS && !UE_BUILD_SHIPPING && !UE_BUILD_TEST
    if (bFinished || !Audio) return;
    const double Now = FPlatformTime::Seconds();
    if (Now >= Deadline)
    {
        Finish(false, !bReady ? TEXT("two active XAudio2 outputs were not discovered") : !bRunning
            ? TEXT("process meter did not arm") : TEXT("output did not settle with advancing PCM"));
        return;
    }

    if (!bReady)
    {
        auto Endpoints = Audio->GetProbeEndpoints();
        const FString Active = Audio->GetCurrentOutputDeviceId();
        const int32 CurrentIndex = Endpoints.IndexOfByKey(Active);
        if (CurrentIndex == INDEX_NONE) return;
        Endpoints.RemoveAt(CurrentIndex);
        if (!Endpoints.IsValidIndex(AlternateIndex - 1)) return;

        EndpointA = Active;
        EndpointB = Endpoints[AlternateIndex - 1];
        Audio->OutputProbeTopology = FWowOutputProbeTopology{{EndpointA, EndpointB}, EndpointA};
        Audio->SelectedOutputDriverId = bSwap ? EndpointA : FString();
        Audio->RestartOutputDevice();
        const FString Ready = FString::Printf(TEXT("%u %s\n"), FPlatformProcess::GetCurrentProcessId(), *Token);
        bReady = FFileHelper::SaveStringToFile(Ready, *(Directory / TEXT("probe.ready")), FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
        if (!bReady) Finish(false, TEXT("could not publish process ownership marker"));
        Deadline = Now + 20.0;
        return;
    }

    if (!bRunning)
    {
        FString StartToken;
        if (!FFileHelper::LoadFileToString(StartToken, *(Directory / TEXT("probe.start")))
            || StartToken.TrimStartAndEnd() != Token || Audio->ProbeHardwareEndpoint != EndpointA)
            return;
        StartTone();
        return;
    }

    const FPhase& Phase = bSwap ? SwapPhases[PhaseIndex] : ControlPhase;
    const FString& Active = Audio->ProbeHardwareEndpoint;
    const FString& Expected = Phase.bExpectB ? EndpointB : EndpointA;
    const auto* Wave = Cast<UWowPcmSoundWave>(Audio->MusicComponentA->Sound);
    if (!Wave || Wave->GetUniqueID() != WaveId)
    {
        Finish(false, TEXT("procedural PCM source was replaced"));
        return;
    }
    const uint64 Generated = Wave->GeneratedBytes.Load();
    if ((!Active.IsEmpty() && Active != EndpointA && Active != EndpointB)
        || (Phase.bKeepCurrentOutput && Active != Expected))
    {
        Finish(false, TEXT("an output changed when the route should have held"));
        return;
    }
    if (Active != Expected || Generated == 0)
    {
        StableSince = 0.0;
        return;
    }
    if (StableSince == 0.0)
    {
        StableSince = Now;
        StableBytes = Generated;
        WriteEvent(TEXT("observed"), Phase.Name, Phase.bExpectB ? TEXT('B') : TEXT('A'));
    }
    if (Now - StableSince < Phase.StableSeconds || Generated <= StableBytes) return;

    WriteEvent(TEXT("settled"), Phase.Name, Phase.bExpectB ? TEXT('B') : TEXT('A'));
    if (!bSwap || PhaseIndex + 1 == UE_ARRAY_COUNT(SwapPhases)) Finish(true, TEXT(""));
    else
    {
        ++PhaseIndex;
        StartPhase();
    }
#endif
}

#if PLATFORM_WINDOWS && !UE_BUILD_SHIPPING && !UE_BUILD_TEST
void AWowAudioOutputProbeGameMode::StartTone()
{
    constexpr int32 Rate = 48000;
    auto Pcm = MakeShared<TArray<uint8>, ESPMode::ThreadSafe>();
    Pcm->SetNumUninitialized(Rate * sizeof(int16));
    for (int32 Frame = 0; Frame < Rate; ++Frame)
    {
        const int16 Sample = static_cast<int16>(256.0 * FMath::Sin(2.0 * UE_DOUBLE_PI * 997.0 * Frame / Rate));
        FMemory::Memcpy(Pcm->GetData() + Frame * sizeof(Sample), &Sample, sizeof(Sample));
    }
    auto* Wave = NewObject<UWowPcmSoundWave>(Audio);
    Wave->Pcm = Pcm;
    Wave->bRepeat = true;
    Wave->SetSampleRate(Rate);
    Wave->NumChannels = 1;
    Wave->Duration = INDEFINITELY_LOOPING_DURATION;
    Wave->VirtualizationMode = EVirtualizationMode::PlayWhenSilent;
    Wave->SoundGroup = ESoundGroup::SOUNDGROUP_UI;
    WaveId = Wave->GetUniqueID();
    Audio->MusicComponentA->SetVolumeMultiplier(1.0f);
    Audio->MusicComponentA->SetSound(Wave);
    Audio->MusicComponentA->Play();
    bRunning = true;
    StartPhase();
}

void AWowAudioOutputProbeGameMode::StartPhase()
{
    const FPhase& Phase = bSwap ? SwapPhases[PhaseIndex] : ControlPhase;
    WriteEvent(TEXT("begin"), Phase.Name, Phase.bExpectB ? TEXT('B') : TEXT('A'));
    FWowOutputProbeTopology Topology;
    if (!Phase.bHideA) Topology.VisibleEndpoints.Add(EndpointA);
    Topology.VisibleEndpoints.Add(EndpointB);
    Topology.DefaultEndpoint = Phase.bDefaultB ? EndpointB : EndpointA;
    Audio->OutputProbeTopology = MoveTemp(Topology);
    Audio->NextOutputQueryTime = 0.0;
    if (Phase.bSelectDefault)
    {
        Audio->SetUiOption(TEXT("sound_outputdriverindex"), TEXT("0"));
        Audio->RestartOutputDevice();
    }
    StableSince = 0.0;
    Deadline = FPlatformTime::Seconds() + (bSwap ? 12.0 : 11.0);
}

void AWowAudioOutputProbeGameMode::WriteEvent(const TCHAR* Event, const TCHAR* Phase, TCHAR Expected, const TCHAR* Reason)
{
    const uint64 Qpc100ns = static_cast<uint64>(FPlatformTime::Cycles64() * FPlatformTime::GetSecondsPerCycle64() * 1.0e7);
    const FString Active = Audio ? Audio->ProbeHardwareEndpoint : FString();
    const TCHAR Output = Active.IsEmpty() ? TEXT('-') : Active == EndpointA ? TEXT('A') : Active == EndpointB ? TEXT('B') : TEXT('?');
    const uint64 Bytes = Audio ? Audio->GetWorldGeneratedBytes() : 0;
    const FString Row = FString::Printf(TEXT("{\"event\":\"%s\",\"phase\":\"%s\",\"qpc100ns\":%llu,\"expected\":\"%c\",\"actual\":\"%c\",\"wave\":%u,\"pcmBytes\":%llu,\"reason\":\"%s\"}"),
        Event, Phase, Qpc100ns, Expected, Output, WaveId, Bytes, Reason);
    Timeline.Add(Row);
    UE_LOG(LogWowAudioOutputProbe, Log, TEXT("%s"), *Row);
}

void AWowAudioOutputProbeGameMode::Finish(bool bPassed, const TCHAR* Reason)
{
    bFinished = true;
    const TCHAR* PhaseName = bRunning ? (bSwap ? SwapPhases[PhaseIndex].Name : ControlPhase.Name) : TEXT("setup");
    WriteEvent(bPassed ? TEXT("passed") : TEXT("failed"), PhaseName, TEXT('-'), Reason);
    if (!Directory.IsEmpty())
        bPassed &= FFileHelper::SaveStringArrayToFile(Timeline, *(Directory / TEXT("probe-timeline.jsonl")), FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
    FPlatformMisc::RequestExitWithStatus(false, bPassed ? 0 : 1, TEXT("WowAudioOutputProbeDone"));
}
#endif
