#pragma once
#include "CoreMinimal.h"
#include "UObject/ObjectKey.h"
#include "WowFrameTypes.h"

class UCanvasPanel;
struct FKey;
class UWidget;
class UUserWidget;
class UImage;
class UButton;
class UEditableTextBox;
class UProgressBar;
class USlider;
class UWowMultiLineEditBox;
class UTextBlock;
class FWowEventSystem;
class UWowConnectionManager;
struct FAuraInfo;
class FWowFontManager;
class FMpqManager;
class FWowAssetCache;
class UTexture2D;

DECLARE_DELEGATE_OneParam(FOnSecureActionDispatch, int32 /*ActionSlot (0-based)*/);
DECLARE_DELEGATE_OneParam(FOnSecureSpellDispatch, int32 /*SpellId*/);

/** Tooltip state structures */
struct FTooltipLine
{
	FString Text;
	FLinearColor Color = FLinearColor::White;
	bool bWrapText = false;
};

struct FTooltipDoubleLine
{
	FString LeftText;
	FString RightText;
	FLinearColor LeftColor = FLinearColor::White;
	FLinearColor RightColor = FLinearColor::White;
};

enum class ETooltipSpellStyle : uint8
{
    Default,
    RankOnTitle,
    RankOnTitleBrief,
    WithoutRank
};

struct FProfessionItemTooltipPreview
{
    int32 MinimumCount = INDEX_NONE;
    int32 MaximumCount = INDEX_NONE;
    bool bBaseCharges = false;
};

enum class EIndexedItemTooltip : uint8 { MerchantCost, CurrencyList, BackpackCurrency };

struct FIndexedItemTooltip
{
    EIndexedItemTooltip Kind = EIndexedItemTooltip::CurrencyList;
    int32 Index = 0;
    int32 CostIndex = 0;
    int64 IndexOwner = -1;
    uint64 MerchantGuid = 0;
    bool bHasTemplate = false;
};

struct FTooltipState
{
	TArray<FTooltipLine> Lines;
	TArray<FTooltipDoubleLine> DoubleLines;
    TArray<int32> LineOrder; // Single index, or bitwise-complement double index.
    int32 MaxRenderedLines=0; // Widgets survive ClearLines and tooltip reuse.
	int64 OwnerHandle = -1;
	FString AnchorType = TEXT("ANCHOR_NONE");
	FString ItemLink;
    FString ItemName;
    uint32 ItemId=0;
    uint64 ItemGuid = 0;
    uint64 TimedItemGuid = 0;
    int32 ItemDurationLine = INDEX_NONE;
    TOptional<FProfessionItemTooltipPreview> PendingProfessionItem;
    bool bPendingQuestItem = false;
    // Set only while a linked item's template is missing. Short links have no attributes.
    TOptional<FString> PendingHyperlinkAttributes;
    TOptional<FIndexedItemTooltip> IndexedItem;
    uint32 ItemDurationDisplaySeconds = 0;
    // Single-line index and item entry for each outstanding set member.
    TArray<TPair<int32, uint32>> PendingSetMembers;
    FVector2D AnchorOffset=FVector2D::ZeroVector;
	int32 SpellId = 0;
	FString UnitToken;
    uint64 UnitGuid=0;
	float MinimumWidth = 0.f;
    TOptional<float> RightPadding;

    void ClearContent()
	{
		Lines.Empty();
		DoubleLines.Empty();
        LineOrder.Empty();
		ItemLink.Empty();
        ItemName.Empty(); ItemId=0;
        ItemGuid = 0;
        TimedItemGuid = 0;
        ItemDurationLine = INDEX_NONE;
        PendingProfessionItem.Reset();
        bPendingQuestItem = false;
        PendingHyperlinkAttributes.Reset();
        IndexedItem.Reset();
        ItemDurationDisplaySeconds = 0;
        PendingSetMembers.Reset();
		SpellId = 0;
		UnitToken.Empty();
        UnitGuid=0;
	}
    void Clear()
    {
        ClearContent(); OwnerHandle=-1; AnchorType=TEXT("ANCHOR_NONE"); AnchorOffset=FVector2D::ZeroVector;
		MinimumWidth = 0.f;
	}

	int32 GetTotalLines() const { return Lines.Num() + DoubleLines.Num(); }
};

/**
 * Manages WoW UI frames, mapping them to UMG widgets.
 */
class WOWUI_API FWowFrameManager
{
public:
	TSet<int64> NumericEditBoxes;
	/** Fired when a SecureActionButton with type="action" is clicked. Slot is 0-based. */
	FOnSecureActionDispatch OnSecureActionDispatch;
	/** Fired when a SecureActionButton with type="spell" is clicked. */
	FOnSecureSpellDispatch OnSecureSpellDispatch;
	FWowFrameManager();

	/** Initialize with a root canvas panel to add widgets to */
	void Initialize(UCanvasPanel* RootCanvas);

	/** Set the event system for script compilation on frame creation */
	void SetEventSystem(FWowEventSystem* InEventSystem) { EventSystem = InEventSystem; }

	/** Set the font manager for font rendering */
	void SetFontManager(FWowFontManager* InFontManager) { FontManager = InFontManager; }
	FWowFontManager* GetFontManager() const { return FontManager; }

	/** Set MPQ manager for loading texture files */
	void SetMpqManager(FMpqManager* InMpqManager) { MpqManager = InMpqManager; }
	FMpqManager* GetMpqManager() const { return MpqManager; }
	TFunction<void(int32)> OnMapCommand;
	static constexpr int32 DefaultMinimapZoom = 3;
	int32 MinimapZoom = DefaultMinimapZoom;

	/** Set asset cache for texture caching */
	void SetAssetCache(FWowAssetCache* InAssetCache) { AssetCache = InAssetCache; }

	/** Create a frame from a parsed definition */
	int64 CreateFrame(const FWowFrameDef& Def);

	/** Register a template for inheritance */
	void RegisterTemplate(const FString& Name, const FWowFrameDef& Def);

	/** Find a frame by name */
	int64 FindFrame(const FString& Name) const;

	/** Get frame name by handle */
	FString GetFrameName(int64 Handle) const;

	/** Get the frame definition for a handle (nullptr if not found) */
	const FWowFrameDef* GetFrameDef(int64 Handle) const;

	/** Get mutable frame definition for a handle (nullptr if not found) */
	FWowFrameDef* GetMutableFrameDef(int64 Handle);

	/** Show/hide a frame */
	void SetFrameVisible(int64 Handle, bool bVisible);
    FColor GetColorSelectRgb(int64 Handle) const;
    void SetColorSelectRgb(int64 Handle, FColor Rgb);

	/** Check if a frame is currently visible */
	bool IsFrameVisible(int64 Handle) const;
	bool IsFrameHierarchyShown(int64 Handle) const;
	bool IsFrameDrawn(int64 Handle) const;
	bool IsRegionOwnerDrawn(const FString& Name) const;

	/** Set frame size and update widget */
	void SetFrameSize(int64 Handle, float W, float H);
	bool ReparentFrame(int64 Handle,int64 ParentHandle);
	bool ReparentRegion(const FString& Name,int64 ParentHandle);
	TConstArrayView<FString> GetRegionNames(int64 OwnerHandle) const;
	FString CreateFontStringRegion(int64 Parent,const FString& Name,const FString& Inherits);
	FString CreateTextureRegion(int64 Parent,const FString& Name,const FString& Layer,const FString& Inherits);
	void InvalidateTextLayout() { FrameRects.Reset(); bLayoutDirty=true; }
	void SetFrameScale(int64 Handle, float Scale);
	void SetInterfaceScaleOverride(TOptional<float> Scale);
	float GetFrameScale(int64 Handle) const;
	float GetEffectiveFrameScale(int64 Handle) const;
	FVector4 GetLayoutRect(int64 Handle);
	FVector4 GetRegionRect(const FString& Name);
	FVector2D GetRegionSize(const FString& Name);
	void SetRegionSize(const FString& Name,float Width,float Height);
	void SetRegionPoint(const FString& Name,const FWowAnchor& Anchor,bool Clear=false);
	TArray<FWowAnchor> GetRegionPoints(const FString& Name) const;
	bool IsRegionAnchored(const FString& Name) const;
	bool StartFrameMovement(int64 Handle,const FString& SizingPoint=FString());
	void StopFrameMovement(int64 Handle);
	/** Character-local layout-local.txt; loaded once after startup addons, before VARIABLES_LOADED. */
	void LoadUserPlacedFrames(const FString& Path);
	void SaveUserPlacedFrames();
	bool IsFrameDragging(int64 Handle) const;
	void RefreshLayout();
    void RefreshSubtreeLayout(int64 Handle);
	void UpdateViewportLayout();

	/** Set frame anchors and reposition widget */
	void SetFrameAnchors(int64 Handle, const TArray<FWowAnchor>& NewAnchors);

	/** Clear all anchors on a frame */
	void ClearFrameAnchors(int64 Handle);

	/** Set frame alpha */
	void SetFrameAlpha(int64 Handle, float Alpha);
	void SetFrameBackdropColor(int64 Handle,const FLinearColor& Color);
	void SetFrameBackdropBorderColor(int64 Handle,const FLinearColor& Color);
	void SetFrameBackdrop(int64 Handle,const TOptional<FWowBackdrop>& Backdrop);
	void LoadTextureDefinition(const FWowTextureElement& Texture,const FString& Parent);
	void RegisterFontStringTemplate(const FWowFontStringElement& Definition);
	void SetButtonFont(int64 Handle,const FString& State,const FString& Font);

	/** Set frame strata and level */
	void SetFrameStrata(int64 Handle, EWowFrameStrata Strata);
	void SetFrameLevel(int64 Handle, int32 Level);
    static const char* FrameStrataName(EWowFrameStrata Strata);

	/** Get the parent handle of a frame (-1 if none) */
	int64 GetParentHandle(int64 Handle) const;

	/** Get child handles of a frame */
	TArray<int64> GetChildHandles(int64 Handle) const;

	/** Get frame count */
	int32 GetFrameCount() const { return Frames.Num(); }

	/** Get the UWidget for a frame handle (nullptr if not found or invalid) */
	UWidget* GetWidgetForHandle(int64 Handle) const;
	bool PlaceFrameAboveNativeWindows(int64 Handle, UCanvasPanel& Canvas);
	bool IsPointerOverFrameAboveNativeWindows(float ScreenX, float ScreenY) const;

	/** Load a BLP texture from MPQ and cache it */
	UTexture2D* LoadUITexture(const FString& TexturePath);
    bool IsUITextureCached(const FString& Path) const {const auto* T=TextureCache.Find(Path); return T && T->IsValid();}

	/** Get the UButton child widget for a frame (nullptr if not found or invalid) */
	UButton* GetButtonWidget(int64 Handle) const;
	FString EnsureButtonTexture(int64 Handle, const FString& State);
	void RefreshButtonVisuals(int64 Handle);
	void SetRegionDrawLayer(UWidget* Widget, EWowDrawLayer Layer, int32 SubLevel = 0);
	void RefreshRegionDrawLayer(UWidget* Widget) const;
	void SetButtonEnabled(int64 Handle, bool Enabled);
	void SetButtonState(int64 Handle, const FString& State, bool Locked=false);
	FString GetButtonState(int64 Handle) const;
	void LockButtonHighlight(int64 Handle, bool Locked);
	bool SetButtonRegionShown(const FString& Name, bool Shown);

	/** Get the UEditableTextBox child widget for a frame (nullptr if not found or invalid) */
	UEditableTextBox* GetEditBoxWidget(int64 Handle) const;
	UWowMultiLineEditBox* GetMultiLineEditBoxWidget(int64 Handle) const;

	/** Get the USlider child widget for a frame (nullptr if not found or invalid) */
	USlider* GetSliderWidget(int64 Handle) const;
	/** Set a Lua-driven value without re-emitting it from native input polling. */
	void SetSliderValue(int64 Handle, float Value);
    float GetSliderValue(int64 Handle) const;
    void SetSliderRange(int64 Handle,float Minimum,float Maximum);
    void SetSliderStep(int64 Handle,float Step);
    void SetSliderOrientation(int64 Handle,bool Vertical);
    FString EnsureSliderThumb(int64 Handle);
    TMap<int64,FString> SliderThumbRegions;
    void UpdateSliderThumb(int64 Handle);

	/** Get the primary text widget associated with a frame (button label, etc.) */
	UTextBlock* GetPrimaryTextWidget(int64 Handle) const;

	/** Get a named FontString's UTextBlock widget */
	UTextBlock* GetNamedFontString(const FString& Name) const;

	/** Runtime input flags used by the UI hit-test and controller bridge */
	void SetFrameMouseEnabled(int64 Handle, bool bEnabled);
	void SetFrameKeyboardEnabled(int64 Handle, bool bEnabled);
	void SetFrameMouseWheelEnabled(int64 Handle, bool bEnabled);
	void SetFrameRegisteredClicks(int64 Handle, const TArray<FString>& ClickTypes);
	bool IsFrameMouseEnabled(int64 Handle) const;
	bool IsFrameKeyboardEnabled(int64 Handle) const;
	bool IsFrameMouseWheelEnabled(int64 Handle) const;
	FVector2D GetPointerPosition() const { return LastPointerPosition; }
	bool IsPointerOverFrame() const { return HoverFrameHandle >= 0; }
	int64 GetMouseFocusHandle() const { return IsFrameHierarchyShown(HoverFrameHandle) ? HoverFrameHandle : -1; }
    FString CurrentMouseButton=TEXT("LeftButton");
	bool DispatchMouseWheel(int64 Handle,float Delta);
	bool IsFrameClickRegistered(int64 Handle, const FString& Button, bool bMouseDown) const;

	/** Create a simple test frame for debugging */
	int64 CreateDebugFrame(const FString& Name, float Width, float Height, float X = 0.f, float Y = 0.f);

	/** Get the current UI scale factor */
	float GetUIScale() const { return UIScale; }
	float GetScreenScale() const { return RawViewportScale; }
	FVector2D GetLayoutViewport() const { return LayoutViewport; }

	/** Debug: dump key frame layout info to log */
	void DebugDumpLayout() const;

	/** Post-load pass: hide children of hidden parents (catches frames made visible
	 *  before their parent's OnLoad script hid the parent) */
	void SyncChildVisibility();
    void SetWorldCinematicFrame(TOptional<int64> Handle);

	/** Recursively invalidate cached FrameRects for a frame and all descendants */
	void InvalidateFrameRectsRecursive(int64 Handle);
    void InvalidateRegionLayout(const FString& Name);

	/** Find the topmost interactive frame under a screen position (pixels).
	 *  Returns frame handle or -1 if no interactive frame found. */
	int64 HitTestFrames(float ScreenX, float ScreenY,bool ForWheel=false) const;
	bool DispatchKeyboard(const FString& Key,bool bDown);
	bool HasKeyDownReceiver() const;
    int64 GetCharacterCaptureFrame() const;
    bool DispatchCharacter(TCHAR Character);
	bool IsMouseOverFrame(int64 Handle, float TopOffset = 0.f, float BottomOffset = 0.f, float LeftOffset = 0.f, float RightOffset = 0.f) const;

	/** Dispatch a mouse click event to a frame's Lua scripts.
	 *  Button: "LeftButton", "RightButton", "MiddleButton" */
	void DispatchMouseDown(int64 Handle, const FString& Button);
	void DispatchMouseUp(int64 Handle, const FString& Button);
	void DispatchClick(int64 Handle, const FString& Button, bool bMouseDown);
	void DispatchBindingClick(int64 Handle, const FString& Button, const FKey& SourceKey, bool bDown, bool bCancel = false);
	bool DispatchReceiveDrag(int64 Handle);
	TFunction<void(const FString&,UImage*,uint64)> OnPortrait;
	TFunction<void(int64,uint64)> OnUnitModel;
	TFunction<void(int64,uint32)> OnCreatureModel;
	TFunction<void(int64,uint32)> OnCreatureModelEntry;
	TFunction<void(int64,float)> OnModelFacing;
    TFunction<void(int64,float)> OnModelScale;
    TFunction<void(int64,const FVector&)> OnModelPosition;
    TFunction<void(int64,uint32,uint32)> OnModelTryOn;
    TFunction<void(int64,bool)> OnModelDress;
    TFunction<void(int64,const FString&)> OnModelIcon;
    TFunction<void(int64,uint32,int32)> OnModelSequence;
	bool DispatchDragStart(int64 Handle,const FString& Button);
	void DispatchDragStop(int64 Handle,const FString& Button);

	/** Update mouse hover state — call once per frame from Tick.
	 *  Dispatches OnEnter/OnLeave events to Lua scripts. */
	void UpdateMouseHover(float ScreenX, float ScreenY, bool bNativeWindowUnderPointer = false);

	/** Poll EditBox/Slider widgets for changes and dispatch Lua events.
	 *  Call once per frame from Tick. */
	void TickWidgetEvents();
    bool HasEditFocus(int64 Handle) const;
    void SetEditFocus(int64 Handle,bool Focus);
    void PreserveChatEditFocusOnButtonPress(int64 Handle);
    void NotifyEditorTextChanged(int64 Handle,const FString& Value,bool FromUser);
    void SyncEditFocus();
    void NotifyEditFocus(int64 Handle);

	/** Dispatch OnEnterPressed to the currently focused EditBox (if any).
	 *  Returns true if an EditBox was focused and received the event. */
	bool DispatchEditBoxEnterPressed();

	/** Dispatch OnEscapePressed to the currently focused EditBox (if any).
	 *  Returns true if an EditBox was focused and received the event. */
	bool DispatchEditBoxEscapePressed();

	/** ScrollFrame API */
	void SetScrollChild(int64 ScrollFrameHandle, int64 ChildHandle);
	int64 GetScrollChild(int64 ScrollFrameHandle) const;
	void SetVerticalScroll(int64 ScrollFrameHandle, float Offset);
	float GetVerticalScroll(int64 ScrollFrameHandle) const;
	void SetHorizontalScroll(int64 ScrollFrameHandle, float Offset);
	float GetHorizontalScroll(int64 ScrollFrameHandle) const;
	float GetVerticalScrollRange(int64 ScrollFrameHandle) const;
	float GetHorizontalScrollRange(int64 ScrollFrameHandle) const;

	/** Cooldown API */
    void SetCooldown(int64 Handle, double StartTime, double Duration);
	void TickCooldowns();
	struct FMessage
	{
		FString Text;
		FLinearColor Color;
		int32 Id = 0;
		double At = 0;
		int32 AccessId = 0;
		int32 ExtraData = 0;
	};
	struct FMessageState
	{
		TArray<FMessage> Lines;
		TArray<TWeakObjectPtr<UTextBlock>> Widgets;
		TWeakObjectPtr<UCanvasPanel> Content;
		int32 Offset=0,Limit=200;
		int32 Displayed=0;
		bool AtTop=false;
		bool Hyperlinks=true,Fading=false,InsertTop=false;
		bool Indented=false,NonSpaceWrap=false;
		float TimeVisible=120,FadeDuration=3;
		FString FontPath;
		float FontHeight=0,AppliedFontScale=0;
		FVector2D LayoutSize=FVector2D::ZeroVector;
		float TextLayoutScale=0,ViewportTextAspect=1,TextAspect=1,FontWidthFactor=1;
		FVector2D ShadowOffset=FVector2D::ZeroVector;
		FLinearColor ShadowColor=FLinearColor::Black;
	};
	TMap<int64,FMessageState> MessageFrames;
	void SetMessageFont(int64 Handle, const FString& Path, float Height);
	void AddMessage(int64 Handle, const FString& Text, FLinearColor Color, int32 Id = 0,
		bool bBackfill = false, int32 AccessId = 0, int32 ExtraData = 0);
	int32 CountMessages(int64 Handle, int32 AccessId = 0) const;
	const FMessage* FindMessage(int64 Handle, int32 Index, int32 AccessId = 0) const;
	void RemoveMessagesByAccessId(int64 Handle, int32 AccessId);
	void UpdateMessageColorById(int64 Handle, int32 TypeId, const FLinearColor& Color);
	void ScrollMessages(int64 Handle,int32 Offset,bool Absolute=false);
	void DrawMessages(int64 Handle,double Now=-1);
    void TickMessages(double Now);
    bool MessageHyperlinkAt(int64 Handle,FVector2D Screen,FString& Data,FString& Text);
    bool MessageHyperlinkPoint(int64 Handle,const FString& Data,FVector2D& Screen);
	void SetChecked(int64 Handle,bool Checked);
	bool GetChecked(int64 Handle) const { return CheckedFrames.Contains(Handle); }
	TSet<int64> CheckedFrames;
	TMap<int64,int32> EditBoxMaxBytes,EditBoxMaxLetters;

	/** Set the UI scale factor (typically calculated from viewport size vs WoW's base resolution) */
	void SetUIScale(float InScale) { UIScale = InScale; }

private:
    int64 FindKeyboardReceiver(bool bDown) const;
	struct FFrameEntry
	{
		FWowFrameDef Def;
		TWeakObjectPtr<UWidget> Widget;
		int64 ParentHandle = -1;
        TArray<int64> Children;
        TArray<FString> Regions;
		bool bMouseEnabled = false;
		bool bKeyboardEnabled = false;
		bool bMouseWheelEnabled = false;
		bool bHasExplicitClickRegistration = false;
		TSet<FString> RegisteredClicks;
	};

	/** Handle of the frame currently under the mouse cursor (-1 if none) */
	int64 HoverFrameHandle = -1;
	TSet<int64> FramesDispatchingClick;
	int64 FrameAboveNativeWindows = -1;
    TOptional<int64> WorldCinematicFrame;
    int64 FocusedEditHandle=-1;
    uint32 EditFocusRevision=0;
    int64 ChatEditBeforeButtonPress = -1;
    uint64 ChatButtonPressFrame = 0;
    int64 HyperlinkHoverFrame=-1,HyperlinkPressedFrame=-1;
    FString HyperlinkHoverData,HyperlinkHoverText,HyperlinkPressedData,HyperlinkPressedButton;
	FVector2D LastPointerPosition=FVector2D::ZeroVector;
	int64 MovingFrame=-1;
	FString UserPlacedLayoutPath;
	FWowAnchor GetNearestScreenAnchor(int64 Handle);
	int64 DraggingFrame=-1;
    int64 DraggingSlider=-1;
    struct FColorSelect
    {
        FLinearColor Hsv{0.f, 0.f, 1.f};
        TMap<EWowColorSelectPart, FString> Regions;
    };
    TMap<int64, FColorSelect> ColorSelectors;
    TWeakObjectPtr<UTexture2D> ColorWheelArt, ColorValueArt;
    int64 DraggingColorSelect = -1;
    EWowColorSelectPart ColorSelectDragPart = EWowColorSelectPart::None;
    FString ColorSelectDragButton;
    void RegisterColorSelectRegion(int64 Handle, EWowColorSelectPart Part, const FString& Name, UImage& Image, float Opacity);
    void RefreshColorSelect(int64 Handle, bool bNotify);
    void BeginColorSelectDrag(int64 Handle, const FString& Button);
    void UpdateColorSelectPointer();
    void UpdateSliderPointer();
	FString SizingPoint;
	FVector2D MovePointerOrigin;
	FVector4 MoveRect;
	void UpdateFrameMovement();

	/** Last-known text for each EditBox, used to detect changes for OnTextChanged dispatch */
	TMap<int64, FString> EditBoxLastText;

	/** Last-known value for each Slider, used to detect changes for OnValueChanged dispatch */
	TMap<int64, float> SliderLastValue;

	/** ScrollFrame state tracking */
	TMap<int64, float> ScrollVerticalOffsets;
	TMap<int64, float> ScrollHorizontalOffsets;
	TMap<int64, int64> ScrollChildHandles;
    TMap<int64,TWeakObjectPtr<UCanvasPanel>> ScrollViewports;

	TMap<int64, double> CooldownEnds;
	TMap<int64, TWeakObjectPtr<class UNativeWidgetHost>> CooldownOverlayWidgets;

	TMap<int64, FFrameEntry> Frames;
	TMap<FString, int64> NameToHandle;
	TMap<FString, FWowFrameDef> Templates;
	TMap<FString,FWowTextureElement> TextureTemplates;
	TMap<FString, FWowFontStringElement> FontStringTemplates;
	void ResolveFontStringTemplate(FWowFontStringElement& Region) const;
	FWowTextureElement ResolveTexture(const FWowTextureElement& Texture,int32 Depth=0) const;

	/** Tooltip state storage */
	TMap<int64, FTooltipState> TooltipStates;
    TSet<int64> RefreshingFrameStacks;

	FWowEventSystem* EventSystem = nullptr;
    TWeakObjectPtr<UWowConnectionManager> SpellSource;
	FWowFontManager* FontManager = nullptr;
	FMpqManager* MpqManager = nullptr;
	FWowAssetCache* AssetCache = nullptr;
	TWeakObjectPtr<UCanvasPanel> RootCanvas;
	int64 NextHandle = 1;

	/** UI scale factor to convert WoW coordinates to UMG design pixels (includes DPI adjustment) */
	float UIScale = 1.0f;

	/** Raw viewport-to-WoW scale: viewportHeight / 768. Used for converting
	 *  viewport pixel positions (e.g. mouse cursor) to WoW coordinates. */
	float RawViewportScale = 1.0f;

	/** Cache for loaded UI textures to avoid loading the same BLP twice */
	TMap<FString, TWeakObjectPtr<UTexture2D>> TextureCache;

	/** Named texture regions (from XML Texture name="Foo") → UImage widget */
	TMap<FString, TWeakObjectPtr<UImage>> NamedTextureWidgets;

	/** Named fontstrings (from XML FontString name="Foo") → UTextBlock widget */
	TMap<FString, TWeakObjectPtr<UTextBlock>> NamedFontStringWidgets;

	/** StatusBar frames → UProgressBar child widgets */
	TMap<int64, TWeakObjectPtr<UProgressBar>> StatusBarWidgets;

	/** Interactive control widgets owned by frame containers */
	TMap<int64, TWeakObjectPtr<UButton>> ButtonWidgets;
	struct FButtonVisualState
	{
		TMap<FString,FString> Regions;
		FString AppliedFont;
		bool MousePressed=false, ForcedPressed=false, PressLocked=false, HighlightLocked=false;
		TSet<FKey> BindingPresses;
	};
	TMap<int64,FButtonVisualState> ButtonVisualStates;
	TMap<FString,bool> ButtonRegionHidden;
	TMap<int64, TWeakObjectPtr<UEditableTextBox>> EditBoxWidgets;
	// A detached Slate widget can outlive the frame manager after logout.
	TSharedPtr<TFunction<bool(int64, const FKey&)>> SingleLineFrameKey;
	TMap<int64,TWeakObjectPtr<UWowMultiLineEditBox>> MultiLineEditBoxWidgets;
	TMap<int64,FVector4> EditBoxLastCursor;
	TMap<int64,float> EditBoxMinimumHeight;
	TMap<int64, TWeakObjectPtr<USlider>> SliderWidgets;
	TMap<int64, TWeakObjectPtr<UTextBlock>> PrimaryTextWidgets;

public:
	/** Get named texture region's UImage widget */
	UImage* GetNamedTexture(const FString& Name) const
	{
		const TWeakObjectPtr<UImage>* Found = NamedTextureWidgets.Find(Name);
		return (Found && Found->IsValid()) ? Found->Get() : nullptr;
	}

    FString GetStatusBarTextureName(int64 Handle) const;
    FString EnsureStatusBarTexture(int64 Handle);
    void ClearStatusBarTexture(int64 Handle);
    void SetUnpromotedStatusBarTexture(int64 Handle, UTexture2D* Texture, const FString& Path,
        EWowDrawLayer Layer = EWowDrawLayer::ARTWORK);
    bool AdoptStatusBarTexture(int64 Handle, const FString& Name, EWowDrawLayer Layer);
    void SetStatusBarPercent(int64 Handle, float Percent);
    void SetStatusBarOrientation(int64 Handle, bool bVertical);
    void SetStatusBarColor(int64 Handle, const FLinearColor& Color);
    FLinearColor GetStatusBarColor(int64 Handle) const;

	/** Get the UProgressBar widget for a StatusBar frame (nullptr if not found or invalid) */
	UProgressBar* GetStatusBarWidget(int64 Handle) const
	{
		const TWeakObjectPtr<UProgressBar>* Found = StatusBarWidgets.Find(Handle);
		return (Found && Found->IsValid()) ? Found->Get() : nullptr;
	}

	/** Tooltip methods for Lua API */
	void TooltipSetOwner(int64 TooltipHandle, int64 OwnerHandle, const FString& AnchorType);
    void TooltipSetAnchorType(int64 Handle,const FString& Type,float X,float Y);
    void TooltipSetMinimumWidth(int64 Handle,float Width);
    void TooltipSetPadding(int64 Handle, float Padding);
    float TooltipGetPadding(int64 Handle) const;
	void TooltipAddLine(int64 TooltipHandle, const FString& Text, float R, float G, float B, bool bWrapText);
	void TooltipAddDoubleLine(int64 TooltipHandle, const FString& LeftText, const FString& RightText,
							  float LR, float LG, float LB, float RR, float RG, float RB);
	void TooltipClearLines(int64 TooltipHandle, bool bResize = true);
    void TooltipSetFrameStack(int64 TooltipHandle, bool bShowHidden);
	int32 TooltipNumLines(int64 TooltipHandle) const;
	void TooltipSetText(int64 TooltipHandle, const FString& Text);
	void TooltipAppendText(int64 TooltipHandle, const FString& Text);
	void TooltipSetItem(int64 TooltipHandle, const FString& ItemLink);
	void TooltipSetSpell(int64 TooltipHandle,int32 SpellId,int32 Level=1,bool Aura=false,const FAuraInfo* Applied=nullptr,
        ETooltipSpellStyle Style=ETooltipSpellStyle::Default,const FString& CooldownText=FString());
    void SetSpellSource(UWowConnectionManager* Source);
    FString DescribeSpell(int32 SpellId,int32 Level,bool Aura=false,const FAuraInfo* Applied=nullptr) const;
	void TooltipSetUnit(int64 TooltipHandle, const FString& UnitToken);
	void TooltipUpdateDisplay(int64 TooltipHandle, bool bResize = true);
	FTooltipState* GetTooltipState(int64 TooltipHandle);
	const FTooltipState* GetTooltipState(int64 TooltipHandle) const;
    TArray<int64, TInlineAllocator<4>> GetVisibleDynamicItemTooltips() const;

private:

	/** Frame position/size tracking for anchor resolution */
	struct FFrameRect
	{
		float X, Y, W, H;
		FFrameRect(float InX = 0.f, float InY = 0.f, float InW = 0.f, float InH = 0.f)
			: X(InX), Y(InY), W(InW), H(InH) {}
	};
	TMap<FString, FFrameRect> FrameRects;
	TMap<FString, FString> RegionOwners;
    TMap<FString, int64> RegionParentHandles;
    int64 NextAnonymousRegion = 0;
    FString AllocateAnonymousRegionName();
    void TrackRegion(const FString& Name, int64 OwnerHandle);
	TMap<TWeakObjectPtr<UCanvasPanel>, FString> CanvasNames;
	struct FRegionLayout
	{
		TWeakObjectPtr<UWidget> Widget;
		FString Owner;
		TArray<FWowAnchor> Anchors;
		float Width, Height;
		bool bAllPoints;
		bool bUnanchored=false; // Explicit ClearAllPoints; distinct from XML's implicit owner layout.
        bool bNativeTooltipRow=false;
		EWowDrawLayer DrawLayer=EWowDrawLayer::ARTWORK;
        int64 StatusBarHandle = -1;
	};
    struct FStatusBarTexture
    {
        FString Region;
        TOptional<FString> ExplicitPath;
        EWowDrawLayer PathLayer = EWowDrawLayer::ARTWORK;
    };
    TMap<int64, FStatusBarTexture> StatusBarTextures;
    uint32 StatusBarTextureSerial = 0;
    TSet<FString> StatusBarLayoutAnchorTargets;
    bool bStatusBarAnchorTargetsDirty = true;
    void UpdateStatusBarTexture(int64 Handle, bool bUpdateVisibility);
    void InvalidateStatusBarFillLayout(const FString& Name);
    void ApplyRegionPlacement(const FRegionLayout& Region, float Width, float Height);
	TArray<FRegionLayout> RegionLayouts;
	TMap<FObjectKey, int32> RegionLayoutIndices;
	FRegionLayout& AddRegionLayout(FRegionLayout Layout);
	int32 FindRegionLayoutIndex(const UWidget* Widget) const;
	FRegionLayout* FindRegionLayout(const UWidget* Widget);
	const FRegionLayout* FindRegionLayout(const UWidget* Widget) const;
	void RefreshFrameDrawLayers(int64 Handle) const;
	void ApplyRegionDrawLayer(const FRegionLayout& Region) const;
	TSet<FString> UnanchoredRegions;
	TArray<TWeakObjectPtr<class UWowTextBlock>> RichTextWidgets;
	TMap<int64,float> LastScrollRanges;
	double NextScrollRangeCheck=0;
	bool bLayoutDirty = false;
	TSet<FString> ResolvingRects;
	FVector2D LayoutViewport = FVector2D::ZeroVector;
	TOptional<float> InterfaceScaleOverride;
	void UpdateInterfaceScale(bool bViewportChanged = false);
	FFrameRect CalculateFrameRect(const FWowFrameDef& Def);
    bool HasExternalRegionAnchors(const FWowFrameDef& Def);

	UWidget* CreateWidgetForFrame(const FWowFrameDef& Def, int64 Handle, int64 ParentHandle = -1);
	int32 GetFrameSlotOrder(const FWowFrameDef& Def, int64 ParentHandle, int32 Level) const;
	void UpdateFrameSlotOrder(int64 Handle, const FFrameEntry& Entry, int32 Level);
	void UpdateFrameVisibility(int64 Handle);

	/** Create layer content (textures and fontstrings) inside a frame's canvas */
	void CreateLayerContent(UCanvasPanel* Container, const FWowFrameDef& Def, int64 OwnerHandle, bool bStatusBarFill = false);
	UTextBlock* CreateTextBlock(UObject* Outer);

	/** Resolve template inheritance for a frame definition */
	FWowFrameDef ResolveInherits(const FWowFrameDef& Def) const;

	/** Resolve $parent references in frame names and anchor RelativeTo fields */
	void ResolveParentReferences(FWowFrameDef& Def, const FString& ParentName);

	/** Merge template attributes into a target definition (template first, then target overrides) */
	static void MergeTemplate(FWowFrameDef& Target, const FWowFrameDef& Template);

	/** Apply anchor positioning to a widget's canvas slot */
	void ApplyAnchors(UWidget* Widget, const FWowFrameDef& Def);

	/** Apply anchor positioning to a widget within a parent canvas.
	 *  ParentFrameW/H are the parent frame's dimensions in WoW coords (needed because GetDesiredSize returns 0 at creation time). */
	void ApplyElementAnchors(UWidget* Widget, UCanvasPanel* Parent, const TArray<FWowAnchor>& Anchors, float Width, float Height, bool bSetAllPoints = false, float ParentFrameW = 0.f, float ParentFrameH = 0.f);

	/** Get the screen position offset of an anchor point on a frame */
	static FVector2D GetAnchorPointOffset(EWowAnchorPoint Point, float Width, float Height);

	/** Get the frame rect for a named frame, or UIParent default */
	FFrameRect GetFrameRect(const FString& FrameName);

	/** Create backdrop (9-slice background) for a frame */
	void CreateBackdrop(UCanvasPanel* Container, const FWowBackdrop& Backdrop,int64 Handle);
	TMap<int64,TWeakObjectPtr<class UWowBackdropWidget>> BackdropWidgets;
};
