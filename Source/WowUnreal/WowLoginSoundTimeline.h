#pragma once

#include "CoreMinimal.h"

struct FWowLoginSoundCue
{
    uint32 StampMs;
    uint32 SoundId;
};

// Cues are sorted by their offset within the model's sequence-zero loop.
template <typename FPlay>
void VisitWowLoginSoundCues(TConstArrayView<FWowLoginSoundCue> Cues, uint32 LoopMs,
    double PreviousMs, double CurrentMs, FPlay&& Play)
{
    if (Cues.IsEmpty() || !LoopMs || CurrentMs <= PreviousMs) return;

    // Keep at most two loops of one-shot history when the process resumes after a long sleep.
    const double RangeStartMs = FMath::Max(PreviousMs, CurrentMs - 2.0 * LoopMs);
    const int64 FirstLoop = FMath::Max<int64>(0, FMath::FloorToInt64(RangeStartMs / LoopMs));
    const int64 LastLoop = FMath::FloorToInt64(CurrentMs / LoopMs);
    for (int64 Loop = FirstLoop; Loop <= LastLoop; ++Loop)
    {
        const double LoopStartMs = double(Loop) * LoopMs;
        for (const FWowLoginSoundCue& Cue : Cues)
        {
            const double AtMs = LoopStartMs + Cue.StampMs;
            if (AtMs > CurrentMs) break;
            if (AtMs > RangeStartMs) Play(Cue.SoundId, AtMs);
        }
    }
}
