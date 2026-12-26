#include "WowPlayerCharacter.h"
#include "WowGameplayController.h"
#include "WowPlayerMovementComponent.h"
#include "Coord/WowCoordinate.h"
#include "Formats/Dbc/DbcStore.h"
#include "Formats/M2Types.h"
#include "Components/CapsuleComponent.h"
#include "Camera/CameraComponent.h"
#include "WowCameraBoomComponent.h"
#include "GameFramework/SpringArmComponent.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "EnhancedInputComponent.h"
#include "EnhancedInputSubsystems.h"
#include "InputActionValue.h"
#include "InputMappingContext.h"
#include "InputAction.h"
#include "InputModifiers.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "WowCharacterBuilder.h"
#include "WowEquipmentManager.h"
#include "WowCharacterTexture.h"
#include "WowAssetCache.h"
#include "WowSessionState.h"
#include "WowAnimationController.h"
#include "Mpq/MpqManager.h"
#include "Components/SkeletalMeshComponent.h"
#include "Animation/AnimSequence.h"

DEFINE_LOG_CATEGORY_STATIC(LogWowPlayerChar, Log, All);

static UInputAction* CreateInputAction(UObject* Outer, const TCHAR* Name, EInputActionValueType ValueType)
{
	UInputAction* Action = NewObject<UInputAction>(Outer, Name);
	Action->ValueType = ValueType;
	return Action;
}

AWowPlayerCharacter::AWowPlayerCharacter(const FObjectInitializer& ObjectInitializer)
    : Super(ObjectInitializer.SetDefaultSubobjectClass<UWowPlayerMovementComponent>(ACharacter::CharacterMovementComponentName))
{
	PrimaryActorTick.bCanEverTick = true;

	// Capsule defaults (roughly human-sized)
	GetCapsuleComponent()->InitCapsuleSize(35.0f, 88.0f);
	GetMesh()->SetCastShadow(true);
	GetMesh()->SetCastContactShadow(true);
	GetMesh()->SetLightingChannels(true,true,false);

	// Standard UE5 third person setup
	bUseControllerRotationPitch = false;
	bUseControllerRotationYaw = false;
	bUseControllerRotationRoll = false;

	// Movement — character faces movement direction
	UCharacterMovementComponent* Mov = GetCharacterMovement();
	Mov->bOrientRotationToMovement = true;
	Mov->RotationRate = FRotator(0.0f, 540.0f, 0.0f);
	Mov->MaxWalkSpeed = RunSpeed;
	Mov->MaxWalkSpeedCrouched = RunSpeed * WalkSpeedFactor;
	Mov->JumpZVelocity = -UWowPlayerMovementComponent::GroundJumpFallSpeed * FWowCoordinate::SCALE;
	Mov->AirControl = 0.2f;
	Mov->GravityScale = 1.5f;
	Mov->BrakingDecelerationWalking = 2000.0f;
	Mov->BrakingDecelerationSwimming = 2000.0f;
	Mov->GetNavAgentPropertiesRef().bCanSwim = true;
	// Wrath lets a normal-sized player step up one yard, including WMO entrance stairs.
	Mov->MaxStepHeight = FWowCoordinate::SCALE;
	Mov->SetWalkableFloorAngle(50.0f);
	Mov->MaxSwimSpeed = RunSpeed * SwimSpeedFactor;

	// Spring arm — follows controller rotation (standard UE5 3rd person)
	CameraBoom = CreateDefaultSubobject<UWowCameraBoomComponent>(TEXT("CameraBoom"));
	CameraBoom->SetupAttachment(RootComponent);
	CameraBoom->TargetArmLength = 400.0f;
	CameraBoom->SocketOffset = FVector(0.0f, 0.0f, 50.0f);
	CameraBoom->bUsePawnControlRotation = true;
	CameraBoom->bDoCollisionTest = true;
	CameraBoom->ProbeSize = 12.0f;
	CameraBoom->ProbeChannel = ECC_Camera;

	// Camera
	FollowCamera = CreateDefaultSubobject<UCameraComponent>(TEXT("FollowCamera"));
	FollowCamera->SetupAttachment(CameraBoom, USpringArmComponent::SocketName);
	FollowCamera->bUsePawnControlRotation = false;

	// No mesh yet — character rendering is a later phase

	// Create Enhanced Input actions programmatically
	MoveAction = CreateInputAction(this, TEXT("IA_Move"), EInputActionValueType::Axis2D);
	LookAction = CreateInputAction(this, TEXT("IA_Look"), EInputActionValueType::Axis2D);
	JumpAction = CreateInputAction(this, TEXT("IA_Jump"), EInputActionValueType::Boolean);
	SitOrDescendAction = CreateInputAction(this, TEXT("IA_SitOrDescend"), EInputActionValueType::Boolean);
	ZoomAction = CreateInputAction(this, TEXT("IA_Zoom"), EInputActionValueType::Axis1D);
	ToggleWalkAction = CreateInputAction(this, TEXT("IA_ToggleWalk"), EInputActionValueType::Boolean);
	AutoRunAction = CreateInputAction(this, TEXT("IA_AutoRun"), EInputActionValueType::Boolean);

	// Create mapping context and bind keys
	GameplayContext = NewObject<UInputMappingContext>(this, TEXT("IMC_Gameplay"));

	// WASD movement
	{
		FEnhancedActionKeyMapping& W = GameplayContext->MapKey(MoveAction, EKeys::W);
		auto* SwizzleW = NewObject<UInputModifierSwizzleAxis>(GameplayContext);
		SwizzleW->Order = EInputAxisSwizzle::YXZ;
		W.Modifiers.Add(SwizzleW);
	}
	{
		FEnhancedActionKeyMapping& S = GameplayContext->MapKey(MoveAction, EKeys::S);
		auto* SwizzleS = NewObject<UInputModifierSwizzleAxis>(GameplayContext);
		SwizzleS->Order = EInputAxisSwizzle::YXZ;
		S.Modifiers.Add(SwizzleS);
		auto* NegateS = NewObject<UInputModifierNegate>(GameplayContext);
		S.Modifiers.Add(NegateS);
	}
	{
		GameplayContext->MapKey(MoveAction, EKeys::D);
	}
	{
		FEnhancedActionKeyMapping& A = GameplayContext->MapKey(MoveAction, EKeys::A);
		auto* NegateA = NewObject<UInputModifierNegate>(GameplayContext);
		A.Modifiers.Add(NegateA);
	}

	// Mouse look
	GameplayContext->MapKey(LookAction, EKeys::Mouse2D);

	// Jump
	GameplayContext->MapKey(JumpAction, EKeys::SpaceBar);
	GameplayContext->MapKey(SitOrDescendAction, EKeys::X);

	// Zoom (mouse wheel)
	GameplayContext->MapKey(ZoomAction, EKeys::MouseWheelAxis);

	// Walk/run toggle (/ key, like WoW)
	GameplayContext->MapKey(ToggleWalkAction, EKeys::Slash);

	// Auto-run (Num Lock)
	GameplayContext->MapKey(AutoRunAction, EKeys::NumLock);
}

void AWowPlayerCharacter::BeginPlay()
{
	Super::BeginPlay();

	// Add input mapping context
	if (APlayerController* PC = Cast<APlayerController>(GetController()))
	{
		if (UEnhancedInputLocalPlayerSubsystem* Sub = ULocalPlayer::GetSubsystem<UEnhancedInputLocalPlayerSubsystem>(PC->GetLocalPlayer()))
		{
			if (GameplayContext) Sub->AddMappingContext(GameplayContext, 0);
		}
	}

}

void AWowPlayerCharacter::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	SampleFlightLookPitch();

	// Auto-run: inject forward movement each tick
	if (bIsAutoRunning && !bServerSplineMovement && bRealmInputAllowed && !bRealmKnockback)
	{
		const FRotator ControlRot = GetMovementHeading();
		const FVector Forward = FRotationMatrix(FRotator(0, ControlRot.Yaw, 0)).GetUnitAxis(EAxis::X);
		AddMovementInput(ApplyFlightPitch(Forward), 1.0f);
	}
	if (IsPlayerFlying())
	{
		const int32 Vertical = int32(HasAscendInput()) - int32(HasDescendInput());
		if (Vertical) AddMovementInput(FVector::UpVector, Vertical);
	}

	// Fall tracking
	UCharacterMovementComponent* Mov = GetCharacterMovement();
	if (Mov && Mov->IsFalling())
	{
		if (!bIsFalling)
		{
			bIsFalling = true;
			FallStartZ = GetActorLocation().Z;
		}
	}
}

void AWowPlayerCharacter::Landed(const FHitResult& Hit)
{
	Super::Landed(Hit);
	if (bServerMovementRooted) GetCharacterMovement()->StopMovementImmediately();

	if (bIsFalling)
	{
		bIsFalling = false;
		const float FallDistance = FallStartZ - GetActorLocation().Z;

		if (FallDistance > FallDamageMinHeight)
		{
			// Fall damage: proportional to distance beyond threshold
			const float ExcessFall = FallDistance - FallDamageMinHeight;
			const float DamagePct = FMath::Clamp(ExcessFall / 3000.0f, 0.0f, 1.0f); // max at ~30 extra yards
			UE_LOG(LogWowPlayerChar, Log, TEXT("Fall damage: fell %.0f cm (%.0f excess), %.0f%% damage"),
				FallDistance, ExcessFall, DamagePct * 100.0f);
			// Actual HP damage would be applied via server — log it for now
		}
	}
}

void AWowPlayerCharacter::OnMovementModeChanged(EMovementMode PrevMovementMode, uint8 PreviousCustomMode)
{
	Super::OnMovementModeChanged(PrevMovementMode, PreviousCustomMode);
    if (!GetCharacterMovement()->IsFalling()) bRealmKnockback=false;
	if (GetCharacterMovement()->MovementMode == MOVE_None) bAscendHeld = false;
	if (!GetCharacterMovement()->IsFlying() && !bServerSplineMovement)
	{
		bPlayerFlightActive = false;
		ResetPlayerFlightPitch();
	}
	if (GetCharacterMovement()->IsSwimming() || (PrevMovementMode == MOVE_Falling &&
		GetCharacterMovement()->MovementMode == MOVE_Custom && GetCharacterMovement()->IsMovingOnGround()))
	{
		bIsFalling = false;
		Super::StopJumping();
	}
}

void AWowPlayerCharacter::SetupPlayerInputComponent(UInputComponent* PlayerInputComponent)
{
	Super::SetupPlayerInputComponent(PlayerInputComponent);

	if (UEnhancedInputComponent* EI = Cast<UEnhancedInputComponent>(PlayerInputComponent))
	{
		if (MoveAction)
		{
			EI->BindAction(MoveAction, ETriggerEvent::Triggered, this, &AWowPlayerCharacter::OnMove);
			EI->BindAction(MoveAction, ETriggerEvent::Completed, this, &AWowPlayerCharacter::OnMove);
			EI->BindAction(MoveAction, ETriggerEvent::Canceled, this, &AWowPlayerCharacter::OnMove);
		}
		if (LookAction) EI->BindAction(LookAction, ETriggerEvent::Triggered, this, &AWowPlayerCharacter::OnLook);
		if (JumpAction)
		{
			EI->BindAction(JumpAction, ETriggerEvent::Started, this, &AWowPlayerCharacter::OnJumpPressed);
			EI->BindAction(JumpAction, ETriggerEvent::Completed, this, &AWowPlayerCharacter::OnJumpReleased);
			EI->BindAction(JumpAction, ETriggerEvent::Canceled, this, &AWowPlayerCharacter::OnJumpReleased);
		}
		if (SitOrDescendAction)
		{
			EI->BindAction(SitOrDescendAction, ETriggerEvent::Started, this, &AWowPlayerCharacter::OnSitOrDescendPressed);
			EI->BindAction(SitOrDescendAction, ETriggerEvent::Completed, this, &AWowPlayerCharacter::OnSitOrDescendReleased);
			EI->BindAction(SitOrDescendAction, ETriggerEvent::Canceled, this, &AWowPlayerCharacter::OnSitOrDescendReleased);
		}
		if (ZoomAction) EI->BindAction(ZoomAction, ETriggerEvent::Triggered, this, &AWowPlayerCharacter::OnZoom);
		if (ToggleWalkAction) EI->BindAction(ToggleWalkAction, ETriggerEvent::Started, this, &AWowPlayerCharacter::OnToggleWalk);
		if (AutoRunAction) EI->BindAction(AutoRunAction, ETriggerEvent::Started, this, &AWowPlayerCharacter::OnToggleAutoRun);
	}
}

void AWowPlayerCharacter::OnMove(const FInputActionValue& Value)
{
    if (auto* Mover = ControlledUnitMovement.Get())
    {
        const auto* PC = GetController();
        Mover->ApplyHorizontalInput(PC && !PC->IsMoveInputIgnored() ? Value.Get<FVector2D>() : FVector2D::ZeroVector,
            GetControlRotation());
        return;
    }
    ApplyHorizontalInput(Value.Get<FVector2D>(), GetControlRotation());
}

FRotator AWowPlayerCharacter::GetMovementHeading() const
{
    if (const auto* OwnerCharacter = Cast<AWowPlayerCharacter>(GetOwner()); OwnerCharacter &&
        OwnerCharacter->ControlledUnitMovement.Get() == this)
        return OwnerCharacter->GetControlRotation();
    return GetControlRotation();
}

void AWowPlayerCharacter::ApplyHorizontalInput(FVector2D Input, const FRotator& Heading)
{
    if (bAwaitingSpiritRelease || bServerSplineMovement) return;
	if (IsMoveInputIgnored()) Input = FVector2D::ZeroVector;
	HorizontalMovementInput = Input.IsNearlyZero() ? FVector2D::ZeroVector : Input;
	bIsBackpedaling = Input.Y < 0.f;
	const bool bStrafing = Input.X != 0.0;
	GetCharacterMovement()->bOrientRotationToMovement = !bIsBackpedaling && !bStrafing;
	RefreshGroundSpeed();
	if (Input.IsNearlyZero()) return;

	if (bIsAutoRunning)
	{
		bIsAutoRunning = false;
	}

	// Backpedaling and strafing are relative to the character's facing.
	const FRotator ControlRot = bIsBackpedaling || bStrafing ? GetActorRotation() : Heading;
	const FRotator YawRot(0.0f, ControlRot.Yaw, 0.0f);
	const FVector Forward = FRotationMatrix(YawRot).GetUnitAxis(EAxis::X);
	const FVector Right = FRotationMatrix(YawRot).GetUnitAxis(EAxis::Y);

	AddMovementInput(ApplyFlightPitch(Forward), Input.Y); // W/S
	AddMovementInput(Right, Input.X);   // A/D
}

uint32 AWowPlayerCharacter::GetHorizontalMovementInputFlags() const
{
	if (IsMoveInputIgnored()) return 0;
	if (bIsAutoRunning) return WowMovementFlags::FORWARD;

	uint32 Flags = 0;
	if (HorizontalMovementInput.Y > 0.0) Flags |= WowMovementFlags::FORWARD;
	else if (HorizontalMovementInput.Y < 0.0) Flags |= WowMovementFlags::BACKWARD;
	if (HorizontalMovementInput.X > 0.0) Flags |= WowMovementFlags::STRAFE_RIGHT;
	else if (HorizontalMovementInput.X < 0.0) Flags |= WowMovementFlags::STRAFE_LEFT;
	return Flags;
}

void AWowPlayerCharacter::ClearHorizontalMovementInput()
{
	if (auto* Mover = ControlledUnitMovement.Get()) Mover->ClearHorizontalMovementInput();
	ApplyHorizontalInput(FVector2D::ZeroVector, GetControlRotation());
	ConsumeMovementInputVector();
}

void AWowPlayerCharacter::SetControlledUnitMovement(AWowPlayerCharacter* Mover)
{
    if (Mover)
    {
        OwnCameraTargetOffset = CameraBoom->TargetOffset;
        ControlledUnitMovement = Mover;
        UpdateControlledUnitCamera();
    }
    else
    {
        ControlledUnitMovement.Reset();
        CameraBoom->TargetOffset = OwnCameraTargetOffset;
    }
}

void AWowPlayerCharacter::UpdateControlledUnitCamera()
{
    if (const auto* Mover = ControlledUnitMovement.Get())
        CameraBoom->TargetOffset = OwnCameraTargetOffset + Mover->GetActorLocation() - GetActorLocation();
}

void AWowPlayerCharacter::UpdateFootCameraPivot(bool bUseModelPivot, float CollisionHeight)
{
    constexpr int32 CameraAttachmentId = 0x11;
    constexpr double MinimumPivotYards = 0.8333333;
    constexpr double EyeOffsetYards = 0.097222224;
    constexpr double CollisionClearanceYards = 0.16666667;
    const bool bUseFootCamera = bUseModelPivot && !CameraVehicleId && !ControlledUnitMovement.IsValid() &&
        !GetCharacterMovement()->IsSwimming() && !IsPlayerFlying() && AnimationController;
    const auto Model = bUseFootCamera ? AnimationController->GetRuntimeModel() : TSharedPtr<const FM2Data>{};
    const int32 Index = Model && Model->AttachmentLookup.IsValidIndex(CameraAttachmentId)
        ? Model->AttachmentLookup[CameraAttachmentId] : INDEX_NONE;
    const FM2Attachment* Attachment = Model && Model->Attachments.IsValidIndex(Index)
        ? &Model->Attachments[Index] : nullptr;
    const double RootScaleZ = GetRootComponent()->GetComponentScale().Z;
    const double MeshScaleZ = GetMesh()->GetComponentScale().Z;
    FVector BoomLocation = CameraBoom->GetRelativeLocation();
    if (!Attachment || Attachment->Id != CameraAttachmentId || !FMath::IsFinite(Attachment->Position.Z) ||
        !FMath::IsFinite(RootScaleZ) || RootScaleZ <= UE_SMALL_NUMBER ||
        !FMath::IsFinite(MeshScaleZ) || MeshScaleZ <= UE_SMALL_NUMBER)
    {
        if (!CameraHeightBeforeFootPivot.IsSet()) return;
        BoomLocation.Z = CameraHeightBeforeFootPivot->BoomZ;
        CameraBoom->SocketOffset.Z = CameraHeightBeforeFootPivot->SocketZ;
        CameraHeightBeforeFootPivot.Reset();
    }
    else
    {
        if (!CameraHeightBeforeFootPivot.IsSet())
            CameraHeightBeforeFootPivot = FCameraHeightOffsets{BoomLocation.Z, CameraBoom->SocketOffset.Z};
        const auto* Movement = CastChecked<UWowPlayerMovementComponent>(GetCharacterMovement());
        const double Scale = FWowCoordinate::SCALE;
        const double NativeHeight = FMath::IsFinite(CollisionHeight) && CollisionHeight > 0.f
            ? CollisionHeight * Scale : Movement->GetNativeCollisionHeight(FDbcStore::Get());
        const double Minimum = MinimumPivotYards * Scale;
        const double Maximum = FMath::Max(Minimum, NativeHeight - CollisionClearanceYards * Scale);
        const double EyeHeight = (Attachment->Position.Z + EyeOffsetYards) * MeshScaleZ * Scale;
        const double PivotHeight = FMath::Clamp(EyeHeight, Minimum, Maximum);
        // Wrath raises the point where the camera traces and looks, in world Z.
        BoomLocation.Z = (PivotHeight - GetCapsuleComponent()->GetScaledCapsuleHalfHeight()) / RootScaleZ;
        CameraBoom->SocketOffset.Z = 0.0;
    }
    if (!CameraBoom->GetRelativeLocation().Equals(BoomLocation)) CameraBoom->SetRelativeLocation(BoomLocation);
}

void AWowPlayerCharacter::OnLook(const FInputActionValue& Value)
{
	const FVector2D Input = Value.Get<FVector2D>();

	// Standard UE5: right mouse held = orbit camera
	APlayerController* PC = Cast<APlayerController>(GetController());
	if (!PC) return;

	if (PC->IsInputKeyDown(EKeys::RightMouseButton))
	{
		AddControllerYawInput(Input.X);
		// Mouse Y is positive upwards; the configured legacy pitch scale is
		// negative. Cancel that inversion so dragging down looks down.
		AddControllerPitchInput(-Input.Y);
		if (!Input.IsNearlyZero() && IsPlayerFlying() && !IsMoveInputIgnored()) bFlightPitchFromLookPending = true;
	}
}

void AWowPlayerCharacter::SampleFlightLookPitch()
{
	if (!bFlightPitchFromLookPending) return;
	bFlightPitchFromLookPending = false;
	if (IsPlayerFlying() && !IsMoveInputIgnored() && GetController())
		PlayerFlightPitch = FMath::DegreesToRadians(FMath::Clamp(FRotator::NormalizeAxis(GetControlRotation().Pitch), -89.0, 89.0));
}

void AWowPlayerCharacter::ResetPlayerFlightPitch()
{
	PlayerFlightPitch = 0.0f;
	bFlightPitchFromLookPending = false;
}

FVector AWowPlayerCharacter::ApplyFlightPitch(const FVector& PlanarForward) const
{
	// Space and descend provide their own vertical motion. Backpedaling negates
	// this entire forward vector and strafing has its own horizontal vector.
	if (!IsPlayerFlying() || HasAscendInput() != HasDescendInput()) return PlanarForward;
	return PlanarForward * FMath::Cos(PlayerFlightPitch) + FVector::UpVector * FMath::Sin(PlayerFlightPitch);
}

void AWowPlayerCharacter::OnJumpPressed()
{
	if (auto* Mover = ControlledUnitMovement.Get()) Mover->Jump();
	else Jump();
}

void AWowPlayerCharacter::OnJumpReleased()
{
	if (auto* Mover = ControlledUnitMovement.Get()) Mover->StopJumping();
	else StopJumping();
}

void AWowPlayerCharacter::OnSitOrDescendPressed()
{
	if (auto* StanceController = Cast<AWowGameplayController>(GetController())) StanceController->SetSitOrDescendInput(true);
}

void AWowPlayerCharacter::OnSitOrDescendReleased()
{
	if (auto* Mover = ControlledUnitMovement.Get()) Mover->SetDescendInput(false);
	else SetDescendInput(false);
}

void AWowPlayerCharacter::Jump()
{
	auto* Movement = GetCharacterMovement();
	if (bAwaitingSpiritRelease || bServerSplineMovement || IsMoveInputIgnored() || Movement->MovementMode == MOVE_None) return;
	bAscendHeld = true;
	if (Movement->IsSwimming() || Movement->IsFlying()) return;
	if (!bCanFly)
	{
		if (!(CastChecked<UWowPlayerMovementComponent>(Movement)->GetSurfaceEffects() & WowMovementFlags::HOVER))
			Super::Jump();
		return;
	}

	Super::StopJumping();
	bPlayerFlightActive = true;
	bIsFalling = false;
	Movement->Velocity.Z = 0.0;
	Movement->SetMovementMode(MOVE_Flying);
}

void AWowPlayerCharacter::StopJumping()
{
	bAscendHeld = false;
	Super::StopJumping();
}

bool AWowPlayerCharacter::IsMoveInputIgnored() const
{
	return !bRealmInputAllowed || bRealmKnockback || bServerMovementRooted || Super::IsMoveInputIgnored();
}

void AWowPlayerCharacter::SetRealmInputAllowed(bool Allowed)
{
    bRealmInputAllowed=Allowed;
    if (Allowed) return;
    bIsAutoRunning=false;
    ApplyHorizontalInput(FVector2D::ZeroVector, GetControlRotation());
    ConsumeMovementInputVector();
    StopJumping();
    SetDescendInput(false);
    if (GetCharacterMovement()->IsMovingOnGround()) GetCharacterMovement()->StopMovementImmediately();
}

void AWowPlayerCharacter::ApplyRealmKnockback(const FVector& Velocity)
{
    SetServerSplineMovement(false);
    SetFlightPermission(false);
    bIsAutoRunning=false;
    ClearHorizontalMovementInput();
    ConsumeMovementInputVector();
    StopJumping();
    auto* Movement=CastChecked<UWowPlayerMovementComponent>(GetCharacterMovement());
    Movement->ClearGroundJump();
    Movement->SetMovementMode(MOVE_Falling);
    Movement->Velocity=Velocity;
    bRealmKnockback=true;
}

void AWowPlayerCharacter::SetServerMovementRooted(bool bRooted)
{
	if (bServerMovementRooted == bRooted) return;
	bServerMovementRooted = bRooted;
	if (!bRooted) return;
	ClearHorizontalMovementInput();
	ConsumeMovementInputVector();
	StopJumping();
	SetDescendInput(false);
	auto* Movement = GetCharacterMovement();
	if (!Movement->IsFalling())
		Movement->StopMovementImmediately();
}

uint32 AWowPlayerCharacter::GetServerRootFlags() const
{
	if (!bServerMovementRooted) return 0;
	return GetCharacterMovement()->IsFalling() ? WowMovementFlags::PENDING_ROOT : WowMovementFlags::ROOT;
}

void AWowPlayerCharacter::SetServerCollisionHeight(float Height)
{
	if (!FMath::IsFinite(Height) || Height <= 0.0f) return;
	auto* Capsule = GetCapsuleComponent();
	const float ShapeScale = Capsule->GetShapeScale();
	if (ShapeScale <= UE_SMALL_NUMBER) return;
	const float NewHalfHeight = Height * (FWowCoordinate::SCALE * 0.5f) / ShapeScale;
	if (!FMath::IsFinite(NewHalfHeight)) return;
	const float DefaultRadius = GetClass()->GetDefaultObject<AWowPlayerCharacter>()->GetCapsuleComponent()->GetUnscaledCapsuleRadius();
	const float NewRadius = FMath::Min(DefaultRadius, NewHalfHeight);
	const float PreviousHalfHeight = Capsule->GetScaledCapsuleHalfHeight();
	Capsule->SetCapsuleSize(NewRadius, NewHalfHeight, false);
	const float HalfHeightDelta = Capsule->GetScaledCapsuleHalfHeight() - PreviousHalfHeight;
	const FVector CenterDelta(0, 0, HalfHeightDelta);
	SetActorLocation(GetActorLocation() + CenterDelta, false, nullptr, ETeleportType::TeleportPhysics);
	GetMesh()->SetRelativeLocation(GetMesh()->GetRelativeLocation() - CenterDelta);
	CacheInitialMeshOffset(GetMesh()->GetRelativeLocation(), GetMesh()->GetRelativeRotation());
	GetCharacterMovement()->bForceNextFloorCheck = true;
	UE_CLOG(FParse::Param(FCommandLine::Get(), TEXT("WowPacketAudit")), LogWowPlayerChar, Log,
		TEXT("Server collision height %.5f capsule height cm %.3f center delta cm %.3f"),
		Height, Capsule->GetScaledCapsuleHalfHeight() * 2.0f, HalfHeightDelta);
}

void AWowPlayerCharacter::ResetServerMovementOrders()
{
	SetServerMovementRooted(false);
	CastChecked<UWowPlayerMovementComponent>(GetCharacterMovement())->SetServerSurfaceEffects(0, 1.0f);
	const auto* DefaultCapsule = GetClass()->GetDefaultObject<AWowPlayerCharacter>()->GetCapsuleComponent();
	const float DefaultHeight = DefaultCapsule->GetUnscaledCapsuleHalfHeight() * GetCapsuleComponent()->GetShapeScale() * 2.0f;
	SetServerCollisionHeight(DefaultHeight / FWowCoordinate::SCALE);
}

bool AWowPlayerCharacter::HasAscendInput() const
{
	return bAscendHeld && !IsMoveInputIgnored();
}

bool AWowPlayerCharacter::IsPlayerFlying() const
{
	return bPlayerFlightActive && GetCharacterMovement()->IsFlying();
}

void AWowPlayerCharacter::SetFlightPermission(bool bAllowed)
{
	bCanFly = bAllowed;
	if (!bAllowed) ResetPlayerFlightPitch();
	if (bAllowed || !bPlayerFlightActive) return;

	bPlayerFlightActive = false;
	StopJumping();
	auto* Movement = GetCharacterMovement();
	if (Movement->IsFlying())
	{
		Movement->Velocity.Z = 0.0;
		Movement->SetMovementMode(MOVE_Falling);
	}
	if (bServerSplineMovement && MovementModeBeforeSpline == MOVE_Flying)
	{
		MovementModeBeforeSpline = MOVE_Falling;
	}
}

float AWowPlayerCharacter::GetOutdoorSwimPitch() const
{
	const auto* PC = Cast<APlayerController>(GetController());
	if (!PC || !PC->IsInputKeyDown(EKeys::RightMouseButton)) return 0.0f;
	return FMath::DegreesToRadians(FMath::Clamp(FRotator::NormalizeAxis(PC->GetControlRotation().Pitch), -89.0, 89.0));
}

void AWowPlayerCharacter::OnZoom(const FInputActionValue& Value)
{
	float Delta = Value.Get<float>();
	float Current = CameraBoom->TargetArmLength;
    const float Minimum=CameraVehicleId ? SeatMinDistance : MinCameraDistance;
    const float Maximum=CameraVehicleId ? SeatMaxDistance : MaxCameraDistance;
	CameraBoom->TargetArmLength = FMath::Clamp(Current - Delta * 50.0f, Minimum, Maximum);
}

void AWowPlayerCharacter::SetVehicleCamera(uint32 VehicleId, int8 SeatIndex, AActor* VehicleActor)
{
    CastChecked<UWowCameraBoomComponent>(CameraBoom)->SetVehicle(VehicleActor);
    if (VehicleId==CameraVehicleId && SeatIndex==CameraVehicleSeat) return;
    if (!CameraVehicleId) FootCameraDistance=CameraBoom->TargetArmLength;
    if (bUsingVehicleZoom) VehicleZoomDistance=CameraBoom->TargetArmLength;
    CameraVehicleId=VehicleId;
    CameraVehicleSeat=SeatIndex;
    const auto* Seat=FDbcStore::Get().MapUi().Seat(VehicleId,SeatIndex);
    bUsingVehicleZoom=Seat && (Seat->Flags & 0x01000000);
    SeatMinDistance=MinCameraDistance;
    SeatMaxDistance=MaxCameraDistance;
    float Desired=FootCameraDistance;
    if (bUsingVehicleZoom)
    {
        // The original stores a separate zoom for these seats, initially 50 yards.
        SeatMaxDistance=50.f*FWowCoordinate::SCALE;
        Desired=VehicleZoomDistance;
    }
    else if (Seat && (Seat->FlagsB & 0x400))
    {
        if (Seat->FlagsB & 0x4000) SeatMinDistance=Seat->CameraMin*FWowCoordinate::SCALE;
        if (Seat->FlagsB & 0x8000) SeatMaxDistance=Seat->CameraMax*FWowCoordinate::SCALE;
        const float Preferred=Seat->CameraDistance*FWowCoordinate::SCALE;
        if (Seat->FlagsB & 0x800)
        {
            if ((Preferred>Desired && !(Seat->FlagsB&0x1000)) || (Preferred<Desired && !(Seat->FlagsB&0x2000)))
                Desired=Preferred;
        }
    }
    SeatMaxDistance=FMath::Max(SeatMinDistance,SeatMaxDistance);
    CameraBoom->TargetArmLength=VehicleId ? FMath::Clamp(Desired,SeatMinDistance,SeatMaxDistance) : FootCameraDistance;
}

void AWowPlayerCharacter::OnToggleWalk()
{
    if (auto* Mover = ControlledUnitMovement.Get()) { Mover->OnToggleWalk(); return; }
	bIsWalking = !bIsWalking;

	RefreshGroundSpeed();
	const UCharacterMovementComponent* Mov = GetCharacterMovement();

	UE_LOG(LogWowPlayerChar, Log, TEXT("Movement mode: %s (speed: %.0f cm/s)"),
		bIsWalking ? TEXT("Walk") : TEXT("Run"),
		Mov ? Mov->MaxWalkSpeed : 0.0f);
}

void AWowPlayerCharacter::OnToggleAutoRun()
{
    if (auto* Mover = ControlledUnitMovement.Get()) { Mover->OnToggleAutoRun(); return; }
    if (bAwaitingSpiritRelease || bServerSplineMovement || IsMoveInputIgnored()) return;
	bIsAutoRunning = !bIsAutoRunning;
	if (bIsAutoRunning)
	{
		bIsBackpedaling = false;
		GetCharacterMovement()->bOrientRotationToMovement = true;
		RefreshGroundSpeed();
	}
	UE_LOG(LogWowPlayerChar, Log, TEXT("Auto-run: %s"), bIsAutoRunning ? TEXT("ON") : TEXT("OFF"));
}

void AWowPlayerCharacter::SetAwaitingSpiritRelease(bool bAwaiting)
{
    if (bAwaitingSpiritRelease == bAwaiting) return;
    bAwaitingSpiritRelease = bAwaiting;
    auto* Movement = GetCharacterMovement();
    if (bAwaiting)
    {
        bIsAutoRunning = false;
        HorizontalMovementInput = FVector2D::ZeroVector;
        StopJumping();
        ConsumeMovementInputVector();
        Movement->StopMovementImmediately();
        Movement->DisableMovement();
    }
    else if (!bServerSplineMovement && Movement->MovementMode == MOVE_None)
    {
        Movement->SetMovementMode(MOVE_Walking);
    }
}

void AWowPlayerCharacter::SetServerSplineMovement(bool bActive)
{
    if (bServerSplineMovement == bActive) return;
    bServerSplineMovement = bActive;
    auto* Movement = GetCharacterMovement();
    ConsumeMovementInputVector();
    Movement->StopMovementImmediately();
    if (bActive)
    {
        MovementModeBeforeSpline = Movement->IsSwimming() ? MOVE_Falling : Movement->MovementMode.GetValue();
        CustomModeBeforeSpline = Movement->CustomMovementMode;
        bIsAutoRunning = false;
        HorizontalMovementInput = FVector2D::ZeroVector;
        bIsBackpedaling = false;
        bIsFalling = false;
        StopJumping();
        SetBase(nullptr);
        Movement->bOrientRotationToMovement = true;
        RefreshGroundSpeed();
        Movement->DisableMovement();
    }
    else if (!bAwaitingSpiritRelease && Movement->MovementMode == MOVE_None)
    {
        Movement->SetMovementMode(MovementModeBeforeSpline, CustomModeBeforeSpline);
    }
}

void AWowPlayerCharacter::RefreshGroundSpeed()
{
	auto* Movement = GetCharacterMovement();
	const float WalkCap = ServerWalkCap.Get(RunSpeed * WalkSpeedFactor);
	Movement->MaxWalkSpeed = bIsWalking ? WalkCap :
		(bIsBackpedaling ? ServerRunBackCap.Get(RunSpeed * BackpedalFactor) : RunSpeed);
	const float SwimCap = ServerSwimCap.Get(RunSpeed * SwimSpeedFactor);
	Movement->MaxSwimSpeed = bIsBackpedaling ? ServerSwimBackCap.Get(SwimCap) : SwimCap;
	Movement->MaxFlySpeed = bIsBackpedaling ? FlightBackCap : FlightCap;
}

void AWowPlayerCharacter::ApplyServerSpeeds(float ServerRunSpeed, float ServerWalkSpeed, float ServerRunBackSpeed,
	float ServerSwimSpeed, float ServerSwimBackSpeed, float ServerFlightSpeed, float ServerFlightBackSpeed,
	float ServerTurnRate, float ServerPitchRate)
{
	// WoW units per second to Unreal centimeters per second.
	RunSpeed = ServerRunSpeed * 100.f;
	ServerWalkCap = ServerWalkSpeed * 100.f;
	ServerRunBackCap = ServerRunBackSpeed * 100.f;
	ServerSwimCap = ServerSwimSpeed * 100.f;
	ServerSwimBackCap = ServerSwimBackSpeed * 100.f;
	FlightCap = ServerFlightSpeed * 100.f;
	FlightBackCap = ServerFlightBackSpeed * 100.f;

	if (UCharacterMovementComponent* Mov = GetCharacterMovement())
	{
		Mov->RotationRate.Yaw = FMath::RadiansToDegrees(ServerTurnRate);
		Mov->RotationRate.Pitch = FMath::RadiansToDegrees(ServerPitchRate);
		const float OldCap = Mov->GetMaxSpeed();
		RefreshGroundSpeed();
		const float NewCap = Mov->GetMaxSpeed();
		if (NewCap < OldCap && Mov->IsMovingOnGround())
		{
			Mov->Velocity = Mov->Velocity.GetClampedToMaxSize2D(NewCap);
		}
		else if (NewCap < OldCap && (Mov->IsSwimming() || IsPlayerFlying()))
		{
			Mov->Velocity = Mov->Velocity.GetClampedToMaxSize(NewCap);
		}
	}
}

void AWowPlayerCharacter::ApplyLoginSpawn(const FVector& SpawnPos, float OrientationRadians)
{
	ResetPlayerFlightPitch();
	// Aerial mode: used for automated verification screenshots (stable top-down view)
	const bool bIsAutomatedCapture = FParse::Param(FCommandLine::Get(), TEXT("aerialview"));
	const float CapsuleHalfHeight = GetCapsuleComponent() ? GetCapsuleComponent()->GetScaledCapsuleHalfHeight() : 0.0f;
	FVector StabilizedPos = SpawnPos + FVector(0.0f, 0.0f, CapsuleHalfHeight);
	const float YawDegrees = -FMath::RadiansToDegrees(OrientationRadians);

	if (bIsAutomatedCapture)
	{
		// Verification screenshots need a stable aerial view
		StabilizedPos.Z += 20000.0f;
	}

	SetActorLocation(StabilizedPos, false, nullptr, ETeleportType::TeleportPhysics);
	SetActorRotation(FRotator(0.0f, YawDegrees, 0.0f));

	// Set controller rotation so spring arm follows
	if (APlayerController* PC = Cast<APlayerController>(GetController()))
	{
		float Pitch = bIsAutomatedCapture ? -80.0f : -20.0f;
		PC->SetControlRotation(FRotator(Pitch, YawDegrees, 0.0f));
	}
	if (CameraBoom)
	{
		CameraBoom->TargetArmLength = bIsAutomatedCapture ? 4500.0f : 400.0f;
	}

	if (UCharacterMovementComponent* Mov = GetCharacterMovement())
	{
		if (bIsAutomatedCapture)
		{
			// Automated captures: keep flying mode for stable aerial screenshots
			Mov->GravityScale = 0.0f;
			Mov->Velocity = FVector::ZeroVector;
			Mov->SetMovementMode(MOVE_Flying);
		}
		else
		{
			// Gameplay mode: enable gravity and terrain following
			Mov->GravityScale = 1.5f;
			Mov->Velocity = FVector::ZeroVector;
			Mov->SetMovementMode(MOVE_Walking);
			UE_LOG(LogWowPlayerChar, Log, TEXT("Login spawn: gravity enabled, walking mode active"));
		}
	}
}

void AWowPlayerCharacter::SetCharacterModel(UWorld* World, FMpqManager* Mpq, FWowAssetCache* Cache,
	uint8 Race, uint8 Gender, uint8 SkinColor, uint8 Face, uint8 HairStyle, uint8 HairColor, uint8 FacialHair)
{
	if (!World || !Mpq || !Cache)
	{
		UE_LOG(LogWowPlayerChar, Warning, TEXT("SetCharacterModel: Missing required parameters"));
		return;
	}

	UE_LOG(LogWowPlayerChar, Log, TEXT("Setting character model: Race=%d Gender=%d Skin=%d Face=%d Hair=%d/%d FacialHair=%d"),
		Race, Gender, SkinColor, Face, HairStyle, HairColor, FacialHair);

	ApplyCameraFade(255);
	FWowEquipmentManager::ClearEquipment(GetMesh());
	// Remove any existing skeletal mesh components (except the default one)
	TArray<USkeletalMeshComponent*> ExistingMeshes;
	GetComponents<USkeletalMeshComponent>(ExistingMeshes);
	for (USkeletalMeshComponent* ExistingMesh : ExistingMeshes)
	{
		if (ExistingMesh != GetMesh()) // Keep the default character mesh component
		{
			ExistingMesh->DestroyComponent();
		}
	}

	// Build character parameters
	FWowCharacterBuilder::FCharacterParams Params;
	Params.Race = static_cast<FWowCharacterBuilder::ERace>(Race);
	Params.Gender = static_cast<FWowCharacterBuilder::EGender>(Gender);
	Params.Customization.RaceId = Race;
	Params.Customization.Gender = Gender;
	Params.Customization.SkinColor = SkinColor;
	Params.Customization.FaceVariation = Face;
	Params.Customization.HairStyle = HairStyle;
	Params.Customization.HairColor = HairColor;
	Params.Customization.FacialHairStyle = FacialHair;

	// Get character model path
	FString ModelPath = FWowCharacterBuilder::GetCharacterModelPath(Params.Race, Params.Gender);
	if (ModelPath.IsEmpty())
	{
		UE_LOG(LogWowPlayerChar, Warning, TEXT("No model path found for Race=%d Gender=%d"), Race, Gender);
		return;
	}

	// Build composite texture
	UTexture2D* CompositeTex = FWowCharacterTexture::BuildCompositeTexture(Mpq, Cache, Params.Customization);

	// Build skeletal mesh and components using the same M2 actor logic from CharacterBuilder
	// but attach to our existing character instead of creating a new actor

	// TODO: This is a simplified approach - we need to integrate the full character building logic
	// For now, let's at least set the mesh on the existing character mesh component

	// Create a temporary actor to build the character, then extract its components
	FVector TempLocation = GetActorLocation() + FVector(0, 0, -10000); // Spawn far below to avoid visual artifacts
	FRotator TempRotation = GetActorRotation();

	AActor* TempCharacterActor = nullptr;

	// Try the full equipment version first (use simpler params in the old method)
	if (false) // Disable for simple method compatibility
	{
		TempCharacterActor = FWowCharacterBuilder::SpawnCharacterWithEquipment(
			World, Mpq, Cache, Params, TempLocation, TempRotation);
	}

	// Fallback to simple character spawn without equipment if full version fails
	if (!TempCharacterActor)
	{
		UE_LOG(LogWowPlayerChar, Log, TEXT("Falling back to simple character spawn without equipment"));
		TempCharacterActor = FWowCharacterBuilder::SpawnCharacter(
			World, Mpq, Cache, Params.Race, Params.Gender, TempLocation, TempRotation);
	}

	if (!TempCharacterActor)
	{
		UE_LOG(LogWowPlayerChar, Warning, TEXT("Failed to spawn any character for model extraction"));
		return;
	}

	// Extract skeletal mesh components from the temporary actor
	TArray<USkeletalMeshComponent*> TempMeshes;
	TempCharacterActor->GetComponents<USkeletalMeshComponent>(TempMeshes);

	// Get the animation controller from the temp actor first
	UWowAnimationController* TempAnimController = FWowCharacterBuilder::GetAnimationController(TempCharacterActor);

	if (TempMeshes.Num() > 0)
	{
		// Copy the main skeletal mesh to our character's mesh component
		USkeletalMeshComponent* MainMesh = TempMeshes[0];
		if (MainMesh && MainMesh->GetSkeletalMeshAsset())
		{
			GetMesh()->SetSkeletalMesh(MainMesh->GetSkeletalMeshAsset());
			GetMesh()->SetVisibility(true, true);
			GetMesh()->SetHiddenInGame(false, true);
			GetMesh()->SetOwnerNoSee(false);
			GetMesh()->SetAnimationMode(EAnimationMode::AnimationSingleNode);

			// Copy materials
			for (int32 MatIdx = 0; MatIdx < MainMesh->GetNumMaterials(); ++MatIdx)
			{
				GetMesh()->SetMaterial(MatIdx, MainMesh->GetMaterial(MatIdx));
			}

			// Copy animation controller from temp actor
			if (TempAnimController && TempAnimController->IsInitialized())
			{
				UWowAnimationController* PlayerAnimController = NewObject<UWowAnimationController>(this, TEXT("PlayerAnimationController"));

				PlayerAnimController->InitializeFromController(GetMesh(), TempAnimController);
				SetupAnimationController(PlayerAnimController);
			}
			else
			{
				// Fallback: use single animation mode with idle animation if available
				if (UAnimSequence* PlayingAnim = Cast<UAnimSequence>(MainMesh->AnimationData.AnimToPlay.Get()))
				{
					GetMesh()->PlayAnimation(PlayingAnim, true);
					UE_LOG(LogWowPlayerChar, Log, TEXT("Playing fallback animation from temp actor"));
				}
				else
				{
					UE_LOG(LogWowPlayerChar, Log, TEXT("No animation available from temp actor"));
				}
			}

			// Position mesh so feet are at capsule bottom
			GetMesh()->SetRelativeLocation(FVector(0, 0, -GetCapsuleComponent()->GetScaledCapsuleHalfHeight()));

			// Fix M2 model orientation: M2 models face +Y in WoW space, need -90 degree yaw for UE5
			GetMesh()->SetRelativeRotation(FRotator(0, -90, 0));

			UE_LOG(LogWowPlayerChar, Log, TEXT("Applied main character mesh to player"));
		}

		// Handle additional meshes (like separate hair) - attach as child components
		for (int32 i = 1; i < TempMeshes.Num(); ++i)
		{
			USkeletalMeshComponent* ExtraMesh = TempMeshes[i];
			if (ExtraMesh && ExtraMesh->GetSkeletalMeshAsset())
			{
				// Create a new skeletal mesh component on our character
				FString ComponentName = FString::Printf(TEXT("CharacterMesh_%d"), i);
				USkeletalMeshComponent* NewMeshComp = NewObject<USkeletalMeshComponent>(this, *ComponentName);
				NewMeshComp->SetupAttachment(GetMesh());
				NewMeshComp->SetSkeletalMesh(ExtraMesh->GetSkeletalMeshAsset());
				NewMeshComp->SetCastShadow(true);
				NewMeshComp->SetLightingChannels(true,true,false);
				NewMeshComp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
				NewMeshComp->SetLeaderPoseComponent(GetMesh()); // Follow main mesh animations

				// Copy materials
				for (int32 MatIdx = 0; MatIdx < ExtraMesh->GetNumMaterials(); ++MatIdx)
				{
					NewMeshComp->SetMaterial(MatIdx, ExtraMesh->GetMaterial(MatIdx));
				}

				NewMeshComp->RegisterComponent();
				UE_LOG(LogWowPlayerChar, Log, TEXT("Added additional character mesh component: %s"), *ComponentName);
			}
		}
	}

	// Clean up the temporary actor
	TempCharacterActor->Destroy();

	UE_LOG(LogWowPlayerChar, Log, TEXT("Character model set successfully"));
}

void AWowPlayerCharacter::SetupAnimationController(UWowAnimationController* AnimController)
{
	this->AnimationController = AnimController;
	UE_LOG(LogWowPlayerChar, Log, TEXT("Animation controller setup for local player character"));
}

void AWowPlayerCharacter::SetCharacterModelWithEquipment(UWorld* World, FMpqManager* Mpq, FWowAssetCache* Cache,
	uint8 Race, uint8 Gender, uint8 SkinColor, uint8 Face, uint8 HairStyle, uint8 HairColor, uint8 FacialHair, const TArray<FWowCharacterEquipment>* Equipment,
    const FWowGuildEmblem* GuildEmblem)
{
	if (!World || !Mpq || !Cache)
	{
		UE_LOG(LogWowPlayerChar, Warning, TEXT("SetCharacterModelWithEquipment: Missing required parameters"));
		return;
	}

	// Build character parameters
	FWowCharacterBuilder::FCharacterParams Params;
	Params.Race = static_cast<FWowCharacterBuilder::ERace>(Race);
	Params.Gender = static_cast<FWowCharacterBuilder::EGender>(Gender);
	Params.Customization.RaceId = Race;
	Params.Customization.Gender = Gender;
	Params.Customization.SkinColor = SkinColor;
	Params.Customization.FaceVariation = Face;
	Params.Customization.HairStyle = HairStyle;
	Params.Customization.HairColor = HairColor;
	Params.Customization.FacialHairStyle = FacialHair;

	// Map equipment if provided
	if (Equipment)
	{
		Params.BodyEquipment.RaceId = Race;
		Params.BodyEquipment.Gender = Gender;

		// Map equipment slots based on inventory type
		// WoW 3.3.5 equipment slots: https://wowdev.wiki/Inventory_type
		for (const FWowCharacterEquipment& EquipItem : *Equipment)
		{
			if (EquipItem.DisplayId > 0)
			{
				switch (EquipItem.InventoryType)
				{
				case 1:
					Params.Equipment.Add({uint32(EquipItem.DisplayId), FWowEquipmentManager::EAttachmentPoint::Helmet});
					break;
				case 3:
					Params.Equipment.Add({uint32(EquipItem.DisplayId), FWowEquipmentManager::EAttachmentPoint::RightShoulder});
					Params.Equipment.Add({uint32(EquipItem.DisplayId), FWowEquipmentManager::EAttachmentPoint::LeftShoulder});
					break;
				case 16:
					Params.BodyEquipment.CapeDisplayId = EquipItem.DisplayId;
					break;
				case 4:  // Shirt
					Params.BodyEquipment.ShirtDisplayId = EquipItem.DisplayId;
					break;
				case 5:  // Chest
					Params.BodyEquipment.ChestDisplayId = EquipItem.DisplayId;
					Params.BodyEquipment.bIsRobeEquipped = false;
					break;
				case 20: // Robe (hides leg geosets)
					Params.BodyEquipment.ChestDisplayId = EquipItem.DisplayId;
					Params.BodyEquipment.bIsRobeEquipped = true;
					break;
				case 6:  // Waist/Belt
					Params.BodyEquipment.BeltDisplayId = EquipItem.DisplayId;
					break;
				case 7:  // Legs/Pants
					Params.BodyEquipment.PantsDisplayId = EquipItem.DisplayId;
					break;
				case 8:  // Feet/Boots
					Params.BodyEquipment.BootsDisplayId = EquipItem.DisplayId;
					break;
				case 9:  // Wrists/Bracers
					Params.BodyEquipment.BracersDisplayId = EquipItem.DisplayId;
					break;
				case 10: // Hands/Gloves
					Params.BodyEquipment.GlovesDisplayId = EquipItem.DisplayId;
					break;
				case 19: // Tabard
					Params.BodyEquipment.TabardDisplayId = EquipItem.DisplayId;
					break;
				case 13: // One-hand weapon
				case 15: // Ranged bow/gun
				case 17: // Two-hand weapon
				case 21: // Main hand
				case 22: // Off hand
				case 14: // Shield
				case 23: // Held in off hand
				case 26: // Ranged wand/thrown
				{
					FWowCharacterBuilder::FEquipmentSlot Slot;
					Slot.ItemDisplayId = EquipItem.DisplayId;
					Slot.AttachPoint = (EquipItem.Slot == 16 || EquipItem.InventoryType == 22 || EquipItem.InventoryType == 14 || EquipItem.InventoryType == 23)
						? FWowEquipmentManager::EAttachmentPoint::LeftHand
						: FWowEquipmentManager::EAttachmentPoint::RightHand;
					Params.Equipment.Add(Slot);
					break;
				}
				}
				UE_LOG(LogWowPlayerChar, Log, TEXT("  Equip slot: invType=%d displayId=%d"), EquipItem.InventoryType, EquipItem.DisplayId);
			}
		}
	}

	UE_LOG(LogWowPlayerChar, Log, TEXT("Setting character model with equipment: Race=%d Gender=%d Chest=%d Pants=%d"),
		Race, Gender, Params.BodyEquipment.ChestDisplayId, Params.BodyEquipment.PantsDisplayId);
    if(GuildEmblem && GuildEmblem->Valid()) {Params.BodyEquipment.UseGuildEmblem=true; Params.BodyEquipment.GuildEmblem=*GuildEmblem;}

	ApplyCameraFade(255);
	FWowEquipmentManager::ClearEquipment(GetMesh());
	// Remove any existing skeletal mesh components (except the default one)
	TArray<USkeletalMeshComponent*> ExistingMeshes;
	GetComponents<USkeletalMeshComponent>(ExistingMeshes);
	for (USkeletalMeshComponent* ExistingMesh : ExistingMeshes)
	{
		if (ExistingMesh != GetMesh()) // Keep the default character mesh component
		{
			ExistingMesh->DestroyComponent();
		}
	}

	// Create a temporary actor to build the character, then extract its components
	FVector TempLocation = GetActorLocation() + FVector(0, 0, -10000); // Spawn far below to avoid visual artifacts
	FRotator TempRotation = GetActorRotation();

	AActor* TempCharacterActor = nullptr;

	// Try the full equipment version first
	if (Params.Equipment.Num() > 0 ||
		(Params.BodyEquipment.ChestDisplayId > 0 || Params.BodyEquipment.PantsDisplayId > 0 ||
		 Params.BodyEquipment.BootsDisplayId > 0 || Params.BodyEquipment.GlovesDisplayId > 0 ||
		 Params.BodyEquipment.ShirtDisplayId > 0 || Params.BodyEquipment.BracersDisplayId > 0 ||
		 Params.BodyEquipment.BeltDisplayId > 0 || Params.BodyEquipment.TabardDisplayId > 0 || Params.BodyEquipment.CapeDisplayId > 0))
	{
		TempCharacterActor = FWowCharacterBuilder::SpawnCharacterWithEquipment(
			World, Mpq, Cache, Params, TempLocation, TempRotation);
	}

	// Fallback to simple character spawn without equipment if full version fails
	if (!TempCharacterActor)
	{
		UE_LOG(LogWowPlayerChar, Log, TEXT("Falling back to simple character spawn without equipment"));
		TempCharacterActor = FWowCharacterBuilder::SpawnCharacter(
			World, Mpq, Cache, Params.Race, Params.Gender, TempLocation, TempRotation);
	}

	if (!TempCharacterActor)
	{
		UE_LOG(LogWowPlayerChar, Warning, TEXT("Failed to spawn any character for model extraction"));
		return;
	}

	// Extract skeletal mesh components from the temporary actor
	TArray<USkeletalMeshComponent*> TempMeshes;
	TempCharacterActor->GetComponents<USkeletalMeshComponent>(TempMeshes);

	// Get the animation controller from the temp actor first
	UWowAnimationController* TempAnimController = FWowCharacterBuilder::GetAnimationController(TempCharacterActor);

	if (TempMeshes.Num() > 0)
	{
		// Copy the main skeletal mesh to our character's mesh component
		USkeletalMeshComponent* MainMesh = TempMeshes[0];
		if (MainMesh && MainMesh->GetSkeletalMeshAsset())
		{
			GetMesh()->SetSkeletalMesh(MainMesh->GetSkeletalMeshAsset());
			GetMesh()->SetVisibility(true, true);
			GetMesh()->SetHiddenInGame(false, true);
			GetMesh()->SetOwnerNoSee(false);
			GetMesh()->SetAnimationMode(EAnimationMode::AnimationSingleNode);

			// Copy materials
			for (int32 MatIdx = 0; MatIdx < MainMesh->GetNumMaterials(); ++MatIdx)
			{
				GetMesh()->SetMaterial(MatIdx, MainMesh->GetMaterial(MatIdx));
			}

			// Copy animation controller from temp actor
			if (TempAnimController && TempAnimController->IsInitialized())
			{
				UWowAnimationController* PlayerAnimController = NewObject<UWowAnimationController>(this, TEXT("PlayerAnimationController"));

				PlayerAnimController->InitializeFromController(GetMesh(), TempAnimController);
				SetupAnimationController(PlayerAnimController);
			}
			else
			{
				// Fallback: use single animation mode with idle animation if available
				if (UAnimSequence* PlayingAnim = Cast<UAnimSequence>(MainMesh->AnimationData.AnimToPlay.Get()))
				{
					GetMesh()->PlayAnimation(PlayingAnim, true);
					UE_LOG(LogWowPlayerChar, Log, TEXT("Playing fallback animation from temp actor"));
				}
				else
				{
					UE_LOG(LogWowPlayerChar, Log, TEXT("No animation available from temp actor"));
				}
			}

            // Copy geoset section visibility from temp actor mesh
            // (ShowMaterialSection state does not transfer with SetSkeletalMesh)
            int32 HiddenSections = 0;
            for (int32 SecIdx = 0; SecIdx < MainMesh->GetNumMaterials(); ++SecIdx)
            {
                bool bVisible = MainMesh->IsMaterialSectionShown(SecIdx, 0);
                GetMesh()->ShowMaterialSection(SecIdx, SecIdx, bVisible, 0);
                if (!bVisible) ++HiddenSections;
            }
            if (HiddenSections > 0)
            {
                UE_LOG(LogWowPlayerChar, Log, TEXT("Copied geoset visibility: %d sections hidden (robe/equipment)"), HiddenSections);
            }

			// Position mesh so feet are at capsule bottom
			GetMesh()->SetRelativeLocation(FVector(0, 0, -GetCapsuleComponent()->GetScaledCapsuleHalfHeight()));

			// Fix M2 model orientation: M2 models face +Y in WoW space, need -90 degree yaw for UE5
			GetMesh()->SetRelativeRotation(FRotator(0, -90, 0));

			UE_LOG(LogWowPlayerChar, Log, TEXT("Applied main character mesh to player"));
		}

		// Handle additional meshes (like separate hair) - attach as child components
		for (int32 i = 1; i < TempMeshes.Num(); ++i)
		{
			USkeletalMeshComponent* ExtraMesh = TempMeshes[i];
			if (ExtraMesh && ExtraMesh->GetSkeletalMeshAsset())
			{
				// Create a new skeletal mesh component on our character
				FString ComponentName = FString::Printf(TEXT("CharacterMesh_%d"), i);
				USkeletalMeshComponent* NewMeshComp = NewObject<USkeletalMeshComponent>(this, *ComponentName);
				NewMeshComp->SetupAttachment(GetMesh());
				NewMeshComp->SetSkeletalMesh(ExtraMesh->GetSkeletalMeshAsset());
				NewMeshComp->SetCastShadow(true);
				NewMeshComp->SetLightingChannels(true,true,false);
				NewMeshComp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
				NewMeshComp->SetLeaderPoseComponent(GetMesh()); // Follow main mesh animations

				// Copy materials
				for (int32 MatIdx = 0; MatIdx < ExtraMesh->GetNumMaterials(); ++MatIdx)
				{
					NewMeshComp->SetMaterial(MatIdx, ExtraMesh->GetMaterial(MatIdx));
				}

				NewMeshComp->RegisterComponent();
				UE_LOG(LogWowPlayerChar, Log, TEXT("Added additional character mesh component: %s"), *ComponentName);
			}
		}
	}

	if (!TempMeshes.IsEmpty()) FWowEquipmentManager::CopyEquipment(TempMeshes[0], GetMesh());

	// Clean up the temporary actor
	TempCharacterActor->Destroy();

	UE_LOG(LogWowPlayerChar, Log, TEXT("Character model with equipment set successfully"));
}
