#include "WowSkyM2Probe.h"

#if UE_BUILD_DEVELOPMENT
#include "Camera/PlayerCameraManager.h"
#include "CollisionQueryParams.h"
#include "CoreGlobals.h"
#include "DynamicRHI.h"
#include "Engine/Engine.h"
#include "HAL/PlatformTime.h"
#include "Math/InverseRotationMatrix.h"
#include "RHIGlobals.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/GameViewportClient.h"
#include "Engine/LocalPlayer.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "Formats/M2Types.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Kismet/KismetRenderingLibrary.h"
#include "Math/Float16Color.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "RenderGraphBuilder.h"
#include "RenderGraphUtils.h"
#include "RenderingThread.h"
#include "RHIGPUReadback.h"
#include "SceneView.h"
#include "TextureResource.h"
#include "UnrealClient.h"
#include "WowDoodadManager.h"
#include "WowM2EmitterComponent.h"
#include "WowSkyManager.h"
#include "WowWmoArea.h"
#include "WowWorldManager.h"

DEFINE_LOG_CATEGORY_STATIC(LogWowSkyM2Probe, Log, All);

namespace
{
const FIntPoint ProbeSize(1280, 900);
constexpr int32 SampleSide = 16;
constexpr double SampleTimeoutSeconds = 2.;

bool HasVisibleSample(const FFloat16Color* Pixels, int32 Pitch)
{
    bool bNonBlack = false;
    for (int32 Y = 0; Y < SampleSide; ++Y)
        for (int32 X = 0; X < SampleSide; ++X)
        {
            const auto& Pixel = Pixels[Y * Pitch + X];
            const float R = Pixel.R.GetFloat(), G = Pixel.G.GetFloat(), B = Pixel.B.GetFloat();
            if (!FMath::IsFinite(R) || !FMath::IsFinite(G) || !FMath::IsFinite(B)) return false;
            bNonBlack |= FMath::Max3(R, G, B) > .001f;
        }
    return bNonBlack;
}

struct FSupportedModel
{
    const TCHAR* File;
    int32 Batches;
};

TOptional<FSupportedModel> Supported(uint32 ID)
{
    if (ID == 7) return FSupportedModel{TEXT("HellfireSkyBox"), 34};
    if (ID == 10) return FSupportedModel{TEXT("NetherstormSkyBox"), 41};
    return {};
}
}

struct FWowSkyM2Probe::FAsyncSample
{
    enum class EStatus : uint8 { Pending, Visible, Invalid };
    TUniquePtr<FRHIGPUTextureReadback> Readback; // created and used on the rendering thread
    TAtomic<EStatus> Status{EStatus::Pending};
    TAtomic<bool> PollScheduled{false};
};

FWowSkyM2Probe::FWowSkyM2Probe(AWowSkyManager& InOwner) : Owner(InOwner)
{
    const TCHAR* CommandLine = FCommandLine::Get();
    bAsyncReadback = FParse::Param(CommandLine, TEXT("WowSkyM2ProbeAsync"));
    bContinuous = FParse::Param(CommandLine, TEXT("WowSkyM2ProbeContinuous"));
    bAnimate = bContinuous && FParse::Param(CommandLine, TEXT("WowSkyM2ProbeAnimate"));
    FParse::Value(CommandLine, TEXT("WowSkyM2ProbePhaseMs="), PhaseMs);
    PhaseMs = FMath::Clamp(PhaseMs, 0, 3600000);
}

FWowSkyM2Probe::~FWowSkyM2Probe()
{
    SetComposited(false);
    if (Queued && !CaptureFence.IsFenceComplete()) CaptureFence.Wait();
    ReleaseCapture();
}

void FWowSkyM2Probe::ReleaseCapture()
{
    const auto Destroy = [this](UActorComponent* Component)
    {
        if (!Component) return;
        Owner.RemoveInstanceComponent(Component);
        Component->DestroyComponent();
    };
    Destroy(Capture.Get());
    Capture.Reset();
    for (auto& Mesh : BaseCopies)
        Destroy(Mesh.Get());
    BaseCopies.Reset();
    for (auto& Pair : Models)
        Destroy(Pair.Value.Get());
    Models.Reset();
    FailedModels.Reset();
    Queued.Reset();
    ReleaseSample();
    Composite.Reset();
    Target.Reset();
}

bool FWowSkyM2Probe::FView::AgreesWith(const FView& Other) const
{
    if (Map != Other.Map || Time != Other.Time || PhaseMs != Other.PhaseMs || Effect != Other.Effect || LightParam != Other.LightParam
        || !Eye.Equals(Other.Eye, .01) || !Rotation.Equals(Other.Rotation, .001)
        || !Projection.Equals(Other.Projection, 1.e-6) || Draw.bDrawBase != Other.Draw.bDrawBase
        || Draw.Layers.Num() != Other.Draw.Layers.Num()) return false;
    for (int32 Index = 0; Index < Draw.Layers.Num(); ++Index)
    {
        const auto& A = Draw.Layers[Index];
        const auto& B = Other.Draw.Layers[Index];
        if (A.Skybox.ID != B.Skybox.ID || A.Skybox.Flags != B.Skybox.Flags || A.Weight != B.Weight) return false;
    }
    return true;
}

FString FWowSkyM2Probe::FView::Describe() const
{
    FString Layers;
    for (const auto& Layer : Draw.Layers)
    {
        if (!Layers.IsEmpty()) Layers += TEXT(",");
        Layers += FString::Printf(TEXT("%u:%.6f"), Layer.Skybox.ID, Layer.Weight);
    }
    return FString::Printf(TEXT("eye=%s rotation=%s fov=%.4f base=%d poseMs=%d effect=%u light=%u layers=%s"),
        *Eye.ToCompactString(), *Rotation.ToCompactString(), Fov, Draw.bDrawBase, PhaseMs, Effect, LightParam, *Layers);
}

void FWowSkyM2Probe::LogState(const TCHAR* State, const FView* View)
{
    const FName Next(State);
    if (!View && LastState == Next) return;
    LastState = Next;
    UE_LOG(LogWowSkyM2Probe, Display, TEXT("SKYM2_PROBE frame=%llu ticket=%llu map=%d state=%s %s"),
        GFrameCounter, Ticket, Owner.CurrentMapId, State, View ? *View->Describe() : TEXT(""));
}

void FWowSkyM2Probe::SetComposited(bool bEnabled)
{
    if (bVisible == bEnabled) return;
    bVisible = bEnabled;
    if (Owner.SkydomeMesh)
        Owner.SkydomeMesh->SetMaterial(0, bEnabled ? Composite.Get() : Owner.SkydomeMaterial.Get());
    for (auto* Mesh : {Owner.CloudMesh.Get(), Owner.SunDiscMesh.Get(), Owner.MoonDiscMesh.Get(), Owner.SecondMoonDiscMesh.Get()})
        if (Mesh) Mesh->SetVisibleInSceneCaptureOnly(bEnabled);
}

void FWowSkyM2Probe::Restore(const TCHAR* Reason)
{
    SetComposited(false);
    Previous.Reset();
    Approved.Reset();
    // Keep an outstanding fence alive but invalidate its view even if the camera returns immediately.
    if (Queued) Queued->Map = INDEX_NONE;
    LogState(Reason);
}

void FWowSkyM2Probe::LeaveMap()
{
    Rejected.Reset();
    Restore(TEXT("map-invalidated"));
}

bool FWowSkyM2Probe::Initialize()
{
    if (Capture.IsValid()) return true;
    if (bMaterialUnavailable) return false;
    auto* Parent = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Materials/M_WowSkyCaptureComposite"));
    if (!Parent)
    {
        bMaterialUnavailable = true;
        return false;
    }
    Target.Reset(NewObject<UTextureRenderTarget2D>(&Owner, NAME_None, RF_Transient));
    Target->ClearColor = FLinearColor::Black;
    Target->AddressX = TA_Clamp;
    Target->AddressY = TA_Clamp;
    Target->TargetGamma = 1.f;
    Target->InitCustomFormat(ProbeSize.X, ProbeSize.Y, PF_FloatRGBA, true);
    Target->UpdateResourceImmediate(true);
    Composite.Reset(UMaterialInstanceDynamic::Create(Parent, &Owner));
    if (!Composite.Get())
    {
        Target.Reset();
        bMaterialUnavailable = true;
        return false;
    }
    Composite->SetTextureParameterValue(TEXT("CapturedLinearSky"), Target.Get());

    auto* Component = NewObject<USceneCaptureComponent2D>(&Owner, NAME_None, RF_Transient);
    Owner.AddInstanceComponent(Component);
    Capture = Component;
    Component->TextureTarget = Target.Get();
    Component->CaptureSource = SCS_FinalColorHDR;
    Component->CompositeMode = SCCM_Overwrite;
    Component->bCaptureEveryFrame = false;
    Component->bCaptureOnMovement = false;
    Component->bExcludeFromSceneTextureExtents = true;
    Component->bUseRayTracingIfEnabled = false;
    Component->bUseCustomProjectionMatrix = true;
    Component->PrimitiveRenderMode = ESceneCapturePrimitiveRenderMode::PRM_UseShowOnlyList;
    auto& Flags = Component->ShowFlags;
    Flags.SetFog(false);
    Flags.SetVolumetricFog(false);
    Flags.SetAtmosphere(false);
    Flags.SetAntiAliasing(false);
    Flags.SetTemporalAA(false);
    Flags.SetSeparateTranslucency(false);
    Flags.SetMotionBlur(false);
    Flags.SetDepthOfField(false);
    Flags.SetBloom(false);
    Flags.SetTonemapper(false);
    Flags.SetPostProcessMaterial(false);
    Flags.SetToneCurve(false);
    Flags.SetColorGrading(false);
    Flags.SetEyeAdaptation(false);
    Flags.SetLocalExposure(false);
    auto& Settings = Component->PostProcessSettings;
    Settings.bOverride_AutoExposureMethod = true;
    Settings.AutoExposureMethod = AEM_Manual;
    Settings.bOverride_AutoExposureBias = true;
    Settings.AutoExposureBias = 0.f;
    Settings.bOverride_AutoExposureApplyPhysicalCameraExposure = true;
    Settings.AutoExposureApplyPhysicalCameraExposure = false;
    Component->RegisterComponent();
    BaseCopies.SetNum(5);
    return true;
}

bool FWowSkyM2Probe::LoadModel(const FWowSkyboxLayer& Layer)
{
    const uint32 ID = Layer.Skybox.ID;
    if (const auto* Existing = Models.Find(ID); Existing && Existing->IsValid()) return true;
    if (FailedModels.Contains(ID)) return false;
    const auto* World = Owner.LiquidWorld.Get();
    if (!World || !World->GetMpqManager() || !World->GetAssetCache()) return false;
    const auto Expected = Supported(ID);
    const double Started = FPlatformTime::Seconds();
    if (!Expected || FPaths::GetBaseFilename(Layer.Skybox.ModelPath).Compare(Expected->File, ESearchCase::IgnoreCase) != 0)
    {
        FailedModels.Add(ID);
        return false;
    }
    const auto Model = FWowDoodadManager::GetOrParseM2(Layer.Skybox.ModelPath, World->GetMpqManager());
    if (!Model || !(Model->HeaderFlags & 0x10) || Model->RenderPasses.Num() != Expected->Batches
        || Model->RenderPasses.ContainsByPredicate([](const auto& Pass) {
        return Pass.TextureCount != 1 || Pass.TexCoord != 0 || !(Pass.Flags & 1) || (Pass.Flags & 8)
            || (Pass.BlendMode != 0 && Pass.BlendMode != 2 && Pass.BlendMode != 4);
    }))
    {
        FailedModels.Add(ID);
        return false;
    }
    TArray<int32, TInlineAllocator<48>> Passes;
    for (int32 Index = 0; Index < Model->RenderPasses.Num(); ++Index) Passes.Add(Index);
    auto* Geometry = NewObject<UWowM2EmitterComponent>(&Owner, NAME_None, RF_Transient);
    Owner.AddInstanceComponent(Geometry);
    Geometry->ConfigureSkyProbe();
    Geometry->SetWorldLocation(FVector::ZeroVector);
    Geometry->RegisterComponent();
    if (!Geometry->Initialize(Model, World->GetMpqManager(), World->GetAssetCache(), 60.f, true, true, Passes)
        || Geometry->GetGeometryCount() != Expected->Batches)
    {
        Owner.RemoveInstanceComponent(Geometry);
        Geometry->DestroyComponent();
        FailedModels.Add(ID);
        return false;
    }
    Models.Add(ID, Geometry);
    UE_LOG(LogWowSkyM2Probe, Display, TEXT("SKYM2_SOURCE id=%u batches=%d parseBuildMs=%.3f path=%s"),
        ID, Expected->Batches, 1000. * (FPlatformTime::Seconds() - Started), *Layer.Skybox.ModelPath);
    return true;
}

void FWowSkyM2Probe::CopyBase(const FView& View, bool bIncludeInCapture)
{
    if (!View.Draw.bDrawBase) return;
    const auto Parts = {Owner.SkydomeMesh.Get(), Owner.CloudMesh.Get(), Owner.SunDiscMesh.Get(),
        Owner.MoonDiscMesh.Get(), Owner.SecondMoonDiscMesh.Get()};
    int32 Index = 0;
    for (auto* Source : Parts)
    {
        auto& Slot = BaseCopies[Index++];
        if (!Source || !Source->IsVisible()) continue;
        auto* Material = Source == Owner.SkydomeMesh.Get() ? Owner.SkydomeMaterial.Get() : Source->GetMaterial(0);
        auto Transform = Source->GetComponentTransform();
        Transform.AddToTranslation(-View.Eye);
        if (!Slot.IsValid())
        {
            auto* Copy = NewObject<UStaticMeshComponent>(&Owner, NAME_None, RF_Transient);
            Owner.AddInstanceComponent(Copy);
            Copy->SetStaticMesh(Source->GetStaticMesh());
            Copy->SetCollisionEnabled(ECollisionEnabled::NoCollision);
            Copy->SetCanEverAffectNavigation(false);
            Copy->SetCastShadow(false);
            Copy->SetVisibleInRayTracing(false);
            Copy->bAffectDistanceFieldLighting = false;
            Copy->bAffectDynamicIndirectLighting = false;
            Copy->SetVisibleInSceneCaptureOnly(true);
            Copy->SetTranslucentSortPriority(-128 + Source->TranslucencySortPriority);
            Copy->SetMaterial(0, Material);
            Copy->SetWorldTransform(Transform);
            Copy->RegisterComponent();
            Slot = Copy;
        }
        else
        {
            auto* Copy = Slot.Get();
            if (Copy->GetMaterial(0) != Material) Copy->SetMaterial(0, Material);
            Copy->SetWorldTransform(Transform);
        }
        if (bIncludeInCapture) Capture->ShowOnlyComponent(Slot.Get());
    }
}

bool FWowSkyM2Probe::ReadCapture() const
{
    auto* Resource = Target->GameThread_GetRenderTargetResource();
    if (!Resource) return false;
    // One small synchronous read per distinct settled view, never per ordinary game frame.
    const FIntPoint Mid = ProbeSize / 2;
    const FIntPoint Half(SampleSide / 2, SampleSide / 2);
    TArray<FFloat16Color> Sample;
    return Resource->ReadFloat16Pixels(Sample, FReadSurfaceDataFlags(RCM_MinMax), FIntRect(Mid - Half, Mid + Half))
        && Sample.Num() == SampleSide * SampleSide && HasVisibleSample(Sample.GetData(), SampleSide);
}

void FWowSkyM2Probe::QueueSample()
{
    PendingSample = MakeShared<FAsyncSample, ESPMode::ThreadSafe>();
    auto* Resource = Target->GameThread_GetRenderTargetResource();
    if (!Resource)
    {
        PendingSample->Status.Store(FAsyncSample::EStatus::Invalid);
        return;
    }
    // The existing command fence is placed after this command. The RT resource
    // lives through that fence, and the graph owns the copy's RHI reference.
    ENQUEUE_RENDER_COMMAND(WowSkyM2QueueSample)([Sample = PendingSample, Resource](FRHICommandListImmediate& RHICmdList)
    {
        const auto& SourceRHI = Resource->GetShaderResourceTexture();
        if (!SourceRHI.IsValid())
        {
            Sample->Status.Store(FAsyncSample::EStatus::Invalid);
            return;
        }
        FRDGBuilder GraphBuilder(RHICmdList, RDG_EVENT_NAME("WowSkyM2Sample"));
        const auto Source = RegisterExternalTexture(GraphBuilder, SourceRHI.GetReference(), TEXT("WowSkyM2ProbeSurface"));
        const FIntPoint Mid = ProbeSize / 2;
        const int32 Half = SampleSide / 2;
        Sample->Readback = MakeUnique<FRHIGPUTextureReadback>(TEXT("WowSkyM2Sample"));
        AddEnqueueCopyPass(GraphBuilder, Sample->Readback.Get(), Source,
            FResolveRect(Mid.X - Half, Mid.Y - Half, Mid.X + Half, Mid.Y + Half));
        GraphBuilder.SetTextureAccessFinal(Source, ERHIAccess::SRVGraphics);
        GraphBuilder.Execute();
    });
}

void FWowSkyM2Probe::ReleaseSample()
{
    if (!PendingSample) return;
    // Release the CPU owner on the same thread that initializes and polls it.
    // Previously queued RHI commands still own their deferred-release resources.
    ENQUEUE_RENDER_COMMAND(WowSkyM2ReleaseSample)(
        [Sample = MoveTemp(PendingSample)](FRHICommandListImmediate&) mutable { Sample.Reset(); });
}

void FWowSkyM2Probe::Update()
{
    if (!GDynamicRHI || GUsingNullRHI) return Restore(TEXT("legacy-no-rhi"));
    if (Owner.CurrentMapId != 530 || !Owner.bHasDbcLights || !Owner.SkydomeMesh || !Owner.SkydomeMaterial)
    {
        Restore(TEXT("legacy-map-or-sky"));
        if (Owner.CurrentMapId != 530 && Capture.IsValid() && (!Queued || CaptureFence.IsFenceComplete()))
        {
            ReleaseCapture();
            LogState(TEXT("released-capture"));
        }
        return;
    }
    if (!Owner.LiquidWorld.IsValid() || !Owner.LiquidWorld->IsStreamingWorkIdle())
        return Restore(TEXT("legacy-streaming"));
    if (!bContinuous && Owner.TimeSpeed != 0.f) return Restore(TEXT("legacy-clock-running"));
    auto& Variables = IConsoleManager::Get();
    static const auto* AA = Variables.FindConsoleVariable(TEXT("r.AntiAliasingMethod"));
    static const auto* Percentage = Variables.FindConsoleVariable(TEXT("r.ScreenPercentage"));
    static const auto* Dynamic = Variables.FindConsoleVariable(TEXT("r.DynamicRes.OperationMode"));
    if (!AA || AA->GetInt() || !Percentage || Percentage->GetFloat() != 100.f || (Dynamic && Dynamic->GetInt()))
        return Restore(TEXT("legacy-probe-view-settings"));
    if (Owner.FogState.CameraLiquidType || Owner.FogState.bIndoorDepthFog)
        return Restore(TEXT("legacy-interior-or-immersion"));

    auto* World = Owner.GetWorld();
    const auto* Controller = World ? World->GetFirstPlayerController() : nullptr;
    const auto* Player = Controller ? Controller->GetLocalPlayer() : nullptr;
    const auto* Camera = Controller ? Controller->PlayerCameraManager.Get() : nullptr;
    auto* Viewport = Player && Player->ViewportClient ? Player->ViewportClient->Viewport : nullptr;
    FSceneViewProjectionData Projection;
    if (!Viewport || !Camera || (GEngine && GEngine->IsStereoscopic3D(Viewport))
        || Viewport->GetSceneHDREnabled() || Viewport->GetSizeXY() != ProbeSize
        || !Player->GetProjectionData(Viewport, Projection)
        || Projection.GetConstrainedViewRect() != FIntRect(FIntPoint::ZeroValue, ProbeSize)
        || !Projection.IsPerspectiveProjection() || Projection.ViewOrigin.ContainsNaN()
        || Projection.ViewRotationMatrix.ContainsNaN() || Projection.ProjectionMatrix.ContainsNaN())
        return Restore(TEXT("legacy-view"));

    // The isolated capture is driven by the camera manager's mono POV.
    // Refuse to publish it if the local player's view overrides that POV.
    const FRotator Rotation = Camera->GetCameraRotation();
    const FMatrix CameraAxes(FPlane(0, 0, 1, 0), FPlane(1, 0, 0, 0), FPlane(0, 1, 0, 0), FPlane(0, 0, 0, 1));
    if (Rotation.ContainsNaN() || !Projection.ViewOrigin.Equals(Camera->GetCameraLocation(), .01)
        || !Projection.ViewRotationMatrix.Equals(FInverseRotationMatrix(Rotation) * CameraAxes, 1.e-6))
        return Restore(TEXT("legacy-view-override"));

    const auto Selection = Owner.InspectSkyboxSelection();
    FView Desired{Projection.ViewOrigin, Rotation, Projection.ProjectionMatrix, Camera->GetFOVAngle(),
        Owner.CurrentMapId, Owner.GetTimeOfDay(), PhaseMs, Owner.EnvironmentEffectId, Owner.OverrideLightParam,
        Selection.BuildDrawPlan(true, [](const FWowSkyboxLayer&) { return true; })};
    if (Desired.Draw.Layers.IsEmpty()) return Restore(TEXT("legacy-no-model"));
    if (Desired.Draw.bDrawBase && !Owner.bDiscTexturesLoaded) return Restore(TEXT("legacy-base-loading"));
    for (const auto& Layer : Desired.Draw.Layers)
        if (!Supported(Layer.Skybox.ID)) return Restore(TEXT("legacy-unsupported-layer"));
    uint32 Only = 0;
    if (FParse::Value(FCommandLine::Get(), TEXT("WowSkyM2ProbeOnly="), Only))
    {
        if (!Supported(Only)) return Restore(TEXT("legacy-invalid-isolation-control"));
        Desired.Draw.Layers.RemoveAll([Only](const auto& Layer) { return Layer.Skybox.ID != Only; });
        if (Desired.Draw.Layers.IsEmpty()) return Restore(TEXT("legacy-isolation-layer-absent"));
    }

    if (bContinuous)
    {
        if (bAnimate)
            Desired.PhaseMs = int32(FMath::Fmod(World->GetTimeSeconds(), 86400.) * 1000.);
        return UpdateContinuous(Desired);
    }

    const bool bSettledView = Previous && Previous->AgreesWith(Desired);
    Previous = Desired;
    if (Approved && Approved->AgreesWith(Desired)) return;
    if (bVisible)
    {
        SetComposited(false);
        LogState(TEXT("legacy-view-changed"), &Desired);
    }
    Approved.Reset();
    if (Queued)
    {
        if (!Queued->AgreesWith(Desired)) Queued->Map = INDEX_NONE;
        if (!CaptureFence.IsFenceComplete()) return;
        const bool bMatches = Queued->AgreesWith(Desired);
        const auto Status = PendingSample ? PendingSample->Status.Load() : FAsyncSample::EStatus::Invalid;
        if (bMatches && PendingSample && Status == FAsyncSample::EStatus::Pending)
        {
            // The submission fence above does not guarantee GPU completion.
            // Keep the legacy sky if this diagnostic ticket never becomes ready.
            if (FPlatformTime::Seconds() - QueuedAt >= SampleTimeoutSeconds)
            {
                Queued.Reset();
                ReleaseSample();
                Rejected = Desired;
                LogState(TEXT("legacy-readback-timeout"), &Desired);
                return;
            }
            if (!PendingSample->PollScheduled.Exchange(true))
            {
                ENQUEUE_RENDER_COMMAND(WowSkyM2PollSample)([Sample = PendingSample](FRHICommandListImmediate&)
                {
                    if (Sample->Status.Load() == FAsyncSample::EStatus::Pending &&
                        Sample->Readback && Sample->Readback->IsReady())
                    {
                        int32 Pitch = 0;
                        int32 Height = 0;
                        auto* Pixels = static_cast<const FFloat16Color*>(Sample->Readback->Lock(Pitch, &Height));
                        const bool bVisible = Pixels && Pitch >= SampleSide && Height >= SampleSide
                            && HasVisibleSample(Pixels, Pitch);
                        if (Pixels) Sample->Readback->Unlock();
                        Sample->Status.Store(bVisible ? FAsyncSample::EStatus::Visible : FAsyncSample::EStatus::Invalid);
                    }
                    Sample->PollScheduled.Store(false);
                });
            }
            return;
        }
        Queued.Reset();
        ReleaseSample();
        if (bMatches)
        {
            const double ReadStarted = FPlatformTime::Seconds();
            const bool bRead = bAsyncReadback ? Status == FAsyncSample::EStatus::Visible : ReadCapture();
            if (bAsyncReadback)
                UE_LOG(LogWowSkyM2Probe, Display, TEXT("SKYM2_ASYNC ticket=%llu ready=%d"), Ticket, bRead);
            UE_LOG(LogWowSkyM2Probe, Display, TEXT("SKYM2_COST ticket=%llu readbackMs=%.3f accepted=%d"),
                Ticket, 1000. * (FPlatformTime::Seconds() - ReadStarted), bRead);
            if (!bRead)
            {
                Rejected = Desired;
                LogState(TEXT("legacy-empty-or-invalid-target"), &Desired);
                return;
            }
            if (bQueuedWithoutBase)
            {
                LogState(TEXT("models-only-sampled"), &Desired);
                Enqueue(Desired, false);
                return;
            }
            Approved = Desired;
            SetComposited(true);
            LogState(TEXT("sampled-and-switched"), &Desired);
            return;
        }
        LogState(TEXT("discarded-stale-capture"), &Desired);
    }
    if (Rejected && Rejected->AgreesWith(Desired)) return;
    if (!bSettledView)
    {
        LogState(TEXT("legacy-view-settling"));
        return;
    }
    const auto Area = UWowWmoAreaComponent::Locate(World, Desired.Eye, Desired.Map);
    if (Area.Indoors || Area.bUsesWmoLighting
        || World->LineTraceTestByObjectType(Desired.Eye, Desired.Eye + FVector(0., 0., 50000.),
            FCollisionObjectQueryParams(ECC_WorldStatic), FCollisionQueryParams(SCENE_QUERY_STAT(WowSkyM2Probe), true)))
    {
        Rejected = Desired;
        return Restore(TEXT("legacy-covered-eye"));
    }
    if (!Initialize()) return Restore(TEXT("legacy-no-cooked-composite"));
    for (const auto& Layer : Desired.Draw.Layers)
        if (!LoadModel(Layer)) return Restore(TEXT("legacy-incomplete-model"));

    Enqueue(Desired, Desired.Draw.bDrawBase);
}

void FWowSkyM2Probe::UpdateContinuous(const FView& View)
{
    const bool bMoved = !Previous || !Previous->Eye.Equals(View.Eye, .01);
    const bool bRotated = !Previous || !Previous->Rotation.Equals(View.Rotation, .001);
    if (bMoved)
    {
        auto* World = Owner.GetWorld();
        const auto Area = UWowWmoAreaComponent::Locate(World, View.Eye, View.Map);
        if (Area.Indoors || Area.bUsesWmoLighting ||
            World->LineTraceTestByObjectType(View.Eye, View.Eye + FVector(0., 0., 50000.),
                FCollisionObjectQueryParams(ECC_WorldStatic), FCollisionQueryParams(SCENE_QUERY_STAT(WowSkyM2Probe), true)))
            return Restore(TEXT("legacy-covered-eye"));
    }
    if (!Initialize()) return Restore(TEXT("legacy-no-cooked-composite"));
    for (const auto& Layer : View.Draw.Layers)
        if (!LoadModel(Layer)) return Restore(TEXT("legacy-incomplete-model"));

    // Isolated experiment. Submit the capture for this mono POV in PostUpdateWork,
    // before the main view reads the target. No CPU readback or per-frame fence.
    const double Started = FPlatformTime::Seconds();
    PrepareCapture(View, false);
    Capture->CaptureScene();
    ++Ticket;
    if (!bVisible || bMoved || bRotated || Ticket % 300 == 0)
    {
        LogState(TEXT("continuous-submitted"), &View);
        UE_LOG(LogWowSkyM2Probe, Display, TEXT("SKYM2_COST ticket=%llu continuousMs=%.3f"),
            Ticket, 1000. * (FPlatformTime::Seconds() - Started));
    }
    SetComposited(true);
    Previous = View;
}

void FWowSkyM2Probe::PrepareCapture(const FView& View, bool bWithoutBase)
{
    Capture->ShowOnlyComponents.Reset();
    // Register the fully configured base before the models-only ticket.
    // Its visibility in that ticket is still limited by the show-only list.
    CopyBase(View, !bWithoutBase);
    for (int32 Index = 0; Index < View.Draw.Layers.Num(); ++Index)
    {
        const auto& Layer = View.Draw.Layers[Index];
        Models.FindChecked(Layer.Skybox.ID)->PrepareSkyProbe(Layer.Weight, Index, View.Rotation, View.PhaseMs, *Capture.Get());
    }
    Capture->CustomProjectionMatrix = View.Projection;
    Capture->FOVAngle = View.Fov;
    Capture->SetWorldLocationAndRotation(FVector::ZeroVector, View.Rotation);
    Capture->bCameraCutThisFrame = true;
}

void FWowSkyM2Probe::Enqueue(const FView& View, bool bWithoutBase)
{
    const double PreparedAt = FPlatformTime::Seconds();
    PrepareCapture(View, bWithoutBase);
    // Poison this ticket's target before requesting a draw. A no-op capture must not
    // pass readback using pixels written by the previous viewpoint or map.
    UKismetRenderingLibrary::ClearRenderTarget2D(&Owner, Target.Get(), FLinearColor::Black);
    const double SubmittedAt = FPlatformTime::Seconds();
    Capture->CaptureScene();
    if (bAsyncReadback) QueueSample();
    CaptureFence.BeginFence(FRenderCommandFence::ESyncDepth::RHIThread);
    Queued = View;
    QueuedAt = SubmittedAt;
    bQueuedWithoutBase = bWithoutBase;
    ++Ticket;
    LogState(bWithoutBase ? TEXT("enqueued-models-only") : TEXT("enqueued"), &View);
    UE_LOG(LogWowSkyM2Probe, Display, TEXT("SKYM2_COST ticket=%llu prepareMs=%.3f submitMs=%.3f"),
        Ticket, 1000. * (SubmittedAt - PreparedAt), 1000. * (FPlatformTime::Seconds() - SubmittedAt));
}
#endif
