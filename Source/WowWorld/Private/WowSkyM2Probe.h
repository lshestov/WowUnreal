#pragma once

#include "CoreMinimal.h"

#if UE_BUILD_DEVELOPMENT
#include "RenderCommandFence.h"
#include "UObject/StrongObjectPtr.h"
#include "WowSkyboxSelection.h"
#include "WowSkyGeometry.h"

class AWowSkyManager;
class UMaterialInstanceDynamic;
class USceneCaptureComponent2D;
class UStaticMeshComponent;
class UTextureRenderTarget2D;
class UWowM2EmitterComponent;

/** Fixed-clock sky capture for the two verified 12340 Outland models. */
class FWowSkyM2Probe
{
public:
    explicit FWowSkyM2Probe(AWowSkyManager& InOwner);
    ~FWowSkyM2Probe();
    void LeaveMap();
    void Update();

private:
    struct FView
    {
        FVector Eye;
        FRotator Rotation;
        FMatrix Projection;
        float Fov;
        int32 Map;
        double Time;
        int32 PhaseMs;
        uint32 Effect;
        uint32 LightParam;
        FWowSkyboxDrawPlan Draw;
        bool AgreesWith(const FView& Other) const;
        FString Describe() const;
    };

    AWowSkyManager& Owner;
    WowSkyGeometry::FSample LocalGeometry;
    TWeakObjectPtr<USceneCaptureComponent2D> Capture;
    TStrongObjectPtr<UTextureRenderTarget2D> Target;
    TStrongObjectPtr<UMaterialInstanceDynamic> Composite;
    TArray<TWeakObjectPtr<UStaticMeshComponent>, TInlineAllocator<5>> BaseCopies;
    TMap<uint32, TWeakObjectPtr<UWowM2EmitterComponent>> Models;
    TSet<uint32> FailedModels;
    FRenderCommandFence CaptureFence;
    struct FAsyncSample;
    TSharedPtr<FAsyncSample, ESPMode::ThreadSafe> PendingSample;
    bool bAsyncReadback = false;
    bool bContinuous = false;
    bool bAnimate = false;
    int32 PhaseMs = 0;
    void QueueSample();
    void ReleaseSample();
    TOptional<FView> Previous, Queued, Approved, Rejected;
    double QueuedAt = 0.;
    bool bVisible = false;
    bool bQueuedWithoutBase = false;
    bool bMaterialUnavailable = false;
    uint64 Ticket = 0;
    FName LastState;

    bool Initialize();
    bool LoadModel(const FWowSkyboxLayer& Layer);
    bool ReadCapture() const;
    void PrepareCapture(const FView& View, bool bWithoutBase);
    void UpdateContinuous(const FView& View);
    void Enqueue(const FView& View, bool bWithoutBase);
    void ReleaseCapture();
    void CopyBase(const FView& View, bool bIncludeInCapture);
    void SetComposited(bool bEnabled);
    void Restore(const TCHAR* Reason);
    void LogState(const TCHAR* State, const FView* View = nullptr);
};
#endif
