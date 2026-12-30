#include "WowSpellDepthProbe.h"
#include "WowGameplayController.h"
#include "WowM2EmitterComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Dom/JsonObject.h"
#include "Engine/GameViewportClient.h"
#include "Engine/LocalPlayer.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "Materials/MaterialInterface.h"
#include "ProceduralMeshComponent.h"
#include "SceneView.h"
#include "TextureResource.h"
#include "UnrealClient.h"

namespace
{
TArray<UProceduralMeshComponent*> EffectMeshes(const UWowM2EmitterComponent& Effect)
{
    TArray<UProceduralMeshComponent*> Result;
    for (USceneComponent* Child : Effect.GetAttachChildren())
    {
        auto* Mesh = Cast<UProceduralMeshComponent>(Child);
        if (Mesh && Mesh->IsRegistered() && Mesh->IsVisible() && !Mesh->bHiddenInGame)
            Result.Add(Mesh);
    }
    return Result;
}
}

UWowM2EmitterComponent* FWowSpellDepthProbe::Find(AActor& Actor, uint32 Spell, const FString& FileName)
{
    TInlineComponentArray<UWowM2EmitterComponent*> Effects(&Actor);
    const FName SpellTag(*FString::Printf(TEXT("spell:%u"), Spell));
    for (auto* Effect : Effects)
    {
        if (!Effect->IsRegistered() || !Effect->IsEmitting() || !Effect->ComponentHasTag(SpellTag)
            || !Effect->ComponentHasTag(TEXT("phase:aura"))) continue;
        if (Effect->ComponentTags.ContainsByPredicate([&FileName](const FName Tag)
            { return Tag.ToString().EndsWith(FileName, ESearchCase::IgnoreCase); })) return Effect;
    }
    return nullptr;
}

TSharedPtr<FJsonObject> FWowSpellDepthProbe::Capture(AWowGameplayController& Controller, const UWowM2EmitterComponent& Effect)
{
    const auto Meshes = EffectMeshes(Effect);
    auto* World = Controller.GetWorld();
    const auto* Camera = Controller.PlayerCameraManager.Get();
    const auto* Player = Controller.GetLocalPlayer();
    auto* Viewport = World ? World->GetGameViewport() : nullptr;
    FSceneViewProjectionData Projection;
    if (Meshes.IsEmpty() || !Camera || !Player || !Viewport || !Viewport->Viewport
        || !Player->GetProjectionData(Viewport->Viewport, Projection)) return nullptr;
    const FIntRect ViewRect = Projection.GetConstrainedViewRect();
    if (ViewRect.Width() <= 0 || ViewRect.Height() <= 0) return nullptr;

    auto* ViewTarget = Controller.GetViewTarget();
    auto* Capture = NewObject<USceneCaptureComponent2D>(ViewTarget ? ViewTarget : &Controller);
    auto* RenderTarget = NewObject<UTextureRenderTarget2D>(Capture);
    const int32 Width = FMath::Min(480, ViewRect.Width());
    const int32 Height = FMath::Max(1, FMath::RoundToInt(Width * (double(ViewRect.Height()) / ViewRect.Width())));
    RenderTarget->InitCustomFormat(Width, Height, PF_A32B32G32R32F, true);
    RenderTarget->UpdateResourceImmediate(true);
    const auto& View = Camera->GetCameraCacheView();
    Capture->TextureTarget = RenderTarget;
    Capture->CaptureSource = SCS_SceneDepth;
    Capture->FOVAngle = View.FOV;
    Capture->bCaptureEveryFrame = false;
    Capture->bCaptureOnMovement = false;
    Capture->bUseCustomProjectionMatrix = true;
    Capture->CustomProjectionMatrix = Projection.ProjectionMatrix;
    Capture->bOverride_CustomNearClippingPlane = true;
    Capture->CustomNearClippingPlane = View.GetFinalPerspectiveNearClipPlane();
    Capture->SetWorldLocationAndRotation(Projection.ViewOrigin, View.Rotation);
    Capture->RegisterComponent();
    auto* Resource = RenderTarget->GameThread_GetRenderTargetResource();
    const auto ReadDepth = [&](TArray<FLinearColor>& Pixels)
    {
        Capture->CaptureScene();
        return Resource && Resource->ReadLinearColorPixels(Pixels, FReadSurfaceDataFlags(RCM_MinMax))
            && Pixels.Num() == Width * Height;
    };

    TArray<FLinearColor> EffectOnly, Full, WithoutEffect;
    Capture->PrimitiveRenderMode = ESceneCapturePrimitiveRenderMode::PRM_UseShowOnlyList;
    for (auto* Mesh : Meshes) Capture->ShowOnlyComponent(Mesh);
    const bool bReadEffect = ReadDepth(EffectOnly);
    Capture->PrimitiveRenderMode = ESceneCapturePrimitiveRenderMode::PRM_RenderScenePrimitives;
    Capture->ClearShowOnlyComponents();
    const bool bReadFull = ReadDepth(Full);
    for (auto* Mesh : Meshes) Capture->HideComponent(Mesh);
    const bool bReadWithoutEffect = ReadDepth(WithoutEffect);
    Capture->DestroyComponent();
    if (!bReadEffect || !bReadFull || !bReadWithoutEffect) return nullptr;

    const auto IsDepth = [](float Value) { return FMath::IsFinite(Value) && Value > 0.f && Value < 50000.f; };
    constexpr float MinimumSeparation = 12.f;
    constexpr float DepthTolerance = 3.f;
    int32 EffectPixels = 0, WorldBehindPixels = 0, VisiblePixels = 0, ObscuredPixels = 0;
    TSharedPtr<FJsonObject> Witness;
    for (int32 Index = 0; Index < EffectOnly.Num(); ++Index)
    {
        const float EffectDepth = EffectOnly[Index].R;
        const float FullDepth = Full[Index].R;
        const float WorldDepth = WithoutEffect[Index].R;
        if (!IsDepth(EffectDepth)) continue;
        ++EffectPixels;
        if (!IsDepth(WorldDepth)) continue;
        if (WorldDepth + MinimumSeparation < EffectDepth && FMath::IsNearlyEqual(WorldDepth, FullDepth, DepthTolerance))
            ++ObscuredPixels;
        if (EffectDepth + MinimumSeparation >= WorldDepth) continue;
        ++WorldBehindPixels;
        if (!FMath::IsNearlyEqual(EffectDepth, FullDepth, DepthTolerance)) continue;
        ++VisiblePixels;
        if (!Witness)
        {
            Witness = MakeShared<FJsonObject>();
            Witness->SetNumberField(TEXT("u"), (Index % Width + 0.5) / Width);
            Witness->SetNumberField(TEXT("v"), (Index / Width + 0.5) / Height);
            Witness->SetNumberField(TEXT("effectOnlyCm"), EffectDepth);
            Witness->SetNumberField(TEXT("fullSceneCm"), FullDepth);
            Witness->SetNumberField(TEXT("effectHiddenCm"), WorldDepth);
        }
    }
    const auto Result = MakeShared<FJsonObject>();
    Result->SetNumberField(TEXT("width"), Width);
    Result->SetNumberField(TEXT("height"), Height);
    Result->SetStringField(TEXT("cameraUE"), Projection.ViewOrigin.ToString());
    Result->SetStringField(TEXT("cameraRotation"), View.Rotation.ToString());
    Result->SetNumberField(TEXT("geometryPasses"), Effect.GetGeometryCount());
    Result->SetNumberField(TEXT("effectOnlyPixels"), EffectPixels);
    Result->SetNumberField(TEXT("worldBehindPixels"), WorldBehindPixels);
    Result->SetNumberField(TEXT("visibleInFrontPixels"), VisiblePixels);
    Result->SetNumberField(TEXT("hiddenBehindWorldPixels"), ObscuredPixels);
    if (Witness) Result->SetObjectField(TEXT("overlapWitness"), Witness);
    return Result;
}

bool FWowSpellAlphaSamples::Add(const UWowM2EmitterComponent& Effect, double Now)
{
    if (SampleCount == 0)
    {
        EffectId = Effect.GetUniqueID();
        FirstSampleTime = Now;
    }
    if (Effect.GetUniqueID() != EffectId) return false;
    // Spell emitters put model geometry after particle sections and before ribbons.
    const int32 FirstGeometry = Effect.GetEmitterCount();
    const int32 GeometryEnd = FirstGeometry + Effect.GetGeometryCount();
    for (auto* Mesh : EffectMeshes(Effect))
    {
        for (int32 Index = FirstGeometry; Index < FMath::Min(GeometryEnd, Mesh->GetNumSections()); ++Index)
        {
            const auto* Material = Mesh->GetMaterial(Index);
            const auto* Section = Mesh->GetProcMeshSection(Index);
            if (!Material || Material->GetBlendMode() != BLEND_Additive || !Section || Section->ProcVertexBuffer.IsEmpty()) continue;
            const uint64 Key = (uint64(Mesh->GetUniqueID()) << 32) | uint32(Index);
            auto& Range = Sections.FindOrAdd(Key);
            const uint8 Alpha = Section->ProcVertexBuffer[0].Color.A;
            Range.Minimum = FMath::Min(Range.Minimum, Alpha);
            Range.Maximum = FMath::Max(Range.Maximum, Alpha);
        }
    }
    ++SampleCount;
    return true;
}

int32 FWowSpellAlphaSamples::GetMaxAlphaSpan() const
{
    int32 Result = 0;
    for (const auto& Pair : Sections) Result = FMath::Max(Result, int32(Pair.Value.Maximum) - Pair.Value.Minimum);
    return Result;
}

int32 FWowSpellAlphaSamples::GetMaxAlpha() const
{
    int32 Result = 0;
    for (const auto& Pair : Sections) Result = FMath::Max(Result, int32(Pair.Value.Maximum));
    return Result;
}

TSharedRef<FJsonObject> FWowSpellAlphaSamples::Report(double Now) const
{
    const auto Result = MakeShared<FJsonObject>();
    Result->SetNumberField(TEXT("sameEffectSamples"), SampleCount);
    Result->SetNumberField(TEXT("durationSeconds"), Now - FirstSampleTime);
    Result->SetNumberField(TEXT("maxSameSectionAlphaSpan"), GetMaxAlphaSpan());
    Result->SetNumberField(TEXT("maxAlpha"), GetMaxAlpha());
    TArray<TSharedPtr<FJsonValue>> Rows;
    for (const auto& Pair : Sections)
    {
        const auto Row = MakeShared<FJsonObject>();
        Row->SetNumberField(TEXT("meshId"), uint32(Pair.Key >> 32));
        Row->SetNumberField(TEXT("materialSlot"), uint32(Pair.Key));
        Row->SetNumberField(TEXT("minimumAlpha"), Pair.Value.Minimum);
        Row->SetNumberField(TEXT("maximumAlpha"), Pair.Value.Maximum);
        Rows.Add(MakeShared<FJsonValueObject>(Row));
    }
    Result->SetArrayField(TEXT("additiveSections"), Rows);
    return Result;
}
