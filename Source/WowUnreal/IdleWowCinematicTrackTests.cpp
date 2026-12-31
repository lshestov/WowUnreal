#include "WowCinematicTrack.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Math/RotationMatrix.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Mpq/MpqManager.h"

namespace
{
struct FPortraitPose
{
    double Time;
    FVector Location;
    FVector Forward;
    FVector Up;
};

// Calculated from the 12340 camera-table origins and raw M2 keys, using
// M2Model's v264 spline formulas and CGCamera's world-space roll hint.
const FPortraitPose Human[] = {
    {0., {-865574.162, -81001.146, 14457.634}, {.522265911, -.535266952, .663873187}, {-.463623271, .475164256, .747845166}},
    {1.767, {-866602.998, -80311.374, 13373.009}, {.659952664, -.629038812, .410819491}, {-.297374727, .283444750, .911716702}},
    {87.467, {-868969.170, -13372.841, 8480.301}, {.999948429, .002397712, .009868661}, {-.009868632, -.000023838, .999951304}},
};
const FPortraitPose Orc[] = {
    {0., {63649.221, 443930.585, 7667.672}, {-.782319536, -.458050047, .422097499}, {.405754390, .139389038, .903290690}},
    {19.500, {47555.256, 449908.099, 4442.309}, {-.812927742, .577207623, -.077329460}, {-.074993592, .027922523, .996793005}},
    {70.167, {-35798.773, 398511.679, 4033.776}, {.998408597, -.051205981, .023626696}, {-.023148289, .009915877, .999682866}},
};

bool CheckPose(FAutomationTestBase& Test, const FWowCinematicTrack& Track, double Time, const FPortraitPose& Expected)
{
    const FString Label = FString::Printf(TEXT("Camera %u at %.3f s"), Track.Id, Time);
    FVector Location;
    FRotator Rotation;
    float Fov = 0;
    if (!Test.TestTrue(Label + TEXT(" samples"), Track.Sample(Time, Location, Rotation, Fov))) return false;
    const FRotationMatrix Axes(Rotation);
    bool bPassed = Test.TestTrue(Label + TEXT(" has the original world position"), Location.Equals(Expected.Location, 1.));
    bPassed &= Test.TestTrue(Label + TEXT(" faces the original target"), Axes.GetUnitAxis(EAxis::X).Equals(Expected.Forward, 0.0002));
    bPassed &= Test.TestTrue(Label + TEXT(" uses the original roll"), Axes.GetUnitAxis(EAxis::Z).Equals(Expected.Up, 0.0002));
    bPassed &= Test.TestTrue(Label + TEXT(" uses the original 4:3 projection"), FMath::IsNearlyEqual(Fov, 68.38181f, 0.001f));
    return bPassed;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowCinematicTrackTest, "WowUnreal.Cinematic.OriginalTracks",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowCinematicTrackTest::RunTest(const FString&)
{
    FString Path;
    if (!FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Path))
    {
        AddError(TEXT("Supply -wowdata=<12340 Data directory>"));
        return false;
    }
    FMpqManager Mpq;
    if (!TestTrue(TEXT("The original client MPQs open"), Mpq.Initialize(Path))) return false;

    TArray<FWowCinematicTrack> Tracks;
    const auto CheckSequence = [this, &Mpq, &Tracks](uint32 SequenceId, uint32 CameraId, uint32 SoundId,
        const FPortraitPose (&Poses)[3])
    {
        const FString Label = FString::Printf(TEXT("Original sequence %u"), SequenceId);
        if (!TestTrue(Label + TEXT(" loads"), LoadWowCinematicTracks(Mpq, SequenceId, Tracks))
            || !TestEqual(Label + TEXT(" has one authored segment"), Tracks.Num(), 1)) return false;

        const FWowCinematicTrack& Track = Tracks[0];
        bool bPassed = TestEqual(Label + TEXT(" camera ID"), Track.Id, CameraId);
        bPassed &= TestEqual(Label + TEXT(" camera sound-kit ID"), Track.SoundId, SoundId);
        bPassed &= TestTrue(Label + TEXT(" uses the authored duration"), FMath::IsNearlyEqual(Track.Duration, Poses[2].Time, 0.000001));
        for (const FPortraitPose& Pose : Poses) bPassed &= CheckPose(*this, Track, Pose.Time, Pose);
        bPassed &= CheckPose(*this, Track, -1., Poses[0]);
        bPassed &= CheckPose(*this, Track, Poses[2].Time * 2. + Poses[1].Time, Poses[2]);

        FVector Location;
        FRotator Rotation;
        float Fov = 0;
        bPassed &= TestTrue(Label + TEXT(" retains the native world projection at 16:9"),
            Track.Sample(Poses[1].Time, Location, Rotation, Fov, 16.f / 9.f) && FMath::IsNearlyEqual(Fov, 71.54541f, 0.001f));
        bPassed &= TestFalse(Label + TEXT(" rejects a zero viewport aspect"), Track.Sample(0., Location, Rotation, Fov, 0.f));
        return bPassed;
    };

    bool bPassed = CheckSequence(81, 142, 3840, Human);
    bPassed &= CheckSequence(21, 235, 3760, Orc);
    bPassed &= TestFalse(TEXT("A missing sequence fails"), LoadWowCinematicTracks(Mpq, MAX_uint32, Tracks));
    bPassed &= TestTrue(TEXT("A missing sequence clears previous tracks"), Tracks.IsEmpty());

    bool bReadCamera = false;
    bPassed &= TestFalse(TEXT("A missing camera fails"), FWowCinematicTrack::Load(
        [&Mpq, &bReadCamera](const FString& File, TArray<uint8>& Bytes)
        {
            if (File.EndsWith(TEXT(".m2")))
            {
                bReadCamera = true;
                return false;
            }
            return Mpq.ReadFile(File, Bytes);
        }, 81, Tracks));
    bPassed &= TestTrue(TEXT("The missing camera was requested through the MPQ reader"), bReadCamera);

    bool bCorrupted = false;
    bPassed &= TestFalse(TEXT("A camera offset outside the model fails"), FWowCinematicTrack::Load(
        [&Mpq, &bCorrupted](const FString& File, TArray<uint8>& Bytes)
        {
            if (!Mpq.ReadFile(File, Bytes)) return false;
            constexpr int32 CameraArrayOffsetField = 276;
            if (File.EndsWith(TEXT(".m2")) && Bytes.Num() >= CameraArrayOffsetField + int32(sizeof(uint32)))
            {
                const uint32 OutOfBounds = MAX_uint32;
                FMemory::Memcpy(Bytes.GetData() + CameraArrayOffsetField, &OutOfBounds, sizeof(OutOfBounds));
                bCorrupted = true;
            }
            return true;
        }, 21, Tracks));
    bPassed &= TestTrue(TEXT("The failure test hit a real camera model"), bCorrupted);
    bPassed &= TestTrue(TEXT("A broken camera leaves no tracks to play"), Tracks.IsEmpty());
    return bPassed;
}
#endif
