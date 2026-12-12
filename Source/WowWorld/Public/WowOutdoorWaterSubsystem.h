#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "WowOutdoorWaterSubsystem.generated.h"

class AWowWorldManager;
class UMaterialInterface;
class UMaterialInstanceDynamic;
class UTexture2D;
struct FLiquidTypeDbcEntry;

struct FWowOutdoorWaterLighting
{
    // The Wrath liquid shader combines the authored colors in display space.
    FLinearColor RiverShallow = FLinearColor(.235f, .341f, .366f, .5f);
    FLinearColor RiverDeep = FLinearColor(.200f, .305f, .358f, 1.f);
    FLinearColor OceanShallow = FLinearColor(.235f, .341f, .366f, .75f);
    FLinearColor OceanDeep = FLinearColor(.200f, .305f, .358f, 1.f);
    FLinearColor SurfaceLight = FLinearColor::White;
    FLinearColor SunSpecular = FLinearColor::Black;
    FLinearColor DirectionToLight = FLinearColor(0.f, 0.f, 1.f, 0.f);
};

USTRUCT()
struct FWowOutdoorWaterSequence
{
    GENERATED_BODY()

    UPROPERTY(Transient)
    TArray<TObjectPtr<UTexture2D>> Frames;

    int32 NextFrame = 0;
    int32 FirstAvailableFrame = INDEX_NONE;
    int32 LoadedFrames = 0;
    int32 FrameCount = 0;
    double MaxLoadMilliseconds = 0.0;
};

USTRUCT()
struct FWowOutdoorWaterInstance
{
    GENERATED_BODY()

    UPROPERTY(Transient)
    TObjectPtr<UMaterialInstanceDynamic> Material;

    FString FramePattern;
    uint32 PeriodMs = 0;
    int32 CurrentFrame = INDEX_NONE;
    bool bOcean = false;
    bool bDiffuseSequence = false;
    bool bCloudFallback = false;
};

/** Shares the live liquid material per world and DBC type across streamed ADT meshes. */
UCLASS()
class WOWWORLD_API UWowOutdoorWaterSubsystem : public UTickableWorldSubsystem
{
    GENERATED_BODY()

public:
    virtual void Initialize(FSubsystemCollectionBase& Collection) override;
    virtual void Tick(float DeltaSeconds) override;
    virtual TStatId GetStatId() const override { RETURN_QUICK_DECLARE_CYCLE_STAT(UWowOutdoorWaterSubsystem, STATGROUP_Tickables); }

    UMaterialInterface* GetMaterial(uint16 LiquidId, const FLiquidTypeDbcEntry* Type);
    bool HasWaterMaterials() const { return !Instances.IsEmpty(); }
    void SetLighting(const FWowOutdoorWaterLighting& NewLighting);

    // The native probe can freeze the animation clock independently of daylight.
    void SetVerificationElapsed(double Seconds);
    int32 GetFrameNumber(uint16 LiquidType) const;
    static int32 SelectFrame(double ElapsedSeconds, uint32 PeriodMs, int32 FrameCount);
    static float DepthCoordinate(uint8 Depth, uint32 DepthTable);

private:
    void LoadNextFrame();
    void RefreshFrames();
    void ApplyLighting(FWowOutdoorWaterInstance& Instance) const;

    UPROPERTY(Transient)
    TMap<FString, FWowOutdoorWaterSequence> Sequences;

    UPROPERTY(Transient)
    TMap<uint16, FWowOutdoorWaterInstance> Instances;

    TWeakObjectPtr<AWowWorldManager> WorldManager;
    TOptional<double> VerificationElapsed;
    double EpochSeconds = 0.0;
    FWowOutdoorWaterLighting Lighting;
};
