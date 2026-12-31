#include "WowAudioManager.h"
#include "Mpq/MpqManager.h"
#include "Formats/Dbc/DbcStore.h"
#include "Components/AudioComponent.h"
#include "Sound/SoundWave.h"
#include "Sound/SoundAttenuation.h"
#include "Coord/WowCoordinate.h"
#include "Kismet/GameplayStatics.h"
#include "WowPcmSoundWave.h"
#include "Async/Async.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Internationalization/Regex.h"
#if WITH_DR_LIBS_MP3
#include "dr_libs_mp3decoder.h"
#endif

DEFINE_LOG_CATEGORY_STATIC(LogWowAudio, Log, All);

namespace
{
FString SoundEntryFilePath(const FSoundEntriesDbcEntry& Entry, const FString& FileName)
{
    const TCHAR* Directory = Entry.DirectoryBase.IsEmpty() ? TEXT("Sound") : *Entry.DirectoryBase;
    return FString::Printf(TEXT("%s\\%s"), Directory, *FileName);
}
}

AWowAudioManager::AWowAudioManager()
{
    PrimaryActorTick.bCanEverTick = true;
    PrimaryActorTick.TickInterval = 0.05f; // 20Hz for smooth crossfade
}

void AWowAudioManager::BeginPlay()
{
    Super::BeginPlay();

    // Create two music audio components for crossfading (A/B pattern)
    MusicComponentA = NewObject<UAudioComponent>(this, TEXT("MusicA"));
    MusicComponentA->SetupAttachment(GetRootComponent());
    MusicComponentA->bAutoActivate = false;
    MusicComponentA->bIsUISound = true; // Non-positional
    MusicComponentA->RegisterComponent();

    MusicComponentB = NewObject<UAudioComponent>(this, TEXT("MusicB"));
    MusicComponentB->SetupAttachment(GetRootComponent());
    MusicComponentB->bAutoActivate = false;
    MusicComponentB->bIsUISound = true;
    MusicComponentB->RegisterComponent();

    AmbienceComponent = NewObject<UAudioComponent>(this, TEXT("Ambience"));
    AmbienceComponent->SetupAttachment(GetRootComponent());
    AmbienceComponent->bAutoActivate = false;
    AmbienceComponent->bIsUISound = true;
    AmbienceComponent->RegisterComponent();

    UE_LOG(LogWowAudio, Log, TEXT("Audio manager initialized"));
    LoadAudioPreferences();
}

void AWowAudioManager::Tick(float DeltaTime)
{
    Super::Tick(DeltaTime);
    UpdateOutputDevice();
    UpdateGlue();
    for(int32 I=GlueEffects.Num()-1;I>=0;--I) if(FPlatformTime::Seconds()>=GlueEffectDeadlines[I])
    {if(GlueEffects[I]) GlueEffects[I]->DestroyComponent();GlueEffects.RemoveAtSwap(I);GlueEffectDeadlines.RemoveAtSwap(I);GlueEffectGains.RemoveAtSwap(I);}

    // Handle crossfade
    if (CrossfadeProgress < 1.0f)
    {
        CrossfadeProgress = FMath::Min(CrossfadeProgress + DeltaTime / CrossfadeDuration, 1.0f);

        float FadeIn = CrossfadeProgress;
        float FadeOut = 1.0f - CrossfadeProgress;

        UAudioComponent* ActiveComp = bMusicAActive ? MusicComponentA : MusicComponentB;
        UAudioComponent* FadingComp = bMusicAActive ? MusicComponentB : MusicComponentA;

        const float Volume=bSoundEnabled && bMusicEnabled?MusicVolume*MasterVolume:0;
        if (ActiveComp) ActiveComp->SetVolumeMultiplier(FadeIn * Volume);
        if (FadingComp) FadingComp->SetVolumeMultiplier(FadeOut * Volume);

        if (CrossfadeProgress >= 1.0f && FadingComp)
        {
            FadingComp->Stop();
        }
    }
}

bool AWowAudioManager::GetUiOption(const FString& Name,FString& Value) const
{
    if(GetOutputDriverOption(Name, Value)) return true;
    if(Name==TEXT("sound_mastervolume")) Value=FString::SanitizeFloat(MasterVolume);
    else if(Name==TEXT("sound_musicvolume")) Value=FString::SanitizeFloat(MusicVolume);
    else if(Name==TEXT("sound_ambiencevolume")) Value=FString::SanitizeFloat(AmbienceVolume);
    else if(Name==TEXT("sound_sfxvolume")) Value=FString::SanitizeFloat(EffectsVolume);
    else if(Name==TEXT("sound_enableall") || Name==TEXT("sound_enableallsound")) Value=bSoundEnabled?TEXT("1"):TEXT("0");
    else if(Name==TEXT("sound_enablemusic")) Value=bMusicEnabled?TEXT("1"):TEXT("0");
    else if(Name==TEXT("sound_enableambience")) Value=bAmbienceEnabled?TEXT("1"):TEXT("0");
    else if(Name==TEXT("sound_enablesfx")) Value=bEffectsEnabled?TEXT("1"):TEXT("0");
    else return false;
    return true;
}
bool AWowAudioManager::SetUiOption(const FString& Name,const FString& Value)
{
    if (Name == TEXT("sound_outputdriverindex") || Name == TEXT("sound_outputdrivername"))
        return SetOutputDriverOption(Name, Value);
    // AudioOptionsPanels.lua and the login mixer use different names for
    // the same master switch. Keep a single persisted key across both screens.
    const FString MixerName = Name == TEXT("sound_enableallsound") ? TEXT("sound_enableall") : Name;
    if (!ApplyMixerOption(MixerName, Value)) return false;
    SaveAudioPreference(MixerName, Value);
    return true;
}

bool AWowAudioManager::ApplyMixerOption(const FString& Name, const FString& Value)
{
    const float Volume=FMath::Clamp(FCString::Atof(*Value),0.f,1.f); const bool Enabled=Value.ToBool() || FCString::Atof(*Value)!=0;
    if(Name==TEXT("sound_mastervolume")) MasterVolume=Volume;
    else if(Name==TEXT("sound_musicvolume")) MusicVolume=Volume;
    else if(Name==TEXT("sound_ambiencevolume")) AmbienceVolume=Volume;
    else if(Name==TEXT("sound_sfxvolume")) EffectsVolume=Volume;
    else if(Name==TEXT("sound_enableall")) bSoundEnabled=Enabled;
    else if(Name==TEXT("sound_enablemusic")) bMusicEnabled=Enabled;
    else if(Name==TEXT("sound_enableambience")) bAmbienceEnabled=Enabled;
    else if(Name==TEXT("sound_enablesfx")) bEffectsEnabled=Enabled;
    else return false;
    ApplyVolumes();
    return true;
}
void AWowAudioManager::ApplyVolumes()
{
    if (CinematicSound) CinematicSound->SetVolumeMultiplier(bSoundEnabled && bEffectsEnabled ? MasterVolume * EffectsVolume * CinematicGain : 0);
    const float Volume=(bSoundEnabled && bMusicEnabled?MusicVolume*MasterVolume:0)*(bGlueMode?GlueMusicGain:1);
    auto* Active=bMusicAActive?MusicComponentA.Get():MusicComponentB.Get(); auto* Fading=bMusicAActive?MusicComponentB.Get():MusicComponentA.Get();
    if(Active) Active->SetVolumeMultiplier(CrossfadeProgress*Volume);
    if(Fading) Fading->SetVolumeMultiplier((1-CrossfadeProgress)*Volume);
    if(AmbienceComponent) AmbienceComponent->SetVolumeMultiplier(bSoundEnabled && bAmbienceEnabled?AmbienceVolume*MasterVolume*(bGlueMode?GlueAmbienceGain:1):0);
    for(int32 I=0;I<GlueEffects.Num();++I) if(GlueEffects[I]) GlueEffects[I]->SetVolumeMultiplier(bSoundEnabled && bEffectsEnabled?MasterVolume*EffectsVolume*GlueEffectGains[I]:0);
}

void AWowAudioManager::SetCurrentZone(uint32 ZoneId, uint32 AreaId)
{
    if(bGlueMode) return;
    if (ZoneId == CurrentZoneId && AreaId == CurrentAreaId)
    {
        return;
    }

    CurrentZoneId = ZoneId;
    CurrentAreaId = AreaId;

    // Look up zone music from AreaTable.dbc
    const FAreaTableDbcEntry* AreaEntry = FDbcStore::Get().AreaTable().GetById(AreaId);
    if (!AreaEntry)
    {
        AreaEntry = FDbcStore::Get().AreaTable().GetById(ZoneId);
    }

    if (AreaEntry)
    {
        if (AreaEntry->ZoneMusicID) ZoneMusicId = AreaEntry->ZoneMusicID;
        if (AreaEntry->AmbienceID) ZoneAmbienceId = AreaEntry->AmbienceID;
        ApplyZoneSounds();
    }

    UE_LOG(LogWowAudio, Log, TEXT("Zone changed: zone=%d area=%d musicId=%d ambienceId=%d"),
        ZoneId, AreaId, PendingZoneMusicId, PendingAmbienceId);
}

void AWowAudioManager::SetScreenEffectSounds(uint32 AmbienceId, uint32 MusicId)
{
    if (bGlueMode || (OverrideMusicId == MusicId && OverrideAmbienceId == AmbienceId)) return;
    OverrideMusicId = MusicId;
    OverrideAmbienceId = AmbienceId;
    ApplyZoneSounds();
}

void AWowAudioManager::ApplyZoneSounds()
{
    // Keep tracking the real zone under a spell. Each sound can be overridden independently.
    const uint32 Music = OverrideMusicId ? OverrideMusicId : ZoneMusicId;
    const uint32 Ambience = OverrideAmbienceId ? OverrideAmbienceId : ZoneAmbienceId;
    if (Music != PendingZoneMusicId)
    {
        PendingZoneMusicId = Music;
        if (Music) UpdateMusic();
        else
        {
            if (MusicComponentA) MusicComponentA->Stop();
            if (MusicComponentB) MusicComponentB->Stop();
        }
    }
    if (Ambience != PendingAmbienceId)
    {
        PendingAmbienceId = Ambience;
        if (Ambience) UpdateAmbience();
        else if (AmbienceComponent) AmbienceComponent->Stop();
    }
}

void AWowAudioManager::UpdateMusic()
{
    if (!Mpq || PendingZoneMusicId == 0) return;

    const FZoneMusicDbcEntry* ZoneMusic = FDbcStore::Get().ZoneMusic().GetById(PendingZoneMusicId);
    if (!ZoneMusic) return;

    // Pick day or night variant
    uint32 SoundId = bIsDaytime ? ZoneMusic->SoundDayID : ZoneMusic->SoundNightID;
    if (SoundId == 0) SoundId = ZoneMusic->SoundDayID; // Fallback to day

    const auto* Entry = FDbcStore::Get().SoundEntries().GetById(SoundId);
    TArray<FString, TInlineAllocator<10>> Available;
    int32 Declared = 0;
    if (Entry)
    {
        for (const FString& FileName : Entry->FileDataID)
        {
            if (FileName.IsEmpty()) continue;
            ++Declared;
            FString Path = SoundEntryFilePath(*Entry, FileName);
            if (Mpq->FileExists(Path)) Available.Add(MoveTemp(Path));
        }
    }
    if (Available.Num() < Declared)
    {
        UE_LOG(LogWowAudio, Display, TEXT("ZoneMusic %u (SoundEntry %u): %d of %d files unavailable in MPQs"),
            PendingZoneMusicId, SoundId, Declared - Available.Num(), Declared);
    }
    if (Available.IsEmpty())
    {
        UE_LOG(LogWowAudio, Warning, TEXT("No available music file for ZoneMusic %u (SoundEntry %u)"),
            PendingZoneMusicId, SoundId);
        return;
    }

    FString FilePath;
    USoundWave* Sound = nullptr;
    while (!Available.IsEmpty() && !Sound)
    {
        const int32 Index = FMath::RandRange(0, Available.Num() - 1);
        FilePath = MoveTemp(Available[Index]);
        Available.RemoveAtSwap(Index);
        Sound = LoadSoundFromMpq(FilePath, true);
        if (!Sound)
        {
            UE_LOG(LogWowAudio, Warning, TEXT("Failed to load music: %s (ZoneMusic %u, SoundEntry %u)"),
                *FilePath, PendingZoneMusicId, SoundId);
        }
    }
    if (!Sound) return;

    // Start crossfade — switch active component
    bMusicAActive = !bMusicAActive;
    UAudioComponent* NewActive = bMusicAActive ? MusicComponentA : MusicComponentB;
    NewActive->SetSound(Sound);
    NewActive->SetVolumeMultiplier(0.0f); // Start silent, crossfade will ramp up
    NewActive->Play();
    CrossfadeProgress = 0.0f;

    UE_LOG(LogWowAudio, Log, TEXT("Playing music: %s (ZoneMusic %d, %s)"),
        *FilePath, PendingZoneMusicId, bIsDaytime ? TEXT("day") : TEXT("night"));
}

void AWowAudioManager::UpdateAmbience()
{
    if (!Mpq || PendingAmbienceId == 0) return;

    const FSoundAmbienceDbcEntry* Ambience = FDbcStore::Get().SoundAmbience().GetById(PendingAmbienceId);
    if (!Ambience) return;

    uint32 SoundId = bIsDaytime ? Ambience->DayAmbience : Ambience->NightAmbience;
    if (SoundId == 0) SoundId = Ambience->DayAmbience;
    if (SoundId == 0) return;

    FString FilePath = GetSoundFilePath(SoundId);
    if (FilePath.IsEmpty()) return;

    USoundWave* Sound = LoadSoundFromMpq(FilePath,true);
    if (!Sound) return;

    if (AmbienceComponent)
    {
        AmbienceComponent->Stop();
        AmbienceComponent->SetSound(Sound);
        AmbienceComponent->SetVolumeMultiplier(bSoundEnabled && bAmbienceEnabled?AmbienceVolume * MasterVolume:0);
        AmbienceComponent->Play();

        UE_LOG(LogWowAudio, Log, TEXT("Playing ambience: %s (AmbienceId %d, %s)"),
            *FilePath, PendingAmbienceId, bIsDaytime ? TEXT("day") : TEXT("night"));
    }
}

FString AWowAudioManager::GetSoundFilePath(uint32 SoundEntryId)
{
    const FSoundEntriesDbcEntry* SoundEntry = FDbcStore::Get().SoundEntries().GetById(SoundEntryId);
    if (!SoundEntry) return FString();

    // Pick a random file from the entry's file list
    TArray<FString> ValidFiles;
    for (int32 i = 0; i < 10; i++)
    {
        if (!SoundEntry->FileDataID[i].IsEmpty())
        {
            ValidFiles.Add(SoundEntry->FileDataID[i]);
        }
    }

    if (ValidFiles.Num() == 0) return FString();

    return SoundEntryFilePath(*SoundEntry, ValidFiles[FMath::RandRange(0, ValidFiles.Num() - 1)]);
}

void AWowAudioManager::PlaySoundEffect(uint32 SoundEntryId, TOptional<FVector> Location, uint64 ReactionSource, bool bFromPacket)
{
    if (!Mpq || !bSoundEnabled || !bEffectsEnabled) return;
    if (ReactionSource)
    {
        for (auto It = CreatureReactionAudio.CreateIterator(); It; ++It)
        {
            UAudioComponent* Active = It.Value().Get();
            if (!Active || !Active->IsPlaying()) It.RemoveCurrent();
            else if (It.Key() == ReactionSource) return;
        }
    }

    FString FilePath = GetSoundFilePath(SoundEntryId);
    if (FilePath.IsEmpty()) return;

    USoundWave* Sound = LoadSoundFromMpq(FilePath);
    if (!Sound) return;

    UAudioComponent* Component = nullptr;
    const float Volume = MasterVolume * EffectsVolume;
    if (Location.IsSet())
    {
        const auto* Entry = FDbcStore::Get().SoundEntries().GetById(SoundEntryId);
        if (!Entry) return;
        auto* Attenuation = NewObject<USoundAttenuation>(this);
        auto& Settings = Attenuation->Attenuation;
        if (Entry->DistanceCutoff > Entry->MinDistance)
        {
            Settings.AttenuationShapeExtents.X = FMath::Max(0.f, Entry->MinDistance) * FWowCoordinate::SCALE;
            Settings.FalloffDistance = (Entry->DistanceCutoff - Entry->MinDistance) * FWowCoordinate::SCALE;
        }
        Component = UGameplayStatics::SpawnSoundAtLocation(this, Sound, Location.GetValue(),
            FRotator::ZeroRotator, Volume * Entry->VolumeFloat, 1.f, 0.f, Attenuation);
    }
    else Component = UGameplayStatics::SpawnSound2D(this, Sound, Volume);
    if (Component)
    {
        if (bFromPacket)
        {
            static const bool bAudit = FParse::Param(FCommandLine::Get(), TEXT("WowPacketAudit"));
            if (bAudit) UE_LOG(LogWowAudio, Log, TEXT("server-direct-sound kit=%u"), SoundEntryId);
        }
        // Stop finite procedural sources once their remaining audio is silence.
        if (ReactionSource) CreatureReactionAudio.Add(ReactionSource, Component);
        FTimerHandle Handle;
        TWeakObjectPtr<UAudioComponent> Weak = Component;
        GetWorldTimerManager().SetTimer(Handle,[Weak](){if(Weak.IsValid()) Weak->Stop();},Sound->Duration+.05f,false);
    }
}

AWowAudioManager::FDecodedSound AWowAudioManager::DecodeSound(const TArray<uint8>& Raw)
{
    FDecodedSound Decoded;if(Raw.Num()<12 || Raw.Num()>64*1024*1024) return Decoded;
    auto Pcm=MakeShared<TArray<uint8>,ESPMode::ThreadSafe>();
    if(!FMemory::Memcmp(Raw.GetData(),"RIFF",4) && !FMemory::Memcmp(Raw.GetData()+8,"WAVE",4))
    {
        uint16 Format=0,Bits=0;int32 DataOffset=0,DataSize=0;
        for(int64 Offset=12;Offset+8<=Raw.Num();)
        {
            const auto* Chunk=Raw.GetData()+Offset;uint32 Size=0;FMemory::Memcpy(&Size,Chunk+4,4);
            if(Offset+8+Size>Raw.Num()) return {};
            if(!FMemory::Memcmp(Chunk,"fmt ",4) && Size>=16)
            {
                FMemory::Memcpy(&Format,Chunk+8,2);FMemory::Memcpy(&Decoded.Channels,Chunk+10,2);
                FMemory::Memcpy(&Decoded.Rate,Chunk+12,4);FMemory::Memcpy(&Bits,Chunk+22,2);
            }
            if(!FMemory::Memcmp(Chunk,"data",4)){DataOffset=int32(Offset+8);DataSize=Size;}
            Offset+=8+int64(Size)+(Size&1);
        }
        if(Format!=1 || (Bits!=8 && Bits!=16) || Decoded.Channels<1 || Decoded.Channels>2 || !Decoded.Rate || !DataSize) return {};
        if(Bits==16) Pcm->Append(Raw.GetData()+DataOffset,DataSize);
        else
        {
            Pcm->SetNumUninitialized(DataSize*2);
            for(int32 I=0;I<DataSize;++I){const int16 Sample=(int32(Raw[DataOffset+I])-128)*256;FMemory::Memcpy(Pcm->GetData()+I*2,&Sample,2);}
        }
    }
    else
    {
#if WITH_DR_LIBS_MP3
        // UE's bundled dr_libs static decoder: no subprocess, loose MP3 or
        // additional runtime installation. Decode() returns frames per channel.
        FMP3Decoder Decoder;float Samples[2304];int32 Offset=0;
        while(Offset<Raw.Num())
        {
            FMP3Decoder::FFrameInfo Info;const int32 Frames=Decoder.Decode(&Info,Samples,UE_ARRAY_COUNT(Samples),Raw.GetData()+Offset,Raw.Num()-Offset);
            if(Info.NumFrameBytes<=0 || Info.NumFrameBytes>Raw.Num()-Offset) break;Offset+=Info.NumFrameBytes;
            if(Frames<=0) continue;
            if(Frames>1152 || Info.NumChannels<1 || Info.NumChannels>2 || Info.SampleRate<8000 || Info.SampleRate>192000 ||
                (Decoded.Rate && (Decoded.Rate!=Info.SampleRate || Decoded.Channels!=Info.NumChannels))) return {};
            Decoded.Rate=Info.SampleRate;Decoded.Channels=Info.NumChannels;const int32 Count=Frames*Info.NumChannels;
            if(Pcm->Num()>256*1024*1024-Count*2) return {};
            const int32 Begin=Pcm->AddUninitialized(Count*2);
            for(int32 I=0;I<Count;++I){const int16 V=int16(FMath::RoundToInt(FMath::Clamp(Samples[I],-1.f,1.f)*32767));FMemory::Memcpy(Pcm->GetData()+Begin+I*2,&V,2);}
        }
#else
        return {};
#endif
    }
    if(Pcm->IsEmpty() || !Decoded.Rate || !Decoded.Channels || Pcm->Num()%(Decoded.Channels*2)) return {};
    Decoded.Pcm=Pcm;return Decoded;
}
USoundWave* AWowAudioManager::LoadSoundFromMpq(const FString& FilePath,bool bLoop)
{
    if(!Mpq) return nullptr;
    if(!SoundCache.Contains(FilePath))
    {
        TArray<uint8> Raw;if(!Mpq->ReadFile(FilePath,Raw)) return nullptr;
        auto Decoded=DecodeSound(Raw);if(!Decoded.Pcm) return nullptr;SoundCache.Add(FilePath,MoveTemp(Decoded));
    }
    const auto& Decoded=SoundCache[FilePath];auto* Wave=NewObject<UWowPcmSoundWave>(this);
    Wave->Pcm=Decoded.Pcm;Wave->bRepeat=bLoop;Wave->SetSampleRate(Decoded.Rate);Wave->NumChannels=Decoded.Channels;
    Wave->Duration=bLoop?INDEFINITELY_LOOPING_DURATION:float(Decoded.Pcm->Num())/(Decoded.Rate*Decoded.Channels*2);
    Wave->VirtualizationMode=EVirtualizationMode::PlayWhenSilent;
    Wave->SoundGroup=ESoundGroup::SOUNDGROUP_UI;return Wave;
}
void AWowAudioManager::SetGlueMode(bool Enabled, const FString& MusicOverride)
{
    if (bGlueMode == Enabled && (!Enabled || GlueMusicOverride == MusicOverride)) return;

    bGlueMode = Enabled;
    bGlueRequested = false;
    GlueMusicOverride = Enabled ? MusicOverride : FString();
    GlueMusicPath.Reset();
    GlueMusicGain = GlueAmbienceGain = 1.0f;
    for (auto* Component : {MusicComponentA.Get(), MusicComponentB.Get(), AmbienceComponent.Get()})
    {
        if (!Component) continue;
        Component->Stop();
        Component->SetSound(nullptr);
    }
    StopGlueEffects();
    CrossfadeProgress = 1.0f;
    bMusicAActive = true;
    CurrentZoneId = CurrentAreaId = PendingZoneMusicId = PendingAmbienceId = 0;
    ZoneMusicId = ZoneAmbienceId = OverrideMusicId = OverrideAmbienceId = 0;

    if (!Enabled)
    {
        // Workers own their compressed bytes. Dropping their futures does not wait for them.
        GlueDecodes.Reset();
        for (const FString& Path : GlueMusicPaths) SoundCache.Remove(Path);
        GlueMusicPaths.Reset();
    }
}

void AWowAudioManager::UpdateGlue()
{
    const auto& Dbc = FDbcStore::Get();
    if (!bGlueMode || !Mpq || !MusicComponentA || !AmbienceComponent || !Dbc.IsDeferredLoaded() || MusicComponentA->Sound) return;

    if (!bGlueRequested)
    {
        bGlueRequested = true;
        FString MusicName = GlueMusicOverride;
        if (MusicName.IsEmpty())
        {
            TArray<uint8> Raw;
            if (!Mpq->ReadFile(TEXT("Interface\\GlueXML\\GlueParent.lua"), Raw)) return;
            const FUTF8ToTCHAR Text(reinterpret_cast<const ANSICHAR*>(Raw.GetData()), Raw.Num());
            const FString GlueScript(Text.Length(), Text.Get());
            FRegexMatcher Match(FRegexPattern(TEXT("CurrentGlueMusic\\s*=\\s*\"([^\"]+)\"")), GlueScript);
            if (!Match.FindNext()) return;
            MusicName = Match.GetCaptureGroup(1);
        }

        const auto* Entry = Dbc.SoundEntries().GetAll().FindByPredicate([&MusicName](const auto& Sound) { return Sound.Name == MusicName; });
        if (!Entry) return;
        GlueMusicPath = GetSoundFilePath(Entry->ID);
        if (GlueMusicPath.IsEmpty()) return;
        GlueMusicGain = Entry->VolumeFloat;
        GlueMusicPaths.Add(GlueMusicPath);

        if (!SoundCache.Contains(GlueMusicPath) && !GlueDecodes.Contains(GlueMusicPath))
        {
            TArray<uint8> Raw;
            if (!Mpq->ReadFile(GlueMusicPath, Raw)) return;
            GlueDecodes.Add(GlueMusicPath, Async(EAsyncExecution::ThreadPool, [Data = MoveTemp(Raw)]() { return DecodeSound(Data); }));
        }
    }

    // A previous tab can finish decoding after the switch. Only use the selected path.
    if (auto* Decode = GlueDecodes.Find(GlueMusicPath))
    {
        if (!Decode->IsReady()) return;
        auto Decoded = Decode->Consume();
        GlueDecodes.Remove(GlueMusicPath);
        if (!Decoded.Pcm)
        {
            UE_LOG(LogWowAudio, Error, TEXT("Glue music decode failed: %s"), *GlueMusicPath);
            return;
        }
        UE_LOG(LogWowAudio, Log, TEXT("GLUE_MP3_DECODED: %s bytes=%d rate=%u channels=%u duration=%.3f"),
            *GlueMusicPath, Decoded.Pcm->Num(), Decoded.Rate, Decoded.Channels, float(Decoded.Pcm->Num()) / (Decoded.Rate * Decoded.Channels * 2));
        SoundCache.Add(GlueMusicPath, MoveTemp(Decoded));
    }
    if (!SoundCache.Contains(GlueMusicPath)) return;

    MusicComponentA->SetSound(LoadSoundFromMpq(GlueMusicPath, true));
    if (GlueMusicOverride.IsEmpty())
    {
        const auto* Intro = Dbc.SoundEntries().GetAll().FindByPredicate([](const auto& Sound) { return Sound.Name == TEXT("GlueScreenIntro"); });
        if (Intro)
        {
            GlueAmbienceGain = Intro->VolumeFloat;
            AmbienceComponent->SetSound(LoadSoundFromMpq(GetSoundFilePath(Intro->ID), true));
        }
    }
    ApplyVolumes();
    MusicComponentA->Play();
    if (AmbienceComponent->Sound) AmbienceComponent->Play();
    UE_LOG(LogWowAudio, Log, TEXT("GLUE_MUSIC_PLAY: %s device=%s"), *GlueMusicPath, GetWorld()->GetAudioDevice().IsValid() ? TEXT("active") : TEXT("missing"));
}
// Keep a separate handle so skipping a camera never leaves its narration playing.
void AWowAudioManager::PlayCinematicSound(uint32 Id)
{
    StopCinematicSound();
    if (!Id || bGlueMode || !bSoundEnabled || !bEffectsEnabled) return;
    const auto* Entry = FDbcStore::Get().SoundEntries().GetById(Id);
    if (!Entry) return;
    const FString Path = GetSoundFilePath(Id);
    if (Path.IsEmpty()) return;
    auto* Sound = LoadSoundFromMpq(Path);
    if (!Sound) return;
    CinematicGain = Entry->VolumeFloat;
    CinematicSound = NewObject<UAudioComponent>(this);
    CinematicSound->bAutoActivate = false;
    CinematicSound->bIsUISound = true;
    CinematicSound->bAllowSpatialization = false;
    CinematicSound->SetSound(Sound);
    CinematicSound->RegisterComponent();
    ApplyVolumes();
    CinematicSound->Play();
}

void AWowAudioManager::StopCinematicSound()
{
    if (!CinematicSound) return;
    CinematicSound->Stop();
    CinematicSound->SetSound(nullptr);
    CinematicSound->DestroyComponent();
    CinematicSound = nullptr;
}

uint64 AWowAudioManager::GetCinematicGeneratedBytes() const
{
    const auto* Wave = CinematicSound ? Cast<UWowPcmSoundWave>(CinematicSound->Sound) : nullptr;
    return Wave ? Wave->GeneratedBytes.Load() : 0;
}

void AWowAudioManager::PlayGlueEffect(uint32 Id, double ElapsedSeconds)
{
    if (!bGlueMode || !bSoundEnabled || !bEffectsEnabled) return;
    const auto* Entry = FDbcStore::Get().SoundEntries().GetById(Id);
    if (!Entry) return;
    const FString Path = GetSoundFilePath(Id);
    auto* Sound = Cast<UWowPcmSoundWave>(LoadSoundFromMpq(Path));
    if (!Sound) return;
    const float OriginalDuration = Sound->Duration;
    const uint32 Rate = SoundCache.FindChecked(Path).Rate;
    const TOptional<int32> StartFrame = Sound->SetInitialPlaybackAge(ElapsedSeconds, Rate);
    if (!StartFrame) return;

    auto* Component = NewObject<UAudioComponent>(this);
    AddInstanceComponent(Component);
    Component->bAutoActivate = false;
    Component->bIsUISound = true;
    Component->bAllowSpatialization = false;
    Component->SetSound(Sound);
    Component->RegisterComponent();
    GlueEffects.Add(Component);
    GlueEffectDeadlines.Add(FPlatformTime::Seconds() + Sound->Duration + .05);
    GlueEffectGains.Add(Entry->VolumeFloat);
    ApplyVolumes();
    Component->Play();
    UE_LOG(LogWowAudio, Log, TEXT("GLUE_MODEL_SOUND: id=%u duration=%.3f startFrame=%d rate=%u remaining=%.3f"),
        Id, OriginalDuration, *StartFrame, Rate, Sound->Duration);
}
void AWowAudioManager::StopGlueEffects()
{
    for(auto& C:GlueEffects) if(C) C->DestroyComponent();GlueEffects.Reset();GlueEffectDeadlines.Reset();GlueEffectGains.Reset();
}
bool AWowAudioManager::IsGlueMusicPlaying() const {return bGlueMode && MusicComponentA && MusicComponentA->IsPlaying();}
uint64 AWowAudioManager::GetGlueGeneratedBytes() const {const auto* W=MusicComponentA?Cast<UWowPcmSoundWave>(MusicComponentA->Sound):nullptr;return W?W->GeneratedBytes.Load():0;}
float AWowAudioManager::GetMusicGain() const {return MusicComponentA?MusicComponentA->VolumeMultiplier:0;}
void AWowAudioManager::EndPlay(const EEndPlayReason::Type Reason)
{
    CancelOutputQuery();
    StopCinematicSound();
    if (bGlueMode) SetGlueMode(false);
    else
    {
        StopGlueEffects();
        for (auto* Component : {MusicComponentA.Get(), MusicComponentB.Get(), AmbienceComponent.Get()})
        {
            if (!Component) continue;
            Component->Stop();
            Component->SetSound(nullptr);
        }
    }
    SoundCache.Reset();
    Super::EndPlay(Reason);
}
