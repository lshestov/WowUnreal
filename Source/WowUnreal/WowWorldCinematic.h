#pragma once

#include "CoreMinimal.h"
#include "WowCinematicTrack.h"

// One request owns its view target and audio until completion or a session change.
struct FWowWorldCinematic
{
    uint64 Revision = 0;
    uint32 Sequence = 0;
    int32 Segment = 0;
    TArray<FWowCinematicTrack> Tracks;
    TWeakObjectPtr<class ACameraActor> Camera;
    TWeakObjectPtr<class AWowWorldManager> WorldManager;
    TWeakObjectPtr<class AWowAudioManager> Audio;
    TWeakObjectPtr<AActor> PreviousView;
    bool bFading = false;
    bool bShowCursor = false;
    TOptional<double> FocusTime;
    TOptional<double> StartTime;
    TOptional<double> StopTime;
    double Elapsed = 0;
};
