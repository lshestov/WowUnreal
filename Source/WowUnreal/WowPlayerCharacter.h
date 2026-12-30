#pragma once
#include "CoreMinimal.h"
#include "GameFramework/Character.h"
#include "WowPlayerCharacter.generated.h"

class USpringArmComponent;
class UCameraComponent;
class UInputMappingContext;
class UInputAction;
class UWowAnimationController;
class UMeshComponent;
class UMaterialInterface;
class UMaterialInstanceDynamic;
struct FInputActionValue;
class FWowCharacterBuilder;

USTRUCT()
struct FWowCameraFadeMaterial
{
    GENERATED_BODY()

    UPROPERTY()
    TWeakObjectPtr<UMeshComponent> Component;

    UPROPERTY()
    TObjectPtr<UMaterialInterface> OriginalOverride;

    UPROPERTY()
    TObjectPtr<UMaterialInstanceDynamic> Faded;

    int32 Slot = INDEX_NONE;
    float OriginalOpacity = 1.f;
    uint8 Fade = 255;
    bool bUsesCameraOpacity = false;
};

UCLASS()
class WOWUNREAL_API AWowPlayerCharacter : public ACharacter
{
    GENERATED_BODY()
public:
    explicit AWowPlayerCharacter(const FObjectInitializer& ObjectInitializer);

    virtual void BeginPlay() override;
    virtual void Tick(float DeltaTime) override;
    virtual void CalcCamera(float DeltaTime, FMinimalViewInfo& OutResult) override;
    virtual void EndViewTarget(APlayerController* PlayerController) override;
    virtual void SetupPlayerInputComponent(UInputComponent* PlayerInputComponent) override;
    virtual void Jump() override;
    virtual void StopJumping() override;
    virtual bool IsMoveInputIgnored() const override;
    virtual void Landed(const FHitResult& Hit) override;
    virtual void OnMovementModeChanged(EMovementMode PrevMovementMode, uint8 PreviousCustomMode = 0) override;

    // ── Camera ────────────────────────────────────────────────────────────────
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Camera")
    TObjectPtr<USpringArmComponent> CameraBoom;

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Camera")
    TObjectPtr<UCameraComponent> FollowCamera;

    void SetBarberCameraPose(TOptional<uint16> SeatedAnimation);

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Camera")
    float MinCameraDistance = 0.0f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Camera")
    float MaxCameraDistance = 3000.0f; // ~30 yards

    // ── Input ─────────────────────────────────────────────────────────────────
    UPROPERTY()
    TObjectPtr<UInputMappingContext> GameplayContext;

    UPROPERTY()
    TObjectPtr<UInputAction> MoveAction;

    UPROPERTY()
    TObjectPtr<UInputAction> LookAction;

    UPROPERTY()
    TObjectPtr<UInputAction> JumpAction;

    UPROPERTY()
    TObjectPtr<UInputAction> SitOrDescendAction;

    UPROPERTY()
    TObjectPtr<UInputAction> ZoomAction;

    UPROPERTY()
    TObjectPtr<UInputAction> ToggleWalkAction;

    UPROPERTY()
    TObjectPtr<UInputAction> AutoRunAction;

    // ── Movement ──────────────────────────────────────────────────────────────
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Movement")
    float RunSpeed = 700.0f;  // 7.0 WoW units/s × 100 cm/unit

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Movement")
    float WalkSpeedFactor = 0.357f; // 2.5 / 7.0

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Movement")
    float BackpedalFactor = 4.5f / 7.0f; // Server run-back speed relative to run speed

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Movement")
    bool bIsWalking = false;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Movement")
    bool bIsAutoRunning = false;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Movement")
    float SwimSpeedFactor = 0.67f; // 67% of run speed

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Movement")
    float FallDamageMinHeight = 1500.0f; // ~15 WoW yards

    /** Apply speeds received from the server entity */
    void ApplyServerSpeeds(float ServerRunSpeed, float ServerWalkSpeed, float ServerRunBackSpeed,
        float ServerSwimSpeed = 4.722f, float ServerSwimBackSpeed = 2.5f,
        float ServerFlightSpeed = 7.0f, float ServerFlightBackSpeed = 4.5f,
        float ServerTurnRate = 3.1415f, float ServerPitchRate = 3.14f);

    void SetAwaitingSpiritRelease(bool bAwaiting);
    bool IsAwaitingSpiritRelease() const { return bAwaitingSpiritRelease; }
    void SetServerSplineMovement(bool bActive);
    void SetVehicleCamera(uint32 VehicleId, int8 Seat, AActor* VehicleActor);
    bool IsServerSplineMovement() const { return bServerSplineMovement; }
    void SetFlightPermission(bool bAllowed);
    bool HasFlightPermission() const { return bCanFly; }
    bool IsPlayerFlying() const;
    void SetServerMovementRooted(bool bRooted);
    void SetRealmInputAllowed(bool Allowed);
    void SetControlledUnitMovement(AWowPlayerCharacter* Mover);
    void UpdateControlledUnitCamera();
    void UpdatePlayerCameraPivot(bool bUseModelPivot, float CollisionHeight, float DeltaTime,
        const UWowAnimationController* MountAnimation = nullptr, bool bTaxiFlight = false);
    void ApplyRealmKnockback(const FVector& Velocity);
    bool IsRealmKnockback() const { return bRealmKnockback; }
    uint32 GetServerRootFlags() const;
    void SetServerCollisionHeight(float Height);
    void ResetServerMovementOrders();
    uint32 GetHorizontalMovementInputFlags() const;
    void ClearHorizontalMovementInput();
    void SetAutoFollowDirection(const FVector& Direction);
    float GetOutdoorSwimPitch() const;
    float GetPlayerFlightPitch() const { return PlayerFlightPitch; }
    void ResetPlayerFlightPitch();
    bool HasAscendInput() const;
    bool HasDescendInput() const { return bDescendHeld && !IsMoveInputIgnored(); }
    void SetDescendInput(bool bHeld) { bDescendHeld = bHeld; }

    /** Apply server spawn data */
    void ApplyLoginSpawn(const FVector& SpawnPos, float OrientationRadians);

    /** Set the character's visual model based on race/gender/customization */
    void SetCharacterModel(UWorld* World, class FMpqManager* Mpq, class FWowAssetCache* Cache,
        uint8 Race, uint8 Gender, uint8 SkinColor = 0, uint8 Face = 0, uint8 HairStyle = 0,
        uint8 HairColor = 0, uint8 FacialHair = 0);

    /** Set the character's visual model with equipment */
    bool SetCharacterModelWithEquipment(UWorld* World, class FMpqManager* Mpq, class FWowAssetCache* Cache,
        uint8 Race, uint8 Gender, uint8 SkinColor = 0, uint8 Face = 0, uint8 HairStyle = 0,
        uint8 HairColor = 0, uint8 FacialHair = 0, const TArray<struct FWowCharacterEquipment>* Equipment = nullptr,
        const struct FWowGuildEmblem* GuildEmblem = nullptr);

    bool SetCharacterDisplayModel(UWorld* World, FMpqManager* Mpq, FWowAssetCache* Cache, uint32 DisplayId);

    /** Setup animation controller for local player character model */
    void SetupAnimationController(class UWowAnimationController* AnimController);

private:
    bool ApplyCharacterActor(AActor* Source);
    void ApplyCameraFade(uint8 Fade);
    UPROPERTY(Transient)
    TArray<FWowCameraFadeMaterial> CameraFadeMaterials;
    TArray<TWeakObjectPtr<UMeshComponent>> CameraHiddenMeshes;
    TArray<TWeakObjectPtr<UMeshComponent>> CameraFadeDepthMeshes;

    uint32 CameraVehicleId=0;
    int8 CameraVehicleSeat=-1;
    bool bUsingVehicleZoom=false;
    static constexpr float DefaultCameraDistance = 555.0f;
    float FootCameraDistance=DefaultCameraDistance;
    float VehicleZoomDistance=5000.f;
    float SeatMinDistance=0.f;
    TOptional<float> SeatMaxDistanceOverride;
    TOptional<float> LastCameraZoomFactor;
    float GetCameraZoomFactor() const;
    float GetOrdinaryCameraZoomLimit(float Factor) const;
    float GetCameraZoomLimit(float Factor) const;
    void ApplyCameraZoomPreference();
    friend class FIdleWowCameraWheelPreference;
    TOptional<float> ServerWalkCap;
    TOptional<float> ServerRunBackCap;
    TOptional<float> ServerSwimCap;
    TOptional<float> ServerSwimBackCap;
    float FlightCap = 700.0f;
    float FlightBackCap = 450.0f;
    float PlayerFlightPitch = 0.0f;
    friend class FIdleWowRuntimeAnimations;
    friend class FIdleWowSelfBotMovementTest;
    friend class FIdleWowAutoFollowTest;
    friend class FIdleWowOutdoorSwimmingTest;
    friend class FIdleWowFlightMouseLookTest;
    void RefreshGroundSpeed();
    void ApplyHorizontalInput(FVector2D Input, const FRotator& Heading);
    FRotator GetMovementHeading() const;
    TWeakObjectPtr<AWowPlayerCharacter> ControlledUnitMovement;
    FVector OwnCameraTargetOffset = FVector::ZeroVector;
    struct FCameraHeightOffsets
    {
        double BoomZ;
        double SocketZ;
    };
    TOptional<FCameraHeightOffsets> CameraHeightBeforeModelPivot;
    struct FCameraHeightBlend
    {
        double Start = 0.0;
        double Target = 0.0;
        double Current = 0.0;
        double Elapsed = 0.0;
        void Reset(double Height);
        double Advance(double Height, double Speed, double DeltaTime);
    };
    FCameraHeightBlend CameraPivotHeight;
    FCameraHeightBlend CameraMountLift;
    TOptional<uint16> BarberCameraPose;
    bool GetBarberCameraView(FMinimalViewInfo& View) const;
    TOptional<float> DefaultHorizontalCameraFov;
    void RefreshDefaultCameraFieldOfView();
    void SampleFlightLookPitch();
    FVector ApplyFlightPitch(const FVector& PlanarForward) const;
    bool bAwaitingSpiritRelease = false;
    bool bServerSplineMovement = false;
    EMovementMode MovementModeBeforeSpline = MOVE_Walking;
    uint8 CustomModeBeforeSpline = 0;
    bool bIsBackpedaling = false;
    FVector2D HorizontalMovementInput = FVector2D::ZeroVector;
    FVector AutoFollowDirection = FVector::ZeroVector;
    bool bAscendHeld = false;
    bool bDescendHeld = false;
    bool bCanFly = false;
    bool bPlayerFlightActive = false;
    bool bFlightPitchFromLookPending = false;
    bool bServerMovementRooted = false;
    bool bRealmInputAllowed = true;
    bool bRealmKnockback = false;
    void OnMove(const FInputActionValue& Value);
    void OnLook(const FInputActionValue& Value);
    void OnJumpPressed();
    void OnJumpReleased();
    void OnSitOrDescendPressed();
    void OnSitOrDescendReleased();
    void OnZoom(const FInputActionValue& Value);
    void OnToggleWalk();
    void OnToggleAutoRun();

    // Camera orbit state
    float CameraYaw = 0.0f;
    float CameraPitch = -20.0f;

    // Fall tracking
    float FallStartZ = 0.0f;
    bool bIsFalling = false;

    // Left mouse drag turns character
    bool bLeftMouseTurning = false;

public:
    // Animation controller for character model (if using WoW character model)
    UPROPERTY()
    TObjectPtr<UWowAnimationController> AnimationController;
};
