#include "WowGameplayController.h"
#include "WowKeyBindings.h"
#include "WowConnectionManager.h"
#include "WowPacketHandler.h"
#include "WowEntity.h"
#include "WowUpdateFields.h"
#include "WowVisibleEquipment.h"
#include "WowOpcodes.h"
#include "WowLocalMovementTransitions.h"
#include "WowLocalPlayerModel.h"
#include "WowBarberShop.h"
#include "WowPlayerCharacter.h"
#include "WowUIManager.h"
#include "WowFrameManager.h"
#include "WowGameUI.h"
#include "WowEventSystem.h"
#include "WowWorldManager.h"
#include "WowSkyManager.h"
#include "WowLoginController.h"
#include "WowAudioManager.h"
#include "IdleWowScreenEffect.h"
#include "Formats/Dbc/MapDbc.h"
#include "WowCharacterBuilder.h"
#include "WowAnimationController.h"
#include "WowM2AnimInstance.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/Texture2D.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "SWowCombatLog.h"
#include "SWowChatWindow.h"
#include "SWowDuelInvite.h"
#include "SWowPartyFrame.h"
#include "SWowPartyInvite.h"
#include "SWowTaxiMap.h"
#include "UI/SWowQuestLog.h"
#include "UI/SWowGuildRoster.h"
#include "UI/SWowMailbox.h"
#include "UI/SWowTalentWindow.h"
#include "WowDeathManager.h"
#include "WowSpellMissile.h"
#include "WowM2EmitterComponent.h"
#include "WowItemMotionTrailComponent.h"
#include "WowDoodadManager.h"
#include "WowEquipmentManager.h"
#include "Formats/M2Types.h"
#include "Formats/Dbc/DbcStore.h"
#include "Formats/DbcParser.h"
#include "Mpq/MpqManager.h"
#include "WowTooltipManager.h"
#include "UI/SWowActionBar.h"
#include "UI/SWowMinimap.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerInput.h"
#include "Kismet/GameplayStatics.h"
#include "Coord/WowCoordinate.h"
#include "Components/WidgetComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/BoxComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/Material.h"
#include "WowWorldCollision.h"
#include "WowPlayerMovementComponent.h"
#include "WowTerrainMaterial.h"
#include "ProceduralMeshComponent.h"
#include "Widgets/SViewport.h"
#include "SWowCastBar.h"
#include "WowFloatingText.h"
#include "Formats/Dbc/DbcStore.h"
#include "Engine/GameViewportClient.h"
#include "Engine/LocalPlayer.h"
#include "SceneView.h"
#include "ConvexVolume.h"
#include "Components/MeshComponent.h"
#include "Framework/Application/SlateApplication.h"
#include "Styling/AppStyle.h"
#include "Widgets/SWeakWidget.h"
#include "Widgets/SCanvas.h"
#include "Widgets/SOverlay.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Notifications/SProgressBar.h"
#include "Widgets/Text/STextBlock.h"
#include "Engine/World.h"
#include "TimerManager.h"

DEFINE_LOG_CATEGORY_STATIC(LogWowGameplay, Log, All);

namespace
{
bool IsFeignDeathPose(const FWowEntity& Unit)
{
    // 12340 animates the DYNAMIC_FLAGS 0x20 transition and keeps the pose
    // while UNIT_FIELD_FLAGS_2 reports Feign Death.
    constexpr uint32 FeignDeathFlag2 = 0x00000001;
    return (Unit.GetField(UnitField::DYNAMIC_FLAGS) & WowDynFlags::DEAD) != 0
        || (Unit.GetField(UnitField::FLAGS_2) & FeignDeathFlag2) != 0;
}

bool UsesRemoteFootMovement(const FWowEntity& Entity, uint64 ControlledUnitGuid)
{
    const auto& Move = Entity.Movement;
    constexpr uint32 OtherModes = WowLocalMovement::VerticalMask | WowLocalMovement::VerticalModes |
        WowMovementFlags::ON_TRANSPORT | WowMovementFlags::DISABLE_GRAVITY | WowMovementFlags::HOVER;
    return Entity.IsPlayer() && Entity.Guid != ControlledUnitGuid && Entity.GetHealth() > 0 && !Entity.VehicleId &&
        !Move.bHasActiveSpline && !Move.TransportGuid && Move.SplineFlightFallStartedAt <= 0.0 &&
        Move.KnockbackReceivedAt <= 0.0 && !(Move.MoveFlags & OtherModes) &&
        !(Move.MoveFlags2 & WowMovementFlag2::DisableGravity);
}

bool CanUsePlayerFlightLocomotion(const FWowEntity& Entity)
{
    return Entity.IsPlayer() && !Entity.VehicleId && Entity.Movement.TransportSeat < 0
        && !Entity.Movement.bHasActiveSpline && !Entity.GetField(UnitField::MOUNTDISPLAYID);
}

FItemUiDbc::FWeaponSequences GetMeleeSequences(const FWowPacketHandler& Handler, const FWowEntity& Entity, bool Offhand = false)
{
    const uint16 Slot = Offhand ? 1 : 0;
    const uint32 Entry = Entity.GetField(Entity.IsPlayer()
        ? PlayerField::VISIBLE_ITEM_BASE + (PlayerField::EQUIPMENT_SLOT_MAINHAND + Slot) * 2
        : UnitField::VIRTUAL_ITEM_SLOT_ID + Slot);
    const auto& Items = FDbcStore::Get().ItemUi();
    if (const auto* Item = Handler.ItemTemplates.Find(Entry))
        return Item->Class == 2 ? Items.MeleeSequencesForSubclass(Item->Subclass) : FItemUiDbc::FWeaponSequences{};
    return Items.MeleeSequences(Entry);
}

TSharedPtr<SWidget> GetWowGameViewportWidget()
{
	if (!GEngine || !GEngine->GameViewport)
	{
		return nullptr;
	}

	return StaticCastSharedPtr<SWidget>(GEngine->GameViewport->GetGameViewportWidget());
}

void ApplyWowGameAndUiInputMode(APlayerController* PlayerController, const TSharedPtr<SWidget>& WidgetToFocus)
{
	if (!PlayerController)
	{
		return;
	}

	FInputModeGameAndUI InputMode;
	if (WidgetToFocus.IsValid())
	{
		InputMode.SetWidgetToFocus(WidgetToFocus);
	}
	InputMode.SetHideCursorDuringCapture(false);
	InputMode.SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock);
	PlayerController->SetInputMode(InputMode);
}

void FocusWowGameViewport()
{
	if (FSlateApplication::IsInitialized())
	{
		FSlateApplication::Get().SetAllUserFocusToGameViewport(EFocusCause::SetDirectly);
	}
}

void UpdateGameplayCursor(APlayerController& Controller, EMouseCursor::Type Cursor)
{
    if (Controller.CurrentMouseCursor == Cursor) return;
    Controller.CurrentMouseCursor = Cursor;
    // Refresh the pointer under a stationary mouse as the HUD takes or gives
    // back ownership (world entry, leaving the viewport or a UI reload).
    if (FSlateApplication::IsInitialized()) FSlateApplication::Get().QueryCursor();
}

bool IsWowUiConsumingKeyboardInput()
{
	if (!FSlateApplication::IsInitialized())
	{
		return false;
	}

	const TSharedPtr<SWidget> FocusedWidget = FSlateApplication::Get().GetKeyboardFocusedWidget();
	if (!FocusedWidget.IsValid())
	{
		return false;
	}

	// Only suppress gameplay hotkeys when a text input widget has focus.
	// In WoW, only chat edit boxes and similar text fields consume keyboard input.
	// Regular frame clicks don't steal keyboard focus from gameplay.
	const FString WidgetType = FocusedWidget->GetType().ToString();
	return WidgetType.Contains(TEXT("EditableText")) || WidgetType.Contains(TEXT("SEditableText"));
}

}

AWowGameplayController::AWowGameplayController()
{
	bShowMouseCursor = true;
	bEnableClickEvents = true;
	bEnableMouseOverEvents = true;
	PrimaryActorTick.bCanEverTick = true;

	// Create Game UI component
	GameUI = CreateDefaultSubobject<UWowGameUI>(TEXT("WowGameUI"));
}

void AWowGameplayController::BeginPlay()
{
	Super::BeginPlay();
	ApplyWowGameAndUiInputMode(this, GetWowGameViewportWidget());
	FocusWowGameViewport();
	bShowMouseCursor = true;
	bEnableClickEvents = true;
	bEnableMouseOverEvents = true;

	// Cache UIManager early so OnUpdate ticks even without networking
	if (UGameInstance* GI = GetGameInstance())
	{
		UIManager = GI->GetSubsystem<UWowUIManager>();
        if(UIManager) UIManager->SetAreaResolver([WeakThis=TWeakObjectPtr<AWowGameplayController>(this),Manager=TWeakObjectPtr<AWowWorldManager>()]() mutable ->uint32
        {
            if(!WeakThis.IsValid() || !WeakThis->GetPawn()) return 0;
            if(!Manager.IsValid()) Manager=Cast<AWowWorldManager>(UGameplayStatics::GetActorOfClass(WeakThis->GetWorld(),AWowWorldManager::StaticClass()));
            return Manager.IsValid()?Manager->GetAreaAt(WeakThis->GetPawn()->GetActorLocation()):0;
        });
        if(UIManager) UIManager->SetKeyResolver([WeakThis=TWeakObjectPtr<AWowGameplayController>(this)](const FKey& Key)->bool
        {
            if(WeakThis.IsValid() && (WeakThis->PressedBindingKeys.Contains(Key) || (!Key.IsModifierKey() && WeakThis->IsInputKeyDown(Key)))) return true;
#if !UE_BUILD_SHIPPING
            if (Key.IsModifierKey() && WeakThis.IsValid() && WeakThis->IsProbeModifierDown(Key)) return true;
#endif
            if(!FSlateApplication::IsInitialized()) return false;
            const auto M=FSlateApplication::Get().GetModifierKeys();
            return (Key==EKeys::LeftShift && M.IsLeftShiftDown()) || (Key==EKeys::RightShift && M.IsRightShiftDown()) ||
                (Key==EKeys::LeftControl && M.IsLeftControlDown()) || (Key==EKeys::RightControl && M.IsRightControlDown()) ||
                (Key==EKeys::LeftAlt && M.IsLeftAltDown()) || (Key==EKeys::RightAlt && M.IsRightAltDown());
        });
        if (UIManager) UIManager->SetBindingCommandDispatcher(
            [WeakThis = TWeakObjectPtr<AWowGameplayController>(this)](const FString& Command, bool bDown)
            {
                if (auto* Controller = WeakThis.Get()) Controller->RunBindingCommand(Command, bDown);
            },
            [WeakThis = TWeakObjectPtr<AWowGameplayController>(this)]
            {
                if (auto* Controller = WeakThis.Get()) Controller->CancelScriptBindings();
            });
		if(UIManager) UIManager->SetActorResolver([WeakThis=TWeakObjectPtr<AWowGameplayController>(this)](uint64 Guid)->AActor*
		{
			if(!WeakThis.IsValid() || !WeakThis->ConnectionManager) return nullptr;
			if(Guid==WeakThis->ConnectionManager->PacketHandler.EntityManager.LocalPlayerGuid) return WeakThis->GetPawn();
			if(auto* Found=WeakThis->SpawnedEntityActors.Find(Guid)) return Found->Get();
			return nullptr;
		});
		if (UIManager && UIManager->GetFrameManager())
		{
			// Bind native secure action dispatch — emulates WoW's C++ action button handling
			UIManager->GetFrameManager()->OnSecureActionDispatch.BindLambda([this](int32 ActionSlot)
			{
				ExecuteActionSlot(ActionSlot);
			});
			UIManager->GetFrameManager()->OnSecureSpellDispatch.BindLambda([this](int32 SpellId)
			{
				if (ConnectionManager)
				{
					const uint64 ExplicitTarget = ConnectionManager->OnResolveActionTarget.IsBound()
						? ConnectionManager->OnResolveActionTarget.Execute(0) : 0;
					ConnectionManager->SendCastSpell(SpellId, static_cast<int64>(ExplicitTarget));
				}
			});
		}
	}

	// Create managers
	DeathManager = NewObject<UWowDeathManager>(this);
	TooltipManager = NewObject<UWowTooltipManager>(this);

	// FrameXML owns casting feedback whenever its stock bar is available.
	TSharedRef<SWidget> CastBarContainer =
		SNew(SOverlay)
		.Visibility_Lambda([WeakThis=TWeakObjectPtr<AWowGameplayController>(this)]
        {
            if(!WeakThis.IsValid()) return EVisibility::Collapsed;
            const auto* UI=WeakThis->UIManager.Get(); const auto* Frames=UI?UI->GetFrameManager():nullptr;
            return Frames && Frames->FindFrame(TEXT("CastingBarFrame"))>=0?EVisibility::Collapsed:EVisibility::SelfHitTestInvisible;
        })
		+ SOverlay::Slot()
		.HAlign(HAlign_Center)
		.VAlign(VAlign_Bottom)
		.Padding(0, 0, 0, 80)
		[
			SAssignNew(CastBarWidget, SWowCastBar)
		];
	if (GEngine && GEngine->GameViewport)
	{
		GEngine->GameViewport->AddViewportWidgetForPlayer(GetLocalPlayer(), CastBarContainer, 1000);
	}

	CreateDuelStatusOverlay();
	FParse::Value(FCommandLine::Get(), TEXT("-testduel="), DebugDuelPreviewMode);
}

void AWowGameplayController::SetupInputComponent()
{
	Super::SetupInputComponent();

	// Left click for targeting and WoW UI hit testing
	InputComponent->BindKey(EKeys::LeftMouseButton, IE_Pressed, this, &AWowGameplayController::OnLeftClick);
	InputComponent->BindKey(EKeys::LeftMouseButton, IE_Released, this, &AWowGameplayController::OnLeftClickReleased);

	// Right click for auto-attack - use IE_Pressed for immediate responsiveness
	InputComponent->BindKey(EKeys::RightMouseButton, IE_Pressed, this, &AWowGameplayController::OnRightClick);
	InputComponent->BindKey(EKeys::RightMouseButton, IE_Released, this, &AWowGameplayController::OnRightClickReleased);

	// Action bar keybinds - use IE_Pressed for immediate responsiveness like WoW
	InputComponent->BindKey(EKeys::One, IE_Pressed, this, &AWowGameplayController::OnActionSlot1);
	InputComponent->BindKey(EKeys::Two, IE_Pressed, this, &AWowGameplayController::OnActionSlot2);
	InputComponent->BindKey(EKeys::Three, IE_Pressed, this, &AWowGameplayController::OnActionSlot3);
	InputComponent->BindKey(EKeys::Four, IE_Pressed, this, &AWowGameplayController::OnActionSlot4);
	InputComponent->BindKey(EKeys::Five, IE_Pressed, this, &AWowGameplayController::OnActionSlot5);
	InputComponent->BindKey(EKeys::Six, IE_Pressed, this, &AWowGameplayController::OnActionSlot6);
	InputComponent->BindKey(EKeys::Seven, IE_Pressed, this, &AWowGameplayController::OnActionSlot7);
	InputComponent->BindKey(EKeys::Eight, IE_Pressed, this, &AWowGameplayController::OnActionSlot8);
	InputComponent->BindKey(EKeys::Nine, IE_Pressed, this, &AWowGameplayController::OnActionSlot9);
	InputComponent->BindKey(EKeys::Zero, IE_Pressed, this, &AWowGameplayController::OnActionSlot0);
	InputComponent->BindKey(EKeys::Hyphen, IE_Pressed, this, &AWowGameplayController::OnActionSlotMinus);
	InputComponent->BindKey(EKeys::Equals, IE_Pressed, this, &AWowGameplayController::OnActionSlotEquals);

	// Tab targeting — select closest enemy
	InputComponent->BindKey(EKeys::Tab, IE_Pressed, this, &AWowGameplayController::OnTabTarget);

	// Minimap toggle
	InputComponent->BindKey(EKeys::M, IE_Pressed, this, &AWowGameplayController::OnToggleMap);

	// Chat input
	InputComponent->BindKey(EKeys::Enter, IE_Pressed, this, &AWowGameplayController::OnEnterKey);

	// Escape — clear target, stop auto-attack, close UI panels
	InputComponent->BindKey(EKeys::Escape, IE_Pressed, this, &AWowGameplayController::OnEscapeKey);

	// Inventory UI keys
	InputComponent->BindKey(EKeys::B, IE_Pressed, this, &AWowGameplayController::OnBagKey);
	InputComponent->BindKey(EKeys::C, IE_Pressed, this, &AWowGameplayController::OnCharacterKey);
	InputComponent->BindKey(EKeys::L, IE_Pressed, this, &AWowGameplayController::OnQuestLogKey);
	InputComponent->BindKey(EKeys::J, IE_Pressed, this, &AWowGameplayController::OnGuildRosterKey);
	InputComponent->BindKey(EKeys::N, IE_Pressed, this, &AWowGameplayController::OnTalentKey);
	InputComponent->BindKey(EKeys::P, IE_Pressed, this, &AWowGameplayController::OnSpellbookKey);
}

void AWowGameplayController::BindEntityEvents()
{
	if (!ConnectionManager) return;
    ConnectionManager->SelectNearestTarget.BindUObject(this, &AWowGameplayController::SelectNearestTarget);
    ConnectionManager->FollowUnit.BindUObject(this, &AWowGameplayController::StartAutoFollow);
	ConnectionManager->OnGlyphTargetingChanged.AddWeakLambda(this,[this]()
    {
        FireUIEvent(ConnectionManager->HasPendingGlyph()?TEXT("USE_GLYPH"):TEXT("CURRENT_SPELL_CAST_CHANGED"));
        FireUIEvent(TEXT("CURSOR_UPDATE"));
    });
    ConnectionManager->OnCursorChanged.AddWeakLambda(this,[this, bHeldBankMoney = false, bHeldWalletMoney = false]() mutable
	{
        if (!ConnectionManager->HasPendingGroundSpell()) SetGroundSpellReticleState(EGroundSpellReticle::Hidden);
        const bool bBankMoney = ConnectionManager->GetGuildBankCursorMoney() != 0;
        const bool bWalletMoney = ConnectionManager->GetCursorMoney() != 0;
        const bool bRefreshBank = bHeldBankMoney != bBankMoney;
        const bool bRefreshWallet = bHeldWalletMoney != bWalletMoney;
        bHeldBankMoney = bBankMoney;
        bHeldWalletMoney = bWalletMoney;
        if (bRefreshBank) FireUIEvent(TEXT("GUILDBANK_UPDATE_MONEY"));
        if (bRefreshWallet) FireUIEvent(TEXT("PLAYER_MONEY"));
		FireUIEvent(TEXT("CURSOR_UPDATE"));
		const bool bShowPetGrid = ConnectionManager->HasCursorPetActionPayload();
		if (bShowPetGrid != bPetActionCursorGridShown)
		{
			bPetActionCursorGridShown = bShowPetGrid;
			FireUIEvent(bShowPetGrid ? TEXT("PET_BAR_SHOWGRID") : TEXT("PET_BAR_HIDEGRID"));
		}
		FireUIEvent(ConnectionManager->HasCursorPayload() && !bShowPetGrid ? TEXT("ACTIONBAR_SHOWGRID") : TEXT("ACTIONBAR_HIDEGRID"));
        if(UIManager && UIManager->GetEventSystem()) for(int32 Bag=-2;Bag<=11;++Bag)
            UIManager->GetEventSystem()->FireEventNumbers(TEXT("BAG_UPDATE"),{double(Bag)});
	});
	ConnectionManager->PacketHandler.OnUnitAuraUpdate.AddWeakLambda(this,[this](uint64 Guid)
	{
        // Preserve remove/reapply transitions even if both arrive in one frame.
        UpdateSpellEffects();
        const auto& Entities = ConnectionManager->PacketHandler.EntityManager;
        if (Guid == Entities.LocalPlayerGuid)
        {
            FireUIEvent(TEXT("UNIT_AURA"), {TEXT("player")});
            uint32 MountAura = 0;
            if (const auto* Player = Entities.GetLocalPlayer())
            {
                for (const auto& Aura : Player->Auras)
                {
                    if (!Aura.bActive) continue;
                    const auto* Spell = FDbcStore::Get().Spells().GetById(Aura.SpellId);
                    if (!Spell || (Spell->EffectApplyAuraName[0] != 78 && Spell->EffectApplyAuraName[1] != 78 &&
                        Spell->EffectApplyAuraName[2] != 78)) continue;
                    MountAura = Aura.SpellId;
                    break;
                }
            }
            if (LastKnownLocalMountAura != MountAura)
            {
                LastKnownLocalMountAura = MountAura;
                FireUIEvent(TEXT("COMPANION_UPDATE"), {TEXT("MOUNT")});
            }
        }
        else if (Guid == TargetGuid) FireUIEvent(TEXT("UNIT_AURA"), {TEXT("target")});
	});
	ConnectionManager->PacketHandler.OnComboPointsUpdated.AddWeakLambda(this, [this]()
	{
		FireUIEvent(TEXT("UNIT_COMBO_POINTS"), {TEXT("player")});
		FireUIEvent(TEXT("ACTIONBAR_UPDATE_USABLE"));
	});
    ConnectionManager->PacketHandler.OnPetComboPointsUpdated.AddWeakLambda(this, [this]()
    {
        FireUIEvent(TEXT("UNIT_COMBO_POINTS"), {TEXT("pet")});
        FireUIEvent(TEXT("ACTIONBAR_UPDATE_USABLE"));
        FireUIEvent(TEXT("PET_BAR_UPDATE_USABLE"));
    });

	// Listen for login verify world — teleport pawn to spawn position
	ConnectionManager->PacketHandler.OnLoginVerifyWorld.AddUObject(
		this, &AWowGameplayController::OnLoginVerifyWorld);
	ConnectionManager->PacketHandler.OnRealmClockChanged.RemoveAll(this);
    auto& CalendarPackets = ConnectionManager->PacketHandler;
    CalendarPackets.OnCalendarPending.RemoveAll(this);
    CalendarPackets.OnCalendarList.RemoveAll(this);
    CalendarPackets.OnCalendarEvent.RemoveAll(this);
    CalendarPackets.OnCalendarEventUpdated.RemoveAll(this);
    CalendarPackets.OnSavedInstancesChanged.RemoveAll(this);
    CalendarPackets.OnRaidLockExtended.RemoveAll(this);
    CalendarPackets.OnCalendarPending.AddWeakLambda(this, [this]
    {
        FireUIEvent(TEXT("CALENDAR_UPDATE_PENDING_INVITES"));
    });
    CalendarPackets.OnCalendarList.AddWeakLambda(this, [this]
    {
        FireUIEvent(TEXT("CALENDAR_UPDATE_EVENT_LIST"));
        // FrameXML closes a detail pane if its event is no longer visible in the grid.
        const auto* Frames = UIManager ? UIManager->GetFrameManager() : nullptr;
        if (ConnectionManager->PacketHandler.Calendar.SelectedLockout && Frames &&
            Frames->IsFrameDrawn(Frames->FindFrame(TEXT("CalendarViewRaidFrame"))))
        {
            FireUIEvent(TEXT("CALENDAR_OPEN_EVENT"), {TEXT("RAID_LOCKOUT")});
        }
    });
    CalendarPackets.OnCalendarEvent.AddWeakLambda(this, [this]
    {
        if (const auto& Details = ConnectionManager->PacketHandler.Calendar.Details; Details)
            FireUIEvent(TEXT("CALENDAR_OPEN_EVENT"), {Details->CalendarType()});
    });
    CalendarPackets.OnCalendarEventUpdated.AddWeakLambda(this, [this]
    {
        FireUIEvent(TEXT("CALENDAR_UPDATE_EVENT"));
    });
    CalendarPackets.OnSavedInstancesChanged.AddWeakLambda(this, [this]
    {
        FireUIEvent(TEXT("UPDATE_INSTANCE_INFO"));
    });
    CalendarPackets.OnRaidLockExtended.AddWeakLambda(this, [this](uint32 MapId, uint32 Difficulty, bool bExtended)
    {
        const auto* Events = UIManager ? UIManager->GetEventSystem() : nullptr;
        const auto& Maps = FDbcStore::Get().Maps();
        const auto* Map = Maps.GetById(MapId);
        if (!Events || !Map) return;
        FString Name = Map->Name;
        if (const auto* Mode = Maps.GetDifficulty(MapId, Difficulty); Mode && !Mode->Label.IsEmpty())
        {
            Name = Events->ResolveText(TEXT("DUNGEON_NAME_WITH_DIFFICULTY"))
                .Replace(TEXT("%1$s"), *Name).Replace(TEXT("%2$s"), *Events->ResolveText(Mode->Label));
        }
        const FString Message = Events->ResolveText(bExtended ? TEXT("RAID_INSTANCE_LOCK_EXTENDED") :
            TEXT("RAID_INSTANCE_LOCK_NOT_EXTENDED")).Replace(TEXT("%s"), *Name);
        OnChatMessage(0, 0, 0, FString(), Message, FString(), 0);
    });
	ConnectionManager->PacketHandler.OnRealmClockChanged.AddUObject(this, &AWowGameplayController::OnRealmClockChanged);
	OnRealmClockChanged(); // Login packets may have arrived before the gameplay controller.

	// Listen for teleport requests from server
	ConnectionManager->PacketHandler.OnTeleportRequest.AddUObject(
		this, &AWowGameplayController::OnTeleportRequest);
	ConnectionManager->PacketHandler.OnLocalMonsterMove.AddUObject(
		this, &AWowGameplayController::OnLocalMonsterMove);
	ConnectionManager->PacketHandler.OnLocalFlightPermissionChanged.AddUObject(
		this, &AWowGameplayController::OnLocalFlightPermissionChanged);
	ConnectionManager->PacketHandler.OnLocalRootChanged.AddUObject(this, &AWowGameplayController::OnLocalRootChanged);
    ConnectionManager->PacketHandler.OnLocalMovementControl.AddWeakLambda(this,[this](bool Allowed)
    {
        if (auto* Character=Cast<AWowPlayerCharacter>(GetPawn())) Character->SetRealmInputAllowed(Allowed);
    });
    ConnectionManager->PacketHandler.OnLocalKnockBack.AddWeakLambda(this,[this](FWowMovementInfo& Move)
    {
        auto* Character=Cast<AWowPlayerCharacter>(GetPawn());
        if (!Character) return;
        CaptureMovementOrderPose(*Character,Move);
        const FVector Impulse(Move.JumpCosAngle*Move.JumpXYSpeed,-Move.JumpSinAngle*Move.JumpXYSpeed,-Move.JumpZSpeed);
        Character->ApplyRealmKnockback(Impulse*FWowCoordinate::SCALE);
        MovementFallStarted=GetWorld()->GetTimeSeconds();
        MovementJumpZSpeed=Move.JumpZSpeed;
        LastSentMovementFlags=Move.MoveFlags;
    });
	ConnectionManager->PacketHandler.OnLocalCollisionHeightChanged.AddUObject(this, &AWowGameplayController::OnLocalCollisionHeightChanged);
	ConnectionManager->PacketHandler.OnLocalSurfaceEffectsChanged.AddUObject(this, &AWowGameplayController::OnLocalSurfaceEffectsChanged);
	ConnectionManager->OnStanceInput.BindUObject(this, &AWowGameplayController::SetSitOrDescendInput);
    ConnectionManager->OnBuildVehicleSpellTrajectory.BindUObject(this, &AWowGameplayController::BuildVehicleSpellTrajectory);

	// Listen for map transfers
	ConnectionManager->PacketHandler.OnMapTransfer.AddUObject(
		this, &AWowGameplayController::OnMapTransfer);

	// Listen for entity updates — sync local player position from server
	ConnectionManager->PacketHandler.EntityManager.OnEntityUpdated.AddUObject(
		this, &AWowGameplayController::OnEntityUpdated);

	// Listen for entity creation/destruction — spawn/destroy character models
	ConnectionManager->PacketHandler.EntityManager.OnEntityCreated.AddUObject(
		this, &AWowGameplayController::OnEntityCreated);
	ConnectionManager->PacketHandler.EntityManager.OnEntityDestroyed.AddUObject(
		this, &AWowGameplayController::OnEntityDestroyed);
	ConnectionManager->PacketHandler.OnItemTemplateReceived.AddUObject(
		this, &AWowGameplayController::OnRemotePlayerItemTemplate);
	ConnectionManager->PacketHandler.OnEntityDeath.AddUObject(
		this, &AWowGameplayController::OnEntityDeath);

	// Forward SMSG opcodes to UI event system
	ConnectionManager->PacketHandler.OnOpcodeReceived.AddUObject(
		this, &AWowGameplayController::OnOpcodeReceived);

	// Listen for player inventory updates
	ConnectionManager->PacketHandler.OnPlayerInventoryUpdate.AddUObject(
		this, &AWowGameplayController::OnPlayerInventoryUpdated);

	// Bind combat log events
	ConnectionManager->PacketHandler.OnSpellStart.AddUObject(
		this, &AWowGameplayController::OnSpellStart);
	ConnectionManager->PacketHandler.OnSpellLaunch.AddUObject(
		this, &AWowGameplayController::OnSpellGo);
    ConnectionManager->PacketHandler.OnDirectSpellVisual.AddUObject(
        this, &AWowGameplayController::OnDirectSpellVisual);
	ConnectionManager->PacketHandler.OnSpellFailure.AddUObject(
		this, &AWowGameplayController::OnSpellFailure);
	ConnectionManager->PacketHandler.OnAttackerStateUpdate.AddUObject(
		this, &AWowGameplayController::OnAttackerStateUpdate);
	ConnectionManager->PacketHandler.OnAttackStart.AddUObject(
		this, &AWowGameplayController::OnServerAttackStart);
	ConnectionManager->PacketHandler.OnAttackStop.AddUObject(
		this, &AWowGameplayController::OnServerAttackStop);
    const auto PlayUnitSound = [this](uint32 Sound, uint64 Guid, bool Reaction)
    {
        const auto* Entity = ConnectionManager->PacketHandler.EntityManager.Find(Guid);
        auto* Audio = Cast<AWowAudioManager>(UGameplayStatics::GetActorOfClass(this, AWowAudioManager::StaticClass()));
        if (!Entity || !Audio) return;
        const AActor* Actor = Guid == ConnectionManager->PacketHandler.EntityManager.LocalPlayerGuid
            ? static_cast<AActor*>(GetPawn()) : SpawnedEntityActors.FindRef(Guid).Get();
        Audio->PlaySoundEffect(Sound, IsValid(Actor) ? Actor->GetActorLocation() : FWowCoordinate::WowToUE(Entity->Movement.Position),
            Reaction ? Guid : 0);
    };
    ConnectionManager->PacketHandler.OnObjectSound.AddWeakLambda(this,
        [PlayUnitSound](uint32 Sound, uint64 Guid) { PlayUnitSound(Sound, Guid, false); });
    ConnectionManager->PacketHandler.OnCreatureReactionSound.AddWeakLambda(this,
        [PlayUnitSound](uint32 Sound, uint64 Guid) { PlayUnitSound(Sound, Guid, true); });
    ConnectionManager->PacketHandler.OnDirectSound.AddWeakLambda(this, [this](uint32 Kit)
    {
        if (auto* Audio = Cast<AWowAudioManager>(UGameplayStatics::GetActorOfClass(this, AWowAudioManager::StaticClass())))
            Audio->PlaySoundEffect(Kit, {}, 0, true);
    });
    ConnectionManager->PacketHandler.OnClearMissilesForTarget.AddUObject(this,&AWowGameplayController::ClearMissilesForTarget);
    ConnectionManager->PacketHandler.OnDurabilityDeath.AddWeakLambda(this,[this]()
    {
        if (auto* Events=UIManager ? UIManager->GetEventSystem() : nullptr)
            Events->FireChatMessage(0x20,0,0,FString(),Events->ResolveText(TEXT("DURABILITYDAMAGE_DEATH")),FString());
    });
    ConnectionManager->PacketHandler.OnExperienceGain.AddWeakLambda(this,[this](const FWowExperienceGain& Gain)
    {
        if (auto* Events=UIManager ? UIManager->GetEventSystem() : nullptr)
            Events->FireExperienceGain(ConnectionManager->PacketHandler,Gain);
    });
	ConnectionManager->PacketHandler.OnPlayerBound.AddWeakLambda(this, [this](uint64, uint32 AreaId)
    {
        if (!UIManager || !UIManager->GetEventSystem()) return;
        const auto* Area = FDbcStore::Get().AreaTable().GetById(AreaId);
        if (!Area || Area->Name.IsEmpty()) return;
        FString Text = UIManager->GetEventSystem()->ResolveText(TEXT("ERR_DEATHBIND_SUCCESS_S"));
        if (Text.IsEmpty() || Text == TEXT("ERR_DEATHBIND_SUCCESS_S")) Text = TEXT("%s is now your home.");
        Text.ReplaceInline(TEXT("%1$s"), *Area->Name);
        Text.ReplaceInline(TEXT("%s"), *Area->Name);
        OnChatMessage(0, 0, 0, FString(), Text, FString(), 0);
    });
	ConnectionManager->PacketHandler.OnChatMessage.AddUObject(
		this, &AWowGameplayController::OnChatMessage);
    ConnectionManager->PacketHandler.OnChatComplaintAcknowledged.AddWeakLambda(this, [this]()
    {
        if (UIManager && UIManager->GetEventSystem())
            OnChatMessage(0, 0, 0, FString(), UIManager->GetEventSystem()->ResolveText(TEXT("COMPLAINT_ADDED")), FString(), 0);
    });

	// Bind spell and action bar events
	ConnectionManager->PacketHandler.OnInitialSpells.AddUObject(
		this, &AWowGameplayController::OnInitialSpells);
	ConnectionManager->PacketHandler.OnActionButtonsUpdated.AddUObject(
		this, &AWowGameplayController::OnActionButtonsUpdated);
	ConnectionManager->PacketHandler.OnPetBarUpdated.AddUObject(
		this, &AWowGameplayController::OnPetBarUpdated);

	// Bind emote events
	ConnectionManager->PacketHandler.OnEmote.AddUObject(
		this, &AWowGameplayController::OnEmote);

	// Bind party/group events
	ConnectionManager->PacketHandler.OnGroupUpdated.AddUObject(
		this, &AWowGameplayController::OnGroupUpdated);
	ConnectionManager->PacketHandler.OnRaidTargetsUpdated.AddUObject(
		this, &AWowGameplayController::OnRaidTargetsUpdated);
	ConnectionManager->PacketHandler.OnReadyCheckUpdated.AddUObject(
		this, &AWowGameplayController::OnReadyCheckUpdated);
	ConnectionManager->PacketHandler.OnDuelUpdated.AddUObject(
		this, &AWowGameplayController::OnDuelUpdated);
	ConnectionManager->PacketHandler.OnGroupInviteReceived.AddUObject(
		this, &AWowGameplayController::OnGroupInviteReceived);
    ConnectionManager->PacketHandler.OnGroupInviteDeclined.AddWeakLambda(this, [this](const FString& Name)
    {
        if (auto* Events = UIManager ? UIManager->GetEventSystem() : nullptr)
        {
            const FString Message = Events->ResolveText(TEXT("ERR_DECLINE_GROUP_S")).Replace(TEXT("%s"), *Name);
            OnChatMessage(0, 0, 0, {}, Message, {}, 0);
        }
        if (auto* Audio = Cast<AWowAudioManager>(UGameplayStatics::GetActorOfClass(this, AWowAudioManager::StaticClass())))
        {
            const auto* Sound = FDbcStore::Get().SoundEntries().GetAll().FindByPredicate([](const auto& Entry)
            {
                return Entry.Name.Equals(TEXT("igPlayerInviteDecline"), ESearchCase::IgnoreCase);
            });
            if (Sound) Audio->PlaySoundEffect(Sound->ID);
        }
    });
    ConnectionManager->PacketHandler.OnGroupUninvited.AddWeakLambda(this, [this]
    {
        if (UIManager && UIManager->GetEventSystem())
        {
            const FString Text = UIManager->GetEventSystem()->ResolveText(TEXT("ERR_UNINVITE_YOU"));
            OnChatMessage(0, 0, 0, FString(), Text == TEXT("ERR_UNINVITE_YOU") ? TEXT("You have been removed from the group.") : Text,
                FString(), 0);
        }
    });
	ConnectionManager->PacketHandler.OnPartyCommandResult.AddUObject(
		this, &AWowGameplayController::OnPartyCommandResult);

	// Bind taxi events
    ConnectionManager->PacketHandler.OnBreakTarget.AddWeakLambda(this, [this](uint64 Guid)
    {
        if (!ConnectionManager) return;
        if (uint64(ConnectionManager->GetTargetGuid()) == Guid) SetTarget(0);
        ConnectionManager->ForgetSelectionHistory(Guid);
    });
	ConnectionManager->PacketHandler.OnTaxiNodesShown.AddUObject(
		this, &AWowGameplayController::OnTaxiNodesShown);
	ConnectionManager->PacketHandler.OnTaxiActivateReply.AddUObject(
		this, &AWowGameplayController::OnTaxiActivateReply);

	// Listen for name query responses
	ConnectionManager->PacketHandler.OnPlayerNameReceived.AddUObject(
		this, &AWowGameplayController::OnPlayerNameReceived);
	ConnectionManager->PacketHandler.OnCreatureNameReceived.AddUObject(
		this, &AWowGameplayController::OnCreatureNameReceived);

	ConnectionManager->PacketHandler.OnExplorationExperience.AddWeakLambda(this, [this](uint32 AreaId, uint32 Experience)
	{
		auto* Events = UIManager ? UIManager->GetEventSystem() : nullptr;
		const auto* Area = FDbcStore::Get().AreaTable().GetById(AreaId);
		if (!Events || !Area) return;

		const auto* Player = ConnectionManager->PacketHandler.EntityManager.GetLocalPlayer();
		constexpr uint32 NoExperienceGainFlag = 0x02000000;
		Events->FireExplorationExperience(Area->Name, Experience, Player && !(Player->GetPlayerFlags() & NoExperienceGainFlag));
	});

	// Listen for action button updates to refresh action bar
	ConnectionManager->PacketHandler.OnOpcodeReceived.AddLambda([this](uint16 Opcode)
	{
		if (Opcode == WowOpcode::SMSG_ACTION_BUTTONS && ActionBarWidget.IsValid())
		{
			ActionBarWidget->RefreshActionButtons();
		}
	});

	// Listen for spell cooldowns to update action bar
	ConnectionManager->PacketHandler.OnSpellCooldown.AddLambda([this](uint32 SpellId, float Duration)
	{
		FireUIEvent(TEXT("SPELL_UPDATE_COOLDOWN")); FireUIEvent(TEXT("ACTIONBAR_UPDATE_COOLDOWN")); FireUIEvent(TEXT("BAG_UPDATE_COOLDOWN"));
		if (ActionBarWidget.IsValid())
		{
			ActionBarWidget->UpdateCooldown(SpellId, Duration);
		}
	});
    ConnectionManager->PacketHandler.OnItemCooldownChanged.AddWeakLambda(this, [this]()
    {
        FireUIEvent(TEXT("SPELL_UPDATE_COOLDOWN"));
        FireUIEvent(TEXT("ACTIONBAR_UPDATE_COOLDOWN"));
        FireUIEvent(TEXT("BAG_UPDATE_COOLDOWN"));
    });
    ConnectionManager->PacketHandler.OnItemUseNotReady.AddWeakLambda(this, [this]()
    {
        const auto* Events = UIManager ? UIManager->GetEventSystem() : nullptr;
        const FString Key(TEXT("SPELL_FAILED_ITEM_NOT_READY"));
        FireUIEvent(TEXT("UI_ERROR_MESSAGE"), {Events ? Events->ResolveText(Key) : Key});
    });
    ConnectionManager->PacketHandler.OnPetCooldownEvent.AddWeakLambda(this, [this]()
    {
        if (auto* Events = UIManager ? UIManager->GetEventSystem() : nullptr) Events->FirePetCooldownUpdate();
    });

	// Bind game UI events
    ConnectionManager->PacketHandler.OnLevelUp.AddWeakLambda(this,[this](uint32 Level)
    {
        if (!UIManager || !UIManager->GetEventSystem()) return;
        const auto& Gain=ConnectionManager->PacketHandler.LastLevelUp;
        UIManager->GetEventSystem()->FireEventNumbers(TEXT("PLAYER_LEVEL_UP"),{
            double(Level),double(Gain.Health),double(Gain.Power[0]),Level>=10 ? 1.0 : 0.0,
            double(Gain.Stats[0]),double(Gain.Stats[1]),double(Gain.Stats[2]),double(Gain.Stats[3]),double(Gain.Stats[4])});
    });
    ConnectionManager->PacketHandler.OnResurrectRequest.AddWeakLambda(this,[this](const FString& Name)
    {
        FireUIEvent(TEXT("RESURRECT_REQUEST"), {Name});
    });
    ConnectionManager->PacketHandler.OnAchievementEffect.AddWeakLambda(this,[this](uint64 Guid,uint32 Id)
    {
        const auto* Record = FDbcStore::Get().Achievements().Achievement(Id);
        AActor* Actor = SpellActor(Guid);
        if (!Record || (Record->Flags & 4) || !IsValid(Actor)) return;
        const auto* Effect = FDbcStore::Get().SpellVisualEffectNames().GetAll().FindByPredicate(
            [](const auto& Entry){ return Entry.Name.Equals(TEXT("HARDCODED Achievement Base"),ESearchCase::IgnoreCase); });
        if (Effect) SpawnSpellModel(Actor,Effect->ID,19,0);
    });
    ConnectionManager->PacketHandler.OnStableList.AddWeakLambda(this, [this](bool bOpening)
    {
        const auto& Packets = ConnectionManager->PacketHandler;
        TSet<uint32> MissingEntries;
        if (Packets.Stable.Active.IsSet()) MissingEntries.Add(Packets.Stable.Active->Entry);
        for (const auto& Pet : Packets.Stable.Stored) MissingEntries.Add(Pet.Entry);
        for (const uint32 Entry : MissingEntries)
            if (!Packets.CreatureQueryDetails.Contains(Entry)) ConnectionManager->SendCreatureQuery(Entry, 0);
        if (bOpening && GameUI) GameUI->HideQuestDialog();
        FireUIEvent(bOpening ? TEXT("PET_STABLE_SHOW") : TEXT("PET_STABLE_UPDATE"));
    });
    ConnectionManager->PacketHandler.OnStableClosed.AddWeakLambda(this, [this]()
    {
        if (ConnectionManager->GetCursorStablePet()) ConnectionManager->ClearCursorPayload();
        FireUIEvent(TEXT("PET_STABLE_CLOSED"));
    });
    ConnectionManager->PacketHandler.OnStableResult.AddWeakLambda(this, [this](uint8 Result)
    {
        const TCHAR* Key = nullptr;
        switch (Result)
        {
            case 1: Key = TEXT("ERR_NOT_ENOUGH_MONEY"); break;
            case 6: Key = TEXT("PETTAME_UNKNOWNERROR"); break;
            case 12: Key = TEXT("PETTAME_CANTCONTROLEXOTIC"); break;
            default: break;
        }
        if (Key)
        {
            const auto* Events = UIManager ? UIManager->GetEventSystem() : nullptr;
            FireUIEvent(TEXT("UI_ERROR_MESSAGE"), {Events ? Events->ResolveText(Key) : Key});
        }
        FireUIEvent(TEXT("PET_STABLE_UPDATE"));
    });
    ConnectionManager->PacketHandler.OnLocalPetName.AddWeakLambda(this, [this](uint64 Guid)
    {
        FireUIEvent(TEXT("UNIT_NAME_UPDATE"), {TEXT("pet")});
        if (TargetGuid == Guid) FireUIEvent(TEXT("UNIT_NAME_UPDATE"), {TEXT("target")});
    });
    ConnectionManager->PacketHandler.OnPetRenameRejected.AddWeakLambda(this, [this](uint32 Reason)
    {
        static constexpr const TCHAR* Keys[] = {
            nullptr, TEXT("ERR_NAME_INVALID"), TEXT("ERR_NAME_NO_NAME"), TEXT("ERR_NAME_TOO_SHORT"),
            TEXT("ERR_NAME_TOO_LONG"), nullptr, TEXT("ERR_NAME_MIXED_LANGUAGES"), TEXT("ERR_NAME_PROFANE"),
            TEXT("ERR_NAME_RESERVED"), nullptr, nullptr, TEXT("ERR_NAME_THREE_CONSECUTIVE"),
            TEXT("ERR_NAME_INVALID_SPACE"), TEXT("ERR_NAME_CONSECUTIVE_SPACES"),
            TEXT("ERR_NAME_RUSSIAN_CONSECUTIVE_SILENT_CHARACTERS"),
            TEXT("ERR_NAME_RUSSIAN_SILENT_CHARACTER_AT_BEGINNING_OR_END"),
            TEXT("ERR_NAME_DECLENSION_DOESNT_MATCH_BASE_NAME")
        };
        const TCHAR* Key = Reason < UE_ARRAY_COUNT(Keys) && Keys[Reason] ? Keys[Reason] : TEXT("ERR_NAME_INVALID");
        const auto* Events = UIManager ? UIManager->GetEventSystem() : nullptr;
        if (Events) FireUIEvent(TEXT("UI_ERROR_MESSAGE"), {Events->ResolveText(Key)});
    });
    ConnectionManager->PacketHandler.OnTalentWipeOffer.AddWeakLambda(this, [this](uint32 Copper)
    {
        if (UIManager && UIManager->GetEventSystem())
            UIManager->GetEventSystem()->FireEventNumbers(TEXT("CONFIRM_TALENT_WIPE"), {double(Copper)});
    });
    ConnectionManager->PacketHandler.OnTalentWipeRejected.AddWeakLambda(this, [this]()
    {
        const auto* Events = UIManager ? UIManager->GetEventSystem() : nullptr;
        if (Events) FireUIEvent(TEXT("UI_ERROR_MESSAGE"), {Events->ResolveText(TEXT("ERR_TALENT_WIPE_ERROR"))});
    });
    ConnectionManager->PacketHandler.OnSummonOffer.AddWeakLambda(this, [this]()
    {
        FireUIEvent(TEXT("CONFIRM_SUMMON"));
    });
    ConnectionManager->PacketHandler.OnSummonCancelled.AddWeakLambda(this, [this]()
    {
        FireUIEvent(TEXT("CANCEL_SUMMON"));
    });
    ConnectionManager->PacketHandler.OnTrainerShow.AddWeakLambda(this, [this](){ FireUIEvent(TEXT("TRAINER_SHOW")); });
    ConnectionManager->PacketHandler.OnTrainerUpdate.AddWeakLambda(this, [this](){ FireUIEvent(TEXT("TRAINER_UPDATE")); });
    ConnectionManager->PacketHandler.OnTrainerClosed.AddWeakLambda(this, [this](){ FireUIEvent(TEXT("TRAINER_CLOSED")); });
    ConnectionManager->PacketHandler.OnAuctionEvent.AddWeakLambda(this, [this](const TCHAR* Event){ FireUIEvent(Event); });
    ConnectionManager->PacketHandler.OnAuctionListChanged.AddWeakLambda(this, [this](EWowAuctionList List)
    {
        auto& Auction = ConnectionManager->PacketHandler.Auction;
        for (const auto& Row : Auction.List(List).Rows)
        {
            if (Auction.RequestedItems.Contains(Row.Item.ItemEntry)) continue;
            Auction.RequestedItems.Add(Row.Item.ItemEntry);
            ConnectionManager->RequestItemTemplate(Row.Item.ItemEntry);
        }
        static const TCHAR* Events[] = {TEXT("AUCTION_ITEM_LIST_UPDATE"), TEXT("AUCTION_BIDDER_LIST_UPDATE"), TEXT("AUCTION_OWNED_LIST_UPDATE")};
        FireUIEvent(Events[uint8(List)]);
    });
    ConnectionManager->PacketHandler.OnAuctionResult.AddWeakLambda(this, [this](EWowAuctionAction Action, uint32 Error)
    {
        const TCHAR* Key = TEXT("ERR_AUCTION_DATABASE_ERROR");
        switch (Error)
        {
        case 0:
            Key = Action == EWowAuctionAction::Sell ? TEXT("ERR_AUCTION_STARTED") :
                (Action == EWowAuctionAction::Bid ? TEXT("ERR_AUCTION_BID_PLACED") : TEXT("ERR_AUCTION_REMOVED"));
            break;
        case 3: Key = TEXT("ERR_NOT_ENOUGH_MONEY"); break;
        case 4: Key = TEXT("ERR_AUCTION_ITEM_NOT_FOUND"); break;
        case 5: Key = TEXT("ERR_AUCTION_HIGHER_BID"); break;
        case 7: Key = TEXT("ERR_AUCTION_BID_INCREMENT"); break;
        case 10: Key = TEXT("ERR_AUCTION_BID_OWN"); break;
        case 13: Key = TEXT("ERR_RESTRICTED_ACCOUNT"); break;
        default: break;
        }
        const auto* Events = UIManager ? UIManager->GetEventSystem() : nullptr;
        FireUIEvent(Error ? TEXT("UI_ERROR_MESSAGE") : TEXT("UI_INFO_MESSAGE"), {Events ? Events->ResolveText(Key) : Key});
    });
    ConnectionManager->PacketHandler.OnAuctionMultisell.AddWeakLambda(this, [this](uint32 Completed, uint32 Total)
    {
        auto* Events = UIManager ? UIManager->GetEventSystem() : nullptr;
        if (!Events) return;
        if (Completed) Events->FireEventNumbers(TEXT("AUCTION_MULTISELL_UPDATE"), {double(Completed), double(Total)});
        else Events->FireEventNumbers(TEXT("AUCTION_MULTISELL_START"), {double(Total)});
    });
    ConnectionManager->PacketHandler.OnTrainerFailure.AddWeakLambda(this, [](uint32 Reason)
    {
        UE_LOG(LogWowGameplay, Log, TEXT("Trainer purchase failed: reason=%u"), Reason);
    });
	ConnectionManager->PacketHandler.OnGossipMenu.AddLambda([this](const FWowGossipMenu& Menu)
	{
        QueueDialogEmotes(Menu.Guid,Menu.Emotes);
		if (GameUI) GameUI->ShowGossip(Menu);
	});
    ConnectionManager->PacketHandler.OnGossipClosed.AddLambda([this]()
    {
        if (GameUI) GameUI->HideQuestDialog();
        FireUIEvent(TEXT("GOSSIP_CLOSED"));
    });
    ConnectionManager->PacketHandler.OnPlayedTime.AddWeakLambda(this, [this](uint32 Total, uint32 Level)
    {
        if (auto* Events = UIManager ? UIManager->GetEventSystem() : nullptr)
            Events->FireEventNumbers(TEXT("TIME_PLAYED_MSG"), {double(Total), double(Level)});
    });
    ConnectionManager->PacketHandler.OnGossipGreetingUpdated.AddLambda([this](const FWowGossipMenu& Menu)
    {
        QueueDialogEmotes(Menu.Guid,Menu.Emotes);
        if (GameUI) GameUI->UpdateGossipGreeting(Menu.Greeting);
    });
	ConnectionManager->PacketHandler.OnQuestLogChanged.AddLambda([this]()
	{
		if(ConnectionManager) for(const auto& Quest:ConnectionManager->PacketHandler.QuestLog) ConnectionManager->RequestQuestTemplate(Quest.QuestId);
        RefreshQuestObjectSelection();
		FireUIEvent(TEXT("QUEST_LOG_UPDATE")); UpdateQuestTracker();
	});
	ConnectionManager->PacketHandler.OnLootOpened.AddLambda(
		[this](uint64 LootGuid, uint8 LootType, uint32 Gold, const TArray<FWowLootItem>& Items)
		{
			if(UIManager && UIManager->IsUILoaded()) return;
			if (GameUI)
			{
				GameUI->ShowLootWindow(LootGuid, LootType, Gold, Items);
			}
		});

	ConnectionManager->PacketHandler.OnLootClosed.AddLambda(
		[this]()
		{
			if(UIManager && UIManager->IsUILoaded()) return;
			if (GameUI)
			{
				GameUI->HideLootWindow();
			}
		});

    ConnectionManager->PacketHandler.OnLootSourceReleased.AddWeakLambda(this, [this](uint64 Guid)
    {
        if (!ConnectionManager || uint64(ConnectionManager->GetTargetGuid()) != Guid) return;
        const auto* Unit = ConnectionManager->PacketHandler.EntityManager.Find(Guid);
        if (Unit && Unit->IsUnit() && Unit->GetHealth() <= 0)
            SetTarget(0);
    });

	ConnectionManager->PacketHandler.OnVendorOpened.AddLambda(
		[this](uint64 VendorGuid, const TArray<FWowVendorItem>& Items)
		{
            if(UIManager && UIManager->IsUILoaded())
            {
                if(ConnectionManager->PacketHandler.CurrentBankerGuid) { ConnectionManager->CloseBank(); FireUIEvent(TEXT("BANKFRAME_CLOSED")); }
                for(const auto& Item:Items) ConnectionManager->RequestItemTemplate(Item.ItemId);
                FireUIEvent(TEXT("MERCHANT_SHOW")); return;
            }
			if (GameUI)
			{
				GameUI->ShowVendorWindow(VendorGuid, Items);
			}
		});

    ConnectionManager->PacketHandler.OnVendorUpdated.AddLambda([this]{ FireUIEvent(TEXT("MERCHANT_UPDATE")); });
    ConnectionManager->PacketHandler.OnRefundResult.AddLambda([this](uint32 Error)
    {
        if(Error) { const auto* Events=UIManager?UIManager->GetEventSystem():nullptr; FireUIEvent(TEXT("UI_ERROR_MESSAGE"),{Events?Events->ResolveText(TEXT("UNABLE_TO_REFUND_ITEM")):TEXT("Unable to refund item")}); }
    });
    ConnectionManager->PacketHandler.OnVendorError.AddLambda([this](uint8 Error,bool Sale)
    {
        // BuyResult and SellResult have different, sparse wire values in 12340.
        static const TCHAR* Buy[]={TEXT("ERR_ITEM_NOT_FOUND"),TEXT("ERR_VENDOR_SOLD_OUT"),TEXT("ERR_NOT_ENOUGH_MONEY"),TEXT("ERR_ITEM_NOT_FOUND"),TEXT("ERR_VENDOR_HATES_YOU"),TEXT("ERR_VENDOR_TOO_FAR"),TEXT("ERR_ITEM_NOT_FOUND"),TEXT("ERR_VENDOR_SOLD_OUT"),TEXT("ERR_ITEM_MAX_COUNT"),TEXT("ERR_ITEM_NOT_FOUND"),TEXT("ERR_ITEM_NOT_FOUND"),TEXT("ERR_CANT_EQUIP_RANK"),TEXT("ERR_CANT_EQUIP_REPUTATION")};
        static const TCHAR* Sell[]={TEXT(""),TEXT("ERR_ITEM_NOT_FOUND"),TEXT("ERR_VENDOR_NOT_INTERESTED"),TEXT("ERR_VENDOR_HATES_YOU"),TEXT("ERR_NOT_OWNER"),TEXT("ERR_ITEM_NOT_FOUND"),TEXT("ERR_DESTROY_NONEMPTY_BAG"),TEXT("ERR_VENDOR_DOESNT_BUY"),TEXT("ERR_MUST_REPAIR_DURABILITY"),TEXT("ERR_INTERNAL_BAG_ERROR")};
        const TCHAR* Key=Sale?(Error<UE_ARRAY_COUNT(Sell)?Sell[Error]:TEXT("ERR_VENDOR_NOT_INTERESTED")):(Error<UE_ARRAY_COUNT(Buy)?Buy[Error]:TEXT("ERR_ITEM_NOT_FOUND"));
        const FString Message=UIManager && UIManager->GetEventSystem()?UIManager->GetEventSystem()->ResolveText(Key):Key;
        FireUIEvent(TEXT("UI_ERROR_MESSAGE"),{Message});
    });

    ConnectionManager->PacketHandler.OnTradeUpdated.AddLambda([this,LastPartner=uint64(0)](const FWowTradeState& Trade) mutable
    {
        if(Trade.TraderGuid) LastPartner=Trade.TraderGuid;
        if (Trade.Status == WowTradeStatus::BEGIN_TRADE)
        {
            const auto Reply = ConnectionManager->RespondToTradeProposal(UIManager && UIManager->ShouldBlockIncomingTrades());
            if (Reply == EWowTradeProposalReply::Begin)
                ConnectionManager->SendNameQuery(int64(Trade.TraderGuid));
            else if (Reply == EWowTradeProposalReply::BusyBlocked)
            {
                const auto* Events = UIManager ? UIManager->GetEventSystem() : nullptr;
                FString Message = Events ? Events->ResolveText(TEXT("ERR_TRADE_BLOCKED_S")) : FString();
                if (Message.IsEmpty() || Message == TEXT("ERR_TRADE_BLOCKED_S"))
                    Message = TEXT("You have blocked trade requests from %s.");
                Message.ReplaceInline(TEXT("%s"), *GetPlayerDisplayName(Trade.TraderGuid));
                FireUIEvent(TEXT("UI_ERROR_MESSAGE"), {Message});
            }
            return;
        }
        auto* Events=UIManager?UIManager->GetEventSystem():nullptr;
        auto* Frames=UIManager?UIManager->GetFrameManager():nullptr;
        // AzerothCore echoes BUSY to both participants. Only the initiator
        // sees a failure message when the recipient is unavailable.
        if (Trade.Status == WowTradeStatus::BUSY && Trade.ProposalReply == EWowTradeProposalReply::BusyUnavailable)
            return;
        if (Trade.Status == WowTradeStatus::IGNORE_YOU)
        {
            // This terminal result carries the original request's partner in the event.
            if (Events && Trade.TraderGuid)
            {
                auto& Packets = ConnectionManager->PacketHandler;
                FString Name = Packets.PlayerNameCache.FindRef(Trade.TraderGuid);
                if (Name.IsEmpty() && Packets.EntityManager.FindPlayer(Trade.TraderGuid))
                    Name = Events->ResolveText(TEXT("UNKNOWNOBJECT"));
                if (!Name.IsEmpty() && Name != TEXT("UNKNOWNOBJECT"))
                {
                    FString Message = Events->ResolveText(TEXT("ERR_IGNORING_YOU_S"));
                    if (Message.ReplaceInline(TEXT("%1$s"), *Name) || Message.ReplaceInline(TEXT("%s"), *Name))
                        Events->FireChatMessage(0, 0, 0, {}, Message, {});
                }
            }
            // A rejected request has no FrameXML trade window or bags to refresh.
            if (UIManager && UIManager->IsUILoaded() && Frames &&
                !Frames->IsFrameDrawn(Frames->FindFrame(TEXT("TradeFrame")))) return;
        }
        if(UIManager && UIManager->IsUILoaded() && Events && Frames)
        {
            if(Trade.bTradeOpen)
            {
                if(!Frames->IsFrameDrawn(Frames->FindFrame(TEXT("TradeFrame"))))
                {
                    if(ConnectionManager->PacketHandler.Merchant.Open) { ConnectionManager->CloseMerchant(); FireUIEvent(TEXT("MERCHANT_CLOSED")); }
                    if(ConnectionManager->PacketHandler.CurrentBankerGuid) { ConnectionManager->CloseBank(); FireUIEvent(TEXT("BANKFRAME_CLOSED")); }
                    if(ConnectionManager->PacketHandler.CurrentMailboxGuid) { ConnectionManager->CloseMail(); FireUIEvent(TEXT("MAIL_CLOSED")); }
                    FireUIEvent(TEXT("TRADE_SHOW"));
                }
                for(const auto& Item:Trade.PlayerItems) if(Item.ItemId) ConnectionManager->RequestItemTemplate(Item.ItemId);
                for(const auto& Item:Trade.TargetItems) if(Item.ItemId) ConnectionManager->RequestItemTemplate(Item.ItemId);
                for(int32 I=1;I<=7;++I)
                {
                    Events->FireEventNumbers(TEXT("TRADE_PLAYER_ITEM_CHANGED"),{double(I)});
                    Events->FireEventNumbers(TEXT("TRADE_TARGET_ITEM_CHANGED"),{double(I)});
                }
                FireUIEvent(TEXT("PLAYER_TRADE_MONEY")); FireUIEvent(TEXT("TRADE_MONEY_CHANGED"));
                Events->FireEventNumbers(TEXT("TRADE_ACCEPT_UPDATE"),{Trade.bLocalAccepted?1.:0.,Trade.bTargetAccepted?1.:0.});
                const auto* ServiceItem=ConnectionManager->GetLocalTradeItem(6);
                const bool Bound=ServiceItem && (ServiceItem->GetField(ItemField::FLAGS)&1) && !(ServiceItem->GetField(ItemField::FLAGS)&0x100);
                if(Bound!=Trade.BindWarningShown)
                {
                    ConnectionManager->PacketHandler.CurrentTrade.BindWarningShown=Bound;
                    Events->FireEventBoolean(TEXT("TRADE_POTENTIAL_BIND_ENCHANT"),Bound);
                }
            }
            else FireUIEvent(TEXT("TRADE_CLOSED"));
            for(int32 Bag=0;Bag<=4;++Bag) Events->FireEventNumbers(TEXT("BAG_UPDATE"),{double(Bag)});
        }
        else if(GameUI)
        {
            if(Trade.bTradeOpen) GameUI->ShowTradeWindow(Trade); else GameUI->HideTradeWindow();
        }
        const TCHAR* Key=nullptr;
        switch(Trade.Status)
        {
        case WowTradeStatus::BUSY:
            if (Trade.ProposalReply != EWowTradeProposalReply::BusyBlocked) Key=TEXT("ERR_PLAYER_BUSY_S");
            break;
        case 3: case 13: Key=TEXT("ERR_TRADE_CANCELLED"); break;
        case 5: Key=TEXT("ERR_ALREADY_TRADING"); break;
        case 6: Key=TEXT("ERR_GENERIC_NO_TARGET"); break;
        case 8: Key=TEXT("ERR_TRADE_COMPLETE"); break;
        case 10: Key=TEXT("ERR_TRADE_TOO_FAR"); break;
        case 11: Key=TEXT("ERR_PLAYER_WRONG_FACTION"); break;
        case 12: Key=Trade.Result==4?TEXT("ERR_BAG_FULL"):Trade.Result==50?TEXT("ERR_INV_FULL"):Trade.Result==29?TEXT("ERR_NOT_ENOUGH_MONEY"):TEXT("ERR_TRADE_CANCELLED"); break;
        case 15: Key=TEXT("ERR_GENERIC_STUNNED"); break;
        case 16: Key=TEXT("ERR_TARGET_STUNNED"); break;
        case 17: Key=TEXT("ERR_PLAYER_DEAD"); break;
        case 18: Key=TEXT("ERR_TRADE_TARGET_DEAD"); break;
        case 19: Key=TEXT("ERR_LOGGING_OUT"); break;
        case 20: Key=TEXT("ERR_TARGET_LOGGING_OUT"); break;
        case 21: Key=TEXT("ERR_RESTRICTED_ACCOUNT"); break;
        case 22: Key=TEXT("ERR_TRADE_WRONG_REALM"); break;
        case 23: Key=TEXT("ERR_TRADE_NOT_ON_TAPLIST"); break;
        }
        if(Key)
        {
            FString Message=Events?Events->ResolveText(Key):Key;
            Message.ReplaceInline(TEXT("%s"),*GetPlayerDisplayName(LastPartner?LastPartner:uint64(ConnectionManager->GetTargetGuid())));
            FireUIEvent(Trade.Status==8?TEXT("UI_INFO_MESSAGE"):TEXT("UI_ERROR_MESSAGE"),{Message});
        }
    });
    ConnectionManager->PacketHandler.OnInstanceError.AddWeakLambda(this, [this](uint32 MapId, const FString& Key)
    {
        const auto* Events = UIManager ? UIManager->GetEventSystem() : nullptr;
        FString Message = Events ? Events->ResolveText(Key) : FString();
        if (Message.IsEmpty() || Message == Key)
            Message = TEXT("You cannot enter this instance right now.");
        if (Message.Contains(TEXT("%s")))
        {
            const auto* Map = FDbcStore::Get().Maps().GetById(MapId);
            Message.ReplaceInline(TEXT("%s"), Map ? *Map->Name : TEXT("this instance"));
        }
        FireUIEvent(TEXT("UI_ERROR_MESSAGE"), {Message});
    });
    ConnectionManager->PacketHandler.OnAreaMessage.AddWeakLambda(this, [this](const FString& Message)
    {
        FireUIEvent(TEXT("UI_INFO_MESSAGE"), {Message});
    });
    ConnectionManager->PacketHandler.OnFishingNotice.AddWeakLambda(this, [this](bool bEscaped)
    {
        const TCHAR* Key = bEscaped ? TEXT("ERR_FISH_ESCAPED") : TEXT("ERR_FISH_NOT_HOOKED");
        const auto* Events = UIManager ? UIManager->GetEventSystem() : nullptr;
        FireUIEvent(TEXT("UI_INFO_MESSAGE"), {Events ? Events->ResolveText(Key) : FString(Key)});
    });
    ConnectionManager->PacketHandler.OnInstanceBoot.AddWeakLambda(this, [this](bool bActive)
    {
        FireUIEvent(bActive ? TEXT("INSTANCE_BOOT_START") : TEXT("INSTANCE_BOOT_STOP"));
    });
    ConnectionManager->PacketHandler.OnTradeClientError.AddLambda([this](const FString& Key)
    {
        const auto* Events=UIManager?UIManager->GetEventSystem():nullptr;
        FireUIEvent(TEXT("UI_ERROR_MESSAGE"),{Events?Events->ResolveText(Key):Key});
    });

	ConnectionManager->PacketHandler.OnMailboxShown.AddLambda(
		[this](uint64 MailboxGuid)
		{
			ShowMailbox(static_cast<int64>(MailboxGuid));
		});
    ConnectionManager->PacketHandler.OnMailListReceived.AddLambda([this](const TArray<FWowMailMessage>& Inbox)
    {
        for(const auto& Message:Inbox) for(const auto& Item:Message.Attachments) ConnectionManager->RequestItemTemplate(Item.ItemEntry);
        FireUIEvent(TEXT("MAIL_INBOX_UPDATE"));
    });
    ConnectionManager->PacketHandler.OnMailSendInfoChanged.AddLambda([this]()
    {
        FireUIEvent(TEXT("MAIL_SEND_INFO_UPDATE"));
        if(UIManager && UIManager->GetEventSystem()) for(int32 Bag=0;Bag<=4;++Bag) UIManager->GetEventSystem()->FireEventNumbers(TEXT("BAG_UPDATE"),{double(Bag)});
    });
    ConnectionManager->PacketHandler.OnPendingMailChanged.AddLambda([this](){FireUIEvent(TEXT("UPDATE_PENDING_MAIL"));});
    ConnectionManager->PacketHandler.OnMailUnlockItems.AddLambda([this](){FireUIEvent(TEXT("MAIL_UNLOCK_SEND_ITEMS"));});
    ConnectionManager->PacketHandler.OnMailClientError.AddLambda([this](const FString& Key)
    {
        const auto* Events=UIManager?UIManager->GetEventSystem():nullptr;
        FireUIEvent(TEXT("UI_ERROR_MESSAGE"),{Events?Events->ResolveText(Key):Key});
    });
    ConnectionManager->PacketHandler.OnMailResult.AddLambda([this](const FWowMailResult& Result)
    {
        const auto* Events=UIManager?UIManager->GetEventSystem():nullptr;
        if(Result.Error)
        {
            const TCHAR* Key=TEXT("ERR_MAIL_DATABASE_ERROR");
            switch(Result.Error)
            {
            case 1: Key=Result.EquipError==4?TEXT("ERR_BAG_FULL"):Result.EquipError==50?TEXT("ERR_INV_FULL"):Result.EquipError==31?TEXT("ERR_CAN_ONLY_DO_WITH_EMPTY_BAGS"):Result.EquipError==72?TEXT("ERR_MAIL_BOUND_ITEM"):Result.EquipError==82?TEXT("ERR_NOT_SAME_ACCOUNT"):TEXT("ERR_MAIL_INVALID_ATTACHMENT"); break;
            case 2: Key=TEXT("ERR_MAIL_TO_SELF"); break;
            case 3: Key=TEXT("ERR_NOT_ENOUGH_MONEY"); break;
            case 4: Key=TEXT("ERR_MAIL_TARGET_NOT_FOUND"); break;
            case 5: Key=TEXT("ERR_PLAYER_WRONG_FACTION"); break;
            case 14: Key=TEXT("ERR_RESTRICTED_ACCOUNT"); break;
            case 15: Key=TEXT("ERR_MAIL_REACHED_CAP"); break;
            case 16: Key=TEXT("ERR_MAIL_WRAPPED_COD"); break;
            case 17: Key=TEXT("ERR_USER_SQUELCHED"); break;
            case 18: Key=TEXT("ERR_MAIL_TOO_MANY_ATTACHMENTS"); break;
            case 19: Key=TEXT("ERR_MAIL_INVALID_ATTACHMENT"); break;
            case 21: Key=TEXT("ERR_MAIL_ATTACHMENT_EXPIRED"); break;
            }
            FireUIEvent(TEXT("MAIL_FAILED")); FireUIEvent(TEXT("UI_ERROR_MESSAGE"),{Events?Events->ResolveText(Key):Key});
        }
        else
        {
            if((Result.Action==3 || Result.Action==4) && Events) UIManager->GetEventSystem()->FireEventNumbers(TEXT("CLOSE_INBOX_ITEM"),{double(Result.Index)});
            FireUIEvent(Result.Action==0?TEXT("MAIL_SEND_SUCCESS"):TEXT("MAIL_SUCCESS"));
            if(Result.Action==0) FireUIEvent(TEXT("UI_INFO_MESSAGE"),{Events?Events->ResolveText(TEXT("ERR_MAIL_SENT")):TEXT("Mail sent.")});
        }
    });

	ConnectionManager->PacketHandler.OnBankOpened.AddLambda(
		[this](uint64 BankerGuid)
		{

            if(UIManager && UIManager->IsUILoaded())
            {
                if(ConnectionManager->PacketHandler.Merchant.Open) { ConnectionManager->CloseMerchant(); FireUIEvent(TEXT("MERCHANT_CLOSED")); }
                FireUIEvent(TEXT("BANKFRAME_OPENED")); return;
            }
			if (UIManager)
			{
				UIManager->ShowBankWindow();
			}

			UE_LOG(LogWowGameplay, Log, TEXT("Opened bank window for banker %llu"), BankerGuid);
		});
    ConnectionManager->PacketHandler.OnBankSlotResult.AddLambda([this](uint32 Result)
    {
        if(Result==3) { FireUIEvent(TEXT("PLAYERBANKBAGSLOTS_CHANGED")); return; }
        const TCHAR* Key=Result==0?TEXT("ERR_BANKSLOT_FAILED_TOO_MANY"):Result==1?TEXT("ERR_BANKSLOT_INSUFFICIENT_FUNDS"):TEXT("ERR_BANKSLOT_NOTBANKER");
        const auto* Events=UIManager?UIManager->GetEventSystem():nullptr;
        FireUIEvent(TEXT("UI_ERROR_MESSAGE"),{Events?Events->ResolveText(Key):Key});
    });

    ConnectionManager->PacketHandler.OnReopenQuestObject.BindUObject(this, &AWowGameplayController::InteractWithGameObject);
	ConnectionManager->PacketHandler.OnQuestDialog.AddLambda(
		[this](const FWowQuestDetails& QuestDetails)
		{
            QueueDialogEmotes(QuestDetails.QuestGiverGuid,QuestDetails.Emotes);
			if (GameUI)
			{
				GameUI->ShowQuestDialog(QuestDetails);
			}
		});
    ConnectionManager->PacketHandler.OnQuestShareResult.AddWeakLambda(this, [this](uint8 Result, const FString& PlayerName)
    {
        static const TCHAR* const Messages[] = {
            TEXT("ERR_QUEST_PUSH_SUCCESS_S"), TEXT("ERR_QUEST_PUSH_INVALID_S"),
            TEXT("ERR_QUEST_PUSH_ACCEPTED_S"), TEXT("ERR_QUEST_PUSH_DECLINED_S"),
            TEXT("ERR_QUEST_PUSH_BUSY_S"), TEXT("ERR_QUEST_PUSH_LOG_FULL_S"),
            TEXT("ERR_QUEST_PUSH_ONQUEST_S"), TEXT("ERR_QUEST_PUSH_ALREADY_DONE_S"),
            TEXT("ERR_QUEST_PUSH_NOT_DAILY_S"), TEXT("ERR_QUEST_PUSH_TIMER_EXPIRED_S"),
            TEXT("ERR_QUEST_PUSH_NOT_IN_PARTY_S"), TEXT("ERR_QUEST_PUSH_DIFFERENT_SERVER_DAILY_S")
        };
        if (Result >= UE_ARRAY_COUNT(Messages)) return;
        if (auto* Events = UIManager ? UIManager->GetEventSystem() : nullptr)
        {
            const FString Message = Events->ResolveText(Messages[Result]).Replace(TEXT("%s"), *PlayerName);
            Events->FireChatMessage(0, 0, 0, FString(), Message, FString());
        }
    });

	ConnectionManager->PacketHandler.OnQuestRewarded.AddUObject(this, &AWowGameplayController::OnQuestRewarded);
    ConnectionManager->PacketHandler.OnQuestQueryComplete.AddWeakLambda(this, [this]()
    {
        FireUIEvent(TEXT("QUEST_QUERY_COMPLETE"));
    });
    ConnectionManager->PacketHandler.OnItemTextBegin.AddWeakLambda(this, [this]() { FireUIEvent(TEXT("ITEM_TEXT_BEGIN")); });
    ConnectionManager->PacketHandler.OnItemTextReady.AddWeakLambda(this, [this]() { FireUIEvent(TEXT("ITEM_TEXT_READY")); });
    ConnectionManager->PacketHandler.OnItemTextClosed.AddWeakLambda(this, [this]() { FireUIEvent(TEXT("ITEM_TEXT_CLOSED")); });
    ConnectionManager->PacketHandler.OnGameObjectTemplate.AddWeakLambda(this, [this](uint32 Entry)
    {
        if (!ConnectionManager) return;
        const auto& Packets = ConnectionManager->PacketHandler;
        const auto* Template = Packets.GameObjectTemplates.Find(Entry);
        if (!Template) return;
        for (const auto& Pair : Packets.EntityManager.GetAll())
            if (Pair.Value->IsGameObject() && Pair.Value->Entry == Entry)
                SyncGameObjectVisual(static_cast<const FWowGameObjectEntity&>(*Pair.Value));
    });
    ConnectionManager->PacketHandler.OnTotemUpdated.AddWeakLambda(this, [this](uint8 Slot)
    {
        if (UIManager && UIManager->GetEventSystem())
            UIManager->GetEventSystem()->FireEventNumbers(TEXT("PLAYER_TOTEM_UPDATE"), {double(Slot)});
    });
    ConnectionManager->PacketHandler.OnQuestLogFull.AddWeakLambda(this, [this]()
    {
        if (const auto* Events = UIManager ? UIManager->GetEventSystem() : nullptr)
            FireUIEvent(TEXT("UI_ERROR_MESSAGE"), {Events->ResolveText(TEXT("ERR_QUEST_LOG_FULL"))});
    });
    ConnectionManager->PacketHandler.OnQuestInvalid.AddUObject(this, &AWowGameplayController::OnQuestInvalid);
    ConnectionManager->PacketHandler.OnQuestFailed.AddUObject(this, &AWowGameplayController::OnQuestFailed);
    ConnectionManager->PacketHandler.OnQuestTimerFailed.AddWeakLambda(this, [this](uint32 QuestId)
    {
        ShowQuestFailure(QuestId, TEXT("ERR_QUEST_FAILED_S"));
    });
	ConnectionManager->PacketHandler.OnQuestRewardDialog.AddLambda(
		[this](const FWowQuestDetails& QuestDetails)
		{
            QueueDialogEmotes(QuestDetails.QuestGiverGuid,QuestDetails.Emotes);
			if (GameUI)
			{
				GameUI->ShowQuestRewardDialog(QuestDetails);
			}
		});

	// Setup GameUI connection manager
	if (GameUI)
	{
		GameUI->SetConnectionManager(ConnectionManager);
	}

	// Cache UIManager for tick dispatch
	if (UGameInstance* GI = GetGameInstance())
	{
		UIManager = GI->GetSubsystem<UWowUIManager>();
	}

	// Initialize managers once connection is established
	InitializeManagers();
}

void AWowGameplayController::OnRealmClockChanged()
{
	if (!ConnectionManager) return;
	auto* Sky = Cast<AWowSkyManager>(UGameplayStatics::GetActorOfClass(this, AWowSkyManager::StaticClass()));
	if (!Sky) return;
	// Read both public fields on the lighting tick. A sobering update or an
	// aura change can arrive without a change to the realm clock.
	Sky->QueryInebriation.BindWeakLambda(this, [this]() -> uint8
	{
		const auto* Player = ConnectionManager ? ConnectionManager->PacketHandler.EntityManager.GetLocalPlayer() : nullptr;
		return Player ? Player->GetInebriation() : 0;
	});
	Sky->QueryScreenEffect.BindWeakLambda(this, [this]() -> FWowScreenEffectApplication
	{
		if (!ConnectionManager) return {};
		const auto& Handler = ConnectionManager->PacketHandler;
		const auto* Player = Handler.EntityManager.GetLocalPlayer();
		const auto& Dbc = FDbcStore::Get();
		// BattlefieldInfo is populated by the active queue, not by porting to an arena map.
		const FMapDbcEntry* Map = nullptr;
		double ActiveAt = -1.;
		for (const auto& Queue : Handler.Pvp.Queues)
		{
			if (Queue.Status != 3 || Queue.At < ActiveAt) continue;
			ActiveAt = Queue.At;
			Map = Dbc.Maps().GetById(Queue.Map);
		}
        double AuraUpdatedAt = 0.;
		const auto* Effect = IdleWowScreenEffect::Select(Player, Map ? Map->MapType : 0,
			Dbc.IsDeferredLoaded() ? &Dbc.Spells() : nullptr, Dbc.ScreenEffects(), &AuraUpdatedAt);
		return Effect ? FWowScreenEffectApplication{Effect->ID, AuraUpdatedAt} : FWowScreenEffectApplication{};
	});
	const auto& Clock = ConnectionManager->PacketHandler.RealmClock;
	if (Clock.IsSet())
	{
		const double Now = FPlatformTime::Seconds();
		Sky->ApplyRealmTime(Clock->MinutesAt(Now), Clock->MinutesPerSecond, Clock->DayAt(Now));
	}
	else Sky->ResetRealmTime();
}

void AWowGameplayController::OnLoginVerifyWorld(uint32 MapId, float X, float Y, float Z, float Orientation)
{
    TargetCycle = {};
#if !UE_BUILD_SHIPPING
    MarkGameplayProbeWorldVerify();
#endif
	ActiveAreaTriggerId = 0;
	FVector SpawnPos = FWowCoordinate::WowToUE(X, Y, Z);

	UE_LOG(LogWowGameplay, Log, TEXT("LoginVerifyWorld: map=%d wow=(%.1f,%.1f,%.1f) orient=%.2f ue=(%.0f,%.0f,%.0f)"),
		MapId, X, Y, Z, Orientation, SpawnPos.X, SpawnPos.Y, SpawnPos.Z);

	if (bDeferSpawnTeleport)
	{
		// Store for later — LoginController will call ApplyDeferredSpawn() after terrain loads
		DeferredSpawnPos = SpawnPos;
		DeferredSpawnOrientation = Orientation;
		bHasDeferredSpawn = true;
		UE_LOG(LogWowGameplay, Log, TEXT("Spawn deferred — waiting for terrain to load"));
		return;
	}

	// Immediate teleport (legacy path)
	ApplyDeferredSpawn_Internal(SpawnPos, Orientation);

	// Fire UI events for entering the world
	FireUIEvent(TEXT("PLAYER_ENTERING_WORLD"));
	FireUIEvent(TEXT("PLAYER_TARGET_CHANGED"));
	RefreshPetPower(0, true);

	// Re-fire action bar events — action data may have arrived before UI was ready
	if (ConnectionManager)
	{
		const TArray<uint32>& AB = ConnectionManager->PacketHandler.ActionButtons;
		for (int32 i = 0; i < FMath::Min(AB.Num(), 120); ++i)
		{
			if (AB[i] != 0)
			{
				FireUIEvent(TEXT("ACTIONBAR_SLOT_CHANGED"), {FString::Printf(TEXT("%d"), i + 1)});
			}
		}
		FireUIEvent(TEXT("ACTIONBAR_UPDATE_STATE"));
	}

	// Re-fire unit frame events — entity health/mana data arrives after UI loads
	FireUIEvent(TEXT("UNIT_HEALTH"), {TEXT("player")});
	FireUIEvent(TEXT("UNIT_MAXHEALTH"), {TEXT("player")});
	FireUIEvent(TEXT("UNIT_MANA"), {TEXT("player")});
	FireUIEvent(TEXT("UNIT_MAXMANA"), {TEXT("player")});
	FireUIEvent(TEXT("UNIT_POWER"), {TEXT("player")});
	FireUIEvent(TEXT("PLAYER_FLAGS_CHANGED"));
	FireUIEvent(TEXT("UPDATE_SHAPESHIFT_FORM"));
	FireUIEvent(TEXT("UPDATE_BONUS_ACTIONBAR"));

	// Schedule delayed health/mana events to ensure bars get updated with real data
	// after the UI has had time to initialize and StatusBar widgets are created
	if (!bDelayedHealthUpdateFired)
	{
		GetWorldTimerManager().SetTimer(DelayedHealthUpdateTimer, [this]()
		{
			UE_LOG(LogWowGameplay, Log, TEXT("Firing delayed health/mana events for status bar updates"));
			FireUIEvent(TEXT("UNIT_HEALTH"), {TEXT("player")});
			FireUIEvent(TEXT("UNIT_MAXHEALTH"), {TEXT("player")});
			FireUIEvent(TEXT("UNIT_MANA"), {TEXT("player")});
			FireUIEvent(TEXT("UNIT_MAXMANA"), {TEXT("player")});
			FireUIEvent(TEXT("UNIT_POWER"), {TEXT("player")});
			FireUIEvent(TEXT("UPDATE_BONUS_ACTIONBAR"));
			if (TargetGuid != 0)
			{
				FireUIEvent(TEXT("UNIT_HEALTH"), {TEXT("target")});
				FireUIEvent(TEXT("UNIT_MAXHEALTH"), {TEXT("target")});
				FireUIEvent(TEXT("UNIT_MANA"), {TEXT("target")});
				FireUIEvent(TEXT("UNIT_MAXMANA"), {TEXT("target")});
				FireUIEvent(TEXT("UNIT_POWER"), {TEXT("target")});
			}
			bDelayedHealthUpdateFired = true;
		}, 3.0f, false); // Fire once after 3 seconds
	}
}

void AWowGameplayController::ApplyDeferredSpawn()
{
	if (!bHasDeferredSpawn) return;
	bHasDeferredSpawn = false;
	ApplyDeferredSpawn_Internal(DeferredSpawnPos, DeferredSpawnOrientation);

	// Fire UI events for entering the world
	FireUIEvent(TEXT("PLAYER_ENTERING_WORLD"));
	FireUIEvent(TEXT("PLAYER_TARGET_CHANGED"));
	RefreshPetPower(0, true);

	// Re-fire action bar events — action data may have arrived before UI was ready
	if (ConnectionManager)
	{
		const TArray<uint32>& AB = ConnectionManager->PacketHandler.ActionButtons;
		for (int32 i = 0; i < FMath::Min(AB.Num(), 120); ++i)
		{
			if (AB[i] != 0)
			{
				FireUIEvent(TEXT("ACTIONBAR_SLOT_CHANGED"), {FString::Printf(TEXT("%d"), i + 1)});
			}
		}
		FireUIEvent(TEXT("ACTIONBAR_UPDATE_STATE"));
	}

	// Re-fire unit frame events — entity health/mana data arrives after UI loads
	FireUIEvent(TEXT("UNIT_HEALTH"), {TEXT("player")});
	FireUIEvent(TEXT("UNIT_MAXHEALTH"), {TEXT("player")});
	FireUIEvent(TEXT("UNIT_MANA"), {TEXT("player")});
	FireUIEvent(TEXT("UNIT_MAXMANA"), {TEXT("player")});
	FireUIEvent(TEXT("UNIT_POWER"), {TEXT("player")});
	FireUIEvent(TEXT("PLAYER_FLAGS_CHANGED"));
	FireUIEvent(TEXT("UPDATE_SHAPESHIFT_FORM"));
	FireUIEvent(TEXT("UPDATE_BONUS_ACTIONBAR"));
}

void AWowGameplayController::ApplyDeferredSpawn_Internal(const FVector& SpawnPos, float Orientation)
{
	FVector CurrentSpawn = SpawnPos;
	ResolveLocalTransportSpawn(CurrentSpawn, Orientation);
	APawn* P = GetPawn();
	if (P)
	{
		if (AWowPlayerCharacter* PlayerCharacter = Cast<AWowPlayerCharacter>(P))
		{
			PlayerCharacter->SetBase(nullptr);
			PlayerCharacter->ApplyLoginSpawn(CurrentSpawn, Orientation);
			// Distance-based transport loading was using the old pawn location.
			// Place a nearby deck before the first movement tick after a transfer.
			TickTransportVisuals();
			CastChecked<UWowPlayerMovementComponent>(PlayerCharacter->GetCharacterMovement())
				->CheckTeleportEnclosure(SpawnedEntityActors, false);
		}
		else
		{
			P->SetActorLocation(CurrentSpawn);
			float Pitch = 0.0f;
			P->SetActorRotation(FRotator(Pitch, FMath::RadiansToDegrees(Orientation), 0.0f));
			if (APlayerController* PC = Cast<APlayerController>(P->GetController()))
			{
				PC->SetControlRotation(FRotator(Pitch, FMath::RadiansToDegrees(Orientation), 0.0f));
			}
		}

		UE_LOG(LogWowGameplay, Log, TEXT("Teleported to spawn: ue=(%.0f,%.0f,%.0f)"),
			CurrentSpawn.X, CurrentSpawn.Y, CurrentSpawn.Z);
	}

	bHasServerPosition = true;
	LastServerPosition = CurrentSpawn;

	// Lua FrameXML is the primary UI — no Slate fallbacks.
}

void AWowGameplayController::OnEntityUpdated(const FWowEntity& Entity)
{
	if (!ConnectionManager) return;
    if (UIManager && Entity.IsItem()) UIManager->InvalidateInventoryAlerts();

	if (Entity.IsGameObject()) SyncGameObjectVisual(static_cast<const FWowGameObjectEntity&>(Entity));

    if (Entity.IsUnit())
    {
        if (Entity.GetField(UnitField::DYNAMIC_FLAGS) & WowDynFlags::DEAD)
            HandleTargetDeath(Entity);
        else if (Entity.GetHealth() > 0 && Entity.GetFieldByte(UnitField::BYTES_1, 0) != WowStandState::DEAD)
            TargetDeathGuids.Remove(Entity.Guid);
    }

	const uint64 LocalGuid = ConnectionManager->PacketHandler.EntityManager.LocalPlayerGuid;

	// Track health changes for combat log and death detection.
	static TMap<uint64, int32> LastKnownHealth;
	const int32 CurrentHealth = Entity.GetHealth();
	const int32* OldHealthPtr = LastKnownHealth.Find(Entity.Guid);
	if (OldHealthPtr && *OldHealthPtr != CurrentHealth)
	{
		OnEntityHealthChanged(Entity, *OldHealthPtr, CurrentHealth);
	}

	if (Entity.Guid == LocalGuid)
	{
		SyncActiveFishingNode(Entity.GetField64(UnitField::CHANNEL_OBJECT));
		if (Entity.IsUnit())
		{
			const auto& Unit = static_cast<const FWowUnitEntity&>(Entity);
			const int32 Form = Unit.GetFieldByte(UnitField::BYTES_2, 3);
			if (Form != LastHudForm)
			{
				LastHudForm = Form;
				FireUIEvent(TEXT("UPDATE_BONUS_ACTIONBAR"));
				FireUIEvent(TEXT("UPDATE_SHAPESHIFT_FORM"));
			}
		}
		if (!bPlayerHealthInitialized)
		{
			if (Entity.GetMaxHealth() > 0)
			{
				bPlayerHealthInitialized = true;
				FireUIEvent(TEXT("UNIT_LEVEL"), {TEXT("player")});
				FireUIEvent(TEXT("PLAYER_FLAGS_CHANGED"));
				UE_LOG(LogWowGameplay, Log, TEXT("Player health initialized (MaxHP=%d HP=%d)"),
					Entity.GetMaxHealth(), Entity.GetHealth());
			}
		}

		// Check for combat state changes on local player
		if (Entity.IsUnit())
		{
			const FWowUnitEntity* UnitEntity = static_cast<const FWowUnitEntity*>(&Entity);
			const uint64 CurrentPetGuid = UnitEntity->GetField64(UnitField::SUMMON);
			const uint64 CurrentCharmGuid = UnitEntity->GetField64(UnitField::CHARM);
            const uint64 CritterGuid = UnitEntity->GetField64(UnitField::CRITTER);
            if (LastKnownLocalCritterGuid != CritterGuid)
            {
                LastKnownLocalCritterGuid = CritterGuid;
                FireUIEvent(TEXT("COMPANION_UPDATE"), {TEXT("CRITTER")});
            }
			const uint64 PreviousPetGuid = LastKnownLocalPetGuid;
			if (CurrentPetGuid != PreviousPetGuid || CurrentCharmGuid != LastKnownLocalCharmGuid)
			{
				LastKnownLocalPetGuid = CurrentPetGuid;
				LastKnownLocalCharmGuid = CurrentCharmGuid;
				FireUIEvent(TEXT("UNIT_PET"), {TEXT("player")});
				FireUIEvent(TEXT("PET_UI_UPDATE"));

				if (CurrentPetGuid != PreviousPetGuid && !CurrentCharmGuid)
				{
					auto& Bar = ConnectionManager->PacketHandler.PetActionBar;
					if (CurrentPetGuid)
						ConnectionManager->SendRequestPetInfo();
					else if (PreviousPetGuid == Bar.PetGuid)
					{
						Bar.Clear();
						OnPetBarUpdated(Bar);
					}
				}
			}

			uint32 UnitFlags = UnitEntity->GetUnitFlags();
			bool bIsInCombat = (UnitFlags & 0x00080000) != 0; // UNIT_FLAG_IN_COMBAT

			if (bIsInCombat != bWasInCombat)
			{
				if (bIsInCombat)
				{
					FireUIEvent(TEXT("PLAYER_REGEN_DISABLED"));
				}
				else
				{
					FireUIEvent(TEXT("PLAYER_REGEN_ENABLED"));
				}
				bWasInCombat = bIsInCombat;
			}

			// Check for player flags changes
			static uint32 LastPlayerFlags = 0;
			if (LastPlayerFlags != UnitFlags && LastPlayerFlags != 0)
			{
				FireUIEvent(TEXT("PLAYER_FLAGS_CHANGED"));
			}
			LastPlayerFlags = UnitFlags;
		}
	}

	// Only start tracking once we've seen a positive health value
	// This prevents false death triggers from entities whose fields aren't populated yet
	if (CurrentHealth > 0 || OldHealthPtr)
	{
		LastKnownHealth.Add(Entity.Guid, CurrentHealth);
	}
	if (Entity.IsUnit())
		RefreshUnitFrameResources(static_cast<const FWowUnitEntity&>(Entity));
	RefreshPetPower(Entity.Guid);

	if (Entity.Guid == LocalGuid)
	{
		// Apply server speeds to character
		if (AWowPlayerCharacter* PlayerChar = Cast<AWowPlayerCharacter>(GetPawn()))
		{
            const auto* Driven=ConnectionManager->PacketHandler.EntityManager.Find(DrivenVehicleGuid);
			const FWowMovementInfo& Speed = Driven ? Driven->Movement : Entity.Movement;
			PlayerChar->ApplyServerSpeeds(Speed.RunSpeed, Speed.WalkSpeed, Speed.RunBackSpeed,
				Speed.SwimSpeed, Speed.SwimBackSpeed, Speed.FlightSpeed, Speed.FlightBackSpeed,
				Speed.TurnRate, Speed.PitchRate);
		}

		// Check if this is the first time we're receiving entity data for the local player
		// and set up character model if we haven't already
		if (AWowPlayerCharacter* PlayerChar = Cast<AWowPlayerCharacter>(GetPawn()))
		{
			SetupLocalPlayerCharacterModel(Entity);
		}

		// Server position tracking (correction disabled — causes rubber-banding)
		// The client is authoritative for movement; server corrections only
		// needed for teleports which are handled via OnTeleportRequest
		if (Entity.Movement.Position != FVector::ZeroVector)
		{
			LastServerPosition = FWowCoordinate::WowToUE(Entity.Movement.Position);
		}
	}
	else
	{
		if (Entity.IsPlayer()) ObserveRemotePlayerAppearance(Entity);
		else if (Entity.IsUnit())
		{
			const uint32 Display = Entity.GetDisplayId() ? Entity.GetDisplayId() : Entity.GetNativeDisplayId();
			if (Display && Display != RenderedCreatureDisplays.FindRef(Entity.Guid))
				SpawnEntityModel(Entity);
		}
		// Non-local entity: update actor position if we spawned one
		// Don't override position when entity is moving via spline (SMSG_MONSTER_MOVE).
		// Remote players on foot converge toward this pose in Tick, including between relays.
		TObjectPtr<AActor>* ActorPtr = SpawnedEntityActors.Find(Entity.Guid);
		if (ActorPtr && *ActorPtr) ApplyUnitScale(ActorPtr->Get(), Entity);
		if (ActorPtr && *ActorPtr) UpdateWorldHandEquipment(Entity, ActorPtr->Get());
		if (ActorPtr && *ActorPtr && Entity.Movement.Position != FVector::ZeroVector
            && !Entity.Movement.bHasActiveSpline)
		{
			FVector UEPos = FWowCoordinate::WowToUE(Entity.Movement.Position);
			UEPos.Z += NpcGroundOffsets.FindRef(Entity.Guid);
			if (!UEPos.ContainsNaN())
			{
				// Smooth interpolation instead of teleporting
				FVector CurrentPos = (*ActorPtr)->GetActorLocation();
				float Dist = FVector::Dist(CurrentPos, UEPos);
				if (DeadEntityGuids.Contains(Entity.Guid) || Dist > 5000.0f)
				{
					(*ActorPtr)->SetActorLocation(UEPos);
				}
				else if (Dist > 5.0f && !UsesRemoteFootMovement(Entity, ControlledUnitGuid))
				{
					// Lerp toward server position (smooth over ~0.3s at 60fps)
					FVector Smoothed = FMath::VInterpTo(CurrentPos, UEPos, GetWorld()->GetDeltaSeconds(), 5.0f);
					(*ActorPtr)->SetActorLocation(Smoothed);
				}

			}
		}
		if (ActorPtr && *ActorPtr) UpdateEntityFacing(Entity, ActorPtr->Get());

		// Check for death — entity health=0 with valid MaxHealth, or StandState=DEAD
		if (Entity.Guid != LocalGuid && Entity.IsUnit())
		{
			int32 EntityHealth = Entity.GetHealth();
			int32 EntityMaxHealth = Entity.GetMaxHealth();
			uint8 StandState = Entity.GetFieldByte(UnitField::BYTES_1, 0);

			// Only mark as dead via standState (authoritative) or confirmed zero health
			// with valid maxHealth. Don't mark dead when both are 0 (no data yet).
			bool bIsDead = (StandState == WowStandState::DEAD) ||
				(EntityMaxHealth > 0 && EntityHealth <= 0);
			if (bIsDead && !DeadEntityGuids.Contains(Entity.Guid))
			{
				UE_LOG(LogWowGameplay, Log, TEXT("OnEntityUpdated: Entity %llu is dead (health=%d, maxHealth=%d, standState=%d)"),
					Entity.Guid, EntityHealth, EntityMaxHealth, StandState);
				OnEntityDeath(Entity.Guid);
			}
			// Resurrect if previously dead but now has health
			else if (!bIsDead && DeadEntityGuids.Contains(Entity.Guid) && EntityHealth > 0)
			{
				DeadEntityGuids.Remove(Entity.Guid);
				if (auto* Anim = FWowCharacterBuilder::GetAnimationController(ActorPtr ? ActorPtr->Get() : nullptr)) Anim->RestoreLivingPose();
				UE_LOG(LogWowGameplay, Log, TEXT("Entity %llu resurrected (health=%d)"), Entity.Guid, EntityHealth);
			}
		}
	}

	// Update party frame with entity data for group members
	if (PartyFrameWidget.IsValid() && Entity.IsUnit())
	{
		PartyFrameWidget->UpdateMemberFromEntity(Entity);
	}
}

void AWowGameplayController::Tick(float DeltaTime)
{
    if (ConnectionManager)
        ConnectionManager->PacketHandler.ExpireVehicleSeatChange(FPlatformTime::Seconds());
    if (auto* LocalCharacter = Cast<AWowPlayerCharacter>(GetPawn()); LocalCharacter && ConnectionManager)
    {
        const auto* LocalPlayerEntity = ConnectionManager->PacketHandler.EntityManager.GetLocalPlayer();
        const bool bUnreleased = LocalPlayerEntity && LocalPlayerEntity->GetMaxHealth() > 0 &&
            LocalPlayerEntity->GetHealth() <= 0 && !(LocalPlayerEntity->GetPlayerFlags() & 0x10);
        LocalCharacter->SetAwaitingSpiritRelease(bUnreleased);
    }
	Super::Tick(DeltaTime);
    UpdateDialogEmotes();
	UpdateLocalSplineMovement(DeltaTime);
    UpdateControlledUnitMovement();
    UpdateBarberPresentation();

    if (AutoFollowGuid)
    {
        if (ConnectionManager && ConnectionManager->GetState() == EWowSessionState::WorldInGame) UpdateAutoFollow();
        else CancelAutoFollow();
    }
	TickGameplayProbe();
    TickWorldCinematic();
    FVector2D WorldPointer;
    if(GetWorldPointer(WorldPointer))
    {
        UpdateWorldMousePress(LeftWorldPress,WorldPointer);
        UpdateWorldMousePress(RightWorldPress,WorldPointer);
    }
	// Lua unit buttons and /target update the shared network selection. Keep
	// world interaction/highlights in sync without sending or publishing twice.
	if(ConnectionManager && TargetGuid!=uint64(ConnectionManager->GetTargetGuid())) SetTarget(uint64(ConnectionManager->GetTargetGuid()),false);
	if(UIManager) UIManager->ProcessPendingReload();
	if(ConnectionManager && ConnectionManager->GetState()!=EWowSessionState::WorldInGame && !bOfflineUiPreview)
	{
		UpdateGameObjectHover(0);
		SetGroundSpellReticleState(EGroundSpellReticle::Hidden);
		UpdateGameplayCursor(*this, EMouseCursor::Default);
		return;
	}
    if (ConnectionManager)
    {
        auto& Packets = ConnectionManager->PacketHandler;
        if (Packets.GuildBankGuid) CheckGuildBankInteraction(Packets.GuildBankGuid);
        if (Packets.Auction.Guid && GetPawn())
        {
            const auto* Auctioneer = Packets.EntityManager.FindUnit(Packets.Auction.Guid);
            const auto* LocalUnit = Packets.EntityManager.GetLocalPlayer();
            if (Auctioneer && LocalUnit)
            {
                const float Range = 5.5f + Auctioneer->GetFieldFloat(UnitField::COMBATREACH) + LocalUnit->GetFieldFloat(UnitField::COMBATREACH);
                if (!LocalUnit->GetHealth() || FVector::DistSquared(FWowCoordinate::UEToWow(GetPawn()->GetActorLocation()), Auctioneer->Movement.Position) >= FMath::Square(Range))
                    Packets.CloseAuctionHouse();
            }
        }
        const auto* Master = Packets.EntityManager.Find(Packets.Stable.Guid);
        if (Master && !Master->IsPlayer() && GetPawn())
        {
            const float Range = 4.f + Master->GetFieldFloat(UnitField::COMBATREACH);
            if (FVector::DistSquared(FWowCoordinate::UEToWow(GetPawn()->GetActorLocation()), Master->Movement.Position) > FMath::Square(Range))
                Packets.CloseStable();
        }
    }
    if(ConnectionManager) ConnectionManager->RefreshItemCursor();
	const uint64 UiStarted=FPlatformTime::Cycles64();

	// Dispatch OnUpdate to all WoW UI frames each tick
	if (UIManager && UIManager->GetEventSystem())
	{
		UIManager->GetEventSystem()->TickOnUpdate(DeltaTime);
	}
	LastOnUpdateMilliseconds=FPlatformTime::ToMilliseconds64(FPlatformTime::Cycles64()-UiStarted);

	// Update mouse hover state for OnEnter/OnLeave events
	if (UIManager && UIManager->GetFrameManager())
	{
		uint64 PartStarted=FPlatformTime::Cycles64();
		FVector2D Pointer;
		const bool OverNativeWindow = IsPointerOverNativeWindow(&Pointer, !GameplayProbe.IsValid());
		if (Pointer.X >= 0 && Pointer.Y >= 0)
		{
			if(PressedLeftMouseFrameHandle>=0 && !bDraggingUi && FVector2D::DistSquared(UiDragOrigin,Pointer)>25)
				bDraggingUi=UIManager->GetFrameManager()->DispatchDragStart(PressedLeftMouseFrameHandle,TEXT("LeftButton"));
		}
		UIManager->GetFrameManager()->UpdateMouseHover(Pointer.X, Pointer.Y, OverNativeWindow);
		LastHoverMilliseconds=FPlatformTime::ToMilliseconds64(FPlatformTime::Cycles64()-PartStarted);
		PartStarted=FPlatformTime::Cycles64();

		UIManager->GetFrameManager()->UpdateViewportLayout();
		LastLayoutMilliseconds=FPlatformTime::ToMilliseconds64(FPlatformTime::Cycles64()-PartStarted);
		PartStarted=FPlatformTime::Cycles64();

		// Poll EditBox/Slider for value changes and dispatch Lua events
		UIManager->GetFrameManager()->TickWidgetEvents();

		// Update cooldown overlay animations
		UIManager->GetFrameManager()->TickCooldowns();
		const auto* Frames = UIManager->GetFrameManager();
		const bool OverWorld = !WorldCinematic && Pointer.X >= 0 && Pointer.Y >= 0 && !Frames->IsPointerOverFrame()
			&& !OverNativeWindow;
		const uint64 Mouseover = OverWorld && !LeftWorldPress.Dragged && !RightWorldPress.Dragged
			? GetWorldUnitAtScreen(Pointer.X, Pointer.Y) : 0;
		UpdateGameObjectHover(Mouseover);
		UIManager->TickWorldImages(GetWorld(), Mouseover, CanTargetGameObjectWithItem(Mouseover));
        UpdateGameplayCursor(*this, WorldCinematic || UIManager->HasSoftwareCursor() ? EMouseCursor::None : EMouseCursor::Default);
		LastWidgetMilliseconds=FPlatformTime::ToMilliseconds64(FPlatformTime::Cycles64()-PartStarted);


	}

    if (!WorldCinematic) UpdateGroundSpellReticle();

	// Update tooltip manager
	if (TooltipManager && FSlateApplication::IsInitialized())
	{
		const bool StockTooltip=UIManager && UIManager->IsUILoaded() && UIManager->GetFrameManager()->FindFrame(TEXT("GameTooltip"))>=0;
		if(!StockTooltip) TooltipManager->Update(FSlateApplication::Get().GetCursorPos());
		else if(TooltipManager->IsTooltipVisible()) TooltipManager->HideTooltip();
	}

	MaybeApplyDebugDuelPreview();
	RefreshDuelUi();
	LastUiMilliseconds=FPlatformTime::ToMilliseconds64(FPlatformTime::Cycles64()-UiStarted);

	if (!ConnectionManager || ConnectionManager->GetState()!=EWowSessionState::WorldInGame)
	{
		if (bOfflineUiPreview) UpdatePlayerAnimations();
		return;
	}

	RefreshUnitOverheads();

	// Sample movement transitions each tick and throttle position heartbeats.
	MovementSyncTimer += DeltaTime;
	AreaTriggerTimer += DeltaTime;
	const bool bSendRegularMovement = MovementSyncTimer >= MovementSyncInterval;
	const bool bCheckAreaTriggers = AreaTriggerTimer >= 0.1f;
	if (bSendRegularMovement)
		MovementSyncTimer = 0.0f;
	if (bCheckAreaTriggers)
		AreaTriggerTimer = 0.0f;
	SendMovementUpdate(bSendRegularMovement, bCheckAreaTriggers);
	// Send the pawn pose against the same base transform used by its last movement tick.
	// Advance the surface before CharacterMovement carries the pawn for this frame.
	TickTransportVisuals();
	// Passengers, including usable game objects, follow this frame's deck pose.
	UpdateRemotePlayerModels();
	if (ConnectionManager && ConnectionManager->GetState() == EWowSessionState::WorldInGame)
	{
		for (const uint32 Entry : TakeRemotePlayerItemQueries(FPlatformTime::Seconds()))
			ConnectionManager->RequestItemTemplate(Entry, /*bAppearanceOnly=*/true);
	}
	UpdateEntitySplineMovement(DeltaTime);

	// Keep-alive
	KeepAliveTimer += DeltaTime;
	if (KeepAliveTimer >= KeepAliveInterval)
	{
		KeepAliveTimer = 0.0f;
		ConnectionManager->SendKeepAlive();
	}

	// Update character animations
	UpdateSpellAnimations();
	UpdatePlayerAnimations();
	UpdateEntityAnimations();
	UpdateEntityGrounding();
	UpdateNpcCaptureCamera();

	// Update cast bar progress
	if (bIsCasting && CastBarWidget.IsValid())
	{
		float ElapsedTime = GetWorld()->GetTimeSeconds() - CastStartTime;
		float Progress = FMath::Clamp(ElapsedTime / CastDuration, 0.0f, 1.0f);
		CastBarWidget->UpdateProgress(Progress);
	}

	// Update XP bar (throttled to avoid excessive updates)
	static float XPUpdateTimer = 0.0f;
	XPUpdateTimer += DeltaTime;
	if (XPUpdateTimer >= 0.5f) // Update every 500ms
	{
		XPUpdateTimer = 0.0f;
		UpdateXPBar();
	}

	// Update quest tracker (throttled to avoid excessive updates)
	static float QuestUpdateTimer = 0.0f;
	QuestUpdateTimer += DeltaTime;
	if (QuestUpdateTimer >= 2.0f) // Update every 2 seconds
	{
		QuestUpdateTimer = 0.0f;
		UpdateQuestTracker();
	}

	// Update target frame display
	UpdateTargetFrame();

	// Update aura display (throttled)
    UpdateSpellEffects();

	AuraUpdateTimer += DeltaTime;
	if (AuraUpdateTimer >= AuraUpdateInterval)
	{
		AuraUpdateTimer = 0.0f;
		AlignTargetHighlightToFloor();
		UpdateAuraDisplay();
	}
}

void AWowGameplayController::PrepareCharacterSelect()
{
    EndWorldCinematic(false);
    if (auto* BarberPawn = BarberCameraPawn.Get()) BarberPawn->SetBarberCameraPose({});
    BarberCameraPawn.Reset();
    BarberPreviewAppearance.Reset();
    SetGroundSpellReticleState(EGroundSpellReticle::Hidden);
    CancelAutoFollow();
    ClearControlledUnitMovement(false);
    // A disconnected session will never receive a matching mouse-up or
    // final pet/combat update. Map transfers still retain the same player.
    if (ConnectionManager && ConnectionManager->GetState() == EWowSessionState::Disconnected)
    {
        FlushPressedKeys();
        LeftWorldPress = RightWorldPress = FWorldMousePress();
        PressedLeftMouseFrameHandle = PressedRightMouseFrameHandle = -1;
        bDraggingUi = bPetActionCursorGridShown = false;
        bLeftMouseWasDown = bRightMouseWasDown = false;
        LastKnownLocalPetGuid = 0;
        LastKnownLocalCharmGuid = 0;
        LastKnownLocalCritterGuid = 0;
        LastKnownLocalMountAura = 0;
        LastPetPower = {};
        bWasInCombat = bPlayerHealthInitialized = false;
    }
    PlayerHudResources = {};
    TargetHudResources = {};
    PendingKeyUse.Reset();
    UpdateGameObjectHover(0);
    DialogEmoteQueues.Reset();
    ClearMountedActors();
    ClearRetiringGameObjectVisuals();
    ClearSpellImpacts();
    bIsAutoAttacking=false; AutoAttackTargetGuid=0; TargetGuid=0; bIsCasting=false;
    GetWorldTimerManager().ClearTimer(LocalPlayerModelRetry);
    TArray<uint64> EquippedGuids;
    WorldHandEquipment.GetKeys(EquippedGuids);
    for (uint64 Guid : EquippedGuids) ClearWorldHandEquipment(Guid);
    if (auto* PawnCharacter = Cast<AWowPlayerCharacter>(GetPawn()))
    {
        PawnCharacter->SetServerSplineMovement(false);
        PawnCharacter->SetFlightPermission(false);
        PawnCharacter->ResetServerMovementOrders();
        if (PawnCharacter->AnimationController) PawnCharacter->AnimationController->StopSpellAnimation(true);
    }
    for(auto& Pair:SpawnedEntityActors) if(IsValid(Pair.Value)) Pair.Value->Destroy();
    RemoveUnitNameLayer();
    SpawnedEntityActors.Reset(); UnitOverheads.Reset(); NextOverheadUpdate = 0; DeadEntityGuids.Reset(); TargetDeathGuids.Reset();
    PosedGameObjectSelections.Reset();
    TransportSurfaceGuids.Reset();
    TransportPlayback.Reset();
    bAwaitingTransportWorldSpawn = false;
    RenderedCreatureDisplays.Reset();
    RemotePlayerModels.Reset();
    RemotePlayerItemWaiters.Reset();
    // The destination owns its own waiters. Keep the time budget across map transfers.
    RemotePlayerItemQueries.Reset();
    DirtyRemotePlayerModels.Reset();
    RemotePlayerSpawnFloorOffsets.Reset();
    NpcGroundOffsets.Reset(); NpcReferenceFeet.Reset(); LocalPlayerAppearance.Reset();
    bHasServerPosition=false;
    LastSentMovementFlags = 0;
    LastSentPitch = 0.0f;
    if(TargetHighlightCircle) TargetHighlightCircle->SetVisibility(false);
    if(GameUI) { GameUI->HideLootWindow(); GameUI->HideVendorWindow(); GameUI->HideQuestDialog(); GameUI->HideTradeWindow(); }
    if(UIManager) UIManager->HideBankWindow();
}

void AWowGameplayController::SetSitOrDescendInput(bool bPressed)
{
	if (auto* Mover = ControlledUnitMover.Get()) { Mover->SetDescendInput(bPressed); return; }
	auto* StancePawn = Cast<AWowPlayerCharacter>(GetPawn());
	if (!StancePawn) return;
	StancePawn->SetDescendInput(bPressed);
	if (bPressed && !StancePawn->IsMoveInputIgnored()) CancelAutoFollow();
	if (!bPressed || !ConnectionManager || ConnectionManager->GetState() != EWowSessionState::WorldInGame) return;

	const auto* Movement = StancePawn->GetCharacterMovement();
	auto& Packets = ConnectionManager->PacketHandler;
	const auto* StancePlayer = Packets.EntityManager.GetLocalPlayer();
	if (!Movement || !StancePlayer || StancePlayer->IsDead() || StancePlayer->GetMountDisplayId() || StancePawn->IsServerSplineMovement()
		|| StancePawn->IsMoveInputIgnored() || !Movement->IsMovingOnGround()
		|| StancePlayer->IsOnTaxi() || (StancePlayer->GetField(UnitField::FLAGS_2) & 1u)) return;

	if (Packets.Barber.ChairGuid || Packets.Barber.Open)
	{
		CancelBarberShopForMovement();
		return;
	}
	if (Packets.GetLocalStandState() != WowStandState::STAND)
	{
		Packets.RequestLocalStandState(WowStandState::STAND);
		return;
	}

	if (StancePawn->GetHorizontalMovementInputFlags() || !StancePawn->GetPendingMovementInputVector().IsNearlyZero()
		|| Movement->Velocity.SizeSquared2D() > FMath::Square(5.0) || Packets.Casts.Contains(StancePlayer->Guid)
		|| StancePlayer->GetField(UnitField::CHANNEL_SPELL)) return;
	Packets.RequestLocalStandState(WowStandState::SIT);
}

void AWowGameplayController::RegisterTransportSurface(uint64 Guid, AActor& Actor)
{
    TransportSurfaceGuids.Add(TWeakObjectPtr<AActor>(&Actor), Guid);
}

uint64 AWowGameplayController::GetTransportSurfaceGuid(AActor* Actor) const
{
    return IsValid(Actor) ? TransportSurfaceGuids.FindRef(TWeakObjectPtr<AActor>(Actor)) : 0;
}

uint64 AWowGameplayController::ResolveLocalTransportSpawn(FVector& Feet, float& Orientation) const
{
    if (!ConnectionManager) return 0;
    auto& Entities = ConnectionManager->PacketHandler.EntityManager;
    const auto* LocalPlayerEntity = Entities.GetLocalPlayer();
    const auto* Surface = LocalPlayerEntity && LocalPlayerEntity->Movement.TransportSeat < 0
        ? Entities.FindGameObject(LocalPlayerEntity->Movement.TransportGuid) : nullptr;
    if (!Surface || !Surface->IsTransportSurface()) return 0;
    if (IsValid(SpawnedEntityActors.FindRef(Surface->Guid).Get()))
    {
        FWowMovementInfo Pose = LocalPlayerEntity->Movement;
        Pose.FollowTransport(Surface->Movement);
        Feet = FWowCoordinate::WowToUE(Pose.Position);
        Orientation = Pose.Orientation;
    }
    return Surface->Guid;
}

void AWowGameplayController::SendMovementUpdate(bool bSendRegularMovement, bool bCheckAreaTriggers)
{
    if (!ConnectionManager) return;
    auto& Packets=ConnectionManager->PacketHandler;
    const auto* Rider=Packets.EntityManager.GetLocalPlayer();
    const auto* Vehicle=Packets.GetRiddenVehicle(Rider);
    const uint64 Mover=Packets.GetActiveMover();
    if (!Rider || Rider->IsOnTaxi() || !Mover) return;
    const auto* Controlled = !Vehicle && Mover == ControlledUnitGuid ? Packets.EntityManager.FindUnit(Mover) : nullptr;
    if (Vehicle ? Mover != Vehicle->Guid || DrivenVehicleGuid != Mover : !Controlled && Mover != Rider->Guid) return;
    if (Controlled && Controlled->Movement.bHasActiveSpline) return;
    const FWowEntity* NetworkPlayer = Vehicle ? Vehicle : Controlled ? Controlled : Rider;
	ACharacter* Char = Controlled ? ControlledUnitMover.Get() : Cast<ACharacter>(GetPawn());
	if (!Char || !bHasServerPosition) return;
	const auto* LocalCharacter = Cast<AWowPlayerCharacter>(Char);
	if (LocalCharacter && LocalCharacter->IsAwaitingSpiritRelease()) return;
	if (const auto* Movement = Char->GetCharacterMovement(); Movement && Movement->MovementMode == MOVE_None) return;
    if (const auto* Movement = Cast<UWowPlayerMovementComponent>(Char->GetCharacterMovement());
        Movement && Movement->IsWaitingForTeleportGround()) return;
	if (bDeferSpawnTeleport || bHasDeferredSpawn || !Char->GetActorEnableCollision()) return;
	const UPrimitiveComponent* Base = !Vehicle ? Char->GetMovementBase() : nullptr;
	AActor* SurfaceActor = Base ? Base->GetOwner() : nullptr;
	const uint64 SurfaceGuid = GetTransportSurfaceGuid(SurfaceActor);
	const auto* Surface = Packets.EntityManager.FindGameObject(SurfaceGuid);
	const uint64 TransportGuid = Surface && Surface->IsTransportSurface() ? SurfaceGuid : 0;
	const uint64 PreviousTransportGuid = !Vehicle && NetworkPlayer->Movement.TransportSeat < 0 ? NetworkPlayer->Movement.TransportGuid : 0;
	const bool bTransportChanged = TransportGuid != PreviousTransportGuid;

	FVector Pos = Char->GetActorLocation();
	// WoW positions refer to the feet; UE's Character actor is at capsule center.
	const FVector FeetPos = Pos - FVector(0, 0, Char->GetCapsuleComponent()->GetScaledCapsuleHalfHeight());
	FVector WowPos = FWowCoordinate::UEToWow(FeetPos);
	const uint32 EnteredAreaTrigger = bCheckAreaTriggers && !Vehicle && !Controlled ? UpdateAreaTriggers(WowPos) : 0;

	// Convert UE yaw to WoW orientation
	// UE yaw and WoW orientation relationship: WoW_ori = -(UE_yaw_rad)
	// (from the coordinate transform: WoW +X = UE +X, WoW +Y = UE -Y)
	float UEYawRad = FMath::DegreesToRadians(Char->GetActorRotation().Yaw);
	float WowOrientation = -UEYawRad;

	// Derive MoveFlags from character movement state
	uint32 MoveFlags = 0;
	float MovementPitch = 0.0f;
	UCharacterMovementComponent* Movement = Char->GetCharacterMovement();
	if (Movement)
	{
		const bool bSwimming = Movement->IsSwimming();
		MoveFlags = LocalCharacter ? LocalCharacter->GetHorizontalMovementInputFlags() : 0;
		// Movement supplied directly to the pawn has no bound action value.
		const FVector Direction = (LocalCharacter ? Char->GetPendingMovementInputVector() : Movement->Velocity).GetSafeNormal2D();
		if (!(MoveFlags & WowLocalMovement::HorizontalMask) && !Direction.IsNearlyZero())
		{
			// Determine forward/backward based on velocity vs facing direction
			const double Dot = FVector::DotProduct(Char->GetActorForwardVector(), Direction);
			if (Dot > 0.3f)
				MoveFlags |= WowMovementFlags::FORWARD;
			else if (Dot < -0.3f)
				MoveFlags |= WowMovementFlags::BACKWARD;

			// Check strafing
			const double SideDot = FVector::DotProduct(Char->GetActorRightVector(), Direction);
			if (SideDot > 0.5f)
				MoveFlags |= WowMovementFlags::STRAFE_RIGHT;
			else if (SideDot < -0.5f)
				MoveFlags |= WowMovementFlags::STRAFE_LEFT;
		}

		if (bSwimming)
		{
			MoveFlags |= WowMovementFlags::SWIMMING;
			if (LocalCharacter)
			{
				MovementPitch = LocalCharacter->GetOutdoorSwimPitch();
			}
		}

		if (LocalCharacter && LocalCharacter->HasFlightPermission())
		{
			MoveFlags |= WowMovementFlags::CAN_FLY;
			if (LocalCharacter->IsPlayerFlying())
			{
				MoveFlags |= WowMovementFlags::FLYING;
				MovementPitch = LocalCharacter->GetPlayerFlightPitch();
			}
		}
		if (LocalCharacter && (MoveFlags & WowLocalMovement::VerticalModes))
		{
			const int32 Vertical = int32(LocalCharacter->HasAscendInput()) - int32(LocalCharacter->HasDescendInput());
			if (Vertical > 0) MoveFlags |= WowMovementFlags::ASCENDING;
			else if (Vertical < 0) MoveFlags |= WowMovementFlags::DESCENDING;
		}

		if (Movement->IsFalling())
		{
			const uint32 AirborneDirection = LastSentMovementFlags & WowLocalMovement::HorizontalMask;
			if (AirborneDirection && (LastSentMovementFlags & WowMovementFlags::FALLING))
				MoveFlags = (MoveFlags & ~WowLocalMovement::HorizontalMask) | AirborneDirection;
			MoveFlags |= WowMovementFlags::FALLING;
		}

		if (LocalCharacter && LocalCharacter->bIsWalking)
			MoveFlags |= WowMovementFlags::WALK_MODE;
		if (LocalCharacter)
			MoveFlags |= LocalCharacter->GetServerRootFlags();
		if (const auto* WowMovement = Cast<UWowPlayerMovementComponent>(Movement))
			MoveFlags |= WowMovement->GetSurfaceEffects();
	}

    if (Vehicle)
    {
        // The pawn drives collision at the rider's feet. The server expects the vehicle origin.
        MoveFlags |= Vehicle->Movement.MoveFlags & (WowMovementFlags::PITCH_UP | WowMovementFlags::PITCH_DOWN);
        WowPos -= Rider->Movement.TransportOffset.RotateAngleAxis(FMath::RadiansToDegrees(Vehicle->Movement.Orientation),FVector::UpVector);
        if (Vehicle->GetField(UnitField::FLAGS)&4u || Vehicle->Movement.MoveFlags&WowMovementFlags::ROOT)
        {
            WowPos=Vehicle->Movement.Position;
            if (IsInputKeyDown(EKeys::RightMouseButton))
                WowOrientation=-FMath::DegreesToRadians(GetControlRotation().Yaw);
            MoveFlags=(MoveFlags & ~uint32(0xFu|WowMovementFlags::FALLING)) | (Vehicle->Movement.MoveFlags & WowMovementFlags::ROOT);
        }
    }
    if (NetworkPlayer) MoveFlags |= NetworkPlayer->Movement.MoveFlags & WowMovementFlags::SPLINE_ELEVATION;
    if (TransportGuid || (Vehicle && (NetworkPlayer->Movement.MoveFlags & WowMovementFlags::ON_TRANSPORT)))
        MoveFlags |= WowMovementFlags::ON_TRANSPORT;
    if (LocalCharacter && LocalCharacter->IsRealmKnockback()) MoveFlags |= 0x4001u;
	const bool bSwimming = (MoveFlags & WowMovementFlags::SWIMMING) != 0;
	constexpr uint32 StandOnMove = WowLocalMovement::HorizontalMask | WowMovementFlags::FALLING
		| WowMovementFlags::SWIMMING | WowMovementFlags::FLYING;
	if (!Vehicle && !Controlled && (MoveFlags & StandOnMove))
	{
		auto& Handler = ConnectionManager->PacketHandler;
		if (!Handler.Barber.ChairGuid && !Handler.Barber.Open)
			Handler.RequestLocalStandState(WowStandState::STAND);
		// The initial chair teleport can settle onto the floor without any player input.
		else if ((MoveFlags & WowLocalMovement::HorizontalMask) || (LocalCharacter && LocalCharacter->IsRealmKnockback()))
			CancelBarberShopForMovement();
	}
	const uint32 ChangedFlags = MoveFlags ^ LastSentMovementFlags;
	const bool bSwimChanged = (ChangedFlags & WowMovementFlags::SWIMMING) != 0;
	const bool bStartingFlight = (ChangedFlags & MoveFlags & WowMovementFlags::FLYING) != 0;
	const bool bFlightPitchChanged = WowLocalMovement::NeedsFlightPitchUpdate(MoveFlags, LastSentPitch, MovementPitch);
	const bool bFacingChanged = LocalCharacter && (Vehicle || !LocalCharacter->IsMoveInputIgnored())
		&& WowLocalMovement::NeedsFacingUpdate(LastSentOrientation, WowOrientation);
	constexpr uint32 MovementEvents = WowLocalMovement::HorizontalMask | WowMovementFlags::FALLING |
		WowLocalMovement::VerticalMask | WowMovementFlags::WALK_MODE | WowMovementFlags::ROOT | WowMovementFlags::PENDING_ROOT;
	const bool bMovementEvent = (ChangedFlags & MovementEvents) != 0;
	if (!bSendRegularMovement && !bTransportChanged && EnteredAreaTrigger == 0 && !bSwimChanged && !bStartingFlight && !bMovementEvent && !bFacingChanged && !bFlightPitchChanged) return;

	const double Now=FPlatformTime::Seconds();
	const double MovementTime=GetWorld()->GetTimeSeconds();
	const bool Falling=(MoveFlags&WowMovementFlags::FALLING)!=0, WasFalling=(LastSentMovementFlags&WowMovementFlags::FALLING)!=0;
	const auto* WowMovement = Cast<UWowPlayerMovementComponent>(Movement);
	const TOptional<double> GroundJumpTime = WowMovement ? WowMovement->GetGroundJumpTime() : TOptional<double>{};
	bool bStartedGroundJump = false;
	if (Falling && !WasFalling)
	{
		bStartedGroundJump = GroundJumpTime.IsSet();
		MovementFallStarted = MovementTime - GroundJumpTime.Get(0.0);
		MovementJumpZSpeed = bStartedGroundJump ? UWowPlayerMovementComponent::GroundJumpFallSpeed : 0.0f;
	}
	FWowMovementInfo Info;
    if (NetworkPlayer)
    {
        const auto& Previous=NetworkPlayer->Movement;
        Info.MoveFlags2=Previous.MoveFlags2;
        Info.SplineElevation=Previous.SplineElevation;
        if (!Vehicle) Info.MoveFlags2 &= ~WowMovementFlag2::InterpolatedMovement;
        if (TransportGuid)
        {
            const float SurfaceYaw = -FMath::DegreesToRadians(SurfaceActor->GetActorRotation().Yaw);
            Info.TransportGuid = TransportGuid;
            Info.TransportTime = Surface->Movement.TransportTime;
            Info.TransportOffset = (WowPos - FWowCoordinate::UEToWow(SurfaceActor->GetActorLocation()))
                .RotateAngleAxis(-FMath::RadiansToDegrees(SurfaceYaw), FVector::UpVector);
            Info.TransportOrientation = FMath::UnwindRadians(WowOrientation - SurfaceYaw);
        }
        else if (Vehicle && (MoveFlags & WowMovementFlags::ON_TRANSPORT))
        {
            Info.TransportGuid=Previous.TransportGuid;
            Info.TransportSeat=Previous.TransportSeat;
            Info.TransportTime=Previous.TransportTime;
            Info.TransportTime2=Previous.TransportTime2;
            const auto* Transport=ConnectionManager->PacketHandler.EntityManager.Find(Previous.TransportGuid);
            const float Yaw=Transport ? Transport->Movement.Orientation : Previous.Orientation-Previous.TransportOrientation;
            const FVector Delta=WowPos - (Transport ? Transport->Movement.Position : Previous.Position);
            Info.TransportOffset=Delta.RotateAngleAxis(-FMath::RadiansToDegrees(Yaw),FVector::UpVector);
            if (!Transport) Info.TransportOffset+=Previous.TransportOffset;
            Info.TransportOrientation=FMath::UnwindRadians(WowOrientation-Yaw);
        }
    }
	Info.Position=WowPos; Info.Orientation=WowOrientation; Info.MoveFlags=MoveFlags;
	Info.Pitch = (bSwimming || (MoveFlags & WowMovementFlags::FLYING) || !NetworkPlayer) ? MovementPitch : NetworkPlayer->Movement.Pitch;
	if (!bSwimming && (Falling || WasFalling))
	{
		const double FallTime = GroundJumpTime.Get(MovementTime - MovementFallStarted);
		Info.FallTime=uint32(FMath::Max(0.0,FallTime)*1000);
		Info.JumpZSpeed=MovementJumpZSpeed;
		Info.JumpXYSpeed=Movement?Movement->Velocity.Size2D()/100:0;
		if (Info.JumpXYSpeed>.001f)
		{
			Info.JumpCosAngle=Movement->Velocity.X/(Info.JumpXYSpeed*100);
			Info.JumpSinAngle=-Movement->Velocity.Y/(Info.JumpXYSpeed*100);
		}
	}
	// Preserve jump/landing transitions and send a bounded stationary heartbeat.
	bool bPositionChanged = !Pos.Equals(LastSentPosition, 1.0f);
	bool bFlagsChanged = MoveFlags != LastSentMovementFlags;
	const bool bTurned=FMath::Abs(FMath::FindDeltaAngleRadians(LastSentOrientation,WowOrientation))>.01f;

	if (bTransportChanged || EnteredAreaTrigger != 0 || bPositionChanged || bFlagsChanged || bTurned || bFlightPitchChanged || Now-LastMovementPacketTime>=1)
	{
		uint16 Opcode = WowOpcode::MSG_MOVE_HEARTBEAT;
		if (bStartingFlight) Opcode = WowOpcode::CMSG_MOVE_SET_FLY;
		else if (bSwimChanged) Opcode = bSwimming ? WowOpcode::MSG_MOVE_START_SWIM : WowOpcode::MSG_MOVE_STOP_SWIM;
		else if (bStartedGroundJump) Opcode = WowOpcode::MSG_MOVE_JUMP;
		else if (!Falling && WasFalling) Opcode = WowOpcode::MSG_MOVE_FALL_LAND;
		if (bTransportChanged)
			ConnectionManager->SendMovementInfo(WowOpcode::CMSG_MOVE_CHNG_TRANSPORT, Info, Mover);
		for (const FWowLocalMovementEvent& Event : WowLocalMovement::BuildEvents(LastSentMovementFlags, MoveFlags, Opcode,
			bFacingChanged, bFlightPitchChanged))
		{
			if (bTransportChanged && TransportGuid && Event.Opcode == WowOpcode::MSG_MOVE_HEARTBEAT && !EnteredAreaTrigger)
				continue;
			Info.MoveFlags = Event.MoveFlags;
			ConnectionManager->SendMovementInfo(Event.Opcode, Info, Mover);
		}
		LastSentPosition = Pos;
		LastSentMovementFlags=MoveFlags;
		LastSentOrientation=WowOrientation;
		LastSentPitch=Info.Pitch;
		LastMovementPacketTime=Now;
		UE_CLOG(bSwimChanged, LogWowGameplay, Log, TEXT("Sent %s flags=0x%08X pitch=%.3f position=(%.2f, %.2f, %.2f)"),
			bSwimming ? TEXT("MSG_MOVE_START_SWIM") : TEXT("MSG_MOVE_STOP_SWIM"), MoveFlags, Info.Pitch, WowPos.X, WowPos.Y, WowPos.Z);
	}
	if (EnteredAreaTrigger != 0)
	{
		// The server validates the volume against the position in the preceding movement packet.
		TArray<uint8> Payload;
		Payload.Append(reinterpret_cast<const uint8*>(&EnteredAreaTrigger), sizeof(EnteredAreaTrigger));
		ConnectionManager->SendRawPacket(WowOpcode::CMSG_AREATRIGGER, Payload);
		UE_LOG(LogWowGameplay, Log, TEXT("Sent CMSG_AREATRIGGER id=%u map=%u position=(%.2f, %.2f, %.2f)"),
			EnteredAreaTrigger, ConnectionManager->PacketHandler.CurrentMapId, WowPos.X, WowPos.Y, WowPos.Z);
	}
}

uint32 AWowGameplayController::UpdateAreaTriggers(const FVector& WowPosition)
{
	const auto& PacketHandler = ConnectionManager->PacketHandler;
	const auto* LocalCharacter = PacketHandler.EntityManager.GetLocalPlayer();
	if (!LocalCharacter || LocalCharacter->GetHealth() <= 0)
		return 0;

	if (!bLoadedAreaTriggers)
	{
		if (!CachedMpq)
			CacheWorldResources();
		if (!CachedMpq)
			return 0;

		TArray<uint8> Raw;
		FDbcParser Parser;
		bLoadedAreaTriggers = true;
		if (!CachedMpq->ReadFile(TEXT("DBFilesClient\\AreaTrigger.dbc"), Raw) || !Parser.Parse(Raw) || !AreaTriggers.Load(Parser))
			UE_LOG(LogWowGameplay, Warning, TEXT("Could not load DBFilesClient/AreaTrigger.dbc"));
	}
	return AreaTriggers.Update(PacketHandler.CurrentMapId, WowPosition, ActiveAreaTriggerId);
}

void AWowGameplayController::OnOpcodeReceived(uint16 Opcode)
{
	if (!UIManager) return;

	FWowEventSystem* EventSystem = UIManager->GetEventSystem();
	if (!EventSystem) return;
	if (Opcode == WowOpcode::SMSG_NEW_TAXI_PATH)
	{
		FireUIEvent(TEXT("UI_INFO_MESSAGE"), {EventSystem->ResolveText(TEXT("ERR_NEWTAXIPATH"))});
		return;
	}

	if(Opcode==WowOpcode::SMSG_TALENTS_INFO && ConnectionManager)
	{
		const auto& Info=ConnectionManager->PacketHandler; if(!Info.LastTalentPacketValid) return;
		EventSystem->FireEvent(Info.LastTalentUpdateIsPet?TEXT("PET_TALENT_UPDATE"):TEXT("PLAYER_TALENT_UPDATE"));
		if(!Info.LastTalentUpdateIsPet)
		{
			if(Info.LastTalentGroupChanged) EventSystem->FireEventNumbers(TEXT("ACTIVE_TALENT_GROUP_CHANGED"),{double(Info.ActiveTalentGroup+1),double(Info.PreviousTalentGroup+1)});
			for(const auto& Change:Info.LastGlyphChanges) EventSystem->FireEventNumbers(Change.After==0?TEXT("GLYPH_REMOVED"):Change.Before==0?TEXT("GLYPH_ADDED"):TEXT("GLYPH_UPDATED"),{double(Change.Slot+1)});
		}
		return;
	}

    if(Opcode==WowOpcode::SMSG_PET_SPELLS)
    {
        EventSystem->FireEvent(TEXT("UNIT_PET"),{TEXT("player")});
        EventSystem->FireEvent(TEXT("PET_TALENT_UPDATE"));
    }

	FString EventName = FWowEventSystem::OpcodeToEvent(Opcode);
	if (!EventName.IsEmpty())
	{
		EventSystem->FireEvent(EventName);

		// Fire initial unit stats events when player logs in
		if (EventName == TEXT("PLAYER_LOGIN"))
		{
			TArray<FString> PlayerArgs;
			PlayerArgs.Add(TEXT("player"));
			EventSystem->FireEvent(TEXT("UNIT_HEALTH"), PlayerArgs);
			EventSystem->FireEvent(TEXT("UNIT_POWER"), PlayerArgs);
			EventSystem->FireEvent(TEXT("UNIT_MANA"), PlayerArgs);  // WoW 3.3.5 compatibility alias
		}
	}
}

bool AWowGameplayController::IsBindingKeyHeld(const FKey& Key) const
{
    return ScriptBindingKeys.Contains(Key) || HeldBindingKeys.FindKey(Key) != nullptr;
}

bool AWowGameplayController::DispatchDiscreteBinding(const FString& Action, const FKey& Virtual, bool bDown)
{
    if (const TCHAR* Script = FWowKeyBindings::PanelScript(Action))
    {
        if (bDown && UIManager && UIManager->IsUILoaded())
            if (auto* Lua = UIManager->GetLuaVM())
                Lua->ExecuteString(Script, TEXT("=panel_binding"));
        return true;
    }
    struct FTargetBinding { const TCHAR* Next; const TCHAR* Previous; EWowTargetSearch Search; };
    static constexpr FTargetBinding TargetBindings[] = {
        {TEXT("TARGETNEARESTENEMY"), TEXT("TARGETPREVIOUSENEMY"), EWowTargetSearch::Enemy},
        {TEXT("TARGETNEARESTENEMYPLAYER"), TEXT("TARGETPREVIOUSENEMYPLAYER"), EWowTargetSearch::EnemyPlayer},
        {TEXT("TARGETNEARESTFRIEND"), TEXT("TARGETPREVIOUSFRIEND"), EWowTargetSearch::Friend},
        {TEXT("TARGETNEARESTFRIENDPLAYER"), TEXT("TARGETPREVIOUSFRIENDPLAYER"), EWowTargetSearch::FriendPlayer},
    };
    for (const auto& Binding : TargetBindings)
    {
        const bool bReverse = Action == Binding.Previous;
        if (bReverse || Action == Binding.Next)
        {
            if (bDown) SelectNearestTarget(Binding.Search, bReverse);
            return true;
        }
    }
    constexpr TCHAR ActionPagePrefix[] = TEXT("ACTIONPAGE");
    constexpr int32 PrefixLength = UE_ARRAY_COUNT(ActionPagePrefix) - 1;
    const bool bNextPage = Action == TEXT("NEXTACTIONPAGE");
    const bool bPreviousPage = Action == TEXT("PREVIOUSACTIONPAGE");
    const int32 Page = Action.Len() == PrefixLength + 1 && Action.StartsWith(ActionPagePrefix)
        ? Action[PrefixLength] - TEXT('0') : 0;
    if (bNextPage || bPreviousPage || (Page >= 1 && Page <= UWowConnectionManager::ActionBarPageCount))
    {
        if (bDown && UIManager && UIManager->IsUILoaded())
            if (auto* Lua = UIManager->GetLuaVM())
            {
                const FString Script = bNextPage ? TEXT("ActionBar_PageUp()") : bPreviousPage ? TEXT("ActionBar_PageDown()")
                    : FString::Printf(TEXT("ChangeActionBarPage(%d)"), Page);
                Lua->ExecuteString(Script, TEXT("=action_bar_page_binding"));
            }
        return true;
    }
    if (Action == TEXT("TOGGLESHEATH") || Action == TEXT("VEHICLEPREVSEAT") || Action == TEXT("VEHICLENEXTSEAT"))
    {
        if (bDown && ConnectionManager)
        {
            if (Action == TEXT("TOGGLESHEATH")) ConnectionManager->PacketHandler.RequestToggleSheath();
            else ConnectionManager->PacketHandler.RequestVehicleSeatStep(Action == TEXT("VEHICLENEXTSEAT"));
        }
        return true;
    }
    const TCHAR* TargetScript = Action == TEXT("ASSISTTARGET") ? TEXT("AssistUnit('target')") :
        Action == TEXT("TARGETLASTHOSTILE") ? TEXT("TargetLastEnemy()") :
        Action == TEXT("TARGETLASTTARGET") ? TEXT("TargetLastTarget()") : nullptr;
    if (TargetScript)
    {
        if (bDown && UIManager && UIManager->IsUILoaded())
            if (auto* Lua = UIManager->GetLuaVM())
                Lua->ExecuteString(TargetScript, TEXT("=target_binding"));
        return true;
    }
    if (Action == TEXT("TOGGLEWORLDMAPSIZE") || Action == TEXT("SCREENSHOT"))
    {
        if (bDown && UIManager && UIManager->GetLuaVM())
            UIManager->GetLuaVM()->ExecuteString(Action == TEXT("SCREENSHOT") ? TEXT("Screenshot()") :
                TEXT("if WorldMapFrame and WorldMapFrame:IsShown() then WorldMapFrame_ToggleWindowSize() end"), TEXT("=run_binding"));
        return true;
    }
    // Discrete bindings are already resolved to commands. UE's key chord filters
    // must not reinterpret a remapped key or one pressed with modifiers.
    if (Virtual.IsValid() && InputComponent)
        for (const auto& Binding : InputComponent->KeyBindings)
            if (Binding.Chord.Key == Virtual && Binding.KeyEvent == IE_Pressed)
            {
                if (bDown) Binding.KeyDelegate.Execute(Virtual);
                return true;
            }
    return false;
}

void AWowGameplayController::DispatchActionButtonBinding(int32 Slot, bool bBonus, bool bDown)
{
    if (UIManager && UIManager->GetLuaVM())
        UIManager->GetLuaVM()->ExecuteString(FString::Printf(TEXT("%sActionButton%s(%d)"),
            bBonus ? TEXT("Bonus") : TEXT(""), bDown ? TEXT("Down") : TEXT("Up"), Slot), TEXT("=action_button_binding"));
}

void AWowGameplayController::RunBindingCommand(const FString& Command, bool bDown)
{
    if (!UIManager || !UIManager->IsUILoaded()) return;
    const FString Action = Command.ToUpper();
    static constexpr TCHAR BonusPrefix[] = TEXT("BONUSACTIONBUTTON");
    static constexpr TCHAR ActionPrefix[] = TEXT("ACTIONBUTTON");
    const bool bBonus = Action.StartsWith(BonusPrefix);
    if (bBonus || Action.StartsWith(ActionPrefix))
    {
        const FString Suffix = Action.Mid((bBonus ? UE_ARRAY_COUNT(BonusPrefix) : UE_ARRAY_COUNT(ActionPrefix)) - 1);
        if (Suffix.IsEmpty() || Suffix.Len() > 2 || !FChar::IsDigit(Suffix[0]) ||
            (Suffix.Len() == 2 && !FChar::IsDigit(Suffix[1]))) return;
        const int32 Slot = FCString::Atoi(*Suffix);
        if (Slot < 1 || Slot > (bBonus ? 10 : 12)) return;
        auto& Held = bBonus ? ScriptBonusButtons : ScriptActionButtons;
        if (bDown == Held.Contains(Slot)) return;
        if (bDown) Held.Add(Slot);
        else Held.Remove(Slot);
        if (!bBonus || !HeldBonusButtons.FindKey(Slot)) DispatchActionButtonBinding(Slot, bBonus, bDown);
        return;
    }
    const FKey Virtual = FWowKeyBindings::GameplayKey(Action);
    if (DispatchDiscreteBinding(Action, Virtual, bDown) || !Virtual.IsValid()) return;

    // Lua can release a key when its dialog closes, before the hardware key-up.
    // Hold its Enhanced Input key independently of remapped physical sources.
    const bool bWasHeld = IsBindingKeyHeld(Virtual) || PulsedBindingKeys.Contains(Virtual);
    if (bDown) ScriptBindingKeys.Add(Virtual);
    else ScriptBindingKeys.Remove(Virtual);
    const bool bHeld = IsBindingKeyHeld(Virtual) || PulsedBindingKeys.Contains(Virtual);
    if (bWasHeld != bHeld)
        Super::InputKey(FInputKeyEventArgs::CreateSimulated(Virtual, bHeld ? IE_Pressed : IE_Released, bHeld ? 1.f : 0.f));
}

void AWowGameplayController::CancelScriptBindings()
{
    if (auto* VM = UIManager ? UIManager->GetLuaVM() : nullptr)
        for (const auto& Held : HeldSpecialBindings)
            FWowKeyBindings::CancelSpecialAction(VM->GetState(), Held.Value);
    HeldSpecialBindings.Reset();
    const auto ReleasedKeys = MoveTemp(ScriptBindingKeys);
    ScriptBindingKeys.Reset();
    for (const FKey& Key : ReleasedKeys)
        if (!IsBindingKeyHeld(Key) && !PulsedBindingKeys.Contains(Key))
            Super::InputKey(FInputKeyEventArgs::CreateSimulated(Key, IE_Released, 0.f));
    if (auto* Lua = UIManager ? UIManager->GetLuaVM() : nullptr; Lua && Lua->IsInitialized())
    {
        for (int32 Slot : ScriptBonusButtons)
            if (!HeldBonusButtons.FindKey(Slot))
                Lua->ExecuteString(FString::Printf(TEXT("PetActionButton%d:SetButtonState('NORMAL')"), Slot), TEXT("=bonus_key_cancel"));
        for (int32 Slot : ScriptActionButtons)
            Lua->ExecuteString(FString::Printf(TEXT("local b=VehicleMenuBar:IsShown() and VehicleMenuBarActionButton%d or "
                "BonusActionBarFrame:IsShown() and BonusActionButton%d or ActionButton%d; if b then b:SetButtonState('NORMAL') end"), Slot, Slot, Slot),
                TEXT("=action_key_cancel"));
    }
    ScriptActionButtons.Reset();
    ScriptBonusButtons.Reset();
}

bool AWowGameplayController::InputKey(const FInputKeyEventArgs& Params)
{
	if(GameplayProbe && !bProbeSyntheticKeyboard) return true;
    if (WorldCinematic)
    {
        if (Params.Event == IE_Pressed)
        {
            if (UIManager && UIManager->IsWorldCinematicActive())
                UIManager->DispatchWorldCinematicKey(FWowKeyBindings::KeyName(Params.Key));
            else if (Params.Key == EKeys::Escape)
                RequestCinematicStop();
        }
        return true;
    }
	const bool Wheel=Params.Key==EKeys::MouseScrollUp || Params.Key==EKeys::MouseScrollDown;
	const bool PrimaryMouse=Params.Key==EKeys::LeftMouseButton || Params.Key==EKeys::RightMouseButton;
	if (PrimaryMouse && Params.Event == IE_Pressed && UIManager && UIManager->GetFrameManager())
		UIManager->GetFrameManager()->PreserveChatEditFocusOnButtonPress(GetUiFrameUnderCursor());
	const bool bReleasedScriptKey = Params.Event == IE_Released && ScriptBindingKeys.Contains(Params.Key);
	if(Params.Event==IE_Pressed && !Wheel) PressedBindingKeys.Add(Params.Key);
	else if(Params.Event==IE_Released) PressedBindingKeys.Remove(Params.Key);
	// Release the key originally routed on key-down even if a text box gained
	// focus or modifiers/bindings changed. Two physical keys may hold one action.
	if(Params.Event==IE_Released) if(const auto* Held=HeldBindingKeys.Find(Params.Key))
	{
		auto Routed=Params; Routed.Key=*Held; HeldBindingKeys.Remove(Params.Key);
		if (IsBindingKeyHeld(Routed.Key) || PulsedBindingKeys.Contains(Routed.Key)) return true;
		return Super::InputKey(Routed);
	}
	// Release the original pet button even if Ctrl was released first. The
	// stock FrameXML executes CastPetAction on key-up, once per pressed button.
	if (const int32* Held = HeldBonusButtons.Find(Params.Key))
	{
		if (Params.Event == IE_Released)
		{
			const int32 Slot = *Held;
			HeldBonusButtons.Remove(Params.Key);
			if (!HeldBonusButtons.FindKey(Slot) && !ScriptBonusButtons.Contains(Slot))
				DispatchActionButtonBinding(Slot, true, false);
		}
		return true;
	}
	if (HeldSpecialBindings.Contains(Params.Key))
	{
		if (Params.Event == IE_Released)
		{
			FWowKeyBindings::FSpecialBinding Binding;
			HeldSpecialBindings.RemoveAndCopyValue(Params.Key, Binding);
			if (auto* VM = UIManager ? UIManager->GetLuaVM() : nullptr)
			{
				auto* Frames = UIManager->GetFrameManager();
				const bool bFrameConsumed = !PrimaryMouse && Frames &&
					Frames->DispatchKeyboard(FWowKeyBindings::KeyName(Params.Key), false);
				if (bFrameConsumed || (!Params.Key.IsMouseButton() && IsWowUiConsumingKeyboardInput()))
					FWowKeyBindings::CancelSpecialAction(VM->GetState(), Binding);
				else
				{
					VM->BeginCallback();
					FWowKeyBindings::ReleaseSpecialAction(VM->GetState(), Binding);
				}
			}
		}
		return true;
	}
	if(Params.Event==IE_Released && HeldBindingCommands.Remove(Params.Key)) return true;
	// An unmatched primary release belongs to the original world/UI press.
	// Crossing out of a frame must not resolve a new binding and swallow its up.
	if(Params.Event==IE_Released && (Params.Key==EKeys::LeftMouseButton || Params.Key==EKeys::RightMouseButton)) return Super::InputKey(Params);
	if(Params.Event==IE_Repeat && (HeldBindingCommands.Contains(Params.Key) || HeldBindingKeys.Contains(Params.Key))) return true;
	if(Params.Event==IE_Pressed && UIManager && UIManager->GetFrameManager() && Wheel)
    {
        FVector2D Pointer;
        if (IsPointerOverNativeWindow(&Pointer)) return true;
        auto* Frames=UIManager->GetFrameManager();
        if(Frames->DispatchMouseWheel(Frames->HitTestFrames(Pointer.X,Pointer.Y,true),Params.Key==EKeys::MouseScrollUp?1.f:-1.f)) return true;
    }
	if(Params.Event==IE_Axis && Params.Key==EKeys::MouseWheelAxis && Params.AmountDepressed!=0 && UIManager && UIManager->GetFrameManager())
	{
		// UE sends both the scroll-button press and an analog wheel value.
		// A FrameXML scroll must consume the latter without scrolling twice or
		// also changing the camera distance through Enhanced Input.
		FVector2D Pointer;
		if(IsPointerOverNativeWindow(&Pointer)) return true;
		const auto* Frames=UIManager->GetFrameManager();
		for(int64 Handle=Frames->HitTestFrames(Pointer.X,Pointer.Y,true),Depth=0; Handle>=0 && Depth<64; Handle=Frames->GetParentHandle(Handle),++Depth)
			if(Frames->IsFrameMouseWheelEnabled(Handle)) return true;
	}
	if(UIManager && UIManager->GetLuaVM())
	{
		const auto ChordFor=[&](const FKey& Key)
		{
			FString Chord=FWowKeyBindings::KeyName(Key);
			const auto Modifiers=FSlateApplication::IsInitialized()?FSlateApplication::Get().GetModifierKeys():FModifierKeysState();
			const auto Down=[&](const FKey& K){return PressedBindingKeys.Contains(K);};
			if(Key!=EKeys::LeftShift && Key!=EKeys::RightShift && (Down(EKeys::LeftShift) || Down(EKeys::RightShift) || Modifiers.IsShiftDown())) Chord=TEXT("SHIFT-")+Chord;
			if(Key!=EKeys::LeftControl && Key!=EKeys::RightControl && (Down(EKeys::LeftControl) || Down(EKeys::RightControl) || Modifiers.IsControlDown())) Chord=TEXT("CTRL-")+Chord;
			if(Key!=EKeys::LeftAlt && Key!=EKeys::RightAlt && (Down(EKeys::LeftAlt) || Down(EKeys::RightAlt) || Modifiers.IsAltDown())) Chord=TEXT("ALT-")+Chord;
			return Chord;
		};
		auto* Lua=UIManager->GetLuaVM()->GetState();
		if(Params.Event==IE_Axis)
		{
			// A bound wheel command must not also zoom the camera through MouseWheelAxis.
			if(Params.Key==EKeys::MouseWheelAxis && Params.AmountDepressed!=0 &&
				!FWowKeyBindings::Action(Lua,ChordFor(Params.AmountDepressed>0?EKeys::MouseScrollUp:EKeys::MouseScrollDown),true,true).IsEmpty()) return true;
			return Super::InputKey(Params);
		}
		const FString Name=FWowKeyBindings::KeyName(Params.Key);
		if(!PrimaryMouse && UIManager->GetFrameManager()->DispatchKeyboard(Name,Params.Event==IE_Pressed || Params.Event==IE_Repeat))
		{
			// A keyboard-enabled popup can consume key-up after key-down reached
			// PlayerInput. Release that state too, so modified clicks cannot stick.
			if ((Params.Event == IE_Released && !bReleasedScriptKey && !IsBindingKeyHeld(Params.Key)) || Params.Key.IsModifierKey())
				Super::InputKey(Params);
			return true;
		}
		if (Params.Event == IE_Released && (bReleasedScriptKey || IsBindingKeyHeld(Params.Key))) return true;
		if(IsWowUiConsumingKeyboardInput() && !Params.Key.IsMouseButton() && !Wheel)
		{
			if(Params.Event==IE_Released || Params.Key.IsModifierKey()) return Super::InputKey(Params);
			if(Params.Key==EKeys::Escape && Params.Event==IE_Pressed) OnEscapeKey();
			return true;
		}
		// Primary mouse clicks on frames retain their ordinary UI dispatch.
		if(!PrimaryMouse || (!IsPointerOverNativeWindow() && GetUiFrameUnderCursor()<0))
		{
			const FString Chord = ChordFor(Params.Key);
			const FString Action = FWowKeyBindings::Action(Lua, Chord, true, true);
			if (FWowKeyBindings::IsSpecialAction(Action))
			{
				if (Params.Event == IE_Pressed)
				{
					auto Binding = FWowKeyBindings::ResolveSpecialAction(Lua, Chord, Action);
					Binding.SourceKey = Params.Key;
					if (!Wheel) HeldSpecialBindings.Add(Params.Key, Binding);
					UIManager->GetLuaVM()->BeginCallback();
					FWowKeyBindings::DispatchSpecialAction(Lua, Binding, true);
					if (Wheel) FWowKeyBindings::ReleaseSpecialAction(Lua, Binding);
				}
				return true;
			}
			static constexpr TCHAR BonusPrefix[] = TEXT("BONUSACTIONBUTTON");
			if (Action.StartsWith(BonusPrefix))
			{
				const int32 Slot = FCString::Atoi(*Action + (UE_ARRAY_COUNT(BonusPrefix) - 1));
				if (Params.Event == IE_Pressed && Slot >= 1 && Slot <= 10)
				{
					const bool bFirst = !HeldBonusButtons.FindKey(Slot) && !ScriptBonusButtons.Contains(Slot);
					if (!Wheel) HeldBonusButtons.Add(Params.Key, Slot);
					if (bFirst)
					{
						DispatchActionButtonBinding(Slot, true, true);
						if (Wheel) DispatchActionButtonBinding(Slot, true, false);
					}
				}
				return true;
			}
			const FKey Virtual=FWowKeyBindings::GameplayKey(Action);
			const bool bPress = Params.Event == IE_Pressed && !HeldBindingCommands.Contains(Params.Key);
			if (DispatchDiscreteBinding(Action, Virtual, bPress))
			{
				if (bPress && !Wheel) HeldBindingCommands.Add(Params.Key);
				return true;
			}
			if(Virtual.IsValid())
			{
				// Enhanced Input still owns movement, jump and walk/autorun state.
				if(Wheel)
				{
					if (Params.Event == IE_Pressed && !IsBindingKeyHeld(Virtual) && !PulsedBindingKeys.Contains(Virtual))
					{
						PulsedBindingKeys.Add(Virtual);
						auto Routed=Params; Routed.Key=Virtual; return Super::InputKey(Routed);
					}
					return true;
				}
				if(Params.Event==IE_Pressed)
				{
					const bool AlreadyHeld = IsBindingKeyHeld(Virtual) || PulsedBindingKeys.Contains(Virtual);
					HeldBindingKeys.Add(Params.Key,Virtual); if(AlreadyHeld) return true;
				}
				if (Params.Event == IE_Released) return true;
				auto Routed=Params; Routed.Key=Virtual; return Super::InputKey(Routed);
			}
			if(FWowKeyBindings::IsDefaultGameplayKey(Params.Key)) return true;
		}
	}

	return Super::InputKey(Params);
}

void AWowGameplayController::FlushPressedKeys()
{
    CancelScriptBindings();
    // Losing focus cancels the visual press without issuing a pet command.
    if (UIManager && UIManager->GetLuaVM() && UIManager->GetLuaVM()->IsInitialized())
        for (const auto& Held : HeldBonusButtons)
            UIManager->GetLuaVM()->ExecuteString(FString::Printf(TEXT("PetActionButton%d:SetButtonState('NORMAL')"), Held.Value), TEXT("=bonus_key_cancel"));
    HeldBonusButtons.Reset();
    HeldBindingKeys.Reset(); HeldBindingCommands.Reset(); PressedBindingKeys.Reset(); PulsedBindingKeys.Reset();
    Super::FlushPressedKeys();
    if (auto* LocalCharacter = Cast<AWowPlayerCharacter>(GetPawn())) LocalCharacter->ClearHorizontalMovementInput();
}

void AWowGameplayController::ProcessPlayerInput(float DeltaTime,bool bGamePaused)
{
    Super::ProcessPlayerInput(DeltaTime,bGamePaused);
#if !UE_BUILD_SHIPPING
    if (GameplayProbe) ObserveGameplayProbeInput(bGamePaused);
#endif
    // A wheel has no lasting held state. Let Enhanced Input observe its press
    // once, then release it without disturbing another key holding that action.
    for (const FKey& Key : PulsedBindingKeys)
        if (!IsBindingKeyHeld(Key)) Super::InputKey(FInputKeyEventArgs::CreateSimulated(Key, IE_Released, 0.f));
    PulsedBindingKeys.Reset();
}

#if !UE_BUILD_SHIPPING
bool AWowGameplayController::IsGameplayKeyboardConsumedByUi() const
{
    return IsWowUiConsumingKeyboardInput();
}
#endif

bool AWowGameplayController::IsPointerOverNativeWindow(FVector2D* OutViewportPixel, bool bUseLiveSlateCursor) const
{
	if (OutViewportPixel) *OutViewportPixel = FVector2D(-1, -1);
	const auto Viewport = GetWowGameViewportWidget();
	int32 Width = 0, Height = 0;
	GetViewportSize(Width, Height);
	if (!Viewport || !FSlateApplication::IsInitialized() || Width <= 0 || Height <= 0) return false;

	const auto& Geometry = Viewport->GetCachedGeometry();
	const FVector2D LocalSize = Geometry.GetLocalSize();
	if (LocalSize.GetMin() <= 0) return false;
	const FVector2D ViewportSize(Width, Height);
	FVector2D Pixel, Desktop;
	if (bUseLiveSlateCursor && !GameplayProbePointer.IsSet())
	{
		// Native controls receive mouse moves even when the scene viewport does not.
		Desktop = FSlateApplication::Get().GetCursorPos();
		Pixel = Geometry.AbsoluteToLocal(Desktop) / LocalSize * ViewportSize;
	}
	else
	{
		// Input delivered to the game must hit-test the pixel of that viewport event.
		// The pointer may have moved again by the time the gameplay binding executes.
		if (GameplayProbePointer.IsSet()) Pixel = *GameplayProbePointer;
		else
		{
			float X, Y;
			if (!GetMousePosition(X, Y)) return false;
			Pixel = FVector2D(X, Y);
		}
		Desktop = Geometry.GetAbsolutePositionAtCoordinates(Pixel / ViewportSize);
	}
	if (!Geometry.IsUnderLocation(Desktop)) return false;
	if (OutViewportPixel) *OutViewportPixel = Pixel;
	const bool OverNative = (GameUI && GameUI->IsPointerOverWindow(Desktop)) || (UIManager && UIManager->IsPointerOverWindow(Desktop));
	const auto* Frames = UIManager ? UIManager->GetFrameManager() : nullptr;
	return OverNative && (!Frames || !Frames->IsPointerOverFrameAboveNativeWindows(Pixel.X, Pixel.Y));
}

int64 AWowGameplayController::GetUiFrameUnderCursor() const
{
	if (!UIManager || !UIManager->GetFrameManager())
	{
		return -1;
	}

	FVector2D Pointer;
	if (IsPointerOverNativeWindow(&Pointer) || Pointer.X < 0 || Pointer.Y < 0) return -1;
	return UIManager->GetFrameManager()->HitTestFrames(Pointer.X, Pointer.Y);
}

bool AWowGameplayController::HandleUiMousePress(const FString& Button, int64& PressedFrameHandle, bool bAllowDragDrop)
{
	PressedFrameHandle = -1;

	if (!UIManager || !UIManager->GetFrameManager())
	{
		return false;
	}

	const int64 HitFrame = GetUiFrameUnderCursor();
	if (HitFrame < 0)
	{
		return false;
	}

	FWowFrameManager* FrameManager = UIManager->GetFrameManager();
	if (bAllowDragDrop && ConnectionManager && ConnectionManager->HasCursorPayload()
		&& FrameManager->DispatchReceiveDrag(HitFrame))
	{
		return true;
	}

	PressedFrameHandle = HitFrame;
	if(bAllowDragDrop) { float X=0,Y=0; GetMousePosition(X,Y); UiDragOrigin=FVector2D(X,Y); bDraggingUi=false; }
	FrameManager->DispatchMouseDown(HitFrame, Button);
	if (FrameManager->IsFrameClickRegistered(HitFrame, Button, true))
	{
		FrameManager->DispatchClick(HitFrame, Button, true);
	}

	return true;
}

bool AWowGameplayController::HandleUiMouseRelease(const FString& Button, int64& PressedFrameHandle)
{
	if (!UIManager || !UIManager->GetFrameManager())
	{
		PressedFrameHandle = -1;
		return false;
	}

	if (PressedFrameHandle < 0)
	{
		return false;
	}

	FWowFrameManager* FrameManager = UIManager->GetFrameManager();
	const int64 ReleasedFrameHandle = PressedFrameHandle;
	PressedFrameHandle = -1;

	FrameManager->DispatchMouseUp(ReleasedFrameHandle, Button);
	if(Button==TEXT("LeftButton") && bDraggingUi)
	{
		bDraggingUi=false;
		FVector2D Pointer;
		if (!IsPointerOverNativeWindow(&Pointer))
		{
			const int64 Destination = FrameManager->HitTestFrames(Pointer.X, Pointer.Y);
			if (Destination >= 0) FrameManager->DispatchReceiveDrag(Destination);
			else if (ConnectionManager && !RequestCursorItemDeletion()) ConnectionManager->DropActionCursor();
		}
		FrameManager->DispatchDragStop(ReleasedFrameHandle,Button);
		return true;
	}
	if (FrameManager->IsFrameClickRegistered(ReleasedFrameHandle, Button, false)
		&& GetUiFrameUnderCursor() == ReleasedFrameHandle)
	{
		FrameManager->DispatchClick(ReleasedFrameHandle, Button, false);
	}

	return true;
}

void AWowGameplayController::OnLeftClick()
{
    LeftWorldPress={};
	if (IsPointerOverNativeWindow()) return;
	if (HandleUiMousePress(TEXT("LeftButton"), PressedLeftMouseFrameHandle, true))
	{
		return; // Don't target through UI
	}

    if(ConnectionManager && ConnectionManager->HasPendingGroundSpell())
    {
        FVector2D Pointer;
        FHitResult Floor;
        if (GetWorldPointer(Pointer) && TraceGroundSpellSurface(Pointer, Floor))
        {
            ConnectionManager->PlaceGroundSpell(FWowCoordinate::UEToWow(Floor.ImpactPoint));
        }
        return;
    }
    if(RequestCursorItemDeletion()) return;
    BeginWorldMousePress(false);
}

void AWowGameplayController::OnLeftClickReleased()
{
    if(HandleUiMouseRelease(TEXT("LeftButton"), PressedLeftMouseFrameHandle)) {LeftWorldPress={};return;}
    FinishWorldMousePress(false);
}

bool AWowGameplayController::GetWorldPointer(FVector2D& Position) const
{
    if(GameplayProbePointer.IsSet()) {Position=*GameplayProbePointer;return true;}
    float X=0,Y=0;
    if(!GetMousePosition(X,Y)) return false;
    Position=FVector2D(X,Y);return true;
}

void AWowGameplayController::BeginWorldMousePress(bool RightButton)
{
    auto& Press=RightButton?RightWorldPress:LeftWorldPress;
    FVector2D Position;
    if(!GetWorldPointer(Position)) return;
    Press.Active=true;Press.Position=Position;Press.ViewRotation=GetControlRotation();
    Press.Guid=GetWorldUnitAtScreen(Position.X,Position.Y);
    auto& Other=RightButton?LeftWorldPress:RightWorldPress;
    // A two-button movement/camera gesture must not also select or interact.
    if(Other.Active) Press.Dragged=Other.Dragged=true;
}

void AWowGameplayController::UpdateWorldMousePress(FWorldMousePress& Press,const FVector2D& Position)
{
    if(Press.Active && (FVector2D::DistSquared(Press.Position,Position)>25 ||
        !Press.ViewRotation.Equals(GetControlRotation(),.1f))) Press.Dragged=true;
}

void AWowGameplayController::FinishWorldMousePress(bool RightButton)
{
    auto& Press=RightButton?RightWorldPress:LeftWorldPress;
    FVector2D Position;
    const bool HasPointer=GetWorldPointer(Position);
    if(HasPointer) UpdateWorldMousePress(Press,Position);
    const auto Released=Press;Press={};
    if(!Released.Active || Released.Dragged || !HasPointer || IsPointerOverNativeWindow() || GetUiFrameUnderCursor()>=0) return;
    if (ConnectionManager && ConnectionManager->HasPendingWorldItemSpell() &&
        Released.Guid != GetWorldUnitAtScreen(Position.X, Position.Y)) return;
    ApplyWorldClick(Released.Guid,RightButton,!UIManager || UIManager->ShouldDeselectOnClick());
}

void AWowGameplayController::ApplyWorldClick(uint64 Picked,bool RightButton,bool DeselectOnEmpty)
{
    PendingKeyUse.Reset();
    if(!ConnectionManager) return;
    if (ConnectionManager->HasPendingFriendlySpell())
    {
        if (RightButton) ConnectionManager->CancelFriendlySpell();
        else ConnectionManager->TargetFriendlySpell(Picked);
        return;
    }
    if (ConnectionManager->HasPendingWorldItemSpell())
    {
        if (CanTargetGameObjectWithItem(Picked)) ConnectionManager->TargetWorldItemSpell(Picked);
        return;
    }
    if(!Picked)
    {
        // Original terrain clicks only deselect for the left button and when
        // deselectOnClick is enabled. An empty right click never acts on the old target.
        if(RightButton || !DeselectOnEmpty) return;
        if(TargetGuid) SetTarget(0);
        return;
    }
    const auto* Entity=ConnectionManager->PacketHandler.EntityManager.Find(Picked);
    if(Entity && Entity->IsGameObject())
    {
        if(RightButton) InteractWithGameObject(*Entity);
        return;
    }
    if(!ConnectionManager->PacketHandler.FindUiUnit(Picked)) return;
    if(Picked!=TargetGuid) SetTarget(Picked);
    if(RightButton) InteractWithTarget();
}

bool AWowGameplayController::RequestCursorItemDeletion()
{
    if(ConnectionManager && ConnectionManager->HasCursorMerchantPayload()) { ConnectionManager->ClearCursorPayload(); return true; }
    const auto* Item=ConnectionManager?ConnectionManager->GetCursorItem():nullptr;
    auto* Events = UIManager ? UIManager->GetEventSystem() : nullptr;
    if (!Item || !Events) return false;

    const auto* Template = ConnectionManager->PacketHandler.ItemTemplates.Find(Item->Entry);
    if (!Template)
    {
        ConnectionManager->RequestItemTemplate(Item->Entry);
        return true;
    }

    if (ConnectionManager->IsCursorItemDestroyProtected())
    {
        const FString Text = Events->ResolveText(TEXT("ERR_ITEM_CANT_BE_DESTROYED"));
        Events->FireEvent(TEXT("UI_ERROR_MESSAGE"), {Text});
        return true;
    }

    Events->FireEventStringNumber(TEXT("DELETE_ITEM_CONFIRM"), Template->Name, Template->Quality);
    return true;
}

void AWowGameplayController::TryTargetUnderCursor()
{
	if (!ConnectionManager) return;

	float MouseX, MouseY;
	if (GameplayProbePointer.IsSet())
	{
		MouseX = GameplayProbePointer->X;
		MouseY = GameplayProbePointer->Y;
	}
	else if (!GetMousePosition(MouseX, MouseY)) return;
	TryTargetAtScreen(MouseX, MouseY);
}

uint64 AWowGameplayController::GetWorldUnitAtScreen(float MouseX, float MouseY) const
{
	FVector Origin, Direction;
	if (!DeprojectScreenPositionToWorld(MouseX, MouseY, Origin, Direction)) return 0;
    return TraceWorldUnit(Origin, Origin + Direction * 1000000.0, GetSelectionToIgnoreForCameraPick());
}

uint64 AWowGameplayController::TraceWorldUnit(const FVector& Start, const FVector& End,
    const UBoxComponent* IgnoredCameraSelection) const
{
	// Movement passes through units. The visibility channel sees both their
	// selection shapes and the nearest occluding wall or terrain in one query.
	FHitResult Hit;
	FCollisionQueryParams Query(SCENE_QUERY_STAT(WowPickUnit), false, GetPawn());
    if (IgnoredCameraSelection) Query.AddIgnoredComponent(IgnoredCameraSelection);
    if (!GetWorld()) return 0;
    if (const uint64 PosedGuid = TracePosedGameObjects(Start, End, Query, Hit)) return PosedGuid;
	if (Hit.bBlockingHit && Hit.GetComponent() && (Hit.GetComponent()->GetCollisionObjectType() == ECC_Pawn
            || Hit.GetComponent()->ComponentHasTag(TEXT("WowGameObjectWmoSelection"))))
	{
        // A large interactive prop can enclose the selection box of a smaller
        // control (a plaque on a monument, a lever on a door). Resolve one
        // nested hit, preserving occlusion by walls, terrain and other units.
        static const FName Selection(TEXT("GameObjectSelection"));
        if (Hit.GetComponent()->GetFName() == Selection)
        {
            Query.AddIgnoredActor(Hit.GetActor());
            FHitResult Inner;
            if (GetWorld()->LineTraceSingleByChannel(Inner, Start, End, ECC_Visibility, Query)
                && Inner.GetComponent() && Inner.GetComponent()->GetFName() == Selection
                && Hit.GetComponent()->Bounds.GetBox().IsInsideOrOn(Inner.ImpactPoint)
                && Inner.GetComponent()->Bounds.SphereRadius < Hit.GetComponent()->Bounds.SphereRadius)
            {
                if (const auto* Guid = SpawnedEntityActors.FindKey(Inner.GetActor())) return *Guid;
            }
        }
        if (const auto* Guid = SpawnedEntityActors.FindKey(Hit.GetActor())) return *Guid;
	}
	return 0;
}

void AWowGameplayController::TryTargetAtScreen(float MouseX, float MouseY)
{
	if (!ConnectionManager) return;
    ApplyWorldClick(GetWorldUnitAtScreen(MouseX,MouseY),false,!UIManager || UIManager->ShouldDeselectOnClick());
}

void AWowGameplayController::CacheWorldResources()
{
	if (CachedMpq && CachedAssetCache) return;

	TArray<AActor*> Found;
	UGameplayStatics::GetAllActorsOfClass(GetWorld(), AWowWorldManager::StaticClass(), Found);
	if (Found.Num() > 0)
	{
		AWowWorldManager* WM = Cast<AWowWorldManager>(Found[0]);
		if (WM)
		{
			CachedMpq = WM->GetMpqManager();
			CachedAssetCache = WM->GetAssetCache();

			// Initialize audio system
			InitializeAudioSystem(WM);
		}
	}
}

void AWowGameplayController::OnEntityCreated(const FWowEntity& Entity)
{
	if (!ConnectionManager) return;
	if (Entity.IsUnit()) RefreshPetPower(Entity.Guid, true);
	// TargetUnit can select an already named player just before its create update.
	// Refresh the stock target frame without sending another selection request.
	if (Entity.IsUnit() && Entity.Guid && Entity.Guid == uint64(ConnectionManager->GetTargetGuid()))
	{
		FireUIEvent(TEXT("PLAYER_TARGET_CHANGED"));
	}

	// Handle local player differently - apply character model to existing pawn
	if (Entity.Guid == ConnectionManager->PacketHandler.EntityManager.LocalPlayerGuid)
	{
		if (bAwaitingTransportWorldSpawn)
		{
			bAwaitingTransportWorldSpawn = false;
			bHasDeferredSpawn = true;
			DeferredSpawnPos = FWowCoordinate::WowToUE(Entity.Movement.Position);
			DeferredSpawnOrientation = Entity.Movement.Orientation;
		}
		SetupLocalPlayerCharacterModel(Entity);
		return;
	}

	// Query names for newly created entities
	if (Entity.IsPlayer())
	{
		// Check if we already have the name
		if (!ConnectionManager->PacketHandler.PlayerNameCache.Contains(Entity.Guid))
		{
			ConnectionManager->SendNameQuery(Entity.Guid);
		}
	}
	else if (Entity.IsUnit() && Entity.Entry > 0)
	{
		// Items and game objects have their own template namespaces.
		if (!ConnectionManager->PacketHandler.CreatureNameCache.Contains(Entity.Entry))
		{
			ConnectionManager->SendCreatureQuery(Entity.Entry, Entity.Guid);
		}
	}

	if (Entity.IsGameObject())
	{
		SyncGameObjectVisual(static_cast<const FWowGameObjectEntity&>(Entity));
		return;
	}

	// Only spawn models for units and players
	if (!Entity.IsUnit() && !Entity.IsPlayer()) return;

	RemotePlayerSpawnFloorOffsets.Remove(Entity.Guid);
	if (Entity.IsPlayer())
	{
		ObserveRemotePlayerAppearance(Entity);
		return;
	}
	if (!SpawnedEntityActors.Contains(Entity.Guid)) SpawnEntityModel(Entity);
}

void AWowGameplayController::HandleTargetDeath(const FWowEntity& Unit)
{
    const uint64 Guid = Unit.Guid;
    bool bAlreadyHandled = false;
    TargetDeathGuids.Add(Guid, &bAlreadyHandled);
    if (bAlreadyHandled || !ConnectionManager || uint64(ConnectionManager->GetTargetGuid()) != Guid) return;

    const uint32 DynamicFlags = Unit.GetField(UnitField::DYNAMIC_FLAGS);
    const bool bMember = ConnectionManager->PacketHandler.IsGroupMemberOrPet(Guid);
    const bool bKeepTarget = (DynamicFlags & WowDynFlags::DEAD) && bMember;
    UE_LOG(LogWowGameplay, Log, TEXT("Target death flags=0x%08x memberOrPet=%d keep=%d"),
        DynamicFlags, bMember, bKeepTarget);
    ConnectionManager->CancelAutoRepeat();
    // Stopping the repeat publishes a Lua event that can change selection.
    if (!bKeepTarget && ConnectionManager && uint64(ConnectionManager->GetTargetGuid()) == Guid)
        SetTarget(0);
}

void AWowGameplayController::OnEntityDeath(uint64 Guid)
{
	UE_LOG(LogWowGameplay, Log, TEXT("Entity %llu died"), Guid);

	// Prevent double-death
	if (DeadEntityGuids.Contains(Guid)) return;

	// Track as dead/lootable
	DeadEntityGuids.Add(Guid);

    if (ConnectionManager)
        if (const auto* Unit = ConnectionManager->PacketHandler.EntityManager.Find(Guid); Unit && Unit->IsUnit())
            HandleTargetDeath(*Unit);

	// Stop any active spline movement — dead entities don't walk
	if (ConnectionManager)
	{
		FWowEntity* Entity = ConnectionManager->PacketHandler.EntityManager.Find(Guid);
		if (Entity)
		{
			Entity->Movement.bHasActiveSpline = false;
			Entity->Movement.SplineWaypoints.Empty();
			Entity->Movement.MoveFlags = 0;
            if(const auto* Actor=SpawnedEntityActors.Find(Guid); Actor && IsValid(*Actor) && Entity->Movement.Position!=FVector::ZeroVector)
            {
                FVector Feet=FWowCoordinate::WowToUE(Entity->Movement.Position); Feet.Z+=NpcGroundOffsets.FindRef(Guid);
                if(!Feet.ContainsNaN()) (*Actor)->SetActorLocation(Feet);
            }
		}
	}

	// Play death animation on the actor
	TObjectPtr<AActor>* ActorPtr = SpawnedEntityActors.Find(Guid);
	if (ActorPtr && *ActorPtr)
	{
		UWowAnimationController* AnimController = FWowCharacterBuilder::GetAnimationController(*ActorPtr);
		if (AnimController)
		{
			AnimController->UpdateDeathPose();
		}
	}

	// Stop auto-attack if we were attacking this entity
	if (bIsAutoAttacking && AutoAttackTargetGuid == Guid)
	{
		StopAutoAttack();
	}

	// Death is still an update to a server-owned entity. Keep it alive for the
	// current update broadcast, later loot/flag updates and eventual resurrection.
	// Only server destroy/out-of-range packets remove it from the entity manager.

	// Corpse lifetime belongs to the server; a local timeout can hide loot
    // prematurely or destroy a later resurrection of the same GUID.
}

void AWowGameplayController::OnEntityDestroyed(uint64 Guid)
{
    if (Guid == AutoFollowGuid) CancelAutoFollow();
    if (Guid && Guid == ControlledUnitGuid) ClearControlledUnitMovement(false);
    if (PendingKeyUse && (PendingKeyUse->Object == Guid || PendingKeyUse->Key == Guid)) PendingKeyUse.Reset();
    DialogEmoteQueues.Remove(Guid);
    ClearMountedActor(Guid);
    AppliedGameObjectDespawnRevisions.Remove(Guid);
    AppliedFishingAnimationRevisions.Remove(Guid);
    if (ConnectionManager && ConnectionManager->PacketHandler.Stable.Guid == Guid)
        ConnectionManager->PacketHandler.CloseStable();
    if (ConnectionManager && ConnectionManager->PacketHandler.Trainer.Guid==Guid)
        ConnectionManager->PacketHandler.CloseTrainer();
    if (ConnectionManager && (ConnectionManager->PacketHandler.Auction.Guid == Guid ||
        ConnectionManager->PacketHandler.Auction.RequestedGuid == Guid)) ConnectionManager->PacketHandler.CloseAuctionHouse();
    ClearRemotePlayerItemWaiters(Guid);
    RemotePlayerModels.Remove(Guid);
    DirtyRemotePlayerModels.Remove(Guid);
	RenderedCreatureDisplays.Remove(Guid);
	ClearWorldHandEquipment(Guid);
    StopAuthoredCastEffects(Guid,0,0); LastVisualLaunches.Remove(Guid);
	NpcGroundOffsets.Remove(Guid);
	NpcReferenceFeet.Remove(Guid);
    RemotePlayerSpawnFloorOffsets.Remove(Guid);
    DeadEntityGuids.Remove(Guid);
    TargetDeathGuids.Remove(Guid);

	TObjectPtr<AActor>* ActorPtr = SpawnedEntityActors.Find(Guid);
	if (ActorPtr && *ActorPtr)
	{
		if (ActorPtr->Get() == HoveredGameObject.Get()) UpdateGameObjectHover(0);
		TransportSurfaceGuids.Remove(TWeakObjectPtr<AActor>(ActorPtr->Get()));
		ClearSpellImpacts(ActorPtr->Get());
		if (!RetireGameObjectVisual(*ActorPtr->Get())) (*ActorPtr)->Destroy();
		UE_LOG(LogWowGameplay, Log, TEXT("Destroyed entity model for GUID %llu"), Guid);
	}
	SpawnedEntityActors.Remove(Guid);
    PosedGameObjectSelections.Remove(Guid);
	TransportPlayback.Remove(Guid);

	// Discard the overhead state along with its actor.
	UnitOverheads.Remove(Guid);

	// Clean up target highlight if this was our target
	if (TargetGuid == Guid)
	{
		if (TargetHighlightCircle)
		{
			TargetHighlightCircle->DestroyComponent();
			TargetHighlightCircle = nullptr;
		}
        if(!ConnectionManager || !ConnectionManager->PacketHandler.FindUiUnit(Guid)) SetTarget(0);
	}
    if (ConnectionManager) ConnectionManager->ForgetSelectionHistory(Guid);

    if (ConnectionManager && ConnectionManager->PacketHandler.EntityManager.GetLocalPetGuid() == Guid)
    {
        // The entity is already gone, even if the owner update has not arrived.
        RefreshPetPower(Guid);
        FireUIEvent(TEXT("UNIT_PET"), {TEXT("player")});
    }
}

void AWowGameplayController::SpawnEntityModel(const FWowEntity& Entity)
{
	CacheWorldResources();
	if (!CachedMpq || !CachedAssetCache) return;

	UWorld* World = GetWorld();
	if (!World) return;

	// Convert entity position to UE coordinates
	FVector UEPos = FVector::ZeroVector;
	if (Entity.Movement.Position != FVector::ZeroVector)
	{
		UEPos = FWowCoordinate::WowToUE(Entity.Movement.Position);
	}
	// Guard against NaN from bad server data
	if (UEPos.ContainsNaN()) UEPos = FVector::ZeroVector;

	float OriDeg = FMath::IsFinite(Entity.Movement.Orientation) ? Entity.Movement.Orientation : 0.0f;
	FRotator Rot(0.0f, -FMath::RadiansToDegrees(OriDeg), 0.0f);

    const uint32 DisplayId = Entity.GetDisplayId() ? Entity.GetDisplayId() : Entity.GetNativeDisplayId();
    if (!DisplayId) return;

    auto* SpawnedActor = FWowCharacterBuilder::SpawnCreatureByDisplayId(
        World, CachedMpq, CachedAssetCache, DisplayId, UEPos, Rot);
    UE_LOG(LogWowGameplay, Log, TEXT("Spawned creature model: GUID=%llu DisplayId=%d at %s"),
        Entity.Guid, DisplayId, *UEPos.ToString());
    InstallEntityModel(Entity, SpawnedActor);
}

void AWowGameplayController::InstallEntityModel(const FWowEntity& Entity, AActor* SpawnedActor)
{
	if (SpawnedActor)
	{
		AActor* Previous = SpawnedEntityActors.FindRef(Entity.Guid);
		if (IsValid(Previous))
		{
			// A transform changes the body of the existing server unit. Keep its
			// interpolated position, facing, target and combat state.
			SpawnedActor->SetActorLocationAndRotation(Previous->GetActorLocation(), Previous->GetActorQuat());
			ClearWorldHandEquipment(Entity.Guid);
            if (Entity.IsPlayer())
            {
                ClearMountedActor(Entity.Guid);
                ClearVehicleRiderPresentation(Entity.Guid);
            }
			UnitOverheads.Remove(Entity.Guid);
			NpcReferenceFeet.Remove(Entity.Guid);
			NpcGroundOffsets.Remove(Entity.Guid);
			if (NpcCaptureTarget.Get() == Previous) NpcCaptureTarget = SpawnedActor;
		}
		if (!Entity.IsPlayer())
			RenderedCreatureDisplays.Add(Entity.Guid, Entity.GetDisplayId() ? Entity.GetDisplayId() : Entity.GetNativeDisplayId());
		ApplyUnitScale(SpawnedActor, Entity);
		// Tag actor with GUID for targeting
		SpawnedActor->Tags.Add(FName(*FString::Printf(TEXT("%llu"), Entity.Guid)));
		if (Entity.IsPlayer() && !IsValid(Previous))
			UE_LOG(LogWowGameplay, Log, TEXT("Spawned player model: GUID=%llu Race=%d Gender=%d at %s"),
				Entity.Guid, Entity.GetFieldByte(UnitField::BYTES_0, 0), WowLocalPlayerModel::NativeGender(Entity, {}),
				*SpawnedActor->GetActorLocation().ToString());
		SpawnedEntityActors.Add(Entity.Guid, SpawnedActor);
		UpdateWorldHandEquipment(Entity, SpawnedActor);

		// Runtime M2 meshes have no physics asset. Size a query-only box to
		// the rendered body in mesh space so scale and orientation follow it.
		if (auto* Body = FindObjectFast<UMeshComponent>(SpawnedActor, TEXT("CharacterMesh")))
		{
			FBox Bounds(ForceInit);
			if (auto* Skeletal = Cast<USkeletalMeshComponent>(Body))
			{
				auto* Mesh = Skeletal->GetSkeletalMeshAsset();
				const auto* Render = Mesh ? Mesh->GetResourceForRendering() : nullptr;
				if (Render && !Render->LODRenderData.IsEmpty())
				{
					const auto& Vertices = Render->LODRenderData[0].StaticVertexBuffers.PositionVertexBuffer;
					if (Vertices.GetVertexData())
						for (uint32 I = 0; I < Vertices.GetNumVertices(); ++I)
							Bounds += FVector(Vertices.VertexPosition(I));
				}
				// Grounding uses the same reference-pose feet for this NPC.
				if (Bounds.IsValid && !Entity.IsPlayer())
					NpcReferenceFeet.Add(Entity.Guid, Bounds.Min.Z * Body->GetComponentScale().Z + Body->GetRelativeLocation().Z * SpawnedActor->GetActorScale3D().Z);
			}
			if (!Bounds.IsValid) Bounds = Body->GetLocalBounds().GetBox();

			auto* Selection = NewObject<UBoxComponent>(SpawnedActor, TEXT("UnitSelection"));
            if (Entity.IsPlayer()) Selection->ComponentTags.Add(TEXT("WowRemotePlayerSelection"));
			Selection->SetupAttachment(Body);
			Selection->SetBoxExtent(Bounds.GetExtent());
			Selection->SetRelativeLocation(Bounds.GetCenter());
			Selection->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
			Selection->SetCollisionObjectType(ECC_Pawn);
			Selection->SetCollisionResponseToAllChannels(ECR_Ignore);
			Selection->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
			Selection->SetGenerateOverlapEvents(false);
			Selection->RegisterComponent();
		}
		if (IsValid(Previous))
		{
			if (Entity.Guid == TargetGuid) UpdateTargetHighlight();
			if (DeadEntityGuids.Contains(Entity.Guid))
			{
				if (auto* Animation = FWowCharacterBuilder::GetAnimationController(SpawnedActor))
					Animation->UpdateDeathPose();
			}
			// Aura and channel components belong to the old mesh. The next
			// visual update recreates active kits on the replacement's bones.
			for (auto It = PersistentSpellEffects.CreateIterator(); It; ++It)
				if (It.Value().Unit == Entity.Guid) It.RemoveCurrent();
			if (const auto* Cast = ConnectionManager->PacketHandler.Casts.Find(Entity.Guid); Cast && !Cast->Channel)
				StartAuthoredCastEffects(Entity.Guid, Cast->Spell);
			TransferSpellImpacts(Previous, SpawnedActor);
			Previous->Destroy();
		}
	}
}

void AWowGameplayController::ClearWorldHandEquipment(uint64 Guid)
{
    FWorldHandEquipment Equipment;
    if (!WorldHandEquipment.RemoveAndCopyValue(Guid, Equipment)) return;
    for (auto& Visual : Equipment.Visuals) Visual.Reset();
    for (auto& Trail : Equipment.Trails) if (auto* Component = Trail.Get()) Component->DestroyComponent();
    for (const auto& Slot : Equipment.Slots)
        if (USceneComponent* Component = Slot.Component.Get()) Component->DestroyComponent();
}

void AWowGameplayController::UpdateWorldHandEquipment(const FWowEntity& Entity, AActor* Actor, bool bLocalPlayer)
{
    if (!Entity.IsUnit() || !IsValid(Actor) || !CachedMpq || !CachedAssetCache || !ConnectionManager) return;

    uint32 Entries[3];
    for (uint8 Slot = 0; Slot < UE_ARRAY_COUNT(Entries); ++Slot)
    {
        Entries[Slot] = Entity.IsPlayer()
            ? WowVisibleEquipment::GetEntry(Entity, PlayerField::EQUIPMENT_SLOT_MAINHAND + Slot)
            : Entity.GetField(UnitField::VIRTUAL_ITEM_SLOT_ID + Slot);
    }
    if (!(Entries[0] || Entries[1] || Entries[2]))
    {
        ClearWorldHandEquipment(Entity.Guid);
        return;
    }

    const auto* LocalPawn = bLocalPlayer ? Cast<AWowPlayerCharacter>(Actor) : nullptr;
    auto* Mesh = LocalPawn ? LocalPawn->GetMesh() : Actor->FindComponentByClass<USkeletalMeshComponent>();
    const auto* Animation = LocalPawn ? LocalPawn->AnimationController.Get() : FWowCharacterBuilder::GetAnimationController(Actor);
    const auto Model = Animation ? Animation->GetRuntimeModel() : nullptr;
    if (!Mesh || !Model) return;

    if (const auto* Previous = WorldHandEquipment.Find(Entity.Guid); Previous && Previous->Mesh.Get() != Mesh)
        ClearWorldHandEquipment(Entity.Guid);
    auto& Equipment = WorldHandEquipment.FindOrAdd(Entity.Guid);
    Equipment.Mesh = Mesh;

    uint8 SheathState = static_cast<const FWowUnitEntity&>(Entity).GetSheathState();
    // The local attack input starts melee before any server sheath update arrives.
    if (bLocalPlayer && bIsAutoAttacking && SheathState == 0) SheathState = 1;

    const auto& ItemDbc = FDbcStore::Get().ItemUi();
    for (uint8 Slot = 0; Slot < UE_ARRAY_COUNT(Entries); ++Slot)
    {
        const auto* DbcItem = ItemDbc.ItemModel(Entries[Slot]);
        const auto* ServerItem = Entity.IsPlayer() ? ConnectionManager->PacketHandler.ItemTemplates.Find(Entries[Slot]) : nullptr;
        const uint32 DisplayId = ServerItem ? ServerItem->DisplayId : DbcItem ? DbcItem->DisplayId : 0;
        const uint32 InventoryType = ServerItem ? ServerItem->InventoryType : DbcItem ? DbcItem->InventoryType : 0;
        const auto Attachment = FWowEquipmentManager::GetWorldHandAttachment(
            Slot, InventoryType, DbcItem ? DbcItem->Sheath : 0, SheathState);
        const bool bBarberShield = bLocalPlayer && Slot == 1 && InventoryType == 14 && IsBarberPreviewFor(Entity);
        FWowEquipmentManager::UpdateWorldHandSlot(CachedMpq, CachedAssetCache, Mesh, *Model,
            Equipment.Slots[Slot], bBarberShield ? 0 : DisplayId, Attachment);
        const uint32 Enchantments = Entity.IsPlayer()
            ? Entity.GetField(PlayerField::VISIBLE_ITEM_BASE + 2 * (PlayerField::EQUIPMENT_SLOT_MAINHAND + Slot) + 1) : 0;
        UpdateHandItemVisual(Equipment.Visuals[Slot], Equipment.Slots[Slot], Enchantments);
    }
}

void AWowGameplayController::UpdateEntityFacing(const FWowEntity& Entity, AActor* Actor) const
{
    // A GameObject owns its full model transform. A later values update must
    // not replace it with a unit's yaw and turn the collision mesh sideways.
    if (!Entity.IsUnit() || !IsValid(Actor) || !ConnectionManager) return;
    const auto& Movement=Entity.Movement;
    float Yaw=-FMath::RadiansToDegrees(FMath::IsFinite(Movement.Orientation)?Movement.Orientation:0.f);
    // CGUnit_C::UpdateSmoothFacing follows UNIT_FIELD_TARGET for a standing,
    // stationary NPC. This is render facing, not a new server movement angle.
    const bool CanTrack=Entity.IsUnit() && !Entity.IsPlayer() && !Movement.bHasActiveSpline
        && !(Movement.MoveFlags&0xF) && !Movement.TransportGuid && !Entity.VehicleId
        && !DeadEntityGuids.Contains(Entity.Guid) && (Entity.GetMaxHealth()==0 || Entity.GetHealth()>0)
        && Entity.GetFieldByte(UnitField::BYTES_1,0)==0
        && !(Entity.GetField(UnitField::FLAGS)&(0x00040000|0x01000000)) // stunned / possessed
        && !(Entity.GetField(UnitField::FLAGS_2)&0x00008000) // cannot turn
        && !Entity.GetField(UnitField::NPC_EMOTESTATE) && !Entity.GetField(UnitField::CHANNEL_SPELL);
    if (CanTrack)
    {
        const auto& Handler=ConnectionManager->PacketHandler;
        const auto* Cast=Handler.Casts.Find(Entity.Guid);
        const auto* Spell=Cast?FDbcStore::Get().Spells().GetById(Cast->Spell):nullptr;
        const bool CannotTurnWhileCasting=Spell && (Spell->AttributesEx5&0x00080000);
        const uint64 FacingGuid=Entity.GetField64(UnitField::TARGET);
        const auto* Target=Handler.EntityManager.Find(FacingGuid);
        if (!CannotTurnWhileCasting && Target && Target->IsUnit() && FacingGuid!=Entity.Guid)
        {
            const AActor* TargetActor=FacingGuid==Handler.EntityManager.LocalPlayerGuid
                ? GetPawn() : SpawnedEntityActors.FindRef(FacingGuid).Get();
            const FVector TargetPosition=IsValid(TargetActor)?TargetActor->GetActorLocation():FWowCoordinate::WowToUE(Target->Movement.Position);
            const FVector Direction=TargetPosition-Actor->GetActorLocation();
            if (!Direction.ContainsNaN() && Direction.SizeSquared2D()>UE_SMALL_NUMBER)
                Yaw=FMath::RadiansToDegrees(FMath::Atan2(Direction.Y,Direction.X));
        }
    }
    Actor->SetActorRotation(FRotator(0,Yaw,0));
}

FVector AWowGameplayController::ResolveRemotePlayerSpawnPosition(const FWowEntity& Entity, const FVector& Position)
{
    const auto& Move = Entity.Movement;
    if (!Move.bPositionFromCreate || Position.IsZero() || Position.ContainsNaN()) return Position;

    using namespace WowMovementFlags;
    constexpr uint32 NonGrounded = FALLING | FALLING_FAR | WATER_WALK | SAFE_FALL | SPLINE_ELEVATION;
    // Walking into visibility already has a meaningful path. A stationary create can still contain
    // the realm's saved feet height while the joining client loads its collision and finds the floor.
    if (Entity.GetFieldByte(UnitField::BYTES_1, 0) != WowStandState::STAND ||
        !UsesRemoteFootMovement(Entity, ControlledUnitGuid) ||
        (Move.MoveFlags & (NonGrounded | WowLocalMovement::HorizontalMask)))
    {
        RemotePlayerSpawnFloorOffsets.Add(Entity.Guid, 0.0);
        return Position;
    }
    if (const double* Offset = RemotePlayerSpawnFloorOffsets.Find(Entity.Guid))
        return Position + FVector(0, 0, *Offset);

    // The audited bank create is about 105 cm high. Search just below the peer's own Z
    // and let any immediately overlying surface veto the drop. Never use the observer's floor.
    constexpr float MaxDropCm = 125.0f;
    constexpr float NearbySurfaceAboveCm = 50.0f;
    const auto* WorldManager = Cast<AWowWorldManager>(UGameplayStatics::GetActorOfClass(this, AWowWorldManager::StaticClass()));
    if (WorldManager && WorldManager->IsGroundSupportStreamingAt(Position, MaxDropCm)) return Position;

    double Offset = 0.0;
    FHitResult Floor;
    if (FWowWorldCollision::FindFloor(GetWorld(), Position, nullptr, Floor, NearbySurfaceAboveCm, MaxDropCm) &&
        !GetTransportSurfaceGuid(Floor.GetActor()))
    {
        constexpr double FloorClearanceCm = 2.0;
        const double Drop = Position.Z - Floor.ImpactPoint.Z - FloorClearanceCm;
        if (Drop > 5.0) Offset = -Drop;
    }
    RemotePlayerSpawnFloorOffsets.Add(Entity.Guid, Offset);
    return Position + FVector(0, 0, Offset);
}

void AWowGameplayController::UpdateEntitySplineMovement(float DeltaTime)
{
	if (!ConnectionManager) return;

	// Advance routes and keep stationary NPCs facing their server-selected target.
	FWowEntityManager& EntityManager = ConnectionManager->PacketHandler.EntityManager;

	for (const auto& EntityPair : EntityManager.GetAll())
	{
		FWowEntity* EntityPtr = EntityPair.Value.Get();
		if (!EntityPtr) continue;
		FWowEntity& Entity = *EntityPtr;

		// Local routes drive the possessed character through UpdateLocalSplineMovement.
		if (Entity.Guid == EntityManager.LocalPlayerGuid) continue;

		// Skip dead entities — corpses don't move
		if (DeadEntityGuids.Contains(Entity.Guid)) continue;

        if (Entity.IsGameObject() && Entity.Movement.TransportGuid)
        {
            const auto* Surface = EntityManager.FindGameObject(Entity.Movement.TransportGuid);
            if (Surface && Surface->IsTransportSurface())
                UpdateTransportGameObject(static_cast<FWowGameObjectEntity&>(Entity), *Surface);
            continue;
        }

		const bool WasOnSpline=Entity.Movement.bHasActiveSpline && !Entity.Movement.SplineWaypoints.IsEmpty();
        if (!WasOnSpline && !Entity.IsUnit()) continue;
        const auto* Ridden = ConnectionManager->PacketHandler.GetRiddenVehicle(&Entity);
        const auto* Surface = !Ridden && Entity.Movement.TransportSeat < 0
            ? EntityManager.FindGameObject(Entity.Movement.TransportGuid) : nullptr;
        const FWowEntity* Base = Surface && Surface->IsTransportSurface() ? Surface : Ridden;
        if (WasOnSpline)
        {
            const FWowEntity* FacingTarget = EntityManager.Find(Entity.Movement.SplineFacingTarget);
            const FWowEntity* Transport = EntityManager.Find(Entity.Movement.TransportGuid);
            Entity.Movement.AdvanceSpline(DeltaTime, FacingTarget ? &FacingTarget->Movement.Position : nullptr,
                Transport ? &Transport->Movement : nullptr);
        }
        else if (Base) Entity.Movement.FollowTransport(Base->Movement);
		// Update the visual actor position
		TObjectPtr<AActor>* ActorPtr = SpawnedEntityActors.Find(Entity.Guid);
		if (ActorPtr && *ActorPtr)
		{
            if (WasOnSpline || Base || Entity.Movement.KnockbackReceivedAt>0)
            {
                const auto& Move=Entity.Movement;
                FVector Position=Move.Position;
                if (!WasOnSpline && Move.KnockbackReceivedAt>0)
                {
                    // Extrapolate the first relay briefly until the mover's regular updates arrive.
                    const double T=FMath::Clamp(FPlatformTime::Seconds()-Move.KnockbackReceivedAt,0.,0.25);
                    Position+=FVector(Move.JumpCosAngle*Move.JumpXYSpeed*T,Move.JumpSinAngle*Move.JumpXYSpeed*T,
                        -Move.JumpZSpeed*T-.5*19.291105*T*T);
                }
                FVector UEPos = FWowCoordinate::WowToUE(Position);
                UEPos.Z += NpcGroundOffsets.FindRef(Entity.Guid);
                if (UEPos.ContainsNaN()) continue; // Skip invalid positions
                (*ActorPtr)->SetActorLocation(UEPos);
            }
            else if (UsesRemoteFootMovement(Entity, ControlledUnitGuid) && Entity.Movement.Position != FVector::ZeroVector)
            {
                AActor& Actor = *ActorPtr->Get();
                const FVector Goal = ResolveRemotePlayerSpawnPosition(Entity, FWowCoordinate::WowToUE(Entity.Movement.Position));
                const FVector Current = Actor.GetActorLocation();
                if (!Goal.ContainsNaN() && !Current.Equals(Goal))
                {
                    // Settle small corrections exactly. Follow short airborne samples fast enough
                    // to show the apex even when the realm sends only a few updates per jump.
                    const bool bAirborne = (Entity.Movement.MoveFlags &
                        (WowMovementFlags::FALLING | WowMovementFlags::FALLING_FAR)) != 0;
                    const double Rate = bAirborne ? 18.0 : 10.0;
                    constexpr double CloseEnoughCm = 1.0;
                    const FVector Position = FVector::DistSquared(Current, Goal) <= FMath::Square(CloseEnoughCm)
                        ? Goal : FMath::Lerp(Current, Goal, 1.0 - FMath::Exp(-Rate * DeltaTime));
                    Actor.SetActorLocation(Position);
                }
            }
            if (Base) (*ActorPtr)->SetActorRotation(FRotator(0,-FMath::RadiansToDegrees(Entity.Movement.Orientation),0));
            else UpdateEntityFacing(Entity, ActorPtr->Get());
		}
	}
}

void AWowGameplayController::OnLocalMonsterMove(const FWowMovementInfo& Movement)
{
	auto* LocalCharacter = Cast<AWowPlayerCharacter>(GetPawn());
	if (!LocalCharacter || LocalCharacter->IsAwaitingSpiritRelease() || !bHasServerPosition ||
		bDeferSpawnTeleport || bHasDeferredSpawn || !LocalCharacter->GetActorEnableCollision()) return;

	if (Movement.bHasActiveSpline) LocalCharacter->SetServerSplineMovement(true);
	ApplyLocalSplinePose(*LocalCharacter, Movement);
	if (!Movement.bHasActiveSpline) LocalCharacter->SetServerSplineMovement(false);
}

void AWowGameplayController::OnLocalFlightPermissionChanged(bool bCanFly, FWowMovementInfo& Report)
{
	auto* LocalCharacter = Cast<AWowPlayerCharacter>(GetPawn());
	if (!LocalCharacter) return;

	const bool bWasFlying = LocalCharacter->IsPlayerFlying();
	LocalCharacter->SetFlightPermission(bCanFly);
	if (!CaptureMovementOrderPose(*LocalCharacter, Report)) return;

	if (LocalCharacter->IsPlayerFlying())
	{
		Report.MoveFlags |= WowMovementFlags::FLYING;
	}
	if (bWasFlying && !bCanFly)
	{
		Report.MoveFlags &= ~(WowMovementFlags::FLYING | WowMovementFlags::ASCENDING | WowMovementFlags::DESCENDING |
			WowMovementFlags::PITCH_UP | WowMovementFlags::PITCH_DOWN);
        const auto* Movement = CastChecked<UWowPlayerMovementComponent>(LocalCharacter->GetCharacterMovement());
        const bool bWaitingForGround = Movement->IsWaitingForTeleportGround();
        Report.MoveFlags &= ~(WowMovementFlags::FALLING | WowMovementFlags::FALLING_FAR);
        if (!bWaitingForGround) Report.MoveFlags |= WowMovementFlags::FALLING;
		Report.Pitch = 0.0f;
		Report.FallTime = 0;
		Report.JumpZSpeed = 0.0f;
		const FVector Velocity = LocalCharacter->GetVelocity();
		Report.JumpXYSpeed = Velocity.Size2D() / FWowCoordinate::SCALE;
		const FVector Direction = Velocity.GetSafeNormal2D();
		Report.JumpSinAngle = -Direction.Y;
		Report.JumpCosAngle = Direction.IsNearlyZero() ? 1.0f : Direction.X;
        if (!bWaitingForGround) MovementFallStarted = GetWorld()->GetTimeSeconds();
		MovementJumpZSpeed = 0.0f;
	}

	constexpr uint32 FlightAndFall = WowMovementFlags::CAN_FLY | WowMovementFlags::FLYING |
		WowMovementFlags::ASCENDING | WowMovementFlags::DESCENDING | WowMovementFlags::FALLING;
	LastSentMovementFlags = (LastSentMovementFlags & ~FlightAndFall) | (Report.MoveFlags & FlightAndFall);
}

void AWowGameplayController::OnLocalRootChanged(bool bRooted, FWowMovementInfo& Report)
{
	auto* LocalCharacter = Cast<AWowPlayerCharacter>(GetPawn());
	if (!LocalCharacter) return;
	if (bRooted) LocalCharacter->SetServerSplineMovement(false);
	LocalCharacter->SetServerMovementRooted(bRooted);
	if (!CaptureMovementOrderPose(*LocalCharacter, Report)) return;

	using namespace WowMovementFlags;
	if (LocalCharacter->GetCharacterMovement()->IsFalling())
		Report.MoveFlags |= FALLING;
	else
		Report.MoveFlags &= ~(FALLING | FALLING_FAR);
	LastSentMovementFlags &= ~(ROOT | PENDING_ROOT);
	LastSentMovementFlags |= LocalCharacter->GetServerRootFlags();
	if (LastSentMovementFlags & ROOT)
		LastSentMovementFlags &= ~(WowLocalMovement::HorizontalMask | ASCENDING | DESCENDING);
}

void AWowGameplayController::OnLocalCollisionHeightChanged(float Height, FWowMovementInfo& Report)
{
	if (auto* LocalCharacter = Cast<AWowPlayerCharacter>(GetPawn()))
	{
		LocalCharacter->SetServerCollisionHeight(Height);
		CaptureMovementOrderPose(*LocalCharacter, Report);
	}
}

void AWowGameplayController::OnLocalSurfaceEffectsChanged(uint32 Flags, FWowMovementInfo& Report)
{
	auto* LocalCharacter = Cast<AWowPlayerCharacter>(GetPawn());
	if (!LocalCharacter) return;
	auto* Mover = CastChecked<UWowPlayerMovementComponent>(LocalCharacter->GetCharacterMovement());
	const auto* LocalEntity = ConnectionManager->PacketHandler.EntityManager.GetLocalPlayer();
	const float Height = LocalEntity ? LocalEntity->GetFieldFloat(UnitField::HOVERHEIGHT) : 1.0f;
	const bool bWasFalling = Mover->IsFalling();
	const bool bChangedFallSpeed = ((Mover->GetSurfaceEffects() ^ Flags) & WowMovementFlags::SAFE_FALL) != 0;
	Mover->SetServerSurfaceEffects(Flags, Height > 0.0f ? Height : 1.0f);
	if (!CaptureMovementOrderPose(*LocalCharacter, Report)) return;

	using namespace WowMovementFlags;
	if (Mover->IsFalling())
	{
		Report.MoveFlags |= FALLING;
		if (!bWasFalling || bChangedFallSpeed)
		{
			Mover->ClearGroundJump();
			MovementFallStarted = GetWorld()->GetTimeSeconds();
			MovementJumpZSpeed = 0.0f;
			if (!bWasFalling)
			{
				Report.FallTime = 0;
				Report.JumpZSpeed = 0.0f;
				Report.JumpXYSpeed = Mover->Velocity.Size2D() / FWowCoordinate::SCALE;
				const FVector Direction = Mover->Velocity.GetSafeNormal2D();
				Report.JumpSinAngle = -Direction.Y;
				Report.JumpCosAngle = Direction.IsNearlyZero() ? 1.0f : Direction.X;
			}
		}
	}
	else
		Report.MoveFlags &= ~(FALLING | FALLING_FAR);
	LastSentMovementFlags = (LastSentMovementFlags & ~SurfaceEffects) | Flags;
}

bool AWowGameplayController::CaptureMovementOrderPose(const AWowPlayerCharacter& LocalCharacter, FWowMovementInfo& Report) const
{
	if (!bHasServerPosition || bDeferSpawnTeleport || bHasDeferredSpawn || !LocalCharacter.GetActorEnableCollision()) return false;
	const FVector Feet = LocalCharacter.GetActorLocation() -
		FVector(0, 0, LocalCharacter.GetCapsuleComponent()->GetScaledCapsuleHalfHeight());
	Report.Position = FWowCoordinate::UEToWow(Feet);
	Report.Orientation = -FMath::DegreesToRadians(LocalCharacter.GetActorRotation().Yaw);
	if (LocalCharacter.IsPlayerFlying()) Report.Pitch = LocalCharacter.GetPlayerFlightPitch();
	return true;
}

void AWowGameplayController::UpdateLocalSplineMovement(float DeltaTime)
{
	auto* LocalCharacter = Cast<AWowPlayerCharacter>(GetPawn());
	if (!LocalCharacter) return;

	const bool bInWorld = ConnectionManager &&
		(ConnectionManager->GetState() == EWowSessionState::WorldInGame || bOfflineUiPreview);
	auto* LocalPlayerEntity = bInWorld ? ConnectionManager->PacketHandler.EntityManager.GetLocalPlayer() : nullptr;
    auto* Handler=bInWorld ? &ConnectionManager->PacketHandler : nullptr;
    const auto* Base=Handler ? Handler->GetRiddenVehicle(LocalPlayerEntity) : nullptr;
    const auto* Seat=Base ? FDbcStore::Get().MapUi().Seat(Base->VehicleId,LocalPlayerEntity->Movement.TransportSeat) : nullptr;
    const bool HideRider=Seat && (Seat->Flags & 0x200);
    LocalCharacter->SetVehicleCamera(Base ? Base->VehicleId : 0, Base ? LocalPlayerEntity->Movement.TransportSeat : -1,
        Base ? SpawnedEntityActors.FindRef(Base->Guid).Get() : nullptr);
    const bool bUsePlayerCamera = LocalPlayerEntity && !bOfflineUiPreview && !Base &&
        Handler->GetActiveMover() == LocalPlayerEntity->Guid;
    const FMountedActor* Mount = bUsePlayerCamera && LocalPlayerEntity->GetMountDisplayId()
        ? MountedActors.Find(LocalPlayerEntity->Guid) : nullptr;
    const auto* MountAnimation = Mount && Mount->DisplayId == LocalPlayerEntity->GetMountDisplayId()
        ? FWowCharacterBuilder::GetAnimationController(Mount->Actor.Get()) : nullptr;
    LocalCharacter->UpdatePlayerCameraPivot(bUsePlayerCamera, LocalPlayerEntity ? LocalPlayerEntity->Movement.CollisionHeight : 0.f,
        DeltaTime, MountAnimation, LocalPlayerEntity && LocalPlayerEntity->IsOnTaxi());
    if (HideRider!=bVehicleHidRider)
    {
        bVehicleHidRider=HideRider;
        LocalCharacter->SetActorHiddenInGame(HideRider);
    }
    const uint64 Driver=Base && Handler->GetActiveMover()==Base->Guid && !LocalPlayerEntity->Movement.bHasActiveSpline ? Base->Guid : 0;
    if (Driver!=DrivenVehicleGuid)
    {
        DrivenVehicleGuid=Driver;
        LocalCharacter->SetRealmInputAllowed(Handler && (Driver || Handler->GetActiveMover()==Handler->EntityManager.LocalPlayerGuid));
        const auto* InputUnit=Driver ? Base : static_cast<const FWowEntity*>(LocalPlayerEntity);
        LocalCharacter->SetServerMovementRooted(InputUnit && (InputUnit->Movement.MoveFlags & WowMovementFlags::ROOT));
        if (InputUnit)
        {
            const auto& M=InputUnit->Movement;
            LocalCharacter->ApplyServerSpeeds(M.RunSpeed,M.WalkSpeed,M.RunBackSpeed,M.SwimSpeed,M.SwimBackSpeed,
                M.FlightSpeed,M.FlightBackSpeed,M.TurnRate,M.PitchRate);
        }
        LastSentMovementFlags=0;
        LastMovementPacketTime=0;
    }
    if (Base && !LocalPlayerEntity->Movement.bHasActiveSpline && bHasServerPosition && !bDeferSpawnTeleport && !bHasDeferredSpawn)
    {
        auto& Rider=LocalPlayerEntity->Movement;
        Rider.FollowTransport(Base->Movement);
        if (!Driver)
        {
            LocalCharacter->SetServerSplineMovement(true);
            ApplyLocalSplinePose(*LocalCharacter,Rider);
            return;
        }
        LocalCharacter->SetServerMovementRooted((Base->Movement.MoveFlags & WowMovementFlags::ROOT) || (Base->GetField(UnitField::FLAGS) & 4u));
        if (TObjectPtr<AActor>* Actor=SpawnedEntityActors.Find(Driver); Actor && *Actor)
        {
            FVector Position=FWowCoordinate::WowToUE(Base->Movement.Position);
            Position.Z+=NpcGroundOffsets.FindRef(Driver);
            (*Actor)->SetActorLocationAndRotation(Position,FRotator(0,-FMath::RadiansToDegrees(Base->Movement.Orientation),0));
        }
    }
	if (LocalPlayerEntity && LocalCharacter->IsAwaitingSpiritRelease() && LocalPlayerEntity->Movement.bHasActiveSpline)
	{
		LocalPlayerEntity->Movement.bHasActiveSpline = false;
		LocalPlayerEntity->Movement.SplineWaypoints.Reset();
		LocalPlayerEntity->Movement.MoveFlags &= ~(0xFu | 0x08000000u); // Horizontal movement and spline enabled.
	}
    const bool bOnTaxi = LocalPlayerEntity && LocalPlayerEntity->IsOnTaxi();
    if (bOnTaxi && LocalPlayerEntity->Movement.bHasActiveSpline &&
        (LocalPlayerEntity->Movement.SplineFlags & WowSplineFlags::Flying))
    {
        // The unit flags and monster move can arrive in either order. Keep the
        // taxi identity of this spline even if the realm dismounts us first.
        LocalPlayerEntity->Movement.bTaxiSpline = true;
    }
	if (!LocalPlayerEntity || !bHasServerPosition ||
		bDeferSpawnTeleport || bHasDeferredSpawn || !LocalCharacter->GetActorEnableCollision())
	{
		LocalCharacter->SetServerSplineMovement(false);
		return;
	}

	FWowMovementInfo& Movement = LocalPlayerEntity->Movement;
    LocalCharacter->SetServerSplineMovement(bOnTaxi || Movement.bHasActiveSpline);
    if (!Movement.bHasActiveSpline) return;
	const auto& Entities = ConnectionManager->PacketHandler.EntityManager;
	const auto* FacingTarget = Entities.Find(Movement.SplineFacingTarget);
	const auto* Transport = Entities.Find(Movement.TransportGuid);
	Movement.AdvanceSpline(DeltaTime, FacingTarget ? &FacingTarget->Movement.Position : nullptr,
		Transport ? &Transport->Movement : nullptr);
	ApplyLocalSplinePose(*LocalCharacter, Movement);
	if (!Movement.bHasActiveSpline)
	{
        LocalCharacter->SetServerSplineMovement(bOnTaxi);
        const uint32 Time = uint32(uint64(FPlatformTime::Seconds() * 1000.0));
        Handler->AcknowledgeLocalSplineDone(Movement, Time);
	}
}

void AWowGameplayController::ApplyLocalSplinePose(AWowPlayerCharacter& LocalCharacter, const FWowMovementInfo& Movement)
{
	const FVector Feet = FWowCoordinate::WowToUE(Movement.Position);
	const FVector Center = Feet + FVector(0, 0, LocalCharacter.GetCapsuleComponent()->GetScaledCapsuleHalfHeight());
	const double Yaw = -FMath::RadiansToDegrees(Movement.Orientation);
	if (Center.ContainsNaN() || !FMath::IsFinite(Yaw)) return;

	// Preserve the player's camera orbit around the pawn as the path turns.
	FRotator CameraRotation = GetControlRotation();
	CameraRotation.Yaw += FMath::FindDeltaAngleDegrees(LocalCharacter.GetActorRotation().Yaw, Yaw);
	LocalCharacter.SetActorLocationAndRotation(Center, FRotator(0, Yaw, 0), false, nullptr, ETeleportType::TeleportPhysics);
	SetControlRotation(CameraRotation);

	LastServerPosition = Feet;
	// Monster move carries a route rather than MovementInfo. Discard the previous
	// client jump before the cached pose can be used in a forced-speed ACK.
	FWowMovementInfo Report = Movement;
	Report.MoveFlags &= ~(WowMovementFlags::FALLING | WowMovementFlags::FALLING_FAR);
	Report.FallTime = 0;
	Report.JumpZSpeed = Report.JumpSinAngle = Report.JumpXYSpeed = 0.0f;
	Report.JumpCosAngle = 1.0f;
	Report.SplineWaypoints.Reset();
	ConnectionManager->PacketHandler.RememberLocalMovement(
		ConnectionManager->PacketHandler.EntityManager.LocalPlayerGuid, Report);

	if (!Movement.bHasActiveSpline)
	{
		// Resume manual packets from the server pose without replaying a pre-spline jump or position.
		LastSentPosition = Center;
		LastSentOrientation = Movement.Orientation;
		LastSentPitch = Movement.Pitch;
		LastSentMovementFlags = LocalCharacter.bIsWalking ? WowMovementFlags::WALK_MODE : 0;
		LastMovementPacketTime = FPlatformTime::Seconds();
	}
}

void AWowGameplayController::OnTeleportRequest(uint64 Guid, uint32 OrderCounter, uint32 Time, FVector Position, float Orientation)
{
	if (!ConnectionManager) return;

	const uint64 LocalGuid = ConnectionManager->PacketHandler.EntityManager.LocalPlayerGuid;

	// Only handle teleports for our local player
	if (Guid != LocalGuid)
	{
		UE_LOG(LogWowGameplay, Verbose, TEXT("Ignoring teleport for non-local entity GUID %llu"), Guid);
		return;
	}

    CancelAutoFollow();
	// Convert from WoW coordinates to UE coordinates
	PendingKeyUse.Reset();
	FVector UEPosition = FWowCoordinate::WowToUE(Position);

	// Teleport the local pawn
	APawn* LocalPawn = GetPawn();
	if (LocalPawn)
	{
		if (auto* LocalCharacter = Cast<AWowPlayerCharacter>(LocalPawn))
		{
			LocalCharacter->SetServerSplineMovement(false);
			LocalCharacter->ResetPlayerFlightPitch();
			CastChecked<UWowPlayerMovementComponent>(LocalCharacter->GetCharacterMovement())->ClearGroundJump();
		}
		FVector Center=UEPosition;
        const auto* MovingEntity = ConnectionManager->PacketHandler.EntityManager.GetLocalPlayer();
        const bool bWaitForGroundSupport = MovingEntity && !MovingEntity->IsOnTaxi() &&
            !MovingEntity->Movement.TransportGuid && !(MovingEntity->Movement.MoveFlags &
                (WowMovementFlags::ON_TRANSPORT | WowMovementFlags::SWIMMING));
		if(auto* PlayerPawn=Cast<ACharacter>(LocalPawn))
		{
			float Radius, HalfHeight;
			PlayerPawn->GetCapsuleComponent()->GetScaledCapsuleSize(Radius, HalfHeight);
            if (bWaitForGroundSupport && PlayerPawn->GetCharacterMovement()->IsMovingOnGround() &&
                !(MovingEntity->Movement.MoveFlags & WowMovementFlags::FLYING))
			{
				Center = FWowWorldCollision::ResolveGroundTeleport(GetWorld(), UEPosition, PlayerPawn, Radius, HalfHeight);
				if (Center.Z > UEPosition.Z)
					UE_LOG(LogWowGameplay, Log, TEXT("Ground teleport cleared intersecting surface by lifting %.1f cm"), Center.Z - UEPosition.Z);
			}
			Center.Z += HalfHeight;
			PlayerPawn->SetBase(nullptr); PlayerPawn->GetCharacterMovement()->StopMovementImmediately();
		}
		LocalPawn->SetActorLocation(Center, false, nullptr, ETeleportType::TeleportPhysics);
        TickTransportVisuals();
        if (auto* Movement = Cast<UWowPlayerMovementComponent>(LocalPawn->GetMovementComponent()))
        {
            Movement->CheckTeleportEnclosure(SpawnedEntityActors, bWaitForGroundSupport);
            if (Movement->IsWaitingForTeleportGround())
                LastSentMovementFlags &= ~(WowMovementFlags::FALLING | WowMovementFlags::FALLING_FAR);
        }
		const float Yaw=-FMath::RadiansToDegrees(Orientation);
		LocalPawn->SetActorRotation(FRotator(0.0f, Yaw, 0.0f));

		if (APlayerController* PC = Cast<APlayerController>(LocalPawn->GetController()))
		{
			PC->SetControlRotation(FRotator(PC->GetControlRotation().Pitch,Yaw,0.0f));
		}

		UE_LOG(LogWowGameplay, Log, TEXT("Teleported to: WoW=(%.1f,%.1f,%.1f) UE=(%.0f,%.0f,%.0f) orient=%.2f"),
			Position.X, Position.Y, Position.Z, UEPosition.X, UEPosition.Y, UEPosition.Z, Orientation);

		// Update server position tracking
		bHasServerPosition = true;
		LastServerPosition = UEPosition;
	}

	// Send acknowledgment to server
	ConnectionManager->SendTeleportAck(Guid,OrderCounter,Time);
}

void AWowGameplayController::OnMapTransfer(uint32 MapId, float X, float Y, float Z, float Orientation, uint32 TransportEntry)
{
    SetGroundSpellReticleState(EGroundSpellReticle::Hidden);
    CancelAutoFollow();
    TargetCycle = {};
    ClearControlledUnitMovement(false);
	ActiveAreaTriggerId = 0;
	LastSentMovementFlags = 0;
	LastSentPitch = 0.0f;
	if (auto* LocalCharacter = Cast<AWowPlayerCharacter>(GetPawn())) LocalCharacter->SetServerSplineMovement(false);
	UE_LOG(LogWowGameplay, Log, TEXT("Map transfer to: map=%u pos=(%.1f,%.1f,%.1f) orient=%.2f"),
		MapId, X, Y, Z, Orientation);

    auto* Lifecycle=Cast<AWowLoginController>(UGameplayStatics::GetActorOfClass(this,AWowLoginController::StaticClass()));
    if(!Lifecycle || !Lifecycle->BeginMapTransfer(MapId,FVector(X,Y,Z),Orientation,TransportEntry != 0))
    {
        UE_LOG(LogWowGameplay,Error,TEXT("Cannot load server map transfer %u"),MapId);
        if(ConnectionManager) ConnectionManager->Disconnect();
        return;
    }
    bAwaitingTransportWorldSpawn = TransportEntry != 0;
    SendWorldportAck();
}

void AWowGameplayController::SendWorldportAck()
{
	if (!ConnectionManager) return;

	// MSG_MOVE_WORLDPORT_ACK has no payload
	ConnectionManager->SendRawPacket(WowOpcode::MSG_MOVE_WORLDPORT_ACK, {});

	UE_LOG(LogWowGameplay, Log, TEXT("Sent MSG_MOVE_WORLDPORT_ACK"));
}

void AWowGameplayController::AddCombatMessage(const FString& Message, const FLinearColor& Color)
{
	// Forward to chat window (combat tab) if available, otherwise use legacy combat log
	if (ChatWindow.IsValid())
	{
		ChatWindow->AddCombatMessage(Message, Color);
	}
	else if (CombatLog.IsValid())
	{
		CombatLog->AddCombatMessage(Message, Color);
	}
}

// ── Combat System ───────────────────────────────────────────────────────

void AWowGameplayController::CastSpell(int32 SpellId)
{
	if (!ConnectionManager) return;

	// Don't cast if already casting
	if (bIsCasting)
	{
		UE_LOG(LogWowGameplay, Warning, TEXT("Already casting spell %u"), CurrentSpellId);
		return;
	}

	const uint64 ExplicitTarget = ConnectionManager->OnResolveActionTarget.IsBound()
		? ConnectionManager->OnResolveActionTarget.Execute(0) : 0;
	ConnectionManager->SendCastSpell(SpellId, static_cast<int64>(ExplicitTarget));

	UE_LOG(LogWowGameplay, Log, TEXT("Cast spell %u on target %llu"), SpellId, TargetGuid);
}

void AWowGameplayController::StartAutoAttack()
{
	if (!ConnectionManager || TargetGuid == 0) return;

	// Stop any existing auto-attack
	if (bIsAutoAttacking && AutoAttackTargetGuid != TargetGuid)
	{
		StopAutoAttack();
	}

	// Start auto-attack on new target
	if (!bIsAutoAttacking)
	{
		bIsAutoAttacking = true;
		AutoAttackTargetGuid = TargetGuid;
		ConnectionManager->SendAttackSwing(static_cast<int64>(TargetGuid));
		UE_LOG(LogWowGameplay, Log, TEXT("Started auto-attack on target %llu"), TargetGuid);

		// Get target name for combat message
		FString TargetName = TEXT("Unknown");
		const FWowEntity* TargetEntity = ConnectionManager->PacketHandler.EntityManager.Find(TargetGuid);
		if (TargetEntity)
		{
			if (TargetEntity->IsPlayer())
			{
				TargetName = FString::Printf(TEXT("Player %llu"), TargetGuid);
			}
			else if (TargetEntity->IsUnit())
			{
				TargetName = FString::Printf(TEXT("Creature %u"), TargetEntity->Entry);

				const FDbcStore& DbcStore = FDbcStore::Get();
				if (DbcStore.IsLoaded())
				{
					// Try to get creature name from DBC if available
					TargetName = FString::Printf(TEXT("Creature %u"), TargetEntity->Entry);
				}
			}
		}

		// Add combat message
		FString Message = FString::Printf(TEXT("You begin attacking %s"), *TargetName);
		AddCombatMessage(Message, FLinearColor::Red);
	}
}

void AWowGameplayController::StopAutoAttack()
{
	if (!ConnectionManager || !bIsAutoAttacking) return;

	bIsAutoAttacking = false;
	AutoAttackTargetGuid = 0;
	ConnectionManager->SendAttackStop();
	UE_LOG(LogWowGameplay, Log, TEXT("Stopped auto-attack"));
}

void AWowGameplayController::OnServerAttackStart(uint64 AttackerGuid, uint64 VictimGuid)
{
	// Server confirms attack started — sync local state
	if (ConnectionManager && AttackerGuid == ConnectionManager->PacketHandler.EntityManager.LocalPlayerGuid)
	{
		if (!bIsAutoAttacking)
		{
			bIsAutoAttacking = true;
			AutoAttackTargetGuid = VictimGuid;
			UE_LOG(LogWowGameplay, Log, TEXT("Server confirmed auto-attack on %llu"), VictimGuid);
		}
	}
}

void AWowGameplayController::OnServerAttackStop(uint64 AttackerGuid, uint64 VictimGuid)
{
	// Server tells us to stop attacking (target died, out of range, etc.)
	if (ConnectionManager && AttackerGuid == ConnectionManager->PacketHandler.EntityManager.LocalPlayerGuid)
	{
		if (bIsAutoAttacking)
		{
			bIsAutoAttacking = false;
			AutoAttackTargetGuid = 0;
			UE_LOG(LogWowGameplay, Log, TEXT("Server stopped our auto-attack on %llu"), VictimGuid);
		}
	}
}

void AWowGameplayController::OnRightClick()
{
    RightWorldPress={};
	if (IsPointerOverNativeWindow()) return;
	if (HandleUiMousePress(TEXT("RightButton"), PressedRightMouseFrameHandle, false))
	{
		return; // Don't interact through UI
	}
    if (ConnectionManager && ConnectionManager->HasCursorPetActionPayload())
    {
        ConnectionManager->ClearCursorPayload();
        return;
    }
    BeginWorldMousePress(true);
}

void AWowGameplayController::InteractWithTarget()
{

	UE_LOG(LogWowGameplay, Log, TEXT("OnRightClick: TargetGuid=%llu DeadEntities=%d"), TargetGuid, DeadEntityGuids.Num());

	if (TargetGuid == 0)
	{
		// No target - try to target something under cursor first
		TryTargetUnderCursor();
		UE_LOG(LogWowGameplay, Log, TEXT("OnRightClick: after TryTarget, TargetGuid=%llu"), TargetGuid);
		if (TargetGuid == 0) return;
	}

	const FWowEntity* TargetEntity = nullptr;
	if (ConnectionManager)
	{
		TargetEntity = ConnectionManager->PacketHandler.EntityManager.Find(TargetGuid);
	}

	if (!TargetEntity)
	{
		UE_LOG(LogWowGameplay, Warning, TEXT("Right-click: target %llu not found in entity manager"), TargetGuid);
		return;
	}

	UE_LOG(LogWowGameplay, Log, TEXT("Right-click: target=%llu IsUnit=%d IsPlayer=%d TypeMask=0x%08X Kind=%d"),
		TargetGuid, TargetEntity->IsUnit() ? 1 : 0, TargetEntity->IsPlayer() ? 1 : 0,
		TargetEntity->TypeMask, static_cast<int32>(TargetEntity->GetEntityKind()));

	if (TargetEntity->IsGameObject())
	{
		InteractWithGameObject(*TargetEntity);
		return;
	}

	if (!TargetEntity->IsUnit()) return;
	if (ConnectionManager->PacketHandler.GuildBankGuid) ConnectionManager->CloseGuildBank();

	const auto* Unit = static_cast<const FWowUnitEntity*>(TargetEntity);
	if (Unit->GetNpcFlags() & WowNpcFlags::SPIRIT_GUIDE)
	{
		ConnectionManager->SendGossipHello(static_cast<int64>(TargetGuid));
		return;
	}

	// A rendered corpse can outlive its loot. Only the current server fields,
	// not the animation/death cache, decide whether a loot request is valid.
	if (Unit->GetHealth() <= 0)
	{
		if (Unit->IsLootable())
		{
			UE_LOG(LogWowGameplay, Log, TEXT("Right-click: looting eligible corpse %llu"), TargetGuid);
			ConnectionManager->SendLoot(static_cast<int64>(TargetGuid));
		}
		return;
	}

	if (Unit->GetNpcFlags() & (WowNpcFlags::SPELLCLICK | WowNpcFlags::PLAYER_VEHICLE))
	{
		ConnectionManager->PacketHandler.RequestSpellClick(TargetGuid);
		return;
	}

	// Players: initiate a trade directly from right-click for now.
	if (TargetEntity->IsPlayer())
	{
		const uint64 LocalPlayerGuid = ConnectionManager
			? ConnectionManager->PacketHandler.EntityManager.LocalPlayerGuid
			: 0;
		if (TargetGuid != LocalPlayerGuid && ConnectionManager)
		{
			UE_LOG(LogWowGameplay, Log, TEXT("Right-click player %llu: initiating trade"), TargetGuid);
			ConnectionManager->SendInitiateTrade(static_cast<int64>(TargetGuid));
		}
		return;
	}

	// Check NPC flags to determine interaction type
	uint32 NpcFlags = TargetEntity->GetField(UnitField::NPC_FLAGS);
	UE_LOG(LogWowGameplay, Log, TEXT("Right-click NPC %llu: NpcFlags=0x%08X"), TargetGuid, NpcFlags);
    if(ConnectionManager->PacketHandler.Merchant.Open && ConnectionManager->PacketHandler.Merchant.Guid!=TargetGuid) { ConnectionManager->CloseMerchant(); FireUIEvent(TEXT("MERCHANT_CLOSED")); }
    if (ConnectionManager->PacketHandler.Stable.Guid && ConnectionManager->PacketHandler.Stable.Guid != TargetGuid)
        ConnectionManager->PacketHandler.CloseStable();
    if (ConnectionManager->PacketHandler.TalentWipeTrainerGuid != TargetGuid)
        ConnectionManager->PacketHandler.TalentWipeTrainerGuid = 0;
    if (ConnectionManager->PacketHandler.Trainer.Guid && ConnectionManager->PacketHandler.Trainer.Guid!=TargetGuid)
        ConnectionManager->PacketHandler.CloseTrainer();
    if (ConnectionManager->PacketHandler.Auction.Guid != TargetGuid)
        ConnectionManager->PacketHandler.CloseAuctionHouse();

	if (NpcFlags & WowNpcFlags::MAILBOX)
	{
		UE_LOG(LogWowGameplay, Log, TEXT("  -> Opening mailbox"));
		ShowMailbox(static_cast<int64>(TargetGuid));
	}
	else if (NpcFlags & WowNpcFlags::BANKER)
	{
		UE_LOG(LogWowGameplay, Log, TEXT("  -> Sending banker activate"));
		ConnectionManager->SendBankerActivate(static_cast<int64>(TargetGuid));
	}
    else if ((NpcFlags & WowNpcFlags::AUCTIONEER) && !(NpcFlags & (WowNpcFlags::GOSSIP | WowNpcFlags::QUESTGIVER)))
    {
        ConnectionManager->PacketHandler.RequestAuctionHouse(TargetGuid);
    }
    else if ((NpcFlags & WowNpcFlags::SPIRIT_HEALER) && !(NpcFlags & (WowNpcFlags::GOSSIP | WowNpcFlags::QUESTGIVER)))
    {
        ConnectionManager->PacketHandler.OfferSpiritHealer(TargetGuid);
    }
    else if ((NpcFlags & WowNpcFlags::STABLEMASTER) && !(NpcFlags & (WowNpcFlags::GOSSIP | WowNpcFlags::QUESTGIVER)))
    {
        const auto* LocalUnit = ConnectionManager->PacketHandler.EntityManager.GetLocalPlayer();
        if (LocalUnit && LocalUnit->GetClassId() == 3) ConnectionManager->PacketHandler.RequestStableList(TargetGuid);
    }
    else if ((NpcFlags & WowNpcFlags::TRAINER) && !(NpcFlags & (WowNpcFlags::GOSSIP | WowNpcFlags::QUESTGIVER)))
    {
        ConnectionManager->PacketHandler.RequestTrainerList(TargetGuid);
    }
    else if((NpcFlags&WowNpcFlags::VENDOR) && !(NpcFlags&(WowNpcFlags::GOSSIP|WowNpcFlags::QUESTGIVER)))
    {
        ConnectionManager->RequestVendorInventory(TargetGuid);
    }
	else if (NpcFlags & WowNpcFlags::INTERACTABLE)
	{
		// This NPC has interactable flags — send gossip/questgiver hello
		UE_LOG(LogWowGameplay, Log, TEXT("  -> Sending gossip hello (interactable NPC)"));
		ConnectionManager->SendGossipHello(static_cast<int64>(TargetGuid));
	}
	else
	{
		// No interactable flags — treat as hostile, start auto-attack
		UE_LOG(LogWowGameplay, Log, TEXT("  -> Starting auto-attack (hostile NPC)"));
		StartAutoAttack();
	}
}

void AWowGameplayController::OnRightClickReleased()
{
    if(HandleUiMouseRelease(TEXT("RightButton"), PressedRightMouseFrameHandle)) {RightWorldPress={};return;}
    FinishWorldMousePress(true);
}

void AWowGameplayController::OnTabTarget()
{
    SelectNearestTarget(EWowTargetSearch::Enemy, false);
}

void AWowGameplayController::SelectNearestTarget(EWowTargetSearch Search, bool bReverse)
{
    if (!ConnectionManager || !GetPawn() || ConnectionManager->HasPendingGroundSpell()) return;
    const bool bFriendlyCursor = ConnectionManager->HasPendingFriendlySpell();
    if (bFriendlyCursor && (Search == EWowTargetSearch::Enemy || Search == EWowTargetSearch::EnemyPlayer)) return;

    const auto* LocalPlayer = GetLocalPlayer();
    FSceneViewProjectionData Projection;
    if (!LocalPlayer || !LocalPlayer->ViewportClient || !LocalPlayer->ViewportClient->Viewport
        || !LocalPlayer->GetProjectionData(LocalPlayer->ViewportClient->Viewport, Projection)) return;
    FConvexVolume Frustum;
    GetViewFrustumBounds(Frustum, Projection.ComputeViewProjectionMatrix(), true);

    const uint64 PlayerGuid = ConnectionManager->PacketHandler.EntityManager.LocalPlayerGuid;
    const uint64 MoverGuid = DrivenVehicleGuid ? DrivenVehicleGuid : ControlledUnitGuid;
    const auto* Mover = MoverGuid ? SpellActor(MoverGuid) : nullptr;
    const AActor* Origin = IsValid(Mover) ? Mover : GetPawn();
    const uint64 Searcher = IsValid(Mover) ? MoverGuid : PlayerGuid;
    const FVector Position = Origin->GetActorLocation();
    const FVector Forward = Origin->GetActorForwardVector();
    const double RenderTime = GetWorld()->GetTimeSeconds();

    TArray<FWowTargetCycle::FCandidate> Candidates;
    for (const auto& Pair : SpawnedEntityActors)
    {
        const auto* Actor = Pair.Value.Get();
        if (!IsValid(Actor) || Actor->IsHidden() || Pair.Key == Searcher) continue;
        const FVector Delta = (Actor->GetActorLocation() - Position) / FWowCoordinate::SCALE;
        const auto Candidate = FWowTargetCycle::Candidate(Pair.Key, Delta, Forward);
        if (!Candidate.IsSet()) continue;

        TInlineComponentArray<UMeshComponent*> Meshes;
        Actor->GetComponents(Meshes);
        const bool bVisible = Meshes.ContainsByPredicate([&](const UMeshComponent* Mesh)
        {
            return IsValid(Mesh) && Mesh->IsRegistered() && Mesh->IsVisible() && !Mesh->bHiddenInGame
                && Frustum.IntersectBox(Mesh->Bounds.Origin, Mesh->Bounds.BoxExtent)
                && Mesh->GetLastRenderTimeOnScreen() > 0
                && RenderTime - Mesh->GetLastRenderTimeOnScreen() <= 0.25;
        });
        if (bVisible && UWowUIManager::MatchesTargetSearch(*ConnectionManager, Searcher, Pair.Key, Search))
            Candidates.Add(Candidate.GetValue());
    }

    const uint64 Current = uint64(ConnectionManager->GetTargetGuid());
    const uint64 Selected = TargetCycle.Select(Candidates, Search, Searcher, Current, FPlatformTime::Seconds(), bReverse);
    if (!Selected) return;
    if (bFriendlyCursor)
        ConnectionManager->TargetFriendlySpell(Selected);
    else if (Selected != Current)
        SetTarget(Selected);
}

void AWowGameplayController::OnSpellStart(uint64 CasterGuid, uint32 SpellId, uint32 CastFlags, int32 CastTime)
{
	if (!ConnectionManager) return;
    // Accepted next-swing abilities stay queued until SPELL_GO; they have no
    // timed cast bar or precast hand glow while waiting for the melee swing.
    if(const auto* Spell=FDbcStore::Get().Spells().GetById(SpellId); Spell && Spell->IsNextMeleeSwing()) return;

	const uint64 LocalGuid = ConnectionManager->PacketHandler.EntityManager.LocalPlayerGuid;

	// Get spell name from DBC
	FString SpellName = FString::Printf(TEXT("Spell %u"), SpellId);
	const FDbcStore& DbcStore = FDbcStore::Get();
	if (DbcStore.IsLoaded())
	{
		if (const auto* SpellEntry = DbcStore.Spells().GetById(SpellId))
		{
			SpellName = SpellEntry->SpellName;
		}
	}

	if (CasterGuid == LocalGuid)
	{
		// We're casting a spell - set up cast bar and state
		bIsCasting = true;
		CurrentSpellId = SpellId;
		CastStartTime = GetWorld()->GetTimeSeconds();
		CastDuration = CastTime / 1000.0f; // Convert milliseconds to seconds

		UE_LOG(LogWowGameplay, Log, TEXT("Started casting %s (%.1fs cast time)"), *SpellName, CastDuration);

		// Show cast bar if cast time > 0
		if (CastBarWidget.IsValid() && CastTime > 0)
		{
			CastBarWidget->StartCast(SpellName, CastDuration);
		}

		// Also log to combat log
		FString Message = FString::Printf(TEXT("You cast %s"), *SpellName);
		AddCombatMessage(Message, FLinearColor::Yellow);

		// Fire spell casting events
		FireUIEvent(TEXT("CURRENT_SPELL_CAST_CHANGED"));
	}
	else
	{
		// Other entity casting
		UE_LOG(LogWowGameplay, Log, TEXT("Entity %llu started casting spell %u"), CasterGuid, SpellId);

		// Log to combat log
		FString CasterName = FString::Printf(TEXT("Entity %llu"), CasterGuid);
		FString Message = FString::Printf(TEXT("%s cast %s"), *CasterName, *SpellName);
		AddCombatMessage(Message, FLinearColor(0.8f, 0.8f, 0.8f, 1.0f));
	}

	// Instant starts have no cast interval for held precast effects.
	if (CastTime > 0)
	{
		SpawnCastGlowEffects(CasterGuid, SpellId);
		SynchronizeSpellAnimation(CasterGuid);
	}
}

void AWowGameplayController::OnSpellGo(const FWowSpellLaunch& Launch)
{
	if (!ConnectionManager) return;
	const uint64 CasterGuid=Launch.CasterGuid; const uint32 SpellId=Launch.SpellId;
	StopAuthoredCastEffects(CasterGuid,SpellId,Launch.Counter);

	const uint64 LocalGuid = ConnectionManager->PacketHandler.EntityManager.LocalPlayerGuid;

    const auto* Active=ConnectionManager->PacketHandler.Casts.Find(CasterGuid);
    const bool LaterCast=Active && (Active->Spell!=SpellId || Active->Counter!=Launch.Counter);
    if(!LaterCast)
    {
	if (CasterGuid == LocalGuid)
	{
		// Our spell cast completed
		bIsCasting = false;
		CurrentSpellId = 0;
		CastStartTime = 0.0f;
		CastDuration = 0.0f;

		UE_LOG(LogWowGameplay, Log, TEXT("Completed casting spell %u"), SpellId);

		// Hide cast bar widget
		if (CastBarWidget.IsValid())
		{
			CastBarWidget->StopCast();
		}

		// Release is a one-shot gesture from CastKit, followed by normal movement.
		if (AWowPlayerCharacter* PlayerChar = Cast<AWowPlayerCharacter>(GetPawn()))
		{
			if (UWowAnimationController* AnimController = PlayerChar->AnimationController)
			{
				AnimController->ReleaseServerSpell(SpellId,Launch.Counter);
			}
		}

		// Remove hand glow effects
		RemoveCastGlowEffects(CasterGuid);

		// Fire spell completion events
		FireUIEvent(TEXT("SPELL_UPDATE_COOLDOWN"));
		FireUIEvent(TEXT("ACTIONBAR_UPDATE_COOLDOWN"));
	}
	else
	{
		// Use the same authored release for other casters.
		if (TObjectPtr<AActor>* FoundActor = SpawnedEntityActors.Find(CasterGuid))
		{
			if (AActor* CasterActor = FoundActor->Get())
			{
				if (UWowAnimationController* AnimController = FWowCharacterBuilder::GetAnimationController(CasterActor))
				{
					AnimController->ReleaseServerSpell(SpellId,Launch.Counter);
				}
			}
		}

		UE_LOG(LogWowGameplay, Log, TEXT("Entity %llu completed spell %u"), CasterGuid, SpellId);

		// Clear only the completing caster's fallback effects.
		RemoveCastGlowEffects(CasterGuid);
	}

    }
	// The packet identity owns all outgoing targets and delayed arrivals.
    LastVisualLaunches.Add(CasterGuid,Launch);
    if(const auto* Visual=SpellVisual(SpellId)) SpawnSpellKit(SpellActor(CasterGuid),Visual->CastKit,0,TEXT("release"),SpellId,CasterGuid,Launch.Counter);
	SpawnSpellMissile(Launch);
}

void AWowGameplayController::InitializeManagers()
{
	if (!ConnectionManager)
	{
		UE_LOG(LogWowGameplay, Warning, TEXT("Cannot initialize managers: ConnectionManager is null"));
		return;
	}

	CacheWorldResources();

	// TODO: Get root widget for UI overlay
	// In a real implementation, this would get the viewport widget or main UI overlay
	TSharedPtr<SWidget> RootWidget; // Placeholder

	// Initialize death manager
	if (DeathManager)
	{
		DeathManager->Initialize(ConnectionManager, RootWidget);
	}

	// Initialize tooltip manager
	if (TooltipManager)
	{
		TooltipManager->Initialize(ConnectionManager, RootWidget);
	}

	// Pass connection manager to UI manager for character stats
	if (UIManager)
	{
		UIManager->SetConnectionManager(ConnectionManager);
	}

	UE_LOG(LogWowGameplay, Log, TEXT("All managers initialized"));
}

void AWowGameplayController::SetupLocalPlayerCharacterModel(const FWowEntity& Entity)
{
	if (!ConnectionManager) return;
	CacheWorldResources();
	if (!CachedMpq || !CachedAssetCache)
	{
		UE_LOG(LogWowGameplay, Warning, TEXT("Cannot setup local player model - missing world resources. Retrying later..."));

		// Try again in 1 second - the world manager might not be ready yet
		if (!GetWorldTimerManager().IsTimerActive(LocalPlayerModelRetry))
		{
			GetWorldTimerManager().SetTimer(LocalPlayerModelRetry, FTimerDelegate::CreateWeakLambda(this, [this]()
			{
				if (!ConnectionManager) return;
				const auto& Entities = ConnectionManager->PacketHandler.EntityManager;
				if (const auto* Local = Entities.Find(Entities.LocalPlayerGuid)) SetupLocalPlayerCharacterModel(*Local);
			}), 1.0f, false);
		}
		return;
	}

	AWowPlayerCharacter* PlayerChar = Cast<AWowPlayerCharacter>(GetPawn());
	if (!PlayerChar)
	{
		UE_LOG(LogWowGameplay, Warning, TEXT("Cannot setup local player model - no AWowPlayerCharacter pawn"));
		return;
	}

	UWorld* World = GetWorld();
	if (!World) return;

	if (!ConnectionManager) return;
	const uint32 DisplayOverride = WowLocalPlayerModel::DisplayOverride(Entity);
	if (DisplayOverride)
	{
		const TArray<uint32> Appearance = {DisplayOverride};
		if (Appearance != LocalPlayerAppearance || !BarberPreviewAppearance.IsEmpty() || !PlayerChar->GetMesh()->GetSkeletalMeshAsset())
		{
			if (PlayerChar->SetCharacterDisplayModel(World, CachedMpq, CachedAssetCache, DisplayOverride))
			{
				ClearWorldHandEquipment(Entity.Guid);
				LocalPlayerAppearance = Appearance;
				BarberPreviewAppearance.Reset();
			}
		}
		UpdateWorldHandEquipment(Entity, PlayerChar, true);
		return;
	}

	const auto Characters = ConnectionManager->GetCachedCharacters();
	const auto* Cached = Characters.FindByPredicate([&Entity](const FWowCharacterInfo& Entry)
	{
		return static_cast<uint64>(Entry.Guid) == Entity.Guid;
	});
	const uint8 WireRace = Entity.GetFieldByte(UnitField::BYTES_0, 0);
	const uint8 RaceId = WireRace ? WireRace : Cached ? Cached->Race : 1;
	const uint8 Gender = WowLocalPlayerModel::NativeGender(Entity, Cached ? TOptional<uint8>(Cached->Gender) : TOptional<uint8>());
	// Character enumeration is a bootstrap snapshot. World fields remain authoritative
	// after a barber update, including when a style or the entire packed field becomes zero.
	const uint32* AppearanceBytes = Entity.Fields.Find(PlayerField::BYTES);
	const uint32* AppearanceBytes2 = Entity.Fields.Find(PlayerField::BYTES_2);
	const bool bBarberPreview = IsBarberPreviewFor(Entity);
	const auto* Preview = bBarberPreview ? &ConnectionManager->PacketHandler.Barber.Selection.Current : nullptr;
	const uint8 SkinColor = Preview ? Preview->Skin : AppearanceBytes ? uint8(*AppearanceBytes) : Cached ? Cached->Skin : 0;
	const uint8 Face = AppearanceBytes ? uint8(*AppearanceBytes >> 8) : Cached ? Cached->Face : 0;
	const uint8 HairStyle = Preview ? Preview->Hair : AppearanceBytes ? uint8(*AppearanceBytes >> 16) : Cached ? Cached->HairStyle : 0;
	const uint8 HairColor = Preview ? Preview->Color : AppearanceBytes ? uint8(*AppearanceBytes >> 24) : Cached ? Cached->HairColor : 0;
	const uint8 FacialHair = Preview ? Preview->Facial : AppearanceBytes2 ? uint8(*AppearanceBytes2) : Cached ? Cached->FacialHair : 0;

	// Only items with body slots can change this mesh. Item.dbc can provide
	// the initial visual while the authoritative item template is in flight.
	TArray<FWowCharacterEquipment> Equipment;
	TArray<uint32> Appearance = {0, RaceId, Gender, SkinColor, Face, HairStyle, HairColor, FacialHair};
	const auto& Packets = ConnectionManager->PacketHandler;
	const auto& DbcItems = FDbcStore::Get().ItemUi();
	for (const uint8 Slot : WowBodyItemVisual::Slots)
	{
		if (bBarberPreview && (Slot == PlayerField::EQUIPMENT_SLOT_HEAD || Slot == PlayerField::EQUIPMENT_SLOT_SHOULDERS))
			continue;
		if (bBarberPreview && Slot == PlayerField::EQUIPMENT_SLOT_TABARD)
		{
			// Temporary 12340 barber bib. The equipped tabard remains in the world fields.
			FWowCharacterEquipment Bib;
			Bib.Slot = Slot;
			Bib.DisplayId = 54559;
			Bib.InventoryType = 19;
			Equipment.Add(Bib);
			continue;
		}
		const uint32 Entry = WowVisibleEquipment::GetEntry(Entity, Slot);
		const auto* Item = Packets.ItemTemplates.Find(Entry);
		if (Entry && !Item) ConnectionManager->RequestItemTemplate(Entry);

		const auto Visual = WowBodyItemVisual::Find(Entry, Item, DbcItems);
		const auto Display = Visual.Get(WowBodyItemVisual::FDisplay{});
		Appearance.Add(Display.DisplayId);
		Appearance.Add(Display.InventoryType);
		if (Display.DisplayId)
		{
			FWowCharacterEquipment Gear;
			Gear.Slot = Slot;
			Gear.DisplayId = Display.DisplayId;
			Gear.InventoryType = Display.InventoryType;
			Equipment.Add(Gear);
		}
	}
    FWowGuildEmblem Emblem; const FWowGuildEmblem* EmblemPtr=nullptr;
    if(!bBarberPreview && Entity.GetField(PlayerField::VISIBLE_ITEM_BASE+18*2)==5976)
    {
        const auto* Guild=ConnectionManager->PacketHandler.Guilds.Find(Entity.GetField(PlayerField::GUILD_ID));
        if(Guild) {Emblem={Guild->Emblem[0],Guild->Emblem[1],Guild->Emblem[2],Guild->Emblem[3],Guild->Emblem[4]}; EmblemPtr=&Emblem; Appearance.Add(Emblem.Hash());}
    }
	TArray<uint32>& RenderedAppearance = bBarberPreview ? BarberPreviewAppearance : LocalPlayerAppearance;
	if (Appearance != RenderedAppearance || (!bBarberPreview && !BarberPreviewAppearance.IsEmpty()) ||
		!PlayerChar->GetMesh()->GetSkeletalMeshAsset())
	{
		if (PlayerChar->SetCharacterModelWithEquipment(World,CachedMpq,CachedAssetCache,
			RaceId,Gender,SkinColor,Face,HairStyle,HairColor,FacialHair,&Equipment,EmblemPtr))
		{
			ClearWorldHandEquipment(Entity.Guid);
			RenderedAppearance = MoveTemp(Appearance);
			if (!bBarberPreview) BarberPreviewAppearance.Reset();
		}
	}
	UpdateWorldHandEquipment(Entity, PlayerChar, true);
}

void AWowGameplayController::UpdatePlayerAnimations()
{
	if (!ConnectionManager) return;

	// Update local player animation based on character movement and stand state
	if (AWowPlayerCharacter* PlayerChar = Cast<AWowPlayerCharacter>(GetPawn()))
	{
		// If the player has an animation controller, update it
		if (UWowAnimationController* AnimController = PlayerChar->AnimationController)
		{
			// Opt-in rendered clip verification; never move the player or change server state.
			int32 CaptureAnimation = INDEX_NONE;
			FString CapturePath;
			if (FParse::Param(FCommandLine::Get(), TEXT("autologin"))
				&& FParse::Value(FCommandLine::Get(), TEXT("worldscreenshot="), CapturePath)
				&& FParse::Value(FCommandLine::Get(), TEXT("captureanimation="), CaptureAnimation))
			{
				if (auto* Runtime = AnimController->GetRuntimeInstance())
				{
					if (Runtime->PlayM2Animation(CaptureAnimation, true)) return;
				}
			}
			// Spell torso tracks are independent of locomotion and its play rate.
			const auto& Handler = ConnectionManager->PacketHandler;
			const auto* Self = Handler.EntityManager.Find(Handler.EntityManager.LocalPlayerGuid);
			if (Self)
			{
				UpdateWorldHandEquipment(*Self, PlayerChar, true);
				AnimController->SetCombatReadyAnimation(static_cast<EWowAnimId>(GetMeleeSequences(Handler,*Self).Ready));
				if (UpdateMountedActor(*Self, *PlayerChar, *AnimController)) return;
			}
            if (PlayerChar->IsAwaitingSpiritRelease() || (Self && IsFeignDeathPose(*Self)))
            {
                AnimController->UpdateDeathPose();
                return;
            }
            AnimController->RestoreLivingPose();
			const bool bInCombat = Self && (Self->GetField(UnitField::FLAGS) & 0x00080000);
			const auto* Movement = PlayerChar->GetCharacterMovement();
			if (Self && Movement && Movement->IsMovingOnGround() && !PlayerChar->IsServerSplineMovement()
				&& !PlayerChar->GetHorizontalMovementInputFlags() && Movement->Velocity.SizeSquared2D() <= FMath::Square(5.0)
				&& AnimController->PlayStandPose(GetAnimationIdForStandState(Handler.GetLocalStandState()))) return;
			if (Self && PlayerChar->IsServerSplineMovement())
			{
				FWowMovementInfo AnimationMovement = Self->Movement;
				AnimationMovement.MoveFlags &= WowMovementFlags::SWIMMING;
				const float Speed = AnimationMovement.GetSplineSpeed();
				if (Speed > 0.1f)
				{
					AnimationMovement.MoveFlags |= WowMovementFlags::FORWARD;
					if (Speed <= FMath::Max(0.1f, AnimationMovement.WalkSpeed) * 1.1f)
						AnimationMovement.MoveFlags |= WowMovementFlags::WALK_MODE;
				}
				AnimController->UpdateAnimationState(AnimationMovement, bInCombat);
			}
			else
			{
				const bool bIndependentFlight = PlayerChar->IsPlayerFlying() && Self
					&& CanUsePlayerFlightLocomotion(*Self);
				const uint32 FlightFlags = bIndependentFlight
					? WowMovementFlags::FLYING | PlayerChar->GetHorizontalMovementInputFlags() : 0;
				AnimController->UpdateLocalPlayerState(PlayerChar, PlayerChar->bIsWalking, bInCombat, int32(FlightFlags));
			}
		}
	}
}

void AWowGameplayController::UpdateEntityAnimations()
{
	if (!ConnectionManager) return;

	// Update animations for all spawned entity actors based on their movement state
	// Note: Local player animation is handled by UpdatePlayerAnimations()
	const uint64 LocalGuid = ConnectionManager->PacketHandler.EntityManager.LocalPlayerGuid;

	for (auto& Pair : SpawnedEntityActors)
	{
		uint64 Guid = Pair.Key;
		AActor* Actor = Pair.Value;

		if (!Actor || !IsValid(Actor)) continue;

		// Skip local player — handled by UpdatePlayerAnimations()
		if (Guid == LocalGuid) continue;

		// Get the animation controller for this actor
		UWowAnimationController* AnimController = FWowCharacterBuilder::GetAnimationController(Actor);
		if (!AnimController) continue;

		// Get the entity data to determine animation state
		const FWowEntity* Entity = ConnectionManager->PacketHandler.EntityManager.Find(Guid);
		if (!Entity || !Entity->IsUnit()) continue;
		if (UpdateMountedActor(*Entity, *Actor, *AnimController)) continue;

		// Check server-authoritative stand state from UNIT_FIELD_BYTES_1
		uint8 StandState = Entity->GetFieldByte(UnitField::BYTES_1, 0);
		if (StandState == WowStandState::DEAD || (Entity->GetMaxHealth() > 0 && Entity->GetHealth() == 0))
		{
			// Server says this entity is dead — trigger death handling
			if (!DeadEntityGuids.Contains(Guid))
			{
				OnEntityDeath(Guid);
			}
			AnimController->UpdateDeathPose();
			continue;
		}

		if (DeadEntityGuids.Contains(Guid) || IsFeignDeathPose(*Entity))
		{
			AnimController->UpdateDeathPose();
			continue;
		}
		AnimController->RestoreLivingPose();

		// Determine NPC movement state for animation.
		// For NPCs, we rely on spline state (from SMSG_MONSTER_MOVE) rather than
		// raw MoveFlags from SMSG_UPDATE_OBJECT which can be stale.
		FWowMovementInfo AnimMovement = Entity->Movement;
		bool bIsOnSpline = Entity->Movement.bHasActiveSpline;

		// Clear server movement flags for NPCs — we determine movement from spline only
		if (!Entity->IsPlayer())
		{
			AnimMovement.MoveFlags &= WowMovementFlags::WALK_MODE | WowMovementFlags::SWIMMING | WowMovementFlags::FLYING;
		}

		if (bIsOnSpline)
		{
			AnimMovement.MoveFlags |= WowMovementFlags::FORWARD;
			if (!Entity->IsPlayer())
			{
				if (AnimMovement.GetSplineSpeed() <= FMath::Max(0.1f, AnimMovement.WalkSpeed) * 1.1f)
					AnimMovement.MoveFlags |= WowMovementFlags::WALK_MODE;
				else AnimMovement.MoveFlags &= ~WowMovementFlags::WALK_MODE;
			}
		}

		// Check for stand state-based animations (sit, kneel, sleep) that override movement
		constexpr uint32 ActiveMovement = WowLocalMovement::HorizontalMask | WowMovementFlags::FALLING
			| WowMovementFlags::FALLING_FAR | WowMovementFlags::SWIMMING | WowMovementFlags::FLYING;
		if (!bIsOnSpline && !(AnimMovement.MoveFlags & ActiveMovement)
			&& AnimController->PlayStandPose(GetAnimationIdForStandState(StandState))) continue;

		const bool bEntityInCombat = (Entity->GetField(UnitField::FLAGS) & 0x00080000) != 0;
		if (bEntityInCombat) AnimController->SetCombatReadyAnimation(static_cast<EWowAnimId>(GetMeleeSequences(ConnectionManager->PacketHandler,*Entity).Ready));
		bool bEntityCasting = false;

		const bool bIndependentFlight = (AnimMovement.MoveFlags & WowMovementFlags::FLYING)
			&& CanUsePlayerFlightLocomotion(*Entity);
		AnimController->UpdateAnimationState(AnimMovement, bEntityInCombat, bEntityCasting, bIndependentFlight);
	}
}

void AWowGameplayController::CreateActionBarWidget()
{
	if (!ConnectionManager || ActionBarWidget.IsValid())
	{
		return;
	}

	// Create the action bar widget
	ActionBarWidget = SNew(SWowActionBar)
		.ConnectionManager(ConnectionManager);

	// Add to viewport with proper positioning container
	if (GEngine && GEngine->GameViewport)
	{
		// Wrap in positioned overlay that passes clicks through
		TSharedRef<SWidget> ActionBarContainer =
			SNew(SOverlay)
			.Visibility(EVisibility::SelfHitTestInvisible) // Pass clicks through to 3D world
			+ SOverlay::Slot()
			.HAlign(HAlign_Center)  // Bottom center positioning
			.VAlign(VAlign_Bottom)
			.Padding(0, 0, 0, 20)  // 20px margin from bottom edge
			[
				ActionBarWidget.ToSharedRef()
			];

		GEngine->GameViewport->AddViewportWidgetContent(
			ActionBarContainer,
			60 // Z-order
		);
	}

	UE_LOG(LogWowGameplay, Log, TEXT("Created action bar widget"));
}

void AWowGameplayController::CreateXPBar()
{
	if (!ConnectionManager || XPBar.IsValid())
	{
		return;
	}

	// Create XP bar with overlay for text
	TSharedRef<SWidget> XPBarContainer =
		SNew(SOverlay)
		.Visibility(EVisibility::SelfHitTestInvisible) // Pass clicks through to 3D world
		+ SOverlay::Slot()
		.HAlign(HAlign_Fill)  // Full width
		.VAlign(VAlign_Bottom)
		.Padding(0, 0, 0, 70)  // Position above action bar (70px from bottom)
		[
			SNew(SBox)
			.HeightOverride(10) // Fixed height of 10px
			[
				// XP progress bar
				SAssignNew(XPBar, SProgressBar)
				.Style(&FCoreStyle::Get().GetWidgetStyle<FProgressBarStyle>("ProgressBar"))
				.BarFillType(EProgressBarFillType::LeftToRight)
				.FillColorAndOpacity(FLinearColor(0.5f, 0.0f, 1.0f, 0.8f)) // Purple fill like WoW
				.BackgroundImage(FCoreStyle::Get().GetBrush("ProgressBar.Background"))
				.Percent(0.0f)
			]
		]
		+ SOverlay::Slot()
		.HAlign(HAlign_Center)
		.VAlign(VAlign_Bottom)
		.Padding(0, 0, 0, 70)
		[
			// XP text overlay
			SAssignNew(XPText, STextBlock)
			.Text(FText::FromString(TEXT("XP: 0 / 0 (0%)")))
			.ColorAndOpacity(FLinearColor::White)
			.Font(FCoreStyle::GetDefaultFontStyle("Regular", 10))
			.Justification(ETextJustify::Center)
		];

	// Add to viewport
	if (GEngine && GEngine->GameViewport)
	{
		GEngine->GameViewport->AddViewportWidgetContent(
			XPBarContainer,
			50 // Z-order (below action bar)
		);
	}

	UE_LOG(LogWowGameplay, Log, TEXT("Created XP bar widget"));
}

void AWowGameplayController::UpdateXPBar()
{
	if (!ConnectionManager || !XPBar.IsValid() || !XPText.IsValid())
	{
		return;
	}

	// Get local player entity
	const FWowEntity* PlayerEntity = ConnectionManager->PacketHandler.EntityManager.GetLocalPlayer();
	if (!PlayerEntity)
	{
		return;
	}

	uint32 CurrentXP = PlayerEntity->GetField(PlayerField::XP);
	uint32 NextLevelXP = PlayerEntity->GetField(PlayerField::NEXT_LEVEL_XP);
	int32 Level = PlayerEntity->GetLevel();

	// Handle max level case
	if (NextLevelXP == 0 || Level >= 80) // Max level for 3.3.5a
	{
		XPBar->SetPercent(1.0f);
		XPText->SetText(FText::FromString(TEXT("Max Level")));
	}
	else
	{
		// Calculate percentage
		float Percent = NextLevelXP > 0 ? static_cast<float>(CurrentXP) / static_cast<float>(NextLevelXP) : 0.0f;
		int32 PercentInt = FMath::RoundToInt(Percent * 100.0f);

		XPBar->SetPercent(Percent);

		FString XPString = FString::Printf(TEXT("XP: %u / %u (%d%%)"), CurrentXP, NextLevelXP, PercentInt);
		XPText->SetText(FText::FromString(XPString));
	}
}

void AWowGameplayController::CreateMinimapWidget()
{
	if (!ConnectionManager || MinimapWidget.IsValid())
	{
		return;
	}

	// Get world manager
	AWowWorldManager* WorldManager = nullptr;
	if (UWorld* World = GetWorld())
	{
		TArray<AActor*> WorldManagers;
		UGameplayStatics::GetAllActorsOfClass(World, AWowWorldManager::StaticClass(), WorldManagers);
		if (WorldManagers.Num() > 0)
		{
			WorldManager = Cast<AWowWorldManager>(WorldManagers[0]);
		}
	}

	if (!WorldManager)
	{
		UE_LOG(LogWowGameplay, Warning, TEXT("Could not find WorldManager for minimap"));
		return;
	}

	// Create the minimap widget
	MinimapWidget = SNew(SWowMinimap)
		.EntityManager(&ConnectionManager->PacketHandler.EntityManager)
		.WorldManager(WorldManager);

	// Add to viewport with proper positioning container
	if (GEngine && GEngine->GameViewport)
	{
		// Wrap in positioned overlay that passes clicks through
		TSharedRef<SWidget> MinimapContainer =
			SNew(SOverlay)
			.Visibility(EVisibility::SelfHitTestInvisible) // Pass clicks through to 3D world
			+ SOverlay::Slot()
			.HAlign(HAlign_Right)  // Top right positioning
			.VAlign(VAlign_Top)
			.Padding(0, 20, 20, 0)  // 20px margin from top and right edges
			[
				MinimapWidget.ToSharedRef()
			];

		GEngine->GameViewport->AddViewportWidgetContent(
			MinimapContainer,
			70 // Z-order (above action bar)
		);
	}

	UE_LOG(LogWowGameplay, Log, TEXT("Created minimap widget"));
}

void AWowGameplayController::CreateTargetFrame()
{
	if (!ConnectionManager || TargetFrameText.IsValid())
	{
		return;
	}

	// Target name text
	TargetFrameText = SNew(STextBlock)
		.Text(FText::GetEmpty())
		.Font(FCoreStyle::GetDefaultFontStyle("Bold", 14))
		.ColorAndOpacity(FLinearColor::White);

	// Target health bar
	TargetHealthBar = SNew(SProgressBar)
		.Percent(1.0f)
		.FillColorAndOpacity(FLinearColor::Red)
		.BackgroundImage(FCoreStyle::Get().GetBrush("GenericWhiteBox"));

	// Target health text
	TargetHealthText = SNew(STextBlock)
		.Text(FText::GetEmpty())
		.Font(FCoreStyle::GetDefaultFontStyle("Regular", 11))
		.ColorAndOpacity(FLinearColor::White)
		.Justification(ETextJustify::Center);

	// Player health bar
	PlayerHealthBar = SNew(SProgressBar)
		.Percent(1.0f)
		.FillColorAndOpacity(FLinearColor::Green)
		.BackgroundImage(FCoreStyle::Get().GetBrush("GenericWhiteBox"));

	PlayerHealthText = SNew(STextBlock)
		.Text(FText::GetEmpty())
		.Font(FCoreStyle::GetDefaultFontStyle("Regular", 11))
		.ColorAndOpacity(FLinearColor::White)
		.Justification(ETextJustify::Center);

	PlayerNameText = SNew(STextBlock)
		.Text(FText::FromString(TEXT("Player")))
		.Font(FCoreStyle::GetDefaultFontStyle("Bold", 14))
		.ColorAndOpacity(FLinearColor(0.5f, 1.0f, 0.5f));

	// Initialize aura display bars
	PlayerBuffBar = SNew(SHorizontalBox);
	TargetBuffBar = SNew(SHorizontalBox);

	if (GEngine && GEngine->GameViewport)
	{
		// Target frame — top center
		TSharedRef<SWidget> TargetContainer =
			SNew(SOverlay)
			.Visibility(EVisibility::SelfHitTestInvisible)
			+ SOverlay::Slot()
			.HAlign(HAlign_Center)
			.VAlign(VAlign_Top)
			.Padding(0, 20, 0, 0)
			[
				SNew(SBorder)
				.BorderBackgroundColor(FLinearColor(0.0f, 0.0f, 0.0f, 0.7f))
				.BorderImage(FCoreStyle::Get().GetBrush("GenericWhiteBox"))
				.Padding(FMargin(8, 4))
				.Visibility_Lambda([this]() { return TargetGuid != 0 ? EVisibility::SelfHitTestInvisible : EVisibility::Collapsed; })
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 2)
					[
						TargetFrameText.ToSharedRef()
					]
					+ SVerticalBox::Slot().AutoHeight()
					[
						SNew(SBox).WidthOverride(200).HeightOverride(16)
						[
							SNew(SOverlay)
							+ SOverlay::Slot()
							[
								TargetHealthBar.ToSharedRef()
							]
							+ SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Center)
							[
								TargetHealthText.ToSharedRef()
							]
						]
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0, 2, 0, 0)
					[
						SNew(SBox).WidthOverride(200).HeightOverride(20)
						[
							TargetBuffBar.ToSharedRef()
						]
					]
				]
			];

		GEngine->GameViewport->AddViewportWidgetContent(TargetContainer, 80);

		// Player frame — top left
		TSharedRef<SWidget> PlayerContainer =
			SNew(SOverlay)
			.Visibility(EVisibility::SelfHitTestInvisible)
			+ SOverlay::Slot()
			.HAlign(HAlign_Left)
			.VAlign(VAlign_Top)
			.Padding(20, 20, 0, 0)
			[
				SNew(SBorder)
				.BorderBackgroundColor(FLinearColor(0.0f, 0.0f, 0.0f, 0.7f))
				.BorderImage(FCoreStyle::Get().GetBrush("GenericWhiteBox"))
				.Padding(FMargin(8, 4))
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 2)
					[
						PlayerNameText.ToSharedRef()
					]
					+ SVerticalBox::Slot().AutoHeight()
					[
						SNew(SBox).WidthOverride(200).HeightOverride(16)
						[
							SNew(SOverlay)
							+ SOverlay::Slot()
							[
								PlayerHealthBar.ToSharedRef()
							]
							+ SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Center)
							[
								PlayerHealthText.ToSharedRef()
							]
						]
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0, 2, 0, 0)
					[
						SNew(SBox).WidthOverride(200).HeightOverride(20)
						[
							PlayerBuffBar.ToSharedRef()
						]
					]
				]
			];

		GEngine->GameViewport->AddViewportWidgetContent(PlayerContainer, 80);

		UE_LOG(LogWowGameplay, Log, TEXT("Created player and target frame widgets"));
	}
}

void AWowGameplayController::UpdateTargetFrame()
{
	if (!ConnectionManager) return;

	// Update player health bar
	if (PlayerHealthBar.IsValid())
	{
		const uint64 LocalGuid = ConnectionManager->PacketHandler.EntityManager.LocalPlayerGuid;
		const FWowEntity* LocalEntity = ConnectionManager->PacketHandler.EntityManager.Find(LocalGuid);
		if (LocalEntity && LocalEntity->GetMaxHealth() > 0)
		{
			int32 HP = LocalEntity->GetHealth();
			int32 MaxHP = LocalEntity->GetMaxHealth();
			float Pct = FMath::Clamp((float)HP / (float)MaxHP, 0.0f, 1.0f);
			PlayerHealthBar->SetPercent(Pct);
			if (PlayerHealthText.IsValid())
			{
				PlayerHealthText->SetText(FText::FromString(FString::Printf(TEXT("%d / %d"), HP, MaxHP)));
			}
		}
	}

	if (!TargetFrameText.IsValid()) return;

	// If no target, bars remain but target section hides via visibility lambda
	if (TargetGuid == 0) return;

	// Find the target entity
	const FWowEntity* TargetEntity = ConnectionManager->PacketHandler.EntityManager.Find(TargetGuid);
	if (!TargetEntity) return;

	// Update target health bar
	if (TargetHealthBar.IsValid())
	{
		int32 HP = TargetEntity->GetHealth();
		int32 MaxHP = TargetEntity->GetMaxHealth();
		float Pct = (MaxHP > 0) ? FMath::Clamp((float)HP / (float)MaxHP, 0.0f, 1.0f) : 1.0f;
		TargetHealthBar->SetPercent(Pct);
		if (TargetHealthText.IsValid())
		{
			TargetHealthText->SetText(FText::FromString(FString::Printf(TEXT("%d / %d"), HP, MaxHP)));
		}
	}

	// Get target name
	FString TargetName = TEXT("Unknown");
	if (TargetEntity->IsPlayer())
	{
		// For players, try to get name from cache (would need proper name resolution)
		TargetName = FString::Printf(TEXT("Player %llu"), TargetGuid);
	}
	else if (TargetEntity->IsUnit())
	{
		// For creatures, try to get name from DBC
		TargetName = FString::Printf(TEXT("Creature %u"), TargetEntity->Entry);

		const FDbcStore& DbcStore = FDbcStore::Get();
		if (DbcStore.IsLoaded())
		{
			// Try to get creature name from DBC if available
			// Note: This assumes there's a CreatureTemplate DBC, adjust as needed
			TargetName = FString::Printf(TEXT("Creature %u"), TargetEntity->Entry);
		}
	}

	// Get health info
	int32 Health = TargetEntity->GetHealth();
	int32 MaxHealth = TargetEntity->GetMaxHealth();
	int32 Level = TargetEntity->GetLevel();

	// Create target display text
	FString TargetText = FString::Printf(TEXT("Target: %s Level %d HP: %d/%d"),
		*TargetName, Level, Health, MaxHealth);

	// Update the widget
	TargetFrameText->SetText(FText::FromString(TargetText));
	TargetFrameText->SetVisibility(EVisibility::SelfHitTestInvisible);

	// Color code based on target type
	FLinearColor TargetColor = FLinearColor::White;
	if (TargetEntity->IsPlayer())
	{
		TargetColor = FLinearColor::Green; // Friendly player
	}
	else if (TargetEntity->IsUnit())
	{
		// Simplified hostility check - assume creatures are hostile
		TargetColor = FLinearColor::Red; // Hostile creature
	}

	TargetFrameText->SetColorAndOpacity(TargetColor);
}

void AWowGameplayController::SetTarget(uint64 NewTargetGuid, bool bUpdateConnection)
{
	uint64 OldTargetGuid = TargetGuid;
    const uint64 OldConnectionGuid=ConnectionManager?uint64(ConnectionManager->GetTargetGuid()):OldTargetGuid;
	TargetGuid = NewTargetGuid;
    if (ConnectionManager && bUpdateConnection)
    {
        const bool bRestarted = ConnectionManager->SetSelectionAndUpdateMelee(static_cast<int64>(TargetGuid));
        if (OldConnectionGuid != TargetGuid || !TargetGuid)
        {
            // Reflect the selection immediately. The connection owns both packets.
            // A right click can call StartAutoAttack before the server replies.
            bIsAutoAttacking = bRestarted;
            AutoAttackTargetGuid = bRestarted ? TargetGuid : 0;
        }
    }

	// Fire target change event
	if ((OldTargetGuid != NewTargetGuid || OldConnectionGuid != NewTargetGuid) && bUpdateConnection)
	{
		FireUIEvent(TEXT("PLAYER_TARGET_CHANGED"));
	}

	// Update highlight circle
	UpdateTargetHighlight();

	// Log the change
	if (NewTargetGuid != 0)
	{
		UE_LOG(LogWowGameplay, Log, TEXT("Targeted entity GUID: %llu"), NewTargetGuid);
	}
	else
	{
		UE_LOG(LogWowGameplay, Log, TEXT("Target cleared"));
	}
}

void AWowGameplayController::UpdateTargetHighlight()
{
	if (TargetHighlightCircle)
	{
		TargetHighlightCircle->DestroyComponent();
		TargetHighlightCircle = nullptr;
	}

	AActor* Actor = SpawnedEntityActors.FindRef(TargetGuid);
	if (!IsValid(Actor) || !ConnectionManager || !UIManager) return;
	const auto* Entity = ConnectionManager->PacketHandler.EntityManager.Find(TargetGuid);
	const auto* Body = FindObjectFast<UBoxComponent>(Actor, TEXT("UnitSelection"));
	if (!Entity || !Body) return;
	auto* Texture = FWowTerrainMaterial::LoadBlpTexture(TEXT("Textures\\UnitSelectTexture.blp"), CachedMpq, CachedAssetCache);
	auto* Parent = LoadObject<UMaterial>(nullptr, TEXT("/Game/Materials/M_WowParticleAlpha"));
	if (!Texture || !Parent) return;

	// The BLP stores white RGB and the arc in its separate alpha plane.
	// Even at 70% radius the lower half is up to 40% opaque. Draw the
	// textured rim on an annulus so it cannot tint the ground inside.
	const auto Extent = Body->GetScaledBoxExtent();
	const double Radius = FMath::Max3(Extent.X, Extent.Y, double(Entity->GetFieldFloat(UnitField::BOUNDINGRADIUS) * FWowCoordinate::SCALE));
	const FColor Tint = UIManager->GetUnitSelectionColor(TargetGuid).ToFColor(false);
	TArray<FVector> Positions;
	TArray<FVector2D> UV;
	TArray<FColor> Colors;
	TArray<int32> Indices;
	constexpr int32 Sides = 64;
	constexpr double Radii[] = {.86, .90, 1.};
	for (int32 Side = 0; Side <= Sides; ++Side)
	{
		const double Angle = 2 * UE_DOUBLE_PI * Side / Sides;
		const FVector2D Direction(FMath::Cos(Angle), FMath::Sin(Angle));
		const FVector2D Arc(Direction.X, FMath::Abs(Direction.Y));
		// Fade in just inside the alpha peak at roughly 90% of the BLP radius.
		for (int32 Edge = 0; Edge < UE_ARRAY_COUNT(Radii); ++Edge)
		{
			const double Fraction = Radii[Edge];
			Positions.Add(FVector(Direction.X, Direction.Y, 0) * (Fraction * Radius));
			UV.Add(FVector2D(.5,.5) + Arc * (.5 * Fraction));
			Colors.Add(FColor(Tint.R, Tint.G, Tint.B, Edge==0 ? 0 : 220));
		}
		if (Side == Sides) break;
		for (int32 Band = 0; Band < 2; ++Band)
		{
			const int32 Inner = Side*3 + Band;
			Indices.Append({Inner,Inner+3,Inner+1,Inner+1,Inner+3,Inner+4});
		}
	}
	TargetHighlightCircle = NewObject<UProceduralMeshComponent>(Actor);
	auto* Material = UMaterialInstanceDynamic::Create(Parent, TargetHighlightCircle);
	Material->SetTextureParameterValue(TEXT("ParticleTexture"), Texture);
	TargetHighlightCircle->SetupAttachment(Actor->GetRootComponent());
	TargetHighlightCircle->SetAbsolute(false, true, true);
	TargetHighlightCircle->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	TargetHighlightCircle->SetCastShadow(false);
	TargetHighlightCircle->SetHiddenInSceneCapture(true);
	TargetHighlightCircle->bReceivesDecals = false;
	TargetHighlightCircle->CreateMeshSection(0, Positions, Indices, {}, UV, Colors, {}, false);
	TargetHighlightCircle->SetMaterial(0, Material);
	TargetHighlightCircle->RegisterComponent();
	AlignTargetHighlightToFloor();
}

void AWowGameplayController::AlignTargetHighlightToFloor()
{
	if (!IsValid(TargetHighlightCircle)) return;
	const auto* Actor = TargetHighlightCircle->GetOwner();
	FVector Feet = Actor->GetActorLocation();
	Feet.Z += NpcReferenceFeet.FindRef(TargetGuid);
	FHitResult Floor;
	if (FWowWorldCollision::FindFloor(GetWorld(), Feet, Actor, Floor, 60, 150))
		TargetHighlightCircle->SetWorldLocationAndRotation(Floor.ImpactPoint + Floor.ImpactNormal * 3., FRotationMatrix::MakeFromZ(Floor.ImpactNormal).Rotator());
	else
		TargetHighlightCircle->SetWorldLocationAndRotation(Feet + FVector(0,0,2), FRotator::ZeroRotator);
}

void AWowGameplayController::CreatePartyFrame()
{
	if (!ConnectionManager || PartyFrameWidget.IsValid() || (UIManager && UIManager->IsUILoaded()))
	{
		return;
	}

	// Create the party frame widget
	PartyFrameWidget = SNew(SWowPartyFrame)
		.ConnectionManager(ConnectionManager);

	// Add to viewport with proper positioning container
	if (GEngine && GEngine->GameViewport)
	{
		// Wrap in positioned overlay that passes clicks through
		TSharedRef<SWidget> PartyFrameContainer =
			SNew(SOverlay)
			.Visibility(EVisibility::SelfHitTestInvisible) // Pass clicks through to 3D world
			+ SOverlay::Slot()
			.HAlign(HAlign_Left)   // Top left positioning
			.VAlign(VAlign_Top)
			.Padding(20, 100, 0, 0)  // 20px from left, 100px from top (below minimap area)
			[
				PartyFrameWidget.ToSharedRef()
			];

		GEngine->GameViewport->AddViewportWidgetContent(
			PartyFrameContainer,
			50 // Z-order
		);
	}

	UE_LOG(LogWowGameplay, Log, TEXT("Created party frame widget"));
}

void AWowGameplayController::OnGroupUpdated()
{
	if (!ConnectionManager)
	{
		return;
	}

	// Create party frame if needed
	if (!PartyFrameWidget.IsValid())
	{
		CreatePartyFrame();
	}

	// Update party frame with new group data
	if (PartyFrameWidget.IsValid())
	{
		PartyFrameWidget->UpdatePartyInfo(ConnectionManager->PacketHandler.GroupInfo);
	}

	if (!ConnectionManager->PacketHandler.GroupInfo.IsEmpty())
	{
		if (ConnectionManager->PacketHandler.GroupInfo.GroupGuid != LastRaidGroupGuid)
		{
			LastRaidGroupGuid = ConnectionManager->PacketHandler.GroupInfo.GroupGuid;
			bRaidIconsRequested = false;
		}

		if (!bRaidIconsRequested)
		{
			ConnectionManager->SendRequestRaidTargetIcons();
			bRaidIconsRequested = true;
		}
	}
	else
	{
		bRaidIconsRequested = false;
		LastRaidGroupGuid = 0;
	}

	UE_LOG(LogWowGameplay, Log, TEXT("Group updated"));
}

void AWowGameplayController::OnRaidTargetsUpdated(const FWowRaidTargetState& RaidTargets)
{
	static_cast<void>(RaidTargets);
	if (!ConnectionManager || !PartyFrameWidget.IsValid())
	{
		return;
	}

	PartyFrameWidget->UpdatePartyInfo(ConnectionManager->PacketHandler.GroupInfo);
	UE_LOG(LogWowGameplay, Verbose, TEXT("Raid target icons updated"));
}

void AWowGameplayController::OnReadyCheckUpdated(const FWowReadyCheckState& ReadyCheck)
{
	static_cast<void>(ReadyCheck);
	if (!ConnectionManager || !PartyFrameWidget.IsValid())
	{
		return;
	}

	PartyFrameWidget->UpdatePartyInfo(ConnectionManager->PacketHandler.GroupInfo);
	UE_LOG(LogWowGameplay, Verbose, TEXT("Ready check state updated"));
}

void AWowGameplayController::CreateDuelStatusOverlay()
{
	if (DuelStatusViewportWidget.IsValid() || !GEngine || !GEngine->GameViewport)
	{
		return;
	}

	DuelStatusViewportWidget =
		SNew(SOverlay)
		.Visibility(EVisibility::SelfHitTestInvisible)
		+ SOverlay::Slot()
		.HAlign(HAlign_Center)
		.VAlign(VAlign_Top)
		.Padding(0.0f, 90.0f, 0.0f, 0.0f)
		[
			SAssignNew(DuelStatusBorder, SBorder)
			.Visibility(EVisibility::Collapsed)
			.BorderImage(FAppStyle::GetBrush("ToolPanel.GroupBorder"))
			.BorderBackgroundColor(FLinearColor(0.08f, 0.04f, 0.04f, 0.92f))
			.Padding(FMargin(12.0f, 8.0f))
			[
				SAssignNew(DuelStatusText, STextBlock)
				.ColorAndOpacity(FLinearColor::White)
				.Font(FAppStyle::GetFontStyle("NormalFont"))
				.Justification(ETextJustify::Center)
			]
		];

	GEngine->GameViewport->AddViewportWidgetContent(DuelStatusViewportWidget.ToSharedRef(), 190);
}

void AWowGameplayController::HideDuelInvite()
{
	if (DuelInviteViewportWidget.IsValid() && GEngine && GEngine->GameViewport)
	{
		GEngine->GameViewport->RemoveViewportWidgetContent(DuelInviteViewportWidget.ToSharedRef());
	}

	DuelInviteViewportWidget.Reset();
	DuelInviteWidget.Reset();
}

FString AWowGameplayController::GetPlayerDisplayName(uint64 Guid) const
{
	if (!ConnectionManager || Guid == 0)
	{
		return TEXT("");
	}

	const uint64 LocalPlayerGuid = ConnectionManager->PacketHandler.EntityManager.LocalPlayerGuid;
	if (Guid == LocalPlayerGuid)
	{
		const FString LocalPlayerName = ConnectionManager->GetCharacterName();
		if (!LocalPlayerName.IsEmpty())
		{
			return LocalPlayerName;
		}
	}

	if (const FString* CachedName = ConnectionManager->PacketHandler.PlayerNameCache.Find(Guid))
	{
		return *CachedName;
	}

	return FString::Printf(TEXT("Player %llu"), Guid);
}

void AWowGameplayController::MaybeRequestDuelPlayerName(const FWowDuelState& DuelState)
{
	if (!ConnectionManager || DuelState.InitiatorGuid == 0)
	{
		return;
	}

	const uint64 LocalPlayerGuid = ConnectionManager->PacketHandler.EntityManager.LocalPlayerGuid;
	if (DuelState.InitiatorGuid != LocalPlayerGuid
		&& !ConnectionManager->PacketHandler.PlayerNameCache.Contains(DuelState.InitiatorGuid)
		&& !PendingDuelNameQueries.Contains(DuelState.InitiatorGuid))
	{
		ConnectionManager->SendNameQuery(static_cast<int64>(DuelState.InitiatorGuid));
		PendingDuelNameQueries.Add(DuelState.InitiatorGuid);
	}
}

void AWowGameplayController::RefreshDuelUi()
{
	CreateDuelStatusOverlay();

	if (!ConnectionManager)
	{
		HideDuelInvite();
		if (DuelStatusBorder.IsValid())
		{
			DuelStatusBorder->SetVisibility(EVisibility::Collapsed);
		}
		return;
	}

	const FWowDuelState& DuelState = ConnectionManager->PacketHandler.CurrentDuel;
	MaybeRequestDuelPlayerName(DuelState);

	const uint64 LocalPlayerGuid = ConnectionManager->PacketHandler.EntityManager.LocalPlayerGuid;
	const bool bIncomingRequest = DuelState.CanAnswerInvite()
		&& DuelState.InitiatorGuid != 0
		&& DuelState.InitiatorGuid != LocalPlayerGuid;

	FString OpponentName;
	if (DuelState.bHasWinner)
	{
		const FString LocalPlayerName = ConnectionManager->GetCharacterName();
		if (!LocalPlayerName.IsEmpty())
		{
			if (DuelState.WinnerName == LocalPlayerName)
			{
				OpponentName = DuelState.LoserName;
			}
			else if (DuelState.LoserName == LocalPlayerName)
			{
				OpponentName = DuelState.WinnerName;
			}
		}
	}

	if (OpponentName.IsEmpty())
	{
		if (DuelState.InitiatorGuid != 0 && DuelState.InitiatorGuid != LocalPlayerGuid)
		{
			OpponentName = GetPlayerDisplayName(DuelState.InitiatorGuid);
		}
		else if (TargetGuid != 0 && TargetGuid != LocalPlayerGuid)
		{
			OpponentName = GetPlayerDisplayName(TargetGuid);
		}
	}

	if (bIncomingRequest)
	{
		if (!DuelInviteWidget.IsValid() && GEngine && GEngine->GameViewport)
		{
			DuelInviteWidget = SNew(SWowDuelInvite)
				.ConnectionManager(ConnectionManager)
				.ChallengerName(OpponentName.IsEmpty() ? TEXT("Unknown player") : OpponentName)
				.ArbiterGuid(static_cast<int64>(DuelState.ArbiterGuid))
				.OnClosed(FSimpleDelegate::CreateUObject(this, &AWowGameplayController::HideDuelInvite));

			DuelInviteViewportWidget =
				SNew(SOverlay)
				+ SOverlay::Slot()
				[
					SNew(SBorder)
					.BorderImage(FAppStyle::GetBrush("WhiteBrush"))
					.BorderBackgroundColor(FLinearColor(0.0f, 0.0f, 0.0f, 0.001f))
				]
				+ SOverlay::Slot()
				.HAlign(HAlign_Center)
				.VAlign(VAlign_Center)
				[
					DuelInviteWidget.ToSharedRef()
				];

			GEngine->GameViewport->AddViewportWidgetContent(DuelInviteViewportWidget.ToSharedRef(), 210);
		}
	}
	else
	{
		HideDuelInvite();
	}

	if (!DuelStatusBorder.IsValid() || !DuelStatusText.IsValid())
	{
		return;
	}

	FString StatusMessage;
	if (DuelState.IsRequestPending() && DuelState.InitiatorGuid == LocalPlayerGuid)
	{
		StatusMessage = OpponentName.IsEmpty()
			? TEXT("Duel request sent.")
			: FString::Printf(TEXT("Duel request sent to %s."), *OpponentName);
	}
	else if (DuelState.IsCountdownActive())
	{
		const int32 SecondsRemaining = FMath::Max(1, FMath::CeilToInt(DuelState.GetCountdownRemainingSeconds()));
		StatusMessage = OpponentName.IsEmpty()
			? FString::Printf(TEXT("Duel begins in %d."), SecondsRemaining)
			: FString::Printf(TEXT("Duel with %s begins in %d."), *OpponentName, SecondsRemaining);
	}
	else if (DuelState.IsInProgress())
	{
		StatusMessage = DuelState.bInBounds
			? (OpponentName.IsEmpty() ? TEXT("Duel in progress.") : FString::Printf(TEXT("Dueling %s."), *OpponentName))
			: TEXT("Return to the duel area.");
	}
	else if (DuelState.ShouldShowCompletionText())
	{
		if (DuelState.bHasWinner)
		{
			const FString LocalPlayerName = ConnectionManager->GetCharacterName();
			if (!LocalPlayerName.IsEmpty() && DuelState.WinnerName == LocalPlayerName)
			{
				StatusMessage = DuelState.ResultReason == WowDuelResultReason::FLED
					? FString::Printf(TEXT("You win. %s fled the duel."), *DuelState.LoserName)
					: FString::Printf(TEXT("You defeat %s in a duel."), *DuelState.LoserName);
			}
			else if (!LocalPlayerName.IsEmpty() && DuelState.LoserName == LocalPlayerName)
			{
				StatusMessage = DuelState.ResultReason == WowDuelResultReason::FLED
					? FString::Printf(TEXT("You fled the duel with %s."), *DuelState.WinnerName)
					: FString::Printf(TEXT("%s defeats you in a duel."), *DuelState.WinnerName);
			}
			else
			{
				StatusMessage = DuelState.ResultReason == WowDuelResultReason::FLED
					? FString::Printf(TEXT("%s wins the duel. %s fled."), *DuelState.WinnerName, *DuelState.LoserName)
					: FString::Printf(TEXT("%s defeats %s in a duel."), *DuelState.WinnerName, *DuelState.LoserName);
			}
		}
		else if (DuelState.bInterrupted)
		{
			StatusMessage = TEXT("Duel canceled.");
		}
		else
		{
			StatusMessage = TEXT("Duel complete.");
		}
	}

	const bool bShowStatus = !StatusMessage.IsEmpty();
	DuelStatusText->SetText(FText::FromString(StatusMessage));
	DuelStatusBorder->SetVisibility(bShowStatus ? EVisibility::HitTestInvisible : EVisibility::Collapsed);
}

void AWowGameplayController::MaybeApplyDebugDuelPreview()
{
	if (bDebugDuelPreviewApplied || DebugDuelPreviewMode.IsEmpty() || !ConnectionManager || !GetWorld())
	{
		return;
	}

	if (GetWorld()->GetTimeSeconds() < 5.0f)
	{
		return;
	}

	if (ConnectionManager->PacketHandler.CurrentDuel.Phase != EWowDuelPhase::None)
	{
		return;
	}

	const uint64 PreviewInitiatorGuid = 0x1122334455667788ULL;
	ConnectionManager->PacketHandler.PlayerNameCache.FindOrAdd(PreviewInitiatorGuid) = TEXT("DuelPreview");

	FWowDuelState& DuelState = ConnectionManager->PacketHandler.CurrentDuel;
	DuelState.BeginRequest(0x8877665544332211ULL, PreviewInitiatorGuid);

	if (DebugDuelPreviewMode.Equals(TEXT("countdown"), ESearchCase::IgnoreCase))
	{
		DuelState.BeginCountdown(5.0);
	}
	else if (DebugDuelPreviewMode.Equals(TEXT("winner"), ESearchCase::IgnoreCase))
	{
		DuelState.SetWinner(WowDuelResultReason::WON,
			ConnectionManager->GetCharacterName().IsEmpty() ? TEXT("Player") : ConnectionManager->GetCharacterName(),
			TEXT("DuelPreview"));
	}
	else if (DebugDuelPreviewMode.Equals(TEXT("forfeit"), ESearchCase::IgnoreCase))
	{
		DuelState.SetWinner(WowDuelResultReason::FLED, TEXT("DuelPreview"),
			ConnectionManager->GetCharacterName().IsEmpty() ? TEXT("Player") : ConnectionManager->GetCharacterName());
	}

	ConnectionManager->PacketHandler.OnDuelUpdated.Broadcast(DuelState);
	bDebugDuelPreviewApplied = true;

	UE_LOG(LogWowGameplay, Log, TEXT("Applied debug duel preview mode '%s'"), *DebugDuelPreviewMode);
}

void AWowGameplayController::OnDuelUpdated(const FWowDuelState& DuelState)
{
	RefreshDuelUi();

	if (!ChatWindow.IsValid())
	{
		return;
	}

	const uint64 LocalPlayerGuid = ConnectionManager
		? ConnectionManager->PacketHandler.EntityManager.LocalPlayerGuid
		: 0;
	const FString ChallengerName = GetPlayerDisplayName(DuelState.InitiatorGuid);

	if (DuelState.IsRequestPending())
	{
		if (DuelState.InitiatorGuid == LocalPlayerGuid)
		{
			ChatWindow->AddCombatMessage(TEXT("Duel request sent."), FLinearColor::Yellow);
		}
		else
		{
			ChatWindow->AddCombatMessage(
				FString::Printf(TEXT("%s has challenged you to a duel."), *ChallengerName),
				FLinearColor(1.0f, 0.75f, 0.2f));
		}
	}
	else if (DuelState.IsCountdownActive())
	{
		ChatWindow->AddCombatMessage(TEXT("Duel countdown started."), FLinearColor(1.0f, 0.75f, 0.2f));
	}
	else if (DuelState.IsInProgress() && !DuelState.bInBounds)
	{
		ChatWindow->AddCombatMessage(TEXT("You have left the duel area."), FLinearColor::Red);
	}
	else if (DuelState.IsInProgress() && DuelState.bInBounds)
	{
		ChatWindow->AddCombatMessage(TEXT("Duel in progress."), FLinearColor::Yellow);
	}
	else if (DuelState.bHasWinner)
	{
		const FString ResultMessage = DuelState.ResultReason == WowDuelResultReason::FLED
			? FString::Printf(TEXT("%s wins the duel after %s fled."), *DuelState.WinnerName, *DuelState.LoserName)
			: FString::Printf(TEXT("%s defeats %s in a duel."), *DuelState.WinnerName, *DuelState.LoserName);
		ChatWindow->AddCombatMessage(ResultMessage, FLinearColor::Yellow);
	}
	else if (DuelState.IsComplete() && DuelState.bInterrupted)
	{
		ChatWindow->AddCombatMessage(TEXT("Duel canceled."), FLinearColor::Yellow);
	}
}

void AWowGameplayController::OnGroupInviteReceived(const FString& InviterName)
{
	UE_LOG(LogWowGameplay, Log, TEXT("Group invite received from %s"), *InviterName);
	if(UIManager && UIManager->IsUILoaded()) {FireUIEvent(TEXT("PARTY_INVITE_REQUEST"),{InviterName}); return;}

	// Close any existing invite dialog
	if (PartyInviteWidget.IsValid())
	{
		// For party invites, the widget manages its own lifecycle and will auto-remove
		PartyInviteWidget.Reset();
	}

	// Create and show new invite dialog
	PartyInviteWidget = SNew(SWowPartyInvite)
		.ConnectionManager(ConnectionManager)
		.InviterName(InviterName);

	if (GEngine && GEngine->GameViewport)
	{
		// Wrap in positioned overlay for center positioning
		TSharedRef<SWidget> PartyInviteContainer =
			SNew(SOverlay)
			.Visibility(EVisibility::SelfHitTestInvisible) // Pass clicks through to 3D world (except the widget itself)
			+ SOverlay::Slot()
			.HAlign(HAlign_Center)  // Center positioning
			.VAlign(VAlign_Center)
			[
				PartyInviteWidget.ToSharedRef()
			];

		GEngine->GameViewport->AddViewportWidgetContent(
			PartyInviteContainer,
			100 // High Z-order to appear on top
		);
	}
}

void AWowGameplayController::OnPartyCommandResult(uint8 Command, const FString& PlayerName, uint8 Result)
{
    UE_LOG(LogWowGameplay,Log,TEXT("Party result: command=%u member=%s result=%u"),Command,*PlayerName,Result);
    if(!Result) return;
    if(Result==27) {FireUIEvent(TEXT("VOTE_KICK_REASON_NEEDED"),{PlayerName}); return;}
    static const TCHAR* Keys[]={TEXT(""),TEXT("ERR_BAD_PLAYER_NAME_S"),TEXT("ERR_TARGET_NOT_IN_GROUP_S"),TEXT("ERR_TARGET_NOT_IN_INSTANCE_S"),TEXT("ERR_GROUP_FULL"),TEXT("ERR_ALREADY_IN_GROUP_S"),TEXT("ERR_NOT_IN_GROUP"),TEXT("ERR_NOT_LEADER"),TEXT("ERR_PLAYER_WRONG_FACTION"),TEXT("ERR_IGNORING_YOU_S"),TEXT(""),TEXT(""),TEXT("ERR_LFG_PENDING"),TEXT("ERR_INVITE_RESTRICTED"),TEXT("ERR_INVITE_IN_COMBAT"),TEXT("ERR_INVITE_UNKNOWN_REALM"),TEXT("ERR_INVITE_NO_PARTY_SERVER"),TEXT("ERR_INVITE_PARTY_BUSY"),TEXT("ERR_PARTY_TARGET_AMBIGUOUS"),TEXT("ERR_PARTY_LFG_INVITE_RAID_LOCKED"),TEXT("ERR_PARTY_LFG_BOOT_LIMIT"),TEXT("ERR_PARTY_LFG_BOOT_COOLDOWN_S"),TEXT("ERR_PARTY_LFG_BOOT_IN_PROGRESS"),TEXT("ERR_PARTY_LFG_BOOT_TOO_FEW_PLAYERS"),TEXT("ERR_PARTY_LFG_BOOT_NOT_ELIGIBLE_S"),TEXT("ERR_RAID_DISALLOWED_BY_LEVEL"),TEXT("ERR_PARTY_LFG_BOOT_IN_COMBAT"),TEXT("ERR_VOTE_KICK_REASON_NEEDED"),TEXT("ERR_PARTY_LFG_BOOT_DUNGEON_COMPLETE"),TEXT("ERR_PARTY_LFG_BOOT_LOOT_ROLLS"),TEXT("ERR_PARTY_LFG_TELEPORT_IN_COMBAT")};
    const FString Key=Result==14 && Command==4?TEXT("ERR_GROUP_SWAP_FAILED"):Result<UE_ARRAY_COUNT(Keys)?Keys[Result]:TEXT("");
    const auto* Events=UIManager?UIManager->GetEventSystem():nullptr;
    FString Message=Events && !Key.IsEmpty()?Events->ResolveText(Key):FString();
    if(Message.IsEmpty() || Message==Key) Message=TEXT("The group command could not be completed.");
    Message.ReplaceInline(TEXT("%s"),*PlayerName);
    Message.ReplaceInline(TEXT("%d"),*FString::FromInt(ConnectionManager?ConnectionManager->PacketHandler.LastPartyCommandValue:0));
    FireUIEvent(TEXT("UI_ERROR_MESSAGE"),{Message});
    if(ChatWindow.IsValid()) ChatWindow->AddCombatMessage(Message,FLinearColor::Yellow);
}

void AWowGameplayController::OnTaxiNodesShown(uint64 NpcGuid, uint32 CurrentNodeId)
{
	UE_LOG(LogWowGameplay, Log, TEXT("Taxi nodes shown by NPC %llu, current node: %d"),
		NpcGuid, CurrentNodeId);

	if (UIManager && UIManager->IsUILoaded() && UIManager->GetFrameManager()->FindFrame(TEXT("TaxiFrame")) >= 0 &&
		!ConnectionManager->PacketHandler.TaxiData.VisibleNodes.IsEmpty())
	{
		FireUIEvent(TEXT("TAXIMAP_OPENED"));
		return;
	}

	// Create taxi map widget if needed
	if (!TaxiMapWidget.IsValid())
	{
		TaxiMapWidget = SNew(SWowTaxiMap)
			.ConnectionManager(ConnectionManager);

		if (GEngine && GEngine->GameViewport)
		{
			// Wrap in positioned overlay that passes clicks through when not interacting
			TSharedRef<SWidget> TaxiMapContainer =
				SNew(SOverlay)
				.Visibility(EVisibility::SelfHitTestInvisible) // Pass clicks through to 3D world when taxi map is closed
				+ SOverlay::Slot()
				[
					TaxiMapWidget.ToSharedRef()
				];

			GEngine->GameViewport->AddViewportWidgetContent(
				TaxiMapContainer,
				200 // Very high Z-order for full screen overlay
			);
		}
	}

	// Show the taxi map with current data
	if (TaxiMapWidget.IsValid())
	{
		TaxiMapWidget->ShowTaxiMap(ConnectionManager->PacketHandler.TaxiData);
	}
}

void AWowGameplayController::OnTaxiActivateReply(uint8 Result)
{
	const TCHAR* ResultName = TEXT("Unknown");
	switch (Result)
	{
	case 0: ResultName = TEXT("Success"); break;
	case 1: ResultName = TEXT("Unspecified error"); break;
	case 2: ResultName = TEXT("No such path"); break;
	case 3: ResultName = TEXT("Not enough money"); break;
	case 4: ResultName = TEXT("Too far away"); break;
	case 5: ResultName = TEXT("No vendor nearby"); break;
	default: break;
	}

	UE_LOG(LogWowGameplay, Log, TEXT("Taxi activate result: %s"), ResultName);

	if (Result != 0)
	{
		FireUIEvent(TEXT("UI_ERROR_MESSAGE"), {FString::Printf(TEXT("Cannot use taxi: %s"), ResultName)});
		// Show error message
		if (ChatWindow.IsValid())
		{
			FString Message = FString::Printf(TEXT("Cannot use taxi: %s"), ResultName);
			ChatWindow->AddCombatMessage(Message, FLinearColor::Red);
		}
	}
	else
	{
		ConnectionManager->PacketHandler.TaxiData.Clear();
		FireUIEvent(TEXT("TAXIMAP_CLOSED"));
		// Success - player should start flying
		// Close taxi map
		if (TaxiMapWidget.IsValid())
		{
			TaxiMapWidget->CloseTaxiMap();
		}

		// Add flight message
		if (ChatWindow.IsValid())
		{
			ChatWindow->AddCombatMessage(TEXT("You are now on a flight path"), FLinearColor::Green);
		}
	}
}

void AWowGameplayController::OnToggleMap()
{
	if(!IsWowUiConsumingKeyboardInput() && UIManager) UIManager->MapCommand(0);
}

void AWowGameplayController::CastSpellFromSlot(int32 SlotIndex)
{
	if (!ConnectionManager) return;
	int32 AbsoluteSlot=ConnectionManager->GetVisibleActionSlot(SlotIndex);
	if (ConnectionManager->PacketHandler.HasControlledVehicleActionBar())
	{
		ExecuteActionSlot(AbsoluteSlot);
		return;
	}
	if (UIManager && UIManager->GetFrameManager() && UIManager->GetEventSystem())
	{
		const bool bBonusPage = ConnectionManager->GetActionBarPage() == 1 && ConnectionManager->GetBonusActionOffset() > 0;
		const FString Name = FString::Printf(TEXT("%s%d"), bBonusPage ? TEXT("BonusActionButton") : TEXT("ActionButton"), SlotIndex + 1);
		const auto Handle=UIManager->GetFrameManager()->FindFrame(Name);
		const FString Action=UIManager->GetEventSystem()->GetFrameAttribute(Handle,TEXT("action"));
		if (!Action.IsEmpty()) AbsoluteSlot=FCString::Atoi(*Action)-1;
	}
	ExecuteActionSlot(AbsoluteSlot);
}

void AWowGameplayController::ExecuteActionSlot(int32 SlotIndex)
{
	if (!ConnectionManager)
	{
		return;
	}

	uint32 PackedAction = ConnectionManager->GetActionSlotData(SlotIndex);
	uint32 ActionId = PackedAction & 0x00FFFFFF;
	uint8 ActionType = (PackedAction >> 24) & 0xFF;

	UE_LOG(LogWowGameplay, Log, TEXT("CastSpellFromSlot: slot=%d packed=0x%08X actionId=%u type=%u"),
		SlotIndex, PackedAction, ActionId, ActionType);

	if (ActionId == 0) return;

	if (ConnectionManager->UseActionSlot(SlotIndex))
	{
		FireUIEvent(TEXT("ACTIONBAR_UPDATE_STATE"));
	}
	else if (ActionType == 128) // Item
	{
		UE_LOG(LogWowGameplay, Log, TEXT("CastSpellFromSlot: item use not implemented (item=%u)"), ActionId);
	}
	else if (ActionType == 64) // Macro
	{
		UE_LOG(LogWowGameplay, Log, TEXT("CastSpellFromSlot: macro not implemented (macro=%u)"), ActionId);
	}
}

void AWowGameplayController::OnPlayerNameReceived(uint64 Guid, const FString& Name)
{
    if (ConnectionManager)
    {
        auto& Calendar = ConnectionManager->PacketHandler.Calendar;
        if (Calendar.NameQueryAfter.Remove(Guid))
        {
            if (Calendar.Events.ContainsByPredicate([Guid](const auto& Event) { return Event.Creator == Guid; }))
                FireUIEvent(TEXT("CALENDAR_UPDATE_EVENT_LIST"));
            if (Calendar.Details && Calendar.Details->Creator == Guid)
                FireUIEvent(TEXT("CALENDAR_UPDATE_EVENT"));
            else if (Calendar.Details && Calendar.Details->Guests.ContainsByPredicate([Guid](const auto& Guest) { return Guest.Guid == Guid; }))
                FireUIEvent(TEXT("CALENDAR_UPDATE_INVITE_LIST"));
        }
    }
    if(ConnectionManager && ConnectionManager->PacketHandler.CurrentTrade.bTradeOpen && ConnectionManager->PacketHandler.CurrentTrade.TraderGuid==Guid)
    {
        FireUIEvent(TEXT("TRADE_UPDATE"));
        if(UIManager && UIManager->GetEventSystem()) { const auto& T=ConnectionManager->PacketHandler.CurrentTrade; UIManager->GetEventSystem()->FireEventNumbers(TEXT("TRADE_ACCEPT_UPDATE"),{T.bLocalAccepted?1.:0.,T.bTargetAccepted?1.:0.}); }
    }
    if(ConnectionManager && ConnectionManager->PacketHandler.CurrentMailboxGuid) FireUIEvent(TEXT("MAIL_INBOX_UPDATE"));
	// TODO: Update nameplate for matching entity
	UE_LOG(LogWowGameplay, Log, TEXT("Received player name: GUID=%llu Name=%s"), Guid, *Name);
	PendingDuelNameQueries.Remove(Guid);
	if (DuelInviteWidget.IsValid())
	{
		HideDuelInvite();
	}
	RefreshDuelUi();
}

void AWowGameplayController::OnCreatureNameReceived(uint32 Entry, const FString& Name, const FString& Title)
{
    if (ConnectionManager && ConnectionManager->PacketHandler.Stable.HasEntry(Entry))
        FireUIEvent(TEXT("PET_STABLE_UPDATE"));
    if(ConnectionManager && ConnectionManager->PacketHandler.CurrentMailboxGuid) FireUIEvent(TEXT("MAIL_INBOX_UPDATE"));
	if (ConnectionManager)
	{
        auto& Entities = ConnectionManager->PacketHandler.EntityManager;
        const auto* Target = Entities.Find(TargetGuid);
        if (Target && !Target->IsPlayer() && Target->Entry==Entry)
        {
            FireUIEvent(TEXT("UNIT_NAME_UPDATE"),{TEXT("target")});
            FireUIEvent(TEXT("UNIT_CLASSIFICATION_CHANGED"),{TEXT("target")});
        }
        if (const auto* LocalPlayerUnit = Entities.GetLocalPlayer())
        {
            const uint64 Charm = LocalPlayerUnit->GetField64(UnitField::CHARM);
            const auto* Pet = Entities.FindUnit(Charm ? Charm : LocalPlayerUnit->GetField64(UnitField::SUMMON));
            if (Pet && !Pet->IsPlayer() && Pet->Entry == Entry)
                FireUIEvent(TEXT("UNIT_NAME_UPDATE"), {TEXT("pet")});
        }
		for (const auto& Pair : SpawnedEntityActors)
		{
			const auto* Entity = Entities.Find(Pair.Key);
			if (Entity && Entity->Entry == Entry && IsValid(Pair.Value)) ApplyUnitScale(Pair.Value, *Entity);
		}
	}
	// TODO: Update nameplate for matching entities
	UE_LOG(LogWowGameplay, Log, TEXT("Received creature name: Entry=%u Name=%s Title=%s"), Entry, *Name, *Title);
}

void AWowGameplayController::OnSpellFailure(uint64 CasterGuid, uint32 SpellId, uint8 FailureReason)
{
	if (!ConnectionManager) return;
	const auto* Failure=ConnectionManager->PacketHandler.CastFailures.Find(CasterGuid);
	if(Failure) StopAuthoredCastEffects(CasterGuid,SpellId,Failure->Counter);
	if(const auto* Active=ConnectionManager->PacketHandler.Casts.Find(CasterGuid))
	{
		if(Active->Spell!=SpellId || (Failure && Active->Counter!=Failure->Counter)) return;
	}

	const uint64 LocalGuid = ConnectionManager->PacketHandler.EntityManager.LocalPlayerGuid;

	if (CasterGuid == LocalGuid)
	{
		// Our spell cast failed
		bIsCasting = false;
		CurrentSpellId = 0;
		CastStartTime = 0.0f;
		CastDuration = 0.0f;

		// AzerothCore reports these ordinary gameplay outcomes through the same
		// callback as unexpected failures. Preserve the client-facing error.
		constexpr uint8 SpellFailedBadTargets = 12;
		constexpr uint8 SpellFailedDontReport = 27;
		constexpr uint8 SpellFailedInterrupted = 40;
		constexpr uint8 SpellFailedNotReady = 67;
		if (!FailureReason)
		{
			// A public cancellation can arrive before the private diagnostic.
			UE_LOG(LogWowGameplay, Verbose, TEXT("Spell %u ended without a public reason"), SpellId);
		}
		else if (FailureReason == SpellFailedDontReport)
		{
			// Suppressed triggered spells still end matching cast visuals.
			UE_LOG(LogWowGameplay, Verbose, TEXT("Silent spell result for %u"), SpellId);
		}
		else if (FailureReason == SpellFailedInterrupted)
		{
			UE_LOG(LogWowGameplay, Log, TEXT("Spell %u interrupted"), SpellId);
		}
		else if (FailureReason == SpellFailedNotReady)
		{
			UE_LOG(LogWowGameplay, Log, TEXT("Spell %u is still on cooldown"), SpellId);
		}
		else if (FailureReason == SpellFailedBadTargets)
		{
			UE_LOG(LogWowGameplay, Log, TEXT("Spell %u rejected for invalid targets"), SpellId);
		}
		else
		{
			// Keep the diagnostic and use the same result table as the combat log.
			// Named rejections such as a missing reagent are ordinary gameplay.
			const TCHAR* Key = FWowPacketHandler::SpellFailureKey(FailureReason);
			if (FCString::Strcmp(Key, TEXT("SPELL_FAILED_ERROR")) == 0 ||
				FCString::Strcmp(Key, TEXT("SPELL_FAILED_UNKNOWN")) == 0)
			{
				UE_LOG(LogWowGameplay, Warning, TEXT("Spell %u failed with reason %u"), SpellId, FailureReason);
			}
			else
			{
				UE_LOG(LogWowGameplay, Log, TEXT("Spell %u rejected with %s (%u)"), SpellId, Key, FailureReason);
			}
		}

		// Hide cast bar widget
		if (CastBarWidget.IsValid())
		{
			CastBarWidget->StopCast();
		}

		// Return to idle animation for local player
		if (AWowPlayerCharacter* PlayerChar = Cast<AWowPlayerCharacter>(GetPawn()))
		{
			if (UWowAnimationController* AnimController = PlayerChar->AnimationController)
			{
				AnimController->StopSpellAnimation();
				UE_LOG(LogWowGameplay, Log, TEXT("Returning local player to idle animation after spell failure"));
			}
		}

		// Remove hand glow effects
		RemoveCastGlowEffects(CasterGuid);

		// The packet handler delivers the localized reason separately from cast state.
	}
	else
	{
		// Return other entity to idle animation
		if (TObjectPtr<AActor>* FoundActor = SpawnedEntityActors.Find(CasterGuid))
		{
			if (AActor* CasterActor = FoundActor->Get())
			{
				if (UWowAnimationController* AnimController = FWowCharacterBuilder::GetAnimationController(CasterActor))
				{
					AnimController->StopSpellAnimation();
					UE_LOG(LogWowGameplay, Log, TEXT("Returning entity %llu to idle animation after spell failure"), CasterGuid);
				}
			}
		}

		UE_LOG(LogWowGameplay, Log, TEXT("Entity %llu spell %u failed"), CasterGuid, SpellId);

		// Remove hand glow effects for other entities
		RemoveCastGlowEffects(CasterGuid);
	}
}

void AWowGameplayController::OnAttackerStateUpdate(uint64 AttackerGuid, uint64 VictimGuid, uint32 HitInfo, uint32 Damage)
{
	if (!ConnectionManager) return;

	UE_LOG(LogWowGameplay, Log, TEXT("Combat: Attacker %llu hit target %llu for %u damage (hitInfo=0x%08X)"),
		AttackerGuid, VictimGuid, Damage, HitInfo);

	// Show floating combat text
	TObjectPtr<AActor>* TargetActorPtr = SpawnedEntityActors.Find(VictimGuid);
	if (TargetActorPtr && *TargetActorPtr && Damage > 0)
	{
		FWowFloatingTextInfo TextInfo;
		TextInfo.Text = FString::Printf(TEXT("%u"), Damage);
		TextInfo.Duration = 2.0f;
		TextInfo.Speed = 100.0f;
		TextInfo.FontSize = 32.0f;

		// Color based on hit info (simplified)
		const uint64 LocalGuid = ConnectionManager->PacketHandler.EntityManager.LocalPlayerGuid;
		if (AttackerGuid == LocalGuid)
		{
			// Our damage - white for physical, colored for schools
			TextInfo.Color = FLinearColor::White;
		}
		else if (VictimGuid == LocalGuid)
		{
			// Damage to us - red
			TextInfo.Color = FLinearColor::Red;
		}
		else
		{
			// Other damage - gray
			TextInfo.Color = FLinearColor(0.7f, 0.7f, 0.7f, 1.0f);
		}

		// WotLK HITINFO_CRITICALHIT is bit 9.
		if (HitInfo & 0x200)
		{
			TextInfo.Text += TEXT("!");
			TextInfo.Color = FLinearColor::Yellow;
			TextInfo.FontSize = 40.0f;
		}

		UWowFloatingText::SpawnFloatingText(*TargetActorPtr, TextInfo);

		UE_LOG(LogWowGameplay, Log, TEXT("Spawned floating damage text: %s"), *TextInfo.Text);
	}

	// Play attack animation on the attacker
	const uint64 LocalGuid2 = ConnectionManager->PacketHandler.EntityManager.LocalPlayerGuid;
	AActor* AttackerActor = SpellActor(AttackerGuid);
	if (AttackerGuid!=LocalGuid2)
		if (const auto* Attacker=ConnectionManager->PacketHandler.EntityManager.Find(AttackerGuid)) UpdateEntityFacing(*Attacker,AttackerActor);
	AWowPlayerCharacter* AttackingPlayer = Cast<AWowPlayerCharacter>(AttackerActor);
	UWowAnimationController* AttackerAnim = AttackingPlayer ? AttackingPlayer->AnimationController.Get()
		: FWowCharacterBuilder::GetAnimationController(AttackerActor);
	const auto& Handler = ConnectionManager->PacketHandler;
	if (const auto* Attacker = Handler.EntityManager.Find(AttackerGuid); Attacker && AttackerAnim)
	{
		const bool Offhand = (HitInfo & 0x4) != 0;
		const auto Attack = static_cast<EWowAnimId>(GetMeleeSequences(Handler,*Attacker,Offhand).Attack);
		AttackerAnim->PlayAttackAnimation(Offhand ? EWowAnimId::AttackOffhand : Attack);
	}

	// Play wound/hit reaction animation on the victim
	if (Damage > 0 && VictimGuid != LocalGuid2)
	{
		if (TObjectPtr<AActor>* VictimActorPtr = SpawnedEntityActors.Find(VictimGuid))
		{
			if (AActor* VictimActor = VictimActorPtr->Get())
			{
				if (UWowAnimationController* AnimController = FWowCharacterBuilder::GetAnimationController(VictimActor))
				{
					AnimController->PlayWoundAnimation();
				}
			}
		}
	}
	else if (Damage > 0 && VictimGuid == LocalGuid2)
	{
		// Local player hit reaction
		if (AWowPlayerCharacter* PlayerChar = Cast<AWowPlayerCharacter>(GetPawn()))
		{
			if (UWowAnimationController* AnimController = PlayerChar->AnimationController)
			{
				AnimController->PlayWoundAnimation();
			}
		}
	}

	// Check if our auto-attack target died — stop auto-attack
	if (bIsAutoAttacking && VictimGuid == AutoAttackTargetGuid)
	{
		const FWowEntity* VictimEntity = ConnectionManager->PacketHandler.EntityManager.Find(VictimGuid);
		if (VictimEntity && VictimEntity->GetMaxHealth() > 0 && VictimEntity->GetHealth() <= 0)
		{
			StopAutoAttack();
			UE_LOG(LogWowGameplay, Log, TEXT("Auto-attack target %llu died, stopping attack"), VictimGuid);
		}
	}

	// Typed combat-log dispatch comes from the parsed protocol entry.
}


void AWowGameplayController::OnChatMessage(uint8 Type, uint32 Language, uint64 SenderGuid, const FString& SenderName, const FString& Message, const FString& Channel, uint32 Achievement, uint32 SenderContext)
{
	// Forward to chat window if available
	if (ChatWindow.IsValid())
	{
		ChatWindow->AddChatMessage(Type, Language, SenderGuid, SenderName, Message, Channel);
	}
	else
	{
		// Fallback to combat log for now
		AddCombatMessage(Message, FLinearColor::White);
	}

    if (UIManager && UIManager->GetEventSystem())
        UIManager->GetEventSystem()->FireChatMessage(Type, Language, SenderGuid, SenderName, Message, Channel, Achievement, FString(), SenderContext);
}

void AWowGameplayController::OnQuestRewarded(uint32 QuestId, uint32 Experience)
{
	if (!UIManager || !UIManager->GetEventSystem() || !ConnectionManager) return;
	const auto& Packets = ConnectionManager->PacketHandler;
	const auto* Quest = Packets.QuestTemplates.Find(QuestId);
	FString Title = Quest ? Quest->Title : FString();
	if (Title.IsEmpty() && Packets.QuestDetails.QuestId == QuestId)
		Title = Packets.QuestDetails.Title;

	const auto* Events = UIManager->GetEventSystem();
	if (!Title.IsEmpty())
		OnChatMessage(0, 0, 0, FString(), Events->ResolveText(TEXT("ERR_QUEST_COMPLETE_S")).Replace(TEXT("%s"), *Title), FString(), 0);
	if (Experience)
		OnChatMessage(0, 0, 0, FString(), Events->ResolveText(TEXT("ERR_QUEST_REWARD_EXP_I")).Replace(TEXT("%d"), *LexToString(Experience)), FString(), 0);
    const auto& Reward = Packets.LastQuestReward;
    if (Reward.Money > 0)
    {
        TArray<FString> Coins;
        const auto AddCoin = [&](int32 Amount, const TCHAR* Key)
        {
            if (Amount) Coins.Add(Events->ResolveText(Key).Replace(TEXT("%d"), *LexToString(Amount)));
        };
        AddCoin(Reward.Money / 10000, TEXT("GOLD_AMOUNT"));
        AddCoin(Reward.Money / 100 % 100, TEXT("SILVER_AMOUNT"));
        AddCoin(Reward.Money % 100, TEXT("COPPER_AMOUNT"));
        const FString Text = Events->ResolveText(TEXT("ERR_QUEST_REWARD_MONEY_S")).Replace(TEXT("%s"), *FString::Join(Coins, TEXT(", ")));
        OnChatMessage(0, 0, 0, {}, Text, {}, 0);
    }
    const auto Award = [&](uint32 Amount, uint8 ChatType, const TCHAR* Key)
    {
        if (!Amount) return;
        const FString Text = Events->ResolveText(Key).Replace(TEXT("%d"), *LexToString(Amount));
        OnChatMessage(ChatType, 0, 0, {}, Text, {}, 0);
    };
    Award(Reward.HonorTenths / 10, 0x22, TEXT("COMBATLOG_HONORAWARD"));
    Award(Reward.Talents, 0x1c, TEXT("LEVEL_UP_CHAR_POINTS"));
    Award(Reward.ArenaPoints, 0x32, TEXT("COMBATLOG_ARENAPOINTSAWARD"));
}

void AWowGameplayController::OnQuestInvalid(uint32 Reason)
{
    const TCHAR* MessageKey = TEXT("ERR_QUEST_NEED_PREREQS");
    switch (Reason)
    {
        case 1: MessageKey = TEXT("ERR_QUEST_FAILED_LOW_LEVEL"); break;
        case 6: MessageKey = TEXT("ERR_QUEST_FAILED_WRONG_RACE"); break;
        case 7: MessageKey = TEXT("ERR_QUEST_ALREADY_DONE"); break;
        case 12: MessageKey = TEXT("ERR_QUEST_ONLY_ONE_TIMED"); break;
        case 13:
        case 18: MessageKey = TEXT("ERR_QUEST_ALREADY_ON"); break;
        case 16: MessageKey = TEXT("ERR_QUEST_FAILED_EXPANSION"); break;
        case 21: MessageKey = TEXT("ERR_QUEST_FAILED_MISSING_ITEMS"); break;
        case 23: MessageKey = TEXT("ERR_QUEST_FAILED_NOT_ENOUGH_MONEY"); break;
        case 26: MessageKey = TEXT("ERR_QUEST_FAILED_TOO_MANY_DAILY_QUESTS_I"); break;
        case 27: MessageKey = TEXT("ERR_QUEST_FAILED_CAIS"); break;
        case 29: MessageKey = TEXT("ERR_QUEST_ALREADY_DONE_DAILY"); break;
    }
    ShowQuestFailure(0, MessageKey);
    FinishRejectedQuestDialog(0);
}

void AWowGameplayController::OnQuestFailed(uint32 QuestId, uint32 Reason)
{
    switch (Reason)
    {
        case 4:
        case 16:
        case 50:
            ShowQuestFailure(QuestId, TEXT("ERR_QUEST_FAILED_BAG_FULL_S"));
            if (const auto* Events = UIManager ? UIManager->GetEventSystem() : nullptr)
                FireUIEvent(TEXT("UI_ERROR_MESSAGE"), {Events->ResolveText(TEXT("ERR_INV_FULL"))});
            break;
        case 17:
            ShowQuestFailure(QuestId, TEXT("ERR_QUEST_FAILED_MAX_COUNT_S"));
            break;
        case 74:
            ShowQuestFailure(QuestId, TEXT("ERR_QUEST_FAILED_TOO_MANY_DAILY_QUESTS_I"));
            break;
        default:
            if (ConnectionManager)
            {
                const auto* Entry = ConnectionManager->PacketHandler.QuestLog.FindByPredicate(
                    [QuestId](const auto& Quest) { return Quest.QuestId == QuestId; });
                if (!Entry || !Entry->bTimerExpired) ShowQuestFailure(QuestId, TEXT("ERR_QUEST_FAILED_S"));
            }
            break;
    }
    FinishRejectedQuestDialog(QuestId);
}

void AWowGameplayController::ShowQuestFailure(uint32 QuestId, const TCHAR* MessageKey)
{
    const auto* Events = UIManager ? UIManager->GetEventSystem() : nullptr;
    if (!Events || !ConnectionManager) return;
    FString Message = Events->ResolveText(MessageKey);
    if (QuestId && Message.Contains(TEXT("%s")))
    {
        const auto& Packets = ConnectionManager->PacketHandler;
        const auto* Quest = Packets.QuestTemplates.Find(QuestId);
        FString Title = Quest ? Quest->Title : FString();
        if (Title.IsEmpty() && Packets.QuestDetails.QuestId == QuestId) Title = Packets.QuestDetails.Title;
        if (Title.IsEmpty()) Title = Events->ResolveText(TEXT("UNKNOWN"));
        Message.ReplaceInline(TEXT("%s"), *Title);
    }
    Message.ReplaceInline(TEXT("%d"), TEXT("25"));
    OnChatMessage(0, 0, 0, {}, Message, {}, 0);
}

void AWowGameplayController::FinishRejectedQuestDialog(uint32 QuestId)
{
    if (!ConnectionManager) return;
    auto& Details = ConnectionManager->PacketHandler.QuestDetails;
    if (!Details.QuestGiverGuid || (QuestId && Details.QuestId != QuestId)) return;
    if (GameUI && GameUI->GetShownQuestId() == Details.QuestId) GameUI->HideQuestDialog();
    Details = {};
    FireUIEvent(TEXT("QUEST_FINISHED"));
}

void AWowGameplayController::OnEmote(uint64 EntityGuid, uint32 EmoteId)
{
	if (!ConnectionManager) return;

	UE_LOG(LogWowGameplay, Log, TEXT("Entity %llu performed emote %u"), EntityGuid, EmoteId);

	// Find the entity that performed the emote
	const FWowEntity* Entity = ConnectionManager->PacketHandler.EntityManager.Find(EntityGuid);
	if (!Entity)
	{
		UE_LOG(LogWowGameplay, Warning, TEXT("OnEmote: Entity %llu not found"), EntityGuid);
		return;
	}

	// Try to find the associated character actor
	AActor* CharacterActor = nullptr;
	if (TObjectPtr<AActor>* ActorPtr = SpawnedEntityActors.Find(EntityGuid))
	{
		CharacterActor = *ActorPtr;
	}

	// If this is the local player, use the player character pawn instead
	const uint64 LocalGuid = ConnectionManager->PacketHandler.EntityManager.LocalPlayerGuid;
	if (EntityGuid == LocalGuid)
	{
		if (APawn* LocalPawn = GetPawn())
		{
			if (AWowPlayerCharacter* PlayerChar = Cast<AWowPlayerCharacter>(LocalPawn))
			{
				PlayEmoteAnimation(PlayerChar, EmoteId);
				return;
			}
		}
	}

	// For other entities, play the animation on their character actor
	if (CharacterActor)
	{
		PlayEmoteAnimation(CharacterActor, EmoteId);
	}
}

float AWowGameplayController::PlayEmoteAnimation(AActor* Actor,uint32 EmoteId)
{
    const auto* Emote=FDbcStore::Get().EmoteAnimation(EmoteId);
    if (!Actor || !Emote) return 0.f;
    const auto* PawnCharacter=Cast<AWowPlayerCharacter>(Actor);
    auto* Controller=PawnCharacter ? PawnCharacter->AnimationController.Get() : FWowCharacterBuilder::GetAnimationController(Actor);
    if (!Controller) return 0.f;
    const float Duration=Controller->PlayEmoteSequence(Emote->AnimationId);
    UE_LOG(LogWowGameplay,Verbose,TEXT("Emote %u animation %u duration %.3f"),EmoteId,Emote->AnimationId,Duration);
    return Duration;
}

void AWowGameplayController::QueueDialogEmotes(uint64 Guid,const TArray<FWowDialogEmote>& Emotes)
{
    if (!Guid || Emotes.IsEmpty()) return;
    FDialogEmoteQueue Queue;
    for (const auto& Node:Emotes)
    {
        const auto* Record=FDbcStore::Get().EmoteAnimation(Node.Id);
        if (Record && !Record->SpecialProcedure) Queue.Emotes.Add(Node);
    }
    if (Queue.Emotes.IsEmpty()) { DialogEmoteQueues.Remove(Guid); return; }
    Queue.DueAt=FPlatformTime::Seconds()+Queue.Emotes[0].DelayMs*.001;
    DialogEmoteQueues.Add(Guid,MoveTemp(Queue));
}

void AWowGameplayController::UpdateDialogEmotes()
{
    if (DialogEmoteQueues.IsEmpty()) return;
    const double Now=FPlatformTime::Seconds();
    for (auto It=DialogEmoteQueues.CreateIterator(); It; ++It)
    {
        auto& Queue=It.Value();
        if (Now<Queue.DueAt) continue;
        const auto* Actor=SpawnedEntityActors.Find(It.Key());
        if (!Actor || !IsValid(Actor->Get())) { It.RemoveCurrent(); continue; }
        const float Duration=PlayEmoteAnimation(Actor->Get(),Queue.Emotes[Queue.Next++].Id);
        if (Queue.Next==Queue.Emotes.Num()) It.RemoveCurrent();
        else Queue.DueAt=Now+Duration+.5+Queue.Emotes[Queue.Next].DelayMs*.001;
    }
}

EWowAnimId AWowGameplayController::GetAnimationIdForStandState(uint8 StandState)
{
	// Map WoW stand states to animation IDs
	// Reference: WowStandState enum in WowEntity.h
	switch (StandState)
	{
		case WowStandState::STAND:
			return EWowAnimId::Stand;
		case WowStandState::SIT:
			return EWowAnimId::SitGround;
		case WowStandState::SIT_CHAIR:
		case WowStandState::SIT_LOW:
			return EWowAnimId::SitChairLow;
		case WowStandState::SIT_MED:
			return EWowAnimId::SitChairMedium;
		case WowStandState::SIT_HIGH:
			return EWowAnimId::SitChairHigh;
		case WowStandState::SLEEP:
			return EWowAnimId::Sleep;
		case WowStandState::KNEEL:
			return EWowAnimId::Kneel;
		case WowStandState::DEAD:
			return EWowAnimId::Dead;
		default:
			return EWowAnimId::Stand; // Fallback to stand
	}
}

void AWowGameplayController::OnEntityHealthChanged(const FWowEntity& Entity, int32 OldHealth, int32 NewHealth)
{
	if (!ConnectionManager) return;

	const uint64 LocalGuid = ConnectionManager->PacketHandler.EntityManager.LocalPlayerGuid;
	int32 HealthDiff = NewHealth - OldHealth;

	if (HealthDiff == 0) return;

	FLinearColor MessageColor;
	FString Message;

	if (Entity.Guid == LocalGuid)
	{
		// Player health change
		if (HealthDiff > 0)
		{
			MessageColor = FLinearColor::Green; // Healing
			Message = FString::Printf(TEXT("You are healed for %d"), HealthDiff);
		}
		else
		{
			MessageColor = FLinearColor::Red; // Damage
			Message = FString::Printf(TEXT("You take %d damage"), -HealthDiff);
		}
	}
	else
	{
		// Other entity health change
		MessageColor = FLinearColor(0.8f, 0.8f, 0.8f, 1.0f); // Gray
		FString EntityName = FString::Printf(TEXT("Entity %llu"), Entity.Guid);

		if (HealthDiff > 0)
		{
			Message = FString::Printf(TEXT("%s is healed for %d"), *EntityName, HealthDiff);
		}
		else
		{
			Message = FString::Printf(TEXT("%s takes %d damage"), *EntityName, -HealthDiff);
		}
	}

	AddCombatMessage(Message, MessageColor);

	// Detect death: health dropped FROM positive TO 0 on a non-player entity
	// Only trigger if OldHealth was positive — this ensures we actually saw it alive first
	if (NewHealth <= 0 && OldHealth > 0 && Entity.Guid != LocalGuid && !DeadEntityGuids.Contains(Entity.Guid))
	{
		OnEntityDeath(Entity.Guid);
	}
}

void AWowGameplayController::CreateChatWindow()
{
	if (!ConnectionManager || ChatWindow.IsValid())
	{
		return;
	}

	// Create the chat window widget
	ChatWindow = SNew(SWowChatWindow)
		.ConnectionManager(ConnectionManager);

	// Bind input mode change delegate
	ChatWindow->OnInputModeChanged.BindUObject(this, &AWowGameplayController::OnChatInputModeChanged);
}

void AWowGameplayController::OnEnterKey()
{
	// If a Lua EditBox has keyboard focus, dispatch OnEnterPressed to it first
	if (UIManager && UIManager->GetFrameManager())
	{
		if (UIManager->GetFrameManager()->DispatchEditBoxEnterPressed())
		{
			return;
		}
	}

	if(UIManager && UIManager->GetLuaVM()) UIManager->GetLuaVM()->ExecuteString(TEXT("ChatFrame_OpenChat('',DEFAULT_CHAT_FRAME)"),TEXT("=keybind_Enter"));
}

void AWowGameplayController::OnChatInputModeChanged(bool bChatActive)
{
	if (bChatActive && FSlateApplication::IsInitialized())
	{
		ApplyWowGameAndUiInputMode(this, FSlateApplication::Get().GetKeyboardFocusedWidget());
		return;
	}

	ApplyWowGameAndUiInputMode(this, GetWowGameViewportWidget());
	FocusWowGameViewport();
}

void AWowGameplayController::OnBagKey()
{
	if(IsWowUiConsumingKeyboardInput()) return;
	// Use FrameXML ToggleBackpack — no native fallback
	if (UIManager && UIManager->GetLuaVM() && UIManager->GetLuaVM()->IsInitialized())
	{
		UIManager->GetLuaVM()->ExecuteString(TEXT("ToggleBackpack()"), TEXT("=keybind_B"));
	}
}

void AWowGameplayController::OnCharacterKey()
{
	if(IsWowUiConsumingKeyboardInput()) return;
	// Use FrameXML ToggleCharacter — no native fallback
	if (UIManager && UIManager->GetLuaVM() && UIManager->GetLuaVM()->IsInitialized())
	{
		UIManager->GetLuaVM()->ExecuteString(TEXT("ToggleCharacter('PaperDollFrame')"), TEXT("=keybind_C"));
	}
}

void AWowGameplayController::OnQuestLogKey()
{
	if(!IsWowUiConsumingKeyboardInput() && UIManager && UIManager->GetLuaVM()) UIManager->GetLuaVM()->ExecuteString(TEXT("ToggleQuestLog()"),TEXT("=keybind_L"));
}

void AWowGameplayController::CreateQuestLog()
{
	if (QuestLogWidget.IsValid())
	{
		return; // Already created
	}

	// Get the packet handler for quest data
	FWowPacketHandler* PacketHandler = nullptr;
	if (ConnectionManager)
	{
		PacketHandler = &ConnectionManager->PacketHandler;
	}

	if (!PacketHandler)
	{
		UE_LOG(LogWowGameplay, Warning, TEXT("Cannot create quest log: no packet handler available"));
		return;
	}

	// Create the quest log widget
	QuestLogWidget = SNew(SWowQuestLog, PacketHandler);

	// Add to viewport
	if (GEngine && GEngine->GameViewport)
	{
		GEngine->GameViewport->AddViewportWidgetContent(
			QuestLogWidget.ToSharedRef(),
			10 // Z-order: above most UI but below tooltips
		);
	}

	// Position the quest log on screen (right side, below minimap)
	if (QuestLogWidget.IsValid())
	{
		// Set initial position
		FVector2D ViewportSize;
		if (GEngine && GEngine->GameViewport)
		{
			GEngine->GameViewport->GetViewportSize(ViewportSize);

			// Position on right side of screen
			FVector2D QuestLogPos(ViewportSize.X - 370.0f, 100.0f);

			// This will be handled by Slate anchoring in the widget itself
			// For now, the widget uses a fixed size and will appear centered
		}
	}
}

void AWowGameplayController::OnTalentKey()
{
    if(UIManager && UIManager->GetLuaVM()) UIManager->GetLuaVM()->ExecuteString(TEXT("ToggleTalentFrame()"),TEXT("=KeybindTalents"));
}

void AWowGameplayController::CreateTalentWindow()
{
	if (TalentWindowWidget.IsValid())
	{
		return; // Already created
	}

	if (!ConnectionManager)
	{
		UE_LOG(LogWowGameplay, Warning, TEXT("Cannot create talent window: no connection manager available"));
		return;
	}

	// Create the talent window widget
	TalentWindowWidget = SNew(SWowTalentWindow, ConnectionManager);

	// Add to viewport
	if (GEngine && GEngine->GameViewport)
	{
		GEngine->GameViewport->AddViewportWidgetContent(
			TalentWindowWidget.ToSharedRef(),
			10 // Z-order: above most UI but below tooltips
		);
	}
}

void AWowGameplayController::CreateQuestTracker()
{
	if (QuestTrackerWidget.IsValid())
	{
		return; // Already created
	}

	// Create the quest tracker widget - positioned on the right side of screen
	TSharedRef<SWidget> QuestTrackerContainer =
		SNew(SOverlay)
		.Visibility(EVisibility::SelfHitTestInvisible) // Pass clicks through to 3D world
		+ SOverlay::Slot()
		.HAlign(HAlign_Right)
		.VAlign(VAlign_Top)
		.Padding(10.0f, 250.0f, 10.0f, 10.0f) // Position below minimap
		[
			SNew(SBorder)
			.BorderImage(FCoreStyle::Get().GetBrush("BlackBrush"))
			.BorderBackgroundColor(FLinearColor(0.1f, 0.1f, 0.1f, 0.8f))
			.Padding(10.0f)
			[
				SNew(SBox)
				.WidthOverride(200.0f)
				.MaxDesiredHeight(400.0f)
				[
					SNew(SVerticalBox)

					// Title
					+ SVerticalBox::Slot()
					.AutoHeight()
					.Padding(0.0f, 0.0f, 0.0f, 5.0f)
					[
						SNew(STextBlock)
						.Text(FText::FromString(TEXT("Quest Objectives")))
						.Font(FCoreStyle::GetDefaultFontStyle("Bold", 14))
						.ColorAndOpacity(FLinearColor(1.0f, 0.8f, 0.0f, 1.0f)) // Gold text
						.Justification(ETextJustify::Center)
					]

					// Quest list container
					+ SVerticalBox::Slot()
					.FillHeight(1.0f)
					[
						SAssignNew(QuestTrackerWidget, SVerticalBox)
					]
				]
			]
		];

	// Add to viewport
	if (GEngine && GEngine->GameViewport)
	{
		GEngine->GameViewport->AddViewportWidgetContent(
			QuestTrackerContainer,
			5 // Z-order: below minimap but above 3D world
		);
	}

	// Trigger initial update
	UpdateQuestTracker();
}

void AWowGameplayController::UpdateQuestTracker()
{
	if (!QuestTrackerWidget.IsValid() || !ConnectionManager)
	{
		return;
	}

	// Clear existing quest entries
	QuestTrackerWidget->ClearChildren();

	// Get quest log from packet handler
	const TArray<FWowQuestLogEntry>& QuestLog = ConnectionManager->PacketHandler.QuestLog;

	int32 QuestsShown = 0;
	const int32 MaxQuestsToShow = 5;

	for (const FWowQuestLogEntry& QuestEntry : QuestLog)
	{
		if (QuestsShown >= MaxQuestsToShow)
		{
			break;
		}

		// Get quest name (simplified - in a real implementation, you'd look this up from Quest.dbc)
		FString QuestName = FString::Printf(TEXT("Quest %u"), QuestEntry.QuestId);

		// Determine completion status
		bool bIsComplete = (QuestEntry.State == 1); // 1 = complete
		FLinearColor QuestColor = bIsComplete ? FLinearColor::Green : FLinearColor::White;

		// Add quest title
		QuestTrackerWidget->AddSlot()
		.AutoHeight()
		.Padding(0.0f, 5.0f, 0.0f, 2.0f)
		[
			SNew(STextBlock)
			.Text(FText::FromString(QuestName))
			.Font(FCoreStyle::GetDefaultFontStyle("Bold", 12))
			.ColorAndOpacity(QuestColor)
		];

		// Add quest objectives
		for (int32 i = 0; i < QuestEntry.Objectives.Num(); ++i)
		{
			const FWowQuestObjective& Objective = QuestEntry.Objectives[i];

			if (Objective.Required > 0) // Only show objectives that have requirements
			{
				bool bObjectiveComplete = (Objective.Count >= Objective.Required);
				FLinearColor ObjectiveColor = bObjectiveComplete ? FLinearColor::Green : FLinearColor::White;

				FString ObjectiveText;
				if (Objective.CreatureOrGOId > 0)
				{
					ObjectiveText = FString::Printf(TEXT("- Kill/Collect: %u / %u"),
						Objective.Count, Objective.Required);
				}
				else
				{
					ObjectiveText = FString::Printf(TEXT("- Objective %d: %u / %u"),
						i + 1, Objective.Count, Objective.Required);
				}

				QuestTrackerWidget->AddSlot()
				.AutoHeight()
				.Padding(10.0f, 0.0f, 0.0f, 1.0f)
				[
					SNew(STextBlock)
					.Text(FText::FromString(ObjectiveText))
					.Font(FCoreStyle::GetDefaultFontStyle("Regular", 10))
					.ColorAndOpacity(ObjectiveColor)
				];
			}
		}

		QuestsShown++;
	}

	// If no quests, show a placeholder
	if (QuestLog.Num() == 0)
	{
		QuestTrackerWidget->AddSlot()
		.AutoHeight()
		.Padding(0.0f, 10.0f)
		[
			SNew(STextBlock)
			.Text(FText::FromString(TEXT("No active quests")))
			.Font(FCoreStyle::GetDefaultFontStyle("Regular", 10))
			.ColorAndOpacity(FLinearColor(0.7f, 0.7f, 0.7f, 1.0f))
			.Justification(ETextJustify::Center)
		];
	}
}

void AWowGameplayController::OnPlayerInventoryUpdated()
{
    const auto* LocalEntity = ConnectionManager ? ConnectionManager->PacketHandler.EntityManager.GetLocalPlayer() : nullptr;
    if (!LocalEntity) return;
    if (PendingKeyUse) ResumePendingKeyUse();

	if (UIManager)
	{
		UIManager->UpdateInventory();
	}
    SetupLocalPlayerCharacterModel(*LocalEntity);

	// Fire inventory events
    if(UIManager && UIManager->GetEventSystem()) for(int32 Bag=-2;Bag<=11;++Bag)
        UIManager->GetEventSystem()->FireEventNumbers(TEXT("BAG_UPDATE"),{double(Bag)});
	FireUIEvent(TEXT("PLAYER_MONEY"));
	FireUIEvent(TEXT("UNIT_INVENTORY_CHANGED"),{TEXT("player")});
    if(ConnectionManager && ConnectionManager->PacketHandler.Merchant.Open) FireUIEvent(TEXT("MERCHANT_UPDATE"));
    if(ConnectionManager && ConnectionManager->PacketHandler.CurrentTrade.bTradeOpen && UIManager && UIManager->GetEventSystem()) for(int32 I=1;I<=7;++I)
    {
        UIManager->GetEventSystem()->FireEventNumbers(TEXT("TRADE_PLAYER_ITEM_CHANGED"),{double(I)});
        UIManager->GetEventSystem()->FireEventNumbers(TEXT("TRADE_TARGET_ITEM_CHANGED"),{double(I)});
    }
    if(ConnectionManager && ConnectionManager->PacketHandler.CurrentMailboxGuid)
    {
        FireUIEvent(TEXT("MAIL_SEND_INFO_UPDATE")); FireUIEvent(TEXT("MAIL_INBOX_UPDATE"));
    }
    if(ConnectionManager && ConnectionManager->PacketHandler.CurrentBankerGuid && UIManager && UIManager->GetEventSystem())
    {
        for(int32 Slot=1;Slot<=35;++Slot) UIManager->GetEventSystem()->FireEventNumbers(TEXT("PLAYERBANKSLOTS_CHANGED"),{double(Slot)});
        FireUIEvent(TEXT("PLAYERBANKBAGSLOTS_CHANGED"));
    }
}

void AWowGameplayController::RefreshUnitFrameResources(const FWowUnitEntity& Unit)
{
    const uint64 Guid = Unit.Guid;
    const bool bPlayer = Guid && Guid == ConnectionManager->PacketHandler.EntityManager.LocalPlayerGuid;
    const bool bTarget = Guid && Guid == uint64(ConnectionManager->GetTargetGuid());
    if (!bPlayer && !bTarget) return;

    // Both 0480 and the object-update fields publish OnEntityUpdated after storing
    // the values. Compare once here before notifying any UI aliases of this unit.
    auto& Saved = bPlayer ? PlayerHudResources : TargetHudResources;
    const FHudUnitResources Previous = Saved;
    FHudUnitResources Current;
    Current.Guid = Guid;
    Current.Health = Unit.GetHealth();
    Current.MaxHealth = Unit.GetMaxHealth();
    Current.PowerType = Unit.GetPowerTypeId();
    for (uint8 Type = 0; Type < UE_ARRAY_COUNT(Current.Power); ++Type)
    {
        Current.Power[Type] = Unit.GetPower(Type);
        Current.MaxPower[Type] = Unit.GetMaxPower(Type);
    }
    Saved = Current;
    if (!UIManager || !UIManager->IsUILoaded()) return;

    static constexpr const TCHAR* PowerEvents[] = {
        TEXT("UNIT_MANA"), TEXT("UNIT_RAGE"), TEXT("UNIT_FOCUS"), TEXT("UNIT_ENERGY"),
        TEXT("UNIT_HAPPINESS"), nullptr, TEXT("UNIT_RUNIC_POWER")};
    static constexpr const TCHAR* MaxPowerEvents[] = {
        TEXT("UNIT_MAXMANA"), TEXT("UNIT_MAXRAGE"), TEXT("UNIT_MAXFOCUS"), TEXT("UNIT_MAXENERGY"),
        TEXT("UNIT_MAXHAPPINESS"), nullptr, TEXT("UNIT_MAXRUNIC_POWER")};
    const bool bNewUnit = Previous.Guid != Guid;
    const auto Notify = [&](bool bForTarget)
    {
        // Addons can change the selection synchronously in any of these handlers.
        const auto Emit = [&](const TCHAR* Event)
        {
            if (ConnectionManager && Guid == (bForTarget ? uint64(ConnectionManager->GetTargetGuid())
                : ConnectionManager->PacketHandler.EntityManager.LocalPlayerGuid))
                FireUIEvent(Event, {bForTarget ? TEXT("target") : TEXT("player")});
        };
        if (bNewUnit || Previous.Health != Current.Health) Emit(TEXT("UNIT_HEALTH"));
        if (bNewUnit || Previous.MaxHealth != Current.MaxHealth) Emit(TEXT("UNIT_MAXHEALTH"));
        if (bNewUnit || Previous.PowerType != Current.PowerType) Emit(TEXT("UNIT_DISPLAYPOWER"));

        bool bPowerChanged = false;
        for (uint8 Type = 0; Type < UE_ARRAY_COUNT(Current.Power); ++Type)
        {
            // The alternate bar needs mana too, even on the first update in cat form.
            const bool bInitial = bNewUnit && (Type == Current.PowerType || Current.MaxPower[Type] || Current.Power[Type]);
            const bool bValue = bInitial || (!bNewUnit && Previous.Power[Type] != Current.Power[Type]);
            const bool bMaximum = bInitial || (!bNewUnit && Previous.MaxPower[Type] != Current.MaxPower[Type]);
            if (bValue && PowerEvents[Type]) Emit(PowerEvents[Type]);
            if (bMaximum && MaxPowerEvents[Type]) Emit(MaxPowerEvents[Type]);
            bPowerChanged |= bValue || bMaximum;
        }
        if (bPowerChanged) Emit(TEXT("UNIT_POWER"));
    };
    if (bPlayer) Notify(false);
    if (bTarget) Notify(true);
}

void AWowGameplayController::RefreshPetPower(uint64 UpdatedGuid, bool bRefreshPetFrame)
{
    if (!ConnectionManager || !UIManager || !UIManager->IsUILoaded()) return;

    auto& Entities = ConnectionManager->PacketHandler.EntityManager;
    const uint64 PetGuid = Entities.GetLocalPetGuid();
    if (UpdatedGuid && UpdatedGuid != PetGuid && UpdatedGuid != Entities.LocalPlayerGuid) return;

    ConnectionManager->RefreshPetActionCursor();
    const auto* Pet = PetGuid ? Entities.FindUnit(PetGuid) : nullptr;
    if (!Pet)
    {
        LastPetPower = {};
        return;
    }

    // Both power packets and object field updates can carry the same value.
    const FPetPowerState Previous = LastPetPower;
    FPetPowerState Current;
    Current.Guid = PetGuid;
    Current.Type = Pet->GetPowerTypeId();
    for (uint8 Type = 0; Type < UE_ARRAY_COUNT(Current.Current); ++Type)
    {
        Current.Current[Type] = Pet->GetPower(Type);
        Current.Maximum[Type] = Pet->GetMaxPower(Type);
    }
    LastPetPower = Current;

    if (bRefreshPetFrame) FireUIEvent(TEXT("UNIT_PET"), {TEXT("player")});
    const bool bNewPet = Previous.Guid != Current.Guid;
    if (bNewPet || Previous.Type != Current.Type) FireUIEvent(TEXT("UNIT_DISPLAYPOWER"), {TEXT("pet")});
    if (bNewPet) return;

    static constexpr const TCHAR* PowerEvents[] = {
        TEXT("UNIT_MANA"), TEXT("UNIT_RAGE"), TEXT("UNIT_FOCUS"), TEXT("UNIT_ENERGY"),
        TEXT("UNIT_HAPPINESS"), nullptr, TEXT("UNIT_RUNIC_POWER")};
    static constexpr const TCHAR* MaxPowerEvents[] = {
        TEXT("UNIT_MAXMANA"), TEXT("UNIT_MAXRAGE"), TEXT("UNIT_MAXFOCUS"), TEXT("UNIT_MAXENERGY"),
        TEXT("UNIT_MAXHAPPINESS"), nullptr, TEXT("UNIT_MAXRUNIC_POWER")};
    for (uint8 Type = 0; Type < UE_ARRAY_COUNT(PowerEvents); ++Type)
    {
        if (PowerEvents[Type] && Previous.Current[Type] != Current.Current[Type])
            FireUIEvent(PowerEvents[Type], {TEXT("pet")});
        if (MaxPowerEvents[Type] && Previous.Maximum[Type] != Current.Maximum[Type])
            FireUIEvent(MaxPowerEvents[Type], {TEXT("pet")});
    }
}

void AWowGameplayController::OnInitialSpells(const TArray<uint32>& SpellIds)
{
	UE_LOG(LogWowGameplay, Log, TEXT("Received initial spells: %d spells"), SpellIds.Num());

	if (ConnectionManager)
	{
		ConnectionManager->SendRequestPetInfo();
	}

	// Fire spell book events
	FireUIEvent(TEXT("SPELLS_CHANGED"));
	// Initial spell snapshots do not represent a newly learned spell in a tab.
}

void AWowGameplayController::OnActionButtonsUpdated()
{
	UE_LOG(LogWowGameplay, Log, TEXT("Action buttons updated"));

	if (ActionBarWidget.IsValid())
	{
		ActionBarWidget->RefreshActionButtons();
	}

	// The stock handler compares numeric slot IDs; zero refreshes every page,
	// stance and auxiliary bar, including slots outside the first twelve.
    if(UIManager && UIManager->GetEventSystem())
        UIManager->GetEventSystem()->FireEventNumbers(TEXT("ACTIONBAR_SLOT_CHANGED"),{0});
	FireUIEvent(TEXT("ACTIONBAR_UPDATE_STATE"));
	FireUIEvent(TEXT("UPDATE_BONUS_ACTIONBAR"));
}

void AWowGameplayController::OnPetBarUpdated(const FWowPetActionBarState& PetActionBar)
{
	UE_LOG(LogWowGameplay, Log, TEXT("Pet bar updated: pet=%llu hasBar=%d"),
		PetActionBar.PetGuid, PetActionBar.HasActionBar() ? 1 : 0);
	if (ConnectionManager) ConnectionManager->RefreshPetActionCursor();
    if (ConnectionManager && ConnectionManager->PacketHandler.HasControlledVehicleActionBar())
        if (auto* Events = UIManager ? UIManager->GetEventSystem() : nullptr)
            Events->FireEventNumbers(TEXT("ACTIONBAR_SLOT_CHANGED"), {0.});

	FireUIEvent(TEXT("UNIT_PET"), {TEXT("player")});
	FireUIEvent(TEXT("PET_UI_UPDATE"));
	FireUIEvent(TEXT("PET_BAR_UPDATE"));
	FireUIEvent(TEXT("PET_BAR_UPDATE_USABLE"));
	if (auto* Events = UIManager ? UIManager->GetEventSystem() : nullptr) Events->FirePetCooldownUpdate();
	FireUIEvent(TEXT("ACTIONBAR_UPDATE_USABLE"));
	FireUIEvent(TEXT("ACTIONBAR_UPDATE_STATE"));
	FireUIEvent(TEXT("SPELL_UPDATE_USABLE"));
}

FLinearColor AWowGameplayController::GetSpellSchoolColor(uint32 SchoolMask) const
{
	// Spell school color mapping based on SchoolMask - vibrant colors for missile visibility
	if (SchoolMask & 0x04) // Fire
		return FLinearColor(1.0f, 0.4f, 0.0f); // bright orange
	else if (SchoolMask & 0x10) // Frost
		return FLinearColor(0.3f, 0.7f, 1.0f); // ice blue
	else if (SchoolMask & 0x08) // Nature
		return FLinearColor(0.2f, 1.0f, 0.2f); // bright green
	else if (SchoolMask & 0x20) // Shadow
		return FLinearColor(0.6f, 0.0f, 1.0f); // purple
	else if (SchoolMask & 0x40) // Arcane
		return FLinearColor(1.0f, 0.3f, 1.0f); // pink-purple
	else if (SchoolMask & 0x02) // Holy
		return FLinearColor(1.0f, 1.0f, 0.3f); // golden yellow
	else // Physical or unknown
		return FLinearColor(1.0f, 1.0f, 1.0f); // white
}

void AWowGameplayController::StopAuthoredCastEffects(uint64 CasterGuid,uint32 SpellId,uint8 Counter)
{
    auto* State=AuthoredCastEffects.Find(CasterGuid); if(!State || (SpellId && (State->Spell!=SpellId || State->Counter!=Counter))) return;
    for(const auto& Weak:State->Components) if(auto* Effect=Weak.Get()) Effect->StopEmitting();
    AuthoredCastEffects.Remove(CasterGuid);
}
bool AWowGameplayController::StartAuthoredCastEffects(uint64 CasterGuid,uint32 SpellId)
{
    if(!ConnectionManager) return false;
    const auto* CastState=ConnectionManager->PacketHandler.Casts.Find(CasterGuid);
    if(!CastState || CastState->Spell!=SpellId || CastState->Channel) return false;
    StopAuthoredCastEffects(CasterGuid,0,0);
    const auto* Visual=SpellVisual(SpellId); if(!Visual) return false;
    FAuthoredCast State; State.Spell=SpellId; State.Counter=CastState->Counter;
    State.Components=SpawnSpellKit(SpellActor(CasterGuid),Visual->PrecastKit,float(CastState->Ends-FPlatformTime::Seconds())+.25f,TEXT("precast"),SpellId,CasterGuid,State.Counter);
    if(State.Components.IsEmpty()) return false;
    AuthoredCastEffects.Add(CasterGuid,MoveTemp(State)); RemoveCastGlowEffects(CasterGuid); return true;
}

void AWowGameplayController::SpawnCastGlowEffects(uint64 CasterGuid, uint32 SpellId)
{
	if(StartAuthoredCastEffects(CasterGuid,SpellId)) return;
	// First clear any existing effects
	RemoveCastGlowEffects(CasterGuid);

	if (!ConnectionManager) return;

	// Check if deferred DBCs are loaded
	const FDbcStore& DbcStore = FDbcStore::Get();
	if (!DbcStore.IsDeferredLoaded())
	{
		UE_LOG(LogWowGameplay, Warning, TEXT("SpawnCastGlowEffects: Deferred DBCs not loaded yet, spell %u"), SpellId);
		return;
	}

	// Get spell school color
	const auto* SpellEntry = DbcStore.Spells().GetById(SpellId);
	if (!SpellEntry)
	{
		UE_LOG(LogWowGameplay, Warning, TEXT("SpawnCastGlowEffects: Spell %u not found in DBC"), SpellId);
		return;
	}

	FLinearColor SpellColor = GetSpellSchoolColor(SpellEntry->SchoolMask);

	// Find the caster actor
	AActor* CasterActor = nullptr;
	const uint64 LocalGuid = ConnectionManager->PacketHandler.EntityManager.LocalPlayerGuid;

	if (CasterGuid == LocalGuid)
	{
		// Local player
		CasterActor = GetPawn();
	}
	else
	{
		// Other entity
		if (TObjectPtr<AActor>* FoundActor = SpawnedEntityActors.Find(CasterGuid))
		{
			CasterActor = FoundActor->Get();
		}
	}

	if (!CasterActor)
	{
		UE_LOG(LogWowGameplay, Warning, TEXT("SpawnCastGlowEffects: Could not find caster actor for GUID %llu"), CasterGuid);
		return;
	}

	// Find skeletal mesh component
	USkeletalMeshComponent* MeshComp = CasterActor->FindComponentByClass<USkeletalMeshComponent>();
	if (!MeshComp)
	{
		UE_LOG(LogWowGameplay, Warning, TEXT("SpawnCastGlowEffects: No skeletal mesh found on caster actor"));
		return;
	}

	// Get world
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	// Define hand positions (approximate if bone lookup fails)
	TArray<FVector> HandPositions;

	// Try to find hand bones - WoW M2 models use bone indices
	// For WoW character models, try to find reasonable bone positions for hands
	bool bFoundBones = false;

	// Try a wider range of bone indices to find valid hand positions
	// We'll take any non-zero bone transforms that could represent hands
	for (int32 BoneIndex = 5; BoneIndex < 30 && HandPositions.Num() < 2; ++BoneIndex)
	{
		if (MeshComp->GetNumBones() > BoneIndex)
		{
			FTransform BoneTransform = MeshComp->GetBoneTransform(BoneIndex);
			FVector BoneLocation = BoneTransform.GetLocation();

			// Check if this bone is in a reasonable position for a hand (not at origin, not too high/low)
			if (!BoneLocation.IsNearlyZero() && BoneLocation.Z > CasterActor->GetActorLocation().Z - 100.0f &&
			    BoneLocation.Z < CasterActor->GetActorLocation().Z + 200.0f)
			{
				HandPositions.Add(BoneLocation);
				bFoundBones = true;
				UE_LOG(LogWowGameplay, Log, TEXT("SpawnCastGlowEffects: Using bone %d at location (%f,%f,%f)"),
				       BoneIndex, BoneLocation.X, BoneLocation.Y, BoneLocation.Z);
			}
		}
	}

	// If bone lookup failed, use approximate positions relative to actor
	if (!bFoundBones)
	{
		FVector ActorLocation = CasterActor->GetActorLocation();
		FVector ActorForward = CasterActor->GetActorForwardVector();
		FVector ActorRight = CasterActor->GetActorRightVector();

		// Approximate hand positions
		HandPositions.Add(ActorLocation + ActorRight * 40.0f + FVector(0, 0, 80));  // Right hand
		HandPositions.Add(ActorLocation + ActorRight * -40.0f + FVector(0, 0, 80)); // Left hand

		UE_LOG(LogWowGameplay, Log, TEXT("SpawnCastGlowEffects: Using approximate hand positions for spell %u"), SpellId);
	}
	else
	{
		UE_LOG(LogWowGameplay, Log, TEXT("SpawnCastGlowEffects: Found %d bone positions for hand lights"), HandPositions.Num());
	}

	// Create light components for each hand position
	for (const FVector& HandPosition : HandPositions)
	{
		UPointLightComponent* LightComp = NewObject<UPointLightComponent>(CasterActor);
		if (LightComp)
		{
			// Configure the light
			LightComp->SetLightColor(SpellColor);
			LightComp->SetIntensity(5000.0f);
			LightComp->SetAttenuationRadius(150.0f);
			LightComp->SetCastShadows(false);

			// Set position
			LightComp->SetWorldLocation(HandPosition);

			// Attach to the actor
			LightComp->AttachToComponent(CasterActor->GetRootComponent(),
				FAttachmentTransformRules::KeepWorldTransform);

			// Register and activate
			LightComp->RegisterComponent();

			// Store in our active effects array
			ActiveCastEffects.Add(LightComp);
			LightComp->ComponentTags.Add(*FString::Printf(TEXT("cast:%llu"),CasterGuid));
		}
	}

	UE_LOG(LogWowGameplay, Log, TEXT("SpawnCastGlowEffects: Created %d hand glow effects for spell %u (caster %llu)"),
		ActiveCastEffects.Num(), SpellId, CasterGuid);
}

void AWowGameplayController::RemoveCastGlowEffects(uint64 CasterGuid)
{
	const FName Tag=*FString::Printf(TEXT("cast:%llu"),CasterGuid);
	for(int32 I=ActiveCastEffects.Num()-1;I>=0;--I)
	{
		auto* Light=ActiveCastEffects[I].Get();
		if(!IsValid(Light) || !CasterGuid || Light->ComponentTags.Contains(Tag))
		{if(IsValid(Light)) Light->DestroyComponent(); ActiveCastEffects.RemoveAtSwap(I,1,EAllowShrinking::No);}
	}
}

void AWowGameplayController::CreateSpellbook()
{
	if (!ConnectionManager || SpellbookWidget.IsValid())
	{
		return;
	}

	// Create the spellbook widget
	// SpellbookWidget = SNew(SWowSpellbook)
	//	.ConnectionManager(ConnectionManager);

	// Add to viewport with proper positioning
	/*
	if (GEngine && GEngine->GameViewport)
	{
		// Wrap in overlay that allows interaction
		TSharedRef<SWidget> SpellbookContainer =
			SNew(SOverlay)
			.Visibility(EVisibility::SelfHitTestInvisible) // Pass clicks through when collapsed
			+ SOverlay::Slot()
			.HAlign(HAlign_Center)
			.VAlign(VAlign_Center)
			[
				SpellbookWidget.ToSharedRef()
			];

		GEngine->GameViewport->AddViewportWidgetContent(
			SpellbookContainer,
			100 // High Z-order to appear on top
		);
	}

	UE_LOG(LogWowGameplay, Log, TEXT("Created spellbook widget"));
	*/
}

void AWowGameplayController::OnSpellbookKey()
{
	if(IsWowUiConsumingKeyboardInput()) return;
	// Fire WoW Lua — ToggleSpellBook(BOOKTYPE_SPELL)
	if (UIManager && UIManager->GetLuaVM() && UIManager->GetLuaVM()->IsInitialized())
	{
		UIManager->GetLuaVM()->ExecuteString(TEXT("ToggleSpellBook(BOOKTYPE_SPELL)"), TEXT("=keybind_P"));
	}
}

void AWowGameplayController::OnEscapeKey()
{
    if(ConnectionManager && ConnectionManager->HasPendingGroundSpell()) {ConnectionManager->CancelGroundSpell(); return;}
    if (ConnectionManager && ConnectionManager->HasPendingFriendlySpell()) { ConnectionManager->CancelFriendlySpell(); return; }
	// If a Lua EditBox has keyboard focus, dispatch OnEscapePressed to it first
	if (UIManager && UIManager->GetFrameManager())
	{
		if (UIManager->GetFrameManager()->DispatchEditBoxEscapePressed())
		{
			return;
		}
	}

	if (IsWowUiConsumingKeyboardInput())
	{
		return; // Don't process escape when typing in chat
	}

    // Let stock dialogs handle Escape before the cursor or the selected unit changes.
    if (UIManager && UIManager->GetLuaVM() && UIManager->GetLuaVM()->IsInitialized())
    {
        UIManager->GetLuaVM()->BeginCallback();
        if (FWowKeyBindings::DismissPopups(UIManager->GetLuaVM()->GetState())) return;
    }

    // With an active cast, the stock Escape handler closes menus before
    // SpellStopCasting and consumes a successful stop before clearing the target.
    if (ConnectionManager && ConnectionManager->HasSpellToStop())
    {
        auto* Lua = UIManager ? UIManager->GetLuaVM() : nullptr;
        if (Lua && Lua->IsInitialized() &&
            Lua->ExecuteString(TEXT("ToggleGameMenu()"), TEXT("=keybind_EscapeCast"))) return;
        if (ConnectionManager->StopCasting()) return;
    }

    if(ConnectionManager && (ConnectionManager->HasPendingGlyph() || ConnectionManager->HasPendingItemSpell() ||
        ConnectionManager->HasPendingWorldItemSpell()))
    {
        ConnectionManager->CancelGlyphUse(); ConnectionManager->CancelItemSpell(); return;
    }
    if(ConnectionManager && ConnectionManager->IsRepairMode()) { ConnectionManager->SetRepairMode(false); return; }
    if(ConnectionManager && ConnectionManager->HasCursorPayload())
    {
        ConnectionManager->ClearCursorPayload(); return;
    }
    if (UIManager && UIManager->CancelGuildBankItemCursor()) return;
    if (ConnectionManager && ConnectionManager->CancelDeferredItemAction()) return;

	// 1. Stop auto-attack
	if (bIsAutoAttacking)
	{
		StopAutoAttack();
	}

	// 2. Clear target
	if(GameUI && GameUI->CloseActiveWindow()) return;
	if(UIManager && UIManager->GetFrameManager())
	{
		const int64 Map=UIManager->GetFrameManager()->FindFrame(TEXT("WorldMapFrame"));
		if(UIManager->GetFrameManager()->IsFrameHierarchyShown(Map)) { UIManager->MapCommand(3); return; }
	}
	if (TargetGuid != 0)
	{
		SetTarget(0);
		return;
	}

	// 3. If no target, try closing UI panels via WoW Lua
	if (UIManager && UIManager->GetLuaVM() && UIManager->GetLuaVM()->IsInitialized())
	{
		UIManager->GetLuaVM()->ExecuteString(TEXT("ToggleGameMenu()"),TEXT("=keybind_Escape"));
	}
}

void AWowGameplayController::UpdateAuraDisplay()
{
	if (!ConnectionManager) return;

	// Clear existing aura icons
	if (PlayerBuffBar.IsValid())
	{
		PlayerBuffBar->ClearChildren();
	}
	if (TargetBuffBar.IsValid())
	{
		TargetBuffBar->ClearChildren();
	}

	// Get the DBC store for spell lookups
	const FDbcStore& DbcStore = FDbcStore::Get();
	if (!DbcStore.IsDeferredLoaded())
	{
		// Skip aura display if spell DBC is not loaded yet
		return;
	}

	// Update player auras
	const uint64 LocalGuid = ConnectionManager->PacketHandler.EntityManager.LocalPlayerGuid;
	const FWowEntity* LocalEntity = ConnectionManager->PacketHandler.EntityManager.Find(LocalGuid);
	if (LocalEntity && PlayerBuffBar.IsValid())
	{
		int32 IconsAdded = 0;
		for (int32 i = 0; i < LocalEntity->Auras.Num() && IconsAdded < 16; ++i)
		{
			const FAuraInfo& Aura = LocalEntity->Auras[i];
			if (Aura.bActive && Aura.SpellId > 0)
			{
				// Look up spell information
				const FSpellDbcEntry* SpellEntry = DbcStore.Spells().GetById(Aura.SpellId);
				FString SpellName = TEXT("Unknown");
				FLinearColor AuraColor = FLinearColor::White;

				if (SpellEntry)
				{
					SpellName = SpellEntry->SpellName;
					AuraColor = GetSpellSchoolColor(SpellEntry->SchoolMask);
				}

				// Determine if this is a buff or debuff (simplified - player's own auras are buffs)
				FLinearColor BorderColor = FLinearColor(0.0f, 0.8f, 0.0f); // Green for buffs

				// Create aura icon
				TSharedRef<SWidget> AuraIcon = SNew(SBorder)
					.BorderImage(FCoreStyle::Get().GetBrush("GenericWhiteBox"))
					.BorderBackgroundColor(AuraColor)
					.Padding(FMargin(1))
					.ToolTipText(FText::FromString(FString::Printf(TEXT("%s%s"),
						*SpellName,
						Aura.Charges > 1 ? *FString::Printf(TEXT(" (%d)"), Aura.Charges) : TEXT(""))))
					[
						SNew(SBox)
						.WidthOverride(18)
						.HeightOverride(18)
						[
							SNew(SBorder)
							.BorderImage(FCoreStyle::Get().GetBrush("GenericWhiteBox"))
							.BorderBackgroundColor(BorderColor)
							.Padding(FMargin(0))
							[
								SNew(STextBlock)
								.Text(Aura.Charges > 1 ? FText::FromString(FString::Printf(TEXT("%d"), Aura.Charges)) : FText::GetEmpty())
								.Font(FCoreStyle::GetDefaultFontStyle("Regular", 8))
								.ColorAndOpacity(FLinearColor::White)
								.Justification(ETextJustify::Center)
							]
						]
					];

				PlayerBuffBar->AddSlot()
				.AutoWidth()
				.Padding(1, 0)
				[
					AuraIcon
				];

				IconsAdded++;
			}
		}
	}

	// Update target auras
	if (TargetGuid != 0)
	{
		const FWowEntity* TargetEntity = ConnectionManager->PacketHandler.EntityManager.Find(TargetGuid);
		if (TargetEntity && TargetBuffBar.IsValid())
		{
			int32 IconsAdded = 0;
			for (int32 i = 0; i < TargetEntity->Auras.Num() && IconsAdded < 16; ++i)
			{
				const FAuraInfo& Aura = TargetEntity->Auras[i];
				if (Aura.bActive && Aura.SpellId > 0)
				{
					// Look up spell information
					const FSpellDbcEntry* SpellEntry = DbcStore.Spells().GetById(Aura.SpellId);
					FString SpellName = TEXT("Unknown");
					FLinearColor AuraColor = FLinearColor::White;

					if (SpellEntry)
					{
						SpellName = SpellEntry->SpellName;
						AuraColor = GetSpellSchoolColor(SpellEntry->SchoolMask);
					}

					// Determine if this is a buff or debuff
					// If caster is the local player, it's a debuff we cast (red border)
					// Otherwise, it's likely a debuff on our target (also red border)
					FLinearColor BorderColor = FLinearColor(0.8f, 0.0f, 0.0f); // Red for debuffs
					if (Aura.CasterGuid == LocalGuid)
					{
						// This is our spell on the target - could be buff or debuff
						// For simplicity, show as green (our beneficial spells)
						BorderColor = FLinearColor(0.0f, 0.8f, 0.0f);
					}

					// Create aura icon
					TSharedRef<SWidget> AuraIcon = SNew(SBorder)
						.BorderImage(FCoreStyle::Get().GetBrush("GenericWhiteBox"))
						.BorderBackgroundColor(AuraColor)
						.Padding(FMargin(1))
						.ToolTipText(FText::FromString(FString::Printf(TEXT("%s%s"),
							*SpellName,
							Aura.Charges > 1 ? *FString::Printf(TEXT(" (%d)"), Aura.Charges) : TEXT(""))))
						[
							SNew(SBox)
							.WidthOverride(18)
							.HeightOverride(18)
							[
								SNew(SBorder)
								.BorderImage(FCoreStyle::Get().GetBrush("GenericWhiteBox"))
								.BorderBackgroundColor(BorderColor)
								.Padding(FMargin(0))
								[
									SNew(STextBlock)
									.Text(Aura.Charges > 1 ? FText::FromString(FString::Printf(TEXT("%d"), Aura.Charges)) : FText::GetEmpty())
									.Font(FCoreStyle::GetDefaultFontStyle("Regular", 8))
									.ColorAndOpacity(FLinearColor::White)
									.Justification(ETextJustify::Center)
								]
							]
						];

					TargetBuffBar->AddSlot()
					.AutoWidth()
					.Padding(1, 0)
					[
						AuraIcon
					];

					IconsAdded++;
				}
			}
		}
	}
}

// ── Guild Roster Methods ──────────────────────────────────────────────────────

void AWowGameplayController::OnGuildRosterKey()
{
	if (!GuildRosterWidget.IsValid())
	{
		CreateGuildRoster();
	}

	if (GuildRosterWidget.IsValid())
	{
		GuildRosterWidget->ToggleVisibility();
	}
}

void AWowGameplayController::CreateGuildRoster()
{
	if (GuildRosterWidget.IsValid())
	{
		return; // Already created
	}

	// Get the packet handler for guild data
	FWowPacketHandler* PacketHandler = nullptr;
	if (ConnectionManager)
	{
		PacketHandler = &ConnectionManager->PacketHandler;
	}

	if (!PacketHandler)
	{
		UE_LOG(LogWowGameplay, Warning, TEXT("Cannot create guild roster: no packet handler available"));
		return;
	}

	// Create the guild roster widget
	GuildRosterWidget = SNew(SWowGuildRoster, PacketHandler);

	// Add to viewport
	if (GEngine && GEngine->GameViewport)
	{
		GEngine->GameViewport->AddViewportWidgetContent(
			GuildRosterWidget.ToSharedRef(),
			10 // Z-order: above most UI but below tooltips
		);
	}

	// Bind to guild roster updates
	if (PacketHandler)
	{
		PacketHandler->OnGuildRosterUpdated.AddUObject(this, &AWowGameplayController::OnGuildRosterUpdated);
	}
}

void AWowGameplayController::OnGuildRosterUpdated()
{
	if (GuildRosterWidget.IsValid())
	{
		GuildRosterWidget->UpdateGuildRoster();
	}
}

// ── Mailbox Methods ────────────────────────────────────────────────────────────

void AWowGameplayController::ShowMailbox(int64 MailboxGuid)
{
    if(!ConnectionManager || !MailboxGuid) return;
    ConnectionManager->PacketHandler.CloseAuctionHouse();
    ConnectionManager->OpenMail(uint64(MailboxGuid));
    if(UIManager && UIManager->IsUILoaded())
    {
        if(ConnectionManager->PacketHandler.Merchant.Open) { ConnectionManager->CloseMerchant(); FireUIEvent(TEXT("MERCHANT_CLOSED")); }
        if(ConnectionManager->PacketHandler.CurrentBankerGuid) { ConnectionManager->CloseBank(); FireUIEvent(TEXT("BANKFRAME_CLOSED")); }
        FireUIEvent(TEXT("MAIL_SHOW")); return;
    }
	if (!MailboxWidget.IsValid())
	{
		CreateMailbox();
	}

	if (MailboxWidget.IsValid())
	{
		MailboxWidget->Show(static_cast<uint64>(MailboxGuid));
	}
}

void AWowGameplayController::CreateMailbox()
{
	if (MailboxWidget.IsValid())
	{
		return; // Already created
	}

	if (!ConnectionManager)
	{
		UE_LOG(LogWowGameplay, Warning, TEXT("Cannot create mailbox: no connection manager available"));
		return;
	}

	// Create the mailbox widget
	MailboxWidget = SNew(SWowMailbox, ConnectionManager);

	// Add to viewport
	if (GEngine && GEngine->GameViewport)
	{
		GEngine->GameViewport->AddViewportWidgetContent(
			MailboxWidget.ToSharedRef(),
			10 // Z-order: above most UI but below tooltips
		);
	}
}

void AWowGameplayController::InitializeAudioSystem(AWowWorldManager* WorldManager)
{
	if (!WorldManager || !GetWorld())
	{
		UE_LOG(LogWowGameplay, Warning, TEXT("Cannot initialize audio system: missing WorldManager or World"));
		return;
	}

	// Check if audio manager already exists
	TArray<AActor*> AudioManagers;
	UGameplayStatics::GetAllActorsOfClass(GetWorld(), AWowAudioManager::StaticClass(), AudioManagers);

	AWowAudioManager* AudioManager = nullptr;
	if (AudioManagers.Num() > 0)
	{
		AudioManager = Cast<AWowAudioManager>(AudioManagers[0]);
		UE_LOG(LogWowGameplay, Log, TEXT("Found existing audio manager"));
	}
	else
	{
		// Spawn the audio manager (no fixed name to avoid duplicate name crashes)
		AudioManager = GetWorld()->SpawnActor<AWowAudioManager>(AWowAudioManager::StaticClass());
		if (AudioManager)
		{
			UE_LOG(LogWowGameplay, Log, TEXT("Spawned new audio manager"));
		}
		else
		{
			UE_LOG(LogWowGameplay, Error, TEXT("Failed to spawn audio manager"));
			return;
		}
	}

	// Initialize the audio manager with the MPQ manager
	if (AudioManager && WorldManager->GetMpqManager())
	{
		AudioManager->SetMpqManager(WorldManager->GetMpqManager());

		// Set initial zone if we have a local player
		if (ConnectionManager)
		{
			const FWowEntity* LocalPlayer = ConnectionManager->PacketHandler.EntityManager.GetLocalPlayer();
			if (LocalPlayer)
			{
				// For now, start with a default zone music
				// In a full implementation, you'd get this from the world state or player location
				AudioManager->SetCurrentZone(1, 1); // Dun Morogh as example
			}
		}

		UE_LOG(LogWowGameplay, Log, TEXT("Audio system initialized successfully"));
	}
}

void AWowGameplayController::FireUIEvent(const FString& EventName, const TArray<FString>& Args)
{
	if (UIManager && UIManager->GetEventSystem())
	{
		UIManager->GetEventSystem()->FireEvent(EventName, Args);
	}
}
