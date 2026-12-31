#pragma once

#include "CoreMinimal.h"
#include "Animation/AnimInstance.h"
#include "WowM2AnimInstance.generated.h"

struct FM2Data;

/** Samples immutable M2 keys at runtime; no editor animation controller or cooked sequence is needed. */
UCLASS(Transient)
class WOWASSETS_API UWowM2AnimInstance : public UAnimInstance
{
    GENERATED_BODY()
public:
    void InitializeModel(TSharedPtr<const FM2Data> InModel);
    bool PlayM2Animation(int32 AnimationId, bool bLooping, float StartProgress = 0.f);
    bool PlayM2MountHover();
#if !UE_BUILD_SHIPPING
    void SetM2MountHoverSeed(int32 Seed) { MountHoverRandom.Initialize(Seed); }
    bool HasM2PoseLayersForAudit() const
    {
        return !BlendFromPose.IsEmpty() || MountHoverBlendTrack != INDEX_NONE ||
            SpellTrackIndex != INDEX_NONE || !KeyBoneLoops.IsEmpty();
    }
#endif
    bool PlayM2GameObjectState(int32 AnimationId, bool bInitial);
    bool HasM2GameObjectReferencePose(int32 AnimationId) const;
    void UseM2ReferencePose();
    bool SetM2KeyBoneLoop(uint64 Owner, int32 KeyBoneId, int32 AnimationId);
    void ClearM2KeyBoneLoop(uint64 Owner);
    int32 GetM2AnimationId() const;
    int32 GetM2VariationId() const;
    /** Original frequency/variationNext selection; the roll is in [0,32767]. */
    static int32 SelectM2Variation(const FM2Data& Data,int32 AnimationId,uint32 Roll);
    /** Reproducible playback for captures and automation, independent of other actors. */
    void SetM2VariationSeed(int32 Seed) { VariationRandom.Initialize(Seed); }
    float GetM2Duration() const;
    float GetM2Time() const { return PlaybackTime; }
    void SetM2MovementSpeed(float Speed, float ModelScale);
    float GetM2PlayRate() const { return PlaybackRate; }
    bool PlayM2SpellAnimation(int32 IntroId, int32 AnimationId, bool bLooping, bool bRestart = true);
    void StopM2SpellAnimation(bool bImmediate = false);
    int32 GetM2SpellAnimationId() const;
    float GetM2SpellTime() const { return SpellTime; }
    float GetM2SpellDuration() const;
    bool IsM2SpellIntro() const { return bSpellIntro; }
    bool IsM2SpellLooping() const { return bSpellLoop && !bSpellFadingOut; }
    bool HasM2SpellAnimation() const { return SpellTrackIndex != INDEX_NONE; }
    int32 GetSpellTorsoBoneCount() const;
    void SampleLocalPose(TArray<FTransform>& OutPose) const;
    /** Authored portrait cameras frame the first Stand pose, which can differ from the bind pose. */
    const TArray<FTransform>& GetPortraitStandPose();
    virtual void NativeUpdateAnimation(float DeltaSeconds) override;

protected:
    virtual FAnimInstanceProxy* CreateAnimInstanceProxy() override;
    virtual void DestroyAnimInstanceProxy(FAnimInstanceProxy* InProxy) override;

private:
    TSharedPtr<const FM2Data> Model;
    TArray<FTransform> ReferencePose;
    TArray<FTransform> PortraitStandPose;
    TArray<int32> ModelBoneIndices;
    TArray<FTransform> BlendFromPose;
    int32 TrackIndex = INDEX_NONE;
    int32 ReferenceSequenceIndex = INDEX_NONE;
    float PlaybackTime = 0;
    double GlobalTimeMs = 0;
    float PlaybackRate = 1;
    float BlendElapsed = 0;
    bool bLoop = true;
    FRandomStream VariationRandom;
    FRandomStream MountHoverRandom;
    bool bMountHover = false;
    bool bMountHoverReselect = false;
    double MountHoverElapsed = 0.0;
    double MountHoverCycleLength = 0.0;
    double MountHoverHoldAfterBoundary = -1.0;
    int32 MountHoverBlendTrack = INDEX_NONE;
    float MountHoverBlendRate = 1.f;
    double MountHoverBlendHoldAfter = -1.0;
    float PrimaryBlendDuration = BlendDuration;
    int32 SpellTrackIndex = INDEX_NONE, SpellNextTrackIndex = INDEX_NONE;
    float SpellTime = 0, SpellBlendElapsed = 0, SpellFadeElapsed = 0, SpellLowerBodyWeight = 0;
    bool bSpellLoop = false, bSpellNextLoop = false, bSpellIntro = false, bSpellFadingOut = false;
    TArray<bool> SpellTorsoMask;
    TArray<FTransform> SpellBlendFromPose;
    struct FKeyBoneLoop
    {
        uint64 Owner = 0;
        int32 KeyBoneId = INDEX_NONE, Clip = INDEX_NONE;
        float Time = 0.f;
        TArray<bool> Bones;
    };
    TArray<FKeyBoneLoop> KeyBoneLoops;
    int32 FindClip(int32 AnimationId) const;
    int32 FindReferencePoseSequence(int32 AnimationId) const;
    void SetPrimaryClip(int32 Clip, int32 ReferenceSequence, bool bLooping, float StartProgress, bool bBlend = true);
    TArray<bool> GetBoneSubtreeMask(int32 RootBone) const;
    void SampleClip(int32 Clip, float Time, TArray<FTransform>& OutPose, bool UseGlobalClock=true) const;
    void BeginMountHoverCycle(int32 Clip);
    void AdvanceMountHover(float DeltaSeconds);
    void AdvancePrimaryBlend(float DeltaSeconds);
    void UpdateSpellAnimation(float DeltaSeconds);
    static constexpr float BlendDuration = 0.12f;
};
