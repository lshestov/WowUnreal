#include "WowPlayerCharacter.h"
#include "Camera/CameraComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "CollisionQueryParams.h"
#include "CollisionShape.h"
#include "Components/BoxComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Coord/WowCoordinate.h"
#include "Engine/OverlapResult.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"
#include "Kismet/GameplayStatics.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "UObject/StrongObjectPtr.h"
#include "WowCameraBoomComponent.h"
#include "WowCameraOptions.h"
#include "WowGameplayController.h"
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

bool IsPlayerDisplayMesh(const UMeshComponent& Component, const UMeshComponent* Body)
{
    return Body && (&Component == Body || (Component.IsAttachedTo(Body) &&
        (Component.IsA<USkeletalMeshComponent>() || Component.ComponentHasTag(TEXT("WowEquipment")))));
}

FVector CameraNearPlaneCenter(const FMinimalViewInfo& View, const FVector& Eye)
{
    if (View.ProjectionMode != ECameraProjectionMode::Perspective) return Eye;

    // A model can enclose the center of the rendered near plane even
    // when the eye is just outside its selection box.
    const double NearClip = FMath::Clamp<double>(View.GetFinalPerspectiveNearClipPlane(), 0.,
        NearClipYards * FWowCoordinate::SCALE);
    return Eye + View.Rotation.Vector() * NearClip;
}

bool ContainsCamera(const UBoxComponent& Box, const FVector& Eye, const FVector& NearPlaneCenter)
{
    const FTransform& Transform = Box.GetComponentTransform();
    const FVector Extent = Box.GetUnscaledBoxExtent();
    const FBox LocalBox(-Extent, Extent);
    return LocalBox.IsInside(Transform.InverseTransformPosition(Eye)) ||
        LocalBox.IsInside(Transform.InverseTransformPosition(NearPlaneCenter));
}

UMeshComponent* CameraOccludingBody(const UBoxComponent* Selection, const FVector& Eye, const FVector& NearPlaneCenter)
{
    if (!IsValid(Selection) || !Selection->IsRegistered() || Selection->GetCollisionEnabled() == ECollisionEnabled::NoCollision ||
        !Selection->ComponentHasTag(TEXT("WowRemotePlayerSelection")) || !ContainsCamera(*Selection, Eye, NearPlaneCenter))
        return nullptr;
    auto* Body = Cast<UMeshComponent>(Selection->GetAttachParent());
    const auto* Actor = Selection->GetOwner();
    if (!IsValid(Actor) || Actor->IsHidden() || !Actor->GetActorEnableCollision() || !Body ||
        !Body->IsRegistered() || !Body->IsVisible() || Body->bHiddenInGame) return nullptr;
    // Riders have a different render owner for their mount or vehicle.
    const auto* Parent = Body->GetAttachParent();
    return !Parent || Parent->GetOwner() == Actor ? Body : nullptr;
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
    const bool bCanCollideWithLiquid = TargetArmLength > UE_SMALL_NUMBER;
    if (!bHit && !bCanCollideWithLiquid) return Position;

    FCollisionQueryParams Query(SCENE_QUERY_STAT(SpringArm), false, Player);
    const bool bHasEnclosure = Movement->AddCameraEnclosureExclusions(Query);
    if (RiddenVehicle) Query.AddIgnoredActor(RiddenVehicle);
    const FVector Pivot = GetComponentLocation() + TargetOffset;
    if (bHit && (bHasEnclosure || RiddenVehicle))
    {
        // Repeat the sweep past permitted escape shells and the current vehicle.
        FHitResult Hit;
        GetWorld()->SweepSingleByChannel(Hit, Pivot, Desired, FQuat::Identity, ProbeChannel,
            FCollisionShape::MakeSphere(ProbeSize), Query);
        Position = Hit.bBlockingHit ? Hit.Location : Desired;
    }

    if (bCanCollideWithLiquid)
    {
        const auto* Options = GetWorld()->GetSubsystem<UWowCameraOptions>();
        return LimitArmAgainstLiquid(Pivot, Position, Query, !Options || Options->bWaterCollision);
    }
    return Position;
}

FVector UWowCameraBoomComponent::LimitArmAgainstLiquid(const FVector& Pivot, const FVector& Position,
    const FCollisionQueryParams& Query, bool bRetractAtWater)
{
    const double Distance = FVector::Distance(Pivot, Position);
    if (Distance <= UE_SMALL_NUMBER) return Position;
    if (!LiquidWorld.IsValid())
        LiquidWorld = Cast<AWowWorldManager>(UGameplayStatics::GetActorOfClass(this, AWowWorldManager::StaticClass()));
    const auto* Manager = LiquidWorld.Get();
    if (!Manager) return Position;

    FVector Camera = Position;
    if (bRetractAtWater)
    {
        if (const auto Hit = Manager->TraceLiquidSurface(Pivot, Position))
        {
            constexpr double Backoff = FWowCoordinate::SCALE / 9.0;
            const double HitDistance = FVector::Distance(Pivot, *Hit);
            Camera = Pivot + (Position - Pivot) * (FMath::Max(0.0, HitDistance - Backoff) / Distance);
        }
    }

    // Wrath's separate endpoint clearance applies even when the arm can cross the surface.
    constexpr double Clearance = 2.0 * FWowCoordinate::SCALE / 9.0;
    const FVector VerticalProbe(0.0, 0.0, Clearance);
    const auto Surface = Manager->TraceLiquidSurface(Camera + VerticalProbe, Camera - VerticalProbe);
    if (!Surface) return Camera;
    FVector Bumped = Camera;
    Bumped.Z = Surface->Z + (Surface->Z < Camera.Z ? Clearance : -Clearance);
    return GetWorld()->SweepTestByChannel(Pivot, Bumped, FQuat::Identity, ProbeChannel,
        FCollisionShape::MakeSphere(ProbeSize), Query) ? Camera : Bumped;
}

#if WITH_DEV_AUTOMATION_TESTS
#include "GameFramework/PlayerState.h"
#include "Components/SceneComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/StaticMesh.h"
#include "GameFramework/PlayerController.h"
#include "Misc/AutomationTest.h"
#include "Formats/M2Types.h"
#include "WowSkeletalMeshBuilder.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowCameraOccludingPlayer, "WowUnreal.Player.CameraOccludingPlayer",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowCameraOccludingPlayer::RunTest(const FString&)
{
    auto* Cube = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
    if (!TestNotNull(TEXT("Test display mesh"), Cube)) return false;
    auto* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Test world"), World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    auto* Controller = World->SpawnActor<AWowGameplayController>();
    auto* Player = World->SpawnActor<AWowPlayerCharacter>();
    Controller->Possess(Player);
    // This synthetic world has no local player login to spawn its camera manager.
    if (!Controller->PlayerCameraManager)
    {
        if (auto* Camera = World->SpawnActor<APlayerCameraManager>())
        {
            Controller->PlayerCameraManager = Camera;
            Camera->InitializeFor(Controller);
        }
    }
    if (!TestNotNull(TEXT("Local player camera manager"), Controller->PlayerCameraManager.Get()))
    {
        World->DestroyWorld(false);
        GEngine->DestroyWorldContext(World);
        return false;
    }
    Controller->SetViewTarget(Player);
    FMinimalViewInfo View;
    View.Location = FVector::ZeroVector;
    View.Rotation = FRotator::ZeroRotator;
    View.PerspectiveNearClipPlane = 10.0f;
    Controller->PlayerCameraManager->SetCameraCachePOV(View);

    const auto AddUnit = [World, Cube, Controller](uint64 Guid, const FVector& Position, bool bRemotePlayer)
    {
        auto* Actor = World->SpawnActor<AActor>();
        auto* Root = NewObject<USceneComponent>(Actor);
        Actor->SetRootComponent(Root);
        Root->RegisterComponent();
        auto* Body = NewObject<UStaticMeshComponent>(Actor, TEXT("CharacterMesh"));
        Body->SetupAttachment(Root);
        Body->SetStaticMesh(Cube);
        Body->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Body->RegisterComponent();
        Actor->SetActorLocation(Position);
        auto* Selection = NewObject<UBoxComponent>(Actor, TEXT("UnitSelection"));
        Selection->SetupAttachment(Body);
        Selection->SetBoxExtent(FVector(10, 20, 70));
        Selection->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
        Selection->SetCollisionObjectType(ECC_Pawn);
        Selection->SetCollisionResponseToAllChannels(ECR_Ignore);
        Selection->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
        if (bRemotePlayer)
        {
            Selection->ComponentTags.Add(TEXT("WowRemotePlayerSelection"));
            Controller->RemotePlayerModels.FindOrAdd(Guid);
        }
        Selection->RegisterComponent();
        Controller->SpawnedEntityActors.Add(Guid, Actor);
        return Body;
    };
    const auto Attach = [Cube](UStaticMeshComponent& Body, const TCHAR* Name, bool bEquipment)
    {
        auto* Mesh = NewObject<UStaticMeshComponent>(Body.GetOwner(), Name);
        Mesh->SetStaticMesh(Cube);
        Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Mesh->SetupAttachment(&Body);
        if (bEquipment) Mesh->ComponentTags.Add(TEXT("WowEquipment"));
        Mesh->RegisterComponent();
        return Mesh;
    };
    constexpr uint64 NearGuid = 1, SideGuid = 2, TargetGuid = 3, FarGuid = 4;
    auto* Near = AddUnit(NearGuid, FVector(3, 0, 0), true);
    auto* Side = AddUnit(SideGuid, FVector(3, 45, 0), true);
    auto* Target = AddUnit(TargetGuid, FVector(160, 0, 0), false);
    auto* Far = AddUnit(FarGuid, FVector(200, 0, 0), true);
    auto* Weapon = Attach(*Near, TEXT("Weapon"), true);
    auto* OtherVisual = Attach(*Near, TEXT("OtherVisual"), false);
    const auto SampleView = [&](const FVector& Eye = FVector::ZeroVector)
    {
        TSet<FPrimitiveComponentId> Hidden;
        Controller->UpdateHiddenComponents(Eye, Hidden);
        return Hidden;
    };
    const FVector Start(-15, 0, 0), End(300, 0, 0);
    const auto Pick = [&]()
    {
        return Controller->TraceWorldUnit(Start, End, Controller->GetSelectionToIgnoreForCameraPick());
    };
    TestEqual(TEXT("The unchanged visibility trace hits the foreground player"), Controller->TraceWorldUnit(Start, End), NearGuid);
    auto Hidden = SampleView();
    TestTrue(TEXT("By default the viewport omits the enclosing body and equipment"),
        Hidden.Num() == 2 && Hidden.Contains(Near->GetPrimitiveSceneId()) && Hidden.Contains(Weapon->GetPrimitiveSceneId()));
    TestFalse(TEXT("The nearby side player stays visible"), Hidden.Contains(Side->GetPrimitiveSceneId()));
    TestFalse(TEXT("The far player on the same axis stays visible"), Hidden.Contains(Far->GetPrimitiveSceneId()));
    TestFalse(TEXT("An unrelated attachment stays visible"), Hidden.Contains(OtherVisual->GetPrimitiveSceneId()));
    TestTrue(TEXT("The actor, equipment and physics remain available to other views"),
        Near->IsVisible() && Weapon->IsVisible() && Near->GetOwner()->GetActorEnableCollision());
    TestEqual(TEXT("The local click reaches the target behind the hidden player"), Pick(), TargetGuid);
    TestEqual(TEXT("A trace outside cursor picking still hits the foreground player"),
        Controller->TraceWorldUnit(Start, End), NearGuid);

    auto* OtherCollision = NewObject<UBoxComponent>(Near->GetOwner());
    OtherCollision->SetupAttachment(Near);
    OtherCollision->SetRelativeLocation(FVector(30, 0, 0));
    OtherCollision->SetBoxExtent(FVector(5, 10, 10));
    OtherCollision->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
    OtherCollision->SetCollisionObjectType(ECC_WorldStatic);
    OtherCollision->SetCollisionResponseToAllChannels(ECR_Ignore);
    OtherCollision->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
    OtherCollision->RegisterComponent();
    TestEqual(TEXT("Other collision on the same actor still blocks the click"), Pick(), uint64(0));
    OtherCollision->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    OtherCollision->DestroyComponent();

    TestTrue(TEXT("The rider mesh can be reparented to an external seat"),
        Near->AttachToComponent(Side, FAttachmentTransformRules::KeepWorldTransform));
    TestEqual(TEXT("The rider becomes hittable before another view update"), Pick(), NearGuid);
    TestTrue(TEXT("The rider mesh can be restored to its original owner"),
        Near->AttachToComponent(Near->GetOwner()->GetRootComponent(), FAttachmentTransformRules::KeepWorldTransform));
    TestEqual(TEXT("The restored enclosing box can be skipped again"), Pick(), TargetGuid);

    auto* Wall = World->SpawnActor<AActor>();
    auto* Blocker = NewObject<UBoxComponent>(Wall);
    Wall->SetRootComponent(Blocker);
    Blocker->SetBoxExtent(FVector(10, 40, 70));
    Blocker->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
    Blocker->SetCollisionObjectType(ECC_WorldStatic);
    Blocker->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
    Blocker->RegisterComponent();
    Wall->SetActorLocation(FVector(117, 0, 0));
    TestEqual(TEXT("The local click still respects a wall"), Pick(), uint64(0));
    Blocker->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Wall->Destroy();

    Weapon->DestroyComponent();
    Weapon = Attach(*Near, TEXT("ReplacementWeapon"), true);
    TestTrue(TEXT("Equipment replaced while the camera is inside is also omitted"),
        SampleView().Contains(Weapon->GetPrimitiveSceneId()));
    Near->GetOwner()->SetActorLocation(FVector(15, 0, 0));
    TestTrue(TEXT("A body intersecting the center of the near plane still obstructs the camera"),
        SampleView().Contains(Near->GetPrimitiveSceneId()));
    Near->GetOwner()->SetActorLocation(FVector(20.25, 0, 0));
    TestEqual(TEXT("The player is hittable after moving out before another view update"), Pick(), NearGuid);
    TestTrue(TEXT("A body outside both points stays visible even within the broad-phase sphere"), SampleView().IsEmpty());
    Near->GetOwner()->SetActorLocation(FVector(3, 0, 0));
    TestEqual(TEXT("A pick does not look for a new occluder before the view update"), Pick(), NearGuid);
    Near->GetOwner()->SetActorLocation(FVector::ZeroVector);
    Near->GetOwner()->SetActorRotation(FRotator(0, 45, 0));
    TestTrue(TEXT("A corner of the world AABB outside the oriented box stays visible"),
        SampleView(FVector(20, 20, 0)).IsEmpty());
    Near->GetOwner()->SetActorLocation(FVector(3, 45, 0));
    Target->GetOwner()->SetActorLocation(FVector(3, 0, 0));
    TestTrue(TEXT("An enclosing NPC stays visible"), SampleView().IsEmpty());

    World->DestroyWorld(false);
    GEngine->DestroyWorldContext(World);
    return true;
}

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

bool AWowGameplayController::CanHideCameraOccludingPlayer() const
{
    const APawn* ViewPawn = GetPawn();
    return ViewPawn && GetViewTarget() == ViewPawn && !RemotePlayerModels.IsEmpty() &&
        !BarberCameraPawn.IsValid() && !DrivenVehicleGuid && !ControlledUnitGuid;
}

const UBoxComponent* AWowGameplayController::GetSelectionToIgnoreForCameraPick() const
{
    const auto* Selection = CameraOccludingSelection.Get();
    if (!Selection || !PlayerCameraManager || !CanHideCameraOccludingPlayer()) return nullptr;

    // The box can move or change attachment between the view update and a cursor trace.
    const auto& View = PlayerCameraManager->GetCameraCacheView();
    if (View.Location.ContainsNaN()) return nullptr;
    return CameraOccludingBody(Selection, View.Location, CameraNearPlaneCenter(View, View.Location)) ? Selection : nullptr;
}

const AActor* AWowGameplayController::GetCameraOccludingPlayer() const
{
    const auto* Selection = CameraOccludingSelection.Get();
    return Selection && GetPawn() && GetViewTarget() == GetPawn() ? Selection->GetOwner() : nullptr;
}

bool AWowGameplayController::IsCameraOccludingPlayerMesh(const UMeshComponent& Mesh) const
{
    const auto* Selection = CameraOccludingSelection.Get();
    return Selection && Mesh.GetOwner() == GetCameraOccludingPlayer() &&
        IsPlayerDisplayMesh(Mesh, Cast<UMeshComponent>(Selection->GetAttachParent()));
}

void AWowGameplayController::HideCameraOccludingPlayer(const FVector& ViewLocation, TSet<FPrimitiveComponentId>& HiddenComponents)
{
    TRACE_CPUPROFILER_EVENT_SCOPE(WowCameraPlayerOcclusion);
    const FVector NearPlaneCenter = PlayerCameraManager
        ? CameraNearPlaneCenter(PlayerCameraManager->GetCameraCacheView(), ViewLocation)
        : ViewLocation;

    // Recheck the cached box at the current pose before asking Chaos. Misses
    // cannot be cached because a remote player can walk into a stationary eye.
    auto* Selection = CameraOccludingSelection.Get();
    auto* Body = CameraOccludingBody(Selection, ViewLocation, NearPlaneCenter);
    if (!Body)
    {
        Selection = nullptr;
        auto* World = GetWorld();
        if (World && !ViewLocation.ContainsNaN())
        {
            FCollisionQueryParams Query(SCENE_QUERY_STAT(WowCameraPlayerOcclusion), false, GetPawn());
            Query.bSkipNarrowPhase = true;
            TArray<FOverlapResult> Overlaps;
            const FVector SearchCenter = (ViewLocation + NearPlaneCenter) * 0.5;
            const float SearchRadius = static_cast<float>(FVector::Distance(ViewLocation, SearchCenter) + 1.);
            World->OverlapMultiByObjectType(Overlaps, SearchCenter, FQuat::Identity, FCollisionObjectQueryParams(ECC_Pawn),
                FCollisionShape::MakeSphere(SearchRadius), Query);
            double Closest = TNumericLimits<double>::Max();
            for (const FOverlapResult& Overlap : Overlaps)
            {
                auto* Candidate = Cast<UBoxComponent>(Overlap.GetComponent());
                auto* CandidateBody = CameraOccludingBody(Candidate, ViewLocation, NearPlaneCenter);
                if (!CandidateBody) continue;
                const double Distance = FVector::DistSquared(ViewLocation, Candidate->GetComponentLocation());
                if (Distance >= Closest) continue;
                Closest = Distance;
                Selection = Candidate;
                Body = CandidateBody;
            }
        }
    }
    CameraOccludingSelection = Selection;
    if (!Body) return;

    TInlineComponentArray<UMeshComponent*> Meshes(Body->GetOwner());
    for (const auto* Mesh : Meshes)
        if (Mesh->IsRegistered() && IsPlayerDisplayMesh(*Mesh, Body))
            HiddenComponents.Add(Mesh->GetPrimitiveSceneId());
}

void AWowPlayerCharacter::CalcCamera(float DeltaTime, FMinimalViewInfo& OutResult)
{
    Super::CalcCamera(DeltaTime, OutResult);
    if (GetBarberCameraView(OutResult))
    {
        ApplyCameraFade(255);
        return;
    }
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
