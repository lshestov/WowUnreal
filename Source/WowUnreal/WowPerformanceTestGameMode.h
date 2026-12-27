#pragma once
#include "CoreMinimal.h"
#include "WowTestGameMode.h"
#include "Dom/JsonObject.h"
#include "WowPerformanceTestGameMode.generated.h"

class AWowSkyManager;
class UWowM2EmitterComponent;
class UInstancedStaticMeshComponent;

/** Replays real MPQ streaming routes. No accounts, network or substitute geometry. */
UCLASS()
class WOWUNREAL_API AWowPerformanceTestGameMode : public AWowTestGameMode
{
    GENERATED_BODY()
public:
    AWowPerformanceTestGameMode();
    virtual void Tick(float DeltaSeconds) override;
protected:
    virtual void SetupTestScene(UWorld* World, AWowWorldManager* WorldManager) override;
    virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
private:
    UPROPERTY() TObjectPtr<AWowSkyManager> Sky;
    UPROPERTY() TObjectPtr<UWowM2EmitterComponent> GraphicsEffect;
    UPROPERTY() TObjectPtr<UInstancedStaticMeshComponent> AdditiveAuditGrid;
    TArray<TSharedPtr<FJsonValue>> Steps, Results;
    TArray<TSharedPtr<FJsonValue>> MotionSamples;
    TOptional<double> MotionStartedAt;
    int32 MotionFrameCount = 0;
    bool bTestFovLocked = false;
    TMap<FString,TArray<double>> Ordinary, Capture;
    FString Output, Frames;
    int32 Index=-1, DiagnosticFrames=0;
    double Started=0, Previous=0, PhaseStarted=0, IdleSince=0, ShotAt=0;
    double InitialSetupFinished = 0;
    double GameFrameBegan = 0;
    double LastGameFrameEnded = 0;
    uint64 BeganGameFrame = 0;
    TOptional<uint64> PreviousSampleFrame;
    bool Finished=false, ShotRequested=false;
    bool DiagnosticCollected=false;
    int32 GarbageCollections=0;
    double BeforeCollectMiB=0;
    FVector From=FVector::ZeroVector, To=FVector::ZeroVector, Target=FVector::ZeroVector;
    void MarkGameFrameBegin();
    void MarkGameFrameEnd();
    void StartStep();
    TSharedPtr<FJsonObject> Snapshot() const;
    void Finish(bool Passed,const FString& Reason=FString());
};
