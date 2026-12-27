#pragma once

#include "CoreMinimal.h"

namespace WowPresentation
{
void ApplyVSync(bool bEnabled);
void ApplyFixLag(bool bEnabled);
// Zero leaves the stock panel in control when the window is not confirmed.
int32 FixedWindowBufferCount();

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
    TOptional<uint32> BufferFormat;
    TOptional<uint32> SceneFormat;
    TOptional<int32> RequestedHDR;
    TOptional<int32> SceneHDR;
    TOptional<uint32> SwapEffect;
    TOptional<uint32> SwapChainFlags;
    TOptional<uint32> LastPresentCount;
    TOptional<uint32> MaximumFrameLatency;
};

FSnapshot ReadSnapshot();
void LogSnapshot(const FSnapshot& Snapshot, const FString& Label);
#endif
}
