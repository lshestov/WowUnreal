#pragma once
#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "WowEntity.h"
#include "WowAnimationController.generated.h"

class UAnimSequence;
class USkeletalMeshComponent;
struct FM2AnimationData;
struct FM2Data;
class UWowM2AnimInstance;

/**
 * WoW M2 Animation IDs from AnimationData.dbc
 * Maps to specific character actions for state machine control.
 */
/**
 * WoW 3.3.5a Animation IDs from AnimationData.dbc.
 * These MUST match the actual DBC IDs — they're used to look up
 * animations from M2 model files via the animation cache.
 */
UENUM(BlueprintType)
enum class EWowAnimId : uint8
{
    Stand = 0,              // Idle standing
    Death = 1,              // Dying animation (plays once)
    Spell = 2,              // Generic spell animation
    Stop = 3,               // Stop moving
    Walk = 4,               // Walking
    Run = 5,                // Running
    Dead = 6,               // Dead pose (looping, after Death)
    Rise = 7,               // Resurrect rise
    StandWound = 8,         // Wound while standing
    CombatWound = 9,        // Wound while in combat
    CombatCritical = 10,    // Critical hit reaction
    ShuffleLeft = 11,       // Strafe left
    ShuffleRight = 12,      // Strafe right
    Walkbackwards = 13,     // Walk backwards
    Stun = 14,              // Stunned
    HandsClosed = 15,       // Hands closed idle
    AttackUnarmed = 16,     // Unarmed attack
    Attack1H = 17,          // One-handed melee attack
    Attack2H = 18,          // Two-handed melee attack
    Attack2HL = 19,         // Two-handed large melee attack
    ParryUnarmed = 20,      // Parry unarmed
    Parry1H = 21,           // Parry one-handed
    Parry2H = 22,           // Parry two-handed
    Parry2HL = 23,          // Parry two-handed large
    ShieldBlock = 24,       // Shield block
    ReadyUnarmed = 25,      // Ready stance unarmed
    Ready1H = 26,           // Ready stance one-handed
    Ready2H = 27,           // Ready stance two-handed
    Ready2HL = 28,          // Ready stance two-handed large
    ReadyBow = 29,          // Ready bow
    Dodge = 30,             // Dodge
    SpellPrecast = 31,      // Spell precast
    SpellCast = 32,         // Spell cast (generic)
    SpellCastArea = 33,     // Area spell cast
    NPCWelcome = 34,        // NPC greeting
    NPCGoodbye = 35,        // NPC farewell
    Block = 36,             // Block
    JumpStart = 37,         // Jump takeoff
    Jump = 38,              // Jumping (airborne)
    JumpEnd = 39,           // Jump landing
    Fall = 40,              // Falling
    SwimIdle = 41,          // Idle in water
    Swim = 42,              // Swimming
    SwimLeft = 43,          // Swim strafe left
    SwimRight = 44,         // Swim strafe right
    SwimBackward = 45,      // Swim backward
    AttackBow = 46,         // Bow attack
    FireBow = 47,           // Fire bow (projectile release)
    ReadyRifle = 48,        // Ready rifle
    AttackRifle = 49,       // Rifle attack
    Loot = 50,              // Looting
    ReadySpellDirected = 51, // Ready directed spell
    ReadySpellOmni = 52,    // Ready omni spell
    SpellCastDirected = 53,  // Directed spell cast
    SpellCastOmni = 54,     // Omni-directional spell cast
    SpellCastDirectedNose = 55, // BattleRoar / ReadyAbility
    Special1H = 57,         // Special one-handed attack
    Special2H = 58,         // Special two-handed attack
    ShieldBash = 59,        // Shield bash
    EmoteTalk = 60,         // Talk emote
    EmoteEat = 61,          // Eat emote
    EmoteWork = 62,         // Work emote
    EmoteUseStanding = 63,  // Use standing emote
    EmoteBow = 66,          // Bow emote
    Whirlwind = 67,         // Whirlwind
    Kick = 68,              // Kick
    Dance = 69,             // Dance emote
    AttackOffhand = 87,
    SitGround = 97,
    Sleep = 100,
    SitChairLow = 102,
    SitChairMedium = 103,
    SitChairHigh = 104,
    Kneel = 115,
    ChannelCast = 124,      // Channel cast directed
    ChannelCastOmni = 125,  // Channel cast omni-directional
    FlyRun = 147,           // Flying run
    FlyWalk = 148,          // Flying walk
    FlyStand = 149,         // Flying stand
};

/**
 * Current animation state for the state machine.
 * Determines which animation should be playing based on entity conditions.
 */
UENUM(BlueprintType)
enum class EWowAnimState : uint8
{
    Idle,           // Standing still
    Walking,        // Moving slowly
    Running,        // Moving at normal speed
    Swimming,       // In water
    SwimmingIdle,   // Idle in water
    Jumping,        // Jump sequence
    Falling,        // Falling through air
    Combat,         // Combat animations
    Casting,        // Spell casting
    Channeling,     // Spell channeling
    Dead,           // Death state
    WalkingBackwards,
    Landing,
    SwimmingLeft,
    SwimmingRight,
    SwimmingBackwards
};

enum class EWowSpellPosePhase : uint8 { Precast, Release, Channel };
struct FWowSpellAnimationPlan
{
    int32 Intro=INDEX_NONE, Animation=INDEX_NONE;
    bool Loop=false;
};

/**
 * WoW Movement flags for animation state detection.
 * These match the server movement flags from 3.3.5a.
 */
namespace WowMovementFlags
{
    static constexpr uint32 FORWARD = 0x00000001;
    static constexpr uint32 BACKWARD = 0x00000002;
    static constexpr uint32 STRAFE_LEFT = 0x00000004;
    static constexpr uint32 STRAFE_RIGHT = 0x00000008;
    static constexpr uint32 TURN_LEFT = 0x00000010;
    static constexpr uint32 TURN_RIGHT = 0x00000020;
    static constexpr uint32 WALK_MODE = 0x00000100;
}

/**
 * Animation controller for WoW character models.
 * Manages animation state machine and switches between M2 animations based on
 * movement state, combat state, and other entity conditions.
 */
UCLASS(BlueprintType)
class WOWASSETS_API UWowAnimationController : public UActorComponent
{
    GENERATED_BODY()

public:
    UWowAnimationController();

    /**
     * Initialize the controller with a skeletal mesh component and available animations.
     * Caches animations by their M2 AnimationId for quick lookup.
     */
    UFUNCTION(BlueprintCallable)
    void Initialize(USkeletalMeshComponent* InMeshComponent, const TArray<UAnimSequence*>& Animations);

    void InitializeRuntime(USkeletalMeshComponent* InMeshComponent, TSharedPtr<const FM2Data> Model);
    void InitializeFromController(USkeletalMeshComponent* InMeshComponent, const UWowAnimationController* Source);
    UWowM2AnimInstance* GetRuntimeInstance() const { return RuntimeInstance; }

    /**
     * Update animation state based on movement info and entity conditions.
     * Call this from Tick() or when movement state changes.
     */
    
    void UpdateAnimationState(const struct FWowMovementInfo& MovementInfo, bool bIsInCombat = false,
        bool bIsCasting = false, bool bUsePlayerFlightLocomotion = false);

    /**
     * Update animation state for local player based on UE5 character movement.
     * Translates UE5 movement component state to WoW animation state.
     */
    UFUNCTION(BlueprintCallable)
    void UpdateLocalPlayerState(class ACharacter* PlayerCharacter, bool bWalking = false, bool bInCombat = false,
        int32 PlayerFlightMovementFlags = 0);

    /**
     * Play a specific animation by M2 animation ID.
     * Returns true if animation was found and started.
     */
    UFUNCTION(BlueprintCallable)
    bool PlayAnimationById(EWowAnimId AnimId, bool bLooping = true);
    float PlayEmoteSequence(uint32 AnimationId);
    bool PlayStandPose(EWowAnimId AnimId, bool bLooping = true);
    bool PlayMountedRiderPose(int32 AnimationId);
    bool PlayMountHoverPose();

    /** Character pose from the spell's original precast/cast visual kit. */
    static int32 ResolveSpellAnimation(uint32 SpellId, bool bRelease);
    static FWowSpellAnimationPlan ResolveSpellAnimationPlan(uint32 SpellId, EWowSpellPosePhase Phase);
    bool PlaySpellAnimation(uint32 SpellId, bool bRelease = false);
    bool PlaySpellAnimationPhase(uint32 SpellId, EWowSpellPosePhase Phase, bool bRestart = true);
    void MaintainServerSpell(uint32 SpellId, uint8 Counter, bool bChannel);
    void UpdateServerSpell(uint32 SpellId, uint8 Counter, bool bChannel, double Ends, double Now);
    void ReleaseServerSpell(uint32 SpellId, uint8 Counter);
    void ClearServerSpell();
    void StopSpellAnimation(bool bImmediate = false);

    /**
     * Play attack animation with fallback chain.
     * Uses the equipped weapon sequence, with an unarmed fallback for creature models.
     * Returns true if any animation was successfully played.
     */
    UFUNCTION(BlueprintCallable)
    bool PlayAttackAnimation(EWowAnimId WeaponAttack = EWowAnimId::AttackUnarmed);
    void SetCombatReadyAnimation(EWowAnimId Ready);
    void UpdateDeathPose();
    void RestoreLivingPose();

    /**
     * Play wound animation with fallback chain.
     * Tries CombatWound -> StandWound
     * Returns true if any animation was successfully played.
     */
    UFUNCTION(BlueprintCallable)
    bool PlayWoundAnimation();

    /**
     * Get current animation state.
     */
    UFUNCTION(BlueprintCallable, BlueprintPure)
    EWowAnimState GetCurrentState() const { return CurrentState; }

    /**
     * Check if the controller has been initialized.
     */
    UFUNCTION(BlueprintCallable, BlueprintPure)
    bool IsInitialized() const { return MeshComponent != nullptr && (RuntimeInstance != nullptr || AllAnimations.Num() > 0); }

    /**
     * Check if a one-shot animation (attack, wound) is currently playing.
     * State machine updates should be skipped while this returns true.
     */
    UFUNCTION(BlueprintCallable, BlueprintPure)
    bool IsPlayingOneShot() const;

    /**
     * Get the animation cache for copying to another controller.
     */
    const TMap<int32, TObjectPtr<UAnimSequence>>& GetAnimationCache() const { return AnimationCache; }

    /** Get all animations (ordered by M2 track index) */
    const TArray<TObjectPtr<UAnimSequence>>& GetAllAnimations() const { return AllAnimations; }
    USkeletalMeshComponent* GetModelMesh() const {return MeshComponent;}
    TSharedPtr<const FM2Data> GetRuntimeModel() const {return RuntimeModel;}

    /** Set the animation ID mapping (M2 animID → track index) */
    void SetAnimationIdMap(const TMap<int32, int32>& InMap);

protected:
    UPROPERTY()
    TObjectPtr<UWowM2AnimInstance> RuntimeInstance;
    TSharedPtr<const FM2Data> RuntimeModel;

    /** Target skeletal mesh component */
    UPROPERTY()
    TObjectPtr<USkeletalMeshComponent> MeshComponent;

    /** All animations ordered by M2 track index */
    UPROPERTY()
    TArray<TObjectPtr<UAnimSequence>> AllAnimations;

    /** Cache of animations by M2 animation ID */
    UPROPERTY()
    TMap<int32, TObjectPtr<UAnimSequence>> AnimationCache;

    /** Current animation state */
    UPROPERTY(BlueprintReadOnly)
    EWowAnimState CurrentState = EWowAnimState::Idle;

    /** Currently playing animation */
    UPROPERTY(BlueprintReadOnly)
    TObjectPtr<UAnimSequence> CurrentAnimation;

    /** Jump sequence tracking */
    bool bJumpAirborne = false;
    bool bPlayingStandPose = false;
    EWowAnimId CombatReady = EWowAnimId::ReadyUnarmed;

    /** One-shot animation lock — prevents state machine from overriding non-looping anims */
    double OneShotEndTime = 0.0;
    bool bPlayingOneShot = false;

private:
    void UpdateLocomotion(EWowAnimState NewState, bool bDescending = false, bool bPlayerFlight = false);
    bool bPlayerFlightLocomotion = false;
    bool bServerSpellPose=false;
    uint32 ServerSpellId=0;
    uint8 ServerSpellCounter=0;
    EWowSpellPosePhase ServerSpellPhase=EWowSpellPosePhase::Precast;
    /** Determine animation state from movement info */
    EWowAnimState DetermineAnimationState(const struct FWowMovementInfo& MovementInfo, bool bIsInCombat,
        bool bIsCasting, bool bUsePlayerFlightLocomotion) const;

    /** Determine animation state from local player movement */
    EWowAnimState DetermineLocalPlayerState(class ACharacter* PlayerCharacter, bool bWalking,
        uint32 PlayerFlightMovementFlags) const;

    /** Get the best animation ID for a given state */
    EWowAnimId GetAnimationForState(EWowAnimState State) const;

    /** Switch to a new animation state */
    void SetAnimationState(EWowAnimState NewState, bool bForce = false);

    /** Check if character is moving based on movement info */
    bool IsMoving(const struct FWowMovementInfo& MovementInfo) const;

    /** Check if character is walking (vs running) based on movement flags and speed */
    bool IsWalking(const struct FWowMovementInfo& MovementInfo) const;
};
