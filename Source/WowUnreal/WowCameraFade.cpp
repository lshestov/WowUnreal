#include "WowPlayerCharacter.h"
#include "Camera/CameraComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Coord/WowCoordinate.h"
#include "GameFramework/SpringArmComponent.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "WowRuntimeMeshMaterials.h"

namespace
{
constexpr float NearClipYards = 0.2f;
constexpr float FadeStartYards = 1.8315002f;
constexpr float FadeEndYards = 0.0027777778f;

UMaterialInstanceDynamic* CreateCameraFadeMaterial(UMeshComponent& Mesh, UMaterialInterface& Source,
    float& OriginalOpacity)
{
    const FMaterialParameterInfo Opacity(FWowRuntimeMeshMaterials::DisplayOpacityParameter);
    UMaterialInterface* Parent = &Source;
    if (auto* Dynamic = Cast<UMaterialInstanceDynamic>(&Source)) Parent = Dynamic->Parent;
    const EBlendMode Blend = Source.GetBlendMode();
    const bool bReplace = Blend == BLEND_Opaque || Blend == BLEND_Masked ||
        !Source.GetScalarParameterValue(Opacity, OriginalOpacity);
    UTexture* BaseTexture = nullptr;
    if (bReplace)
    {
        // The cooked character alpha material has the same inputs as the character/equipment material.
        if (!Source.GetTextureParameterValue(FMaterialParameterInfo(TEXT("BaseTexture")), BaseTexture))
            return nullptr;
        Parent = FWowRuntimeMeshMaterials::GetCreatureAlphaMaterial();
    }
    if (!Parent) return nullptr;
    auto* Result = UMaterialInstanceDynamic::Create(Parent, &Mesh);
    Result->CopyMaterialUniformParameters(&Source);
    if (bReplace)
    {
        if (BaseTexture) Result->SetTextureParameterValue(TEXT("BaseTexture"), BaseTexture);
        Result->SetScalarParameterValue(TEXT("TextureAlphaMode"), Blend == BLEND_Opaque ? 0.f :
            Blend == BLEND_Masked ? 1.f : 2.f);
        Result->SetScalarParameterValue(TEXT("TextureAlphaCutoff"), Source.GetOpacityMaskClipValue());
        Result->SetScalarParameterValue(TEXT("ShowBackfaces"), Source.IsTwoSided() ? 1.f : 0.f);
    }
    return Result;
}
}

void AWowPlayerCharacter::CalcCamera(float DeltaTime, FMinimalViewInfo& OutResult)
{
    Super::CalcCamera(DeltaTime, OutResult);
    uint8 Fade = 255;
    if (IsPlayerControlled() && IsLocallyControlled() && !CameraVehicleId && !IsPlayerFlying() &&
        CameraBoom && FollowCamera && FollowCamera->IsActive())
    {
        const FVector Origin = CameraBoom->GetComponentLocation() + CameraBoom->TargetOffset;
        const double NearDistance = FVector::Distance(Origin, OutResult.Location) / FWowCoordinate::SCALE - NearClipYards;
        const double T = FMath::Clamp((NearDistance - FadeEndYards) / (FadeStartYards - FadeEndYards), 0.0, 1.0);
        // Wrath's OrganicSmooth, evaluated after the camera has collided with the world.
        Fade = static_cast<uint8>(FMath::FloorToInt32(255.0 * (1.0 - FMath::Cos(UE_DOUBLE_PI * T)) * 0.5));
    }
    ApplyCameraFade(Fade);
}

void AWowPlayerCharacter::EndViewTarget(APlayerController* PlayerController)
{
    ApplyCameraFade(255);
    Super::EndViewTarget(PlayerController);
}

void AWowPlayerCharacter::ApplyCameraFade(uint8 Fade)
{
    if (Fade == 255)
    {
        for (const auto& Entry : CameraFadeMaterials)
            if (auto* Component = Entry.Component.Get(); Component && Component->GetMaterial(Entry.Slot) == Entry.Faded.Get())
                Component->SetMaterial(Entry.Slot, Entry.OriginalOverride.Get());
        CameraFadeMaterials.Reset();
        return;
    }

    CameraFadeMaterials.RemoveAllSwap([](const auto& Entry)
    {
        const auto* Component = Entry.Component.Get();
        return !Component || Component->GetMaterial(Entry.Slot) != Entry.Faded.Get();
    }, EAllowShrinking::No);

    TInlineComponentArray<UMeshComponent*> Components(this);
    for (auto* Component : Components)
    {
        // Additional character parts and equipment are attached to the main mesh.
        if (Component != GetMesh() && (Component->GetAttachParent() != GetMesh() ||
            (!Component->IsA<USkeletalMeshComponent>() && !Component->ComponentHasTag(TEXT("WowEquipment")))))
            continue;

        for (int32 Slot = 0; Slot < Component->GetNumMaterials(); ++Slot)
        {
            auto* Entry = CameraFadeMaterials.FindByPredicate([Component, Slot](const auto& Item)
            {
                return Item.Component.Get() == Component && Item.Slot == Slot;
            });
            if (!Entry)
            {
                auto* Source = Component->GetMaterial(Slot);
                if (!Source) continue;
                float OriginalOpacity = 1.f;
                auto* Faded = CreateCameraFadeMaterial(*Component, *Source, OriginalOpacity);
                if (!Faded) continue;
                Entry = &CameraFadeMaterials.AddDefaulted_GetRef();
                Entry->Component = Component;
                Entry->Slot = Slot;
                Entry->Faded = Faded;
                Entry->OriginalOpacity = OriginalOpacity;
                if (Component->OverrideMaterials.IsValidIndex(Slot))
                    Entry->OriginalOverride = Component->OverrideMaterials[Slot];
                Component->SetMaterial(Slot, Faded);
            }
            if (Entry->Fade != Fade)
            {
                Entry->Faded->SetScalarParameterValue(FWowRuntimeMeshMaterials::DisplayOpacityParameter,
                    Entry->OriginalOpacity * (Fade / 255.f));
                Entry->Fade = Fade;
            }
        }
    }
}
