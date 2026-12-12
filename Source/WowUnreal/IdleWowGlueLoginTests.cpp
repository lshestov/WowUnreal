#include "Misc/AutomationTest.h"
#include "Formats/M2Parser.h"
#include "Formats/Dbc/SoundEntriesDbc.h"
#include "WowAudioManager.h"
#include "WowPcmSoundWave.h"
#include "WowExpansionTypes.h"
#include "WowM2Lighting.h"
#include "WowLoginSoundTimeline.h"
#include "Coord/WowCoordinate.h"
#include "Mpq/MpqManager.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowPortalModels,"WowUnreal.Login.PortalModels",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FIdleWowPortalModels::RunTest(const FString&)
{
    FString Path;
    if (!FParse::Value(FCommandLine::Get(),TEXT("wowdata="),Path)) return false;
    FMpqManager Mpq;
    if (!Mpq.Initialize(Path)) return false;

    FWowGlueLighting Local;
    Local.Points.Add({FVector::UpVector * FWowCoordinate::SCALE, FLinearColor(0.5f,0,0)});
    const auto Facing = Local.Shade(FVector::ZeroVector, FVector::UpVector);
    TestTrue(TEXT("Reciprocal point attenuation precedes saturation"), FMath::IsNearlyEqual(Facing.R, 0.5f / 0.73f, 0.0001f));
    TestTrue(TEXT("No local light through the back of a face"), Local.Shade(FVector::ZeroVector, FVector::DownVector).IsAlmostBlack());

    // Both portal cameras have a single authored key, unlike the moving Wrath camera.
    for (const auto Expansion : {EWowExpansion::Classic, EWowExpansion::BurningCrusade})
    {
        const auto Theme = FWowLoginTheme::For(Expansion);
        const bool Classic = Expansion == EWowExpansion::Classic;
        const FString File = Theme.ModelOverride;
        TArray<uint8> M2, Skin, Logo;
        if (!TestTrue(TEXT("Portal scene and skin exist"), Mpq.ReadFile(File,M2)
            && Mpq.ReadFile(File.LeftChop(3) + TEXT("00.skin"), Skin))) return false;
        TestTrue(TEXT("The preview has its own logo"), Mpq.ReadFile(FString(Theme.Logo) + TEXT(".blp"), Logo) && !Logo.IsEmpty());
        const auto Model = FM2Parser::Parse(M2,Skin);
        if (!TestFalse(TEXT("Sequence zero available"), Model.Animations.IsEmpty())
            || !TestEqual(TEXT("One portal camera"), Model.Cameras.Num(), 1)) return false;
        TestEqual(TEXT("Source loop duration"), Model.Animations[0].Length, Classic ? 40000u : 666667u);
        TestEqual(TEXT("Source emitters"), Model.ParticleEmitters.Num(), Classic ? 28 : 87);
        TestFalse(TEXT("Portal has renderable geometry"), Model.RenderPasses.IsEmpty());
        const auto& Positions = Model.Cameras[0].PositionTrack.Sequences;
        TestTrue(TEXT("Original static camera key"), !Positions.IsEmpty() && Positions[0].Keys.Num() == 1);
        const auto Lighting = FWowM2Lighting::SampleGlue(Model, 0);
        TestEqual(TEXT("All portal point sources participate"), Lighting.Points.Num(), Classic ? 2 : 3);
        if (Classic)
        {
            TestTrue(TEXT("The ambient-only second sun fills the shadowed stone"),
                FMath::IsNearlyEqual(Lighting.Ambient.R, 0.11922f, 0.001f) && FMath::IsNearlyEqual(Lighting.Ambient.G, 0.08f, 0.001f));
            TestTrue(TEXT("The blue directional light still contributes"), FMath::IsNearlyEqual(Lighting.Diffuse.B, 0.78882f, 0.001f));
        }
        else
        {
            TestTrue(TEXT("An all-local scene does not receive a white ambient override"), Lighting.Ambient.IsAlmostBlack());
        }
    }
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowGlueModel,"WowUnreal.Login.WrathSourceModel",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FIdleWowGlueModel::RunTest(const FString&)
{
    FString Path;if(!FParse::Value(FCommandLine::Get(),TEXT("wowdata="),Path)) return false;
    FMpqManager Mpq;if(!Mpq.Initialize(Path)) return false;TArray<uint8> M2,Skin;
    const FString Base=TEXT("Interface\\Glues\\Models\\UI_MainMenu_Northrend\\UI_MainMenu_Northrend");
    if(!TestTrue(TEXT("Original MPQ scene and skin"),Mpq.ReadFile(Base+TEXT(".m2"),M2) && Mpq.ReadFile(Base+TEXT("00.skin"),Skin))) return false;
    const auto Model=FM2Parser::Parse(M2,Skin);
    TestEqual(TEXT("Authored sequence zero duration"),Model.Animations[0].Length,66667u);
    TestEqual(TEXT("All scene render passes"),Model.RenderPasses.Num(),64);
    TestEqual(TEXT("All original particle emitters"),Model.ParticleEmitters.Num(),40);
    TestEqual(TEXT("Original source camera"),Model.Cameras.Num(),1);
    const auto Light = FWowM2Lighting::SampleGlue(Model, 0);
    TestTrue(TEXT("Wrath keeps its ambient-only illumination"), Light.Points.IsEmpty()
        && FMath::IsNearlyEqual(Light.Ambient.R, 0.93295f, 0.001f) && Light.Diffuse.IsAlmostBlack());
    if(Model.Cameras.IsEmpty()) return false;const auto& C=Model.Cameras[0];
    TestEqual(TEXT("Camera shake keys retained"),C.PositionTrack.Sequences[0].Keys.Num(),93);
    bool Animated=false;for(const auto& K:C.PositionTrack.Sequences[0].Keys) Animated|=!K.Value.Equals(C.PositionTrack.Sequences[0].Keys[0].Value,.000001);
    TestTrue(TEXT("Source camera is animated"),Animated);
    const auto& S=C.PositionTrack.Sequences[0];const int32 I=20;const float T=(S.Times[I]+S.Times[I+1])*.5f;
    TestTrue(TEXT("Linear camera keys use the value inside each spline triple"),C.PositionTrack.Sample(T,Model.GlobalSequenceDurations,FVector::ZeroVector).Equals((S.Keys[I].Value+S.Keys[I+1].Value)*.5,.000001));
    TestTrue(TEXT("Authored camera roll is retained"),FMath::IsNearlyEqual(C.RollTrack.Sample(0,{},0.f),2*PI,.00001f));
    TestEqual(TEXT("All source sound events"),Model.Events.Num(),4);
    const uint32 Stamps[]={7000,10533,15067,26233};
    for(int32 E=0;E<Model.Events.Num();++E){TestEqual(TEXT("Sound event token"),Model.Events[E].Token,FString(TEXT("$DSO")));TestEqual(TEXT("Sound event ID"),Model.Events[E].Data,uint32(14143+E));TestEqual(TEXT("Sound timestamp"),Model.Events[E].Times[0][0],Stamps[E]);}
    int32 Layered=0,Environment=0;for(const auto& P:Model.RenderPasses){Layered+=P.TextureCount==2;Environment+=P.TexCoord>2 || P.SecondaryTexCoord>2;TestTrue(TEXT("Source combiner supported"),P.Combiner<=1 && (P.SecondaryCombiner==1 || P.SecondaryCombiner==4));}
    TestTrue(TEXT("Cloud masks and environment reflection layers retained"),Layered>10 && Environment>0);
    for(const auto& Texture:Model.TexturePaths){TArray<uint8> Raw;TestTrue(TEXT("Every source BLP is readable"),Mpq.ReadFile(Texture,Raw) && Raw.Num()>100);}
    auto Broken=M2;uint32 Invalid=0xffffffff;FMemory::Memcpy(Broken.GetData()+276,&Invalid,4);
    TestTrue(TEXT("Invalid camera table is rejected safely"),FM2Parser::Parse(Broken,Skin).Cameras.IsEmpty());
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowGlueAudio,"WowUnreal.Login.OriginalMp3AndModelSounds",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FIdleWowGlueAudio::RunTest(const FString&)
{
    FString Path;if(!FParse::Value(FCommandLine::Get(),TEXT("wowdata="),Path)) return false;
    FMpqManager Mpq;if(!Mpq.Initialize(Path)) return false;TArray<uint8> Raw;if(!Mpq.ReadFile(TEXT("DBFilesClient\\SoundEntries.dbc"),Raw)) return false;
    FDbcParser Parser;if(!Parser.Parse(Raw)) return false;FSoundEntriesDbc Entries;if(!Entries.Load(Parser)) return false;
    TMap<uint32, AWowAudioManager::FDecodedSound> ModelSounds;
    for(uint32 Id:{10924u,10925u,12765u,14143u,14144u,14145u,14146u})
    {
        const auto* E=Entries.GetById(Id);if(!TestNotNull(TEXT("Glue sound resolved through original DBC"),E)) return false;
        if(!TestTrue(TEXT("Source sound bytes read from MPQ"),Mpq.ReadFile(E->DirectoryBase+TEXT("\\")+E->FileDataID[0],Raw))) return false;
        const auto D=AWowAudioManager::DecodeSound(Raw);if(!TestTrue(TEXT("Source format decodes to PCM"),D.Pcm.IsValid())) return false;
        bool Nonzero=false;for(const uint8 B:*D.Pcm) if(B){Nonzero=true;break;}TestTrue(TEXT("Decoded audio has nonzero samples"),Nonzero);
        TestTrue(TEXT("Valid PCM channel/frame alignment"),D.Channels>0 && D.Pcm->Num()%(D.Channels*2)==0);
        if (Id >= 14143 && Id <= 14146) ModelSounds.Add(Id, D);
        if(Id==12765){TestEqual(TEXT("Original MP3 rate"),D.Rate,48000u);TestEqual(TEXT("Original MP3 stereo"),D.Channels,uint16(2));TestTrue(TEXT("Full title track decoded, not only its first frame"),float(D.Pcm->Num())/(D.Rate*D.Channels*2)>540);}
    }
    const TArray<FWowLoginSoundCue> WrathCues = {
        {7000, 14143}, {10533, 14144}, {15067, 14145}, {26233, 14146}
    };
    constexpr double ResumeMs = 155667.0;
    int32 ResumeVoices = 0;
    VisitWowLoginSoundCues(WrathCues, 66667, 74850, ResumeMs, [&](uint32 Id, double AtMs)
    {
        const auto& Decoded = ModelSounds.FindChecked(Id);
        auto* Wave = NewObject<UWowPcmSoundWave>();
        Wave->Pcm = Decoded.Pcm;
        Wave->NumChannels = Decoded.Channels;
        const double AgeSeconds = (ResumeMs - AtMs) * .001;
        const auto Frame = Wave->SetInitialPlaybackAge(AgeSeconds, Decoded.Rate);
        if (!Frame) return;
        ++ResumeVoices;
        TestEqual(TEXT("Only the final 14145 still has audio after the 81-second pause"), Id, 14145u);
        TestEqual(TEXT("Active sound's scene occurrence"), AtMs, 148401.0);
        TestTrue(TEXT("Starting frame matches 7.266 seconds to one frame"),
            FMath::Abs(double(*Frame) / Decoded.Rate - 7.266) <= 1.0 / Decoded.Rate + 1.e-9);
        const int32 FrameBytes = Decoded.Channels * int32(sizeof(int16));
        TArray<uint8> Samples;
        Samples.SetNumUninitialized(FrameBytes);
        TestEqual(TEXT("Decode one aligned PCM frame"), Wave->GeneratePCMData(Samples.GetData(), Decoded.Channels), FrameBytes);
        TestTrue(TEXT("First output is the source frame at the resumed position"),
            FMemory::Memcmp(Samples.GetData(), Decoded.Pcm->GetData() + *Frame * FrameBytes, FrameBytes) == 0);
        TestTrue(TEXT("Voice duration follows the remaining PCM"),
            FMath::IsNearlyEqual(Wave->Duration, 3.545f, 0.002f));
        const double EndSeconds = double(Decoded.Pcm->Num() / FrameBytes) / Decoded.Rate;
        TestFalse(TEXT("A sound at its end has expired"), Wave->SetInitialPlaybackAge(EndSeconds, Decoded.Rate).IsSet());
    });
    TestEqual(TEXT("Only one actual voice survives resume"), ResumeVoices, 1);
    TestFalse(TEXT("Truncated sound rejected"),AWowAudioManager::DecodeSound({0,1,2,3}).Pcm.IsValid());
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowGlueSoundTimeline,"WowUnreal.Login.ModelSoundTimeline",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FIdleWowGlueSoundTimeline::RunTest(const FString&)
{
    constexpr uint32 WrathLoopMs = 66667;
    const TArray<FWowLoginSoundCue> WrathCues = {
        {7000, 14143}, {10533, 14144}, {15067, 14145}, {26233, 14146},
    };
    const auto Check = [this](const TCHAR* Description, TConstArrayView<FWowLoginSoundCue> Cues,
        uint32 LoopMs, double PreviousMs, double CurrentMs, const TArray<uint32>& Expected)
    {
        TArray<uint32> Heard;
        VisitWowLoginSoundCues(Cues, LoopMs, PreviousMs, CurrentMs, [&Heard](uint32 Id, double) { Heard.Add(Id); });
        TestEqual(FString(Description) + TEXT(" count"), Heard.Num(), Expected.Num());
        for (int32 Index = 0; Index < FMath::Min(Heard.Num(), Expected.Num()); ++Index)
        {
            TestEqual(FString::Printf(TEXT("%s cue %d"), Description, Index), Heard[Index], Expected[Index]);
        }
    };

    Check(TEXT("Cue at the right boundary"), WrathCues, WrathLoopMs, 6999.9, 7000, {14143});
    Check(TEXT("No cue repeated at the left boundary"), WrathCues, WrathLoopMs, 7000, 7000.1, {});
    Check(TEXT("Sound order across the loop boundary"), WrathCues, WrathLoopMs, 26000, 73667, {14146, 14143});
    Check(TEXT("All occurrences after an 81-second gap"), WrathCues, WrathLoopMs, 74850, 155667,
        {14144, 14145, 14146, 14143, 14144, 14145});
    Check(TEXT("Next cue after the long gap"), WrathCues, WrathLoopMs, 155667, 159567, {14146});

    TArray<double> ResumeTimes;
    VisitWowLoginSoundCues(WrathCues, WrathLoopMs, 74850, 155667,
        [&ResumeTimes](uint32, double AtMs) { ResumeTimes.Add(AtMs); });
    const TArray<double> ExpectedTimes = {77200, 81734, 92900, 140334, 143867, 148401};
    TestTrue(TEXT("All six cue times remain ordered before audio expiry"), ResumeTimes == ExpectedTimes);
    constexpr double AfterDayMs = 24 * 60 * 60 * 1000.0;
    int32 AfterDayCount = 0;
    VisitWowLoginSoundCues(WrathCues, WrathLoopMs, 0, AfterDayMs,
        [this, &AfterDayCount](uint32, double AtMs)
        {
            ++AfterDayCount;
            TestTrue(TEXT("A day of elapsed time only examines the latest two loops"),
                AtMs > AfterDayMs - 2.0 * WrathLoopMs && AtMs <= AfterDayMs);
        });
    TestEqual(TEXT("Two loop intervals contain eight Wrath cues"), AfterDayCount, 8);

    const TArray<FWowLoginSoundCue> LoopEdges = {{0, 1}, {100, 2}};
    Check(TEXT("Cue at initial scene time"), LoopEdges, 100, -1, 0, {1});
    Check(TEXT("A loop's final cue precedes the next loop's first cue"), LoopEdges, 100, 99, 100, {2, 1});
    Check(TEXT("Zero duration has no playback"), LoopEdges, 0, -1, 1, {});
    return true;
}
#endif
