#pragma once

#include "CoreMinimal.h"

class FMpqManager;

struct FWowCinematicTrack
{
    uint32 Id = 0;
    uint32 SoundId = 0;
    double Duration = 0;

    // Seconds since this camera began. Times outside the segment hold its first
    // or last pose. The position is in UE world units and the FOV is in degrees.
    bool Sample(double ElapsedSeconds, FVector& Location, FRotator& Rotation, float& HorizontalFov,
        float AspectRatio = 4.f / 3.f) const;

private:
    struct FData;
    TSharedPtr<const FData> Data;

    static bool Load(TFunctionRef<bool(const FString&, TArray<uint8>&)> ReadFile,
        uint32 SequenceId, TArray<FWowCinematicTrack>& Tracks);

    friend bool LoadWowCinematicTracks(FMpqManager& Mpq, uint32 SequenceId, TArray<FWowCinematicTrack>& Tracks);
    friend class FIdleWowCinematicTrackTest;
};

// Reads camera data and sound-kit IDs from the active MPQs. Failure clears Tracks.
bool LoadWowCinematicTracks(FMpqManager& Mpq, uint32 SequenceId, TArray<FWowCinematicTrack>& Tracks);
