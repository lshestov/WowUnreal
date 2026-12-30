#include "WowLoginController.h"
#include "WowConnectionManager.h"
#include "WowLoginWidget.h"
#include "WowLoginPreferences.h"
#include "WowFrontendCursor.h"
#include "WowRealmSelectWidget.h"
#include "WowCharacterSelectWidget.h"
#include "WowCharacterCreateWidget.h"

#include "WowLoginScene.h"
#include "WowCharacterPreview.h"
#include "WowCredentialStore.h"
#include "WowGameplayController.h"
#include "WowPlayerCharacter.h"
#include "WowPlayerMovementComponent.h"
#include "WowWorldCollision.h"
#include "Coord/WowCoordinate.h"
#include "WowM2AnimInstance.h"
// removed: now using SWowLoadingScreen.h
#include "GameFramework/CharacterMovementComponent.h"
#include "Components/CapsuleComponent.h"
#include "WowWorldManager.h"
#include "WowAudioManager.h"
#include "WowUIManager.h"
#include "WowLuaVM.h"
#include "WowSavedVariables.h"
#include "WowEventSystem.h"
#include "SWowLoadingScreen.h"
#include "SWowCombatLog.h"
#include "SWowChatWindow.h"
#include "Kismet/GameplayStatics.h"
#include "Engine/GameViewportClient.h"
#include "Components/CanvasPanel.h"
#include "Framework/Application/SlateApplication.h"
#include "Widgets/SOverlay.h"
#include "Widgets/SViewport.h"
// SOverlay.h already included above
#include "Formats/Dbc/DbcStore.h"
#include "WowAssetCache.h"
#include "Mpq/MpqManager.h"
#include "WowTextureFactory.h"
#include "Formats/BlpParser.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformTime.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/OutputDeviceRedirector.h"
#include "UnrealClient.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "StaticMeshResources.h"
#include "Materials/Material.h"
#include "UObject/UObjectIterator.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Rendering/SkeletalMeshRenderData.h"

DEFINE_LOG_CATEGORY_STATIC(LogWowLogin, Log, All);

namespace
{
void HideLogoutPopups(UWowUIManager& UI)
{
    if (UI.IsUILoaded() && UI.GetLuaVM())
        UI.GetLuaVM()->ExecuteString(TEXT("StaticPopup_Hide('CAMP'); StaticPopup_Hide('QUIT')"), TEXT("=logout_cleanup"));
}

void ApplyWowLoginUiInputMode(APlayerController* PlayerController, const TSharedPtr<SWidget>& WidgetToFocus)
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
}

AWowLoginController::AWowLoginController()
{
    PrimaryActorTick.bCanEverTick = true;
}

void AWowLoginController::BeginPlay()
{
    Super::BeginPlay();
    StartLoginFlow();
}

void AWowLoginController::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
    FScreenshotRequest::OnScreenshotRequestProcessed().Remove(WorldScreenshotProcessedHandle);
    if (ConnectionManager) ConnectionManager->Disconnect();
    ClearCurrentScreen();
    if(IsValid(MenuAudio)){MenuAudio->SetGlueMode(false);MenuAudio->Destroy();}MenuAudio=nullptr;
    Super::EndPlay(EndPlayReason);
}

void AWowLoginController::StartLoginFlow()
{
    AutoLoginOptions = FWowAutoLoginOptions::Parse(FCommandLine::Get());
    bAutoLoginActive = AutoLoginOptions.bEnabled;
    AutoLoginStartedAt = FPlatformTime::Seconds();
    FParse::Value(FCommandLine::Get(), TEXT("-autologintimeout="), AutoLoginTimeoutSeconds);
    AutoLoginTimeoutSeconds = FMath::Clamp(AutoLoginTimeoutSeconds, 10.0f, 600.0f);
    FParse::Value(FCommandLine::Get(), TEXT("-worldscreenshot="), WorldScreenshotPath);
    FParse::Value(FCommandLine::Get(), TEXT("-worldscreenshotdelay="), WorldScreenshotDelaySeconds);
    WorldScreenshotDelaySeconds = FMath::Clamp(WorldScreenshotDelaySeconds, 0.0f, 60.0f);
    FParse::Value(FCommandLine::Get(), TEXT("qacharacterpetcapture="), PetPreviewCaptureDirectory);
    bQuitAfterWorldScreenshot = FParse::Param(FCommandLine::Get(), TEXT("quitafterworldscreenshot"))
        || !PetPreviewCaptureDirectory.IsEmpty();
    if (!WorldScreenshotPath.IsEmpty())
    {
        if (FPaths::IsRelative(WorldScreenshotPath))
        {
            WorldScreenshotPath = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Screenshots"), WorldScreenshotPath);
        }
        WorldScreenshotPath = FPaths::ConvertRelativePathToFull(WorldScreenshotPath);
        WorldScreenshotPath = FPaths::SetExtension(WorldScreenshotPath, TEXT("png"));
    }
    ConnectionManager = NewObject<UWowConnectionManager>(this);
    ConnectionManager->OnStateChanged.AddDynamic(this, &AWowLoginController::OnStateChanged);
    ConnectionManager->OnRealmList.AddDynamic(this, &AWowLoginController::OnRealmList);
    ConnectionManager->OnCharacterList.AddDynamic(this, &AWowLoginController::OnCharacterList);
    ConnectionManager->OnError.AddDynamic(this, &AWowLoginController::OnError);
    ConnectionManager->OnWorldConnectionLost.AddUObject(this, &AWowLoginController::OnWorldConnectionLost);
    ConnectionManager->OnCharCreateResult.AddDynamic(this, &AWowLoginController::OnCharCreateResult);
    ConnectionManager->OnLogoutResponse.AddWeakLambda(this, [this](EWowLogoutMode Mode, uint32 Reason, bool bInstant)
    {
        const auto* UI = GetGameInstance()->GetSubsystem<UWowUIManager>();
        if (!UI || !UI->IsUILoaded()) return;
        auto* Events = UI->GetEventSystem();
        if (Reason != 0)
            Events->FireEvent(TEXT("UI_ERROR_MESSAGE"), {Events->ResolveText(TEXT("ERR_LOGOUT_FAILED"))});
        else if (!bInstant)
            Events->FireEvent(Mode == EWowLogoutMode::ExitGame ? TEXT("PLAYER_QUITING") : TEXT("PLAYER_CAMPING"));
    });
    ConnectionManager->OnLogoutCancelAcknowledged.AddWeakLambda(this, [this]
    {
        if (const auto* UI = GetGameInstance()->GetSubsystem<UWowUIManager>(); UI && UI->IsUILoaded())
            UI->GetEventSystem()->FireEvent(TEXT("LOGOUT_CANCEL"));
    });
    ConnectionManager->OnExitGame.AddWeakLambda(this, [this](bool bWorldLogoutCompleted)
    {
        if (!bWorldLogoutCompleted)
        {
            if (const auto* UI = GetGameInstance()->GetSubsystem<UWowUIManager>(); UI && UI->GetLuaVM())
                FWowSavedVariables::SaveAll(UI->GetLuaVM()->GetState());
        }
        FPlatformMisc::RequestExit(false);
    });
    ConnectionManager->OnLogoutComplete.AddWeakLambda(this,[this]
    {
        if(WorldManager) WorldManager->SuspendStreaming();
        bWorldEntryComplete=false; bWaitingForInitialLoad=false; bPendingGroundSnap=false;
        if(auto* Gameplay=Cast<AWowGameplayController>(UGameplayStatics::GetPlayerController(this,0))) Gameplay->PrepareCharacterSelect();
        if(auto* UI=GetGameInstance()->GetSubsystem<UWowUIManager>())
        {
            HideLogoutPopups(*UI);
            UI->GetEventSystem()->FireEvent(TEXT("PLAYER_LEAVING_WORLD"));
            if (UI->GetLuaVM())
                FWowSavedVariables::SaveAll(UI->GetLuaVM()->GetState());
            UI->SetWorldUiVisible(false);
        }
        if(auto* PC=UGameplayStatics::GetPlayerController(this,0)) if(APawn* Pawn=PC->GetPawn())
        {
            Pawn->SetActorHiddenInGame(true); SuspendPawnUntilGroundReady(Pawn);
        }
    });

    ShowLoginScreen();

    // Show mouse cursor
    if (APlayerController* PC = UGameplayStatics::GetPlayerController(this, 0))
    {
        PC->bShowMouseCursor = true;
        ApplyWowLoginUiInputMode(PC, GEngine && GEngine->GameViewport
            ? StaticCastSharedPtr<SWidget>(GEngine->GameViewport->GetGameViewportWidget())
            : nullptr);
    }
}

void AWowLoginController::OnStateChanged(EWowSessionState NewState)
{
    UE_LOG(LogWowLogin, Log, TEXT("Session state: %d"), static_cast<int32>(NewState));

    switch (NewState)
    {
    case EWowSessionState::Disconnected:
        ClearLoadingScreenWorldObserver();
        break;
    case EWowSessionState::AuthHaveRealmList:
        ShowRealmSelectScreen(ConnectionManager->GetCachedRealms());
        break;
    case EWowSessionState::WorldAuthenticated:
        SetStatusText(TEXT("Requesting character list..."));
        ConnectionManager->RequestCharacterList();
        break;
    case EWowSessionState::WorldHaveCharList:
        if (ConnectionManager->GetLoginRejection().IsSet())
        {
            static const TCHAR* Reasons[] = {
                TEXT("Login failed. Please try again."), TEXT("The world server is unavailable."),
                TEXT("A character with that name is already in the world."), TEXT("No instance servers are available."),
                TEXT("Login is disabled for this character."), TEXT("Character not found."),
                TEXT("Character transfer is still in progress."), TEXT("This character has a billing lock."),
                TEXT("Close your remote session before entering the world.")
            };
            const uint8 Reason = ConnectionManager->GetLoginRejection().GetValue();
            ResetFailedWorldEntry();
            ShowCharacterSelectScreen(ConnectionManager->GetCachedCharacters());
            SetStatusText(Reasons[Reason < UE_ARRAY_COUNT(Reasons) ? Reason : 0]);
            break;
        }
        // If -createchar flag AND no characters exist, auto-create a Human Mage
        if (FParse::Param(FCommandLine::Get(), TEXT("createchar")) && !bCharCreateSent
            && ConnectionManager->GetCachedCharacters().Num() == 0)
        {
            bCharCreateSent = true;
            FString CharName;
            if (!FParse::Value(FCommandLine::Get(), TEXT("-charname="), CharName))
            {
                // WoW names must be letters only — generate a random valid name
                static const TCHAR* Prefixes[] = { TEXT("Thorn"), TEXT("Ash"), TEXT("Elm"), TEXT("Oak"), TEXT("Frost"), TEXT("Storm"), TEXT("Dawn"), TEXT("Dusk") };
                static const TCHAR* Suffixes[] = { TEXT("wind"), TEXT("blade"), TEXT("fire"), TEXT("song"), TEXT("heart"), TEXT("vale"), TEXT("keep"), TEXT("ward") };
                int32 P = FMath::RandRange(0, UE_ARRAY_COUNT(Prefixes) - 1);
                int32 S = FMath::RandRange(0, UE_ARRAY_COUNT(Suffixes) - 1);
                CharName = FString(Prefixes[P]) + Suffixes[S];
            }
            UE_LOG(LogWowLogin, Log, TEXT("Auto-creating character: %s (Human Mage)"), *CharName);
            // Human=1, Mage=8, Male=0
            ConnectionManager->CreateCharacter(CharName, 1, 8, 0, 0, 0, 0, 0, 0);
            SetStatusText(FString::Printf(TEXT("Creating character %s..."), *CharName));
        }
        else
        {
            ShowCharacterSelectScreen(ConnectionManager->GetCachedCharacters());
        }
        break;
    case EWowSessionState::WorldEnteringWorld:
        if(WorldManager) WorldManager->SuspendStreaming();
        // Bind entity events and set defer flag BEFORE the server sends LOGIN_VERIFY_WORLD
        // so we capture the spawn position without teleporting the pawn
        {
            AWowGameplayController* GPC = Cast<AWowGameplayController>(
                UGameplayStatics::GetPlayerController(this, 0));
            if (GPC)
            {
                if (!GPC->ConnectionManager)
                {
                    GPC->ConnectionManager = ConnectionManager;
                    GPC->BindEntityEvents();
                    UE_LOG(LogWowLogin, Log, TEXT("Pre-bound ConnectionManager to GameplayController (before world entry)"));
                }
                // Defer teleport until terrain loads
                GPC->bDeferSpawnTeleport = true;

                // Hide pawn while loading
                if (APawn* Pawn = GPC->GetPawn())
                {
                    Pawn->SetActorHiddenInGame(true);
                    Pawn->SetActorEnableCollision(false);
                    Pawn->SetActorLocation(FVector::ZeroVector);
                    if (ACharacter* Char = Cast<ACharacter>(Pawn))
                    {
                        Char->GetCharacterMovement()->GravityScale = 0.0f;
                        Char->GetCharacterMovement()->Velocity = FVector::ZeroVector;
                    }
                }
            }
        }
        break;
    case EWowSessionState::WorldInGame:
        UE_LOG(LogWowLogin, Log, TEXT("Entered world — showing loading screen"));
        if(MenuAudio) MenuAudio->SetGlueMode(false);
        ClearCurrentScreen();
        ShowLoadingScreen(ConnectionManager->PacketHandler.CurrentMapId);
        InitializeWorldSystems();
        break;
    default:
        break;
    }
}

void AWowLoginController::OnRealmList(const TArray<FWowRealmInfo>& Realms)
{
    if (bAutoLoginActive)
    {
        const int32 Index = AutoLoginOptions.FindRealm(Realms);
        if (Index == INDEX_NONE)
        {
            StopAutoLogin(TEXT("Requested realm not found, or the realm list is empty."));
            return;
        }
        UE_LOG(LogWowLogin, Log, TEXT("Autologin: selecting realm '%s'"), *Realms[Index].Name);
        HandleRealmSelected(Index);
        return;
    }
    if (Realms.Num() == 1)
    {
        UE_LOG(LogWowLogin, Log, TEXT("Auto-selecting single realm: %s"), *Realms[0].Name);
        HandleRealmSelected(0);
    }
}

void AWowLoginController::OnCharacterList(const TArray<FWowCharacterInfo>& Characters)
{
    bCreationPending=false;
    bCharacterDeletePending=false;
    UE_LOG(LogWowLogin, Log, TEXT("Received %d characters"), Characters.Num());

    FString CreationProbePath;
    if (FParse::Value(FCommandLine::Get(),TEXT("charactercreationprobe="),CreationProbePath)) bAutoLoginActive=false;
    // Auto-enter world with first character when -autologin is active
    // Skip if -createchar is set — we'll enter after creation completes
    if (bAutoLoginActive
        && !FParse::Param(FCommandLine::Get(), TEXT("createchar")))
    {
        const int32 Index = AutoLoginOptions.FindCharacter(Characters);
        if (Index == INDEX_NONE)
        {
            StopAutoLogin(TEXT("Requested character not found, or this account has no characters."));
            return;
        }
        bAutoLoginActive = false; // One automatic entry per launch, including list refreshes.
        if (!PetPreviewCaptureDirectory.IsEmpty())
        {
            const auto& Character = Characters[Index];
            const auto Realms = ConnectionManager->GetCachedRealms();
            const bool bOwnedFixture = ConnectionManager->GetAccountName().StartsWith(TEXT("QA_UI_"))
                && AutoLoginOptions.CharacterName == Character.Name && Character.Name.StartsWith(TEXT("Uiq"))
                && (Character.Class == 3 || Character.Class == 9)
                && Realms.Num() == 1 && Realms[0].Address == TEXT("127.0.0.1") && Realms[0].Port == 8085;
            if (!bOwnedFixture || FPaths::GetCleanFilename(PetPreviewCaptureDirectory) != TEXT("captures")
                || !IFileManager::Get().DirectoryExists(*PetPreviewCaptureDirectory))
            {
                StopAutoLogin(TEXT("Pet preview requires an owned local QA character and capture directory."));
                return;
            }
            HighlightedCharacterGuid = Character.Guid;
            PetPreviewCaptureStartedAt = FPlatformTime::Seconds();
            ShowCharacterSelectScreen(Characters);
            return;
        }
        UE_LOG(LogWowLogin, Log, TEXT("Autologin: entering world with '%s' (GUID %lld)"),
            *Characters[Index].Name, Characters[Index].Guid);
        HandleCharacterSelected(Characters[Index].Guid);
        return;
    }

    // If we just created a character and want to auto-enter
    if (bAutoEnterAfterCreate && Characters.Num() > 0)
    {
        bAutoEnterAfterCreate = false;
        // Enter with the last character (the one just created)
        const FWowCharacterInfo& NewChar = Characters.Last();
        UE_LOG(LogWowLogin, Log, TEXT("Auto-entering world with newly created '%s' (GUID %lld)"),
            *NewChar.Name, NewChar.Guid);
        HandleCharacterSelected(NewChar.Guid);
        return;
    }

    // If we're on the create screen (post-creation refresh), go back to select
    if (CharCreateWidget.IsValid())
    {
        ShowCharacterSelectScreen(Characters);
    }
}

void AWowLoginController::OnWorldConnectionLost()
{
    // At this point the failed socket has already been retired. A lost
    // connection must not replay a pending create/delete request or autologin.
    bCreationPending = bCharacterDeletePending = bAutoEnterAfterCreate = false;
    HighlightedCharacterGuid = 0;
    if (auto* UI = GetGameInstance()->GetSubsystem<UWowUIManager>(); UI && UI->IsUILoaded())
    {
        HideLogoutPopups(*UI);
        if (bWorldEntryComplete)
            UI->GetEventSystem()->FireEvent(TEXT("PLAYER_LEAVING_WORLD"));
    }
    ResetFailedWorldEntry();
    WorldReadyAt = -1.0;
    ShowLoginScreen();
    if (auto* PC = UGameplayStatics::GetPlayerController(this, 0))
    {
        PC->bShowMouseCursor = true;
        ApplyWowLoginUiInputMode(PC, CurrentWidget);
    }
    LoginWidget->ShowDisconnectNotice();
    UE_LOG(LogWowLogin, Log, TEXT("World connection lost. Returned to login."));
}

void AWowLoginController::OnError(const FString& Msg)
{
    bCreationPending=false;
    bCharacterDeletePending=false;
    if(CharSelectWidget) CharSelectWidget->CompleteDeletion(false,FString::Printf(TEXT("Connection error: %s"),*Msg));
    if (CharCreateWidget) CharCreateWidget->CompleteRequest(FString::Printf(TEXT("Connection error: %s"),*Msg));
    if (AutoLoginOptions.bEnabled && bAutoLoginSubmitted && !bWorldEntryComplete)
    {
        StopAutoLogin(Msg);
        return;
    }
    UE_LOG(LogWowLogin, Error, TEXT("Connection error: %s"), *Msg);
    LeaveLoadingScreenAfterError();
    SetStatusText(FString::Printf(TEXT("Error: %s"), *Msg));
}

void AWowLoginController::OnCharCreateResult(uint8 ResultCode)
{
    if(bCharacterDeletePending)
    {
        const bool Success=ResultCode==0x47;
        if(!Success) bCharacterDeletePending=false;
        const FString Message=Success?TEXT("Character deleted. Refreshing the list..."):ResultCode==0x49?TEXT("This character is locked for transfer."):
            ResultCode==0x4A?TEXT("Transfer guild leadership before deleting this character."):ResultCode==0x4B?TEXT("Transfer arena captaincy before deleting this character."):TEXT("Character deletion failed.");
        if(CharSelectWidget) CharSelectWidget->CompleteDeletion(Success,Message);
        return;
    }
    bCreationPending=ResultCode==0x2F; ++CreationResultSerial; LastCreationResult=ResultCode;
    if (ResultCode == 0x2F)
    {
        UE_LOG(LogWowLogin, Log, TEXT("Character created successfully"));
        SetStatusText(TEXT("Character created! Refreshing character list..."));
        if (CharCreateWidget) CharCreateWidget->CompleteRequest(TEXT("Character created! Refreshing character list..."),true);
        // ConnectionManager auto-refreshes char list → OnCharacterList will navigate back

        // If -createchar was used, auto-login with the newly created character
        if (FParse::Param(FCommandLine::Get(), TEXT("createchar")))
        {
            bAutoEnterAfterCreate = true;
        }
    }
    else
    {
        FString ErrMsg;
        switch (ResultCode)
        {
        case 0x30: ErrMsg=TEXT("Server could not create the character"); break;
        case 0x31: ErrMsg=TEXT("Character creation failed"); break;
        case 0x32: ErrMsg=TEXT("Name already in use"); break;
        case 0x33: ErrMsg=TEXT("Character creation disabled"); break;
        case 0x34: ErrMsg=TEXT("Opposing factions are not allowed on this PvP realm"); break;
        case 0x35: ErrMsg=TEXT("Realm character limit reached"); break;
        case 0x36: ErrMsg=TEXT("Account character limit reached"); break;
        case 0x37: ErrMsg=TEXT("Realm queue prevents creation"); break;
        case 0x38: ErrMsg=TEXT("Creation is limited to existing players"); break;
        case 0x39: case 0x3a: ErrMsg=TEXT("Required expansion is unavailable"); break;
        case 0x3b: ErrMsg=TEXT("Death Knight requires a higher level character on this realm"); break;
        case 0x3c: ErrMsg=TEXT("Death Knight limit reached"); break;
        case 0x3e: ErrMsg=TEXT("This race/class is restricted by the server"); break;
        case 0x58: case 0x59: ErrMsg=TEXT("Please enter a valid name"); break;
        case 0x5a: ErrMsg=TEXT("Name too short"); break;
        case 0x5b: ErrMsg=TEXT("Name too long"); break;
        case 0x5c: ErrMsg=TEXT("Name contains invalid characters"); break;
        case 0x5d: ErrMsg=TEXT("Name has mixed languages"); break;
        case 0x5e: ErrMsg=TEXT("Name is profane"); break;
        case 0x5f: ErrMsg=TEXT("Name is reserved"); break;
        case 0x60: case 0x61: ErrMsg=TEXT("Invalid apostrophes in name"); break;
        case 0x62: ErrMsg=TEXT("Name contains three consecutive letters"); break;
        case 0x63: case 0x64: ErrMsg=TEXT("Invalid spaces in name"); break;
        case 0x65: case 0x66: ErrMsg=TEXT("Invalid sequence of Russian characters"); break;
        default: ErrMsg = FString::Printf(TEXT("Creation failed (0x%02X)"), ResultCode); break;
        }
        SetStatusText(FString::Printf(TEXT("Error: %s"), *ErrMsg));
        if(CharCreateWidget) CharCreateWidget->CompleteRequest(FString::Printf(TEXT("Error: %s"),*ErrMsg));
    }
}

void AWowLoginController::InitializeWorldSystems()
{
    UWorld* World = GetWorld();
    if (!World) return;

    // 1. Enable terrain streaming on the WorldManager (loads WDT/WDL)
    if (WorldManager)
    {
        if(!ConnectionManager || !WorldManager->SelectMap(ConnectionManager->PacketHandler.CurrentMapId))
        {StopAutoLogin(TEXT("The server selected an unknown map.")); return;}
        WorldManager->EnableTerrainStreaming();
    }

    // 2. Ensure ConnectionManager is bound to GameplayController
    //    (may already be bound from WorldEnteringWorld state)
    if (AWowGameplayController* GPC = Cast<AWowGameplayController>(UGameplayStatics::GetPlayerController(this, 0)))
    {
        if (!GPC->ConnectionManager)
        {
            GPC->ConnectionManager = ConnectionManager;
            GPC->BindEntityEvents();
            UE_LOG(LogWowLogin, Log, TEXT("Bound ConnectionManager to GameplayController"));
        }
    }

    // 3. Start AudioManager (find existing or spawn new)
    if (WorldManager && WorldManager->GetMpqManager())
    {
        TArray<AActor*> ExistingAudio;
        UGameplayStatics::GetAllActorsOfClass(World, AWowAudioManager::StaticClass(), ExistingAudio);
        AWowAudioManager* AudioMgr = ExistingAudio.Num() > 0 ? Cast<AWowAudioManager>(ExistingAudio[0]) : nullptr;
        if (!AudioMgr)
        {
            AudioMgr = World->SpawnActor<AWowAudioManager>(AWowAudioManager::StaticClass());
            UE_LOG(LogWowLogin, Log, TEXT("Spawned AudioManager"));
        }
        if (AudioMgr)
        {
            AudioMgr->SetMpqManager(WorldManager->GetMpqManager());
        }
    }

    // 4. Load UI system (Lua VM + FrameXML)
    if (WorldManager && WorldManager->GetMpqManager())
    {
        if (UGameInstance* GI = GetGameInstance())
        {
            if (UWowUIManager* UIManager = GI->GetSubsystem<UWowUIManager>())
            {
                UIManager->SetConnectionManager(ConnectionManager);
                if(UIManager->IsUILoaded())
                {
                    UIManager->SetWorldUiVisible(true);
                    UIManager->GetLuaVM()->ExecuteString(TEXT("ReloadUI()"),TEXT("=character_reentry"));
                    return;
                }
                // Create root canvas for WoW UI frame system
                if (GEngine && GEngine->GameViewport)
                {
                    // Create the root canvas and add it to the viewport via a
                    // full-screen Slate wrapper. The key is that the SConstraintCanvas
                    // must be the TOP widget added to the viewport overlay — then the
                    // overlay slot's HAlign_Fill / VAlign_Fill will give it the full
                    // viewport geometry, and the inner anchored slot stretches to match.
                    UCanvasPanel* UIRootCanvas = NewObject<UCanvasPanel>(UIManager, TEXT("WowUIRootCanvas"));
                    UIRootCanvas->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
                    UIRootCanvas->AddToRoot(); // Prevent GC

                    TSharedRef<SWidget> CanvasWidget = UIRootCanvas->TakeWidget();

                    // Use a simple SOverlay → SConstraintCanvas → Canvas chain.
                    // SOverlay children always stretch to fill their parent.
                    TSharedRef<SOverlay> Wrapper = SNew(SOverlay)
                        + SOverlay::Slot()
                        .HAlign(HAlign_Fill)
                        .VAlign(VAlign_Fill)
                        [
                            CanvasWidget
                        ];

                    GEngine->GameViewport->AddViewportWidgetContent(Wrapper, 50);
                    UIManager->SetRootCanvas(UIRootCanvas);
                    if (APlayerController* PC = UGameplayStatics::GetPlayerController(this, 0))
                    {
                        ApplyWowLoginUiInputMode(PC, CanvasWidget);
                    }
                    UE_LOG(LogWowLogin, Log, TEXT("Created WoW UI root canvas at z-order 50"));
                }

                UIManager->LoadUI(WorldManager->GetMpqManager(), WorldManager->GetAssetCache());
                UE_LOG(LogWowLogin, Log, TEXT("Loaded WoW UI system"));
            }
        }
    }

    // Slate chat/combat log disabled — using Lua FrameXML UI instead.
    // The WoW FrameXML handles chat windows, combat log, etc.
}

bool AWowLoginController::BeginMapTransfer(uint32 MapId,const FVector& Position,float Orientation, bool bAwaitTransportSpawn)
{
    auto* Gameplay=Cast<AWowGameplayController>(UGameplayStatics::GetPlayerController(this,0));
    if(!Gameplay || Gameplay->ConnectionManager!=ConnectionManager || !WorldManager || !WorldManager->SelectMap(MapId)) return false;
    Gameplay->StopAutoAttack(); Gameplay->PrepareCharacterSelect();
    if(auto* UI=GetGameInstance()->GetSubsystem<UWowUIManager>()) UI->GetEventSystem()->FireEvent(TEXT("PLAYER_LEAVING_WORLD"));
    bWorldEntryComplete=false; bHasPendingSpawn=false; bPendingGroundSnap=false;
    Gameplay->bDeferSpawnTeleport=true;
    Gameplay->bHasDeferredSpawn = !bAwaitTransportSpawn;
    if (!bAwaitTransportSpawn)
    {
        Gameplay->DeferredSpawnPos = FWowCoordinate::WowToUE(Position);
        Gameplay->DeferredSpawnOrientation = Orientation;
    }
    if(APawn* Pawn=Gameplay->GetPawn()) {Pawn->SetActorHiddenInGame(true); SuspendPawnUntilGroundReady(Pawn);}
    WorldManager->EnableTerrainStreaming();
    ShowLoadingScreen(MapId);
    return true;
}

void AWowLoginController::HandleLoginSubmit(const FString& Server, int32 Port, const FString& User, const FString& Pass)
{
    UE_LOG(LogWowLogin, Log, TEXT("Login: %s@%s:%d"), *User, *Server, Port);
    SetStatusText(TEXT("Connecting..."));
    ConnectionManager->Login(User, Pass, Server, Port);
}

void AWowLoginController::HandleRealmSelected(int32 Index)
{
    SetStatusText(TEXT("Connecting to realm..."));
    ConnectionManager->SelectRealm(Index);
}

void AWowLoginController::HandleCharacterSelected(int64 Guid)
{
    if(!ConnectionManager || ConnectionManager->GetState()!=EWowSessionState::WorldHaveCharList ||
        !ConnectionManager->GetCachedCharacters().ContainsByPredicate([Guid](const auto& C){return C.Guid==Guid;})) return;
    SetStatusText(TEXT("Entering world..."));

    // Show loading screen (we don't know the map yet, so use 0)
    ShowLoadingScreen(0);

    // Bind to OnLoginVerifyWorld to get the actual map ID for the loading screen.
    ClearLoadingScreenWorldObserver();
    LoginVerifyWorldHandle = ConnectionManager->PacketHandler.OnLoginVerifyWorld.AddUObject(this, &AWowLoginController::OnLoginVerifyWorld);
    ConnectionManager->EnterWorld(Guid);
}

void AWowLoginController::HandleCreateCharacterRequest()
{
    ShowCharacterCreateScreen();
}

void AWowLoginController::HandleCharacterCreated(const FString& Name, uint8 Race, uint8 Class, uint8 Gender,
    uint8 Skin, uint8 Face, uint8 HairStyle, uint8 HairColor, uint8 FacialHair)
{
    if (!CharCreateWidget || !ConnectionManager || bCreationPending) return;
    bCreationPending=true; CreationRequestedAt=FPlatformTime::Seconds();
    ConnectionManager->CreateCharacter(Name, Race, Class, Gender, Skin, Face, HairStyle, HairColor, FacialHair);
}

void AWowLoginController::HandleBackToCharSelect()
{
    ShowCharacterSelectScreen(ConnectionManager->GetCachedCharacters());
}

void AWowLoginController::HandleCharacterHighlighted(int64 Guid)
{
    HighlightedCharacterGuid=Guid;
}
void AWowLoginController::HandleDeleteCharacterRequest(int64 Guid)
{
    if(!CharSelectWidget || bCharacterDeletePending) return;
    if(!ConnectionManager || ConnectionManager->GetState()!=EWowSessionState::WorldHaveCharList ||
        !ConnectionManager->GetCachedCharacters().ContainsByPredicate([Guid](const auto& C){return C.Guid==Guid;}))
    {CharSelectWidget->CompleteDeletion(false,TEXT("The character list changed. Reconnect and try again."));return;}
    bCharacterDeletePending=true;CharacterDeleteRequestedAt=FPlatformTime::Seconds();ConnectionManager->DeleteCharacter(Guid);
}

void AWowLoginController::UpdateLoginScene()
{
    if (!LoginWidget) return;
    auto* Mpq = WorldManager ? WorldManager->GetMpqManager() : nullptr;
    if (Mpq && Mpq->IsInitialized())
    {
        const auto Theme = FWowLoginTheme::For(LoginWidget->GetCurrentExpansion());
        EnsureMenuAudio(Theme.MusicOverride);
        LoginScene = GetWorld()->SpawnActor<AWowLoginScene>();
        if (LoginScene && !LoginScene->Setup(WorldManager, MenuAudio, Theme.ModelOverride))
        {
            LoginScene->Destroy();
            LoginScene = nullptr;
        }
    }
    LoginWidget->SetScene(LoginScene, Mpq, MenuAudio);
}

void AWowLoginController::EnsureMenuAudio(const FString& MusicOverride)
{
    if(!MenuAudio) MenuAudio=Cast<AWowAudioManager>(UGameplayStatics::GetActorOfClass(GetWorld(),AWowAudioManager::StaticClass()));
    if(!MenuAudio) MenuAudio=GetWorld()->SpawnActor<AWowAudioManager>();
    if(MenuAudio && WorldManager){MenuAudio->SetMpqManager(WorldManager->GetMpqManager());MenuAudio->SetGlueMode(true, MusicOverride);}
}

void AWowLoginController::Tick(float DeltaTime)
{
    Super::Tick(DeltaTime);
    if(bCharacterDeletePending && FPlatformTime::Seconds()-CharacterDeleteRequestedAt>30)
    {
        bCharacterDeletePending=false;ConnectionManager->Disconnect();ShowLoginScreen();
        SetStatusText(TEXT("The server did not answer. Reconnect to check the character list. The deletion request was not sent again."));
    }
    if (bCreationPending && CharCreateWidget && FPlatformTime::Seconds()-CreationRequestedAt>30)
    {
        bCreationPending=false;
        ConnectionManager->Disconnect(); ShowLoginScreen();
        SetStatusText(TEXT("The server did not answer. Reconnect to check whether the character was created. The request was not sent again."));
    }

    if (bWaitingForInitialLoad)
    {
        UpdateLoadingProgress();
    }
    else if (bPendingGroundSnap)
    {
        TryFinalizeGroundSnap();
    }
    if (PetPreviewCaptureStartedAt == 0.0) UpdateWorldCapture();
    else UpdatePetPreviewCapture();
    TickCreationProbe();
}

void AWowLoginController::UpdatePetPreviewCapture()
{
    const double Now = FPlatformTime::Seconds();
    if (Now - PetPreviewCaptureStartedAt > 35.0)
    {
        StopAutoLogin(TEXT("The realm character and pet did not finish rendering in the selection preview."));
        return;
    }
    if (!CharacterPreview || !CharacterPreview->IsReady()) return;
    const AActor* Pet = CharacterPreview->GetPetActor();
    const auto* Mesh = IsValid(Pet) ? Pet->FindComponentByClass<USkeletalMeshComponent>() : nullptr;
    if (!Mesh || !Mesh->GetSkeletalMeshAsset()) return;

    const auto& Character = CharacterPreview->GetShownCharacter();
    if (Character.Guid != HighlightedCharacterGuid || Character.PetDisplayId <= 0 || Character.PetLevel <= 0) return;
    if (PetPreviewReadyAt == 0.0) PetPreviewReadyAt = Now;
    if (Now - PetPreviewReadyAt < 1.0) return;

    const FString Screenshot = PetPreviewCaptureDirectory / TEXT("01-warlock-pet-character-selection.png");
    if (!bPetPreviewCaptureRequested)
    {
        bPetPreviewCaptureRequested = true;
        FScreenshotRequest::RequestScreenshot(Screenshot, true, false);
        return;
    }
    if (IFileManager::Get().FileSize(*Screenshot) <= 0) return;

    const FString Report = FString::Printf(TEXT("{\"passed\":true,\"steps\":[{\"op\":\"capture_character_selection_pet\"}],")
        TEXT("\"preview\":{\"petDisplayId\":%d,\"petLevel\":%d,\"petFamily\":%d,\"class\":%d}}"),
        Character.PetDisplayId, Character.PetLevel, Character.PetFamily, int32(Character.Class));
    if (!FFileHelper::SaveStringToFile(Report, *(PetPreviewCaptureDirectory / TEXT("probe.json"))))
    {
        StopAutoLogin(TEXT("Could not save the character-selection pet proof."));
        return;
    }
    UE_LOG(LogWowLogin, Log, TEXT("Character selection: rendered pet display=%d level=%d family=%d"),
        Character.PetDisplayId, Character.PetLevel, Character.PetFamily);
    FPlatformMisc::RequestExitWithStatus(false, 0);
}

void AWowLoginController::StopAutoLogin(const FString& Message)
{
    bAutoLoginActive = false;
    bAutoLoginSubmitted = false;
    if (!bQuitAfterWorldScreenshot) LeaveLoadingScreenAfterError();
    SetStatusText(FString::Printf(TEXT("Autologin stopped: %s"), *Message));
    UE_LOG(LogWowLogin, Error, TEXT("Autologin stopped: %s"), *Message);
    // Verification runs fail explicitly instead of waiting forever at a login screen.
    if (bQuitAfterWorldScreenshot)
    {
        // The Windows game loop can return zero after a graceful platform exit.
        // Verification failures need an explicit nonzero process status.
        if (GLog) GLog->FlushThreadedLogs();
        FPlatformMisc::RequestExitWithStatus(true, 1);
    }
}

void AWowLoginController::LeaveLoadingScreenAfterError()
{
    if (!LoadingScreenWidget && !LoadingWidget) return;
    ResetFailedWorldEntry();
    if (ConnectionManager && ConnectionManager->GetState() != EWowSessionState::Disconnected) ConnectionManager->Disconnect();
    ShowLoginScreen();
}

void AWowLoginController::ResetFailedWorldEntry()
{
    ClearLoadingScreenWorldObserver();
    bAutoLoginActive = bAutoLoginSubmitted = false;
    bWorldEntryComplete = bHasPendingSpawn = bPendingGroundSnap = false;
    if (WorldManager) WorldManager->SuspendStreaming();
    if (auto* Gameplay = Cast<AWowGameplayController>(UGameplayStatics::GetPlayerController(this, 0)))
    {
        Gameplay->bDeferSpawnTeleport = Gameplay->bHasDeferredSpawn = false;
        Gameplay->PrepareCharacterSelect();
        if (APawn* Pawn = Gameplay->GetPawn()) { Pawn->SetActorHiddenInGame(true); SuspendPawnUntilGroundReady(Pawn); }
    }
    if (auto* UI = GetGameInstance()->GetSubsystem<UWowUIManager>()) UI->SetWorldUiVisible(false);
}

void AWowLoginController::UpdateWorldCapture()
{
    const double Now = FPlatformTime::Seconds();
    if (AutoLoginOptions.bEnabled && bAutoLoginSubmitted && WorldReadyAt < 0.0
        && Now - AutoLoginStartedAt > AutoLoginTimeoutSeconds)
    {
        StopAutoLogin(TEXT("Timed out waiting for world entry and initial terrain loading."));
        return;
    }
    if (bWorldScreenshotRequested)
    {
        if (WorldScreenshotProcessedHandle.IsValid() && Now - WorldScreenshotRequestedAt > 15.0)
        {
            FScreenshotRequest::OnScreenshotRequestProcessed().Remove(WorldScreenshotProcessedHandle);
            WorldScreenshotProcessedHandle.Reset();
            StopAutoLogin(TEXT("Timed out waiting for the rendered world screenshot."));
        }
        return;
    }
    // Capture unfinished terrain/collision too: diagnosing it is a reason to
    // request a world screenshot. Only the login/loading screens must be gone.
    if (!bWorldEntryComplete || bWaitingForInitialLoad) return;
    if (WorldReadyAt < 0.0)
    {
        WorldReadyAt = Now;
        uint32 NpcDisplay = 0;
        if (!WorldScreenshotPath.IsEmpty() && FParse::Value(FCommandLine::Get(), TEXT("capturenpc="), NpcDisplay))
        {
            auto* Gameplay = Cast<AWowGameplayController>(UGameplayStatics::GetPlayerController(this, 0));
            if (!Gameplay || !Gameplay->ConfigureNpcCapture(NpcDisplay))
            {
                StopAutoLogin(TEXT("Requested NPC display is not present in the loaded world."));
                return;
            }
        }
        UE_LOG(LogWowLogin, Log, TEXT("World ready for capture: terrain loaded, loading screen removed (ground snap pending: %s)"),
            bPendingGroundSnap ? TEXT("yes") : TEXT("no"));
        if (!WorldScreenshotPath.IsEmpty())
        {
            int32 Samples = 0;
            TSet<FString> SampledComponents;
            for (TObjectIterator<UStaticMeshComponent> It; It && Samples < 12; ++It)
            {
                if (It->GetWorld() != GetWorld() || !It->GetStaticMesh()) continue;
                const FString Kind = It->GetName().StartsWith(TEXT("Water_")) ? TEXT("Water") : It->GetName();
                if (SampledComponents.Contains(Kind)) continue;
                SampledComponents.Add(Kind);
                const auto* Render = It->GetStaticMesh()->GetRenderData();
                if (!Render || Render->LODResources.IsEmpty() || Render->LODResources[0].Sections.IsEmpty()) continue;
                const int32 Slot = Render->LODResources[0].Sections[0].MaterialIndex;
                UMaterialInterface* Material = It->GetMaterial(Slot);
                UTexture* Texture = nullptr;
                if (Material) Material->GetTextureParameterValue(FMaterialParameterInfo(TEXT("Layer0Texture")), Texture);
                UE_LOG(LogWowLogin, Log, TEXT("WorldMaterial: owner=%s component=%s slot=%d material=%s texture=%s complete=%d"),
                    *GetNameSafe(It->GetOwner()), *It->GetName(), Slot, *GetNameSafe(Material), *GetNameSafe(Texture),
                    Material && Material->GetMaterial()->IsComplete() ? 1 : 0);
                ++Samples;
            }
        }
    }
    if (WorldScreenshotPath.IsEmpty() || Now - WorldReadyAt < WorldScreenshotDelaySeconds) return;
    if (FParse::Param(FCommandLine::Get(), TEXT("capturenpcmoving")))
    {
        const auto* Gameplay = Cast<AWowGameplayController>(UGameplayStatics::GetPlayerController(this, 0));
        if (!Gameplay || !Gameplay->IsNpcCaptureMoving())
        {
            if (Now - WorldReadyAt > 60.0) StopAutoLogin(TEXT("Requested NPC did not start moving within 60 seconds."));
            return;
        }
    }
    if (!GEngine || !GEngine->GameViewport || !GEngine->GameViewport->Viewport
        || !IFileManager::Get().MakeDirectory(*FPaths::GetPath(WorldScreenshotPath), true))
    {
        StopAutoLogin(TEXT("World screenshot requires a rendered viewport and a writable output directory."));
        bWorldScreenshotRequested = true;
        return;
    }
    bWorldScreenshotRequested = true;
    WorldScreenshotRequestedAt = Now;
    if (auto* Gameplay = Cast<AWowGameplayController>(UGameplayStatics::GetPlayerController(this, 0)))
    {
        Gameplay->LogHudCapture();
        Gameplay->LogNpcCapture();
    }
    if (auto* Player = Cast<AWowPlayerCharacter>(UGameplayStatics::GetPlayerPawn(this, 0)))
    {
        const USkeletalMesh* Model = Player->GetMesh()->GetSkeletalMeshAsset();
        const auto* ModelData = Model ? Model->GetResourceForRendering() : nullptr;
        const uint32 VertexCount = ModelData && !ModelData->LODRenderData.IsEmpty()
            ? ModelData->LODRenderData[0].GetNumVertices() : 0;
        FVector ViewLocation; FRotator ViewRotation;
        if (auto* PC = Cast<APlayerController>(Player->GetController())) PC->GetPlayerViewPoint(ViewLocation, ViewRotation);
        UE_LOG(LogWowLogin, Log, TEXT("PlayerCapture: pawn=%s camera=%s modelVertices=%u hidden=%d groundPending=%d movement=%d"),
            *Player->GetActorLocation().ToString(), *ViewLocation.ToString(), VertexCount,
            Player->IsHidden() ? 1 : 0, bPendingGroundSnap ? 1 : 0,
            static_cast<int32>(Player->GetCharacterMovement()->MovementMode));
        if (const auto* Animation = Cast<UWowM2AnimInstance>(Player->GetMesh()->GetAnimInstance()))
        {
            int32 AnimatedBones = 0;
            double PoseChecksum = 0;
            const auto& Pose = Player->GetMesh()->GetBoneSpaceTransforms();
            const auto& Ref = Model->GetRefSkeleton().GetRefBonePose();
            for (int32 Bone = 0; Bone < FMath::Min(Pose.Num(), Ref.Num()); ++Bone)
            {
                if (!Pose[Bone].Equals(Ref[Bone], 0.001)) ++AnimatedBones;
                const auto& Rotation = Pose[Bone].GetRotation();
                PoseChecksum += (Bone + 1) * (Rotation.X + 3 * Rotation.Y + 7 * Rotation.Z);
            }
            UE_LOG(LogWowLogin, Log, TEXT("AnimationCapture: id=%d time=%.3f duration=%.3f animatedBones=%d poseChecksum=%.6f"),
                Animation->GetM2AnimationId(), Animation->GetM2Time(), Animation->GetM2Duration(), AnimatedBones, PoseChecksum);
        }
    }
    WorldScreenshotProcessedHandle = FScreenshotRequest::OnScreenshotRequestProcessed().AddUObject(
        this, &AWowLoginController::OnWorldScreenshotProcessed);
    UE_LOG(LogWowLogin, Log, TEXT("Requesting world screenshot: %s"), *WorldScreenshotPath);
    uint32 NpcDisplayForCapture = 0;
    const bool bShowUI = !FParse::Value(FCommandLine::Get(), TEXT("capturenpc="), NpcDisplayForCapture);
    FScreenshotRequest::RequestScreenshot(WorldScreenshotPath, bShowUI, false);
}

void AWowLoginController::OnWorldScreenshotProcessed()
{
    FScreenshotRequest::OnScreenshotRequestProcessed().Remove(WorldScreenshotProcessedHandle);
    WorldScreenshotProcessedHandle.Reset();
    const bool bSaved = IFileManager::Get().FileSize(*WorldScreenshotPath) > 0;
    UE_LOG(LogWowLogin, Log, TEXT("World screenshot %s: %s"), bSaved ? TEXT("saved") : TEXT("failed"), *WorldScreenshotPath);
    if (!bSaved)
    {
        StopAutoLogin(TEXT("The renderer did not save the requested world screenshot."));
        return;
    }
    if (bQuitAfterWorldScreenshot) FPlatformMisc::RequestExitWithStatus(false, 0);
}

// ShowLoadingScreen() removed — use ShowLoadingScreen(uint32 MapId) instead

void AWowLoginController::UpdateLoadingProgress()
{
    if (!WorldManager) return;

    AWowGameplayController* GPC = Cast<AWowGameplayController>(
        UGameplayStatics::GetPlayerController(this, 0));

    // Wait for spawn position from server
    if (GPC && GPC->bHasDeferredSpawn && !bHasPendingSpawn)
    {
        bHasPendingSpawn = true;
        PendingSpawnPosition = GPC->DeferredSpawnPos;
        PendingSpawnOrientation = GPC->DeferredSpawnOrientation;

        // Now we know where to spawn — start loading tiles there
        WorldManager->LoadStreamingAt(PendingSpawnPosition);
        WorldManager->LoadTilesAroundPosition(PendingSpawnPosition, 2);

        LoadingScreenWidget->SetProgress(0.1f, TEXT("Loading terrain..."));
        UE_LOG(LogWowLogin, Log, TEXT("Loading terrain around spawn position"));
    }

    // Update progress
    if (bHasPendingSpawn)
    {
        int32 Queued = WorldManager->GetInitialTilesQueued();
        int32 Loaded = WorldManager->GetInitialTilesLoaded();
        float Progress = (Queued > 0) ? FMath::Clamp((float)Loaded / (float)Queued, 0.0f, 1.0f) : 0.0f;

        FString StatusText = FString::Printf(TEXT("Loading terrain... (%d/%d tiles)"), Loaded, Queued);
        if(Loaded>=Queued && WorldManager->GetPendingWmoGroupCount()>0) StatusText=TEXT("Loading buildings...");
        if (LoadingScreenWidget.IsValid())
        {
            LoadingScreenWidget->SetProgress(0.1f + Progress * 0.9f, StatusText);
        }

        if (WorldManager->IsInitialLoadComplete())
        {
            UE_LOG(LogWowLogin, Log, TEXT("Initial terrain loaded — entering world"));
            FinalizeWorldEntry();
        }
    }
}

void AWowLoginController::FinalizeWorldEntry()
{
    if (FrontendCursor) FrontendCursor->Hide();
    bWaitingForInitialLoad = false;
    bHasPendingSpawn = false;
    bPendingGroundSnap = false;

    // Remove loading screen
    if (LoadingWidget.IsValid() && GEngine && GEngine->GameViewport)
    {
        GEngine->GameViewport->RemoveViewportWidgetContent(LoadingWidget.ToSharedRef());
        if (CurrentWidget == LoadingWidget) CurrentWidget.Reset();
        LoadingWidget.Reset();
        LoadingScreenWidget.Reset();
    }

    // Teleport pawn to spawn position and reveal
    AWowGameplayController* GPC = Cast<AWowGameplayController>(
        UGameplayStatics::GetPlayerController(this, 0));
    if (GPC)
    {
        GPC->ApplyDeferredSpawn();
        GPC->bDeferSpawnTeleport = false;

        if (APawn* Pawn = GPC->GetPawn())
        {
            if(WorldManager) WorldManager->FollowStreamingActor(Pawn);
            Pawn->SetActorHiddenInGame(false);
            if (!TrySnapPawnToGround(Pawn, true))
            {
                const FVector PawnPos = Pawn->GetActorLocation();
                SuspendPawnUntilGroundReady(Pawn);
                bPendingGroundSnap = true;
                // A transport floor can be announced one update before its collision is registered.
                PendingGroundWarnAt = FPlatformTime::Seconds() + 1.0;
                UE_LOG(LogWowLogin, Log, TEXT("Ground trace pending at (%.0f, %.0f) — holding server spawn Z=%.0f until collision is ready"),
                    PawnPos.X, PawnPos.Y, PawnPos.Z);
            }
            UE_LOG(LogWowLogin, Log, TEXT("Player revealed at (%.0f, %.0f, %.0f)"),
                Pawn->GetActorLocation().X, Pawn->GetActorLocation().Y, Pawn->GetActorLocation().Z);
        }

        // WoW-style: cursor visible, game + UI both get input
        GPC->bShowMouseCursor = true;
        GPC->bEnableClickEvents = true;
        GPC->bEnableMouseOverEvents = true;
        ApplyWowLoginUiInputMode(GPC, GEngine && GEngine->GameViewport
            ? StaticCastSharedPtr<SWidget>(GEngine->GameViewport->GetGameViewportWidget())
            : nullptr);
        if (FSlateApplication::IsInitialized())
        {
            FSlateApplication::Get().SetAllUserFocusToGameViewport(EFocusCause::SetDirectly);
        }
    }

    UE_LOG(LogWowLogin, Log, TEXT("World entry complete — player is in the world"));
    bWorldEntryComplete = true;
}

bool AWowLoginController::TrySnapPawnToGround(APawn* Pawn, bool bLogFailure)
{
    if (!Pawn)
    {
        return false;
    }

    const FVector PawnPos = Pawn->GetActorLocation();
    auto* Character = Cast<ACharacter>(Pawn);
    const float HalfHeight = Character ? Character->GetCapsuleComponent()->GetScaledCapsuleHalfHeight() : 88.0f;
    const float Radius = Character ? Character->GetCapsuleComponent()->GetScaledCapsuleRadius() : 35.0f;
    const auto* Gameplay = Cast<AWowGameplayController>(Pawn->GetController());
    FVector Feet = PawnPos - FVector(0, 0, HalfHeight);
    float Orientation = 0.0f;
    const uint64 Transport = Gameplay ? Gameplay->ResolveLocalTransportSpawn(Feet, Orientation) : 0;
    if (Gameplay && Gameplay->IsTransportFloorPending(Feet, 200.f)) return false;

    FHitResult Hit;
    UWorld* World = GetWorld();
    const bool bFoundFloor = FWowWorldCollision::FindFloor(World, Feet, Pawn, Hit, 200, 10000, Radius, HalfHeight);
    if (!Transport && WorldManager)
    {
        const auto* Movement = Cast<UWowPlayerMovementComponent>(Pawn->GetMovementComponent());
        if (Movement && (!bFoundFloor || FMath::Abs(Hit.ImpactPoint.Z - Feet.Z) > Movement->MaxStepHeight)
            && Movement->CanArriveInLiquid(*WorldManager, Feet))
        {
            // Resume at the server height. The movement tick applies the normal
            // immersion threshold and water-walking support at the waterline.
            RestorePawnGameplayMovement(Pawn, false);
            return true;
        }
    }

    if (!bFoundFloor || (Transport && Gameplay->GetTransportSurfaceGuid(Hit.GetActor()) != Transport))
    {
        if (bLogFailure)
        {
            UE_LOG(LogWowLogin, Warning, TEXT("No ground found at (%.0f, %.0f)"), PawnPos.X, PawnPos.Y);
        }
        return false;
    }

    const FVector GroundPos = FWowWorldCollision::CapsuleCenterOnFloor(Hit, Radius, HalfHeight);
    Pawn->SetActorLocation(GroundPos, false, nullptr, ETeleportType::TeleportPhysics);
    if (Transport)
    {
        const double Yaw = -FMath::RadiansToDegrees(Orientation);
        const double Turn = FMath::FindDeltaAngleDegrees(Pawn->GetActorRotation().Yaw, Yaw);
        Pawn->SetActorRotation(FRotator(0., Yaw, 0.), ETeleportType::TeleportPhysics);
        auto* Controller = Pawn->GetController();
        FRotator View = Controller->GetControlRotation();
        View.Yaw += Turn;
        Controller->SetControlRotation(View);
    }
    RestorePawnGameplayMovement(Pawn);
    // A worldport already placed the player on this transport. Initialize the
    // movement base before the first physics tick and its first movement packet.
    if (Transport && Character) Character->GetCharacterMovement()->SetBase(Hit.GetComponent(), Hit.BoneName);
    UE_LOG(LogWowLogin, Log, TEXT("Snapped to ground: server Z=%.0f → ground Z=%.0f (hit actor: %s)"),
        PawnPos.Z, GroundPos.Z, Hit.GetActor() ? *Hit.GetActor()->GetName() : TEXT("<none>"));
    return true;
}

void AWowLoginController::SuspendPawnUntilGroundReady(APawn* Pawn)
{
    if (!Pawn)
    {
        return;
    }

    Pawn->SetActorEnableCollision(false);
    if (ACharacter* Char = Cast<ACharacter>(Pawn))
    {
        if (UCharacterMovementComponent* Movement = Char->GetCharacterMovement())
        {
            Movement->GravityScale = 0.0f;
            Movement->Velocity = FVector::ZeroVector;
            Movement->SetMovementMode(MOVE_Flying);
        }
    }
}

void AWowLoginController::RestorePawnGameplayMovement(APawn* Pawn, bool bGrounded)
{
    if (!Pawn)
    {
        return;
    }

    Pawn->SetActorEnableCollision(true);
    if (ACharacter* Char = Cast<ACharacter>(Pawn))
    {
        if (UCharacterMovementComponent* Movement = Char->GetCharacterMovement())
        {
            Movement->GravityScale = 1.0f;
            Movement->Velocity = FVector::ZeroVector;
            Movement->SetMovementMode(bGrounded ? MOVE_Walking : MOVE_Falling);
        }
    }
}

void AWowLoginController::TryFinalizeGroundSnap()
{
    if (!bPendingGroundSnap)
    {
        return;
    }

    const bool bCanTrace = !WorldManager || WorldManager->GetLoadedTileCount() > 0 || WorldManager->IsInitialLoadComplete();
    AWowGameplayController* GPC = Cast<AWowGameplayController>(UGameplayStatics::GetPlayerController(this, 0));
    APawn* Pawn = GPC ? GPC->GetPawn() : nullptr;
    if (!bCanTrace || !Pawn || !TrySnapPawnToGround(Pawn, false))
    {
        if (PendingGroundWarnAt > 0.0 && FPlatformTime::Seconds() >= PendingGroundWarnAt)
        {
            UE_LOG(LogWowLogin, Warning, TEXT("Spawn still waiting for collision after 1s at %s (trace ready=%d)"),
                Pawn ? *Pawn->GetActorLocation().ToString() : TEXT("<missing pawn>"), bCanTrace ? 1 : 0);
            PendingGroundWarnAt = 0.0;
        }
        return;
    }

    bPendingGroundSnap = false;
    UE_LOG(LogWowLogin, Log, TEXT("Completed deferred ground snap after terrain collision became available"));
}

void AWowLoginController::HandleExpansionChanged(uint8 ExpansionIndex)
{
    if (LoginScene)
    {
        LoginScene->Destroy();
        LoginScene = nullptr;
    }
    if (ExpansionIndex != uint8(EWowExpansion::WrathOfTheLichKing))
    {
        if (ConnectionManager->GetState() != EWowSessionState::Disconnected)
        {
            ConnectionManager->Disconnect();
            SetStatusText(FString());
        }
    }
    UpdateLoginScene();
}

void AWowLoginController::ClearCurrentScreen()
{
    if (FrontendCursor) FrontendCursor->Hide();
    bWaitingForInitialLoad = false;
    if(LoginScene){LoginScene->Destroy();LoginScene=nullptr;}
    if(CharCreateWidget && FSlateApplication::IsInitialized()) FSlateApplication::Get().ReleaseAllPointerCapture();
    if (LoadingScreenWidget.IsValid())
    {
        LoadingScreenWidget->SetBackgroundImage(nullptr);
    }
    if (LoadingWidget.IsValid() && LoadingWidget != CurrentWidget && GEngine && GEngine->GameViewport)
        GEngine->GameViewport->RemoveViewportWidgetContent(LoadingWidget.ToSharedRef());
    LoadingWidget.Reset();

    if (CurrentWidget.IsValid())
    {
        if (GEngine && GEngine->GameViewport)
        {
            GEngine->GameViewport->RemoveViewportWidgetContent(CurrentWidget.ToSharedRef());
        }
        CurrentWidget.Reset();
    }
    LoginWidget.Reset();
    RealmSelectWidget.Reset();
    CharSelectWidget.Reset();
    CharCreateWidget.Reset();
    LoadingScreenWidget.Reset();

    // Clean up character preview when leaving character select
    if (CharacterPreview)
    {
        CharacterPreview->ClearCharacter();
        CharacterPreview->Destroy();
        CharacterPreview = nullptr;
    }
}

void AWowLoginController::ShowFrontendCursor()
{
    if (!FrontendCursor && WorldManager && WorldManager->GetMpqManager())
        FrontendCursor = MakeShared<FWowFrontendCursor>(WorldManager->GetMpqManager());
    if (FrontendCursor && GEngine) FrontendCursor->Show(GEngine->GameViewport);
}

void AWowLoginController::ShowLoginScreen()
{
    ClearCurrentScreen();
    ShowFrontendCursor();

    LoginWidget = SNew(SWowLoginWidget);
    LoginWidget->OnLoginSubmit.BindUObject(this, &AWowLoginController::HandleLoginSubmit);
    LoginWidget->OnExpansionChanged.BindUObject(this, &AWowLoginController::HandleExpansionChanged);
    CurrentWidget = LoginWidget;

    if (GEngine && GEngine->GameViewport)
    {
        GEngine->GameViewport->AddViewportWidgetContent(CurrentWidget.ToSharedRef(), 100);
    }

    // Prefill from saved credentials
    UWowCredentialStore* CredStore = NewObject<UWowCredentialStore>(GetTransientPackage());
    if (CredStore->LoadCredentials())
    {
        const TArray<FWowCredential> Credentials = CredStore->GetAllCredentials();
        const int32 Index = AutoLoginOptions.FindCredential(Credentials);
        const FWowCredential Cred = Credentials.IsValidIndex(Index) ? Credentials[Index] : FWowCredential();
        if (!Cred.Username.IsEmpty())
        {
            FString ServerStr = FString::Printf(TEXT("%s:%d"), *Cred.ServerAddress, Cred.AuthPort);
            LoginWidget->SetCredentials(ServerStr, Cred.Username, Cred.Password);
            UE_LOG(LogWowLogin, Log, TEXT("Prefilled credentials for %s@%s"), *Cred.Username, *ServerStr);
        }
    }

    // Manual login remembers only the account name. Explicit autologin keeps
    // using the selected saved credential, including its existing password.
    FWowLoginPreferences Preferences;
    if (!bAutoLoginActive && Preferences.Load())
    {
        LoginWidget->SetCredentials(Preferences.Server,
            Preferences.bRememberAccount ? Preferences.AccountName : FString(), FString());
    }

    UpdateLoginScene();

    // Auto-submit if -autologin flag is set
    if (bAutoLoginActive && !bAutoLoginSubmitted)
    {
        const TArray<FWowCredential> Credentials = CredStore->GetAllCredentials();
        const int32 Index = AutoLoginOptions.FindCredential(Credentials);
        if (!Credentials.IsValidIndex(Index) || Credentials[Index].Username.IsEmpty() || Credentials[Index].Password.IsEmpty())
        {
            StopAutoLogin(TEXT("Saved account not found or has no username/password. Save credentials before enabling autologin."));
            return;
        }
        bAutoLoginSubmitted = true;
        UE_LOG(LogWowLogin, Log, TEXT("Autologin: auto-submitting login form"));
        LoginWidget->AutoSubmit();
    }
}

void AWowLoginController::ShowRealmSelectScreen(const TArray<FWowRealmInfo>& Realms)
{
    ClearCurrentScreen();
    ShowFrontendCursor();
    EnsureMenuAudio();

    RealmSelectWidget = SNew(SWowRealmSelectWidget);
    RealmSelectWidget->OnRealmSelected.BindUObject(this, &AWowLoginController::HandleRealmSelected);
    RealmSelectWidget->PopulateRealms(Realms);
    CurrentWidget = RealmSelectWidget;

    if (GEngine && GEngine->GameViewport)
    {
        GEngine->GameViewport->AddViewportWidgetContent(CurrentWidget.ToSharedRef(), 100);
    }
}

void AWowLoginController::ShowCharacterSelectScreen(const TArray<FWowCharacterInfo>& Characters)
{
    ClearCurrentScreen();
    ShowFrontendCursor();
    EnsureMenuAudio();

    CharSelectWidget = SNew(SWowCharacterSelectWidget);
    CharSelectWidget->OnCharacterSelected.BindUObject(this, &AWowLoginController::HandleCharacterSelected);
    CharSelectWidget->OnCreateCharacterRequest.BindUObject(this, &AWowLoginController::HandleCreateCharacterRequest);
    CharSelectWidget->OnCharacterHighlighted.BindUObject(this, &AWowLoginController::HandleCharacterHighlighted);
    CharSelectWidget->OnDeleteCharacterRequest.BindUObject(this,&AWowLoginController::HandleDeleteCharacterRequest);
    CharSelectWidget->OnBackRequest.BindLambda([this]{ConnectionManager->Disconnect();ShowLoginScreen();});
    CharSelectWidget->OnChangeRealmRequest.BindLambda([this]{ShowRealmSelectScreen(ConnectionManager->GetCachedRealms());});
    CharSelectWidget->PopulateCharacters(Characters,HighlightedCharacterGuid);
    CurrentWidget = CharSelectWidget;

    if (GEngine && GEngine->GameViewport)
    {
        GEngine->GameViewport->AddViewportWidgetContent(CurrentWidget.ToSharedRef(), 100);
        ApplyWowLoginUiInputMode(UGameplayStatics::GetPlayerController(this,0),CurrentWidget);
    }

    // Create character preview actor if we have a world manager
    if (WorldManager && !CharacterPreview)
    {
        UWorld* World = GetWorld();
        if (World)
        {
            FActorSpawnParameters PreviewParams;
            // A destroyed screen's actor can still exist until GC. Let the
            // engine choose a unique name when returning from creation.
            CharacterPreview = World->SpawnActor<AWowCharacterPreview>(
                AWowCharacterPreview::StaticClass(),
                FVector::ZeroVector, FRotator::ZeroRotator, PreviewParams);
            if (CharacterPreview)
            {
                CharacterPreview->Setup(WorldManager,1024,768);
                CharSelectWidget->SetPreview(CharacterPreview,ConnectionManager->GetRealmName());
            }
        }
    }

    HighlightedCharacterGuid=CharSelectWidget->GetSelectedGuid();
}

void AWowLoginController::ShowCharacterCreateScreen()
{
    ClearCurrentScreen();
    ShowFrontendCursor();
    EnsureMenuAudio();

    bCreationPending=false;
    CharCreateWidget = SNew(SWowCharacterCreateWidget);
    if (WorldManager)
    {
        CharacterPreview=GetWorld()->SpawnActor<AWowCharacterPreview>();
        if(CharacterPreview) {CharacterPreview->Setup(WorldManager,1024,768); CharacterPreview->EnableCreationScene(); CharCreateWidget->SetPreview(CharacterPreview);}
    }
    CharCreateWidget->OnCharacterCreated.BindUObject(this, &AWowLoginController::HandleCharacterCreated);
    CharCreateWidget->OnBackToCharSelect.BindUObject(this, &AWowLoginController::HandleBackToCharSelect);
    CurrentWidget = CharCreateWidget;

    if (GEngine && GEngine->GameViewport)
    {
        GEngine->GameViewport->AddViewportWidgetContent(CurrentWidget.ToSharedRef(), 100);
        ApplyWowLoginUiInputMode(UGameplayStatics::GetPlayerController(this,0),CurrentWidget);
    }
}

void AWowLoginController::SetStatusText(const FString& Text)
{
    if (LoginWidget.IsValid()) LoginWidget->SetStatusText(Text);
    if (RealmSelectWidget.IsValid()) RealmSelectWidget->SetStatusText(Text);
    if (CharSelectWidget.IsValid()) CharSelectWidget->SetStatusText(Text);
    if (CharCreateWidget.IsValid()) CharCreateWidget->SetStatusText(Text);
    if (LoadingScreenWidget.IsValid()) LoadingScreenWidget->SetProgressText(Text);
}

void AWowLoginController::ShowLoadingScreen(uint32 MapId)
{
    ClearCurrentScreen();
    ShowFrontendCursor();

    LoadingScreenWidget = SNew(SWowLoadingScreen).Mpq(WorldManager ? WorldManager->GetMpqManager() : nullptr);
    CurrentWidget = LoadingScreenWidget;

    // Try to load the appropriate loading screen for this map
    if (WorldManager && WorldManager->GetMpqManager())
    {
        const FDbcStore& DbcStore = FDbcStore::Get();
        UE_LOG(LogWowLogin, Log, TEXT("ShowLoadingScreen: MapId=%u, DbcStore loaded=%s"), MapId, DbcStore.IsLoaded() ? TEXT("true") : TEXT("false"));
        if (DbcStore.IsLoaded())
        {
            // Try to find the loading screen using DBC relationship
            UTexture2D* LoadingTexture = nullptr;
            if (const auto* MapEntry = DbcStore.Maps().GetById(MapId))
            {
                UE_LOG(LogWowLogin, Log, TEXT("Found map entry for MapId=%u, LoadingScreenID=%u"), MapId, MapEntry->LoadingScreenID);
                // Look up the loading screen by ID
                if (const auto* LoadingScreenEntry = DbcStore.LoadingScreens().GetById(MapEntry->LoadingScreenID))
                {
                    FString LoadingScreenPath = LoadingScreenEntry->FileName;
                    UE_LOG(LogWowLogin, Log, TEXT("Found loading screen entry, FileName='%s'"), *LoadingScreenPath);
                    if (!LoadingScreenPath.IsEmpty())
                    {
                        // Ensure proper path format
                        if (!LoadingScreenPath.StartsWith(TEXT("Interface\\")))
                        {
                            LoadingScreenPath = TEXT("Interface\\Glues\\LoadingScreens\\") + LoadingScreenPath;
                        }
                        if (!LoadingScreenPath.EndsWith(TEXT(".blp")))
                        {
                            LoadingScreenPath += TEXT(".blp");
                        }

                        TArray<uint8> BlpData;
                        UE_LOG(LogWowLogin, Log, TEXT("Trying to read loading screen: %s"), *LoadingScreenPath);
                        if (WorldManager->GetMpqManager()->ReadFile(LoadingScreenPath, BlpData))
                        {
                            UE_LOG(LogWowLogin, Log, TEXT("Successfully read BLP file, size=%d bytes"), BlpData.Num());
                            FBlpTexture BlpTex = FBlpParser::Parse(BlpData);
                            if (!BlpTex.MipLevels.IsEmpty())
                            {
                                LoadingTexture = FWowTextureFactory::CreateTexture(BlpTex, LoadingScreenPath);
                                if (LoadingTexture)
                                {
                                    UE_LOG(LogWowLogin, Log, TEXT("Loaded loading screen from DBC: %s"), *LoadingScreenPath);
                                }
                            }
                        }
                    }
                }

                // Fallback: try common loading screen patterns by map name
                if (!LoadingTexture)
                {
                    FString MapName = MapEntry->InternalName;
                    TArray<FString> LoadingScreenPaths = {
                        FString::Printf(TEXT("Interface\\Glues\\LoadingScreens\\%s.blp"), *MapName),
                        FString::Printf(TEXT("Interface\\Glues\\LoadingScreens\\LoadingScreen_%s.blp"), *MapName),
                        FString::Printf(TEXT("Interface\\Glues\\LoadingScreens\\LoadScreen_%s.blp"), *MapName)
                    };

                    for (const FString& Path : LoadingScreenPaths)
                    {
                        TArray<uint8> BlpData;
                        if (WorldManager->GetMpqManager()->ReadFile(Path, BlpData))
                        {
                            FBlpTexture BlpTex = FBlpParser::Parse(BlpData);
                            if (!BlpTex.MipLevels.IsEmpty())
                            {
                                LoadingTexture = FWowTextureFactory::CreateTexture(BlpTex, Path);
                                if (LoadingTexture)
                                {
                                    UE_LOG(LogWowLogin, Log, TEXT("Loaded loading screen by name: %s"), *Path);
                                    break;
                                }
                            }
                        }
                    }
                }
            }

            // Fall back to common loading screens
            if (!LoadingTexture)
            {
                UE_LOG(LogWowLogin, Warning, TEXT("DBC loading screen failed, trying fallback paths"));
                TArray<FString> FallbackPaths = {
                    TEXT("Interface\\Glues\\LoadingScreens\\LoadScreenEasternKingdom.blp"),
                    TEXT("Interface\\Glues\\LoadingScreens\\LoadScreenKalimdor.blp"),
                    TEXT("Interface\\Glues\\LoadingScreens\\LoadingScreen.blp"),
                    TEXT("Interface\\Glues\\LoadingScreens\\LoadScreen_Barrens.blp"),
                    TEXT("Interface\\Glues\\LoadingScreens\\LoadScreen_Elwynn.blp")
                };

                for (const FString& Path : FallbackPaths)
                {
                    TArray<uint8> BlpData;
                    UE_LOG(LogWowLogin, Log, TEXT("Trying fallback loading screen: %s"), *Path);
                    if (WorldManager->GetMpqManager()->ReadFile(Path, BlpData))
                    {
                        UE_LOG(LogWowLogin, Log, TEXT("Successfully read fallback BLP file, size=%d bytes"), BlpData.Num());
                        FBlpTexture BlpTex = FBlpParser::Parse(BlpData);
                        if (!BlpTex.MipLevels.IsEmpty())
                        {
                            LoadingTexture = FWowTextureFactory::CreateTexture(BlpTex, Path);
                            if (LoadingTexture)
                            {
                                UE_LOG(LogWowLogin, Log, TEXT("Loaded fallback loading screen: %s"), *Path);
                                break;
                            }
                        }
                        else
                        {
                            UE_LOG(LogWowLogin, Warning, TEXT("Failed to parse BLP: %s"), *Path);
                        }
                    }
                    else
                    {
                        UE_LOG(LogWowLogin, Warning, TEXT("Failed to read file: %s"), *Path);
                    }
                }
            }

            if (LoadingTexture)
            {
                LoadingScreenWidget->SetBackgroundImage(LoadingTexture);
                UE_LOG(LogWowLogin, Log, TEXT("Set loading screen background image successfully"));
            }
            else
            {
                UE_LOG(LogWowLogin, Warning, TEXT("No loading screen image could be loaded - showing blank background"));
            }
        }
        else
        {
            UE_LOG(LogWowLogin, Warning, TEXT("DBC Store not loaded - cannot load loading screen image"));
        }
    }
    else
    {
        UE_LOG(LogWowLogin, Warning, TEXT("WorldManager or MpqManager not available - cannot load loading screen image"));
    }

    LoadingScreenWidget->SetProgress(0.0f, TEXT("Loading terrain..."));

    LoadingWidget = LoadingScreenWidget;
    if (GEngine && GEngine->GameViewport)
    {
        GEngine->GameViewport->AddViewportWidgetContent(LoadingWidget.ToSharedRef(), 200);
    }
    bWaitingForInitialLoad = true;
}

void AWowLoginController::OnLoginVerifyWorld(uint32 MapId, float X, float Y, float Z, float Orientation)
{
    // Update loading screen background image if we have one (don't recreate the widget)
    if (LoadingScreenWidget.IsValid() && WorldManager && WorldManager->GetMpqManager() && MapId > 0)
    {
        // Try to load map-specific loading screen image
        // (the widget is already showing from ShowLoadingScreen(0))
        UE_LOG(LogWowLogin, Log, TEXT("LoginVerifyWorld: map=%u, could update loading screen image"), MapId);
    }

    ClearLoadingScreenWorldObserver();
}

void AWowLoginController::ClearLoadingScreenWorldObserver()
{
    if (ConnectionManager && LoginVerifyWorldHandle.IsValid())
    {
        ConnectionManager->PacketHandler.OnLoginVerifyWorld.Remove(LoginVerifyWorldHandle);
        LoginVerifyWorldHandle.Reset();
    }
}
