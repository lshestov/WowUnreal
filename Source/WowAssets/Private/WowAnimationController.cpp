#include "WowAnimationController.h"
#include "WowM2AnimInstance.h"
#include "Animation/AnimSequence.h"
#include "Components/SkeletalMeshComponent.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "WowNetwork/Public/WowEntity.h"
#include "WowData/Public/Formats/M2Types.h"
#include "Formats/Dbc/DbcStore.h"

DEFINE_LOG_CATEGORY_STATIC(LogWowAnim, Log, All);

UWowAnimationController::UWowAnimationController()
{
}

void UWowAnimationController::InitializeRuntime(USkeletalMeshComponent* InMeshComponent, TSharedPtr<const FM2Data> Model)
{
    MeshComponent = InMeshComponent;
    RuntimeModel = MoveTemp(Model);
    RuntimeInstance = nullptr;
    AllAnimations.Reset();
    AnimationCache.Reset();
    CurrentAnimation = nullptr;
    CurrentState = EWowAnimState::Idle;
    bJumpAirborne = false;
    bPlayerFlightLocomotion = false;
    bPlayingOneShot = false;
    bServerSpellPose=false;
    if (!MeshComponent || !RuntimeModel || !RuntimeModel->HasAnimationData()) return;
    MeshComponent->SetAnimInstanceClass(UWowM2AnimInstance::StaticClass());
    RuntimeInstance = Cast<UWowM2AnimInstance>(MeshComponent->GetAnimInstance());
    if (!RuntimeInstance) return;
    RuntimeInstance->InitializeModel(RuntimeModel);
    // A unit can have a timed Stand with no bone keys and only animate when hit.
    // Use the explicit reference-pose path without changing generic clip playback.
    if (RuntimeInstance->GetM2AnimationId() != 0 && RuntimeInstance->HasM2GameObjectReferencePose(0))
        RuntimeInstance->PlayM2GameObjectState(0, true);
    UE_LOG(LogWowAnim, Verbose, TEXT("Runtime M2 controller: %d clips, initial AnimID=%d"),
        RuntimeModel->AnimationTracks.Num(), RuntimeInstance->GetM2AnimationId());
}

void UWowAnimationController::InitializeFromController(USkeletalMeshComponent* InMeshComponent, const UWowAnimationController* Source)
{
    if (!Source) return;
    if (Source->RuntimeModel)
    {
        InitializeRuntime(InMeshComponent, Source->RuntimeModel);
        return;
    }
    TArray<UAnimSequence*> Animations;
    for (const auto& Animation : Source->AllAnimations) Animations.Add(Animation.Get());
    Initialize(InMeshComponent, Animations);
    AnimationCache = Source->AnimationCache;
    PlayAnimationById(EWowAnimId::Stand);
}

void UWowAnimationController::Initialize(USkeletalMeshComponent* InMeshComponent, const TArray<UAnimSequence*>& Animations)
{
    MeshComponent = InMeshComponent;
    RuntimeInstance = nullptr;
    RuntimeModel.Reset();
    bPlayerFlightLocomotion = false;
    AnimationCache.Empty();

    if (!MeshComponent)
    {
        UE_LOG(LogWowAnim, Error, TEXT("WowAnimationController: Cannot initialize without valid skeletal mesh component"));
        return;
    }

    // Store all animations by track index
    AllAnimations.Empty();
    for (UAnimSequence* Anim : Animations)
    {
        AllAnimations.Add(Anim);
    }

    UE_LOG(LogWowAnim, Verbose, TEXT("WowAnimationController initialized with %d animations"), AllAnimations.Num());

    // Play idle animation immediately - try mapped idle first, then fallback
    if (MeshComponent)
    {
        UAnimSequence* IdleAnim = nullptr;

        // Try to find mapped idle animation (ID 0)
        if (TObjectPtr<UAnimSequence>* Found = AnimationCache.Find(0))
        {
            IdleAnim = *Found;
            UE_LOG(LogWowAnim, Verbose, TEXT("WowAnimationController::Initialize: Found mapped Stand animation (ID 0): %s"),
                IdleAnim ? *IdleAnim->GetName() : TEXT("NULL"));
        }

        // Fallback to first animation if no mapped idle found
        if (!IdleAnim && AllAnimations.Num() > 0 && AllAnimations[0])
        {
            IdleAnim = AllAnimations[0];
            UE_LOG(LogWowAnim, Warning, TEXT("WowAnimationController::Initialize: No Stand animation (ID 0) found, falling back to AllAnimations[0]: %s"),
                IdleAnim ? *IdleAnim->GetName() : TEXT("NULL"));
        }

        if (IdleAnim)
        {
            MeshComponent->SetAnimationMode(EAnimationMode::AnimationSingleNode);
            MeshComponent->PlayAnimation(IdleAnim, true);
            UE_LOG(LogWowAnim, Verbose, TEXT("WowAnimationController::Initialize: Playing initial animation: %s"), *IdleAnim->GetName());
        }
        else
        {
            UE_LOG(LogWowAnim, Error, TEXT("WowAnimationController::Initialize: No animations available to play"));
        }
    }

    // Start with idle animation
    SetAnimationState(EWowAnimState::Idle);
}

namespace
{
    bool IsMovingSwimAnimation(EWowAnimState State)
    {
        return State == EWowAnimState::Swimming || State == EWowAnimState::SwimmingLeft ||
            State == EWowAnimState::SwimmingRight || State == EWowAnimState::SwimmingBackwards;
    }

    EWowAnimState DirectionalSwimAnimation(bool bLeft, bool bRight, bool bBackward)
    {
        if (bLeft) return EWowAnimState::SwimmingLeft;
        if (bRight) return EWowAnimState::SwimmingRight;
        return bBackward ? EWowAnimState::SwimmingBackwards : EWowAnimState::Swimming;
    }

    bool HasDirectionalMovement(uint32 Flags)
    {
        return (Flags & (WowMovementFlags::FORWARD | WowMovementFlags::BACKWARD |
            WowMovementFlags::STRAFE_LEFT | WowMovementFlags::STRAFE_RIGHT)) != 0;
    }

    EWowAnimState PlayerFlightAnimation(uint32 Flags)
    {
        // 12340 uses the SwimIdle sequence for hovering and pure vertical input.
        if (!HasDirectionalMovement(Flags)) return EWowAnimState::SwimmingIdle;
        return DirectionalSwimAnimation((Flags & WowMovementFlags::STRAFE_LEFT) != 0,
            (Flags & WowMovementFlags::STRAFE_RIGHT) != 0, (Flags & WowMovementFlags::BACKWARD) != 0);
    }
}

void UWowAnimationController::UpdateAnimationState(const FWowMovementInfo& MovementInfo, bool bIsInCombat,
    bool bIsCasting, bool bUsePlayerFlightLocomotion)
{
    if (!IsInitialized())
    {
        return;
    }

    const EWowAnimState NewState = DetermineAnimationState(MovementInfo, bIsInCombat, bIsCasting, bUsePlayerFlightLocomotion);
    const uint32 FlightOrSwim = MovementInfo.MoveFlags & (WowMovementFlags::FLYING | WowMovementFlags::SWIMMING);
    UpdateLocomotion(NewState, false, bUsePlayerFlightLocomotion && FlightOrSwim == WowMovementFlags::FLYING);
    if (RuntimeInstance && (IsMovingSwimAnimation(NewState) || NewState == EWowAnimState::Walking ||
        NewState == EWowAnimState::Running || NewState == EWowAnimState::WalkingBackwards))
        RuntimeInstance->SetM2MovementSpeed(MovementInfo.GetSplineSpeed(), MeshComponent->GetComponentScale().GetAbsMax());
}

void UWowAnimationController::UpdateLocomotion(EWowAnimState NewState, bool bDescending, bool bPlayerFlight)
{
    const bool bWasPlayerFlightLocomotion = bPlayerFlightLocomotion;
    bPlayerFlightLocomotion = bPlayerFlight && (IsMovingSwimAnimation(NewState) || NewState == EWowAnimState::SwimmingIdle);
    const bool bFlightModeChanged = bPlayerFlightLocomotion != bWasPlayerFlightLocomotion;
    const bool bAirborne = NewState == EWowAnimState::Jumping || NewState == EWowAnimState::Falling;
    const bool bGroundMovement = NewState == EWowAnimState::Walking || NewState == EWowAnimState::Running || NewState == EWowAnimState::WalkingBackwards;
    const bool bWasAirborne = bJumpAirborne;
    bJumpAirborne = bAirborne;
    if (bPlayingStandPose)
    {
        bPlayingStandPose = false;
        SetAnimationState(NewState, true);
        return;
    }
    if (bWasAirborne && !bAirborne && !IsMovingSwimAnimation(NewState) && NewState != EWowAnimState::SwimmingIdle)
    {
        if (!bGroundMovement && PlayAnimationById(EWowAnimId::JumpEnd, false))
        {
            CurrentState = EWowAnimState::Landing;
            return;
        }
        SetAnimationState(NewState, true);
        return;
    }
    const bool bLandingClip = CurrentState == EWowAnimState::Landing &&
        (RuntimeInstance ? RuntimeInstance->GetM2AnimationId() == int32(EWowAnimId::JumpEnd)
            : CurrentAnimation && CurrentAnimation == AnimationCache.FindRef(int32(EWowAnimId::JumpEnd)));
    if (bAirborne == bWasAirborne && IsPlayingOneShot() && !(bLandingClip && bGroundMovement)) return;
    const bool bFinished = bPlayingOneShot;
    if (NewState != CurrentState || bFinished || bFlightModeChanged)
        SetAnimationState(NewState, bFinished || bFlightModeChanged);
    if (NewState == EWowAnimState::Jumping && RuntimeInstance &&
        RuntimeInstance->GetM2AnimationId() == int32(EWowAnimId::JumpStart) &&
        (bDescending || RuntimeInstance->GetM2Time() >= RuntimeInstance->GetM2Duration()))
        PlayAnimationById(EWowAnimId::Jump, true);
}

void UWowAnimationController::UpdateLocalPlayerState(ACharacter* PlayerCharacter, bool bWalking, bool bInCombat,
    int32 PlayerFlightMovementFlags)
{
    if (!IsInitialized() || !PlayerCharacter) return;
    EWowAnimState NewState = DetermineLocalPlayerState(PlayerCharacter, bWalking, PlayerFlightMovementFlags);
    if (NewState == EWowAnimState::Idle && bInCombat) NewState = EWowAnimState::Combat;
    const auto* Movement = PlayerCharacter->GetCharacterMovement();
    const bool bPlayerFlight = Movement && Movement->IsFlying() && (PlayerFlightMovementFlags & WowMovementFlags::FLYING);
    UpdateLocomotion(NewState, PlayerCharacter->GetVelocity().Z <= 0.f, bPlayerFlight);
    if (RuntimeInstance)
    {
        const FVector Velocity = PlayerCharacter->GetVelocity();
        const float ModelScale = MeshComponent->GetComponentScale().GetAbsMax();
        if (IsMovingSwimAnimation(NewState)) RuntimeInstance->SetM2MovementSpeed(Velocity.Size() / 100.0f, ModelScale);
        else if (NewState == EWowAnimState::Walking || NewState == EWowAnimState::Running || NewState == EWowAnimState::WalkingBackwards)
            RuntimeInstance->SetM2MovementSpeed(Velocity.Size2D() / 100.0f, ModelScale);
    }
}

// NOTE: PlayAnimationById defined at end of file (needs AnimationCache + AllAnimations)

EWowAnimState UWowAnimationController::DetermineAnimationState(const FWowMovementInfo& MovementInfo, bool bIsInCombat,
    bool bIsCasting, bool bUsePlayerFlightLocomotion) const
{
    // Priority: casting/channeling > combat > movement > idle

    if (bIsCasting)
    {
        return EWowAnimState::Casting;
    }

    // Check for swimming
    if (MovementInfo.MoveFlags & WowMovementFlags::SWIMMING)
    {
        const uint32 Flags = MovementInfo.MoveFlags;
        if (IsMoving(MovementInfo) || (Flags & (WowMovementFlags::ASCENDING | WowMovementFlags::DESCENDING)))
            return DirectionalSwimAnimation((Flags & WowMovementFlags::STRAFE_LEFT) != 0,
                (Flags & WowMovementFlags::STRAFE_RIGHT) != 0, (Flags & WowMovementFlags::BACKWARD) != 0);
        return EWowAnimState::SwimmingIdle;
    }

    // Check for jumping/falling
    if (MovementInfo.MoveFlags & WowMovementFlags::FALLING_FAR)
    {
        return EWowAnimState::Falling;
    }

    if (MovementInfo.MoveFlags & WowMovementFlags::FALLING)
    {
        return EWowAnimState::Jumping;
    }

    if (bUsePlayerFlightLocomotion && (MovementInfo.MoveFlags & WowMovementFlags::FLYING))
        return PlayerFlightAnimation(MovementInfo.MoveFlags);

    // Check for movement
    if (IsMoving(MovementInfo))
    {
        if (MovementInfo.MoveFlags & WowMovementFlags::BACKWARD)
            return EWowAnimState::WalkingBackwards;
        if (IsWalking(MovementInfo))
        {
            return EWowAnimState::Walking;
        }
        else
        {
            return EWowAnimState::Running;
        }
    }

    // Default idle state
    return bIsInCombat ? EWowAnimState::Combat : EWowAnimState::Idle;
}

EWowAnimState UWowAnimationController::DetermineLocalPlayerState(ACharacter* PlayerCharacter, bool bWalking,
    uint32 PlayerFlightMovementFlags) const
{
    if (!PlayerCharacter)
    {
        return EWowAnimState::Idle;
    }

    UCharacterMovementComponent* Movement = PlayerCharacter->GetCharacterMovement();
    if (!Movement)
    {
        return EWowAnimState::Idle;
    }

    // Check if swimming
    if (Movement->IsSwimming())
    {
        const FVector Velocity = Movement->Velocity;
        if (Velocity.SizeSquared() <= 100.0) return EWowAnimState::SwimmingIdle;
        const FVector Direction = Velocity.GetSafeNormal2D();
        const double Side = FVector::DotProduct(PlayerCharacter->GetActorRightVector(), Direction);
        const double Forward = FVector::DotProduct(PlayerCharacter->GetActorForwardVector(), Direction);
        return DirectionalSwimAnimation(Side < -0.5, Side > 0.5, Forward < -0.3);
    }

    if (Movement->IsFlying() && (PlayerFlightMovementFlags & WowMovementFlags::FLYING))
        return PlayerFlightAnimation(PlayerFlightMovementFlags);

    // Check if falling
    if (Movement->IsFalling())
    {
        // Stay in the jump until contact, or until descent exceeds a level-ground jump.
        if (Movement->Velocity.Z > 0 || (CurrentState == EWowAnimState::Jumping && Movement->Velocity.Z >= -Movement->JumpZVelocity))
        {
            return EWowAnimState::Jumping;
        }
        else
        {
            return EWowAnimState::Falling;
        }
    }

    // Check movement
    FVector Velocity = Movement->Velocity;
    float Speed = Velocity.Size2D();

    if (Speed > 10.0f) // Moving threshold
    {
        if (FVector::DotProduct(PlayerCharacter->GetActorForwardVector(), Velocity.GetSafeNormal2D()) < -0.3f)
            return EWowAnimState::WalkingBackwards;
        // Check if walking (based on character's walking flag)
        if (bWalking)
        {
            return EWowAnimState::Walking;
        }
        else
        {
            return EWowAnimState::Running;
        }
    }

    return EWowAnimState::Idle;
}

EWowAnimId UWowAnimationController::GetAnimationForState(EWowAnimState State) const
{
    switch (State)
    {
        case EWowAnimState::Idle:
            return EWowAnimId::Stand;
        case EWowAnimState::Walking:
            return EWowAnimId::Walk;
        case EWowAnimState::WalkingBackwards:
            return EWowAnimId::Walkbackwards;
        case EWowAnimState::Landing:
            return EWowAnimId::JumpEnd;
        case EWowAnimState::Running:
            return EWowAnimId::Run;
        case EWowAnimState::Swimming:
            return EWowAnimId::Swim;
        case EWowAnimState::SwimmingLeft:
            return EWowAnimId::SwimLeft;
        case EWowAnimState::SwimmingRight:
            return EWowAnimId::SwimRight;
        case EWowAnimState::SwimmingBackwards:
            return EWowAnimId::SwimBackward;
        case EWowAnimState::SwimmingIdle:
            return EWowAnimId::SwimIdle;
        case EWowAnimState::Jumping:
            return EWowAnimId::JumpStart;
        case EWowAnimState::Falling:
            return EWowAnimId::Fall;
        case EWowAnimState::Combat:
            return CombatReady;
        case EWowAnimState::Casting:
            return EWowAnimId::ReadySpellDirected;
        case EWowAnimState::Channeling:
            return EWowAnimId::ChannelCast;
        case EWowAnimState::Dead:
            return EWowAnimId::Death;
        default:
            return EWowAnimId::Stand;
    }
}

void UWowAnimationController::SetAnimationState(EWowAnimState NewState, bool bForce)
{
    if (NewState == CurrentState && !bForce)
    {
        return;
    }

    // State machine transitions always clear one-shot lock — one-shots are only
    // for explicit combat animations (attack/wound) triggered outside the state machine
    bPlayingOneShot = false;

    CurrentState = NewState;
    EWowAnimId AnimId = GetAnimationForState(NewState);

    // Determine if animation should loop
    bool bShouldLoop = true;
    switch (NewState)
    {
        case EWowAnimState::Jumping:
        case EWowAnimState::Landing:
        case EWowAnimState::Dead:
            bShouldLoop = false;
            break;
        default:
            bShouldLoop = true;
            break;
    }

    int32 PlayedId = int32(AnimId);
    bool bPlayed = PlayAnimationById(AnimId, bShouldLoop);
    if (!bPlayed && RuntimeInstance && (IsMovingSwimAnimation(NewState) || NewState == EWowAnimState::SwimmingIdle))
    {
        // CGUnit_C::ResolveAnimForModel checks the model before following each AnimationData fallback.
        const auto& AnimationData = FDbcStore::Get().AnimationData();
        TSet<uint32> Tried{uint32(AnimId)};
        const auto* Row = AnimationData.GetById(uint32(AnimId));
        while (Row && Row->Fallback <= uint32(MAX_int32) && !Tried.Contains(Row->Fallback))
        {
            const uint32 Next = Row->Fallback;
            if (RuntimeInstance->PlayM2Animation(int32(Next), bShouldLoop))
            {
                bPlayed = true;
                PlayedId = int32(Next);
                break;
            }
            Tried.Add(Next);
            Row = AnimationData.GetById(Next);
        }
    }
    else if (!bPlayed && IsMovingSwimAnimation(NewState) && AnimId != EWowAnimId::Swim)
    {
        PlayedId = int32(EWowAnimId::Swim);
        bPlayed = PlayAnimationById(EWowAnimId::Swim, bShouldLoop);
    }
    if (!bPlayed && bPlayerFlightLocomotion && (IsMovingSwimAnimation(NewState) || NewState == EWowAnimState::SwimmingIdle))
    {
        // The 12340 tier-zero resolver uses the model's default Stand after the DBC chain ends.
        PlayedId = int32(EWowAnimId::Stand);
        bPlayed = PlayAnimationById(EWowAnimId::Stand, true);
        if (!bPlayed && RuntimeInstance)
        {
            // An incomplete model can also lack Stand. Clear the old base clip to its neutral pose.
            RuntimeInstance->UseM2ReferencePose();
            PlayedId = INDEX_NONE;
            bPlayed = true;
        }
    }
    if (bPlayed)
    {
        // Takeoff is a movement phase, not an uninterruptible action. It must
        // yield to airborne/fall/landing even if the source clip is longer.
        if (NewState == EWowAnimState::Jumping) bPlayingOneShot = false;
        UE_LOG(LogWowAnim, Verbose, TEXT("Animation state changed to %s (AnimID %d)"),
            *UEnum::GetValueAsString(CurrentState), PlayedId);
    }
    else
    {
        UE_LOG(LogWowAnim, Warning, TEXT("Failed to play animation for state %s (AnimID %d)"),
            *UEnum::GetValueAsString(CurrentState), static_cast<int32>(AnimId));
    }
}

bool UWowAnimationController::IsMoving(const FWowMovementInfo& MovementInfo) const
{
    return HasDirectionalMovement(MovementInfo.MoveFlags);
}

bool UWowAnimationController::IsWalking(const FWowMovementInfo& MovementInfo) const
{
    return (MovementInfo.MoveFlags & WowMovementFlags::WALK_MODE) != 0;
}
void UWowAnimationController::SetAnimationIdMap(const TMap<int32, int32>& InMap)
{
    // Build AnimationCache from the map: M2 AnimId -> UAnimSequence
    AnimationCache.Empty();
    for (const auto& Pair : InMap)
    {
        int32 AnimId = Pair.Key;
        int32 TrackIndex = Pair.Value;
        if (AllAnimations.IsValidIndex(TrackIndex) && AllAnimations[TrackIndex])
        {
            AnimationCache.Add(AnimId, AllAnimations[TrackIndex]);
            UE_LOG(LogWowAnim, Verbose, TEXT("SetAnimationIdMap: Mapped AnimID %d -> TrackIndex %d -> Animation %s"),
                AnimId, TrackIndex, *AllAnimations[TrackIndex]->GetName());
        }
        else
        {
            UE_LOG(LogWowAnim, Warning, TEXT("SetAnimationIdMap: Invalid TrackIndex %d for AnimID %d"), TrackIndex, AnimId);
        }
    }
    UE_LOG(LogWowAnim, Verbose, TEXT("SetAnimationIdMap: mapped %d animation IDs"), AnimationCache.Num());

    // Play idle if available - try alternatives to AnimID 0 if it might be problematic
    UAnimSequence* BestIdleAnim = nullptr;
    int32 BestIdleAnimId = 0;

    // For certain character models, AnimID 0 might not be the correct Stand animation
    // Check if we can find better alternatives first
    bool bTriedAlternatives = false;
    if (AnimationCache.Contains(0))
    {
        // Try alternative stand animations that are commonly used instead of AnimID 0
        TArray<int32> StandFallbackIds = {3, 25}; // Stop (3), ReadyUnarmed (25)
        for (int32 FallbackId : StandFallbackIds)
        {
            if (AnimationCache.Contains(FallbackId))
            {
                BestIdleAnim = AnimationCache[FallbackId];
                BestIdleAnimId = FallbackId;
                bTriedAlternatives = true;
                UE_LOG(LogWowAnim, Verbose, TEXT("SetAnimationIdMap: Using AnimID %d as Stand animation (alternative to potentially problematic AnimID 0)"), FallbackId);
                break;
            }
        }

        // If no alternatives found, use AnimID 0
        if (!BestIdleAnim)
        {
            BestIdleAnim = AnimationCache[0];
            BestIdleAnimId = 0;
            UE_LOG(LogWowAnim, Verbose, TEXT("SetAnimationIdMap: Using AnimID 0 as Stand animation (no alternatives available)"));
        }
    }

    if (BestIdleAnim && MeshComponent)
    {
        MeshComponent->SetAnimationMode(EAnimationMode::AnimationSingleNode);
        MeshComponent->PlayAnimation(BestIdleAnim, true);
        CurrentAnimation = BestIdleAnim;
        UE_LOG(LogWowAnim, Verbose, TEXT("SetAnimationIdMap: Playing Stand animation (ID %d): %s"), BestIdleAnimId, *BestIdleAnim->GetName());
    }
    else if (MeshComponent)
    {
        UE_LOG(LogWowAnim, Warning, TEXT("SetAnimationIdMap: No Stand animation available in AnimationCache"));
    }
}

int32 UWowAnimationController::ResolveSpellAnimation(uint32 SpellId, bool bRelease)
{
    return ResolveSpellAnimationPlan(SpellId,bRelease?EWowSpellPosePhase::Release:EWowSpellPosePhase::Precast).Animation;
}

FWowSpellAnimationPlan UWowAnimationController::ResolveSpellAnimationPlan(uint32 SpellId,EWowSpellPosePhase Phase)
{
    const auto& Dbc=FDbcStore::Get();
    const auto* Spell=Dbc.Spells().GetById(SpellId);
    const auto* Visual=Spell?Dbc.SpellVisuals().GetById(Spell->SpellVisual[0]):nullptr;
    const uint32 KitId=Visual?(Phase==EWowSpellPosePhase::Release?Visual->CastKit:Phase==EWowSpellPosePhase::Channel?Visual->ChannelKit:Visual->PrecastKit):0;
    const auto* Kit=Dbc.SpellVisualKits().GetById(KitId);
    FWowSpellAnimationPlan Plan; Plan.Loop=Phase!=EWowSpellPosePhase::Release;
    if(Kit)
    {
        if(Kit->AnimID>0 && Kit->AnimID<=MAX_uint16) Plan.Animation=Kit->AnimID;
        // The original channel selector uses AnimID directly, without a cast intro.
        if(Phase!=EWowSpellPosePhase::Channel && Kit->StartAnimID>0 && Kit->StartAnimID<=MAX_uint16) Plan.Intro=Kit->StartAnimID;
    }
    return Plan;
}

bool UWowAnimationController::PlaySpellAnimation(uint32 SpellId, bool bRelease)
{
    return PlaySpellAnimationPhase(SpellId,bRelease?EWowSpellPosePhase::Release:EWowSpellPosePhase::Precast);
}

bool UWowAnimationController::PlaySpellAnimationPhase(uint32 SpellId,EWowSpellPosePhase Phase,bool bRestart)
{
    const auto Plan=ResolveSpellAnimationPlan(SpellId,Phase);
    if(RuntimeInstance)
    {
        if(RuntimeInstance->GetM2AnimationId()==1 || RuntimeInstance->GetM2AnimationId()==6) {StopSpellAnimation(true); return false;}
        if(bPlayingOneShot) SetAnimationState(CurrentState,true);
        return RuntimeInstance->PlayM2SpellAnimation(Plan.Intro,Plan.Animation,Plan.Loop,bRestart);
    }
    return Plan.Animation!=INDEX_NONE && PlayAnimationById(static_cast<EWowAnimId>(Plan.Animation),Plan.Loop);
}

void UWowAnimationController::MaintainServerSpell(uint32 SpellId,uint8 Counter,bool bChannel)
{
    const auto Phase=bChannel?EWowSpellPosePhase::Channel:EWowSpellPosePhase::Precast;
    if(bServerSpellPose && ServerSpellId==SpellId && ServerSpellCounter==Counter && ServerSpellPhase==Phase) return;
    bServerSpellPose=true; ServerSpellId=SpellId; ServerSpellCounter=Counter; ServerSpellPhase=Phase;
    if(!PlaySpellAnimationPhase(SpellId,Phase,!bChannel) && RuntimeInstance) RuntimeInstance->StopM2SpellAnimation();
}

void UWowAnimationController::UpdateServerSpell(uint32 SpellId,uint8 Counter,bool bChannel,double Ends,double Now)
{
    if(Ends>Now) MaintainServerSpell(SpellId,Counter,bChannel);
    else ClearServerSpell();
}

void UWowAnimationController::ReleaseServerSpell(uint32 SpellId,uint8 Counter)
{
    if(bServerSpellPose && (ServerSpellId!=SpellId || ServerSpellCounter!=Counter)) return;
    if(bServerSpellPose && ServerSpellPhase==EWowSpellPosePhase::Channel) return;
    bServerSpellPose=false;
    if(!PlaySpellAnimationPhase(SpellId,EWowSpellPosePhase::Release) && RuntimeInstance) RuntimeInstance->StopM2SpellAnimation();
}

void UWowAnimationController::ClearServerSpell()
{
    if(bServerSpellPose) StopSpellAnimation();
}

void UWowAnimationController::StopSpellAnimation(bool bImmediate)
{
    bServerSpellPose=false;
    if(RuntimeInstance) RuntimeInstance->StopM2SpellAnimation(bImmediate);
    else PlayAnimationById(EWowAnimId::Stand,true);
}

bool UWowAnimationController::IsPlayingOneShot() const
{
    if (!bPlayingOneShot || FPlatformTime::Seconds() >= OneShotEndTime) return false;
    return !RuntimeInstance || RuntimeInstance->GetM2Time() < RuntimeInstance->GetM2Duration();
}

bool UWowAnimationController::PlayStandPose(EWowAnimId AnimId, bool bLooping)
{
    if (AnimId == EWowAnimId::Stand || !PlayAnimationById(AnimId, bLooping)) return false;
    bPlayingStandPose = true;
    return true;
}

bool UWowAnimationController::PlayMountedRiderPose(int32 AnimationId)
{
    if (!MeshComponent || AnimationId <= 0 || AnimationId >= 506) return false;
    if (RuntimeInstance)
    {
        if (!RuntimeInstance->PlayM2Animation(AnimationId, true)) return false;
    }
    else
    {
        UAnimSequence* Clip = AnimationCache.FindRef(AnimationId).Get();
        if (!Clip) return false;
        if (CurrentAnimation != Clip)
        {
            MeshComponent->SetAnimationMode(EAnimationMode::AnimationSingleNode);
            MeshComponent->PlayAnimation(Clip, true);
            CurrentAnimation = Clip;
        }
    }
    bPlayingOneShot = false;
    bPlayingStandPose = true;
    return true;
}

bool UWowAnimationController::PlayMountHoverPose()
{
    if (!RuntimeInstance) return PlayStandPose(EWowAnimId::SwimIdle);
    if (!RuntimeInstance->PlayM2MountHover()) return false;
    bPlayingOneShot = false;
    bPlayingStandPose = true;
    return true;
}

float UWowAnimationController::PlayEmoteSequence(uint32 AnimationId)
{
    if (CurrentState == EWowAnimState::Dead || AnimationId >= 506) return 0.f;
    if (AnimationId<=MAX_uint8)
    {
        if (!PlayAnimationById(static_cast<EWowAnimId>(AnimationId),false)) return 0.f;
    }
    else
    {
        if (!RuntimeInstance || !RuntimeInstance->PlayM2Animation(int32(AnimationId),false)) return 0.f;
        bPlayingOneShot=true;
        OneShotEndTime=FPlatformTime::Seconds()+RuntimeInstance->GetM2Duration();
    }
    return RuntimeInstance ? RuntimeInstance->GetM2Duration() : FMath::Max(0.f,float(OneShotEndTime-FPlatformTime::Seconds()));
}

bool UWowAnimationController::PlayAnimationById(EWowAnimId AnimId, bool bLooping)
{
    if (!MeshComponent) return false;

    if (RuntimeInstance)
    {
        if(AnimId==EWowAnimId::Death || AnimId==EWowAnimId::Dead) StopSpellAnimation(true);
        const auto PlayStand = [this, bLooping]()
        {
            return bLooping ? RuntimeInstance->PlayM2GameObjectState(int32(EWowAnimId::Stand), false)
                            : RuntimeInstance->PlayM2Animation(int32(EWowAnimId::Stand), false);
        };
        bool bStarted = AnimId == EWowAnimId::Stand ? PlayStand()
            : RuntimeInstance->PlayM2Animation(static_cast<int32>(AnimId), bLooping);
        if (!bStarted)
        {
            switch (AnimId)
            {
            case EWowAnimId::Run: bStarted = RuntimeInstance->PlayM2Animation(4, bLooping); break;
            case EWowAnimId::Walkbackwards: bStarted = RuntimeInstance->PlayM2Animation(4, bLooping); break;
            case EWowAnimId::Fall:
            case EWowAnimId::JumpStart: bStarted = RuntimeInstance->PlayM2Animation(38, bLooping); break;
            case EWowAnimId::Ready1H:
            case EWowAnimId::Ready2H:
            case EWowAnimId::Ready2HL:
            case EWowAnimId::ReadyUnarmed:
            {
                // 12340 AnimationData: weapon stances fall back to ReadyUnarmed (25), then Stand (0).
                if (AnimId != EWowAnimId::ReadyUnarmed)
                    bStarted = RuntimeInstance->PlayM2Animation(int32(EWowAnimId::ReadyUnarmed),bLooping);
                if (!bStarted) bStarted = PlayStand();
                break;
            }
            default: break;
            }
        }
        if (!bStarted) return false;
        bPlayingOneShot = !bLooping;
        if (bPlayingOneShot) OneShotEndTime = FPlatformTime::Seconds() + RuntimeInstance->GetM2Duration();
        return true;
    }

    int32 Id = static_cast<int32>(AnimId);
    UAnimSequence* AnimToPlay = nullptr;

    // Special handling for Stand animation - AnimID 0 might be incorrect in some models
    if (Id == 0) // Stand animation request
    {
        // First try the mapped AnimID 0
        if (TObjectPtr<UAnimSequence>* Found = AnimationCache.Find(0))
        {
            if (*Found)
            {
                AnimToPlay = *Found;
                // Check if this might be a problematic animation by name
                FString AnimName = (*Found)->GetName();
                if (AnimName.Contains(TEXT("kneel"), ESearchCase::IgnoreCase) ||
                    AnimName.Contains(TEXT("sit"), ESearchCase::IgnoreCase))
                {
                    UE_LOG(LogWowAnim, Warning, TEXT("PlayAnimationById: AnimID 0 appears to be '%s', trying alternatives"), *AnimName);
                    AnimToPlay = nullptr; // Force fallback
                }
            }
        }

        // If AnimID 0 is not available or seems wrong, try alternative stand animations
        if (!AnimToPlay)
        {
            TArray<int32> StandFallbackIds = {3, 25}; // Stop (3) is sometimes used as stand, ReadyUnarmed (25) might work
            for (int32 FallbackId : StandFallbackIds)
            {
                if (TObjectPtr<UAnimSequence>* FallbackFound = AnimationCache.Find(FallbackId))
                {
                    if (*FallbackFound)
                    {
                        AnimToPlay = *FallbackFound;
                        UE_LOG(LogWowAnim, Verbose, TEXT("PlayAnimationById: Using AnimID %d as Stand animation fallback"), FallbackId);
                        break;
                    }
                }
            }
        }

        // Last resort: use the first animation in the array
        if (!AnimToPlay && AllAnimations.Num() > 0 && AllAnimations[0])
        {
            AnimToPlay = AllAnimations[0];
            UE_LOG(LogWowAnim, Warning, TEXT("PlayAnimationById: Using AllAnimations[0] as final Stand fallback"));
        }
    }
    else
    {
        // For non-Stand animations, use normal lookup
        if (TObjectPtr<UAnimSequence>* Found = AnimationCache.Find(Id))
        {
            if (*Found)
            {
                AnimToPlay = *Found;
            }
        }
    }

    // Fallback chain for missing animations
    if (!AnimToPlay)
    {
        TArray<int32> FallbackIds;

        switch (Id)
        {
            case 4: // Walk
                FallbackIds = {0}; // Stand
                break;
            case 5: // Run
            case 13: // Walk backwards
                FallbackIds = {4, 0}; // Walk → Stand
                break;
            case 33: // CombatWound
                FallbackIds = {0}; // Stand
                break;
            case 51: case 52: case 53: case 54: // SpellCast variants
                FallbackIds = {0}; // Stand
                break;
            case 16: case 17: case 18: case 19: // Attack animations
            case 57: case 58: case 59: case 68: // Special attacks
                FallbackIds = {0}; // Stand
                break;
            default:
                if (Id != 0) // Any unknown animation
                {
                    FallbackIds = {0}; // Stand
                }
                break;
        }

        // Try fallback animations
        for (int32 FallbackId : FallbackIds)
        {
            if (TObjectPtr<UAnimSequence>* FallbackFound = AnimationCache.Find(FallbackId))
            {
                if (*FallbackFound)
                {
                    AnimToPlay = *FallbackFound;
                    break;
                }
            }
        }
    }

    if (!AnimToPlay) return false;

    MeshComponent->SetAnimationMode(EAnimationMode::AnimationSingleNode);
    MeshComponent->PlayAnimation(AnimToPlay, bLooping);
    CurrentAnimation = AnimToPlay;

    // Track one-shot animations so state machine doesn't override them
    if (!bLooping)
    {
        bPlayingOneShot = true;
        float AnimDuration = AnimToPlay->GetPlayLength();
        OneShotEndTime = FPlatformTime::Seconds() + AnimDuration;
    }
    else
    {
        bPlayingOneShot = false;
    }

    return true;
}

void UWowAnimationController::SetCombatReadyAnimation(EWowAnimId Ready)
{
    if (CombatReady == Ready) return;
    CombatReady = Ready;
    if (CurrentState == EWowAnimState::Combat && !IsPlayingOneShot()) SetAnimationState(CurrentState, true);
}

bool UWowAnimationController::PlayAttackAnimation(EWowAnimId WeaponAttack)
{
    if (CurrentState == EWowAnimState::Dead) return false;
    if (PlayAnimationById(WeaponAttack, false)) return true;
    if (WeaponAttack != EWowAnimId::AttackUnarmed && PlayAnimationById(EWowAnimId::AttackUnarmed, false)) return true;
    return WeaponAttack != EWowAnimId::Attack1H && PlayAnimationById(EWowAnimId::Attack1H, false);
}

void UWowAnimationController::UpdateDeathPose()
{
    if (!IsInitialized()) return;
    if (CurrentState != EWowAnimState::Dead)
    {
        CurrentState = EWowAnimState::Dead;
        bJumpAirborne = false;
        if (!PlayAnimationById(EWowAnimId::Death, false)) PlayAnimationById(EWowAnimId::Dead, true);
    }
    else if (RuntimeInstance && RuntimeInstance->GetM2AnimationId() == int32(EWowAnimId::Death) &&
             RuntimeInstance->GetM2Time() >= RuntimeInstance->GetM2Duration() && bPlayingOneShot)
    {
        // Models like the timber wolf have no Dead sequence. Their final Death key is the corpse pose.
        bPlayingOneShot = false;
        PlayAnimationById(EWowAnimId::Dead, true);
    }
}

void UWowAnimationController::RestoreLivingPose()
{
    if (CurrentState == EWowAnimState::Dead) SetAnimationState(EWowAnimState::Idle, true);
}

bool UWowAnimationController::PlayWoundAnimation()
{
    if (CurrentState == EWowAnimState::Dead || IsPlayingOneShot()) return false;
    // Try wound animations in order of preference until one succeeds
    if (PlayAnimationById(EWowAnimId::CombatWound, false)) return true;
    if (PlayAnimationById(EWowAnimId::StandWound, false)) return true;

    UE_LOG(LogWowAnim, Warning, TEXT("PlayWoundAnimation: No wound animations available"));
    return false;
}
