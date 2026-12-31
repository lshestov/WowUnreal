#pragma once
#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "WowLuaVM.h"
#include "WowFrameManager.h"
#include "WowEventSystem.h"
#include "WowFontManager.h"
#include "WowInventoryManager.h"
#include "SWowBagWindow.h"
#include "SWowBankWindow.h"
#include "SWowCharacterPanel.h"
#include "WowUIManager.generated.h"

struct FWowLuaContext;

class FMpqManager;
class FWowAssetCache;
class UCanvasPanel;
class UWowConnectionManager;
enum class EWowMirrorTimerEvent : uint8;
enum class EWowTargetSearch : uint8;

/**
 * GameInstanceSubsystem that owns the WoW UI systems (Lua VM, FrameManager, EventSystem).
 * Initialize() creates the Lua VM and wires the systems.
 * LoadUI() loads FrameXML and addons from MPQ once the data is available.
 */
UCLASS()
class WOWUI_API UWowUIManager : public UGameInstanceSubsystem
{
	GENERATED_BODY()
public:
	UWowUIManager();

	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

	/** Load FrameXML and addons from MPQ — call once MpqManager and AssetCache are available */
	void LoadUI(FMpqManager* Mpq, FWowAssetCache* AssetCache);

	/** Set the root UMG canvas for frame rendering */
	void SetRootCanvas(UCanvasPanel* Canvas);

	/** Set connection manager for character stats */
	void SetConnectionManager(UWowConnectionManager* InConnectionManager);

	/** Accessors */
	FWowLuaVM* GetLuaVM() const { return LuaVM.Get(); }
	FWowFrameManager* GetFrameManager() const { return FrameManager.Get(); }
	FWowEventSystem* GetEventSystem() const { return EventSystem.Get(); }
	FWowFontManager* GetFontManager() const { return FontManager.Get(); }
	TSharedPtr<FWowInventoryManager> GetInventoryManager() const { return InventoryManager; }

	bool IsUILoaded() const { return bUILoaded; }
    bool HasSoftwareCursor() const;
    bool CancelGuildBankItemCursor();
    void RaiseItemTooltips();
    bool ShouldDeselectOnClick() const;
    bool ShouldBlockIncomingTrades() const;
    void GetNpcOverheadSettings(bool& ShowNames, bool& TrackTrivial) const;
    uint8 GetQuestGiverStatus(uint64 Guid) const;
    FLinearColor GetUnitSelectionColor(uint64 Guid) const;
    static bool MatchesTargetSearch(UWowConnectionManager& Connection, uint64 Searcher, uint64 Candidate,
        EWowTargetSearch Search);

	/** UI Window Management */
	void ToggleBagWindow();
	void ToggleCharacterPanel();
	void ShowBankWindow();
	void HideBankWindow();
	bool IsPointerOverWindow(FVector2D DesktopPosition) const;

	/** Update inventory from player entity */
	void UpdateInventory();
    void InvalidateInventoryAlerts() { bInventoryAlertsDirty = true; }
	void SetActorResolver(TFunction<AActor*(uint64)> Resolver);
    void SetKeyResolver(TFunction<bool(const FKey&)> Resolver);
    void SetBindingCommandDispatcher(TFunction<void(const FString&, bool)> Dispatch, TFunction<void()> Cancel);
    void SetAreaResolver(TFunction<uint32()> Resolver);
	void TickWorldImages(UWorld* World, uint64 MouseoverGuid, bool bWorldItemTargetUnderPointer);
	void MapCommand(int32 Command);
	void ProcessPendingReload();
	void SetWorldUiVisible(bool Visible);
    void BeginWorldCinematic();
    void EndWorldCinematic();
    bool IsWorldCinematicActive() const { return bWorldCinematicActive; }
    bool ConsumeWorldCinematicStop();
    bool DispatchWorldCinematicKey(const FString& Key);

private:
    friend class FIdleWowNativeBindingsTest;
    friend class FWowServerMotdTest;
    friend class FWowMirrorTimerTest;
    friend class FWowUnitPowerLifecycleTest;
    friend class FWowWorldCinematicUiTest;
	void InitializeCore();
    void DispatchWorldEntryEvents();
    void DispatchPendingServerMotd();
    void OnMirrorTimer(EWowMirrorTimerEvent Event, uint32 Slot);
    void OnMailLockItems(int32 Index,uint64 Guid);
    void OnInventoryFailure(const struct FWowInventoryFailure& Failure);
    void OnArenaUnitDestroyed(uint64 Guid);
    void DispatchInstanceResetNotices();
    void OnRunePowerChanged(int32 Slot, bool Ready);
    void OnRuneTypeChanged(int32 Slot);
    void ApplyWorldUiVisibility();
    void ShowWorldCinematicUi();
    void UpdateWorldCinematicBars();
    void CreateWorldCinematicOverlay();
    void RequestWorldCinematicStop();
	UPROPERTY() TObjectPtr<UCanvasPanel> RootCanvas;
	UPROPERTY() TObjectPtr<UCanvasPanel> RaisedFrameCanvas;
	UPROPERTY() TObjectPtr<UCanvasPanel> CursorCanvas;
	TSharedPtr<SWidget> RaisedFrameViewportRoot;
	TSharedPtr<SWidget> CursorViewportRoot;
	FMpqManager* LoadedMpq = nullptr;
	FWowAssetCache* LoadedCache = nullptr;
	bool bReloadRequested = false;
	TUniquePtr<FWowLuaVM> LuaVM;
	TSharedPtr<class FWowUiModelRenderer> ModelRenderer;
	TSharedPtr<class FWowUiMapRenderer> MapRenderer;
    TSharedPtr<class FWowUiCursorRenderer> CursorRenderer;
	TUniquePtr<FWowFrameManager> FrameManager;
	TUniquePtr<FWowEventSystem> EventSystem;
	TUniquePtr<FWowFontManager> FontManager;
	TSharedPtr<FWowInventoryManager> InventoryManager;
	TObjectPtr<UWowConnectionManager> ConnectionManager;

	FWowLuaContext* UIContext = nullptr;
    bool bInventoryAlertsDirty = true;
	bool bUILoaded = false;
    bool bWorldUiVisible = true;
    bool bWorldCinematicActive = false;
    bool bWorldCinematicStartPublished = false;
    bool bWorldCinematicHudWasShown = false;
    bool bWorldCinematicStockBars = false;
    bool bWorldCinematicEscapeFallback = false;
    enum class EWorldCinematicStop : uint8 { None, Pending, Consumed };
    EWorldCinematicStop WorldCinematicStop = EWorldCinematicStop::None;
    TSharedPtr<SWidget> WorldCinematicOverlay;
    FText WorldCinematicHint;
    bool bWorldEntryPending = false;
    double NextItemComparisonUpdate=0;
    uint32 LastGuildUiRevision = 0;
    uint32 WorldMouseoverType=0;
    uint32 WorldLootAssignmentRevision=0;

	// UI Windows
	TSharedPtr<SWowBagWindow> BagWindow;
	TSharedPtr<SWowBankWindow> BankWindow;
	TSharedPtr<SWowCharacterPanel> CharacterPanel;
	TSharedPtr<class SOverlay> UIOverlay;
	TSharedPtr<SWidget> NativeWindowRoot;
};
