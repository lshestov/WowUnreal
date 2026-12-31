#include "WowViewDepthSnapshot.h"
#include "Camera/CameraComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/BoxComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/MeshComponent.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Coord/WowCoordinate.h"
#include "Dom/JsonObject.h"
#include "Engine/GameViewportClient.h"
#include "Engine/LocalPlayer.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "SceneView.h"
#include "Materials/Material.h"
#include "Materials/MaterialInterface.h"
#include "UnrealClient.h"
#include "TextureResource.h"
#include "WowCameraBoomComponent.h"
#include "WowGameplayController.h"
#include "WowPlayerCharacter.h"
#include "WowTerrainTile.h"
#include "WowWmoArea.h"

namespace
{
constexpr float NearbyDepth = 5000.f; // cm

FString Describe(const UPrimitiveComponent* Component, const TMap<const AActor*, FString>& Entities)
{
    if (!Component) return FString();
    const auto* Actor = Component->GetOwner();
    FString Description = FString::Printf(TEXT("%s/%s"), *GetNameSafe(Actor), *Component->GetName());
    if (const auto* Entity = Entities.Find(Actor)) Description += TEXT(" ") + *Entity;
    if (const auto* Area = Actor ? Actor->FindComponentByClass<UWowWmoAreaComponent>() : nullptr)
        Description += TEXT(" ") + Area->Path;
    if (const auto* Mesh = Cast<UStaticMeshComponent>(Component))
        Description += TEXT(" asset=") + GetNameSafe(Mesh->GetStaticMesh());
    if (const auto* Mesh = Cast<USkeletalMeshComponent>(Component))
        Description += TEXT(" asset=") + GetNameSafe(Mesh->GetSkeletalMeshAsset());
    return Description;
}

FName Category(const UMeshComponent& Component, const AActor& Actor, const APawn* Player,
    const TMap<const AActor*, FString>& Entities)
{
    const FString Name = Component.GetName();
    if (&Actor == Player) return TEXT("player");
    if (Entities.Contains(&Actor)) return TEXT("networkActors");
    if (Name == TEXT("WdlMesh") || Name == TEXT("Lod1Mesh")) return TEXT("lowDetailTerrain");
    if (Actor.IsA<AWowTerrainTile>())
        return Component.IsA<UInstancedStaticMeshComponent>() ? TEXT("placedDoodads") : TEXT("adtTerrain");
    if (Actor.FindComponentByClass<UWowWmoAreaComponent>())
        return Name.StartsWith(TEXT("WmoGroup_")) ? TEXT("wmoGroups") : TEXT("wmoPropsAndLiquid");
    return TEXT("other");
}

void SetHit(FJsonObject& Report, const FString& Key, const FHitResult& Hit, const TMap<const AActor*, FString>& Entities)
{
    auto Data = MakeShared<FJsonObject>();
    Data->SetBoolField(TEXT("blocked"), Hit.bBlockingHit != 0);
    if (Hit.bBlockingHit)
    {
        Data->SetNumberField(TEXT("distanceCm"), Hit.Distance);
        Data->SetBoolField(TEXT("startsInside"), Hit.bStartPenetrating != 0);
        Data->SetStringField(TEXT("component"), Describe(Hit.GetComponent(), Entities));
        Data->SetStringField(TEXT("impactWoW"), FWowCoordinate::UEToWow(Hit.ImpactPoint).ToString());
    }
    Report.SetObjectField(Key, Data);
}

void AddWmoPropEvidence(FJsonObject& Report, const UPrimitiveComponent& Component, const TOptional<FVector>& Surface)
{
    const auto* Mesh = Cast<UStaticMeshComponent>(&Component);
    if (!Mesh || !Mesh->GetStaticMesh()) return;
    for (const FName Tag : Component.ComponentTags)
    {
        const FString Name = Tag.ToString();
        if (Name.StartsWith(TEXT("WowM2Source:")))
            Report.SetStringField(TEXT("modelPath"), Name.RightChop(12));
    }

    TArray<TSharedPtr<FJsonValue>> Materials;
    for (int32 Slot = 0; Slot < Mesh->GetNumMaterials(); ++Slot)
    {
        const auto* Material = Mesh->GetMaterial(Slot);
        if (!Material) continue;
        const auto Row = MakeShared<FJsonObject>();
        Row->SetNumberField(TEXT("slot"), Slot);
        Row->SetStringField(TEXT("materialInstance"), Material->GetPathName());
        Row->SetStringField(TEXT("baseMaterial"), GetPathNameSafe(Material->GetMaterial()));
        Row->SetNumberField(TEXT("blendMode"), Material->GetBlendMode());
        UTexture* Texture = nullptr;
        if (Material->GetTextureParameterValue(FMaterialParameterInfo(TEXT("Layer0Texture")), Texture) && Texture)
            Row->SetStringField(TEXT("layer0Texture"), Texture->GetPathName());
        Materials.Add(MakeShared<FJsonValueObject>(Row));
    }
    if (Mesh->GetNumMaterials() == 1 && Materials.Num() == 1)
        Report.SetNumberField(TEXT("singleMaterialSlot"), 0);
    Report.SetArrayField(TEXT("materialSlots"), Materials);

    const auto* Instances = Cast<UInstancedStaticMeshComponent>(Mesh);
    if (!Surface || !Instances || Instances->NumCustomDataFloats <= 0) return;
    const FBox ModelBounds = Mesh->GetStaticMesh()->GetBoundingBox().ExpandBy(5.);
    TArray<TSharedPtr<FJsonValue>> Nearby;
    for (int32 Index = 0; Index < Instances->GetInstanceCount(); ++Index)
    {
        FTransform Transform;
        if (!Instances->GetInstanceTransform(Index, Transform, true)
            || !ModelBounds.IsInsideOrOn(Transform.InverseTransformPosition(*Surface))) continue;
        const auto Row = MakeShared<FJsonObject>();
        Row->SetNumberField(TEXT("instance"), Index);
        Row->SetStringField(TEXT("originWow"), FWowCoordinate::UEToWow(Transform.GetLocation()).ToString());
        TArray<TSharedPtr<FJsonValue>> Custom;
        const int32 Begin = Index * Instances->NumCustomDataFloats;
        const int32 End = Begin + Instances->NumCustomDataFloats;
        for (int32 Offset = Begin; Offset < End && Instances->PerInstanceSMCustomData.IsValidIndex(Offset); ++Offset)
            Custom.Add(MakeShared<FJsonValueNumber>(Instances->PerInstanceSMCustomData[Offset]));
        Row->SetArrayField(TEXT("customData"), Custom);
        Nearby.Add(MakeShared<FJsonValueObject>(Row));
    }
    Report.SetArrayField(TEXT("instancesWhoseBoundsContainPixel"), Nearby);
}
}

TSharedPtr<FJsonObject> FWowViewDepthSnapshot::Capture(AWowGameplayController& Controller, const FVector2D& Pointer,
    const TMap<const AActor*, FString>& Entities, bool bCompareLighting, bool bApplyCameraOcclusion)
{
    const float ProbeDepth = bCompareLighting ? 15000.f : NearbyDepth;
    auto* World = Controller.GetWorld();
    const auto* Manager = Controller.PlayerCameraManager.Get();
    int32 Width = 0, Height = 0;
    Controller.GetViewportSize(Width, Height);
    if (!World || !Manager || Width <= 0 || Height <= 0) return nullptr;
    auto* Viewport = World->GetGameViewport();
    const auto* LocalPlayer = Controller.GetLocalPlayer();
    FSceneViewProjectionData Projection;
    if (!LocalPlayer || !Viewport || !Viewport->Viewport || !LocalPlayer->GetProjectionData(Viewport->Viewport, Projection)) return nullptr;
    const FIntRect ViewRect = Projection.GetConstrainedViewRect();
    if (ViewRect.Width() <= 0 || ViewRect.Height() <= 0) return nullptr;
    const auto& View = Manager->GetCameraCacheView();
    auto Report = MakeShared<FJsonObject>();
    Report->SetStringField(TEXT("cameraWoW"), FWowCoordinate::UEToWow(View.Location).ToString());
    Report->SetStringField(TEXT("cameraRotation"), View.Rotation.ToString());
    Report->SetStringField(TEXT("viewTarget"), GetNameSafe(Controller.GetViewTarget()));
    Report->SetNumberField(TEXT("fov"), View.FOV);
    Report->SetNumberField(TEXT("nearClipCm"), View.GetFinalPerspectiveNearClipPlane());
    Report->SetNumberField(TEXT("probeDepthCm"), ProbeDepth);
    Report->SetStringField(TEXT("pointer"), Pointer.ToString());
    Report->SetStringField(TEXT("viewport"), FIntPoint(Width, Height).ToString());
    const auto* Pawn = Cast<AWowPlayerCharacter>(Controller.GetPawn());
    if (Pawn && Pawn->CameraBoom && Pawn->FollowCamera)
    {
        const auto& Arm = *Pawn->CameraBoom;
        const FVector Pivot = Arm.GetComponentLocation() + Arm.TargetOffset;
        const FVector Desired = Arm.GetUnfixedCameraPosition();
        const FVector Feet = Pawn->GetActorLocation() - FVector(0., 0., Pawn->GetCapsuleComponent()->GetScaledCapsuleHalfHeight());
        Report->SetStringField(TEXT("playerFeetWoW"), FWowCoordinate::UEToWow(Feet).ToString());
        Report->SetStringField(TEXT("springPivotWoW"), FWowCoordinate::UEToWow(Pivot).ToString());
        Report->SetStringField(TEXT("springDesiredWoW"), FWowCoordinate::UEToWow(Desired).ToString());
        Report->SetStringField(TEXT("followCameraWoW"), FWowCoordinate::UEToWow(Pawn->FollowCamera->GetComponentLocation()).ToString());
        Report->SetBoolField(TEXT("springCollisionApplied"), Arm.IsCollisionFixApplied());
        Report->SetNumberField(TEXT("springWantedCm"), Arm.TargetArmLength);
        Report->SetNumberField(TEXT("springActualCm"), FVector::Dist(Pivot, View.Location));
        Report->SetBoolField(TEXT("playerMeshOwnerNoSee"), Pawn->GetMesh()->bOwnerNoSee != 0);
        FHitResult Hit;
        FCollisionQueryParams Query(SCENE_QUERY_STAT(ViewDepthSpring), false, Pawn);
        World->SweepSingleByChannel(Hit, Pivot, Desired, FQuat::Identity, Arm.ProbeChannel,
            FCollisionShape::MakeSphere(Arm.ProbeSize), Query);
        SetHit(*Report, TEXT("rawSpringSweep"), Hit, Entities);
    }

    FVector RayStart, RayDirection;
    if (Controller.DeprojectScreenPositionToWorld(Pointer.X, Pointer.Y, RayStart, RayDirection))
    {
        Report->SetStringField(TEXT("pointerRayOriginWoW"), FWowCoordinate::UEToWow(RayStart).ToString());
        Report->SetStringField(TEXT("pointerRayDirectionUE"), RayDirection.ToString());
        for (const ECollisionChannel Channel : { ECC_Camera, ECC_Visibility })
        {
            FHitResult Hit;
            FCollisionQueryParams Query(SCENE_QUERY_STAT(ViewDepthRay), false, Controller.GetPawn());
            World->LineTraceSingleByChannel(Hit, RayStart, RayStart + RayDirection * ProbeDepth, Channel, Query);
            SetHit(*Report, Channel == ECC_Camera ? TEXT("cameraRay") : TEXT("selectionRay"), Hit, Entities);
        }
    }

    TMap<FName, TArray<UPrimitiveComponent*>> Groups;
    TArray<UPrimitiveComponent*> CameraHiddenMeshes;
    const auto* CameraHiddenActor = Controller.GetCameraOccludingPlayer();
    const auto* CameraHiddenSelection = Controller.CameraOccludingSelection.Get();
    if (CameraHiddenActor && CameraHiddenSelection)
    {
        const FVector Extent = CameraHiddenSelection->GetUnscaledBoxExtent();
        Report->SetBoolField(TEXT("cameraEyeInsideSelection"), FBox(-Extent, Extent).IsInside(
            CameraHiddenSelection->GetComponentTransform().InverseTransformPosition(Projection.ViewOrigin)));
    }
    TArray<TSharedPtr<FJsonValue>> FogRows;
    for (TActorIterator<AActor> It(World); It; ++It)
    {
        if (It->IsHidden()) continue;
        if (const auto* Fog = It->FindComponentByClass<UExponentialHeightFogComponent>(); Fog && Fog->IsVisible())
        {
            const auto Row = MakeShared<FJsonObject>();
            Row->SetStringField(TEXT("actor"), It->GetName());
            Row->SetNumberField(TEXT("density"), Fog->FogDensity);
            Row->SetNumberField(TEXT("opacity"), Fog->FogMaxOpacity);
            Row->SetNumberField(TEXT("startCm"), Fog->StartDistance);
            Row->SetNumberField(TEXT("cutoffCm"), Fog->FogCutoffDistance);
            FogRows.Add(MakeShared<FJsonValueObject>(Row));
        }
        TInlineComponentArray<UMeshComponent*> Components;
        It->GetComponents(Components);
        for (auto* Component : Components)
        {
            if (!Component->IsRegistered() || !Component->IsVisible() || Component->bHiddenInGame) continue;
            if (*It == CameraHiddenActor && Controller.IsCameraOccludingPlayerMesh(*Component))
            {
                CameraHiddenMeshes.Add(Component);
                if (bApplyCameraOcclusion) continue;
            }
            if (Component->Bounds.GetBox().ComputeSquaredDistanceToPoint(View.Location) > FMath::Square(ProbeDepth)) continue;
            Groups.FindOrAdd(Category(*Component, **It, Controller.GetPawn(), Entities)).Add(Component);
        }
    }
    Report->SetArrayField(TEXT("fog"), FogRows);
    Report->SetBoolField(TEXT("cameraOccluderApplied"), bApplyCameraOcclusion && !CameraHiddenMeshes.IsEmpty());
    TArray<TSharedPtr<FJsonValue>> CameraHiddenParts;
    for (const auto* Component : CameraHiddenMeshes)
        CameraHiddenParts.Add(MakeShared<FJsonValueString>(Describe(Component, Entities)));
    Report->SetArrayField(TEXT("cameraHiddenParts"), CameraHiddenParts);

    const int32 TargetWidth = FMath::Min(ViewRect.Width(), 640);
    const int32 TargetHeight = FMath::Max(1, FMath::RoundToInt(ViewRect.Height() * (double(TargetWidth) / ViewRect.Width())));
    const FIntPoint Sample(
        FMath::Clamp(FMath::FloorToInt((Pointer.X - ViewRect.Min.X) * TargetWidth / ViewRect.Width()), 0, TargetWidth - 1),
        FMath::Clamp(FMath::FloorToInt((Pointer.Y - ViewRect.Min.Y) * TargetHeight / ViewRect.Height()), 0, TargetHeight - 1));
    AActor* ViewOwner = Controller.GetViewTarget();
    auto* Capture = NewObject<USceneCaptureComponent2D>(ViewOwner ? ViewOwner : &Controller);
    auto* Target = NewObject<UTextureRenderTarget2D>(Capture);
    Target->InitCustomFormat(TargetWidth, TargetHeight, PF_A32B32G32R32F, true);
    Target->UpdateResourceImmediate(true);
    Capture->TextureTarget = Target;
    Capture->CaptureSource = SCS_SceneDepth;
    Capture->FOVAngle = View.FOV;
    Capture->bCaptureEveryFrame = false;
    Capture->bCaptureOnMovement = false;
    if (bApplyCameraOcclusion)
        for (auto* Component : CameraHiddenMeshes) Capture->HideComponent(Component);
    Capture->bUseCustomProjectionMatrix = true;
    Capture->CustomProjectionMatrix = Projection.ProjectionMatrix;
    Capture->bOverride_CustomNearClippingPlane = true;
    Capture->CustomNearClippingPlane = View.GetFinalPerspectiveNearClipPlane();
    Capture->SetWorldLocationAndRotation(Projection.ViewOrigin, View.Rotation);
    Capture->RegisterComponent();
    const auto ReadPixel = [&]() -> TOptional<FLinearColor>
    {
        auto* Resource = Target->GameThread_GetRenderTargetResource();
        if (!Resource) return {};
        Capture->CaptureScene();
        TArray<FLinearColor> Pixels;
        if (!Resource->ReadLinearColorPixels(Pixels, FReadSurfaceDataFlags(RCM_MinMax),
            FIntRect(Sample.X, Sample.Y, Sample.X + 1, Sample.Y + 1)) || Pixels.IsEmpty()) return {};
        return Pixels[0];
    };
    const auto ReadDepth = [&]()
    {
        const auto Pixel = ReadPixel();
        return Pixel && FMath::IsFinite(Pixel->R) && Pixel->R > 0.f && Pixel->R <= ProbeDepth ? Pixel->R : -1.f;
    };

    Capture->PrimitiveRenderMode = ESceneCapturePrimitiveRenderMode::PRM_RenderScenePrimitives;
    const float AllDepth = ReadDepth();
    Report->SetNumberField(TEXT("sceneDepthCm"), AllDepth);
    TOptional<FVector> SurfacePoint;
    if (bCompareLighting && AllDepth > 0.f)
    {
        FVector Start, Direction;
        const double X = ViewRect.Min.X + (Sample.X + .5) * ViewRect.Width() / TargetWidth;
        const double Y = ViewRect.Min.Y + (Sample.Y + .5) * ViewRect.Height() / TargetHeight;
        if (Controller.DeprojectScreenPositionToWorld(X, Y, Start, Direction))
        {
            const FVector Forward = View.Rotation.Vector();
            const double DirectionDepth = FVector::DotProduct(Forward, Direction);
            if (DirectionDepth > UE_KINDA_SMALL_NUMBER)
            {
                const double StartDepth = FVector::DotProduct(Forward, Start - Projection.ViewOrigin);
                SurfacePoint = Start + Direction * ((AllDepth - StartDepth) / DirectionDepth);
                Report->SetStringField(TEXT("surfacePointWow"), FWowCoordinate::UEToWow(*SurfacePoint).ToString());
            }
        }
    }
    Capture->PrimitiveRenderMode = ESceneCapturePrimitiveRenderMode::PRM_UseShowOnlyList;
    const auto Layers = MakeShared<FJsonObject>();
    for (const auto& Pair : Groups)
    {
        Capture->ShowOnlyComponents.Reset();
        for (auto* Component : Pair.Value) Capture->ShowOnlyComponent(Component);
        const float LayerDepth = ReadDepth();
        const auto Layer = MakeShared<FJsonObject>();
        Layer->SetNumberField(TEXT("depthCm"), LayerDepth);
        Layer->SetNumberField(TEXT("componentCount"), Pair.Value.Num());
        // Narrow down the visible depth contributor without changing the player view.
        if (AllDepth > 0.f && FMath::IsNearlyEqual(AllDepth, LayerDepth, 3.f))
        {
            int32 End = Pair.Value.Num();
            int32 First = 0;
            while (End - First > 1)
            {
                const int32 Middle = First + (End - First) / 2;
                Capture->ShowOnlyComponents.Reset();
                for (int32 Index = First; Index < Middle; ++Index) Capture->ShowOnlyComponent(Pair.Value[Index]);
                if (FMath::IsNearlyEqual(ReadDepth(), LayerDepth, 3.f)) End = Middle;
                else First = Middle;
            }
            auto* Component = Pair.Value[First];
            Capture->ShowOnlyComponents.Reset();
            Capture->ShowOnlyComponent(Component);
            if (FMath::IsNearlyEqual(ReadDepth(), LayerDepth, 3.f))
            {
                Layer->SetStringField(TEXT("visibleComponent"), Describe(Component, Entities));
                if (bCompareLighting) AddWmoPropEvidence(*Layer, *Component, SurfacePoint);
            }
        }
        Layers->SetObjectField(Pair.Key.ToString(), Layer);
    }
    if (bCompareLighting)
    {
        Capture->PrimitiveRenderMode = ESceneCapturePrimitiveRenderMode::PRM_RenderScenePrimitives;
        Capture->ShowOnlyComponents.Reset();
        const FEngineShowFlags DefaultFlags = Capture->ShowFlags;
        const auto Color = MakeShared<FJsonObject>();
        const auto ReadColor = [&](const TCHAR* Label, ESceneCaptureSource Source)
        {
            Capture->CaptureSource = Source;
            const auto Pixel = ReadPixel();
            if (!Pixel || !FMath::IsFinite(Pixel->R) || !FMath::IsFinite(Pixel->G) || !FMath::IsFinite(Pixel->B)) return;
            const auto Row = MakeShared<FJsonObject>();
            Row->SetNumberField(TEXT("red"), Pixel->R);
            Row->SetNumberField(TEXT("green"), Pixel->G);
            Row->SetNumberField(TEXT("blue"), Pixel->B);
            Row->SetNumberField(TEXT("luminance"), Pixel->GetLuminance());
            Color->SetObjectField(Label, Row);
        };
        ReadColor(TEXT("baseline"), SCS_FinalColorLDR);
        Capture->ShowFlags.SetFog(false);
        Capture->ShowFlags.SetVolumetricFog(false);
        ReadColor(TEXT("withoutFog"), SCS_FinalColorLDR);
        Capture->ShowFlags = DefaultFlags;
        Capture->ShowFlags.SetDynamicShadows(false);
        ReadColor(TEXT("withoutDynamicShadows"), SCS_FinalColorLDR);
        Capture->ShowFlags = DefaultFlags;
        ReadColor(TEXT("baseColor"), SCS_BaseColor);
        Report->SetObjectField(TEXT("diagnosticColor"), Color);
    }
    Capture->DestroyComponent();
    Report->SetObjectField(TEXT("layerDepths"), Layers);
    return Report;
}
