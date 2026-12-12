#include "WowPcmSoundWave.h"

TOptional<int32> UWowPcmSoundWave::SetInitialPlaybackAge(double Seconds, uint32 SourceRate)
{
    if (!Pcm || !SourceRate || NumChannels <= 0 || bRepeat || !FMath::IsFinite(Seconds) || Seconds < 0.0)
        return {};
    const int32 FrameBytes = NumChannels * int32(sizeof(int16));
    const int32 TotalFrames = Pcm->Num() / FrameBytes;
    if (Seconds >= double(TotalFrames) / SourceRate) return {};
    const double FrameTime = Seconds * SourceRate;

    const int32 StartFrame = FMath::Min(TotalFrames - 1, FMath::FloorToInt(FrameTime));
    Offset = StartFrame * FrameBytes;
    Duration = float(double(TotalFrames - StartFrame) / SourceRate);
    return StartFrame;
}

int32 UWowPcmSoundWave::GeneratePCMData(uint8* Destination,int32 SamplesNeeded)
{
    if(!Pcm || Pcm->IsEmpty() || SamplesNeeded<=0) return 0;
    const int32 Wanted=SamplesNeeded*sizeof(int16);
    int32 Written=0;
    while(Written<Wanted)
    {
        const int32 Count=FMath::Min(Wanted-Written,Pcm->Num()-Offset);
        if(Count>0) FMemory::Memcpy(Destination+Written,Pcm->GetData()+Offset,Count);
        Offset+=Count; Written+=Count;
        if(Offset==Pcm->Num()) { if(bRepeat) Offset=0; else break; }
    }
    // The mixer requests a complete render quantum even across the end of a
    // finite sound. Returning zero makes it repeatedly request the same buffer.
    if(Written<Wanted) FMemory::Memzero(Destination+Written,Wanted-Written);
    GeneratedBytes+=Written;
    return Wanted;
}
