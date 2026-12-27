#pragma once
#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "WowZoneLighting.h"
#include "WowNetherEffectState.h"
#include "WowSkyManager.generated.h"

class AWowWorldManager;
class FWowSkyM2Probe;
class AWowAudioManager;
class UDirectionalLightComponent;
class USkyAtmosphereComponent;
class USkyLightComponent;
class UExponentialHeightFogComponent;
class UStaticMeshComponent;
class UMaterialInstanceDynamic;
class UPostProcessComponent;
class UMaterialParameterCollection;
class UMaterialParameterCollectionInstance;
struct FLightDbcEntry;
struct FWowSkyboxSelection;

/**
 * Manages time-of-day sky rendering with sun/moon positioning,
 * sky gradient colors, fog, and clouds driven by Light.dbc data with zone blending.
 */
UCLASS()
class WOWWORLD_API AWowSkyManager : public AActor
{
	friend class FLightingDataLifecycle;
	friend class FLightingSubjectBudget;
	GENERATED_BODY()
public:
	AWowSkyManager();
	virtual void BeginPlay() override;
	virtual void Tick(float DeltaTime) override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;

	/** Realm time in minutes (0-1440, where 720 = noon) */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "WoW|Sky")
	double TimeOfDay = 600.0; // 10:00 AM; preserve sub-frame realtime increments.

	/** Game minutes per real second: 0 frozen, 1/60 realtime, 1 a 24-minute cycle. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "WoW|Sky")
	float TimeSpeed = 1.0f/60.0f;

	/** Enable fog */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "WoW|Sky")
	bool bFogEnabled = true;

	/** Fog density (fallback when LightFloatParams not loaded) */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "WoW|Sky")
	float FogDensity = 0.002f;

	/** Current map ID for Light.dbc lookups */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "WoW|Sky")
	int32 CurrentMapId = 0;

	double GetTimeOfDay() const { return MapTimeOverride.Get(TimeOfDay); }
	FLinearColor GetObjectHighlightTint() const
	{
		// Global ambient in LightIntBand is encoded RGB. Emissive inputs in UE are linear.
		return bHasDbcLights ? FLinearColor::FromSRGBColor(OutdoorAmbientBand.ToFColor(false)) : GetSkyColorFallback();
	}
	void ApplyRealmTime(double Minutes, float MinutesPerSecond, int32 Day = 0);
	void ResetRealmTime();
	void FreezeTime(double Minutes, int32 Day = 0);
	static FRotator SunRotationForTime(double Minutes);
	static float HorizonWeight(float Altitude);

    struct FFogState
    {
        uint32 CameraLiquidType = 0;
        float StartYards = 0.f;
        float EndYards = 0.f;
        float Density = 0.f;
        FLinearColor Color = FLinearColor::Black;
        bool bIndoorDepthFog = false;
        float Rate = 1.f;
    };
    const FFogState& GetFogState() const { return FogState; }
#if !UE_BUILD_SHIPPING
    FWowSkyboxSelection InspectSkyboxSelection() const;
    bool IsProbeLightingNpc(const AActor* Subject) const
    {
        return LightingSubjects.ContainsByPredicate([Subject](const auto& Entry) { return Entry.Get() == Subject; });
    }
    int32 GetProbeLightingNpcCount() const { return LightingSubjects.Num(); }
    bool HasProbeLightingPlayer() const { return LitPlayer.IsValid(); }
#endif
    TDelegate<uint8()> QueryInebriation;
    TDelegate<FWowScreenEffectApplication()> QueryScreenEffect;
    struct FWorldScreenEffect
    {
        float Glow = 0.f;
        uint8 Blur = 0;
        bool bWave = false;
        uint32 ID = 0;
        uint32 LightParam = 0;
        int32 Filter = 0;
        float Age = 0.f;
        float MotionSeconds = 0.f;
        bool bHeightFog = false;
        bool bHDR = false;
    };
    const FWorldScreenEffect& GetScreenEffect() const { return ScreenEffect; }
#if UE_BUILD_DEVELOPMENT
    TOptional<float> CaptureWaveTime;
#endif
    float GetEffectiveFarClipYards() const;

	/** Load light zones from Light.dbc for the given map */
	void LoadLightZones(int32 MapId);

private:
#if UE_BUILD_DEVELOPMENT
    friend class FWowSkyM2Probe;
    TSharedPtr<FWowSkyM2Probe> SkyM2Probe;
#endif
	int32 RealmDay = 0;
	TOptional<double> MapTimeOverride;
	bool bDiscTexturesLoaded = false;
	void LoadDiscTextures();
	TOptional<double> LastRealmClockTick;
	bool bTimeOverride = false;
	float EnvironmentElapsed=.1f;
	TArray<TWeakObjectPtr<AActor>> LightingSubjects;
	TWeakObjectPtr<APawn> LitPlayer;
	int32 LightingCursor=0;
	float SubjectRefresh=0;
	float CharacterAmbientScale = 1.f;
	float TargetCharacterAmbientScale = 1.f;
	FLinearColor OutdoorAmbientBand = FLinearColor::Black;
	// The per-world instance keeps a weak reference to its collection.
	UPROPERTY(Transient)
	TObjectPtr<UMaterialParameterCollection> TerrainLightingCollection;
	UPROPERTY()
	TObjectPtr<UMaterialParameterCollectionInstance> TerrainLighting;
    UPROPERTY(Transient)
    TObjectPtr<UMaterialParameterCollection> WmoFogCollection;
    UPROPERTY(Transient)
    TObjectPtr<UMaterialParameterCollectionInstance> WmoFogParameters;
	UPROPERTY()
	TObjectPtr<UPostProcessComponent> WorldColor;
	void UpdateInteriorUnits(float DeltaTime);
	UPROPERTY()
	TObjectPtr<UDirectionalLightComponent> SunLight;

	UPROPERTY()
	TObjectPtr<UDirectionalLightComponent> MoonLight;

	UPROPERTY()
	TObjectPtr<USkyAtmosphereComponent> SkyAtmosphere;

	UPROPERTY()
	TObjectPtr<USkyLightComponent> SkyLight;

	UPROPERTY()
	TObjectPtr<UExponentialHeightFogComponent> HeightFog;

    UPROPERTY(Transient)
    TObjectPtr<UMaterialInstanceDynamic> IndoorFog;

    UPROPERTY(Transient)
    TArray<TObjectPtr<UMaterialInstanceDynamic>> WorldGlowPasses;
    bool bWorldGlowActive = false;
    FWorldScreenEffect ScreenEffect;
    TWeakObjectPtr<AWowAudioManager> EffectAudio;
    uint32 EnvironmentEffectId = 0;
    uint32 OverrideLightParam = 0;
    bool bNetherFog = false;
    FWowNetherEffectState NetherEffect;
    FWowScreenEffectClock MistClock;
    void UpdateScreenEnvironment();
    void UpdateFilterTime(float DeltaTime);
    static uint8 ScreenBlur(uint8 Inebriation, bool bUnderwater);
    float WorldGlowAt(const FVector& Position, uint32 LiquidLight, bool bUnderwater) const;
    void UpdateWorldGlow();

	/** Skydome mesh for gradient band rendering */
	UPROPERTY()
	TObjectPtr<UStaticMeshComponent> SkydomeMesh;

	/** Cloud plane mesh */
	UPROPERTY()
	TObjectPtr<UStaticMeshComponent> CloudMesh;

	/** Dynamic material for skydome gradient */
	UPROPERTY()
	TObjectPtr<UMaterialInstanceDynamic> SkydomeMaterial;

	/** Dynamic material for cloud layer */
	UPROPERTY()
	TObjectPtr<UMaterialInstanceDynamic> CloudMaterial;

	/** Sun disc billboard */
	UPROPERTY()
	TObjectPtr<UStaticMeshComponent> SunDiscMesh;

	/** Moon disc billboard */
	UPROPERTY()
	TObjectPtr<UStaticMeshComponent> MoonDiscMesh;

	/** Dynamic material for sun disc */
	UPROPERTY()
	TObjectPtr<UMaterialInstanceDynamic> SunDiscMaterial;

	/** Dynamic material for moon disc */
	UPROPERTY()
	TObjectPtr<UMaterialInstanceDynamic> MoonDiscMaterial;

	UPROPERTY()
	TObjectPtr<UStaticMeshComponent> SecondMoonDiscMesh;

	UPROPERTY()
	TObjectPtr<UMaterialInstanceDynamic> SecondMoonDiscMaterial;

	/** Cached light zone entries for the current map */
	TArray<const FLightDbcEntry*> MapLights;
	mutable FWowZoneLighting ZoneLighting;
	mutable TOptional<FVector> LightReference;
	mutable FVector LightCamera = FVector::ZeroVector;
	const FWowZoneLighting& ResolveLighting(const FVector& Position) const;

	/** Whether we have DBC-driven light data loaded */
	bool bHasDbcLights = false;

	/** Sky can begin play before the world manager loads the essential DBCs. */
	bool bLightTablesReady = false;

	/** Whether LightFloatParams loaded */
	bool bHasFloatParams = false;

	// ── Light property indices in LightIntParams ──
	// Each Light.dbc paramID maps to 18 sequential LightIntParams rows
	enum ELightProperty : uint8
	{
		LP_GlobalDiffuse = 0,
		LP_GlobalAmbient = 1,
		LP_SkyTopColor = 2,
		LP_SkyMiddleColor = 3,
		LP_SkyBand1 = 4,
		LP_SkyBand2 = 5,
		LP_SkySmogColor = 6,
		LP_SkyFogColor = 7,
		LP_ShadowOpacity = 8,
		LP_SunColor = 9,
		LP_OceanShallow = 14,
		LP_OceanDeep = 15,
		LP_RiverShallow = 16,
		LP_RiverDeep = 17,
		LP_MAX = 18
	};

	// Float param property indices (LightFloatParams rows per paramID)
	enum ELightFloatProperty : uint8
	{
		FP_FogDistance = 0,
		FP_FogStartMultiplier = 1,
		FP_CelestialGlowThrough = 2,
		FP_CloudDensity = 3,
		FP_MAX = 6
	};

	/** Interpolate a LightIntParams color band at the current time */
	FLinearColor InterpolateDbcColor(uint32 ParamID, ELightProperty Property) const;

	/** Interpolate a LightFloatParams value at the current time */
	float InterpolateDbcFloat(uint32 ParamID, ELightFloatProperty Property) const;

	/** Blend colors from all nearby light zones weighted by distance */
	FLinearColor BlendZoneColor(ELightProperty Property, const FVector& PlayerPos, int32 LightBand = 0) const;

	/** Blend float params from all nearby light zones */
	float BlendZoneFloat(ELightFloatProperty Property, const FVector& PlayerPos, int32 LightBand = 0) const;

	/** Update sun/moon position based on time */
	void UpdateSunPosition();

	/** Update lighting colors based on time */
	void UpdateLightColors();
	void UpdateOutdoorWaterLighting();

	/** Update fog based on time */
    bool UpdateFog(bool bRefresh = true);
    TOptional<FVector> PreviousFogEye;
    TWeakObjectPtr<AWowWorldManager> LiquidWorld;
    FFogState FogState;
	struct FOutdoorFog
	{
		float Start;
		float End;
		float Rate;
	};
	static FOutdoorFog ResolveOutdoorFog(float DbcEnd, float StartMultiplier, float FarClip, bool bExponential);

	/** Update skydome gradient colors */
	void UpdateSkydome();

	/** Update cloud layer */
	void UpdateClouds();

	/** Create the skydome hemisphere mesh */
	void CreateSkydomeMesh();

	/** Create the cloud plane mesh */
	void CreateCloudMesh();

	/** Create sun/moon disc billboards */
	void CreateCelestialDiscs();

	/** Update sun/moon disc positions and visibility */
	void UpdateCelestialDiscs(const FVector& CameraPosition);
	/** Keep every sky layer centered on the current view. */
	void UpdateSkyGeometry();

	/** Fallback interpolation (used when DBC data not available) */
	FLinearColor GetSkyColorFallback() const;
	FLinearColor GetFogColorFallback() const;
	FLinearColor GetSunColorFallback() const;
	float GetSunIntensityForTime() const;
};
