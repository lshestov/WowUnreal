#pragma once

#include "CoreMinimal.h"

namespace WowPresentation
{
void ApplyVSync(bool bEnabled);
void ApplyFixLag(bool bEnabled);
bool HasFixedD3D12TripleBuffer();

#if !UE_BUILD_SHIPPING
struct FSnapshot
{
    FString RhiName;
    TOptional<int32> VSync;
    TOptional<int32> ConfiguredSyncInterval;
    TOptional<int32> FinishCurrentFrame;
    bool bSupportsFixLag = false;
    FString SwapChainStatus;
    TOptional<uint64> SwapChainAddress;
    TOptional<uint64> QueryPerformanceCounter;
    TOptional<uint32> BufferCount;
    TOptional<uint32> SwapEffect;
    TOptional<uint32> SwapChainFlags;
    TOptional<uint32> LastPresentCount;
    TOptional<uint32> MaximumFrameLatency;
};

FSnapshot ReadSnapshot();
void LogSnapshot(const FSnapshot& Snapshot, const FString& Label);
#endif
}
