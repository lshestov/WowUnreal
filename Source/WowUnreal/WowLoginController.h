#pragma once
#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "WowSessionState.h"
#include "WowAutoLoginOptions.h"
#include "WowLoginController.generated.h"

class UWowConnectionManager;
class AWowWorldManager;
class AWowAudioManager;
class UWowUIManager;

class AWowCharacterPreview;
class AWowLoginScene;
class SWowLoginWidget;
class SWowRealmSelectWidget;
class SWowCharacterSelectWidget;
class SWowCharacterCreateWidget;
class SWowLoadingScreen;

UCLASS()
class WOWUNREAL_API AWowLoginController : public AActor
{
    GENERATED_BODY()
public:
    AWowLoginController();
    virtual void BeginPlay() override;
    virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
    virtual void Tick(float DeltaTime) override;

    void StartLoginFlow();
    /** Reuse loading/collision gating for a server-confirmed far teleport. */
    bool BeginMapTransfer(uint32 MapId,const FVector& Position,float Orientation, bool bAwaitTransportSpawn);

    UPROPERTY()
    TObjectPtr<UWowConnectionManager> ConnectionManager;

    /** Set by GameMode so we can enable streaming on world entry */
    UPROPERTY()
    TObjectPtr<AWowWorldManager> WorldManager;

private:
    friend class AWowLoginTestGameMode;
    friend class FIdleWowOutdoorSwimmingTest;
    friend struct FWowCharacterCreationProbe;
    friend struct FWowGameplayProbe;
    TSharedPtr<struct FWowCharacterCreationProbe> CreationProbe;
    void TickCreationProbe();
    uint32 CreationResultSerial=0;
    uint8 LastCreationResult=0xff;
    void StopAutoLogin(const FString& Message);
    void LeaveLoadingScreenAfterError();
    void ResetFailedWorldEntry();
    void OnWorldConnectionLost();
    void ClearLoadingScreenWorldObserver();
    void UpdateWorldCapture();
    void OnWorldScreenshotProcessed();
    void UpdatePetPreviewCapture();

    UFUNCTION() void OnStateChanged(EWowSessionState NewState);
    UFUNCTION() void OnRealmList(const TArray<FWowRealmInfo>& Realms);
    UFUNCTION() void OnCharacterList(const TArray<FWowCharacterInfo>& Characters);
    UFUNCTION() void OnError(const FString& Msg);
    UFUNCTION() void OnCharCreateResult(uint8 ResultCode);
    UFUNCTION() void OnLoginVerifyWorld(uint32 MapId, float X, float Y, float Z, float Orientation);

    void HandleLoginSubmit(const FString& Server, int32 Port, const FString& User, const FString& Pass);
    void HandleRealmSelected(int32 Index);
    void HandleCharacterSelected(int64 Guid);
    void HandleCreateCharacterRequest();
    void HandleCharacterCreated(const FString& Name, uint8 Race, uint8 Class, uint8 Gender,
        uint8 Skin, uint8 Face, uint8 HairStyle, uint8 HairColor, uint8 FacialHair);
    void HandleBackToCharSelect();
    void HandleExpansionChanged(uint8 ExpansionIndex);
    void HandleCharacterHighlighted(int64 Guid);
    void HandleDeleteCharacterRequest(int64 Guid);

    /** Initialize world systems when entering the game world */
    void InitializeWorldSystems();

    /** Initialize and start cinematic playback */
    void UpdateLoginScene();

    /** Show the loading screen and start terrain loading around spawn */
    void ShowLoadingScreen();

    /** Show loading screen for entering the world */
    void ShowLoadingScreen(uint32 MapId);

    /** Called each tick while loading — checks progress and transitions to game */
    void UpdateLoadingProgress();

    /** Finalize world entry: teleport pawn, hide loading screen, enable input */
    void FinalizeWorldEntry();
    bool TrySnapPawnToGround(APawn* Pawn, bool bLogFailure);
    void SuspendPawnUntilGroundReady(APawn* Pawn);
    void RestorePawnGameplayMovement(APawn* Pawn, bool bGrounded = true);
    void TryFinalizeGroundSnap();

    void ShowLoginScreen();
    void ShowRealmSelectScreen(const TArray<FWowRealmInfo>& Realms);
    void ShowCharacterSelectScreen(const TArray<FWowCharacterInfo>& Characters);
    void ShowCharacterCreateScreen();
    void ClearCurrentScreen();
    void SetStatusText(const FString& Text);
    void ShowFrontendCursor();
    TSharedPtr<class FWowFrontendCursor> FrontendCursor;

    TSharedPtr<SWowLoginWidget> LoginWidget;
    TSharedPtr<SWowRealmSelectWidget> RealmSelectWidget;
    TSharedPtr<SWowCharacterSelectWidget> CharSelectWidget;
    TSharedPtr<SWowCharacterCreateWidget> CharCreateWidget;
    TSharedPtr<SWowLoadingScreen> LoadingScreenWidget;
    TSharedPtr<SWidget> CurrentWidget;
    TSharedPtr<SWidget> LoadingWidget; // Separate from CurrentWidget so it overlays

    UPROPERTY() TObjectPtr<AWowLoginScene> LoginScene;
    UPROPERTY() TObjectPtr<AWowAudioManager> MenuAudio;
    void EnsureMenuAudio(const FString& MusicOverride = FString());

    /** Character preview for 3D model display in character select */
    UPROPERTY()
    TObjectPtr<AWowCharacterPreview> CharacterPreview;

    /** Loading state */
    bool bWaitingForInitialLoad = false;
    FVector PendingSpawnPosition = FVector::ZeroVector;
    float PendingSpawnOrientation = 0.0f;
    bool bHasPendingSpawn = false;
    bool bPendingGroundSnap = false;
    double PendingGroundWarnAt = 0.0;

    /** Character creation state */
    bool bCharCreateSent = false;
    bool bCreationPending=false;
    int64 HighlightedCharacterGuid=0;
    bool bCharacterDeletePending=false;
    double CharacterDeleteRequestedAt=0;
    double CreationRequestedAt=0;
    bool bAutoEnterAfterCreate = false;

    /** Handle for login verify world delegate binding */
    FDelegateHandle LoginVerifyWorldHandle;

    FWowAutoLoginOptions AutoLoginOptions;
    bool bAutoLoginActive = false;
    bool bAutoLoginSubmitted = false;
    bool bWorldEntryComplete = false;
    double AutoLoginStartedAt = 0.0;
    float AutoLoginTimeoutSeconds = 120.0f;

    FString WorldScreenshotPath;
    float WorldScreenshotDelaySeconds = 5.0f;
    bool bQuitAfterWorldScreenshot = false;
    bool bWorldScreenshotRequested = false;
    double WorldReadyAt = -1.0;
    double WorldScreenshotRequestedAt = 0.0;
    FDelegateHandle WorldScreenshotProcessedHandle;

    FString PetPreviewCaptureDirectory;
    double PetPreviewCaptureStartedAt = 0.0;
    double PetPreviewReadyAt = 0.0;
    bool bPetPreviewCaptureRequested = false;
};
