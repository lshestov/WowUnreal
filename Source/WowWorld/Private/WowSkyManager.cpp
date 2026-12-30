#include "WowSkyManager.h"
#include "WowAudioManager.h"
#include "Formats/Dbc/ScreenEffectDbc.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/App.h"
#include "Engine/GameViewportClient.h"
#include "UnrealClient.h"
#include "HAL/IConsoleManager.h"
#include "WowRenderSettings.h"
#include "WowTextureFactory.h"
#include "Engine/Texture2D.h"
#include "Formats/BlpParser.h"
#include "Mpq/MpqManager.h"
#include "WowOutdoorWaterSubsystem.h"
#include "WowWorldManager.h"
#include "WowWmoArea.h"
#include "WowWmoLighting.h"
#include "Components/PostProcessComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/MeshComponent.h"
#include "EngineUtils.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/SkyAtmosphereComponent.h"
#include "Components/SkyLightComponent.h"
#include "Components/SceneComponent.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Formats/Dbc/DbcStore.h"
#include "Formats/Dbc/LightDbc.h"
#include "Formats/Dbc/LightParamsDbc.h"
#include "WowSkyboxSelection.h"
#if UE_BUILD_DEVELOPMENT
#include "WowSkyM2Probe.h"
#endif
#include "Formats/Dbc/LightIntParamsDbc.h"
#include "Formats/Dbc/LightFloatParamsDbc.h"
#include "Coord/WowCoordinate.h"
#include "Kismet/GameplayStatics.h"
#include "HAL/IConsoleManager.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialParameterCollection.h"
#include "Materials/MaterialParameterCollectionInstance.h"
#include "Materials/Material.h"
#include "Engine/StaticMesh.h"
#include "Engine/TextureCube.h"
#include "TextureResource.h"
#include "PhysicsEngine/BodySetup.h"
#include "MeshDescription.h"
#include "StaticMeshAttributes.h"
#include "Components/StaticMeshComponent.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionVertexColor.h"
#include "Materials/MaterialExpressionLinearInterpolate.h"
#include "Materials/MaterialExpressionNoise.h"
#include "Materials/MaterialExpressionPanner.h"
#include "Materials/MaterialExpressionTextureCoordinate.h"

DEFINE_LOG_CATEGORY_STATIC(LogWowSky, Log, All);

// LightIntBand contains display-space RGB. The stock renderer combines those
// bytes before modulating the texture. UE samples the same BLP in linear space.
static FLinearColor DecodeLightingBand(const FLinearColor& Band)
{
    return FLinearColor::FromSRGBColor(Band.ToFColor(false));
}

static void SetShadowStrength(UDirectionalLightComponent& Light, float Amount)
{
	Light.SetShadowAmount(Amount);
	// UE applies contact shadows independently of the directional shadow map.
	if (!FMath::IsNearlyEqual(Light.ContactShadowCastingIntensity, Amount))
	{
		Light.ContactShadowCastingIntensity = Amount;
		Light.MarkRenderStateDirty();
	}
}

// Both overrides are local to the last sample. At zero room weight the
// character shader still adds WowInteriorAmbient to the outdoor lighting.
static void ClearUnitLightOverrides(AActor* Subject)
{
    if (!IsValid(Subject)) return;
    TInlineComponentArray<UMeshComponent*> Meshes(Subject);
    for (auto* Mesh : Meshes)
        for (int32 I = 0; I < Mesh->GetNumMaterials(); ++I)
            if (auto* Material = Cast<UMaterialInstanceDynamic>(Mesh->GetMaterial(I)))
            {
                Material->SetScalarParameterValue(TEXT("WowRoomWeight"), 0.f);
                Material->SetVectorParameterValue(TEXT("WowInteriorAmbient"), FLinearColor::Black);
            }
}

void AWowSkyManager::EndPlay(const EEndPlayReason::Type Reason)
{
    if (WmoFogParameters)
        WmoFogParameters->SetVectorParameterValue(TEXT("IndoorFogRange"), FLinearColor(0.f, 0.f, 1.f, 0.f));
    ClearUnitLightOverrides(LitPlayer.Get());
    LitPlayer.Reset();
    for (const auto& Old : LightingSubjects) ClearUnitLightOverrides(Old.Get());
    LightingSubjects.Reset();
#if UE_BUILD_DEVELOPMENT
    SkyM2Probe.Reset();
#endif
    Super::EndPlay(Reason);
}

void AWowSkyManager::UpdateInteriorUnits(float DeltaTime)
{
    SubjectRefresh-=DeltaTime;
    APawn* Pawn=UGameplayStatics::GetPlayerPawn(this,0);
    const auto* PawnMesh=Pawn ? Pawn->FindComponentByClass<USkeletalMeshComponent>() : nullptr;
    const bool bLightPlayer=PawnMesh && PawnMesh->LightingChannels.bChannel1;
    auto* NewPlayer = bLightPlayer ? Pawn : nullptr;
    if (LitPlayer.Get() != NewPlayer)
    {
        ClearUnitLightOverrides(LitPlayer.Get());
        LitPlayer = NewPlayer;
        SubjectRefresh = 0;
    }
    if (!Pawn)
    {
        for (const auto& Old : LightingSubjects) ClearUnitLightOverrides(Old.Get());
        LightingSubjects.Reset();
        SubjectRefresh = 0;
        WorldColor->bEnabled = false;
        return;
    }
    const FVector Focus=Pawn->GetActorLocation();
    // Streaming can stop or resume between the one-second subject scans.
    if (!LiquidWorld.IsValid())
        LiquidWorld = Cast<AWowWorldManager>(UGameplayStatics::GetActorOfClass(this, AWowWorldManager::StaticClass()));
    const auto* Manager = LiquidWorld.Get();
    WorldColor->bEnabled = Manager && Manager->bStreamingEnabled;
    if(SubjectRefresh<=0)
    {
        if (Manager)
            TargetCharacterAmbientScale = FDbcStore::Get().AreaTable().GetCharacterAmbientScale(Manager->GetAreaAt(Focus));
        const auto PreviousSubjects = MoveTemp(LightingSubjects);
        SubjectRefresh=1; LightingSubjects.Reset(); LightingCursor=0;
        for(TActorIterator<AActor> It(GetWorld());It;++It)
        {
            if(*It==Pawn || FVector::DistSquared(It->GetActorLocation(),Focus)>FMath::Square(10000.)) continue;
            auto* Mesh=It->FindComponentByClass<USkeletalMeshComponent>();
            if(Mesh && Mesh->LightingChannels.bChannel1) LightingSubjects.Add(*It);
        }
        LightingSubjects.Sort([&](const auto& A,const auto& B){return FVector::DistSquared(A->GetActorLocation(),Focus)<FVector::DistSquared(B->GetActorLocation(),Focus);});
        const int32 NearbyLimit=bLightPlayer ? 63 : 64;
        if(LightingSubjects.Num()>NearbyLimit) LightingSubjects.SetNum(NearbyLimit);
        // A unit can leave the budget while still visible. Release the last
        // room contribution even if this actor will receive no more updates.
        for (const auto& Old : PreviousSubjects)
        {
            if (Old.Get() != NewPlayer && !LightingSubjects.Contains(Old)) ClearUnitLightOverrides(Old.Get());
        }
    }
    CharacterAmbientScale = FMath::Lerp(CharacterAmbientScale, TargetCharacterAmbientScale, FMath::Min(DeltaTime, 1.f));
    const FLinearColor SkyAmbient = DecodeLightingBand(OutdoorAmbientBand);
    const FLinearColor AreaFill = bHasDbcLights
        ? DecodeLightingBand(OutdoorAmbientBand * CharacterAmbientScale) - SkyAmbient
        : FLinearColor::Black;
    // Sample the player every lighting tick; the nearby NPC cursor can take
    // several ticks to wrap, long enough to show stale light at a doorway.
    const int32 FirstNpc=bLightPlayer ? 1 : 0;
    const int32 Updates=FirstNpc+FMath::Min(16-FirstNpc,LightingSubjects.Num());
    for(int32 N=0;N<Updates;++N)
    {
        TWeakObjectPtr<AActor> Subject(Pawn);
        if (N>=FirstNpc)
        {
            if(LightingCursor>=LightingSubjects.Num()) LightingCursor=0;
            Subject=LightingSubjects[LightingCursor++];
        }
        if(!Subject.IsValid()) continue;
        const auto Room=UWowWmoAreaComponent::LocateUnitFloor(GetWorld(),Subject->GetActorLocation()+FVector(0,0,20),CurrentMapId);
        // Keep per-unit WMO light separate from scene lights. A shared point
        // light brightened nearby characters and could never cancel the sky.
        const float Weight = Room.bUsesWmoLighting ? 1.f - Room.OutdoorLight : 0.f;
        const FVector InteriorDirection(.30822, -.30822, .9);
        const FVector Direction = SunLight && Weight > 0.f
            ? FMath::Lerp(-SunLight->GetForwardVector(), InteriorDirection, Weight).GetSafeNormal()
            : InteriorDirection;
        // The material mixes the indoor and outdoor results at the portal.
        // Do not blend the map bands a second time in the indoor contribution.
        const auto UnitLight = FWowWmoLighting::ResolveUnit(Room.UnitFloor, FLinearColor::Black,
            FLinearColor::Black, 0.f, CharacterAmbientScale);
        TInlineComponentArray<UMeshComponent*> Meshes(Subject.Get());
        for (auto* Mesh : Meshes)
        {
            for (int32 I = 0; I < Mesh->GetNumMaterials(); ++I)
            {
                auto* Material = Cast<UMaterialInstanceDynamic>(Mesh->GetMaterial(I));
                if (!Material) continue;
                Material->SetVectorParameterValue(TEXT("WowInteriorAmbient"), AreaFill);
                Material->SetScalarParameterValue(TEXT("WowRoomWeight"), Weight);
                if (Weight <= 0.f) continue;
                Material->SetVectorParameterValue(TEXT("WowRoomAmbient"), UnitLight.Ambient);
                Material->SetVectorParameterValue(TEXT("WowRoomDiffuse"), UnitLight.Diffuse);
                Material->SetVectorParameterValue(TEXT("WowRoomDirection"), FLinearColor(Direction.X, Direction.Y, Direction.Z));
            }
        }
    }
}

AWowSkyManager::AWowSkyManager()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickInterval = 0; // Celestial shadow direction follows every frame.
	PrimaryActorTick.TickGroup = TG_PostUpdateWork; // Use the current frame's view after the camera update.
	SetRootComponent(CreateDefaultSubobject<USceneComponent>(TEXT("SkyRoot")));
	// World textures were authored for an SDR display. A filmic toe crushes
	// dark grass even with the correct lights; its shoulder desaturates snow.
	WorldColor = CreateDefaultSubobject<UPostProcessComponent>(TEXT("WorldColor"));
	WorldColor->SetupAttachment(GetRootComponent());
	WorldColor->bUnbound = true;
	WorldColor->bEnabled = false;
	WorldColor->Priority = 1.f;
	WorldColor->Settings.bOverride_ToneCurveAmount = true;
	WorldColor->Settings.ToneCurveAmount = 0.f;
	WorldColor->Settings.bOverride_ExpandGamut = true;
	WorldColor->Settings.ExpandGamut = 0.f;
	WorldColor->Settings.bOverride_BlueCorrection = true;
	WorldColor->Settings.BlueCorrection = 0.f;
	// Authored vertex lighting already contains the intended shadow contrast.
	// Adapting it to adjacent bright surfaces lifts baked black levels in caves.
	WorldColor->Settings.bOverride_LocalExposureHighlightContrastScale = true;
	WorldColor->Settings.LocalExposureHighlightContrastScale = 1.f;
	WorldColor->Settings.bOverride_LocalExposureShadowContrastScale = true;
	WorldColor->Settings.LocalExposureShadowContrastScale = 1.f;
}

void AWowSkyManager::BeginPlay()
{
	Super::BeginPlay();
	TerrainLightingCollection = LoadObject<UMaterialParameterCollection>(nullptr, TEXT("/Game/Materials/MPC_WowTerrainLight"));
	if (TerrainLightingCollection)
		TerrainLighting = GetWorld()->GetParameterCollectionInstance(TerrainLightingCollection);
    WmoFogCollection = LoadObject<UMaterialParameterCollection>(nullptr,
        TEXT("/Game/Materials/MPC_WowWmoFog.MPC_WowWmoFog"));
    if (WmoFogCollection)
        WmoFogParameters = GetWorld()->GetParameterCollectionInstance(WmoFogCollection);

	// Create sun directional light
	SunLight = NewObject<UDirectionalLightComponent>(this, TEXT("SunLight"));
	SunLight->SetMobility(EComponentMobility::Movable);
	SunLight->DynamicShadowDistanceMovableLight=15000;
	SunLight->DynamicShadowCascades=3;
	SunLight->CascadeDistributionExponent=3;
	SunLight->CascadeTransitionFraction=.15f;
	SunLight->ShadowBias=.3f;
	SunLight->ShadowSlopeBias=.4f;
	SunLight->ContactShadowLengthInWS=true;
	SunLight->ContactShadowLength=50;
	SunLight->RegisterComponent();
	SunLight->AttachToComponent(GetRootComponent(), FAttachmentTransformRules::KeepRelativeTransform);
	SunLight->SetIntensity(3.14f);
	SunLight->SetLightColor(FLinearColor(1.0f, 0.95f, 0.85f));
	SunLight->SetCastShadows(true);

	// Create moon directional light
	MoonLight = NewObject<UDirectionalLightComponent>(this, TEXT("MoonLight"));
	MoonLight->SetMobility(EComponentMobility::Movable);
	MoonLight->DynamicShadowDistanceMovableLight=10000;
	MoonLight->DynamicShadowCascades=2;
	MoonLight->ContactShadowLengthInWS=true;
	MoonLight->ContactShadowLength=50;
	MoonLight->RegisterComponent();
	MoonLight->AttachToComponent(GetRootComponent(), FAttachmentTransformRules::KeepRelativeTransform);
	MoonLight->SetIntensity(0.5f);
	MoonLight->SetLightColor(FLinearColor(0.5f, 0.55f, 0.7f));
	MoonLight->SetCastShadows(true);
	MoonLight->SetVisibility(false);

	// Create sky atmosphere
	SkyAtmosphere = NewObject<USkyAtmosphereComponent>(this, TEXT("SkyAtmosphere"));
	SkyAtmosphere->RegisterComponent();
	SkyAtmosphere->AttachToComponent(GetRootComponent(), FAttachmentTransformRules::KeepRelativeTransform);

	// LightIntBand supplies irradiance directly. A uniform white source applies
	// that ambient to every normal, including the shaded side of a character.
	UTextureCube* AmbientCube = UTextureCube::CreateTransient(1, 1);
	auto& AmbientMip = AmbientCube->GetPlatformData()->Mips[0].BulkData;
	void* AmbientPixels = AmbientMip.Lock(LOCK_READ_WRITE);
	FMemory::Memset(AmbientPixels, 255, AmbientMip.GetBulkDataSize());
	AmbientMip.Unlock();
	AmbientCube->UpdateResource();

	SkyLight = NewObject<USkyLightComponent>(this, TEXT("SkyLight"));
	SkyLight->SetMobility(EComponentMobility::Movable);
	SkyLight->SourceType = SLS_SpecifiedCubemap;
	SkyLight->Cubemap = AmbientCube;
	SkyLight->bRealTimeCapture = false;
	SkyLight->bLowerHemisphereIsBlack = false;
	SkyLight->RegisterComponent();
	SkyLight->AttachToComponent(GetRootComponent(), FAttachmentTransformRules::KeepRelativeTransform);
	SkyLight->SetIntensity(1.0f);

	// Create height fog
#if UE_BUILD_DEVELOPMENT
    if (FParse::Param(FCommandLine::Get(), TEXT("WowDisableHeightFog"))) bFogEnabled = false;
#endif
	if (bFogEnabled)
	{
		HeightFog = NewObject<UExponentialHeightFogComponent>(this, TEXT("HeightFog"));
		HeightFog->RegisterComponent();
		HeightFog->AttachToComponent(GetRootComponent(), FAttachmentTransformRules::KeepRelativeTransform);
		HeightFog->SetFogDensity(FogDensity);
		HeightFog->SetFogMaxOpacity(0.85f);
		HeightFog->SetFogHeightFalloff(0.0f);
		HeightFog->SetStartDistance(50000.0f);
		// The sky already carries the fog band. Do not apply world fog to the
		// background geometry, whose nearest point is beyond this cutoff.
		HeightFog->SetFogCutoffDistance(810000.f);
        if (auto* Parent = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Materials/M_WowIndoorFog")))
            IndoorFog = UMaterialInstanceDynamic::Create(Parent, this);
	}

    // An incomplete chain cannot consume the named quarter-resolution buffers.
    for (const TCHAR* Name : {TEXT("Downsample"), TEXT("Horizontal"), TEXT("Vertical"), TEXT("Composite")})
    {
        const FString Path = FString(TEXT("/Game/Materials/M_WowWorldGlow")) + Name;
        auto* Parent = LoadObject<UMaterialInterface>(nullptr, *Path);
        auto* Pass = Parent ? UMaterialInstanceDynamic::Create(Parent, this) : nullptr;
        if (!Pass)
        {
            WorldGlowPasses.Reset();
            break;
        }
        WorldGlowPasses.Add(Pass);
    }

	// A cooked Null RHI client can still run the UI and world clock. Unreal
	// forbids initializing runtime static mesh resources without a renderer.
	if (FApp::CanEverRenderOrProduceRenderData())
	{
		CreateSkydomeMesh();
		CreateCloudMesh();
		CreateCelestialDiscs();
	}

	// Parse -timeofday= command-line override for deterministic verification
	float CmdTimeOfDay = -1.0f;
	if (FParse::Value(FCommandLine::Get(), TEXT("-timeofday="), CmdTimeOfDay))
	{
		FreezeTime(CmdTimeOfDay);
		UE_LOG(LogWowSky, Log, TEXT("Time-of-day override: %.0f minutes (frozen)"), TimeOfDay);
	}

	// Load light zones from DBC
	LoadLightZones(CurrentMapId);

	// Initial update
	UpdateSunPosition();
	UpdateSkyGeometry();
	UpdateLightColors();
	UpdateFog();
	UpdateSkydome();
	UpdateClouds();

	UE_LOG(LogWowSky, Log, TEXT("Sky manager initialized: time=%.0f, speed=%.1f, dbcLights=%d, floatParams=%s"),
		TimeOfDay, TimeSpeed, MapLights.Num(), bHasFloatParams ? TEXT("yes") : TEXT("no"));
}

// ── Skydome Mesh Creation ────────────────────────────────────────────────────────

static UStaticMesh* BuildDomeMesh(
	UObject* Outer,
	const TArray<FVector>& Vertices,
	const TArray<int32>& Indices,
	const TArray<FVector4f>& Colors, bool bDiscUV = false)
{
	if (!FApp::CanEverRenderOrProduceRenderData()) return nullptr;
	FMeshDescription MeshDesc;
	FStaticMeshAttributes Attrs(MeshDesc);
	Attrs.Register();

	TVertexAttributesRef<FVector3f> Positions = Attrs.GetVertexPositions();
	TVertexInstanceAttributesRef<FVector3f> Normals = Attrs.GetVertexInstanceNormals();
	TVertexInstanceAttributesRef<FVector3f> Tangents = Attrs.GetVertexInstanceTangents();
	TVertexInstanceAttributesRef<float> BinormalSigns = Attrs.GetVertexInstanceBinormalSigns();
	TVertexInstanceAttributesRef<FVector2f> UVs = Attrs.GetVertexInstanceUVs();
	TVertexInstanceAttributesRef<FVector4f> VColors = Attrs.GetVertexInstanceColors();

	FPolygonGroupID PolyGroup = MeshDesc.CreatePolygonGroup();
	MeshDesc.ReserveNewVertices(Vertices.Num());
	MeshDesc.ReserveNewVertexInstances(Vertices.Num());
	MeshDesc.ReserveNewPolygons(Indices.Num() / 3);

	TArray<FVertexInstanceID> InstanceIDs;
	InstanceIDs.SetNum(Vertices.Num());

	for (int32 v = 0; v < Vertices.Num(); ++v)
	{
		FVertexID VID = MeshDesc.CreateVertex();
		Positions[VID] = FVector3f(Vertices[v]);

		FVertexInstanceID IID = MeshDesc.CreateVertexInstance(VID);
		InstanceIDs[v] = IID;

		Normals[IID] = FVector3f(0, 0, -1);
		Tangents[IID] = FVector3f(1, 0, 0);
		BinormalSigns[IID] = 1.0f;
		UVs.Set(IID, 0, FVector2f(Colors[v].X, bDiscUV ? Colors[v].Y : 0.0f));
		VColors[IID] = Colors[v];
	}

	for (int32 t = 0; t < Indices.Num(); t += 3)
	{
		TArray<FVertexInstanceID> Tri;
		Tri.Add(InstanceIDs[Indices[t]]);
		Tri.Add(InstanceIDs[Indices[t + 1]]);
		Tri.Add(InstanceIDs[Indices[t + 2]]);
		MeshDesc.CreatePolygon(PolyGroup, Tri);
	}

	UStaticMesh* SM = NewObject<UStaticMesh>(Outer);
	SM->CreateBodySetup();
	SM->GetBodySetup()->bNeverNeedsCookedCollisionData=true;
	SM->GetStaticMaterials().Add(FStaticMaterial());
	TArray<const FMeshDescription*> Descs = {&MeshDesc};
	UStaticMesh::FBuildMeshDescriptionsParams Params;
	Params.bBuildSimpleCollision = false;
	Params.bFastBuild = true;
	SM->BuildFromMeshDescriptions(Descs, Params);
	SM->NeverStream = true;
	SM->InitResources();
	for (FStaticMaterial& Mat : SM->GetStaticMaterials()) { Mat.UVChannelData.bInitialized = true; }
	return SM;
}

static UStaticMesh* BuildSkyHemisphere(UObject* Outer, float Radius, bool bCloud)
{
	constexpr int32 NumRings = 15; // Six degrees between rings, followed by the zenith.
	constexpr int32 NumSegments = 64;

	TArray<FVector> Verts;
	TArray<FVector4f> Colors;
	TArray<int32> Indices;

	for (int32 Ring = 0; Ring < NumRings; ++Ring)
	{
		const float HeightFrac = static_cast<float>(Ring) / NumRings;
		const float Phi = (UE_PI / 2.0f) * HeightFrac;
		const float Z = FMath::Sin(Phi) * Radius;
		const float RingRadius = FMath::Cos(Phi) * Radius;
		const float CloudEdgeFade = FMath::SmoothStep(0.f, 12.f, HeightFrac * 90.f);

		for (int32 Seg = 0; Seg < NumSegments; ++Seg)
		{
			const float Theta = 2.0f * UE_PI * Seg / NumSegments;
			Verts.Emplace(FMath::Cos(Theta) * RingRadius, FMath::Sin(Theta) * RingRadius, Z);
			Colors.Emplace(HeightFrac, HeightFrac, HeightFrac, bCloud ? CloudEdgeFade : 1.f);
		}
	}

	// Zenith cap vertex
	Verts.Add(FVector(0.0f, 0.0f, Radius));
	Colors.Add(FVector4f(1.0f, 1.0f, 1.0f, 1.0f));

	auto GetIdx = [&](int32 Ring, int32 Seg) -> int32
	{
		return Ring * NumSegments + (Seg % NumSegments);
	};

	// Triangles between rings (inverted winding for inside view)
	for (int32 Ring = 0; Ring < NumRings - 1; ++Ring)
	{
		for (int32 Seg = 0; Seg < NumSegments; ++Seg)
		{
			int32 I00 = GetIdx(Ring, Seg);
			int32 I10 = GetIdx(Ring, Seg + 1);
			int32 I01 = GetIdx(Ring + 1, Seg);
			int32 I11 = GetIdx(Ring + 1, Seg + 1);

			// Triangle 1 (inverted winding)
			Indices.Add(I00);
			Indices.Add(I01);
			Indices.Add(I10);

			// Triangle 2 (inverted winding)
			Indices.Add(I10);
			Indices.Add(I01);
			Indices.Add(I11);
		}
	}

	// Cap triangles connecting last ring to zenith
	int32 ZenithIdx = Verts.Num() - 1;
	int32 LastRing = NumRings - 1;
	for (int32 Seg = 0; Seg < NumSegments; ++Seg)
	{
		Indices.Add(GetIdx(LastRing, Seg));
		Indices.Add(ZenithIdx);
		Indices.Add(GetIdx(LastRing, Seg + 1));
	}

	if (!bCloud)
	{
		// The stock sky's bottom pole and horizon both use the fog band.
		// Give the lower hemisphere a ring so its faces stay behind the fog cutoff.
		const int32 LowerRing = Verts.Num();
		const float LowerRadius = Radius * FMath::Cos(UE_PI / 4.f);
		for (int32 Seg = 0; Seg < NumSegments; ++Seg)
		{
			const float Theta = 2.0f * UE_PI * Seg / NumSegments;
			Verts.Emplace(FMath::Cos(Theta) * LowerRadius, FMath::Sin(Theta) * LowerRadius, -LowerRadius);
			Colors.Emplace(0, 0, 0, 1);
		}
		const int32 Bottom = Verts.Add(FVector(0, 0, -Radius));
		Colors.Emplace(0, 0, 0, 1);
		for (int32 Seg = 0; Seg < NumSegments; ++Seg)
		{
			const int32 Here = GetIdx(0, Seg);
			const int32 Next = GetIdx(0, Seg + 1);
			const int32 LowerHere = LowerRing + Here;
			const int32 LowerNext = LowerRing + Next;
			Indices.Append({Here, Next, LowerHere, Next, LowerNext, LowerHere, LowerHere, LowerNext, Bottom});
		}
	}
	return BuildDomeMesh(Outer, Verts, Indices, Colors);
}

void AWowSkyManager::CreateSkydomeMesh()
{
	UStaticMesh* Mesh = BuildSkyHemisphere(this, 900000.f, false);

	// Create skydome material: unlit, two-sided, vertex color R = height blend
    if (UMaterial* CookedSky = LoadObject<UMaterial>(nullptr, TEXT("/Game/Materials/M_WowSky")))
    {
        SkydomeMaterial = UMaterialInstanceDynamic::Create(CookedSky, this, TEXT("SkydomeMID"));
    }
    else
    {
#if WITH_EDITOR
	UMaterial* BaseMat = NewObject<UMaterial>(this, TEXT("SkydomeMat_Base"));
	BaseMat->SetShadingModel(MSM_Unlit);
	BaseMat->TwoSided = true;
	BaseMat->BlendMode = BLEND_Opaque;

	// Vector parameters for gradient band colors
	auto* PTopColor = NewObject<UMaterialExpressionVectorParameter>(BaseMat);
	PTopColor->ParameterName = TEXT("SkyTopColor");
	PTopColor->DefaultValue = FLinearColor(0.2f, 0.4f, 0.8f);
	BaseMat->GetExpressionCollection().AddExpression(PTopColor);

	auto* PMiddleColor = NewObject<UMaterialExpressionVectorParameter>(BaseMat);
	PMiddleColor->ParameterName = TEXT("SkyMiddleColor");
	PMiddleColor->DefaultValue = FLinearColor(0.4f, 0.6f, 1.0f);
	BaseMat->GetExpressionCollection().AddExpression(PMiddleColor);

	auto* PHorizonColor = NewObject<UMaterialExpressionVectorParameter>(BaseMat);
	PHorizonColor->ParameterName = TEXT("SkyHorizonColor");
	PHorizonColor->DefaultValue = FLinearColor(0.7f, 0.75f, 0.85f);
	BaseMat->GetExpressionCollection().AddExpression(PHorizonColor);

	auto* PBand1Color = NewObject<UMaterialExpressionVectorParameter>(BaseMat);
	PBand1Color->ParameterName = TEXT("SkyBand1Color");
	PBand1Color->DefaultValue = FLinearColor(0.5f, 0.6f, 0.9f);
	BaseMat->GetExpressionCollection().AddExpression(PBand1Color);

	auto* PSmogColor = NewObject<UMaterialExpressionVectorParameter>(BaseMat);
	PSmogColor->ParameterName = TEXT("SkySmogColor");
	PSmogColor->DefaultValue = FLinearColor(0.6f, 0.65f, 0.7f);
	BaseMat->GetExpressionCollection().AddExpression(PSmogColor);

	// Vertex color: R channel = height (0=horizon, 1=zenith)
	auto* VertexColor = NewObject<UMaterialExpressionVertexColor>(BaseMat);
	BaseMat->GetExpressionCollection().AddExpression(VertexColor);

	// Gradient: horizon → smog → band1 → middle → top
	// Using chained lerps based on vertex color R

	// Lower gradient: horizon → band1 using (height * 3) clamped
	auto* LerpLower = NewObject<UMaterialExpressionLinearInterpolate>(BaseMat);
	LerpLower->A.Connect(0, PHorizonColor);
	LerpLower->B.Connect(0, PBand1Color);
	LerpLower->Alpha.Connect(0, VertexColor); // R channel
	BaseMat->GetExpressionCollection().AddExpression(LerpLower);

	// Upper gradient: band1 → middle → top
	auto* LerpUpper = NewObject<UMaterialExpressionLinearInterpolate>(BaseMat);
	LerpUpper->A.Connect(0, PMiddleColor);
	LerpUpper->B.Connect(0, PTopColor);
	LerpUpper->Alpha.Connect(0, VertexColor);
	BaseMat->GetExpressionCollection().AddExpression(LerpUpper);

	// Final blend: lower half → upper half
	auto* LerpFinal = NewObject<UMaterialExpressionLinearInterpolate>(BaseMat);
	LerpFinal->A.Connect(0, LerpLower);
	LerpFinal->B.Connect(0, LerpUpper);
	LerpFinal->Alpha.Connect(0, VertexColor);
	BaseMat->GetExpressionCollection().AddExpression(LerpFinal);

	BaseMat->GetEditorOnlyData()->EmissiveColor.Connect(0, LerpFinal);
	BaseMat->PreEditChange(nullptr);
	BaseMat->PostEditChange();

	SkydomeMaterial = UMaterialInstanceDynamic::Create(BaseMat, this, TEXT("SkydomeMID"));
#else
	// Runtime fallback: use simple unlit material with vertex colors
	UMaterial* DefaultUnlitMat = UMaterial::GetDefaultMaterial(MD_Surface);
	SkydomeMaterial = UMaterialInstanceDynamic::Create(DefaultUnlitMat, this, TEXT("SkydomeMID"));
	if (SkydomeMaterial)
	{
		// Set a sky blue color as fallback
		SkydomeMaterial->SetVectorParameterValue(TEXT("BaseColor"), FLinearColor(0.4f, 0.6f, 1.0f, 1.0f));
	}
#endif
    }

	SkydomeMesh = NewObject<UStaticMeshComponent>(this, TEXT("SkydomeComp"));
	SkydomeMesh->SetStaticMesh(Mesh);
	if (SkydomeMaterial)
	{
		SkydomeMesh->SetMaterial(0, SkydomeMaterial);
	}
	SkydomeMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	SkydomeMesh->SetCastShadow(false);
	SkydomeMesh->bAffectDistanceFieldLighting = false;
	SkydomeMesh->RegisterComponent();
	SkydomeMesh->AttachToComponent(GetRootComponent(), FAttachmentTransformRules::KeepRelativeTransform);

	UE_LOG(LogWowSky, Log, TEXT("Skydome mesh created"));
}

void AWowSkyManager::CreateCloudMesh()
{
	// This shell sits between the celestial sprites and the sky background.
	UStaticMesh* Mesh = BuildSkyHemisphere(this, 875000.f, true);

	// Cloud material: translucent, unlit, scrolling procedural noise
    if (UMaterial* CookedCloud = LoadObject<UMaterial>(nullptr, TEXT("/Game/Materials/M_WowCloud")))
    {
        CloudMaterial = UMaterialInstanceDynamic::Create(CookedCloud, this, TEXT("CloudMID"));
    }
    else
    {
#if WITH_EDITOR
	UMaterial* BaseMat = NewObject<UMaterial>(this, TEXT("CloudMat_Base"));
	BaseMat->SetShadingModel(MSM_Unlit);
	BaseMat->TwoSided = true;
	BaseMat->BlendMode = BLEND_Translucent;

	auto* PCloudColor = NewObject<UMaterialExpressionVectorParameter>(BaseMat);
	PCloudColor->ParameterName = TEXT("CloudColor");
	PCloudColor->DefaultValue = FLinearColor(0.9f, 0.92f, 0.95f);
	BaseMat->GetExpressionCollection().AddExpression(PCloudColor);

	auto* PCloudOpacity = NewObject<UMaterialExpressionScalarParameter>(BaseMat);
	PCloudOpacity->ParameterName = TEXT("CloudOpacity");
	PCloudOpacity->DefaultValue = 0.3f;
	BaseMat->GetExpressionCollection().AddExpression(PCloudOpacity);

	// Procedural noise for cloud shapes
	auto* NoiseExpr = NewObject<UMaterialExpressionNoise>(BaseMat);
	NoiseExpr->Scale = 0.00002f;
	NoiseExpr->Levels = 4;
	NoiseExpr->OutputMin = 0.0f;
	NoiseExpr->OutputMax = 1.0f;
	BaseMat->GetExpressionCollection().AddExpression(NoiseExpr);

	// Panner for scrolling animation
	auto* Panner = NewObject<UMaterialExpressionPanner>(BaseMat);
	Panner->SpeedX = 0.005f;
	Panner->SpeedY = 0.003f;
	BaseMat->GetExpressionCollection().AddExpression(Panner);

	auto* TexCoord = NewObject<UMaterialExpressionTextureCoordinate>(BaseMat);
	BaseMat->GetExpressionCollection().AddExpression(TexCoord);
	Panner->Coordinate.Connect(0, TexCoord);

	NoiseExpr->Position.Connect(0, Panner);

	BaseMat->GetEditorOnlyData()->EmissiveColor.Connect(0, PCloudColor);
	BaseMat->GetEditorOnlyData()->Opacity.Connect(0, PCloudOpacity);
	BaseMat->PreEditChange(nullptr);
	BaseMat->PostEditChange();

	CloudMaterial = UMaterialInstanceDynamic::Create(BaseMat, this, TEXT("CloudMID"));
#else
	// Runtime fallback: use simple translucent material
	UMaterial* DefaultTranslucentMat = UMaterial::GetDefaultMaterial(MD_Surface);
	CloudMaterial = UMaterialInstanceDynamic::Create(DefaultTranslucentMat, this, TEXT("CloudMID"));
	if (CloudMaterial)
	{
		// Set cloud-like parameters
		CloudMaterial->SetVectorParameterValue(TEXT("CloudColor"), FLinearColor(0.9f, 0.92f, 0.95f));
		CloudMaterial->SetScalarParameterValue(TEXT("CloudOpacity"), 0.3f);
	}
#endif
    }

	CloudMesh = NewObject<UStaticMeshComponent>(this, TEXT("CloudComp"));
	CloudMesh->SetStaticMesh(Mesh);
	CloudMesh->SetMaterial(0, CloudMaterial);
	CloudMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	CloudMesh->SetCastShadow(false);
	CloudMesh->SetTranslucentSortPriority(-1);
	CloudMesh->bAffectDistanceFieldLighting = false;
	CloudMesh->RegisterComponent();
	CloudMesh->AttachToComponent(GetRootComponent(), FAttachmentTransformRules::KeepRelativeTransform);

	UE_LOG(LogWowSky, Log, TEXT("Cloud mesh created"));
}

namespace
{
constexpr float DiscDistance = 850000.f;
// DayNight places a one-unit billboard twelve units from the eye.
constexpr float DiscUnit = DiscDistance / 12.f;
constexpr float DiscHorizonFadeHeight = .4f * DiscUnit;

struct FBodyKey
{
	double Minute;
	double Value;
};

// The last key also interpolates to the first across midnight.
template <int32 N>
double BodyCurve(double Minute, const FBodyKey (&Keys)[N])
{
	int32 Upper = 0;
	while (Upper < N && Keys[Upper].Minute < Minute) ++Upper;
	const auto& A = Keys[(Upper + N - 1) % N];
	const auto& B = Keys[Upper % N];
	const double Start = A.Minute - (Upper == 0 ? 1440. : 0.);
	const double End = B.Minute + (Upper == N ? 1440. : 0.);
	return FMath::Lerp(A.Value, B.Value, (Minute - Start) / (End - Start));
}
}

void AWowSkyManager::CreateCelestialDiscs()
{

	// Until archives are ready the white default texture needs a round silhouette.
	auto MakeDiscMesh = [this](float Size) -> UStaticMesh*
	{
		TArray<FVector> Verts;
		TArray<FVector4f> Colors;
		TArray<int32> Indices;

		constexpr int32 Segments = 48;
		const float Radius = Size * 0.5f;
		Verts.Add(FVector::ZeroVector);
		Colors.Add(FVector4f(0.5f, 0.5f, 1, 1));
		for (int32 Index = 0; Index < Segments; ++Index)
		{
			float SinAngle, CosAngle;
			FMath::SinCos(&SinAngle, &CosAngle, 2.0f * UE_PI * Index / Segments);
			Verts.Add(FVector(0, Radius * CosAngle, Radius * SinAngle));
			Colors.Add(FVector4f(0.5f + 0.5f * CosAngle, 0.5f + 0.5f * SinAngle, 1, 1));
			Indices.Add(0);
			Indices.Add(1 + Index);
			Indices.Add(1 + (Index + 1) % Segments);
		}

		return BuildDomeMesh(this, Verts, Indices, Colors);
	};

	// Create emissive material for sun disc
	auto MakeDiscMaterial = [this](const FName& MatName, const FLinearColor& DefaultColor) -> UMaterialInstanceDynamic*
	{
        if (UMaterial* CookedDisc = LoadObject<UMaterial>(nullptr, TEXT("/Game/Materials/M_WowCelestialDisc")))
        {
            auto* MID = UMaterialInstanceDynamic::Create(CookedDisc, this, MatName);
            MID->SetVectorParameterValue(TEXT("DiscColor"), DefaultColor);
            MID->SetScalarParameterValue(TEXT("HorizonFadeHeight"), DiscHorizonFadeHeight);
            return MID;
        }
#if WITH_EDITOR
		UMaterial* BaseMat = NewObject<UMaterial>(this, MatName);
		BaseMat->SetShadingModel(MSM_Unlit);
		BaseMat->TwoSided = true;
		BaseMat->BlendMode = BLEND_Additive;

		auto* PColor = NewObject<UMaterialExpressionVectorParameter>(BaseMat);
		PColor->ParameterName = TEXT("DiscColor");
		PColor->DefaultValue = DefaultColor;
		BaseMat->GetExpressionCollection().AddExpression(PColor);

		BaseMat->GetEditorOnlyData()->EmissiveColor.Connect(0, PColor);
		BaseMat->PreEditChange(nullptr);
		BaseMat->PostEditChange();

		return UMaterialInstanceDynamic::Create(BaseMat, this);
#else
		// Runtime fallback: use simple additive material
		UMaterial* DefaultMat = UMaterial::GetDefaultMaterial(MD_Surface);
		UMaterialInstanceDynamic* MID = UMaterialInstanceDynamic::Create(DefaultMat, this);
		if (MID)
		{
			// Set disc color parameter
			MID->SetVectorParameterValue(TEXT("DiscColor"), DefaultColor);
		}
		return MID;
#endif
	};

	UStaticMesh* Fallback = MakeDiscMesh(DiscUnit);
	auto CreateBody = [&](const TCHAR* Name, UMaterialInstanceDynamic* Material)
	{
		auto* Mesh = NewObject<UStaticMeshComponent>(this, FName(Name));
		Mesh->SetStaticMesh(Fallback);
		Mesh->SetMaterial(0, Material);
		Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Mesh->SetCastShadow(false);
		Mesh->bAffectDistanceFieldLighting = false;
		Mesh->SetupAttachment(GetRootComponent());
		Mesh->RegisterComponent();
		return Mesh;
	};

	SunDiscMaterial = MakeDiscMaterial(TEXT("SunDiscMat"), FLinearColor::White);
	MoonDiscMaterial = MakeDiscMaterial(TEXT("MoonDiscMat"), FLinearColor::White);
	SecondMoonDiscMaterial = MakeDiscMaterial(TEXT("SecondMoonDiscMat"), FLinearColor::White);
	SunDiscMesh = CreateBody(TEXT("SunDiscComp"), SunDiscMaterial);
	MoonDiscMesh = CreateBody(TEXT("MoonDiscComp"), MoonDiscMaterial);
	SecondMoonDiscMesh = CreateBody(TEXT("SecondMoonDiscComp"), SecondMoonDiscMaterial);
	LoadDiscTextures();
}

void AWowSkyManager::LoadDiscTextures()
{
	const auto* WorldManager = Cast<AWowWorldManager>(UGameplayStatics::GetActorOfClass(this, AWowWorldManager::StaticClass()));
	const auto* Mpq = WorldManager ? WorldManager->GetMpqManager() : nullptr;
	if (!Mpq || !Mpq->IsInitialized()) return;
	bDiscTexturesLoaded = true;

	// Use a single shared quad. Alpha in the original BLP defines the outline.
	const float H = DiscUnit * .5f;
	auto* Quad = BuildDomeMesh(this,
		{FVector(0,-H,H), FVector(0,H,H), FVector(0,-H,-H), FVector(0,H,-H)},
		{0,2,1,1,2,3},
		{FVector4f(0,0,1,1), FVector4f(1,0,1,1), FVector4f(0,1,1,1), FVector4f(1,1,1,1)}, true);
	auto Bind = [&](UStaticMeshComponent* Mesh, UMaterialInstanceDynamic* Material, const TCHAR* Name)
	{
		TArray<uint8> Bytes;
		const FString Path = FString::Printf(TEXT("Textures\\%s.blp"), Name);
		if (!Mesh || !Material || !Quad || !Mpq->ReadFile(Path, Bytes)) return;
		auto* Texture = FWowTextureFactory::CreateTexture(FBlpParser::Parse(Bytes), Name, true);
		if (!Texture) return;
		Material->SetTextureParameterValue(TEXT("DiscTexture"), Texture);
		Mesh->SetStaticMesh(Quad);
		UE_LOG(LogWowSky, Log, TEXT("Loaded celestial disc %s %dx%d"), Name, Texture->GetSizeX(), Texture->GetSizeY());
	};
	Bind(SunDiscMesh, SunDiscMaterial, TEXT("sunCenter"));
	Bind(MoonDiscMesh, MoonDiscMaterial, TEXT("moon"));
	Bind(SecondMoonDiscMesh, SecondMoonDiscMaterial, TEXT("moon02"));
}

void AWowSkyManager::UpdateCelestialDiscs(const FVector& CameraPosition)
{
	// DayNight::SetPlanets uses separate paths for the sky sprites and the
	// directional light. Angles here are elevation above the horizon in degrees.
	static constexpr FBodyKey SunAltitude[] = {{330,-10}, {715,85}, {725,85}, {1290,-10}};
	static constexpr FBodyKey MoonAltitude[] = {{0,55}, {5,55}, {240,-10}, {1320,-10}, {1435,55}};
	static constexpr FBodyKey SunScale[] = {{360,2}, {405,1}, {1215,1}, {1260,2}};
	static constexpr FBodyKey MoonScale[] = {{60,1}, {240,1.5}, {1320,1.5}, {1439,1}};
	static constexpr FBodyKey SecondAzimuth[] = {{0,135}, {240,150}, {1320,165}};
	const auto* Pawn = UGameplayStatics::GetPlayerPawn(this, 0);
	const FVector LightPosition = Pawn ? Pawn->GetActorLocation() : CameraPosition;
	const FLinearColor Tint = bHasDbcLights ? BlendZoneColor(LP_SunColor, LightPosition) : GetSunColorFallback();
	const double Minutes = GetTimeOfDay();
	auto Place = [&](UStaticMeshComponent* Mesh, UMaterialInstanceDynamic* Material,
		double Altitude, double Azimuth, double Size, const FLinearColor& Color)
	{
		if (!Mesh) return;
		const FRotator Rotation(Altitude, -Azimuth, 0.);
		const FVector Center = Rotation.Vector() * DiscDistance;
		const double UpperEdge = Center.Z + Rotation.RotateVector(FVector(0, 0, Size * DiscUnit * .5)).Z;
		// Keep the billboard until its last fragment is below the horizon. The
		// material clips and fades each fragment against the camera's XY plane.
		Mesh->SetVisibility(UpperEdge > 0.);
		if (UpperEdge <= 0.) return;
		Mesh->SetWorldLocationAndRotation(CameraPosition + Center, Rotation);
		Mesh->SetWorldScale3D(FVector(Size));
		if (Material) Material->SetVectorParameterValue(TEXT("DiscColor"), Color);
	};
	Place(SunDiscMesh, SunDiscMaterial, BodyCurve(Minutes, SunAltitude), 45., BodyCurve(Minutes, SunScale), Tint);
	Place(MoonDiscMesh, MoonDiscMaterial, BodyCurve(Minutes, MoonAltitude), 45., 1.75 * BodyCurve(Minutes, MoonScale), Tint);
	// The second moon repeats every 1.7 days. Reduce the date before computing
	// the phase so a long-running realm retains sub-minute precision.
	const int32 RenderDay = MapTimeOverride.IsSet() ? 0 : RealmDay;
	const double Cycle = FMath::Fmod((RenderDay % 17) * 1440. + Minutes, 2448.) / 1.7;
	Place(SecondMoonDiscMesh, SecondMoonDiscMaterial, BodyCurve(Cycle, MoonAltitude),
		BodyCurve(Cycle, SecondAzimuth), BodyCurve(Cycle, MoonScale), FLinearColor::White);
}

void AWowSkyManager::UpdateSkyGeometry()
{
	const auto* Camera = UGameplayStatics::GetPlayerCameraManager(this, 0);
	const auto* Pawn = UGameplayStatics::GetPlayerPawn(this, 0);
	const FVector Position = Camera ? Camera->GetCameraLocation() : Pawn ? Pawn->GetActorLocation() : GetActorLocation();
	if (SkydomeMesh) SkydomeMesh->SetWorldLocation(Position);
	if (CloudMesh) CloudMesh->SetWorldLocation(Position);
	UpdateCelestialDiscs(Position);
}

void AWowSkyManager::LoadLightZones(int32 MapId)
{
    if (MapId != CurrentMapId)
    {
        NetherEffect.SetApplication({}, true);
        MistClock.SetApplication({});
    }
#if UE_BUILD_DEVELOPMENT
    if (SkyM2Probe) SkyM2Probe->LeaveMap();
#endif
	CurrentMapId = MapId;
	MapLights.Empty();
	LightReference.Reset();
	OverrideLightParam = 0;

	const FDbcStore& Dbc = FDbcStore::Get();
	MapTimeOverride.Reset();
	const auto* Map = Dbc.Maps().GetById(static_cast<uint32>(MapId));
	if (Map)
	{
		const int32 Minute = Map->TimeOfDayOverride;
		if (Minute != -1) MapTimeOverride = Minute >= 0 && Minute <= 1440 ? Minute : 720.;
	}
	EnvironmentElapsed = .1f; // Apply the new map's bands on the next frame.
	SubjectRefresh = 0.f;
	bLightTablesReady = Dbc.Lights().Num() > 0 && Dbc.LightIntParams().Num() > 0;
	bHasFloatParams = Dbc.LightFloatParams().Num() > 0;
	if (!bLightTablesReady)
	{
		UE_LOG(LogWowSky, Log, TEXT("Light.dbc not loaded, using fallback colors"));
		bHasDbcLights = false;
		return;
	}

	MapLights = Dbc.Lights().GetByMap(static_cast<uint32>(MapId));
	if ((Map || !MapLights.IsEmpty()) && !MapLights.ContainsByPredicate([](const auto* L) { return L->IsGlobal(); }))
	{
		// DayNight::LightLoad also uses record 1 when the map has no rows at all.
		if (const auto* Default = Dbc.Lights().GetById(1)) MapLights.Insert(Default, 0);
	}
	bHasDbcLights = !MapLights.IsEmpty();

	UE_LOG(LogWowSky, Log, TEXT("Loaded %d light zones for map %d"), MapLights.Num(), MapId);
}

void AWowSkyManager::ApplyRealmTime(double Minutes, float MinutesPerSecond, int32 Day)
{
	if (bTimeOverride) return;
	RealmDay = Day;
	TimeOfDay = Minutes;
	TimeSpeed = MinutesPerSecond;
	LastRealmClockTick = FPlatformTime::Seconds();
	EnvironmentElapsed = .1f;
	UE_LOG(LogWowSky, Log, TEXT("Sky synchronized to realm clock: %.2f minutes, speed %.7f"), TimeOfDay, TimeSpeed);
}

void AWowSkyManager::ResetRealmTime()
{
	if (!LastRealmClockTick.IsSet()) return;
	LastRealmClockTick.Reset();
	RealmDay = 0;
	TimeOfDay = GetDefault<AWowSkyManager>()->TimeOfDay;
	TimeSpeed = GetDefault<AWowSkyManager>()->TimeSpeed;
	EnvironmentElapsed = .1f;
}

void AWowSkyManager::FreezeTime(double Minutes, int32 Day)
{
	bTimeOverride = true;
	RealmDay = Day;
	LastRealmClockTick.Reset();
	TimeOfDay = FMath::Clamp(Minutes, 0., 1439.9);
	TimeSpeed = 0;
	EnvironmentElapsed = .1f;
}

void AWowSkyManager::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);

	double ElapsedSeconds = DeltaTime;
	if (LastRealmClockTick.IsSet())
	{
		// Loading screens, pauses and capped frame deltas must not slow the realm clock.
		const double Now = FPlatformTime::Seconds();
		ElapsedSeconds = Now - LastRealmClockTick.GetValue();
		LastRealmClockTick = Now;
	}
	if (TimeSpeed != 0.0f)
	{
		const double Unwrapped = TimeOfDay + TimeSpeed * ElapsedSeconds;
		const int32 ElapsedDays = FMath::FloorToInt(Unwrapped / 1440.);
		RealmDay += ElapsedDays;
		TimeOfDay = Unwrapped - ElapsedDays * 1440.;
	}

	EnvironmentElapsed+=DeltaTime;
	const bool bRefreshEnvironment = EnvironmentElapsed >= .1f;
	if (bRefreshEnvironment)
	{
		// Login creates the sky before WorldManager loads the DBCs. Do not
		// retain the generic white sunlight/ambient/fog for the entire session.
		// Only retry when the synchronous essential tables are actually ready;
		// maps without authored lights should keep their fallback without polling.
		const auto& Dbc=FDbcStore::Get();
		if(!bLightTablesReady && Dbc.Lights().Num()>0 && Dbc.LightIntParams().Num()>0)
			LoadLightZones(CurrentMapId);
		// Deferred MPQ availability only requires a retry for an existing sky.
		if (!bDiscTexturesLoaded && SunDiscMesh) LoadDiscTextures();
	}
	UpdateSunPosition();
	UpdateSkyGeometry();
	if (bRefreshEnvironment)
	{
		// DBC/room work stays bounded at 10 Hz; it must not quantize shadows.
        UpdateScreenEnvironment();
		UpdateLightColors();
		UpdateInteriorUnits(EnvironmentElapsed); EnvironmentElapsed=0;
		UpdateOutdoorWaterLighting(); UpdateSkydome(); UpdateClouds();
	}
    // The final camera can cross the surface in less than a lighting tick.
    if (UpdateFog(bRefreshEnvironment)) UpdateWorldGlow();
    UpdateFilterTime(DeltaTime);
#if UE_BUILD_DEVELOPMENT
    static const bool bSkyM2Probe = FParse::Param(FCommandLine::Get(), TEXT("WowSkyM2Probe"));
    if (bSkyM2Probe)
    {
        if (!SkyM2Probe) SkyM2Probe = MakeShared<FWowSkyM2Probe>(*this);
        SkyM2Probe->Update();
    }
    static const bool bTraceView = FParse::Param(FCommandLine::Get(), TEXT("WowTraceLiquidCamera"));
    if (bTraceView)
    {
        const auto* Camera = UGameplayStatics::GetPlayerCameraManager(this, 0);
        if (Camera)
            UE_LOG(LogWowSky, Log, TEXT("LiquidView frame=%llu time=%.6f z=%.6f type=%u wave=%d refresh=%d"),
                static_cast<unsigned long long>(GFrameCounter), FPlatformTime::Seconds(),
                Camera->GetCameraLocation().Z / FWowCoordinate::SCALE, FogState.CameraLiquidType,
                ScreenEffect.bWave, bRefreshEnvironment);
    }
#endif
}

void AWowSkyManager::UpdateFilterTime(float DeltaTime)
{
    if (ScreenEffect.Filter >= 2)
    {
        auto* Composite = WorldGlowPasses.Last().Get();
        if (ScreenEffect.Filter == 2)
        {
            // Nether advances its blur phase and blend weight before drawing.
            NetherEffect.Advance(DeltaTime);
            ScreenEffect.Age = NetherEffect.GetActiveSeconds();
            ScreenEffect.MotionSeconds = NetherEffect.GetMotionSeconds();
            Composite->SetScalarParameterValue(TEXT("NetherMotionSeconds"), ScreenEffect.MotionSeconds);
            if (const auto* Camera = UGameplayStatics::GetPlayerCameraManager(this, 0))
                Composite->SetScalarParameterValue(TEXT("EffectHeading"), float(FMath::DegreesToRadians(Camera->GetCameraRotation().Yaw)));
        }
        else
        {
            // FogCombine uses the prior fade value, then subtracts the frame delta.
            ScreenEffect.Age = MistClock.GetActiveSeconds();
            MistClock.Advance(DeltaTime);
        }
        Composite->SetScalarParameterValue(TEXT("EffectAge"), ScreenEffect.Age);
    }
    if (ScreenEffect.bWave)
    {
        // The 3174 and 2805 ms cycles coincide every 2967.69 s. Keep the
        // uniform small without restarting the waves when the camera dives.
        constexpr double PeriodSeconds = (3174. * 2805.) / (3. * 1000.);
        float Time = static_cast<float>(FMath::Fmod(GetWorld()->GetRealTimeSeconds(), PeriodSeconds));
#if UE_BUILD_DEVELOPMENT
        if (CaptureWaveTime.IsSet()) Time = CaptureWaveTime.GetValue();
#endif
        WorldGlowPasses.Last()->SetScalarParameterValue(TEXT("WaveTimeSeconds"), Time);
    }
}

FRotator AWowSkyManager::SunRotationForTime(double Minutes)
{
	const double Phase=(Minutes-360.)*(2.*PI/1440.);
	return FRotator(-90.*FMath::Sin(Phase),Minutes/4.+180.,0);
}

float AWowSkyManager::HorizonWeight(float Altitude)
{
	return FMath::SmoothStep(0.f,8.f,Altitude);
}

void AWowSkyManager::UpdateSunPosition()
{
	if (!SunLight) return;

	if (bHasDbcLights)
	{
		// DayNight::SetDirection uses a fixed azimuth and four elevation keys.
		// Their 225-degree world azimuth becomes 135 degrees in UE (Y is east).
		// The visible discs follow a separate path. At night the DBC changes
		// the colour of the same directional light.
		const double HalfDay = FMath::Fmod(GetTimeOfDay(), 720.);
		const double Elevation = FMath::Lerp(20., 37., FMath::Abs(HalfDay - 360.) / 360.);
		SunLight->SetWorldRotation(FRotator(-Elevation, 135., 0.));
		SunLight->SetVisibility(true);
		if (MoonLight) MoonLight->SetVisibility(false);
		return;
	}

	const auto Rotation=SunRotationForTime(GetTimeOfDay());
	SunLight->SetWorldRotation(Rotation);

	// Fade energy before hiding a light. The previous -5-degree switch
	// abruptly removed a still-bright sun and enabled a below-horizon moon.
	const float SunWeight=HorizonWeight(-Rotation.Pitch);
	SunLight->SetIntensity(GetSunIntensityForTime()*SunWeight);
	SunLight->SetVisibility(SunWeight>0);

	if (MoonLight)
	{
		MoonLight->SetWorldRotation(FRotator(-Rotation.Pitch,Rotation.Yaw+180.f,0));
		const float MoonWeight=HorizonWeight(Rotation.Pitch);
		MoonLight->SetIntensity(.5f*MoonWeight);
		MoonLight->SetVisibility(MoonWeight>0);
	}
}

void AWowSkyManager::UpdateLightColors()
{
	if (!SunLight) return;

	if (bHasDbcLights)
	{
		FVector PlayerPos = FVector::ZeroVector;
		if (APawn* Pawn = UGameplayStatics::GetPlayerPawn(this, 0))
		{
			PlayerPos = Pawn->GetActorLocation();
		}

		const FLinearColor DiffuseBand = BlendZoneColor(LP_GlobalDiffuse, PlayerPos);
		OutdoorAmbientBand = BlendZoneColor(LP_GlobalAmbient, PlayerPos);
		const FLinearColor AmbientColor = DecodeLightingBand(OutdoorAmbientBand);
		// Preserve both the ambient floor and the original combined light on a
		// horizontal surface. Other normals interpolate through UE's Lambert term.
		const float SunHeight = FMath::Max(.01f, float(-SunLight->GetForwardVector().Z));
		const FLinearColor GroundBand = (OutdoorAmbientBand + DiffuseBand * SunHeight).GetClamped();
		const FLinearColor GroundLight = DecodeLightingBand(GroundBand);
		const FLinearColor Diffuse = (GroundLight - AmbientColor) / SunHeight;
		const float Intensity = FMath::Max(1.f, Diffuse.GetMax());
		SunLight->SetLightColor(Diffuse / Intensity);
		SunLight->SetIntensity(UE_PI * Intensity);
		// These DBC colours already describe the light reaching the ground.
		// UE's atmospheric-sun path filters that light a second time.
		SunLight->SetAtmosphereSunLight(false);
		// The stock shadow modulates display RGB with a tint derived from one
		// third of ambient. UE attenuates only linear direct light. Match the
		// luminance loss on the ground while keeping ambient in the shadow.
		const float ShadowOpacity = BlendZoneColor(LP_ShadowOpacity, PlayerPos).R;
		const auto ShadowTransmission = FMath::Lerp(FLinearColor::White, OutdoorAmbientBand / 3.f, ShadowOpacity);
		const float ShadedLuma = DecodeLightingBand(GroundBand * ShadowTransmission).GetLuminance();
		const float DirectLuma = (GroundLight - AmbientColor).GetLuminance();
		const float ShadowAmount = DirectLuma > SMALL_NUMBER ? (GroundLight.GetLuminance() - ShadedLuma) / DirectLuma : 0.f;
		SetShadowStrength(*SunLight, FMath::Clamp(ShadowAmount, 0.f, 1.f));

		if (SkyLight)
		{
			SkyLight->SetLightColor(AmbientColor);
			SkyLight->SetIntensity(1.0f);
		}
	}
	else
	{
		SunLight->SetLightColor(GetSunColorFallback());
		SunLight->SetAtmosphereSunLight(true);
		SetShadowStrength(*SunLight, 1.f);

		if (SkyLight)
		{
			SkyLight->SetLightColor(GetSkyColorFallback());
			SkyLight->SetIntensity(FMath::Lerp(.4f, .65f, GetSunIntensityForTime() / 3.14f));
		}
	}
	// High shadow quality supplies the environment shadow map. Adding the ADT
	// mask to that map darkens tree shadows twice.
	if (TerrainLighting)
	{
		static const auto* ShadowQuality = IConsoleManager::Get().FindConsoleVariable(TEXT("sg.ShadowQuality"));
		const bool UseBakedShadows = bHasDbcLights && ShadowQuality && ShadowQuality->GetInt() < 3;
		TerrainLighting->SetScalarParameterValue(TEXT("TerrainUseBakedShadows"), UseBakedShadows ? 1.f : 0.f);
	}
}

namespace
{
float ExponentialFogRate(float AuthoredWidth, float FarClip)
{
    const float Range = FMath::Min(FarClip, 700.f) - 200.f;
    return Range > 0.f ? FMath::Lerp(7.f, 1.5f, FMath::Clamp(AuthoredWidth / Range, 0.f, 1.f)) : 1.5f;
}
}

float AWowSkyManager::GetEffectiveFarClipYards() const
{
    const auto* World = GetWorld();
    const auto* Settings = World ? World->GetSubsystem<UWowRenderSettings>() : nullptr;
    return Settings ? Settings->GetEffectiveViewDistance(CurrentMapId) : WowRenderPolicy::ViewDistanceDefault;
}

AWowSkyManager::FOutdoorFog AWowSkyManager::ResolveOutdoorFog(float DbcEnd, float StartMultiplier, float FarClip, bool bExponential)
{
	// DayNight::CalcColors establishes the falloff before DayNight::UpdateFog
	// clips it to the view distance. The DBC values are in yards by this point.
	const float AuthoredEnd = FMath::Max(DbcEnd, 10.f);
	float End = FMath::Min(AuthoredEnd, FarClip);
	float Multiplier = FMath::Clamp(StartMultiplier, -1.f, 1.f);
	float Rate = 1.f;
	if (bExponential)
	{
		if (AuthoredEnd >= 1000.f / 36.f)
		{
			const float AuthoredWidth = AuthoredEnd * (1.f - Multiplier);
			Rate = ExponentialFogRate(AuthoredWidth, FarClip);
			End = FarClip;
		}
		Multiplier = FMath::Max(0.f, Multiplier);
	}
	return {End * Multiplier, End, Rate};
}

float AWowSkyManager::WorldGlowAt(const FVector& Position, uint32 LiquidLight, bool bUnderwater) const
{
    const auto Strength = [](uint32 ParamID)
    {
        const auto* Row = FDbcStore::Get().LightParams().GetById(ParamID);
        return Row && FMath::IsFinite(Row->Glow) ? Row->Glow : .5f;
    };
    const float Glow = LiquidLight ? Strength(LiquidLight)
        : ResolveLighting(Position).Sample<float>(bUnderwater ? 1 : 0, Strength).Get(.5f);
    // CGWorldFrame::UpdateScreenEffectParams packs the blended strength in
    // vertex alpha. Quantize after blending the zones, never per Light.dbc row.
    return FMath::TruncToInt(FMath::Clamp(Glow, 0.f, 1.f) * 255.f) / 255.f;
}

uint8 AWowSkyManager::ScreenBlur(uint8 Inebriation, bool bUnderwater)
{
    // WorldFrame packs the larger contribution in a single byte.
    const int32 Drunk = FMath::Min<int32>(Inebriation, 100) * 255 / 100;
    return static_cast<uint8>(FMath::Max(Drunk, bUnderwater ? 84 : 0));
}

void AWowSkyManager::UpdateScreenEnvironment()
{
    const FWowScreenEffectApplication Application = QueryScreenEffect.IsBound() ? QueryScreenEffect.Execute() : FWowScreenEffectApplication{};
    const auto& Dbc = FDbcStore::Get();
    const auto* Row = Application.Id ? Dbc.ScreenEffects().GetById(Application.Id) : nullptr;
    EnvironmentEffectId = Row ? Application.Id : 0;
    bNetherFog = Row && Row->Effect == 2;
    const auto* Render = GetWorld()->GetSubsystem<UWowRenderSettings>();
    NetherEffect.SetApplication(bNetherFog ? Application : FWowScreenEffectApplication{}, !Render || Render->bFullScreenEffects);
    MistClock.SetApplication(Row && Row->Effect == 3 ? Application : FWowScreenEffectApplication{});
    OverrideLightParam = 0;
    if (Row && Row->LightParamsID >= 0 && Row->LightParamsID < 8)
    {
        // ScreenEffect.dbc supplies a column of the map's global Light row.
        // DayNight preserves local glow, water opacity and cloud weight.
        for (const auto* Light : MapLights)
        {
            if (!Light->IsGlobal()) continue;
            const uint32 Param = Light->ParamIDs[Row->LightParamsID];
            if (Param && Dbc.LightParams().GetById(Param)) OverrideLightParam = Param;
            break;
        }
    }
    if (Row && !EffectAudio.IsValid())
        EffectAudio = Cast<AWowAudioManager>(UGameplayStatics::GetActorOfClass(this, AWowAudioManager::StaticClass()));
    if (auto* Audio = EffectAudio.Get())
        Audio->SetScreenEffectSounds(Row ? FMath::Max(0, Row->SoundAmbienceID) : 0,
            Row ? FMath::Max(0, Row->ZoneMusicID) : 0);
}

void AWowSkyManager::UpdateWorldGlow()
{
    if (WorldGlowPasses.IsEmpty()) return;
    // The existing ffxGlow option follows r.BloomQuality, including profile
    // restore. The original filter operates on the SDR image after tonemapping.
    static const auto* Bloom = IConsoleManager::Get().FindConsoleVariable(TEXT("r.BloomQuality"));
    // A window can remain in SDR after an HDR request, or move to an SDR
    // monitor. Use the actual scene viewport that will consume this image.
    const auto* Client = GetWorld()->GetGameViewport();
    const auto* Viewport = Client ? Client->Viewport : nullptr;
    const auto* Row = FDbcStore::Get().ScreenEffects().GetById(EnvironmentEffectId);
    const auto* Render = GetWorld()->GetSubsystem<UWowRenderSettings>();
    const int32 Mode = Row ? Row->Effect : 0;
    const bool bEnabled = Mode == 1 ? (!Render || Render->bDeathEffect) :
        Mode == 2 ? (!Render || Render->bNetherEffect) :
        Mode == 3 ? (!Render || Render->bSpecialEffect) : (Bloom && Bloom->GetInt() > 0);
    const bool bHDR = Viewport && Viewport->GetSceneHDREnabled();
    const bool bSDR = WorldColor->bEnabled && !bHDR;
    const bool bFullScreenEffects = !Render || Render->bFullScreenEffects;
    const bool bUseWorldGlow = bSDR && bFullScreenEffects && bEnabled;
    ScreenEffect = {};
    ScreenEffect.ID = EnvironmentEffectId;
    ScreenEffect.LightParam = OverrideLightParam;
    ScreenEffect.bHeightFog = HeightFog != nullptr;
    ScreenEffect.bHDR = bHDR;
    if (bUseWorldGlow)
    {
        if (const APawn* Pawn = UGameplayStatics::GetPlayerPawn(this, 0))
        {
            ScreenEffect.Filter = Mode;
            const bool bUnderwater = FogState.CameraLiquidType != 0;
            const auto* Type = bUnderwater ? FDbcStore::Get().LiquidTypes().GetById(FogState.CameraLiquidType) : nullptr;
            // Camera depth selects the liquid. Local zone spheres follow the player.
            ScreenEffect.Glow = WorldGlowAt(Pawn->GetActorLocation(), Type ? Type->LightID : 0, bUnderwater);
            if (Mode == 0)
            {
                ScreenEffect.Blur = ScreenBlur(QueryInebriation.IsBound() ? QueryInebriation.Execute() : 0, bUnderwater);
                ScreenEffect.bWave = bUnderwater;
            }
        }
    }

    auto& Settings = WorldColor->Settings;
    Settings.bOverride_BloomIntensity = (WorldColor->bEnabled && !bFullScreenEffects) ||
        (bSDR && (bUseWorldGlow || Mode != 0));
    Settings.BloomIntensity = 0.f;
    const bool bActive = ScreenEffect.Filter != 0 || ScreenEffect.Glow > 0.f || ScreenEffect.Blur > 0;
    if (bActive)
    {
        auto* Composite = WorldGlowPasses.Last().Get();
        Composite->SetScalarParameterValue(TEXT("EffectMode"), float(ScreenEffect.Filter));
        if (Row && ScreenEffect.Filter == 3)
        {
            const uint32 Color = uint32(Row->Params[0]);
            Composite->SetScalarParameterValue(TEXT("MistRed"), ((Color >> 16) & 255) / 255.f);
            Composite->SetScalarParameterValue(TEXT("MistGreen"), ((Color >> 8) & 255) / 255.f);
            Composite->SetScalarParameterValue(TEXT("MistBlue"), (Color & 255) / 255.f);
            Composite->SetScalarParameterValue(TEXT("MistOpacity"), (Color >> 24) / 255.f);
            Composite->SetScalarParameterValue(TEXT("MistDecay"), Row->Params[1] / 255.f);
            Composite->SetScalarParameterValue(TEXT("MistDensity"), Row->Params[2] * .01f);
        }
        Composite->SetScalarParameterValue(TEXT("GlowStrength"), ScreenEffect.Glow);
        Composite->SetScalarParameterValue(TEXT("BlurStrength"), ScreenEffect.Blur / 255.f);
        Composite->SetScalarParameterValue(TEXT("WaveStrength"), ScreenEffect.bWave ? 1.f : 0.f);
    }
    if (bActive == bWorldGlowActive) return;
    for (UMaterialInstanceDynamic* Pass : WorldGlowPasses)
    {
        if (bActive) WorldColor->AddOrUpdateBlendable(Pass);
        else Settings.RemoveBlendable(Pass);
    }
    bWorldGlowActive = bActive;
}

bool AWowSkyManager::UpdateFog(bool bRefresh)
{
    const auto* Camera = UGameplayStatics::GetPlayerCameraManager(this, 0);
    if (!LiquidWorld.IsValid())
        LiquidWorld = Cast<AWowWorldManager>(UGameplayStatics::GetActorOfClass(this, AWowWorldManager::StaticClass()));
    const FVector CameraPosition = Camera ? Camera->GetCameraLocation() : FVector::ZeroVector;
    if (!bRefresh && PreviousFogEye.IsSet() && PreviousFogEye.GetValue() == CameraPosition) return false;
    PreviousFogEye = CameraPosition;
    // UE clamps the fog observer to 65,536 cm above the layer and adds
    // the excess height to every ray, even when height falloff is zero.
    // Recenter only this uniform layer on large vertical moves. Keep the
    // start, density and colour from the zone, including during flight.
    if (HeightFog && Camera && HeightFog->FogHeightFalloff == 0.f)
    {
        FVector Origin = HeightFog->GetComponentLocation();
        if (FMath::Abs(CameraPosition.Z - Origin.Z) > 32768.)
        {
            Origin.Z = CameraPosition.Z;
            HeightFog->SetWorldLocation(Origin);
        }
    }
    const auto Liquid = Camera && LiquidWorld.IsValid() ? LiquidWorld->FindLiquidSurface(CameraPosition, true) : TOptional<FWowLiquidSurface>();
    if (!bRefresh && (Liquid ? Liquid->Type : 0) == FogState.CameraLiquidType) return false;
    if (!HeightFog)
    {
        // Camera immersion drives the screen filter even without a height fog component.
        FogState = {};
        FogState.CameraLiquidType = Liquid ? Liquid->Type : 0;
        return true;
    }
    const auto* Type = Liquid ? FDbcStore::Get().LiquidTypes().GetById(Liquid->Type) : nullptr;
    const int32 LightBand = Liquid ? 1 : 0;
    const uint32 LiquidLight = Type ? Type->LightID : 0;
    const float FarClip = GetEffectiveFarClipYards();
    const bool bExponential = CurrentMapId >= 530;

	FLinearColor FogColor;
    float FogEnd = FarClip;
	float FogStartDist = 50000.0f;
	float Density = FogDensity;
	float MaxOpacity = .85f;
    float FogRate = 1.f;
    bool bHasRange = false;

    if (bHasDbcLights || LiquidLight)
    {
        const auto* Pawn = UGameplayStatics::GetPlayerPawn(this, 0);
        const FVector Position = Liquid ? CameraPosition : Pawn ? Pawn->GetActorLocation() : FVector::ZeroVector;
        FogColor = LiquidLight ? DecodeLightingBand(InterpolateDbcColor(LiquidLight, LP_SkyFogColor)) :
            BlendZoneColor(LP_SkyFogColor, Position, LightBand);

		if (bHasFloatParams)
		{
            const float AuthoredEnd = LiquidLight ? InterpolateDbcFloat(LiquidLight, FP_FogDistance) :
                BlendZoneFloat(FP_FogDistance, Position, LightBand);
			if (AuthoredEnd > 0.f)
			{
                const float StartMultiplier = LiquidLight ? InterpolateDbcFloat(LiquidLight, FP_FogStartMultiplier) :
                    BlendZoneFloat(FP_FogStartMultiplier, Position, LightBand);
                const FOutdoorFog Fog = ResolveOutdoorFog(AuthoredEnd, StartMultiplier, FarClip, bExponential);
                FogRate = Fog.Rate;
                bHasRange = true;
                FogEnd = Fog.End;
                FogStartDist = FMath::Max(0.f, Fog.Start) * FWowCoordinate::SCALE;
				// Approximate the legacy linear mode with 95% fog by its authored
				// end. UE's component density is scaled by 1000 before exp2.
				const float OpticalDepth = bExponential ? Fog.Rate : 4.321928f;
				const float Width = FMath::Max(1.f, Fog.End - FMath::Max(Fog.Start, 0.f));
				Density = 1000.f * OpticalDepth / (Width * FWowCoordinate::SCALE);
				MaxOpacity = 1.f;
			}
		}
	}
	else
	{
		FogColor = GetFogColorFallback();
	}

    if (Liquid && Liquid->WmoFog && Type)
    {
        const FWmoFog& Fog = *Liquid->WmoFog;
        const FWmoFogBand& Band = Fog.Underwater;
        const float Weight = (Type->Flags & 0x40) ? 1.f : Liquid->WmoFogWeight;
        const bool bFogEnabledForType = (!(Type->Flags & 0x20) || (Fog.Flags & 0x100)) &&
            (!(Type->Flags & 0x100) || (Fog.Flags & 0x10));
        if (Weight > 0.f && bFogEnabledForType && FMath::IsFinite(Band.End) && Band.End > 0.f && FMath::IsFinite(Band.StartMultiplier))
        {
            // DayNight::ApplyFogSettings clamps the WMO end after computing its start.
            const float AuthoredEnd = FMath::Min(FarClip, Band.End);
            const float Start = FMath::Max(0.f, AuthoredEnd * Band.StartMultiplier);
            const float WmoEnd = FMath::Max(30.f, AuthoredEnd);
            const float End = bExponential ? FarClip : WmoEnd;
            const float OpticalDepth = bExponential ?
                ExponentialFogRate(WmoEnd - Start, FarClip) : 4.321928f;
            FogEnd = FMath::Lerp(FogEnd, End, Weight);
            FogStartDist = FMath::Lerp(FogStartDist, Start * FWowCoordinate::SCALE, Weight);
            const float WmoDensity = 1000.f * OpticalDepth / (FMath::Max(1.f, End - Start) * FWowCoordinate::SCALE);
            Density = FMath::Lerp(Density, WmoDensity, Weight);
            MaxOpacity = FMath::Lerp(MaxOpacity, 1.f, Weight);
            FogColor = FMath::Lerp(FogColor, FLinearColor::FromSRGBColor(Band.Color), Weight);
        }
    }
    if (Liquid && bExponential) Density *= 2.f;
    if (Liquid && Type && Type->MaxDarkenDepth > 0.f)
    {
        const double Depth = (Liquid->Z - CameraPosition.Z) / FWowCoordinate::SCALE;
        const float Shade = 1.f - Type->FogDarkenIntensity * FMath::Clamp(float(Depth / Type->MaxDarkenDepth), 0.f, 1.f);
        FogColor *= FMath::Clamp(Shade, 0.f, 1.f);
    }
    if (bNetherFog)
    {
        FogColor = NetherEffect.GetFogColor();
        FogEnd = 150.f;
        FogStartDist = 105.f * FWowCoordinate::SCALE;
        FogRate = 1.f;
        Density = 1000.f * 4.321928f / (45.f * FWowCoordinate::SCALE);
        MaxOpacity = 1.f;
        bHasRange = true;
    }
    // MapObj uses depth along the view axis and a power of the remaining
    // visibility. Height fog integrates along the ray and mixes linear RGB,
    // lifting dark interiors especially strongly towards the screen edges.
    const bool bInterior = IndoorFog && WorldColor->bEnabled && Camera && !Liquid && bHasRange &&
        FogEnd * FWowCoordinate::SCALE > FogStartDist &&
        UWowWmoAreaComponent::Locate(GetWorld(), CameraPosition, CurrentMapId).bUsesWmoLighting;
    bool bApplyInteriorFog = bInterior;
#if UE_BUILD_DEVELOPMENT
    static const bool bAuditNoIndoorDepthFog = FParse::Param(FCommandLine::Get(), TEXT("WowAuditNoIndoorDepthFog"));
    bApplyInteriorFog &= !bAuditNoIndoorDepthFog;
#endif
    if (bApplyInteriorFog)
    {
        IndoorFog->SetVectorParameterValue(TEXT("FogRange"), FLinearColor(FogStartDist, FogEnd * FWowCoordinate::SCALE, FogRate));
        IndoorFog->SetVectorParameterValue(TEXT("FogRGB"), FogColor);
        if (!FogState.bIndoorDepthFog) WorldColor->AddOrUpdateBlendable(IndoorFog.Get());
    }
    else if (FogState.bIndoorDepthFog) WorldColor->Settings.RemoveBlendable(IndoorFog.Get());
    if (WmoFogParameters)
    {
        const auto* Client = GetWorld()->GetGameViewport();
        const auto* Viewport = Client ? Client->Viewport : nullptr;
        bool bCompensate = bApplyInteriorFog && Viewport && !Viewport->GetSceneHDREnabled() &&
            Client->EngineShowFlags.PostProcessing && Client->EngineShowFlags.PostProcessMaterial;
#if UE_BUILD_DEVELOPMENT
        static const bool bAuditOldFragmentFog = FParse::Param(FCommandLine::Get(), TEXT("WowAuditOldFragmentFog"));
        bCompensate &= !bAuditOldFragmentFog;
#endif
        WmoFogParameters->SetVectorParameterValue(TEXT("IndoorFogRange"),
            FLinearColor(FogStartDist, FogEnd * FWowCoordinate::SCALE, FogRate, bCompensate ? 1.f : 0.f));
        if (bCompensate) WmoFogParameters->SetVectorParameterValue(TEXT("IndoorFogColor"), FogColor);
    }
    FogState = {Liquid ? Liquid->Type : 0, FogStartDist / FWowCoordinate::SCALE, FogEnd, Density, FogColor, bApplyInteriorFog, FogRate};

	HeightFog->SetFogInscatteringColor(FogColor);
	HeightFog->SetFogDensity(bInterior ? 0.f : Density);
	HeightFog->SetFogMaxOpacity(MaxOpacity);
	HeightFog->SetStartDistance(FogStartDist);
    return true;
}

void AWowSkyManager::UpdateSkydome()
{
	if (!SkydomeMaterial) return;

	FLinearColor TopColor, MiddleColor, HorizonColor, Band1Color, SmogColor;

	if (bHasDbcLights)
	{
		FVector PlayerPos = FVector::ZeroVector;
		if (APawn* Pawn = UGameplayStatics::GetPlayerPawn(this, 0))
		{
			PlayerPos = Pawn->GetActorLocation();
		}

		TopColor = BlendZoneColor(LP_SkyTopColor, PlayerPos);
		MiddleColor = BlendZoneColor(LP_SkyMiddleColor, PlayerPos);
		Band1Color = BlendZoneColor(LP_SkyBand1, PlayerPos);
		SmogColor = BlendZoneColor(LP_SkySmogColor, PlayerPos);
		HorizonColor = BlendZoneColor(LP_SkyFogColor, PlayerPos);
	}
	else
	{
		FLinearColor Sky = GetSkyColorFallback();
		FLinearColor Fog = GetFogColorFallback();

		TopColor = Sky;
		MiddleColor = FMath::Lerp(Sky, Fog, 0.3f);
		Band1Color = FMath::Lerp(Sky, Fog, 0.5f);
		SmogColor = FMath::Lerp(Sky, Fog, 0.7f);
		HorizonColor = Fog;
	}

	SkydomeMaterial->SetVectorParameterValue(TEXT("SkyTopColor"), TopColor);
	SkydomeMaterial->SetVectorParameterValue(TEXT("SkyMiddleColor"), MiddleColor);
	SkydomeMaterial->SetVectorParameterValue(TEXT("SkyHorizonColor"), HorizonColor);
	SkydomeMaterial->SetVectorParameterValue(TEXT("SkyBand1Color"), Band1Color);
	SkydomeMaterial->SetVectorParameterValue(TEXT("SkySmogColor"), SmogColor);
}

void AWowSkyManager::UpdateClouds()
{
	if (!CloudMaterial) return;

	float CloudOpacity = 0.3f;

	if (bHasDbcLights && bHasFloatParams)
	{
		FVector PlayerPos = FVector::ZeroVector;
		if (APawn* Pawn = UGameplayStatics::GetPlayerPawn(this, 0))
		{
			PlayerPos = Pawn->GetActorLocation();
		}

		float Density = BlendZoneFloat(FP_CloudDensity, PlayerPos);
		if (Density > 0.0f)
		{
			CloudOpacity = FMath::Clamp(Density, 0.0f, 1.0f);
		}
	}

	// Reduce cloud visibility at night
	float NightFactor = GetSunIntensityForTime() / 3.14f;
	CloudOpacity *= FMath::Lerp(0.15f, 1.0f, NightFactor);

	// Cloud color tinted by sky fog
	FLinearColor CloudColor;
	if (bHasDbcLights)
	{
		FVector PlayerPos = FVector::ZeroVector;
		if (APawn* Pawn = UGameplayStatics::GetPlayerPawn(this, 0))
		{
			PlayerPos = Pawn->GetActorLocation();
		}
		CloudColor = FMath::Lerp(BlendZoneColor(LP_SkyFogColor, PlayerPos), FLinearColor::White, 0.5f);
	}
	else
	{
		CloudColor = FMath::Lerp(GetFogColorFallback(), FLinearColor::White, 0.5f);
	}

	CloudMaterial->SetVectorParameterValue(TEXT("CloudColor"), CloudColor);
	CloudMaterial->SetScalarParameterValue(TEXT("CloudOpacity"), CloudOpacity);
}

// ── DBC Color Interpolation ────────────────────────────────────────────────────

FLinearColor AWowSkyManager::InterpolateDbcColor(uint32 ParamID, ELightProperty Property) const
{
	if (ParamID == 0) return FLinearColor::White;

	const FDbcStore& Dbc = FDbcStore::Get();

	uint32 IntParamID = (ParamID - 1) * 18 + static_cast<uint32>(Property) + 1;
	const FLightIntParamsDbcEntry* Entry = Dbc.LightIntParams().GetById(IntParamID);
	if (!Entry || Entry->EntryCount == 0)
	{
		return FLinearColor::White;
	}

	uint32 DbcTime = static_cast<uint32>(GetTimeOfDay() * 2.0);
	uint32 Count = FMath::Min(Entry->EntryCount, static_cast<uint32>(FLightIntParamsDbcEntry::MaxEntries));

	// Find bracketing entries
	uint32 LowIdx = Count - 1;
	uint32 HighIdx = 0;
	bool bFoundHigh = false;

	for (uint32 i = 0; i < Count; i++)
	{
		if (Entry->Times[i] <= DbcTime)
		{
			LowIdx = i;
		}
		if (!bFoundHigh && Entry->Times[i] > DbcTime)
		{
			HighIdx = i;
			bFoundHigh = true;
		}
	}

	// If no entry found above current time, wrap to first entry (next day)
	if (!bFoundHigh)
	{
		HighIdx = 0;
	}

	auto DecodeColor = [](uint32 Packed) -> FLinearColor
	{
		float B = ((Packed >> 0) & 0xFF) / 255.0f;
		float G = ((Packed >> 8) & 0xFF) / 255.0f;
		float R = ((Packed >> 16) & 0xFF) / 255.0f;
		return FLinearColor(R, G, B);
	};

	FLinearColor LowColor = DecodeColor(Entry->Values[LowIdx]);
	FLinearColor HighColor = DecodeColor(Entry->Values[HighIdx]);

	uint32 LowTime = Entry->Times[LowIdx];
	uint32 HighTime = Entry->Times[HighIdx];

	if (HighTime <= LowTime)
	{
		HighTime += 2880;
		uint32 AdjTime = (DbcTime < LowTime) ? DbcTime + 2880 : DbcTime;
		float Alpha = (HighTime > LowTime) ? static_cast<float>(AdjTime - LowTime) / (HighTime - LowTime) : 0.0f;
		return FMath::Lerp(LowColor, HighColor, FMath::Clamp(Alpha, 0.0f, 1.0f));
	}

	float Alpha = static_cast<float>(DbcTime - LowTime) / FMath::Max(1u, HighTime - LowTime);
	return FMath::Lerp(LowColor, HighColor, FMath::Clamp(Alpha, 0.0f, 1.0f));
}

float AWowSkyManager::InterpolateDbcFloat(uint32 ParamID, ELightFloatProperty Property) const
{
	if (ParamID == 0) return 0.0f;

	const FDbcStore& Dbc = FDbcStore::Get();

	uint32 FloatParamID = (ParamID - 1) * 6 + static_cast<uint32>(Property) + 1;
	const FLightFloatParamsDbcEntry* Entry = Dbc.LightFloatParams().GetById(FloatParamID);
	if (!Entry || Entry->EntryCount == 0)
	{
		return 0.0f;
	}

	uint32 DbcTime = static_cast<uint32>(GetTimeOfDay() * 2.0);
	uint32 Count = FMath::Min(Entry->EntryCount, static_cast<uint32>(FLightFloatParamsDbcEntry::MaxEntries));

	uint32 LowIdx = Count - 1;
	uint32 HighIdx = 0;
	bool bFoundHigh = false;

	for (uint32 i = 0; i < Count; i++)
	{
		if (Entry->Times[i] <= DbcTime)
		{
			LowIdx = i;
		}
		if (!bFoundHigh && Entry->Times[i] > DbcTime)
		{
			HighIdx = i;
			bFoundHigh = true;
		}
	}

	if (!bFoundHigh)
	{
		HighIdx = 0;
	}

	const float Units=Property==FP_FogDistance?1.f/36.f:1.f;
	float LowVal = Entry->Values[LowIdx]*Units;
	float HighVal = Entry->Values[HighIdx]*Units;
	uint32 LowTime = Entry->Times[LowIdx];
	uint32 HighTime = Entry->Times[HighIdx];

	if (HighTime <= LowTime)
	{
		HighTime += 2880;
		uint32 AdjTime = (DbcTime < LowTime) ? DbcTime + 2880 : DbcTime;
		float Alpha = (HighTime > LowTime) ? static_cast<float>(AdjTime - LowTime) / (HighTime - LowTime) : 0.0f;
		return FMath::Lerp(LowVal, HighVal, FMath::Clamp(Alpha, 0.0f, 1.0f));
	}

	float Alpha = static_cast<float>(DbcTime - LowTime) / FMath::Max(1u, HighTime - LowTime);
	return FMath::Lerp(LowVal, HighVal, FMath::Clamp(Alpha, 0.0f, 1.0f));
}

void AWowSkyManager::UpdateOutdoorWaterLighting()
{
	auto* Water = GetWorld()->GetSubsystem<UWowOutdoorWaterSubsystem>();
	if (!Water || !Water->HasWaterMaterials()) return;

	FWowOutdoorWaterLighting Lighting;
	if (bHasDbcLights && SunLight)
	{
		const auto* Pawn = UGameplayStatics::GetPlayerPawn(this, 0);
		const FVector Position = Pawn ? Pawn->GetActorLocation() : FVector::ZeroVector;
		Lighting.OceanShallow = BlendZoneColor(LP_OceanShallow, Position);
		Lighting.OceanDeep = BlendZoneColor(LP_OceanDeep, Position);
		Lighting.RiverShallow = BlendZoneColor(LP_RiverShallow, Position);
		Lighting.RiverDeep = BlendZoneColor(LP_RiverDeep, Position);
		const FVector TowardSun = -SunLight->GetForwardVector();
		const float Incidence = FMath::Clamp(float(TowardSun.Z), 0.f, 1.f);
		Lighting.SurfaceLight = (OutdoorAmbientBand + BlendZoneColor(LP_GlobalDiffuse, Position) * Incidence).GetClamped();
		Lighting.SunSpecular = BlendZoneColor(LP_SunColor, Position);
		Lighting.DirectionToLight = FLinearColor(float(TowardSun.X), float(TowardSun.Y), float(TowardSun.Z), 0.f);
	}
	Water->SetLighting(Lighting);
}

const FWowZoneLighting& AWowSkyManager::ResolveLighting(const FVector& Position) const
{
	const auto* Camera = UGameplayStatics::GetPlayerCameraManager(this, 0);
	const FVector Eye = Camera ? Camera->GetCameraLocation() : Position;
	if (!LightReference.IsSet() || LightReference.GetValue() != Position || LightCamera != Eye)
	{
		ZoneLighting.Resolve(CurrentMapId, MapLights, FWowCoordinate::UEToWow(Eye), FWowCoordinate::UEToWow(Position));
		LightReference = Position;
		LightCamera = Eye;
	}
	return ZoneLighting;
}

#if !UE_BUILD_SHIPPING
FWowSkyboxSelection AWowSkyManager::InspectSkyboxSelection() const
{
    const APawn* Pawn = UGameplayStatics::GetPlayerPawn(this, 0);
    const FVector Position = Pawn ? Pawn->GetActorLocation() : FVector::ZeroVector;
    const FDbcStore& Dbc = FDbcStore::Get();
    return FWowSkyboxSelection::Select(ResolveLighting(Position), 0, OverrideLightParam,
        [&](uint32 Param)
        {
            const auto* Row = Dbc.LightParams().GetById(Param);
            return Row ? Row->SkyboxID : 0u;
        },
        [&](uint32 ID) { return Dbc.LightSkyboxes().GetById(ID); });
}
#endif

FLinearColor AWowSkyManager::BlendZoneColor(ELightProperty Property, const FVector& PlayerPos, int32 LightBand) const
{
	const auto Fallback = [&]()
	{
		switch (Property)
		{
		case LP_SunColor: return GetSunColorFallback();
		case LP_SkyFogColor: return GetFogColorFallback();
		default: return GetSkyColorFallback();
		}
	};
	if (MapLights.IsEmpty()) return Fallback();

	const bool bWaterBand = Property >= LP_OceanShallow && Property <= LP_RiverDeep;
	const auto Sample = [&](uint32 ParamID)
	{
		FLinearColor Value = InterpolateDbcColor(ParamID, Property);
		if (!bWaterBand) return Value;
		if (const auto* Params = FDbcStore::Get().LightParams().GetById(ParamID))
		{
			switch (Property)
			{
			case LP_OceanShallow: Value.A = Params->OceanShallowAlpha; break;
			case LP_OceanDeep: Value.A = Params->OceanDeepAlpha; break;
			case LP_RiverShallow: Value.A = Params->WaterShallowAlpha; break;
			case LP_RiverDeep: Value.A = Params->WaterDeepAlpha; break;
			default: break;
			}
		}
		else if (Property == LP_OceanShallow) Value.A = .75f;
		else if (Property == LP_RiverShallow) Value.A = .5f;
		return Value;
	};
	auto Value = ResolveLighting(PlayerPos).Sample<FLinearColor>(LightBand, Sample);
    if (OverrideLightParam)
    {
        FLinearColor Color = Sample(OverrideLightParam);
        if (bWaterBand && Value.IsSet()) Color.A = Value.GetValue().A;
        Value = Color;
    }
	if (!Value.IsSet()) return Fallback();
	const FLinearColor Result = Value.GetValue();
	// The fog component and the skydome horizon both consume linear RGB.
	return Property == LP_SkyFogColor ? DecodeLightingBand(Result) : Result;
}

float AWowSkyManager::BlendZoneFloat(ELightFloatProperty Property, const FVector& PlayerPos, int32 LightBand) const
{
	if (MapLights.IsEmpty() || !bHasFloatParams) return 0.f;
    if (OverrideLightParam && Property != FP_CloudDensity)
        return InterpolateDbcFloat(OverrideLightParam, Property);
	return ResolveLighting(PlayerPos).Sample<float>(LightBand, [&](uint32 ParamID)
	{
		return InterpolateDbcFloat(ParamID, Property);
	}).Get(0.f);
}

// ── Fallback (hardcoded) color functions ────────────────────────────────────────

FLinearColor AWowSkyManager::GetSunColorFallback() const
{
	const float T = GetTimeOfDay();
	if (T >= 300.0f && T < 420.0f)
	{
		float A = (T - 300.0f) / 120.0f;
		return FMath::Lerp(FLinearColor(0.9f, 0.4f, 0.2f), FLinearColor(1.0f, 0.95f, 0.85f), A);
	}
	else if (T >= 420.0f && T < 1020.0f)
	{
		return FLinearColor(1.0f, 0.95f, 0.85f);
	}
	else if (T >= 1020.0f && T < 1140.0f)
	{
		float A = (T - 1020.0f) / 120.0f;
		return FMath::Lerp(FLinearColor(1.0f, 0.95f, 0.85f), FLinearColor(0.9f, 0.4f, 0.2f), A);
	}
	return FLinearColor(0.3f, 0.35f, 0.5f);
}

float AWowSkyManager::GetSunIntensityForTime() const
{
	const float T = GetTimeOfDay();
	if (T >= 300.0f && T < 420.0f)
	{
		return FMath::Lerp(0.1f, 3.14f, (T - 300.0f) / 120.0f);
	}
	else if (T >= 420.0f && T < 1020.0f)
	{
		return 3.14f;
	}
	else if (T >= 1020.0f && T < 1140.0f)
	{
		return FMath::Lerp(3.14f, 0.1f, (T - 1020.0f) / 120.0f);
	}
	return 0.1f;
}

FLinearColor AWowSkyManager::GetFogColorFallback() const
{
	const float T = GetTimeOfDay();
	if (T >= 300.0f && T < 420.0f)
	{
		float A = (T - 300.0f) / 120.0f;
		return FMath::Lerp(FLinearColor(0.05f, 0.05f, 0.1f), FLinearColor(0.7f, 0.75f, 0.85f), A);
	}
	else if (T >= 420.0f && T < 1020.0f)
	{
		return FLinearColor(0.7f, 0.75f, 0.85f);
	}
	else if (T >= 1020.0f && T < 1140.0f)
	{
		float A = (T - 1020.0f) / 120.0f;
		return FMath::Lerp(FLinearColor(0.7f, 0.75f, 0.85f), FLinearColor(0.05f, 0.05f, 0.1f), A);
	}
	return FLinearColor(0.05f, 0.05f, 0.1f);
}

FLinearColor AWowSkyManager::GetSkyColorFallback() const
{
	const float T = GetTimeOfDay();
	if (T >= 420.0f && T < 1020.0f)
	{
		return FLinearColor(0.4f, 0.6f, 1.0f);
	}
	else if (T >= 300.0f && T < 420.0f)
	{
		float A = (T - 300.0f) / 120.0f;
		return FMath::Lerp(FLinearColor(0.1f, 0.1f, 0.2f), FLinearColor(0.4f, 0.6f, 1.0f), A);
	}
	else if (T >= 1020.0f && T < 1140.0f)
	{
		float A = (T - 1020.0f) / 120.0f;
		return FMath::Lerp(FLinearColor(0.4f, 0.6f, 1.0f), FLinearColor(0.1f, 0.1f, 0.2f), A);
	}
	return FLinearColor(0.1f, 0.1f, 0.2f);
}
