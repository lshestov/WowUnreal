#pragma once
#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "WowM2LightSubsystem.generated.h"

class FMpqManager;
class FWowAssetCache;
class USceneComponent;
class UPointLightComponent;
class UInstancedStaticMeshComponent;
class UWowM2EmitterComponent;
struct FM2Data;
struct FWowWmoPropLight;

/** Streams WMO M2 props and renders bounded local lights for ADT and WMO models. */
UCLASS()
class WOWWORLD_API UWowM2LightSubsystem : public UTickableWorldSubsystem
{
    GENERATED_BODY()
public:
    uint32 RegisterModel(USceneComponent* Anchor,TSharedPtr<const FM2Data> Model,const FTransform& Local=FTransform::Identity);
    void RegisterWorldEmitters(USceneComponent* Anchor,TSharedPtr<const FM2Data> Model,const FString& Path,FMpqManager* Mpq,FWowAssetCache* Cache);
    void QueueWmoModel(USceneComponent* Anchor,const FString& Path,const FTransform& Local,FMpqManager* Mpq,FWowAssetCache* Cache,TSharedPtr<FWowWmoPropLight> PropLight);
    void RemoveModel(uint32 Id);
    virtual void Tick(float DeltaTime) override;
    virtual TStatId GetStatId() const override {RETURN_QUICK_DECLARE_CYCLE_STAT(UWowM2LightSubsystem,STATGROUP_Tickables);}
    virtual void Deinitialize() override;
    int32 GetSourceCount() const {return Sources.Num();}
    int32 GetActiveCount() const {return Active.Num();}
    int32 GetPendingCount() const {return PendingCount;}
    double GetTickMilliseconds() const {return TickMilliseconds;}
    double GetMaxLoadMilliseconds() const {return MaxLoadMilliseconds;}
private:
    struct FSource
    {
        TWeakObjectPtr<USceneComponent> Anchor;
        TSharedPtr<const FM2Data> Model;
        FTransform Local;
        float Started=0;
    };
    struct FPending
    {
        TWeakObjectPtr<USceneComponent> Anchor;
        FString Path;
        FTransform Local;
        FVector Position=FVector::ZeroVector;
        FMpqManager* Mpq=nullptr;
        FWowAssetCache* Cache=nullptr;
        TSharedPtr<FWowWmoPropLight> PropLight;
    };
    struct FWmoModelVisibility
    {
        FBox LocalBounds = FBox(ForceInit);
        bool bHasSpatialEffects = false;
    };
    struct FWmoVisualBands {TWeakObjectPtr<UInstancedStaticMeshComponent> Band[5];};
    struct FActive {TWeakObjectPtr<UPointLightComponent> Light; uint32 Source=0; int32 Index=0;};
    struct FWmoEmitter
    {
        FPending Placement;
        TSharedPtr<const FM2Data> Model;
        TWeakObjectPtr<USceneComponent> VisibilityComponent;
        TWeakObjectPtr<UWowM2EmitterComponent> Effect;
        bool bUnsupported=false;
    };
    TMap<uint32,FSource> Sources;
    TMap<FIntPoint,TArray<FPending>> Pending;
    int32 PendingCount=0;
    TMap<TWeakObjectPtr<USceneComponent>,FTransform> PendingScanAnchors;
    FVector PendingMissFocus = FVector::ZeroVector;
    float PendingMissDetail = 1.f;
    bool bHasPendingMiss = false;
    TMap<FString,FWmoModelVisibility> WmoModelVisibility;
    TMap<TWeakObjectPtr<USceneComponent>,TMap<FString,FWmoVisualBands>> WmoVisuals;
    TArray<FWmoEmitter> WmoEmitters;
    TMap<uint64,FActive> Active;
    uint32 NextId=1;
    float SelectionTimer=0;
    float PruneTimer=0;
    double TickMilliseconds=0,MaxLoadMilliseconds=0;
    bool CanReusePendingMiss(const FVector& Focus, float Detail) const;
    void ProcessPending(const FVector& Focus);
    TArray<int32> SelectWmoEmitters(const FVector& Focus) const;
    void UpdateWmoEmitters(const FVector& Focus);
#if WITH_DEV_AUTOMATION_TESTS
    friend class FWowWmoEmitterSelectionTest;
    friend class FWowWmoPropDistanceTest;
    friend class FWowWmoPendingSweepTest;
#endif
};
