#pragma once

#include "ProceduralMeshComponent.h"
#include "WowItemMotionTrailComponent.generated.h"

class USkeletalMeshComponent;
struct FM2Data;
struct FSpellVisualKitDbcEntry;

struct FWowItemTrailStyle
{
    FLinearColor Color;
    float Seconds = 0.f;

    static TOptional<FWowItemTrailStyle> FromKit(const FSpellVisualKitDbcEntry& Kit);
};

UCLASS()
class UWowItemMotionTrailComponent final : public UProceduralMeshComponent
{
    GENERATED_BODY()

public:
    UWowItemMotionTrailComponent(const FObjectInitializer& ObjectInitializer);
    void Start(USceneComponent& Item, USkeletalMeshComponent& Pose, const FWowItemTrailStyle& Style,
        const FVector& Top, const FVector& Bottom);
    virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* TickFunction) override;

    static bool FindEndpoints(const FM2Data& Model, FVector& Top, FVector& Bottom);
    static float SampleOpacity(float Age, float Opacity);

private:
    struct FEdge { FVector Top, Bottom; float Time; };
    static constexpr int32 MaxEdges = 64;
    static constexpr float FadeSeconds = .3f;
    TWeakObjectPtr<USceneComponent> Source;
    TWeakObjectPtr<USkeletalMeshComponent> SourcePose;
    FName SourceSocket;
    TArray<FEdge> Edges;
    FVector ModelTop = FVector::ZeroVector;
    FVector ModelBottom = FVector::ZeroVector;
    FWowItemTrailStyle Style;
    float Elapsed = 0.f;

    void RenderTrail();
};
