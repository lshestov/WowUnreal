#include "WowPlayerCharacter.h"
#include "Camera/CameraComponent.h"
#include "CollisionQueryParams.h"
#include "Components/SkeletalMeshComponent.h"
#include "Coord/WowCoordinate.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"
#include "Kismet/GameplayStatics.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "UObject/StrongObjectPtr.h"
#include "WowCameraBoomComponent.h"
#include "WowM2SectionData.h"
#include "WowPlayerMovementComponent.h"
#include "WowRuntimeMeshMaterials.h"
#include "WowWorldManager.h"

namespace
{
constexpr float NearClipYards = 0.2f;
constexpr float FadeStartYards = 1.8315002f;
constexpr float FadeEndYards = 0.0027777778f;
const FName CameraFadeOpacityParameter(TEXT("WowCameraFadeOpacity"));

bool IsDepthWritingBlendMode(EBlendMode Blend)
{
    return Blend == BLEND_Opaque || Blend == BLEND_Masked;
}

UMaterial* GetCameraFadeMaterial()
{
    static const TStrongObjectPtr<UMaterial> Material(LoadObject<UMaterial>(nullptr,
        TEXT("/Game/Materials/M_WowCharacterCameraFade.M_WowCharacterCameraFade")));
    ensureMsgf(Material.IsValid(), TEXT("Generate and cook M_WowCharacterCameraFade with CreateCharacterLightingMaterial.py"));
    return Material.Get();
}

bool IsPlayerDisplayMesh(const UMeshComponent& Component, const USkeletalMeshComponent* Body)
{
    return &Component == Body || (Component.IsAttachedTo(Body) &&
        (Component.IsA<USkeletalMeshComponent>() || Component.ComponentHasTag(TEXT("WowEquipment"))));
}

bool ShowCameraBackfaces(const UMeshComponent& Mesh, int32 Slot, bool bDefault)
{
    // The shared fade material is two-sided even for one-sided skin.
    // Read the original pass so that only authored two-sided sections (e.g. capes) keep both faces.
    const auto* Component = Cast<USkeletalMeshComponent>(&Mesh);
    auto* Asset = Component ? Component->GetSkeletalMeshAsset() : nullptr;
    const auto* Sections = Asset ? Cast<UWowM2SectionData>(
        Asset->GetAssetUserDataOfClass(UWowM2SectionData::StaticClass())) : nullptr;
    if (Sections && Sections->RenderFlags.IsValidIndex(Slot))
        return (Sections->RenderFlags[Slot] & 4) != 0;
    return bDefault;
}

UMaterialInstanceDynamic* CreateCameraFadeMaterial(UMeshComponent& Mesh, int32 Slot, UMaterialInterface& Source,
    float& OriginalOpacity)
{
    const FMaterialParameterInfo Opacity(FWowRuntimeMeshMaterials::DisplayOpacityParameter);
    UMaterialInterface* Parent = &Source;
    if (auto* Dynamic = Cast<UMaterialInstanceDynamic>(&Source)) Parent = Dynamic->Parent;
    const EBlendMode Blend = Source.GetBlendMode();
    const bool bDepthWriting = IsDepthWritingBlendMode(Blend);
    const bool bReplace = bDepthWriting ||
        !Source.GetScalarParameterValue(Opacity, OriginalOpacity);
    UTexture* BaseTexture = nullptr;
    if (bReplace)
    {
        if (!Source.GetTextureParameterValue(FMaterialParameterInfo(TEXT("BaseTexture")), BaseTexture))
            return nullptr;
        Parent = bDepthWriting ? GetCameraFadeMaterial() : FWowRuntimeMeshMaterials::GetCreatureAlphaMaterial();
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
        Result->SetScalarParameterValue(TEXT("ShowBackfaces"), ShowCameraBackfaces(Mesh, Slot, Source.IsTwoSided()) ? 1.f : 0.f);
    }
    return Result;
}
}

FVector UWowCameraBoomComponent::BlendLocations(const FVector& Desired, const FVector& HitLocation, bool bHit, float DeltaTime)
{
    const auto* Player = Cast<AWowPlayerCharacter>(GetOwner());
    FVector Position = bHit ? HitLocation : Desired;
    if (!Player) return Position;

    const auto* Movement = CastChecked<UWowPlayerMovementComponent>(Player->GetCharacterMovement());
    const auto* RiddenVehicle = Vehicle.Get();
    const bool bCanCollideWithLiquid = !RiddenVehicle && TargetArmLength > UE_SMALL_NUMBER;
    if (!bHit && !bCanCollideWithLiquid) return Position;

    FCollisionQueryParams Query(SCENE_QUERY_STAT(SpringArm), false, Player);
    const bool bHasEnclosure = Movement->AddCameraEnclosureExclusions(Query);
    const FVector Pivot = GetComponentLocation() + TargetOffset;
    if (bHit && (bHasEnclosure || RiddenVehicle))
    {
        if (RiddenVehicle) Query.AddIgnoredActor(RiddenVehicle);
        // Repeat the sweep past permitted escape shells and the current vehicle.
        FHitResult Hit;
        GetWorld()->SweepSingleByChannel(Hit, Pivot, Desired, FQuat::Identity, ProbeChannel,
            FCollisionShape::MakeSphere(ProbeSize), Query);
        Position = Hit.bBlockingHit ? Hit.Location : Desired;
    }

    if (bCanCollideWithLiquid)
        return LimitArmAgainstLiquid(Pivot, Position, Query);
    return Position;
}

FVector UWowCameraBoomComponent::LimitArmAgainstLiquid(const FVector& Pivot, const FVector& Position,
    const FCollisionQueryParams& Query)
{
    const double Distance = FVector::Distance(Pivot, Position);
    if (Distance <= UE_SMALL_NUMBER) return Position;
    if (!LiquidWorld.IsValid())
        LiquidWorld = Cast<AWowWorldManager>(UGameplayStatics::GetActorOfClass(this, AWowWorldManager::StaticClass()));
    const auto* Manager = LiquidWorld.Get();
    if (!Manager) return Position;

    const auto SignedSeparation = [&](const FVector& Point) -> TOptional<double>
    {
        if (const auto SurfaceZ = Manager->GetLiquidSurfaceZ(Point)) return Point.Z - *SurfaceZ;
        return {};
    };

    const auto SeparationAt = [&](double Alpha)
    {
        return SignedSeparation(FMath::Lerp(Pivot, Position, Alpha));
    };
    const auto RefineWetBoundary = [&](double& Wet, double Dry, TOptional<double>& WetSeparation)
    {
        for (int32 Iteration = 0; Iteration < 8; ++Iteration)
        {
            const double Mid = (Wet + Dry) * 0.5;
            if (const auto Sample = SeparationAt(Mid))
            {
                Wet = Mid;
                WetSeparation = Sample;
            }
            else Dry = Mid;
        }
    };

    auto Previous = SignedSeparation(Pivot);
    const auto Endpoint = SignedSeparation(Position);
    // A dry pivot and dry endpoint need no clearance probes down the arm.
    if (!Previous && !Endpoint) return Position;

    const double Yard = FWowCoordinate::SCALE;
    const int32 Steps = FMath::Max(1, FMath::CeilToInt(Distance / Yard));
    FVector Camera = Position;
    auto Separation = Endpoint;
    for (int32 Step = 1; Step <= Steps; ++Step)
    {
        const double Alpha = static_cast<double>(Step) / Steps;
        const auto Sample = Step == Steps ? Endpoint : SeparationAt(Alpha);
        double Near = static_cast<double>(Step - 1) / Steps;
        double Far = Alpha;
        auto Before = Previous;
        auto After = Sample;
        Previous = Sample;

        // Find the edge of the wet part first. The ray can hit the surface before it leaves the mask.
        if (Before && !After)
        {
            After = Before;
            Far = Near;
            RefineWetBoundary(Far, Alpha, After);
        }
        else if (!Before && After)
        {
            Before = After;
            const double Dry = Near;
            Near = Far;
            RefineWetBoundary(Near, Dry, Before);
        }
        if (!Before || !After || (*Before > 0.0) == (*After > 0.0)) continue;

        // Refine the height crossing within the wet part of the interval.
        for (int32 Iteration = 0; Iteration < 8; ++Iteration)
        {
            const double Mid = (Near + Far) * 0.5;
            const auto MidSeparation = SeparationAt(Mid);
            if (!MidSeparation) break;
            if ((*Before > 0.0) == (*MidSeparation > 0.0))
            {
                Near = Mid;
                Before = MidSeparation;
            }
            else Far = Mid;
        }
        if (FMath::Abs(*Before) > 1.0) continue;

        // Wrath backs off along the arm by 1/9 yard after a liquid hit.
        Camera = FMath::Lerp(Pivot, Position, FMath::Max(0.0, Near - Yard / (9.0 * Distance)));
        Separation = SignedSeparation(Camera);
        break;
    }

    constexpr double ClearanceYards = 2.0 / 9.0;
    const double Clearance = ClearanceYards * Yard;
    if (!Separation || FMath::Abs(*Separation) >= Clearance) return Camera;
    FVector Bumped = Camera;
    Bumped.Z += (*Separation > 0.0 ? Clearance : -Clearance) - *Separation;
    return GetWorld()->SweepTestByChannel(Pivot, Bumped, FQuat::Identity, ProbeChannel,
        FCollisionShape::MakeSphere(ProbeSize), Query) ? Camera : Bumped;
}

#if WITH_DEV_AUTOMATION_TESTS
#include "GameFramework/PlayerState.h"
#include "Components/BoxComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/StaticMesh.h"
#include "GameFramework/PlayerController.h"
#include "Misc/AutomationTest.h"
#include "Formats/M2Types.h"
#include "WowSkeletalMeshBuilder.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowCameraFadePasses, "WowUnreal.Player.CameraFadePasses",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowCameraFadePasses::RunTest(const FString&)
{
    FM2Data Data;
    Data.Bones.SetNum(1);
    Data.Vertices.SetNum(3);
    Data.Vertices[1].Position = FVector(1, 0, 0);
    Data.Vertices[2].Position = FVector(0, 0, 1);
    for (auto& V : Data.Vertices) { V.BoneWeights[0] = 255; V.Normal = FVector(0, 1, 0); }
    Data.Indices = {0, 1, 2};
    Data.BoundingBox = FBox(FVector::ZeroVector, FVector(1, 1, 1));
    // The first cape is filtered out. Skin and the visible cape keep distinct flags.
    for (uint16 Geoset : {1502, 0, 1503})
    {
        auto& Section = Data.Submeshes.Emplace_GetRef();
        Section.Id = Geoset;
        Section.NumVertices = Section.NumTriangles = 3;
        auto& Pass = Data.RenderPasses.Emplace_GetRef();
        Pass.SubmeshIndex = Data.Submeshes.Num() - 1;
        Pass.Flags = Geoset ? 4 : 0;
    }
    TMap<uint16, uint16> Visible;
    Visible.Add(15, 3);
    auto* Skeleton = FWowSkeletalMeshBuilder::CreateSkeleton(Data, TEXT("FadePasses"));
    auto* Asset = FWowSkeletalMeshBuilder::CreateSkeletalMesh(Data, Skeleton, TEXT("FadePasses"),
        nullptr, nullptr, nullptr, &Visible, true);
    if (!TestNotNull(TEXT("Generated character mesh"), Asset)) return false;
    auto* Mesh = NewObject<USkeletalMeshComponent>();
    Mesh->SetSkeletalMesh(Asset);
    TestFalse(TEXT("Skin does not show the opposite side"), ShowCameraBackfaces(*Mesh, 0, true));
    TestTrue(TEXT("A two-sided cape keeps its inside face"), ShowCameraBackfaces(*Mesh, 1, false));
    TestTrue(TEXT("Unmapped slots retain material sidedness"), ShowCameraBackfaces(*Mesh, 2, true));

    auto* Character = LoadObject<UMaterial>(nullptr, TEXT("/Game/Materials/M_WowCharacter.M_WowCharacter"));
    if (!TestNotNull(TEXT("Cookable character material"), Character)) return false;
    auto* Source = UMaterialInstanceDynamic::Create(Character, Mesh);
    const FMaterialParameterInfo TextureParameter(TEXT("BaseTexture"));
    UTexture* Texture = nullptr;
    TestTrue(TEXT("Character supplies a texture"), Source->GetTextureParameterValue(TextureParameter, Texture));
    for (int32 Slot = 0; Slot < 2; ++Slot)
    {
        float OriginalOpacity = 1.f;
        auto* Faded = CreateCameraFadeMaterial(*Mesh, Slot, *Source, OriginalOpacity);
        if (!TestNotNull(TEXT("Faded character section"), Faded)) return false;
        TestEqual(TEXT("Faded skin and cape blend with the world"), Faded->GetBlendMode(), BLEND_Translucent);
        TestTrue(TEXT("Faded skin and cape write the silhouette to custom depth"), Faded->GetMaterial()->AllowTranslucentCustomDepthWrites);
        TestTrue(TEXT("The material can render either face"), Faded->IsTwoSided());
        UTexture* FadedTexture = nullptr;
        TestTrue(TEXT("Fade retains the character texture"),
            Faded->GetTextureParameterValue(TextureParameter, FadedTexture) && FadedTexture == Texture);
        float Parameter = -1.f;
        TestTrue(TEXT("The original material cutoff still controls texture holes"),
            Faded->GetScalarParameterValue(FMaterialParameterInfo(TEXT("TextureAlphaCutoff")), Parameter) &&
            Parameter == Source->GetOpacityMaskClipValue());
        TestTrue(TEXT("The M2 flag still controls backfaces"),
            Faded->GetScalarParameterValue(FMaterialParameterInfo(TEXT("ShowBackfaces")), Parameter) &&
            Parameter == (Slot == 1 ? 1.f : 0.f));
        TestTrue(TEXT("Camera coverage has a separate parameter"),
            Faded->GetScalarParameterValue(FMaterialParameterInfo(CameraFadeOpacityParameter), Parameter));
        TestFalse(TEXT("Attaching equipment cannot read camera coverage as display opacity"),
            Faded->GetScalarParameterValue(FMaterialParameterInfo(FWowRuntimeMeshMaterials::DisplayOpacityParameter), Parameter));
    }

    auto* Alpha = FWowRuntimeMeshMaterials::GetCreatureAlphaMaterial();
    if (!TestNotNull(TEXT("Cookable translucent character material"), Alpha)) return false;
    auto* AlphaSource = UMaterialInstanceDynamic::Create(Alpha, Mesh);
    AlphaSource->SetScalarParameterValue(FWowRuntimeMeshMaterials::DisplayOpacityParameter, 0.4f);
    float OriginalOpacity = 1.f;
    auto* FadedAlpha = CreateCameraFadeMaterial(*Mesh, 1, *AlphaSource, OriginalOpacity);
    if (!TestNotNull(TEXT("Faded translucent section"), FadedAlpha)) return false;
    TestEqual(TEXT("The effect keeps its own blend mode"), FadedAlpha->GetBlendMode(), BLEND_Translucent);
    TestEqual(TEXT("The effect keeps its original opacity as a fade multiplier"), OriginalOpacity, 0.4f);
    TestFalse(TEXT("The effect does not enter the character depth pass"), FadedAlpha->GetMaterial()->AllowTranslucentCustomDepthWrites);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowCameraVehicleObstruction, "WowUnreal.Player.CameraVehicleObstruction",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowCameraVehicleObstruction::RunTest(const FString&)
{
    auto* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Test world"), World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    auto* Player = World->SpawnActor<AWowPlayerCharacter>();
    auto* Controller = World->SpawnActor<APlayerController>();
    Controller->Possess(Player);
    Controller->SetControlRotation(FRotator::ZeroRotator);
    constexpr float SelectedArmLength = 400.f;
    Player->CameraBoom->TargetArmLength = SelectedArmLength;
    const auto AddObstacle = [World](const FVector& Center)
    {
        auto* Actor = World->SpawnActor<AActor>();
        auto* Body = NewObject<UBoxComponent>(Actor);
        Actor->SetRootComponent(Body);
        Body->InitBoxExtent(FVector(15, 100, 100));
        Body->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
        Body->SetCollisionResponseToAllChannels(ECR_Ignore);
        Body->SetCollisionResponseToChannel(ECC_Camera, ECR_Block);
        Body->RegisterComponent();
        Actor->SetActorLocation(Center);
        return Actor;
    };
    auto* Vehicle = AddObstacle(FVector(-80, 0, 0));
    AddObstacle(FVector(-240, 0, 0));
    const auto ArmX = [Player]()
    {
        auto* Arm = Player->CameraBoom.Get();
        Arm->TickComponent(.016f, LEVELTICK_All, &Arm->PrimaryComponentTick);
        return Player->FollowCamera->GetComponentLocation().X;
    };
    TestTrue(TEXT("A vehicle can obstruct the camera when it is not ridden"), ArmX() > -100.0);
    Player->SetVehicleCamera(99999, 0, Vehicle);
    const double WallX = ArmX();
    TestTrue(TEXT("An unrelated wall still retracts the arm after boarding"), WallX < -150.0 && WallX > -240.0);
    TestEqual(TEXT("Collision does not change player-selected zoom"), Player->CameraBoom->TargetArmLength, SelectedArmLength);
    Player->SetVehicleCamera(0, -1, nullptr);
    TestTrue(TEXT("Dismount restores obstruction by the former vehicle"), ArmX() > -100.0);
    World->DestroyWorld(false);
    GEngine->DestroyWorldContext(World);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowMinimumCameraVisibility, "WowUnreal.Player.MinimumCameraVisibility",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowMinimumCameraVisibility::RunTest(const FString&)
{
    auto* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Test world"), World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    auto* Player = World->SpawnActor<AWowPlayerCharacter>();
    auto* Controller = World->SpawnActor<APlayerController>();
    Controller->SetAsLocalPlayerController();
    // This isolated world has no game mode to initialize the controller's player state.
    Controller->SetPlayerState(World->SpawnActor<APlayerState>());
    Controller->Possess(Player);
    Player->FollowCamera->Activate();
    TestTrue(TEXT("Pawn has a player controller"), Player->IsPlayerControlled());
    TestTrue(TEXT("Pawn is locally controlled"), Player->IsLocallyControlled());
    TestTrue(TEXT("Follow camera is active"), Player->FollowCamera->IsActive());
    auto* Equipment = NewObject<UStaticMeshComponent>(Player);
    Equipment->SetupAttachment(Player->GetMesh());
    Equipment->ComponentTags.Add(TEXT("WowEquipment"));
    Equipment->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    auto* EquipmentMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
    auto* EquipmentMaterial = LoadObject<UMaterial>(nullptr, TEXT("/Game/Materials/M_WowCharacter.M_WowCharacter"));
    Equipment->SetStaticMesh(EquipmentMesh);
    Equipment->SetMaterial(0, EquipmentMaterial);
    Player->AddInstanceComponent(Equipment);
    Equipment->RegisterComponent();
    auto* Arm = Player->CameraBoom.Get();
    Controller->SetControlRotation(FRotator(55, 0, 0));
    const auto SetCameraDistance = [Player, Arm](float Distance)
    {
        Arm->TargetArmLength = Distance;
        Arm->TickComponent(.016f, LEVELTICK_All, &Arm->PrimaryComponentTick);
        FMinimalViewInfo View;
        Player->CalcCamera(.016f, View);
    };
    SetCameraDistance(50.f);
    TestTrue(TEXT("Equipment enters the custom depth pass at half a yard"), Equipment->bRenderCustomDepth);
    float Opacity = -1.f;
    const auto* HalfYardMaterial = Equipment->GetMaterial(0);
    TestTrue(TEXT("Half a yard uses the Wrath fade value for uniform blending"),
        HalfYardMaterial && HalfYardMaterial->GetScalarParameterValue(FMaterialParameterInfo(CameraFadeOpacityParameter), Opacity) &&
        FMath::IsNearlyEqual(Opacity, 16.f / 255.f));
    SetCameraDistance(Player->MinCameraDistance);
    TestEqual(TEXT("Scroll zoom can reach first person"), Player->MinCameraDistance, 0.f);
    TestTrue(TEXT("The complete local model is hidden from the camera at minimum zoom"),
        Player->GetMesh()->bOwnerNoSee && Equipment->bOwnerNoSee);
    TestFalse(TEXT("First person clears the camera's custom depth writer"), Equipment->bRenderCustomDepth);
    TestTrue(TEXT("First person releases the fade material"), Equipment->GetMaterial(0) == EquipmentMaterial);
    SetCameraDistance(400.f);
    TestFalse(TEXT("Zooming out restores both body and equipment"), Player->GetMesh()->bOwnerNoSee || Equipment->bOwnerNoSee);
    SetCameraDistance(50.f);
    Equipment->DetachFromComponent(FDetachmentTransformRules::KeepWorldTransform);
    SetCameraDistance(50.f);
    TestTrue(TEXT("Detaching equipment restores its material and custom depth flag during the fade"),
        Equipment->GetMaterial(0) == EquipmentMaterial && !Equipment->bRenderCustomDepth);
    Equipment->AttachToComponent(Player->GetMesh(), FAttachmentTransformRules::KeepRelativeTransform);
    Equipment->SetRenderCustomDepth(true);
    SetCameraDistance(50.f);
    SetCameraDistance(400.f);
    TestTrue(TEXT("Ending the fade preserves an existing custom depth writer"), Equipment->bRenderCustomDepth);
    World->DestroyWorld(false);
    GEngine->DestroyWorldContext(World);
    return true;
}
#endif

void AWowPlayerCharacter::CalcCamera(float DeltaTime, FMinimalViewInfo& OutResult)
{
    Super::CalcCamera(DeltaTime, OutResult);
    uint8 Fade = 255;
    if (!ControlledUnitMovement.IsValid() && IsPlayerControlled() && IsLocallyControlled() &&
        CameraBoom && FollowCamera && FollowCamera->IsActive())
    {
        double ArmFraction = 1.0;
        if (CameraBoom->IsCollisionFixApplied())
        {
            const FVector Pivot = CameraBoom->GetComponentLocation() + CameraBoom->TargetOffset;
            const double Wanted = FVector::Distance(Pivot, CameraBoom->GetUnfixedCameraPosition());
            if (Wanted > UE_KINDA_SMALL_NUMBER)
                ArmFraction = FMath::Clamp(FVector::Distance(Pivot, OutResult.Location) / Wanted, 0.0, 1.0);
        }
        // The socket height does not add to the zoom distance used by Wrath.
        const double NearDistance = CameraBoom->TargetArmLength * ArmFraction / FWowCoordinate::SCALE - NearClipYards;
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
    CameraHiddenMeshes.RemoveAllSwap([this, Fade](const auto& Hidden)
    {
        auto* Component = Hidden.Get();
        if (!Component) return true;
        if (Fade == 0 && IsPlayerDisplayMesh(*Component, GetMesh())) return false;
        Component->SetOwnerNoSee(false);
        return true;
    }, EAllowShrinking::No);

    if (Fade == 255 || Fade == 0)
    {
        for (const auto& Entry : CameraFadeMaterials)
            if (auto* Component = Entry.Component.Get(); Component && Component->GetMaterial(Entry.Slot) == Entry.Faded.Get())
                Component->SetMaterial(Entry.Slot, Entry.OriginalOverride.Get());
        CameraFadeMaterials.Reset();
        for (const auto& Depth : CameraFadeDepthMeshes)
            if (auto* DepthMesh = Depth.Get()) DepthMesh->SetRenderCustomDepth(false);
        CameraFadeDepthMeshes.Reset();
        if (Fade == 255) return;
    }

    CameraFadeMaterials.RemoveAllSwap([this](const auto& Entry)
    {
        auto* Component = Entry.Component.Get();
        if (!Component || Component->GetMaterial(Entry.Slot) != Entry.Faded.Get()) return true;
        if (IsPlayerDisplayMesh(*Component, GetMesh())) return false;
        Component->SetMaterial(Entry.Slot, Entry.OriginalOverride.Get());
        return true;
    }, EAllowShrinking::No);
    CameraFadeDepthMeshes.RemoveAllSwap([this](const auto& Depth)
    {
        auto* Component = Depth.Get();
        if (!Component) return true;
        if (CameraFadeMaterials.ContainsByPredicate([Component](const auto& Entry)
        {
            return Entry.Component.Get() == Component && Entry.bUsesCameraOpacity;
        })) return false;
        Component->SetRenderCustomDepth(false);
        return true;
    }, EAllowShrinking::No);

    TInlineComponentArray<UMeshComponent*> Components(this);
    for (auto* Component : Components)
    {
        if (!IsPlayerDisplayMesh(*Component, GetMesh())) continue;

        if (Fade == 0)
        {
            // At first-person distance the complete render model disappears,
            // including equipment with materials that cannot be faded.
            if (!Component->bOwnerNoSee)
            {
                Component->SetOwnerNoSee(true);
                CameraHiddenMeshes.AddUnique(Component);
            }
            continue;
        }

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
                auto* Faded = CreateCameraFadeMaterial(*Component, Slot, *Source, OriginalOpacity);
                if (!Faded) continue;
                Entry = &CameraFadeMaterials.AddDefaulted_GetRef();
                Entry->Component = Component;
                Entry->Slot = Slot;
                Entry->Faded = Faded;
                Entry->OriginalOpacity = OriginalOpacity;
                Entry->bUsesCameraOpacity = IsDepthWritingBlendMode(Source->GetBlendMode());
                if (Component->OverrideMaterials.IsValidIndex(Slot))
                    Entry->OriginalOverride = Component->OverrideMaterials[Slot];
                Component->SetMaterial(Slot, Faded);
            }
            if (Entry->bUsesCameraOpacity && !Component->bRenderCustomDepth)
            {
                Component->SetRenderCustomDepth(true);
                CameraFadeDepthMeshes.AddUnique(Component);
            }
            if (Entry->Fade != Fade)
            {
                // Equipment uses display opacity when it attaches during the fade.
                const FName& Parameter = Entry->bUsesCameraOpacity ?
                    CameraFadeOpacityParameter : FWowRuntimeMeshMaterials::DisplayOpacityParameter;
                Entry->Faded->SetScalarParameterValue(Parameter, Entry->OriginalOpacity * (Fade / 255.f));
                Entry->Fade = Fade;
            }
        }
    }
}
