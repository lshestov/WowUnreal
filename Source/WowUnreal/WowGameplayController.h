#pragma once
#include "CoreMinimal.h"
#include "WowSpellLaunch.h"
#include "WowTargetCycle.h"
#include "WowVehicleSpell.h"
#include "WowEntity.h"
#include "WowRemotePlayerAppearance.h"
#include "GameFramework/PlayerController.h"
#include "Fonts/SlateFontInfo.h"
#include "Math/InterpCurve.h"
#include "Components/PointLightComponent.h"
#include "WowAnimationController.h"
#include "WowEquipmentManager.h"
#include "WowKeyBindings.h"
#include "Formats/Dbc/AreaTriggerDbc.h"
#include "WowGameplayController.generated.h"

class UBoxComponent;
class UWowConnectionManager;
class AWowPlayerCharacter;
class UWowUIManager;
class UWowGameUI;
class AWowWorldManager;
class UWowDeathManager;
class UWowTooltipManager;
class UWowM2EmitterComponent;
class FMpqManager;
class FWowAssetCache;
class SWowCombatLog;
class SWowChatWindow;
struct FWowEntity;
struct FWowMovementInfo;
struct FWowGameObjectEntity;
struct FWowPosedGameObjectSelection;
struct FCollisionQueryParams;
struct FWowSpellLaunch;
struct FWowPetActionBarState;
class SWowActionBar;
class SWowCastBar;
class SWowMinimap;
class SWowPartyFrame;
class SWowPartyInvite;
class SWowDuelInvite;
class SWowTaxiMap;
class SWowQuestLog;
class SWowGuildRoster;
class SWowMailbox;
class SProgressBar;
class STextBlock;
class SBorder;
struct FWowFloatingTextInfo;

UCLASS()
class WOWUNREAL_API AWowGameplayController : public APlayerController
{
    GENERATED_BODY()
public:
    AWowGameplayController();
    virtual void BeginPlay() override;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;
    virtual void Tick(float DeltaTime) override;
    virtual void SetupInputComponent() override;
    virtual void UpdateHiddenComponents(const FVector& ViewLocation, TSet<FPrimitiveComponentId>& HiddenComponents) override;

    /** Override to catch all input regardless of input mode */
    virtual bool InputKey(const FInputKeyEventArgs& Params) override;
    virtual void FlushPressedKeys() override;
    virtual void ProcessPlayerInput(float DeltaTime,bool bGamePaused) override;
    TMap<FKey,FKey> HeldBindingKeys;
    TMap<FKey, FWowKeyBindings::FSpecialBinding> HeldSpecialBindings;
    TSet<FKey> PressedBindingKeys, HeldBindingCommands, PulsedBindingKeys;
    TMap<FKey, int32> HeldBonusButtons;
    bool bProbeSyntheticKeyboard=false;
    bool CanAcceptNativeCharacter() const { return !WorldCinematic && (!GameplayProbe || bProbeSyntheticKeyboard); }

    /** Connection manager for sending movement packets */
    UPROPERTY()
    TObjectPtr<UWowConnectionManager> ConnectionManager;
    // The -testscene=ui preview renders the stock HUD with a disconnected local fixture.
    bool bOfflineUiPreview = false;

    /** UI manager for event dispatch */
    UPROPERTY()
    TObjectPtr<UWowUIManager> UIManager;

    /** Death manager for player death handling */
    UPROPERTY()
    TObjectPtr<UWowDeathManager> DeathManager;

    /** Tooltip manager for entity tooltips */
    UPROPERTY()
    TObjectPtr<UWowTooltipManager> TooltipManager;

    /** Game UI manager for WoW-style windows */
    UPROPERTY()
    TObjectPtr<UWowGameUI> GameUI;

    /** Wire entity events from the packet handler (call after setting ConnectionManager) */
    void BindEntityEvents();
    void SetSitOrDescendInput(bool bPressed);
    void CancelAutoFollow();
    void PrepareCharacterSelect();
    bool ConfigureNpcCapture(uint32 DisplayId, uint64 Guid = 0);
    void LogNpcCapture() const;
    void LogHudCapture() const;
    void InteractWithTarget();
    uint64 GetWorldUnitAtScreen(float MouseX, float MouseY) const;
    bool IsNpcCaptureMoving() const;

private:
    friend struct FWowGameplayProbe;
    friend class FIdleWowAutoFollowTest;
    friend class FWowPersistentSpellDepthTest;
    uint64 AutoFollowGuid = 0;
    TWeakObjectPtr<AWowPlayerCharacter> AutoFollowCharacter;
    bool bAutoFollowMoving = false;
    void StartAutoFollow(uint64 Guid);
    void UpdateAutoFollow();
    bool CanAutoFollowOnGround(const AWowPlayerCharacter* Character) const;
    bool IsBindingKeyHeld(const FKey& Key) const;
    bool DispatchDiscreteBinding(const FString& Action, const FKey& Virtual, bool bDown);
    void DispatchActionButtonBinding(int32 Slot, bool bBonus, bool bDown);
    void RunBindingCommand(const FString& Command, bool bDown);
    void CancelScriptBindings();
    TSet<FKey> ScriptBindingKeys;
    TSet<int32> ScriptActionButtons, ScriptBonusButtons;
    friend class FIdleWowDeathLifetimeTest;
    friend class FIdleWowFeignDeathPoseTest;
    friend class FIdleWowWorldPickTest;
    friend class FIdleWowCameraOccludingPlayer;
    friend struct FWowViewDepthSnapshot;
    friend class FIdleWowMouseTargetPolicyTest;
    friend class FIdleWowCorpseLootInteractionTest;
    friend class FIdleWowNativeBindingsTest;
    friend class FIdleWowNpcFacingTest;
    friend class FIdleWowRemotePlayerSpawnFloorTest;
    friend class FIdleWowRemotePlayerAppearanceTest;
    friend class FIdleWowRemotePlayerItemCrowdTest;
    friend class FIdleWowLocalOutfitTest;
    friend class FIdleWowInvisibleCreatureModelTest;
    friend class FIdleWowSelfBotMovementTest;
    friend class FIdleWowNpcFamilyScaleTest;
    friend class FIdleWowMountedActors;
    friend class FIdleWowGameObjectDespawnVisual;
    friend class FIdleWowGameObjectQuestgiver;
    friend class FIdleWowBarberChairTest;
    friend class FIdleWowGameObjectPosedSelection;
    friend class AWowPlayerCharacter;
    friend class FQueuedMeleeFeedbackTest;
    TSharedPtr<struct FWowWorldCinematic> WorldCinematic;
    void TickWorldCinematic();
    void EndWorldCinematic(bool bNotifyServer);
    void RequestCinematicStop();

    TSharedPtr<struct FWowGameplayProbe> GameplayProbe;
    bool bGameplayProbeChecked=false;
    TOptional<FVector2D> GameplayProbePointer;
    void InitializeGameplayProbe();
    void TickGameplayProbe();
#if !UE_BUILD_SHIPPING
    void MarkGameplayProbeWorldVerify();
    void ObserveGameplayProbeInput(bool bGamePaused);
    bool IsProbeModifierDown(const FKey& Key) const;
    bool IsGameplayKeyboardConsumedByUi() const;
#endif
    double LastUiMilliseconds=0;
    double LastOnUpdateMilliseconds=0,LastHoverMilliseconds=0,LastLayoutMilliseconds=0,LastWidgetMilliseconds=0;
    uint32 LastSentMovementFlags=0;
    float LastSentOrientation=0;
    float LastSentPitch=0;
    double MovementFallStarted=0;
    double LastMovementPacketTime=0;
    float MovementJumpZSpeed=0;
    TWeakObjectPtr<AActor> NpcCaptureTarget;
    TWeakObjectPtr<class ACameraActor> NpcCaptureCamera;
    void UpdateNpcCaptureCamera();
    void UpdateEntityGrounding();
    TMap<uint64, float> NpcGroundOffsets;
    TMap<uint64, float> NpcReferenceFeet;
    int32 NpcGroundCursor = 0;
    double NpcGroundingMilliseconds = 0;

public:

    /** Initialize all managers */
    void InitializeManagers();

    /** Currently targeted entity GUID */
    UPROPERTY()
    uint64 TargetGuid = 0;

    /** Add a message to the combat log */
    void AddCombatMessage(const FString& Message, const FLinearColor& Color);

    /** Combat log widget for displaying spell casts, damage, etc. */
    TSharedPtr<SWowCombatLog> CombatLog;

    /** Chat window widget with input and channel support */
    TSharedPtr<SWowChatWindow> ChatWindow;

    /** Action bar widget */
    TSharedPtr<SWowActionBar> ActionBarWidget;

    /** Minimap widget */
    TSharedPtr<SWowMinimap> MinimapWidget;

    /** Party frame widget */
    TSharedPtr<SWowPartyFrame> PartyFrameWidget;

    /** Tracks whether the current raid roster already requested icon sync */
    bool bRaidIconsRequested = false;
    uint64 LastRaidGroupGuid = 0;
    uint64 LastKnownLocalPetGuid = 0;
    uint64 LastKnownLocalCharmGuid = 0;
    uint64 LastKnownLocalCritterGuid = 0;
    uint32 LastKnownLocalMountAura = 0;

    /** Party invite dialog widget */
    TSharedPtr<SWowPartyInvite> PartyInviteWidget;
    TSharedPtr<SWowDuelInvite> DuelInviteWidget;
    TSharedPtr<SWidget> DuelInviteViewportWidget;
    TSharedPtr<SBorder> DuelStatusBorder;
    TSharedPtr<STextBlock> DuelStatusText;
    TSharedPtr<SWidget> DuelStatusViewportWidget;
    FString DebugDuelPreviewMode;
    bool bDebugDuelPreviewApplied = false;
    TSet<uint64> PendingDuelNameQueries;

    /** Taxi map widget */
    TSharedPtr<SWowTaxiMap> TaxiMapWidget;

    /** Quest log widget */
    TSharedPtr<SWowQuestLog> QuestLogWidget;

    /** Quest tracker widget */
    TSharedPtr<SVerticalBox> QuestTrackerWidget;

    /** Experience bar widgets */
    TSharedPtr<SProgressBar> XPBar;
    TSharedPtr<STextBlock> XPText;

    /** Spellbook widget */
    TSharedPtr<class SWowSpellbook> SpellbookWidget;

    /** Talent window widget */
    TSharedPtr<class SWowTalentWindow> TalentWindowWidget;

    /** Guild roster widget */
    TSharedPtr<class SWowGuildRoster> GuildRosterWidget;

    /** Mailbox widget */
    TSharedPtr<class SWowMailbox> MailboxWidget;

    /** Cast a spell on the current target (or self if no target) */
    UFUNCTION(BlueprintCallable)
    void CastSpell(int32 SpellId);

    /** Start auto-attack on targeted entity (right-click) */
    void StartAutoAttack();

    /** Stop auto-attack */
    void StopAutoAttack();

    /** Get auto-attack state */
    UFUNCTION(BlueprintCallable)
    bool IsAutoAttacking() const { return bIsAutoAttacking; }

private:
    // Movement sync
    void SendMovementUpdate(bool bSendRegularMovement, bool bCheckAreaTriggers);
    void RegisterTransportSurface(uint64 Guid, AActor& Actor);
    uint64 GetTransportSurfaceGuid(AActor* Actor) const;
    bool IsTransportFloorPending(const FVector& Feet, float MaxRise) const;
    uint64 ResolveLocalTransportSpawn(FVector& Feet, float& Orientation) const;
    friend class AWowLoginController;
    friend class UWowPlayerMovementComponent;
    TMap<TWeakObjectPtr<AActor>, uint64> TransportSurfaceGuids;
    bool bAwaitingTransportWorldSpawn = false;
    uint32 UpdateAreaTriggers(const FVector& WowPosition);
    FAreaTriggerDbc AreaTriggers;
    bool bLoadedAreaTriggers = false;
    uint32 ActiveAreaTriggerId = 0;
    float AreaTriggerTimer = 0.0f;
    FVector LastSentPosition = FVector::ZeroVector;
    float MovementSyncTimer = 0.0f;
    float MovementSyncInterval = 0.2f; // 200ms heartbeat // 500ms heartbeat

    // Keep-alive
    float KeepAliveTimer = 0.0f;
    float KeepAliveInterval = 30.0f;

    // Aura display update
    float AuraUpdateTimer = 0.0f;
    float AuraUpdateInterval = 0.5f;

    // Delayed health/mana event firing (to ensure bars update after login)
    FTimerHandle DelayedHealthUpdateTimer;
    bool bDelayedHealthUpdateFired = false;
    int32 LastHudForm = -1;

    // Server position sync
    void OnLoginVerifyWorld(uint32 MapId, float X, float Y, float Z, float Orientation);
    void OnRealmClockChanged();
    void OnEntityUpdated(const FWowEntity& Entity);
    void OnLocalMonsterMove(const FWowMovementInfo& Movement);
    TOptional<FWowVehicleSpellTrajectory> BuildVehicleSpellTrajectory(const FWowEntity& Base, const struct FSpellDbcEntry& Spell) const;
    uint64 DrivenVehicleGuid = 0;
    uint64 ControlledUnitGuid = 0;
    TWeakObjectPtr<AWowPlayerCharacter> ControlledUnitMover;
    FRotator PlayerCameraRotationBeforeControl = FRotator::ZeroRotator;
    bool bControlledUnitInputAllowed = false;
    void UpdateControlledUnitMovement();
    void ClearControlledUnitMovement(bool bNotifyRealm);
    bool bVehicleHidRider = false;
    void OnLocalFlightPermissionChanged(bool bCanFly, FWowMovementInfo& Report);
    void OnLocalRootChanged(bool bRooted, FWowMovementInfo& Report);
    void OnLocalCollisionHeightChanged(float Height, FWowMovementInfo& Report);
    void OnLocalSurfaceEffectsChanged(uint32 Flags, FWowMovementInfo& Report);
    bool CaptureMovementOrderPose(const AWowPlayerCharacter& LocalCharacter, FWowMovementInfo& Report) const;
    void UpdateLocalSplineMovement(float DeltaTime);
    void ApplyLocalSplinePose(AWowPlayerCharacter& LocalCharacter, const FWowMovementInfo& Movement);

    // Teleport handling
    void OnTeleportRequest(uint64 Guid, uint32 Flags, uint32 Time, FVector Position, float Orientation);
    void OnMapTransfer(uint32 MapId, float X, float Y, float Z, float Orientation, uint32 TransportEntry);
    void SendWorldportAck();
    bool bHasServerPosition = false;

public:
    /** Deferred spawn: store the position but don't teleport yet */
    bool bDeferSpawnTeleport = false;
    FVector DeferredSpawnPos = FVector::ZeroVector;
    float DeferredSpawnOrientation = 0.0f;
    bool bHasDeferredSpawn = false;

    /** Apply the deferred spawn position now (called by LoginController after terrain loads) */
    void ApplyDeferredSpawn();

    /** Create and show the action bar widget */
    void CreateActionBarWidget();

    /** Create and show the minimap widget */
    void CreateMinimapWidget();

    /** Create and show the chat window */
    void CreateChatWindow();

    /** Create target frame widget */
    void CreateTargetFrame();

    /** Update target frame display */
    void UpdateTargetFrame();

    /** Set target and update UI highlighting */
    void SetTarget(uint64 NewTargetGuid, bool bUpdateConnection=true);

    /** Handle keyboard input for action bar slots */
    void HandleActionBarInput();

private:
    // Action bar input handling
    void OnActionSlot1() { CastSpellFromSlot(0); }
    void OnActionSlot2() { CastSpellFromSlot(1); }
    void OnActionSlot3() { CastSpellFromSlot(2); }
    void OnActionSlot4() { CastSpellFromSlot(3); }
    void OnActionSlot5() { CastSpellFromSlot(4); }
    void OnActionSlot6() { CastSpellFromSlot(5); }
    void OnActionSlot7() { CastSpellFromSlot(6); }
    void OnActionSlot8() { CastSpellFromSlot(7); }
    void OnActionSlot9() { CastSpellFromSlot(8); }
    void OnActionSlot0() { CastSpellFromSlot(9); }
    void OnActionSlotMinus() { CastSpellFromSlot(10); }
    void OnActionSlotEquals() { CastSpellFromSlot(11); }

    void CastSpellFromSlot(int32 SlotIndex);
    void ExecuteActionSlot(int32 SlotIndex);

    // Name query handling
    void OnPlayerNameReceived(uint64 Guid, const FString& Name);
    void OnCreatureNameReceived(uint32 Entry, const FString& Name, const FString& Title);

private:
    void ApplyDeferredSpawn_Internal(const FVector& SpawnPos, float Orientation);

    // Server position correction
    FVector LastServerPosition = FVector::ZeroVector;
    float ServerCorrectionThreshold = 500.0f; // 5 WoW yards — teleport if diverged

    // Opcode → UI event forwarding
    void OnOpcodeReceived(uint16 Opcode);

    // Targeting
    void OnLeftClick();
    void OnLeftClickReleased();
    void TryTargetUnderCursor();
    uint64 TraceWorldUnit(const FVector& Start, const FVector& End, const UBoxComponent* IgnoredCameraSelection = nullptr) const;
    bool CanHideCameraOccludingPlayer() const;
    const UBoxComponent* GetSelectionToIgnoreForCameraPick() const;
    void HideCameraOccludingPlayer(const FVector& ViewLocation, TSet<FPrimitiveComponentId>& HiddenComponents);
    const AActor* GetCameraOccludingPlayer() const;
    bool IsCameraOccludingPlayerMesh(const class UMeshComponent& Mesh) const;
    TWeakObjectPtr<UBoxComponent> CameraOccludingSelection;
    uint64 TracePosedGameObjects(const FVector& Start, const FVector& End, FCollisionQueryParams& Query, FHitResult& Hit) const;
    void TryTargetAtScreen(float MouseX,float MouseY);
    int64 GetUiFrameUnderCursor() const;
    bool IsPointerOverNativeWindow(FVector2D* OutViewportPixel = nullptr, bool bUseLiveSlateCursor = false) const;
    bool HandleUiMousePress(const FString& Button, int64& PressedFrameHandle, bool bAllowDragDrop);
    bool HandleUiMouseRelease(const FString& Button, int64& PressedFrameHandle);
    bool RequestCursorItemDeletion();

    // Entity model spawning
    void OnEntityCreated(const FWowEntity& Entity);
    void SyncGameObjectVisual(const FWowGameObjectEntity& Entity);
    void RefreshQuestObjectSelection();
    void UpdateTransportGameObject(FWowGameObjectEntity& Entity, const FWowGameObjectEntity& Surface);
    void TickTransportVisuals();
    void SyncTransportRoute(const FWowGameObjectEntity& Entity);
    AActor* SpawnTransportVisual(const FString& Path, const FTransform& Transform);
    void ReadGameObjectDisplayModels();
    struct FTransportPlayback
    {
        TSharedPtr<struct FWowTransportRoute> Route;
        FVector Origin = FVector::ZeroVector;
        double Facing = 0, SampleReceivedAt = 0;
        FString Model;
        bool FailedVisual = false;
    };
    TMap<uint64,FTransportPlayback> TransportPlayback;
    TMap<uint32,TSharedPtr<struct FWowTransportRoute>> TransportRoutes;
    void StartGameObjectDespawn(const FWowGameObjectEntity& Entity, AActor& Actor);
    void StartFishingAnimation(const FWowGameObjectEntity& Entity, AActor& Actor);
    void SyncActiveFishingNode(uint64 Guid);
    void SyncGameObjectAnimation(const FWowGameObjectEntity& Entity, AActor& Actor, bool bOpen, bool bInitial);
    bool RetireGameObjectVisual(AActor& Actor);
    void ClearRetiringGameObjectVisuals();
    void InteractWithGameObject(const FWowEntity& Entity);
    void CheckGuildBankInteraction(uint64 Guid);
    struct FPendingKeyUse
    {
        uint64 Player, Object, Key;
        uint32 Entry;
        uint8 State;
        double Expires;
        TWeakObjectPtr<AActor> Actor;
    };
    TOptional<FPendingKeyUse> PendingKeyUse;
    void ResumePendingKeyUse();
    void UpdateGameObjectHover(uint64 Guid);
    bool CanTargetGameObjectWithItem(uint64 Guid);
    const TArray<FIntVector4>* GetGameObjectLockRequirements(uint32 LockId);
    TWeakObjectPtr<AActor> HoveredGameObject;
    int32 HoveredComponentCount = 0;
    TArray<TWeakObjectPtr<class UMeshComponent>> HighlightedObjectMeshes;
    TMap<uint32, FString> GameObjectDisplayModels;
    TMap<uint32, FBox> GameObjectDisplayBounds;
    TMap<uint32, TArray<FIntVector4>> GameObjectLocks;
    bool bReadGameObjectLocks = false;
    TMap<uint64, uint32> AppliedGameObjectDespawnRevisions;
    TMap<uint64, uint32> AppliedFishingAnimationRevisions;
    uint64 ActiveFishingNodeGuid = 0;
    TWeakObjectPtr<AActor> UsedFishingNode;
    TArray<TWeakObjectPtr<AActor>> RetiringGameObjectVisuals;
    bool bReadGameObjectDisplayModels = false;
    bool bReadGameObjectDestructibleModels = false;
    TMap<uint32, FIntVector4> GameObjectDestructibleModels;
    void OnEntityDestroyed(uint64 Guid);
    void SpawnEntityModel(const FWowEntity& Entity);
    void InstallEntityModel(const FWowEntity& Entity, AActor* SpawnedActor);
    void ObserveRemotePlayerAppearance(const FWowEntity& Entity);
    void ClearRemotePlayerItemWaiters(uint64 Guid, TConstArrayView<uint32> RetainedEntries = {});
    TArray<uint32> TakeRemotePlayerItemQueries(double Now);
    void OnRemotePlayerItemTemplate(uint32 Entry);
    void UpdateRemotePlayerModels();
    void RefreshRemotePlayerModel(const FWowEntity& Entity);
    void SetupLocalPlayerCharacterModel(const FWowEntity& Entity);
    void UpdateWorldHandEquipment(const FWowEntity& Entity, AActor* Actor, bool bLocalPlayer = false);
    void ClearWorldHandEquipment(uint64 Guid);
    bool UpdateMountedActor(const FWowEntity& Entity, AActor& Rider, UWowAnimationController& RiderAnimation);
    bool UpdateVehicleRiderPresentation(const FWowEntity& Rider, const FWowEntity& Vehicle, AActor& Actor, UWowAnimationController& Animation);
    void ClearVehicleRiderPresentation(uint64 Guid);
    void ClearMountedActor(uint64 Guid);
    void ClearMountedActors();
    struct FMountedActor
    {
        uint32 DisplayId = 0;
        TWeakObjectPtr<AActor> Actor;
        TWeakObjectPtr<USkeletalMeshComponent> MountMesh;
        TWeakObjectPtr<USkeletalMeshComponent> RiderMesh;
        TWeakObjectPtr<USceneComponent> RiderParent;
        FName RiderSocket;
        FTransform GroundedRiderTransform;
        FVector SeatOffset = FVector::ZeroVector;
        FVector MountedRiderScale = FVector::OneVector;
        double CapsuleHalfHeight = 0.0;
        double VisualFlightPitch = 0.0;
        double FlightOrientationStarted = 0.0;
        double CombinedFlightStarted = 0.0;
        int32 FlightOrientationDirection = 0;
        uint32 CombinedFlightInput = 0;
        int32 LastReportedRiderPose = INDEX_NONE;
        bool bWasFlying = false;
        bool bFlightReported = false;
        bool bGroundOrientationReported = false;
        bool bFlightOrientationReported = false;
        bool bCombinedFlightReported = false;
    };
    TMap<uint64, FMountedActor> MountedActors;
    struct FVehicleRiderPresentation
    {
        TWeakObjectPtr<USkeletalMeshComponent> RiderMesh, SeatMesh;
        TWeakObjectPtr<class UWowM2AnimInstance> SeatAnimation;
        TWeakObjectPtr<USceneComponent> GroundParent;
        FName GroundSocket;
        FTransform GroundTransform;
        double CapsuleHalfHeight = 0.;
        double ReportPoseAt = 0.;
    };
    TMap<uint64, FVehicleRiderPresentation> VehicleRiderPresentations;
    struct FHandItemVisual
    {
        TWeakObjectPtr<USceneComponent> Weapon;
        uint32 Id = 0;
        TArray<TWeakObjectPtr<UWowM2EmitterComponent>> Effects;
        void Reset();
    };
    void UpdateHandItemVisual(FHandItemVisual& Visual, const FWowEquipmentManager::FWorldHandSlot& Slot, uint32 Enchantments);
    void StartHandItemTrails(AActor& Actor, uint64 CasterGuid, const struct FSpellVisualKitDbcEntry& Kit);
    struct FWorldHandEquipment
    {
        TWeakObjectPtr<USkeletalMeshComponent> Mesh;
        FWowEquipmentManager::FWorldHandSlot Slots[3];
        FHandItemVisual Visuals[3];
        TWeakObjectPtr<class UWowItemMotionTrailComponent> Trails[2];
    };
    TMap<uint64, FWorldHandEquipment> WorldHandEquipment;
    FTimerHandle LocalPlayerModelRetry;
    TArray<uint32> LocalPlayerAppearance;
    TArray<uint32> BarberPreviewAppearance;
    TWeakObjectPtr<AWowPlayerCharacter> BarberCameraPawn;
    uint32 BarberPresentationRevision = 0;
    bool IsBarberPreviewFor(const FWowEntity& Entity) const;
    void UpdateBarberPresentation();
    void CancelBarberShopForMovement();
    void CacheWorldResources();

    // Entity movement interpolation
    FVector ResolveRemotePlayerSpawnPosition(const FWowEntity& Entity, const FVector& Position);
    TMap<uint64, double> RemotePlayerSpawnFloorOffsets;
    void UpdateEntitySplineMovement(float DeltaTime);
    void UpdateEntityFacing(const FWowEntity& Entity, AActor* Actor) const;

    // Animation state management
    void UpdateEntityAnimations();
    void UpdatePlayerAnimations();

    UPROPERTY()
    TMap<uint64, TObjectPtr<AActor>> SpawnedEntityActors;
    TMap<uint64, TSharedPtr<FWowPosedGameObjectSelection>> PosedGameObjectSelections;
    TMap<uint64, uint32> RenderedCreatureDisplays;

    struct FRemotePlayerModel
    {
        FWowRemotePlayerAppearance Desired;
        TOptional<FWowRemotePlayerAppearance> Rendered;
        TArray<WowBodyItemVisual::FDisplay, TInlineAllocator<UE_ARRAY_COUNT(WowBodyItemVisual::Slots)>> RenderedBody;
        TArray<uint32, TInlineAllocator<UE_ARRAY_COUNT(WowBodyItemVisual::Slots)>> WaitingFor;
    };
    TMap<uint64, FRemotePlayerModel> RemotePlayerModels;
    TMultiMap<uint32, uint64> RemotePlayerItemWaiters;
    TArray<uint32> RemotePlayerItemQueries;
    static constexpr double RemotePlayerItemQueryBurst = 4.0;
    double RemotePlayerItemQueryCredit = RemotePlayerItemQueryBurst;
    TOptional<double> RemotePlayerItemQueryTime;
    TSet<uint64> DirtyRemotePlayerModels;

    struct FUnitOverhead
    {
        TWeakObjectPtr<class UBoxComponent> Selection;
        TWeakObjectPtr<class UStaticMeshComponent> Marker;
        FName MarkerModel;
        FInterpCurveFloat MarkerHeight;
        float MarkerPeriod = 0;
        FText Name;
        FText Subtitle;
        FLinearColor Color = FLinearColor::White;
        bool ShowName = false;
        uint64 LastNamePaint = 0;
        FVector4 NamePixelRect = FVector4(0, 0, 0, 0);
    };
    TMap<uint64, FUnitOverhead> UnitOverheads;
    friend class SWowUnitNameLayer;
    TSharedPtr<class SWowUnitNameLayer> UnitNameLayer;
    void RemoveUnitNameLayer();
    double NextOverheadUpdate = 0;
    void ApplyUnitScale(AActor* Actor, const FWowEntity& Entity);
    void RefreshUnitOverheads();

    FMpqManager* CachedMpq = nullptr;
    FWowAssetCache* CachedAssetCache = nullptr;

    // Cast bar widget
    TSharedPtr<SWowCastBar> CastBarWidget;

    /** Target frame widgets */
    TSharedPtr<class STextBlock> TargetFrameText;
    TSharedPtr<class SProgressBar> TargetHealthBar;
    TSharedPtr<class STextBlock> TargetHealthText;

    /** Player frame widgets */
    TSharedPtr<class SProgressBar> PlayerHealthBar;
    TSharedPtr<class STextBlock> PlayerHealthText;
    TSharedPtr<class STextBlock> PlayerNameText;

    /** Aura display widgets */
    TSharedPtr<class SHorizontalBox> PlayerBuffBar;
    TSharedPtr<class SHorizontalBox> TargetBuffBar;
    void UpdateAuraDisplay();

    // Target selection highlight
    UPROPERTY()
    TObjectPtr<class UProceduralMeshComponent> TargetHighlightCircle;
    void UpdateTargetHighlight();
    void AlignTargetHighlightToFloor();

    enum class EGroundSpellReticle : uint8 { Hidden, Valid, OutOfRange };
    bool TraceGroundSpellSurface(const FVector2D& Pointer, FHitResult& Hit) const;
    void UpdateGroundSpellReticle();
    void SetGroundSpellReticleState(EGroundSpellReticle State, uint32 Spell = 0, uint64 Caster = 0,
        float Radius = 0.0f, double Distance = -1.0);
    UPROPERTY(Transient)
    TObjectPtr<class UProceduralMeshComponent> GroundSpellReticle;
    UPROPERTY(Transient)
    TObjectPtr<class UTexture2D> GroundSpellReticleValidTexture;
    UPROPERTY(Transient)
    TObjectPtr<class UTexture2D> GroundSpellReticleInvalidTexture;
    TWeakObjectPtr<class UPrimitiveComponent> GroundSpellReticleSurface;
    FVector GroundSpellReticleCenter = FVector::ZeroVector;
    double NextGroundSpellProjection = 0.0;
    float GroundSpellReticleRadius = 0.0f;
    uint64 GroundSpellReticleCaster = 0;
    uint32 GroundSpellReticleSpell = 0;
    uint8 GroundSpellReticleTexturesLoaded = 0;
    EGroundSpellReticle GroundSpellReticleState = EGroundSpellReticle::Hidden;

    // Death + looting
    void OnEntityDeath(uint64 Guid);
    void HandleTargetDeath(const FWowEntity& Unit);
    TSet<uint64> TargetDeathGuids;
    TSet<uint64> DeadEntityGuids; // Entities that died and are lootable corpses

    // Mouse click polling (reliable across all input modes)
    bool bLeftMouseWasDown = false;
    bool bRightMouseWasDown = false;

    // Combat state
    bool bIsAutoAttacking = false;
    uint64 AutoAttackTargetGuid = 0;
    bool bWasInCombat = false;
    bool bPlayerHealthInitialized = false;

    // Spell casting
    bool bIsCasting = false;
    int32 CurrentSpellId = 0;
    float CastStartTime = 0.0f;
    float CastDuration = 0.0f;

    // Combat log event handlers
    void OnSpellStart(uint64 CasterGuid, uint32 SpellId, uint32 CastFlags, int32 CastTime);
    void OnSpellGo(const FWowSpellLaunch& Launch);
    void OnSpellFailure(uint64 CasterGuid, uint32 SpellId, uint8 FailureReason);
    void OnAttackerStateUpdate(uint64 AttackerGuid, uint64 VictimGuid, uint32 HitInfo, uint32 Damage);
    void OnServerAttackStart(uint64 AttackerGuid, uint64 VictimGuid);
    void OnServerAttackStop(uint64 AttackerGuid, uint64 VictimGuid);
    void OnChatMessage(uint8 Type, uint32 Language, uint64 SenderGuid, const FString& SenderName, const FString& Message, const FString& Channel, uint32 Achievement, uint32 SenderContext = 0);
    void OnQuestRewarded(uint32 QuestId, uint32 Experience);
    void OnQuestInvalid(uint32 Reason);
    void OnQuestFailed(uint32 QuestId, uint32 Reason);
    void ShowQuestFailure(uint32 QuestId, const TCHAR* MessageKey);
    void FinishRejectedQuestDialog(uint32 QuestId);
    void OnEmote(uint64 EntityGuid, uint32 EmoteId);
    void OnInitialSpells(const TArray<uint32>& SpellIds);
    void OnActionButtonsUpdated();
    void OnPetBarUpdated(const FWowPetActionBarState& PetActionBar);

    /** Play emote animation on a character actor */
    float PlayEmoteAnimation(AActor* CharacterActor, uint32 EmoteId);

    struct FDialogEmoteQueue
    {
        TArray<FWowDialogEmote> Emotes;
        int32 Next=0;
        double DueAt=0;
    };
    TMap<uint64,FDialogEmoteQueue> DialogEmoteQueues;
    void QueueDialogEmotes(uint64 Guid,const TArray<FWowDialogEmote>& Emotes);
    void UpdateDialogEmotes();

    /** Map stand state to animation ID */
    EWowAnimId GetAnimationIdForStandState(uint8 StandState);

    // Party/Group event handlers
    void OnGroupUpdated();
    void OnRaidTargetsUpdated(const FWowRaidTargetState& RaidTargets);
    void OnReadyCheckUpdated(const FWowReadyCheckState& ReadyCheck);
    void OnDuelUpdated(const FWowDuelState& DuelState);
    void OnGroupInviteReceived(const FString& InviterName);
    void OnPartyCommandResult(uint8 Command, const FString& PlayerName, uint8 Result);

    // Taxi event handlers
    void OnTaxiNodesShown(uint64 NpcGuid, uint32 CurrentNodeId);
    void OnTaxiActivateReply(uint8 Result);

    /** Create and show party frame */
    void CreatePartyFrame();
    void CreateDuelStatusOverlay();
    void HideDuelInvite();
    void RefreshDuelUi();
    FString GetPlayerDisplayName(uint64 Guid) const;
    void MaybeRequestDuelPlayerName(const FWowDuelState& DuelState);
    void MaybeApplyDebugDuelPreview();

    /** Create experience bar */
    void CreateXPBar();

    /** Update experience bar (throttled) */
    void UpdateXPBar();

    /** Handle Enter key for chat input */
    void OnEnterKey();

    /** Handle B key for bag window */
    void OnBagKey();

    /** Handle C key for character panel */
    void OnCharacterKey();

    /** Handle L key for quest log */
    void OnQuestLogKey();

    /** Create and show quest log */
    void CreateQuestLog();

    /** Create quest tracker widget */
    void CreateQuestTracker();

    /** Update quest tracker widget */
    void UpdateQuestTracker();

    /** Handle P key for spellbook */
    void OnSpellbookKey();
    void OnEscapeKey();

    /** Create spellbook widget */
    void CreateSpellbook();

    /** Handle N key for talent window */
    void OnTalentKey();

    /** Create talent window widget */
    void CreateTalentWindow();

    /** Handle J key for guild roster */
    void OnGuildRosterKey();

    /** Create guild roster widget */
    void CreateGuildRoster();

    /** Show mailbox for a mailbox NPC or mailbox gameobject */
    void ShowMailbox(int64 MailboxGuid);

    /** Create mailbox widget */
    void CreateMailbox();

    /** Handle player inventory updates from server */
    UFUNCTION()
    void OnPlayerInventoryUpdated();

    struct FHudUnitResources
    {
        uint64 Guid = 0;
        int32 Health = 0;
        int32 MaxHealth = 0;
        uint8 PowerType = 0;
        int32 Power[7] = {};
        int32 MaxPower[7] = {};
    };
    FHudUnitResources PlayerHudResources;
    FHudUnitResources TargetHudResources;
    void RefreshUnitFrameResources(const FWowUnitEntity& Unit);

    struct FPetPowerState
    {
        uint64 Guid = 0;
        uint8 Type = 0;
        int32 Current[7] = {};
        int32 Maximum[7] = {};
    };
    FPetPowerState LastPetPower;
    void RefreshPetPower(uint64 UpdatedGuid, bool bRefreshPetFrame = false);

    /** Handle guild roster updates from server */
    UFUNCTION()
    void OnGuildRosterUpdated();

    /** Handle input mode changes from chat window */
    void OnChatInputModeChanged(bool bGameAndUI);
    void OnEntityHealthChanged(const FWowEntity& Entity, int32 OldHealth, int32 NewHealth);


    void OnRightClick();
    void OnRightClickReleased();
    void OnTabTarget();
    void SelectNearestTarget(EWowTargetSearch Search, bool bReverse);
    FWowTargetCycle TargetCycle;

    // Minimap input
    void OnToggleMap(); // 'M' key handler

    // Spell visual effects
    const struct FSpellVisualDbcEntry* SpellVisual(uint32 Spell) const;
    AActor* SpellActor(uint64 Guid) const;
    void OnDirectSpellVisual(uint64 Guid, uint32 KitId, bool bImpact);
    FVector SpellAttachment(AActor* Actor,uint32 Attachment,const FVector& Offset=FVector::ZeroVector) const;
    enum class ESpellModelDepth : uint8 { Existing, Persistent };
    UWowM2EmitterComponent* SpawnSpellModel(AActor* Actor,uint32 Effect,uint32 Attachment,float Duration,bool WorldSpace=false,
        const FVector& Position=FVector::ZeroVector,const FString& ModelPath=FString(),bool bPreserveImpact=false,
        ESpellModelDepth Depth=ESpellModelDepth::Existing);
    TArray<TWeakObjectPtr<UWowM2EmitterComponent>> SpawnSpellKit(AActor* Actor,uint32 Kit,float Duration,const TCHAR* Phase,
        uint32 Spell,uint64 Caster,uint8 Counter,bool WorldSpace=false,const FVector& Position=FVector::ZeroVector,
        bool bPreserveImpact=false,ESpellModelDepth Depth=ESpellModelDepth::Existing);
    void TransferSpellImpacts(AActor* Previous,AActor* Replacement);
    void ClearSpellImpacts(const AActor* Target = nullptr);
    struct FSpellImpactEffect
    {
        TWeakObjectPtr<UWowM2EmitterComponent> Component;
        TWeakObjectPtr<AActor> Target;
        uint32 Attachment = 0;
        bool bWorldSpace = false;
    };
    TArray<FSpellImpactEffect> SpellImpactEffects;
    UPROPERTY(Transient) TObjectPtr<AActor> SpellImpactOwner;
    void SpellImpact(const FWowSpellLaunch& Launch,uint64 Target,bool Hit,const FVector& Position,bool Ground=false);
    void UpdateSpellEffects();
    void SynchronizeSpellAnimation(uint64 Guid);
    void UpdateSpellAnimations();
    TMap<uint64,FWowSpellLaunch> LastVisualLaunches;
    struct FVisualState {uint64 Unit=0,Caster=0; uint32 Spell=0,DoneKit=0,RequiredAuraVisionMask=0; uint8 Counter=0; bool Channel=false; double Updated=0,Accumulator=0; TArray<TWeakObjectPtr<UWowM2EmitterComponent>> Components;};
    TMap<FString,FVisualState> PersistentSpellEffects;
    void SpawnSpellMissile(const FWowSpellLaunch& Launch);
    void ClearMissilesForTarget(uint64 Guid);

    // Active spell cast effects (destroyed when cast completes)
    UPROPERTY()
    TArray<TObjectPtr<UPointLightComponent>> ActiveCastEffects;

    int64 PressedLeftMouseFrameHandle = -1;
    FVector2D UiDragOrigin=FVector2D::ZeroVector;
    bool bDraggingUi=false;
    bool bPetActionCursorGridShown = false;
    int64 PressedRightMouseFrameHandle = -1;

    struct FWorldMousePress
    {
        bool Active=false,Dragged=false;
        FVector2D Position=FVector2D::ZeroVector;
        FRotator ViewRotation=FRotator::ZeroRotator;
        uint64 Guid=0;
    };
    FWorldMousePress LeftWorldPress,RightWorldPress;
    bool GetWorldPointer(FVector2D& Position) const;
    void BeginWorldMousePress(bool RightButton);
    void UpdateWorldMousePress(FWorldMousePress& Press,const FVector2D& Position);
    void FinishWorldMousePress(bool RightButton);
    void ApplyWorldClick(uint64 Picked,bool RightButton,bool DeselectOnEmpty);

    void SpawnCastGlowEffects(uint64 CasterGuid, uint32 SpellId);
    void RemoveCastGlowEffects(uint64 CasterGuid=0);
    bool StartAuthoredCastEffects(uint64 CasterGuid,uint32 SpellId);
    void StopAuthoredCastEffects(uint64 CasterGuid,uint32 SpellId,uint8 Counter);
    struct FAuthoredCast {uint32 Spell=0; uint8 Counter=0; TArray<TWeakObjectPtr<UWowM2EmitterComponent>> Components;};
    TMap<uint64,FAuthoredCast> AuthoredCastEffects;

    /** Initialize the audio system with the world manager */
    void InitializeAudioSystem(class AWowWorldManager* WorldManager);

private:
    /** Get spell school color based on SchoolMask */
    FLinearColor GetSpellSchoolColor(uint32 SchoolMask) const;

    /** Fire a UI event through the event system (helper method) */
    void FireUIEvent(const FString& EventName, const TArray<FString>& Args = {});
};
