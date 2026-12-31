#include "WowCinematicTrack.h"

#include "Coord/WowCoordinate.h"
#include "Formats/DbcParser.h"
#include "Formats/M2Types.h"
#include "Math/RotationMatrix.h"
#include "Misc/Paths.h"
#include "Mpq/MpqManager.h"

namespace
{
struct FArray
{
    uint32 Count, Offset;
};

struct FTrackBlock
{
    uint16 Interpolation;
    int16 GlobalSequence;
    FArray Times, Values;
};

struct FCameraRecord
{
    int32 Type;
    float Fov, FarClip, NearClip;
    FTrackBlock PositionTrack;
    float PositionPivot[3];
    FTrackBlock TargetTrack;
    float TargetPivot[3];
    FTrackBlock RollTrack;
};
static_assert(sizeof(FCameraRecord) == 100);

struct FSequenceStart
{
    uint16 Id, Variation;
    uint32 DurationMs;
    float MoveSpeed;
    uint32 Flags;
};

template<typename T>
bool ReadAt(const TArray<uint8>& Bytes, uint64 Offset, T& Value)
{
    if (Offset > uint64(Bytes.Num()) || sizeof(T) > uint64(Bytes.Num()) - Offset) return false;
    FMemory::Memcpy(&Value, Bytes.GetData() + Offset, sizeof(T));
    return true;
}

bool ContainsArray(const TArray<uint8>& Bytes, const FArray& Array, uint32 ElementSize)
{
    return uint64(Array.Offset) + uint64(Array.Count) * ElementSize <= uint64(Bytes.Num());
}

bool ReadDbc(TFunctionRef<bool(const FString&, TArray<uint8>&)> ReadFile, const TCHAR* Path,
    uint32 Fields, FDbcParser& Parser)
{
    TArray<uint8> Bytes;
    uint32 Header[5];
    if (!ReadFile(Path, Bytes) || !ReadAt(Bytes, 0, Header)) return false;
    const uint64 End = sizeof(Header) + uint64(Header[1]) * Header[3] + Header[4];
    // Validate before the common DBC parser does its 32-bit size calculation.
    // A terminating NUL also bounds every valid string table offset.
    return Header[0] == 0x43424457 && Header[2] == Fields && Header[3] == Fields * sizeof(uint32)
        && Header[4] > 0 && End <= uint64(Bytes.Num()) && Bytes[int32(End - 1)] == 0 && Parser.Parse(Bytes);
}

TOptional<uint32> FindRow(const FDbcParser& Table, uint32 Id)
{
    for (uint32 Row = 0; Row < Table.GetRecordCount(); ++Row)
        if (Table.GetUInt(Row, 0) == Id) return Row;
    return {};
}

template<typename T, int32 Width>
bool ReadTrack(const TArray<uint8>& Bytes, const FTrackBlock& Block, uint32 Sequence, uint32 DurationMs,
    FM2Data::TSplineTrack<T>& Track)
{
    // All Wrath cinematic tracks belong to the finite, embedded sequence.
    if (Block.Interpolation > 3 || Block.GlobalSequence != -1 || Block.Times.Count != Block.Values.Count
        || Block.Times.Count > 64) return false;
    if (Block.Times.Count == 0) return true;
    if (Sequence >= Block.Times.Count || !ContainsArray(Bytes, Block.Times, sizeof(FArray))
        || !ContainsArray(Bytes, Block.Values, sizeof(FArray))) return false;
    FArray Times, Keys;
    if (!ReadAt(Bytes, uint64(Block.Times.Offset) + Sequence * sizeof(FArray), Times)
        || !ReadAt(Bytes, uint64(Block.Values.Offset) + Sequence * sizeof(FArray), Keys)
        || Times.Count != Keys.Count || Times.Count > 4096
        || !ContainsArray(Bytes, Times, sizeof(uint32)) || !ContainsArray(Bytes, Keys, 3 * Width * sizeof(float)))
        return false;

    // MD20 v264 stores Bézier as 2 and Hermite as 3. The shared
    // TSplineTrack sampler uses the reverse numbering for those two modes.
    constexpr uint16 M2Bezier = 2;
    constexpr uint16 M2Hermite = 3;
    Track.Interpolation = Block.Interpolation;
    if (Block.Interpolation == M2Bezier) Track.Interpolation = 3;
    if (Block.Interpolation == M2Hermite) Track.Interpolation = 2;
    auto& SequenceTrack = Track.Sequences.AddDefaulted_GetRef();
    SequenceTrack.Times.Reserve(Times.Count);
    SequenceTrack.Keys.Reserve(Keys.Count);
    for (uint32 i = 0; i < Times.Count; ++i)
    {
        uint32 Time = 0;
        float Raw[3][Width];
        if (!ReadAt(Bytes, uint64(Times.Offset) + i * sizeof(uint32), Time)
            || !ReadAt(Bytes, uint64(Keys.Offset) + i * sizeof(Raw), Raw)
            || Time > DurationMs || (i > 0 && Time <= SequenceTrack.Times.Last())) return false;

        auto& Key = SequenceTrack.Keys.AddDefaulted_GetRef();
        T* Parts[] = {&Key.Value, &Key.In, &Key.Out};
        for (int32 Part = 0; Part < 3; ++Part)
        {
            for (float Component : Raw[Part])
                if (!FMath::IsFinite(Component)) return false;
            if constexpr (Width == 3)
                *Parts[Part] = FVector(Raw[Part][0], Raw[Part][1], Raw[Part][2]);
            else
                *Parts[Part] = Raw[Part][0];
        }
        SequenceTrack.Times.Add(Time);
    }
    return true;
}

bool ReadCameraModel(const TArray<uint8>& Bytes, FM2Data::FCamera& Camera, uint32& DurationMs)
{
    constexpr uint32 SequenceBytes = 64;
    uint32 Signature[2];
    FArray Animations, Cameras;
    if (!ReadAt(Bytes, 0, Signature) || Signature[0] != 0x3032444D || Signature[1] != 264
        || !ReadAt(Bytes, 28, Animations) || !ReadAt(Bytes, 272, Cameras)
        || Animations.Count > 64 || Cameras.Count == 0 || Cameras.Count > 64
        || !ContainsArray(Bytes, Animations, SequenceBytes) || !ContainsArray(Bytes, Cameras, sizeof(FCameraRecord)))
        return false;

    // CGCamera starts Stand (0) and takes camera index 0 from the model.
    for (uint32 Index = 0; Index < Animations.Count; ++Index)
    {
        FSequenceStart Sequence;
        if (!ReadAt(Bytes, uint64(Animations.Offset) + Index * SequenceBytes, Sequence)) return false;
        if (Sequence.Id != 0 || Sequence.Variation != 0) continue;
        constexpr uint32 EmbeddedSequence = 0x20;
        constexpr uint32 AliasedSequence = 0x40;
        if (Sequence.DurationMs == 0 || !(Sequence.Flags & EmbeddedSequence) || (Sequence.Flags & AliasedSequence))
            return false;
        FCameraRecord Record;
        if (!ReadAt(Bytes, Cameras.Offset, Record)) return false;
        Camera.PositionPivot = FVector(Record.PositionPivot[0], Record.PositionPivot[1], Record.PositionPivot[2]);
        Camera.TargetPivot = FVector(Record.TargetPivot[0], Record.TargetPivot[1], Record.TargetPivot[2]);
        DurationMs = Sequence.DurationMs;
        return !Camera.PositionPivot.ContainsNaN() && !Camera.TargetPivot.ContainsNaN()
            && ReadTrack<FVector, 3>(Bytes, Record.PositionTrack, Index, DurationMs, Camera.PositionTrack)
            && ReadTrack<FVector, 3>(Bytes, Record.TargetTrack, Index, DurationMs, Camera.TargetTrack)
            && ReadTrack<float, 1>(Bytes, Record.RollTrack, Index, DurationMs, Camera.RollTrack);
    }
    return false;
}
}

struct FWowCinematicTrack::FData
{
    FM2Data::FCamera Camera;
    FVector Origin = FVector::ZeroVector;
    double SinFacing = 0;
    double CosFacing = 1;

    FVector Rotate(const FVector& V) const
    {
        return FVector(CosFacing * V.X - SinFacing * V.Y, SinFacing * V.X + CosFacing * V.Y, V.Z);
    }
};

bool FWowCinematicTrack::Sample(double ElapsedSeconds, FVector& Location, FRotator& Rotation, float& HorizontalFov,
    float AspectRatio) const
{
    if (!Data || !FMath::IsFinite(Duration) || Duration <= 0 || !FMath::IsFinite(ElapsedSeconds)
        || !FMath::IsFinite(AspectRatio) || AspectRatio <= 0) return false;

    const float TimeMs = float(1000. * FMath::Clamp(ElapsedSeconds, 0., Duration));
    const auto& Camera = Data->Camera;
    const TArray<uint32> NoGlobalSequences;
    const FVector Position = Camera.PositionPivot + Camera.PositionTrack.Sample(TimeMs, NoGlobalSequences, FVector::ZeroVector);
    const FVector Target = Camera.TargetPivot + Camera.TargetTrack.Sample(TimeMs, NoGlobalSequences, FVector::ZeroVector);
    const float Roll = Camera.RollTrack.Sample(TimeMs, NoGlobalSequences, 0.f);
    const FVector Delta = Data->Rotate(Target - Position);
    const FVector Forward = FVector(Delta.X, -Delta.Y, Delta.Z).GetSafeNormal();
    const FVector WorldPosition = FWowCoordinate::WowToUE(Data->Origin + Data->Rotate(Position));
    if (Forward.IsNearlyZero() || Forward.ContainsNaN() || WorldPosition.ContainsNaN() || !FMath::IsFinite(Roll))
        return false;

    // 12340 builds the roll hint in world space before orthogonalizing it.
    const FVector UpHint(0., -FMath::Sin(Roll), FMath::Cos(Roll));
    const FRotator WorldRotation = FVector::CrossProduct(Forward, UpHint).IsNearlyZero()
        ? FRotationMatrix::MakeFromXY(Forward, -FVector::ForwardVector).Rotator()
        : FRotationMatrix::MakeFromXZ(Forward, UpHint).Rotator();

    // CGCamera keeps its world lens while the model supplies position, target
    // and roll. Convert the SG diagonal angle to UE's horizontal projection.
    const double Aspect = AspectRatio;
    const double VerticalHalfAngle = (PI / 4.) / FMath::Sqrt(1. + Aspect * Aspect);
    const float Fov = float(FMath::RadiansToDegrees(2. * FMath::Atan(Aspect * FMath::Tan(VerticalHalfAngle))));
    if (WorldRotation.ContainsNaN() || !FMath::IsFinite(Fov) || Fov <= 0) return false;

    Location = WorldPosition;
    Rotation = WorldRotation;
    HorizontalFov = Fov;
    return true;
}

bool FWowCinematicTrack::Load(TFunctionRef<bool(const FString&, TArray<uint8>&)> ReadFile,
    uint32 SequenceId, TArray<FWowCinematicTrack>& Tracks)
{
    Tracks.Reset();
    FDbcParser Sequences, Cameras;
    if (SequenceId == 0 || !ReadDbc(ReadFile, TEXT("DBFilesClient\\CinematicSequences.dbc"), 10, Sequences)
        || !ReadDbc(ReadFile, TEXT("DBFilesClient\\CinematicCamera.dbc"), 7, Cameras)) return false;
    const auto Sequence = FindRow(Sequences, SequenceId);
    if (!Sequence.IsSet()) return false;

    TArray<FWowCinematicTrack> LoadedTracks;
    for (uint32 Slot = 0; Slot < 8; ++Slot)
    {
        const uint32 CameraId = Sequences.GetUInt(Sequence.GetValue(), 2 + Slot);
        if (!CameraId) break;
        const auto Row = FindRow(Cameras, CameraId);
        if (!Row.IsSet()) return false;
        const uint32 Index = Row.GetValue();
        FString Path = Cameras.GetString(Index, 1);
        const FString Ext = FPaths::GetExtension(Path);
        if (Ext.Equals(TEXT("mdx"), ESearchCase::IgnoreCase) || Ext.Equals(TEXT("mdl"), ESearchCase::IgnoreCase))
            Path = FPaths::ChangeExtension(Path, TEXT("m2"));
        else if (!Ext.Equals(TEXT("m2"), ESearchCase::IgnoreCase))
            return false;

        auto Data = MakeShared<FData>();
        Data->Origin = FVector(Cameras.GetFloat(Index, 3), Cameras.GetFloat(Index, 4), Cameras.GetFloat(Index, 5));
        const float Facing = Cameras.GetFloat(Index, 6);
        if (Data->Origin.ContainsNaN() || !FMath::IsFinite(Facing)) return false;
        Data->SinFacing = FMath::Sin(double(Facing));
        Data->CosFacing = FMath::Cos(double(Facing));
        TArray<uint8> Bytes;
        uint32 DurationMs = 0;
        if (!ReadFile(Path, Bytes) || !ReadCameraModel(Bytes, Data->Camera, DurationMs)) return false;

        FWowCinematicTrack Track;
        Track.Id = CameraId;
        Track.SoundId = Cameras.GetUInt(Index, 2);
        Track.Duration = DurationMs / 1000.;
        Track.Data = MoveTemp(Data);
        FVector Location;
        FRotator Rotation;
        float Fov = 0;
        if (!Track.Sample(0., Location, Rotation, Fov) || !Track.Sample(Track.Duration, Location, Rotation, Fov))
            return false;
        LoadedTracks.Add(MoveTemp(Track));
    }
    Tracks = MoveTemp(LoadedTracks);
    return !Tracks.IsEmpty();
}

bool LoadWowCinematicTracks(FMpqManager& Mpq, uint32 SequenceId, TArray<FWowCinematicTrack>& Tracks)
{
    return FWowCinematicTrack::Load([&Mpq](const FString& Path, TArray<uint8>& Bytes)
    {
        return Mpq.ReadFile(Path, Bytes);
    }, SequenceId, Tracks);
}
