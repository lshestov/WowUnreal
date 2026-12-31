#include "WowM2AnimInstance.h"
#include "WowSkeletalMeshBuilder.h"
#include "Formats/M2Types.h"
#include "Coord/WowCoordinate.h"
#include "Animation/AnimInstanceProxy.h"
#include "Animation/AnimNodeBase.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"

namespace
{
constexpr int32 MountHoverAnimation = 41; // 12340 ANIM_SWIM_IDLE is also the flying mount's stationary clip.
constexpr uint32 PlayOnce = 0x1;
constexpr uint32 HoldSecondaryAtEnd = 0x80;

template<typename T, typename Interpolate>
T SampleKeys(const TArray<uint32>& Times, const TArray<T>& Values, double TimeMs,
    const T& Default, Interpolate Lerp)
{
    const int32 Count = FMath::Min(Times.Num(), Values.Num());
    if (Count == 0) return Default;
    if (Count == 1 || TimeMs <= Times[0]) return Values[0];
    if (TimeMs >= Times[Count - 1]) return Values[Count - 1];
    int32 Low = 0, High = Count - 1;
    while (High - Low > 1)
    {
        const int32 Mid = (Low + High) / 2;
        if (Times[Mid] <= TimeMs) Low = Mid; else High = Mid;
    }
    const double Span = double(Times[High]) - Times[Low];
    return Lerp(Values[Low], Values[High], Span > 0 ? (TimeMs - Times[Low]) / Span : 0.0);
}

// Sampling and UObject access happen on the game thread. Workers only consume
// this frame's copied local transforms, never the controller or M2 cache.
struct FWowM2AnimProxy : FAnimInstanceProxy
{
    explicit FWowM2AnimProxy(UAnimInstance* Instance) : FAnimInstanceProxy(Instance) {}
    TArray<FTransform> LocalPose;
    virtual void PreEvaluateAnimation(UAnimInstance* Instance) override
    {
        FAnimInstanceProxy::PreEvaluateAnimation(Instance);
        CastChecked<UWowM2AnimInstance>(Instance)->SampleLocalPose(LocalPose);
    }
    virtual bool Evaluate(FPoseContext& Output) override
    {
        Output.ResetToRefPose();
        for (const FCompactPoseBoneIndex Bone : Output.Pose.ForEachBoneIndex())
        {
            const int32 MeshBone = Output.Pose.GetBoneContainer().MakeMeshPoseIndex(Bone).GetInt();
            if (LocalPose.IsValidIndex(MeshBone)) Output.Pose[Bone] = LocalPose[MeshBone];
        }
        return true;
    }
};
}

void UWowM2AnimInstance::InitializeModel(TSharedPtr<const FM2Data> InModel)
{
    Model = MoveTemp(InModel);
    VariationRandom.GenerateNewSeed();
    MountHoverRandom.Initialize(VariationRandom.GetInitialSeed());
    bMountHover = false;
    MountHoverBlendTrack = INDEX_NONE;
    PrimaryBlendDuration = BlendDuration;
    TrackIndex = INDEX_NONE;
    ReferenceSequenceIndex = INDEX_NONE;
    GlobalTimeMs = 0;
    ReferencePose.Reset();
    PortraitStandPose.Reset();
    ModelBoneIndices.Reset();
    BlendFromPose.Reset();
    KeyBoneLoops.Reset();
    StopM2SpellAnimation(true);
    SpellTorsoMask.Reset();
    const auto* Mesh = GetSkelMeshComponent() ? GetSkelMeshComponent()->GetSkeletalMeshAsset() : nullptr;
    if (!Mesh || !Model) return;
    const auto& Ref = Mesh->GetRefSkeleton();
    ReferencePose = Ref.GetRefBonePose();
    ModelBoneIndices.Init(INDEX_NONE, ReferencePose.Num());
    for (int32 Bone = 0; Bone < Model->Bones.Num(); ++Bone)
    {
        const int32 MeshBone = Ref.FindBoneIndex(FWowSkeletalMeshBuilder::GetBoneName(Bone));
        if (ModelBoneIndices.IsValidIndex(MeshBone)) ModelBoneIndices[MeshBone] = Bone;
    }
    // The original unit renderer selects torso keybone 4, then head keybone 6.
    int32 Torso=Model->Bones.IndexOfByPredicate([](const auto& B){return B.KeyBoneId==4;});
    if(Torso==INDEX_NONE) Torso=Model->Bones.IndexOfByPredicate([](const auto& B){return B.KeyBoneId==6;});
    SpellTorsoMask = GetBoneSubtreeMask(Torso);
    if (!PlayM2Animation(0, true))
    {
        for (const auto& Clip : Model->AnimationTracks)
            if (Clip.bIsLooping && PlayM2Animation(Clip.AnimationId, true)) break;
    }
}

TArray<bool> UWowM2AnimInstance::GetBoneSubtreeMask(int32 RootBone) const
{
    TArray<bool> Mask;
    Mask.Init(false, ModelBoneIndices.Num());
    if (!Model || !Model->Bones.IsValidIndex(RootBone)) return Mask;
    for (int32 Bone = 0; Bone < ModelBoneIndices.Num(); ++Bone)
    {
        int32 Parent = ModelBoneIndices[Bone];
        for (int32 Depth = 0; Depth < Model->Bones.Num() && Model->Bones.IsValidIndex(Parent); ++Depth)
        {
            if (Parent == RootBone)
            {
                Mask[Bone] = true;
                break;
            }
            Parent = Model->Bones[Parent].ParentBone;
        }
    }
    return Mask;
}

int32 UWowM2AnimInstance::FindClip(int32 AnimationId) const
{
    return Model?Model->AnimationTracks.IndexOfByPredicate([AnimationId](const FM2AnimationData& Track)
    {
        return Track.AnimationId == AnimationId && Track.Duration > 0 && !Track.BoneTracks.IsEmpty();
    }):INDEX_NONE;
}

bool UWowM2AnimInstance::PlayM2Animation(int32 AnimationId, bool bLooping, float StartProgress)
{
    // State polling must preserve the chosen looping variant and its clock.
    if (!bMountHover && TrackIndex!=INDEX_NONE && GetM2AnimationId()==AnimationId && bLoop && bLooping) return true;
    // Generic looping states retain their base clip. Mount hover has its own cycle policy.
    const int32 Next=bLooping?FindClip(AnimationId):
        (Model?SelectM2Variation(*Model,AnimationId,VariationRandom.RandRange(0,32767)):INDEX_NONE);
    if (Next == INDEX_NONE) return false;
    SetPrimaryClip(Next, INDEX_NONE, bLooping, StartProgress);
    return true;
}

bool UWowM2AnimInstance::PlayM2MountHover()
{
    if (bMountHover) return true;
    if (!Model) return false;
    const int32 Clip = SelectM2Variation(*Model, MountHoverAnimation, MountHoverRandom.RandRange(0, 32767));
    if (Clip == INDEX_NONE) return false;
    BeginMountHoverCycle(Clip);
    return true;
}

void UWowM2AnimInstance::BeginMountHoverCycle(int32 Clip)
{
    const auto& Track = Model->AnimationTracks[Clip];
    const auto* Sequence = Model->Animations.FindByPredicate([&Track](const FM2AnimSequence& Candidate)
    {
        return Candidate.AnimationId == Track.AnimationId && Candidate.SubAnimationId == Track.SubAnimationId;
    });
    // SetupBoneSequence draws replay even for loops, whose variation callback
    // still runs at the first boundary. Replay also limits a held secondary clip.
    const uint32 ReplayRoll = MountHoverRandom.RandRange(0, 32767);
    const bool bPlayOnce = Sequence && (Sequence->Flags & PlayOnce);
    uint32 Repetitions = 1;
    if (Sequence)
    {
        const uint32 Minimum = FMath::Max(0, Sequence->MinRepetitions);
        const uint32 Maximum = FMath::Max(Minimum, uint32(FMath::Max(0, Sequence->MaxRepetitions)));
        const uint64 Offset = (uint64(Maximum) - Minimum) * ReplayRoll / 32768;
        Repetitions = FMath::Max(1u, uint32(Minimum + Offset));
    }

    if (!bMountHover || TrackIndex != Clip)
    {
        const float Rate = bMountHover ? PlaybackRate : 1.f;
        const float Blend = Sequence ? Sequence->BlendTimeMs * .001f : BlendDuration;
        // Continue the outgoing clip under the blend. Its secondary flags
        // determine whether the final pose holds. Keep the existing pose blend
        // for state entry or when a prior transition is still contributing.
        const int32 Outgoing = bMountHover && Blend > 0.f && BlendFromPose.IsEmpty() &&
            MountHoverBlendTrack == INDEX_NONE ? TrackIndex : INDEX_NONE;
        const double HoldAfter = MountHoverHoldAfterBoundary;
        SetPrimaryClip(Clip, INDEX_NONE, true, 0.f, Blend > 0.f && Outgoing == INDEX_NONE);
        MountHoverBlendTrack = Outgoing;
        MountHoverBlendRate = Rate;
        MountHoverBlendHoldAfter = HoldAfter;
        PrimaryBlendDuration = Blend;
        PlaybackRate = Rate;
    }
    bMountHover = true;
    bMountHoverReselect = bPlayOnce || (Sequence && (Sequence->SubAnimationId != 0 || Sequence->NextAnimation != INDEX_NONE));
    MountHoverElapsed = 0.0;
    const double Duration = GetM2Duration();
    MountHoverCycleLength = Duration * (bPlayOnce ? Repetitions : 1);
    MountHoverHoldAfterBoundary = Sequence && (Sequence->Flags & HoldSecondaryAtEnd)
        ? Duration * Repetitions - MountHoverCycleLength : -1.0;
    PlaybackTime = 0.f;
}

void UWowM2AnimInstance::AdvanceMountHover(float DeltaSeconds)
{
    const double Rate = PlaybackRate;
    if (!bMountHoverReselect)
    {
        PlaybackTime = FMath::Fmod(PlaybackTime + DeltaSeconds * PlaybackRate, GetM2Duration());
        AdvancePrimaryBlend(DeltaSeconds);
        return;
    }
    double Remaining = double(DeltaSeconds) * Rate;
    double UntilSelection = MountHoverCycleLength - MountHoverElapsed;
    while (Remaining >= UntilSelection)
    {
        PlaybackTime = GetM2Duration();
        AdvancePrimaryBlend(float(UntilSelection / Rate));
        Remaining -= UntilSelection;
        // A terminating variation goes through the mount state callback in 12340,
        // which resolves the still-requested hover with the automatic variation again.
        const int32 Clip = SelectM2Variation(*Model, MountHoverAnimation, MountHoverRandom.RandRange(0, 32767));
        BeginMountHoverCycle(Clip);
        UntilSelection = MountHoverCycleLength;
    }
    MountHoverElapsed += Remaining;
    PlaybackTime = float(FMath::Fmod(MountHoverElapsed, double(GetM2Duration())));
    AdvancePrimaryBlend(float(Remaining / Rate));
}

void UWowM2AnimInstance::AdvancePrimaryBlend(float DeltaSeconds)
{
    BlendElapsed += DeltaSeconds;
    if (BlendElapsed >= PrimaryBlendDuration)
    {
        BlendFromPose.Reset();
        MountHoverBlendTrack = INDEX_NONE;
    }
}

int32 UWowM2AnimInstance::FindReferencePoseSequence(int32 AnimationId) const
{
    return Model ? Model->Animations.IndexOfByPredicate([AnimationId](const FM2AnimSequence& Sequence)
        { return Sequence.AnimationId == AnimationId && Sequence.bUsesReferencePose; }) : INDEX_NONE;
}

bool UWowM2AnimInstance::HasM2GameObjectReferencePose(int32 AnimationId) const
{
    return FindReferencePoseSequence(AnimationId) != INDEX_NONE && FindClip(AnimationId) == INDEX_NONE;
}

bool UWowM2AnimInstance::PlayM2GameObjectState(int32 AnimationId, bool bInitial)
{
    if (PlayM2Animation(AnimationId, true)) return true;
    const int32 Next = FindReferencePoseSequence(AnimationId);
    if (Next == INDEX_NONE) return false;
    if (ReferenceSequenceIndex != Next || bInitial)
        SetPrimaryClip(INDEX_NONE, Next, true, 0.f, !bInitial);
    return true;
}

void UWowM2AnimInstance::UseM2ReferencePose()
{
    if (TrackIndex != INDEX_NONE || ReferenceSequenceIndex != INDEX_NONE)
        SetPrimaryClip(INDEX_NONE, INDEX_NONE, true, 0.f);
}

void UWowM2AnimInstance::SetPrimaryClip(int32 Clip, int32 ReferenceSequence, bool bLooping, float StartProgress, bool bBlend)
{
    TArray<FTransform> Previous;
    if (bBlend && (TrackIndex != INDEX_NONE || ReferenceSequenceIndex != INDEX_NONE)) SampleLocalPose(Previous);
    BlendFromPose = MoveTemp(Previous);
    BlendElapsed = 0;
    TrackIndex = Clip;
    ReferenceSequenceIndex = ReferenceSequence;
    bMountHover = false;
    MountHoverBlendTrack = INDEX_NONE;
    PrimaryBlendDuration = BlendDuration;
    PlaybackTime = FMath::Clamp(StartProgress, 0.f, 1.f) * GetM2Duration();
    PlaybackRate = 1;
    bLoop = bLooping;
}

bool UWowM2AnimInstance::SetM2KeyBoneLoop(uint64 Owner, int32 KeyBoneId, int32 AnimationId)
{
    const int32 Clip = FindClip(AnimationId);
    if (!Owner || Clip == INDEX_NONE) return false;
    // The original maps slot 26 and out-of-range slots to a whole-model override.
    const bool bWholeModel = KeyBoneId < 0 || KeyBoneId == 26 || KeyBoneId >= 35;
    if (const auto* Existing = KeyBoneLoops.FindByPredicate([Owner](const FKeyBoneLoop& Loop) { return Loop.Owner == Owner; });
        Existing && Existing->KeyBoneId == KeyBoneId && Existing->Clip == Clip) return true;

    FKeyBoneLoop Loop;
    Loop.Owner = Owner;
    Loop.KeyBoneId = KeyBoneId;
    Loop.Clip = Clip;
    if (bWholeModel) Loop.Bones.Init(true, ModelBoneIndices.Num());
    else Loop.Bones = GetBoneSubtreeMask(Model->Bones.IndexOfByPredicate([KeyBoneId](const FM2Bone& Bone) { return Bone.KeyBoneId == KeyBoneId; }));
    if (!Loop.Bones.Contains(true)) return false;
    ClearM2KeyBoneLoop(Owner);
    KeyBoneLoops.Add(MoveTemp(Loop));
    return true;
}

void UWowM2AnimInstance::ClearM2KeyBoneLoop(uint64 Owner)
{
    KeyBoneLoops.RemoveAll([Owner](const FKeyBoneLoop& Loop) { return Loop.Owner == Owner; });
}

int32 UWowM2AnimInstance::SelectM2Variation(const FM2Data& Data,int32 AnimationId,uint32 Roll)
{
    const auto Playable=[AnimationId](const FM2AnimationData& Clip)
    {return Clip.AnimationId==AnimationId && Clip.Duration>0 && !Clip.BoneTracks.IsEmpty();};
    int32 Fallback=Data.AnimationTracks.IndexOfByPredicate(Playable);
    if(Fallback==INDEX_NONE) return INDEX_NONE;
    int32 Sequence=Data.Animations.IndexOfByPredicate([AnimationId](const FM2AnimSequence& S)
    {return S.AnimationId==AnimationId && S.SubAnimationId==0;});
    if(Sequence==INDEX_NONE) Sequence=Data.Animations.IndexOfByPredicate([AnimationId](const FM2AnimSequence& S){return S.AnimationId==AnimationId;});
    if(Data.Animations.IsValidIndex(Sequence))
    {
        const uint16 FirstVariation=Data.Animations[Sequence].SubAnimationId;
        const int32 First=Data.AnimationTracks.IndexOfByPredicate([&](const FM2AnimationData& Clip)
        {return Playable(Clip) && Clip.SubAnimationId==FirstVariation;});
        if(First!=INDEX_NONE) Fallback=First;
    }
    // CM2Model::PickRandomSequenceVariation subtracts each authored frequency
    // from a 15-bit roll. Links address source sequences, not filtered tracks.
    Roll=FMath::Min(Roll,32767u);
    TArray<int32,TInlineAllocator<8>> Visited;
    while(Data.Animations.IsValidIndex(Sequence) && !Visited.Contains(Sequence))
    {
        Visited.Add(Sequence);
        const auto& S=Data.Animations[Sequence];
        if(S.AnimationId!=AnimationId) break;
        if(Roll<S.Frequency)
        {
            const int32 Chosen=Data.AnimationTracks.IndexOfByPredicate([&](const FM2AnimationData& Clip)
            {return Playable(Clip) && Clip.SubAnimationId==S.SubAnimationId;});
            return Chosen!=INDEX_NONE?Chosen:Fallback;
        }
        Roll-=S.Frequency;
        Sequence=S.NextAnimation;
    }
    // Missing metadata, incomplete assets and uncovered probability retain a
    // playable pose, matching the original selector's first-sequence fallback.
    return Fallback;
}

int32 UWowM2AnimInstance::GetM2AnimationId() const
{
    if (Model && Model->Animations.IsValidIndex(ReferenceSequenceIndex))
        return Model->Animations[ReferenceSequenceIndex].AnimationId;
    return Model && Model->AnimationTracks.IsValidIndex(TrackIndex) ? Model->AnimationTracks[TrackIndex].AnimationId : INDEX_NONE;
}

int32 UWowM2AnimInstance::GetM2VariationId() const
{
    if (Model && Model->Animations.IsValidIndex(ReferenceSequenceIndex))
        return Model->Animations[ReferenceSequenceIndex].SubAnimationId;
    return Model && Model->AnimationTracks.IsValidIndex(TrackIndex) ? Model->AnimationTracks[TrackIndex].SubAnimationId : INDEX_NONE;
}

float UWowM2AnimInstance::GetM2Duration() const
{
    if (Model && Model->Animations.IsValidIndex(ReferenceSequenceIndex))
        return Model->Animations[ReferenceSequenceIndex].Length * 0.001f;
    return Model && Model->AnimationTracks.IsValidIndex(TrackIndex) ? Model->AnimationTracks[TrackIndex].Duration * 0.001f : 0;
}

void UWowM2AnimInstance::NativeUpdateAnimation(float DeltaSeconds)
{
    Super::NativeUpdateAnimation(DeltaSeconds);
    GlobalTimeMs += double(FMath::Max(0.0f, DeltaSeconds)) * 1000.0;
    if (bMountHover)
    {
        if (FMath::IsFinite(DeltaSeconds)) AdvanceMountHover(FMath::Max(0.f, DeltaSeconds));
    }
    else
    {
        const float Duration = GetM2Duration();
        if (Duration > 0)
        {
            PlaybackTime += FMath::Max(0.0f, DeltaSeconds) * PlaybackRate;
            PlaybackTime = bLoop ? FMath::Fmod(PlaybackTime, Duration) : FMath::Min(PlaybackTime, Duration);
        }
        AdvancePrimaryBlend(FMath::Max(0.0f, DeltaSeconds));
    }
    for (auto& Loop : KeyBoneLoops)
    {
        const float LoopDuration = Model->AnimationTracks[Loop.Clip].Duration * .001f;
        Loop.Time = FMath::Fmod(Loop.Time + FMath::Max(0.f, DeltaSeconds), LoopDuration);
    }
    UpdateSpellAnimation(FMath::Max(0.f,DeltaSeconds));
}

bool UWowM2AnimInstance::PlayM2SpellAnimation(int32 IntroId,int32 AnimationId,bool bLooping,bool bRestart)
{
    int32 Intro=IntroId>0?FindClip(IntroId):INDEX_NONE;
    const int32 Main=AnimationId>0?FindClip(AnimationId):INDEX_NONE;
    if(Intro==Main) Intro=INDEX_NONE;
    const int32 First=Intro!=INDEX_NONE?Intro:Main;
    if(First==INDEX_NONE) return false;
    if(!bRestart && !bSpellFadingOut && First==SpellTrackIndex && Intro==INDEX_NONE)
    {
        bSpellLoop=bLooping; return true;
    }
    if(SpellTrackIndex==INDEX_NONE)
    {
        const int32 Base=GetM2AnimationId(); SpellLowerBodyWeight=(Base==0 || Base==25 || GetSpellTorsoBoneCount()==0)?1.f:0.f;
    }
    TArray<FTransform> Previous; SampleLocalPose(Previous); SpellBlendFromPose=MoveTemp(Previous);
    SpellBlendElapsed=SpellFadeElapsed=SpellTime=0;
    SpellTrackIndex=First; SpellNextTrackIndex=Intro!=INDEX_NONE?Main:INDEX_NONE;
    bSpellIntro=Intro!=INDEX_NONE; bSpellNextLoop=bLooping;
    bSpellLoop=!bSpellIntro && bLooping; bSpellFadingOut=false;
    return true;
}

void UWowM2AnimInstance::StopM2SpellAnimation(bool bImmediate)
{
    SpellNextTrackIndex=INDEX_NONE; bSpellIntro=false;
    if(bImmediate)
    {
        SpellTrackIndex=INDEX_NONE; SpellBlendFromPose.Reset();
        bSpellFadingOut=false; bSpellLoop=false; SpellTime=0;
    }
    else if(SpellTrackIndex!=INDEX_NONE && !bSpellFadingOut)
    {
        bSpellFadingOut=true; SpellFadeElapsed=0;
    }
}

int32 UWowM2AnimInstance::GetM2SpellAnimationId() const
{
    return Model && Model->AnimationTracks.IsValidIndex(SpellTrackIndex)?Model->AnimationTracks[SpellTrackIndex].AnimationId:INDEX_NONE;
}

float UWowM2AnimInstance::GetM2SpellDuration() const
{
    return Model && Model->AnimationTracks.IsValidIndex(SpellTrackIndex)?Model->AnimationTracks[SpellTrackIndex].Duration*.001f:0;
}

int32 UWowM2AnimInstance::GetSpellTorsoBoneCount() const
{
    int32 Count=0; for(bool Bone:SpellTorsoMask) Count+=Bone; return Count;
}

void UWowM2AnimInstance::UpdateSpellAnimation(float Delta)
{
    if(SpellTrackIndex==INDEX_NONE) return;
    const int32 Base=GetM2AnimationId();
    SpellLowerBodyWeight=FMath::FInterpConstantTo(SpellLowerBodyWeight,(Base==0 || Base==25 || GetSpellTorsoBoneCount()==0)?1.f:0.f,Delta,1/BlendDuration);
    SpellBlendElapsed+=Delta;
    if(SpellBlendElapsed>=BlendDuration) SpellBlendFromPose.Reset();
    if(!bSpellFadingOut)
    {
        float Time=SpellTime+Delta;
        if(bSpellIntro && SpellNextTrackIndex!=INDEX_NONE && Time>=GetM2SpellDuration())
        {
            TArray<FTransform> IntroEnd; SampleClip(SpellTrackIndex,GetM2SpellDuration(),IntroEnd);
            Time-=GetM2SpellDuration(); SpellTrackIndex=SpellNextTrackIndex; SpellNextTrackIndex=INDEX_NONE;
            bSpellIntro=false; bSpellLoop=bSpellNextLoop;
            SpellBlendFromPose=MoveTemp(IntroEnd); SpellBlendElapsed=Time;
            if(SpellBlendElapsed>=BlendDuration) SpellBlendFromPose.Reset();
        }
        const float Duration=GetM2SpellDuration();
        if(Duration<=0) {StopM2SpellAnimation(true); return;}
        SpellTime=bSpellLoop?FMath::Fmod(Time,Duration):FMath::Min(Time,Duration);
        if(!bSpellLoop && Time>=Duration) {bSpellFadingOut=true; SpellFadeElapsed=Time-Duration;}
    }
    else SpellFadeElapsed+=Delta;
    if(bSpellFadingOut && SpellFadeElapsed>=BlendDuration) StopM2SpellAnimation(true);
}

void UWowM2AnimInstance::SetM2MovementSpeed(float Speed, float ModelScale)
{
    const float ClipSpeed = Model && Model->AnimationTracks.IsValidIndex(TrackIndex) ? Model->AnimationTracks[TrackIndex].MoveSpeed : 0;
    PlaybackRate = Speed > 0 && ClipSpeed > UE_SMALL_NUMBER && ModelScale > UE_SMALL_NUMBER
        ? FMath::Clamp(Speed / (ClipSpeed * ModelScale), 0.1f, 4.0f) : 1.0f;
}

void UWowM2AnimInstance::SampleClip(int32 Clip,float Time,TArray<FTransform>& OutPose,bool UseGlobalClock) const
{
    OutPose = ReferencePose;
    if (!Model || !Model->AnimationTracks.IsValidIndex(Clip)) return;
    const auto& Animation = Model->AnimationTracks[Clip];
    const double TimeMs = double(Time) * 1000;
    const auto TrackTime = [&](int16 GlobalIndex)
    {
        if(!Model->GlobalSequenceDurations.IsValidIndex(GlobalIndex)) return TimeMs;
        const uint32 Duration=Model->GlobalSequenceDurations[GlobalIndex];
        return UseGlobalClock && Duration ? FMath::Fmod(GlobalTimeMs,double(Duration)) : 0.0;
    };
    const auto VectorLerp = [](const FVector& A, const FVector& B, double Alpha) { return FMath::Lerp(A, B, Alpha); };
    for (int32 Bone = 0; Bone < OutPose.Num(); ++Bone)
    {
        const int32 ModelBone = ModelBoneIndices[Bone];
        if (Animation.BoneTracks.IsValidIndex(ModelBone))
        {
            const auto& Track = Animation.BoneTracks[ModelBone];
            const FVector T = SampleKeys(Track.TransTimestamps, Track.TransValues, TrackTime(Track.TranslationGlobal), FVector::ZeroVector, VectorLerp);
            const FVector S = SampleKeys(Track.ScaleTimestamps, Track.ScaleValues, TrackTime(Track.ScaleGlobal), FVector::OneVector, VectorLerp);
            const FQuat R = SampleKeys(Track.RotTimestamps, Track.RotValues, TrackTime(Track.RotationGlobal), FQuat::Identity,
                [](const FQuat& A, const FQuat& B, double Alpha) { return FQuat::Slerp(A, B, Alpha).GetNormalized(); });
            // Reflect the M2 X/Y basis, matching the mesh and reference skeleton.
            OutPose[Bone].AddToTranslation(FVector(T.Y, T.X, T.Z) * FWowCoordinate::SCALE);
            OutPose[Bone].SetRotation(FQuat(R.Y, R.X, R.Z, -R.W).GetNormalized());
            OutPose[Bone].SetScale3D(FVector(S.Y, S.X, S.Z));
        }
    }
}

const TArray<FTransform>& UWowM2AnimInstance::GetPortraitStandPose()
{
    if (PortraitStandPose.IsEmpty()) SampleClip(FindClip(0), 0.f, PortraitStandPose, false);
    return PortraitStandPose;
}

void UWowM2AnimInstance::SampleLocalPose(TArray<FTransform>& OutPose) const
{
    SampleClip(TrackIndex,PlaybackTime,OutPose);
    TArray<FTransform> OutgoingHoverPose;
    const TArray<FTransform>* BlendSource = &BlendFromPose;
    if (Model && Model->AnimationTracks.IsValidIndex(MountHoverBlendTrack))
    {
        const float Duration = Model->AnimationTracks[MountHoverBlendTrack].Duration * .001f;
        const float Elapsed = BlendElapsed * MountHoverBlendRate;
        const bool bHold = MountHoverBlendHoldAfter >= 0.0 && Elapsed >= MountHoverBlendHoldAfter;
        const float Time = bHold ? Duration : FMath::Fmod(Elapsed, Duration);
        SampleClip(MountHoverBlendTrack, Time, OutgoingHoverPose);
        BlendSource = &OutgoingHoverPose;
    }
    if (!BlendSource->IsEmpty() && PrimaryBlendDuration > 0.f)
    {
        float Weight = FMath::Clamp(BlendElapsed / PrimaryBlendDuration, 0.f, 1.f);
        if (bMountHover) Weight = Weight * Weight * (3.f - 2.f * Weight);
        for (int32 Bone = 0; Bone < OutPose.Num(); ++Bone)
        {
            if (!BlendSource->IsValidIndex(Bone)) continue;
            const FTransform Target = OutPose[Bone];
            OutPose[Bone].Blend((*BlendSource)[Bone], Target, Weight);
        }
    }
    for (const auto& Loop : KeyBoneLoops)
    {
        TArray<FTransform> Layer;
        SampleClip(Loop.Clip, Loop.Time, Layer);
        for (int32 Bone = 0; Bone < OutPose.Num(); ++Bone)
            if (Loop.Bones[Bone]) OutPose[Bone] = Layer[Bone];
    }
    if(SpellTrackIndex==INDEX_NONE) return;
    TArray<FTransform> SpellPose; SampleClip(SpellTrackIndex,SpellTime,SpellPose);
    const float Weight=bSpellFadingOut?1-FMath::Clamp(SpellFadeElapsed/BlendDuration,0.f,1.f):1;
    for(int32 Bone=0;Bone<OutPose.Num();++Bone)
    {
        const float BoneWeight=Weight*((SpellTorsoMask.IsValidIndex(Bone) && SpellTorsoMask[Bone])?1.f:SpellLowerBodyWeight);
        if(BoneWeight<=0) continue;
        if(SpellBlendFromPose.IsValidIndex(Bone))
        {
            const FTransform Target=SpellPose[Bone];
            SpellPose[Bone].Blend(SpellBlendFromPose[Bone],Target,FMath::Clamp(SpellBlendElapsed/BlendDuration,0.f,1.f));
        }
        const FTransform BasePose=OutPose[Bone];
        OutPose[Bone].Blend(BasePose,SpellPose[Bone],BoneWeight);
    }
}

FAnimInstanceProxy* UWowM2AnimInstance::CreateAnimInstanceProxy() { return new FWowM2AnimProxy(this); }
void UWowM2AnimInstance::DestroyAnimInstanceProxy(FAnimInstanceProxy* InProxy) { delete InProxy; }
