#include "WowFrameManager.h"
#include "WowConnectionManager.h"
#include "WowTextBlock.h"
#include "WowBackdropWidget.h"
#include "WowCooldownSwipe.h"
#include "WowEventSystem.h"
#include "WowFontManager.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/Button.h"
#include "Components/EditableTextBox.h"
#include "Components/ProgressBar.h"
#include "Components/Slider.h"
#include "Components/Image.h"
#include "Components/NativeWidgetHost.h"
#include "Components/TextBlock.h"
#include "Engine/Texture2D.h"
#include "Slate/SlateBrushAsset.h"
#include "Mpq/MpqManager.h"
#include "WowAssetCache.h"
#include "Formats/BlpParser.h"
#include "WowTextureFactory.h"
#include "Styling/CoreStyle.h"
#include "Slate/WidgetTransform.h"
#include "Framework/Application/SlateApplication.h"
#include "Engine/UserInterfaceSettings.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Formats/Dbc/DbcStore.h"
#include "WowUiText.h"
#include "WowMultiLineEditBox.h"
#include "WowSingleLineEditBox.h"
#include "InputCoreTypes.h"
#include "Misc/ScopeExit.h"
DEFINE_LOG_CATEGORY_STATIC(LogWowFrame, Log, All);

namespace
{
constexpr int32 DrawLayerStride = 100;

FString BuildParentFrameAliasName(const FString& ParentName, const FString& ChildName)
{
	if (!ParentName.EndsWith(TEXT("Frame")) || ChildName.StartsWith(ParentName) || ParentName.Len() <= 5)
	{
		return FString();
	}

	const FString ParentBase = ParentName.LeftChop(5);
	if (ParentBase.IsEmpty() || !ChildName.StartsWith(ParentBase))
	{
		return FString();
	}

	const FString Suffix = ChildName.Mid(ParentBase.Len());
	if (Suffix.IsEmpty())
	{
		return FString();
	}

	return ParentName + Suffix;
}

FString NormalizeClickRegistrationToken(FString Token)
{
	Token.TrimStartAndEndInline();
	Token.ReplaceInline(TEXT(" "), TEXT(""));
	Token = Token.ToUpper();
	return Token;
}

FString BuildClickRegistrationKey(const FString& Button, bool bMouseDown)
{
	return NormalizeClickRegistrationToken(Button + (bMouseDown ? TEXT("Down") : TEXT("Up")));
}

bool HasRegisteredClickToken(const TSet<FString>& RegisteredClicks, const FString& Button, bool bMouseDown)
{
	const FString SpecificKey = BuildClickRegistrationKey(Button, bMouseDown);
	const FString AnyKey = bMouseDown ? TEXT("ANYDOWN") : TEXT("ANYUP");
	return RegisteredClicks.Contains(SpecificKey) || RegisteredClicks.Contains(AnyKey);
}

bool UsesDefaultButtonClickRegistration(const FWowFrameDef& Def, const FString& Button, bool bMouseDown)
{
	return !bMouseDown
		&& Button.Equals(TEXT("LeftButton"), ESearchCase::IgnoreCase)
		&& (Def.Type == EWowFrameType::Button || Def.Type == EWowFrameType::CheckButton);
}
}

FWowFrameManager::FWowFrameManager()
{
}

void FWowFrameManager::Initialize(UCanvasPanel* InRootCanvas)
{
	RootCanvas = InRootCanvas;

	if (InRootCanvas)
	{
		// WoW's base UI height (the reference for scaling)
		const float WowBaseHeight = 768.0f;

		// Get actual viewport size
		FVector2D ViewportSize = FVector2D(1024.0f, 768.0f); // Default fallback

		if (GEngine && GEngine->GameViewport)
		{
			GEngine->GameViewport->GetViewportSize(ViewportSize);
			if (ViewportSize.X >= 100.f && ViewportSize.Y >= 100.f) LayoutViewport = ViewportSize;
		}

		// Guard against viewport not ready (returns 0,0 early in startup)
		if (ViewportSize.X < 100.f || ViewportSize.Y < 100.f)
		{
			ViewportSize = FVector2D(1920.0f, 1080.0f); // Sensible default
			UE_LOG(LogWowFrame, Warning, TEXT("Viewport size not available yet, defaulting to %.0fx%.0f"), ViewportSize.X, ViewportSize.Y);
		}

		// UMG applies its own DPI scaling curve (Project Settings → Engine → User Interface).
		// At 720p the default curve yields ~0.67, so a widget at pixel 670 renders at
		// 670×0.67 ≈ 450 — nowhere near the bottom. We must divide our scale by the
		// UMG viewport scale so positions come out correct after DPI scaling.
		// Get the effective DPI scale that UMG applies to viewport widgets.
		// UGameViewportClient::GetDPIScale() may return 1.0 even when UMG
		// is applying a scale internally via the DPI curve.
		float ViewportDPIScale = 1.0f;
		if (GEngine && GEngine->GameViewport)
		{
			// Try multiple APIs to find the actual scale
			float Method1 = GEngine->GameViewport->GetDPIScale();

			// The viewport overlay uses SDPIScaler whose scale comes from
			// UUserInterfaceSettings::GetDPIScaleBasedOnSize
			FIntPoint ViewSize((int32)ViewportSize.X, (int32)ViewportSize.Y);
			float Method2 = GetDefault<UUserInterfaceSettings>()->GetDPIScaleBasedOnSize(ViewSize);

			ViewportDPIScale = Method2; // This is what actually gets applied
			if (ViewportDPIScale <= 0.f) ViewportDPIScale = 1.0f;

			UE_LOG(LogWowFrame, Verbose, TEXT("DPI detection: GetDPIScale=%.3f, UISettings.GetDPIScaleBasedOnSize=%.3f, using=%.3f"),
				Method1, Method2, ViewportDPIScale);
		}

		// WoW scales by screen HEIGHT only — UIParent stretches to fill the full
		// viewport width.  This means on a 1920×1080 screen the UI scale is
		// 1080/768 = 1.40625 and UIParent is 1365×768 in WoW-coordinate units.
		// Divide by DPI scale so that WoW-coord → pixel conversion accounts for
		// the additional DPI transform UMG applies.
		RawViewportScale = ViewportSize.Y / WowBaseHeight;
		UIScale = RawViewportScale / ViewportDPIScale;

		// UIParent dimensions in WoW coordinate units (covers the full viewport)
		// UIScale already accounts for DPI, so ViewportSize / UIScale gives correct WoW coords.
		float UIParentW = ViewportSize.X / (ViewportSize.Y / WowBaseHeight); // Use raw viewport ratio
		float UIParentH = WowBaseHeight;

		UE_LOG(LogWowFrame, Verbose, TEXT("UI Scale: Viewport (%.0fx%.0f) -> UIParent %.1fx%.1f, scale %.3f"),
			ViewportSize.X, ViewportSize.Y, UIParentW, UIParentH, UIScale);

		// Initialize UIParent as a virtual frame that represents the screen
		// UIParent doesn't get a widget - it's just a coordinate reference point
		FWowFrameDef UIParentDef;
		UIParentDef.Name = TEXT("UIParent");
		UIParentDef.Type = EWowFrameType::Frame;
		UIParentDef.Width = UIParentW;   // Full viewport width in WoW units
		UIParentDef.Height = UIParentH;  // Always 768 WoW units tall
		UIParentDef.bVirtual = true; // Don't create a widget for this
		UIParentDef.Strata = EWowFrameStrata::MEDIUM;
		UIParentDef.FrameLevel = 0;

		// Register UIParent as a virtual frame and store its rect
		RegisterTemplate(TEXT("UIParent"), UIParentDef);

		// Store the rect so anchor lookups use the correct full-screen dimensions
		FrameRects.Add(TEXT("UIParent"), FFrameRect(0.0f, 0.0f, UIParentW, UIParentH));

		// Create a handle for UIParent but without a widget
		int64 UIParentHandle = NextHandle++;
		FFrameEntry UIParentEntry;
		UIParentEntry.Def = UIParentDef;
		UIParentEntry.Widget = nullptr; // No widget for virtual frames
		UIParentEntry.ParentHandle = -1;

		Frames.Add(UIParentHandle, MoveTemp(UIParentEntry));
		NameToHandle.Add(TEXT("UIParent"), UIParentHandle);
		UpdateInterfaceScale();

		// Check DPI / application scale — on Retina displays, Slate operates
		// in physical pixels while GetViewportSize returns logical pixels.
		float DPIScale = 1.0f;
		if (GEngine && GEngine->GameViewport && GEngine->GameViewport->GetWindow())
		{
			DPIScale = GEngine->GameViewport->GetWindow()->GetNativeWindow()->GetDPIScaleFactor();
		}

		UE_LOG(LogWowFrame, Verbose, TEXT("Initialized UIParent virtual frame (%.1fx%.1f WoW coordinates, viewport %.0fx%.0f, UIScale %.3f, DPIScale=%.3f, viewportDPI=%.3f)"),
			UIParentW, UIParentH, ViewportSize.X, ViewportSize.Y, UIScale, DPIScale, ViewportDPIScale);
	}

	// Register built-in virtual templates that WoW defines in Lua but not in XML.
	// These templates are referenced by inherits="..." but their Frame definitions
	// aren't in the MPQ's XML files (they're defined implicitly by FrameXML Lua code).
	{
		// FadingFrame template — used by ZoneTextFrame, SubZoneTextFrame etc.
		// Frames inheriting this should start hidden; OnUpdate runs FadingFrame_OnUpdate.
		FWowFrameDef FadingFrameDef;
		FadingFrameDef.Name = TEXT("FadingFrame");
		FadingFrameDef.Type = EWowFrameType::Frame;
		FadingFrameDef.bVirtual = true;
		FadingFrameDef.bHidden = true;
		FadingFrameDef.Width = 128.0f;
		FadingFrameDef.Height = 128.0f;
		FWowScriptHandler FadingOnLoad;
		FadingOnLoad.Event = TEXT("OnLoad");
		FadingOnLoad.Code = TEXT("FadingFrame_OnLoad(self);");
		FadingFrameDef.Scripts.Add(FadingOnLoad);
		FWowScriptHandler FadingOnUpdate;
		FadingOnUpdate.Event = TEXT("OnUpdate");
		FadingOnUpdate.Code = TEXT("FadingFrame_OnUpdate(self, elapsed);");
		FadingFrameDef.Scripts.Add(FadingOnUpdate);
		RegisterTemplate(TEXT("FadingFrame"), FadingFrameDef);
	}

	UE_LOG(LogWowFrame, Verbose, TEXT("Frame manager initialized - WoW anchor positioning system ready"));
}

void FWowFrameManager::RegisterTemplate(const FString& Name, const FWowFrameDef& Def)
{
	Templates.Add(Name, Def);
	UE_LOG(LogWowFrame, Verbose, TEXT("Registered template: %s"), *Name);
}

int64 FWowFrameManager::FindFrame(const FString& Name) const
{
	const int64* Handle = NameToHandle.Find(Name);
	return Handle ? *Handle : -1;
}

FString FWowFrameManager::GetFrameName(int64 Handle) const
{
	const FFrameEntry* Entry = Frames.Find(Handle);
	return Entry ? Entry->Def.Name : FString();
}

const FWowFrameDef* FWowFrameManager::GetFrameDef(int64 Handle) const
{
	const FFrameEntry* Entry = Frames.Find(Handle);
	return Entry ? &Entry->Def : nullptr;
}

void FWowFrameManager::SetFrameVisible(int64 Handle, bool bVisible)
{
    if (!bVisible && DraggingColorSelect >= 0)
        for (int64 Parent = DraggingColorSelect; Parent >= 0; Parent = GetParentHandle(Parent))
            if (Parent == Handle) { DraggingColorSelect = -1; break; }
	if(!bVisible && MovingFrame>=0)
		for(int64 Parent=MovingFrame; Parent>=0; Parent=GetParentHandle(Parent))
			if(Parent==Handle) {StopFrameMovement(MovingFrame); break;}
	if(!bVisible && FSlateApplication::IsInitialized())
	{
		for(const auto& Edit:EditBoxWidgets) if(Edit.Value.IsValid() && HasEditFocus(Edit.Key))
		{
			for(int64 Parent=Edit.Key; Parent>=0; Parent=GetParentHandle(Parent)) if(Parent==Handle) { FSlateApplication::Get().SetAllUserFocusToGameViewport(); break; }
		}
		for(const auto& Edit:MultiLineEditBoxWidgets) if(Edit.Value.IsValid() && Edit.Value->HasEditFocus())
			for(int64 Parent=Edit.Key;Parent>=0;Parent=GetParentHandle(Parent)) if(Parent==Handle) { FSlateApplication::Get().SetAllUserFocusToGameViewport(); break; }
	}
	FFrameEntry* Entry = Frames.Find(Handle);
	if (!Entry) return;
    if (!bVisible)
        if (auto* Tooltip = TooltipStates.Find(Handle))
        {
            Tooltip->IndexedItem.Reset();
            Tooltip->OwnerHandle = -1;
        }
	if(Entry->Def.bHidden==!bVisible) return;
	TArray<int64> Descendants={Handle};
	for(int32 I=0; I<Descendants.Num(); ++I)
        Descendants.Append(GetChildHandles(Descendants[I]));
	TMap<int64,bool> WasDrawn;
	for(const int64 Child:Descendants) WasDrawn.Add(Child,IsFrameHierarchyShown(Child));
	Entry->Def.bHidden = !bVisible;
	// Hidden branches are measured lazily; showing one must refresh its slots.
	FrameRects.Reset(); bLayoutDirty=true;

	for(const int64 Child:Descendants) UpdateFrameVisibility(Child);
    if (!bVisible && !TooltipStates.IsEmpty())
    {
        // A map tooltip can be a child of the panel that owns it. Hiding the
        // parent must also clear the tip's own shown flag before the next open.
        // OnHide may reassign another tooltip, so recheck each owner outside the map iteration.
        TArray<int64, TInlineAllocator<4>> Owned;
        for (const auto& Pair : TooltipStates)
            if (WasDrawn.FindRef(Pair.Value.OwnerHandle) && IsFrameVisible(Pair.Key))
                Owned.Add(Pair.Key);
        for (const int64 Tip : Owned)
        {
            const auto* State = TooltipStates.Find(Tip);
            if (State && WasDrawn.FindRef(State->OwnerHandle) && !IsFrameHierarchyShown(State->OwnerHandle))
                SetFrameVisible(Tip, false);
        }
    }
	if(EventSystem) for(const int64 Child:Descendants)
	{
		const bool Drawn=IsFrameHierarchyShown(Child);
		if(Drawn!=WasDrawn[Child]) EventSystem->RunFrameScript(Child,Drawn?TEXT("OnShow"):TEXT("OnHide"));
	}
}

bool FWowFrameManager::IsFrameVisible(int64 Handle) const
{
	const FFrameEntry* Entry = Frames.Find(Handle);
	return Entry ? !Entry->Def.bHidden : false;
}

FWowFrameDef* FWowFrameManager::GetMutableFrameDef(int64 Handle)
{
	FFrameEntry* Entry = Frames.Find(Handle);
	return Entry ? &Entry->Def : nullptr;
}

bool FWowFrameManager::ReparentFrame(int64 Handle,int64 ParentHandle)
{
    auto* Entry=Frames.Find(Handle); if(!Entry || Handle==ParentHandle) return false;
    for(int64 Ancestor=ParentHandle;Ancestor>=0;Ancestor=GetParentHandle(Ancestor)) if(Ancestor==Handle) return false;
    if(Entry->ParentHandle==ParentHandle) return true;
    auto* Canvas=ParentHandle<0?RootCanvas.Get():Cast<UCanvasPanel>(GetWidgetForHandle(ParentHandle));
    if(!Canvas && ParentHandle==FindFrame(TEXT("UIParent"))) Canvas=RootCanvas.Get();
    if(!Canvas || !Entry->Widget.IsValid()) return false;
    if (FrameAboveNativeWindows == Handle) FrameAboveNativeWindows = -1;
    Entry->Widget->RemoveFromParent(); auto* Slot=Canvas->AddChildToCanvas(Entry->Widget.Get());
    if(Slot) Slot->SetZOrder(GetFrameSlotOrder(Entry->Def,ParentHandle,Entry->Def.FrameLevel));
    if(auto* OldParent=Frames.Find(Entry->ParentHandle)) OldParent->Children.Remove(Handle);
    if(auto* NewParent=Frames.Find(ParentHandle)) NewParent->Children.AddUnique(Handle);
    Entry->ParentHandle=ParentHandle; Entry->Def.Parent=ParentHandle<0?FString():GetFrameName(ParentHandle);
    if(const auto* Parent=Frames.Find(ParentHandle))
    {
        if(Entry->Def.FrameLevel<=Parent->Def.FrameLevel) SetFrameLevel(Handle,Parent->Def.FrameLevel+1);
        if(Entry->Def.Strata<Parent->Def.Strata) SetFrameStrata(Handle,Parent->Def.Strata);
    }
    FrameRects.Reset(); bLayoutDirty=true; ApplyAnchors(Entry->Widget.Get(),Entry->Def); return true;
}

bool FWowFrameManager::PlaceFrameAboveNativeWindows(int64 Handle, UCanvasPanel& Canvas)
{
    auto* Widget = GetWidgetForHandle(Handle);
    if (!Widget || GetParentHandle(Handle) != FindFrame(TEXT("UIParent")) || Handle < 0) return false;
    if (FrameAboveNativeWindows == Handle && Widget->GetParent() == &Canvas) return true;
    if (FrameAboveNativeWindows >= 0 && FrameAboveNativeWindows != Handle) return false;

    const auto* OldSlot = Cast<UCanvasPanelSlot>(Widget->Slot);
    if (!OldSlot) return false;
    const auto Layout = OldSlot->GetLayout();
    const int32 Order = OldSlot->GetZOrder();
    Widget->RemoveFromParent();
    auto* NewSlot = Canvas.AddChildToCanvas(Widget);
    NewSlot->SetLayout(Layout);
    NewSlot->SetZOrder(Order);
    FrameAboveNativeWindows = Handle;
    ApplyAnchors(Widget, *GetFrameDef(Handle));
    return true;
}

bool FWowFrameManager::IsPointerOverFrameAboveNativeWindows(float ScreenX, float ScreenY) const
{
    if (FrameAboveNativeWindows < 0) return false;
    for (int64 Handle = HitTestFrames(ScreenX, ScreenY); Handle >= 0; Handle = GetParentHandle(Handle))
        if (Handle == FrameAboveNativeWindows) return true;
    return false;
}

TConstArrayView<FString> FWowFrameManager::GetRegionNames(int64 OwnerHandle) const
{
    const FFrameEntry* Owner = Frames.Find(OwnerHandle);
    return Owner ? TConstArrayView<FString>(Owner->Regions) : TConstArrayView<FString>();
}

FString FWowFrameManager::AllocateAnonymousRegionName()
{
    FString Name;
    do
    {
        Name = FString::Printf(TEXT("__WowRegion_%lld"), NextAnonymousRegion++);
    }
    while (NamedTextureWidgets.Contains(Name) || NamedFontStringWidgets.Contains(Name));
    return Name;
}

void FWowFrameManager::TrackRegion(const FString& Name, int64 OwnerHandle)
{
    if (const int64* Previous = RegionParentHandles.Find(Name))
    {
        if (*Previous == OwnerHandle) return;
        if (auto* Owner = Frames.Find(*Previous)) Owner->Regions.RemoveSingle(Name);
    }

    if (auto* Owner = Frames.Find(OwnerHandle))
    {
        Owner->Regions.Add(Name);
        RegionParentHandles.Add(Name, OwnerHandle);
    }
    else
    {
        RegionParentHandles.Remove(Name);
    }
}

bool FWowFrameManager::ReparentRegion(const FString& Name,int64 ParentHandle)
{
    auto* Canvas=Cast<UCanvasPanel>(GetWidgetForHandle(ParentHandle));
    if(!Canvas && ParentHandle==FindFrame(TEXT("UIParent"))) Canvas=RootCanvas.Get();
    UWidget* Widget=GetNamedFontString(Name); if(!Widget) Widget=GetNamedTexture(Name);
    if(!Canvas || !Widget) return false;
    if(Widget->GetParent()!=Canvas)
    {
        const auto* Previous=Cast<UCanvasPanelSlot>(Widget->Slot); const int32 Z=Previous?Previous->GetZOrder():10;
        Widget->RemoveFromParent(); if(auto* Slot=Canvas->AddChildToCanvas(Widget)) Slot->SetZOrder(Z);
    }
    const FString Owner = GetFrameName(ParentHandle);
    RegionOwners.Add(Name, Owner);
    if (auto* Layout = FindRegionLayout(Widget))
    {
        if (Layout->StatusBarHandle >= 0 && Layout->StatusBarHandle != ParentHandle)
        {
            auto& State = StatusBarTextures.FindChecked(Layout->StatusBarHandle);
            if (EventSystem) EventSystem->ReleaseStatusBarTextureObject(Name, false);
            State.Region.Reset();
            State.ExplicitPath = FString();
            Layout->StatusBarHandle = -1;
        }
        Layout->Owner = Owner;
    }
    TrackRegion(Name, ParentHandle);
    if (EventSystem) EventSystem->SetRegionObjectParent(Name, ParentHandle);
    FrameRects.Reset(); bLayoutDirty=true; return true;
}

void FWowFrameManager::RegisterFontStringTemplate(const FWowFontStringElement& Definition)
{
	if (!Definition.Name.IsEmpty())
	{
		FWowFontStringElement Resolved = Definition;
		ResolveFontStringTemplate(Resolved);
		FontStringTemplates.Add(Definition.Name, MoveTemp(Resolved));
	}
}

void FWowFrameManager::ResolveFontStringTemplate(FWowFontStringElement& Region) const
{
	const FWowFontStringElement* Base = FontStringTemplates.Find(Region.Inherits);
	if (!Base) return;

	// Region templates can override a named font object and supply layout defaults.
	// Keep the underlying font object for SetFontObject and apply the region overrides last.
	Region.Inherits = Base->Inherits;
	if (!Region.bHasJustifyH && Base->bHasJustifyH) { Region.JustifyH = Base->JustifyH; Region.bHasJustifyH = true; }
	if (!Region.bHasJustifyV && Base->bHasJustifyV) { Region.JustifyV = Base->JustifyV; Region.bHasJustifyV = true; }
	if (!Region.bHasColor && Base->bHasColor) { Region.Color = Base->Color; Region.bHasColor = true; }
	if (!Region.bHasWidth && Base->bHasWidth) { Region.Width = Base->Width; Region.bHasWidth = true; }
	if (!Region.bHasHeight && Base->bHasHeight) { Region.Height = Base->Height; Region.bHasHeight = true; }
	if (!Region.bHasHidden && Base->bHasHidden) { Region.bHidden = Base->bHidden; Region.bHasHidden = true; }
	if (Region.Text.IsEmpty()) Region.Text = Base->Text;
	if (Region.FontHeight <= 0) Region.FontHeight = Base->FontHeight;
	if (Region.FontFlags.IsEmpty()) Region.FontFlags = Base->FontFlags;
	if (Region.Anchors.IsEmpty()) Region.Anchors = Base->Anchors;
}

FString FWowFrameManager::CreateFontStringRegion(int64 Parent,const FString& Name,const FString& Inherits)
{
    auto* Canvas=Cast<UCanvasPanel>(GetWidgetForHandle(Parent)); if(!Canvas && Parent==FindFrame(TEXT("UIParent"))) Canvas=RootCanvas.Get();
    if(!Canvas) return {};
    FString Key = Name.IsEmpty() ? AllocateAnonymousRegionName() : Name;
    Key.ReplaceInline(TEXT("$parent"), *GetFrameName(Parent));
    FWowFrameDef Def; Def.Name=GetFrameName(Parent); const auto Rect=GetLayoutRect(Parent); Def.Width=Rect.Z; Def.Height=Rect.W;
    FWowLayer Layer; Layer.Level=EWowDrawLayer::OVERLAY;
    FWowFontStringElement Text; Text.Name=Key; Text.Inherits=Inherits; Text.bAnonymous=Name.IsEmpty();
    ResolveFontStringTemplate(Text);
    for (auto& Anchor : Text.Anchors) Anchor.RelativeTo.ReplaceInline(TEXT("$parent"), *Def.Name);
    Layer.FontStrings.Add(Text); Def.Layers.Add(Layer);
    CreateLayerContent(Canvas,Def,Parent);
    if (Text.Anchors.IsEmpty()) SetRegionPoint(Key,FWowAnchor(),true);
    return Key;
}

FString FWowFrameManager::CreateTextureRegion(int64 Parent,const FString& Name,const FString& LayerName,const FString& Inherits)
{
    auto* Canvas=Cast<UCanvasPanel>(GetWidgetForHandle(Parent)); if(!Canvas && Parent==FindFrame(TEXT("UIParent"))) Canvas=RootCanvas.Get();
    if(!Canvas) return {};
    FString Key=Name; Key.ReplaceInline(TEXT("$parent"),*GetFrameName(Parent));
    if(Key.IsEmpty()) Key = AllocateAnonymousRegionName();
    FWowFrameDef Def; Def.Name=GetFrameName(Parent); const auto Rect=GetLayoutRect(Parent); Def.Width=Rect.Z; Def.Height=Rect.W;
    FWowLayer Layer; Layer.Level=LayerName==TEXT("BACKGROUND")?EWowDrawLayer::BACKGROUND:LayerName==TEXT("BORDER")?EWowDrawLayer::BORDER:LayerName==TEXT("OVERLAY")?EWowDrawLayer::OVERLAY:LayerName==TEXT("HIGHLIGHT")?EWowDrawLayer::HIGHLIGHT:EWowDrawLayer::ARTWORK;
    FWowTextureElement Texture; Texture.Name=Key; Texture.Inherits=Inherits; Texture.bAnonymous=Name.IsEmpty();
    Texture=ResolveTexture(Texture);
    for(auto& Anchor:Texture.Anchors) Anchor.RelativeTo.ReplaceInline(TEXT("$parent"),*Def.Name);
    Layer.Textures.Add(Texture); Def.Layers.Add(Layer); CreateLayerContent(Canvas,Def,Parent);
    if(Texture.Anchors.IsEmpty() && !Texture.bSetAllPoints) SetRegionPoint(Key,FWowAnchor(),true);
    return Key;
}

void FWowFrameManager::SetFrameSize(int64 Handle, float W, float H)
{
	if(!FMath::IsFinite(W) || !FMath::IsFinite(H) || W<0 || H<0) return;
	FFrameEntry* Entry = Frames.Find(Handle);
	if (!Entry) return;

	if (Entry->Def.Name.Contains(TEXT("MainMenu")))
	{
		UE_LOG(LogWowFrame, Verbose, TEXT("SetFrameSize %s: %.0fx%.0f -> %.0fx%.0f (anchors=%d)"),
			*Entry->Def.Name, Entry->Def.Width, Entry->Def.Height, W, H, Entry->Def.Anchors.Num());
	}

	if (FMath::IsNearlyEqual(Entry->Def.Width, W) && FMath::IsNearlyEqual(Entry->Def.Height, H)) return;
    static const FString SizeChanged = TEXT("OnSizeChanged");
    const bool bNotifySize = Entry->Widget.IsValid() && EventSystem && EventSystem->HasFrameScript(Handle, SizeChanged);
    const FVector4 Before = bNotifySize ? GetLayoutRect(Handle) : FVector4(0, 0, 0, 0);
	bLayoutDirty = true;
	Entry->Def.Width = W;
	Entry->Def.Height = H;

	// Clear cached frame rect for this frame and ALL descendants.
	// When a parent moves/resizes, all child absolute positions become stale.
	InvalidateFrameRectsRecursive(Handle);

	if (Entry->Widget.IsValid())
	{
		// Re-apply anchors to recalculate position with new size
		ApplyAnchors(Entry->Widget.Get(), Entry->Def);
	}

    if (bNotifySize)
    {
        const FVector4 After = GetLayoutRect(Handle);
        if (!FMath::IsNearlyEqual(Before.Z, After.Z) || !FMath::IsNearlyEqual(Before.W, After.W))
        {
            // Opposite anchors can supply a dimension independently of its requested size.
            const float Scale = FMath::Max(GetEffectiveFrameScale(Handle), UE_SMALL_NUMBER);
            EventSystem->RunFrameScript(Handle, SizeChanged, {
                FString::Printf(TEXT("%.17g"), After.Z / Scale),
                FString::Printf(TEXT("%.17g"), After.W / Scale),
            });
        }
    }
}

void FWowFrameManager::SetFrameAnchors(int64 Handle, const TArray<FWowAnchor>& NewAnchors)
{
	if(NewAnchors.ContainsByPredicate([](const FWowAnchor& A) { return !FMath::IsFinite(A.OffsetX) || !FMath::IsFinite(A.OffsetY); })) return;
	FFrameEntry* Entry = Frames.Find(Handle);
	if (!Entry) return;
	if (!Entry->Def.bSetAllPoints && Entry->Def.Anchors.Num() == NewAnchors.Num())
	{
		bool bSame = true;
		for (int32 I = 0; I < NewAnchors.Num(); ++I)
		{
			const auto& A = Entry->Def.Anchors[I]; const auto& B = NewAnchors[I];
			bSame &= A.Point == B.Point && A.RelativePoint == B.RelativePoint && A.RelativeTo == B.RelativeTo
				&& FMath::IsNearlyEqual(A.OffsetX, B.OffsetX) && FMath::IsNearlyEqual(A.OffsetY, B.OffsetY);
		}
		if (bSame) return;
	}

	Entry->Def.Anchors = NewAnchors;
    bStatusBarAnchorTargetsDirty = true;
	bLayoutDirty = true;
	Entry->Def.bSetAllPoints = false;

	// Clear cached frame rect for this frame and ALL descendants.
	InvalidateFrameRectsRecursive(Handle);

	if (Entry->Widget.IsValid())
	{
		ApplyAnchors(Entry->Widget.Get(), Entry->Def);
	}
}

void FWowFrameManager::ClearFrameAnchors(int64 Handle)
{
	// Clearing anchors must discard the old measured rectangle too; otherwise
	// a subsequent layout save can persist a position the frame no longer has.
	SetFrameAnchors(Handle,{});
}

void FWowFrameManager::SetFrameAlpha(int64 Handle, float Alpha)
{
	FFrameEntry* Entry = Frames.Find(Handle);
	if (!Entry) return;

	if (Entry->Widget.IsValid())
	{
		Entry->Widget->SetRenderOpacity(FMath::Clamp(Alpha,0.f,1.f));
	}
}

void FWowFrameManager::SetFrameStrata(int64 Handle, EWowFrameStrata Strata)
{
	FFrameEntry* Entry = Frames.Find(Handle);
	if (!Entry) return;

	if (Entry->Def.Strata == Strata) return;
	Entry->Def.Strata = Strata;
	UpdateFrameSlotOrder(Handle, *Entry, Entry->Def.FrameLevel);
	for (const int64 Child : Entry->Children)
	{
		const auto& ChildEntry = Frames[Child];
		UpdateFrameSlotOrder(Child, ChildEntry, ChildEntry.Def.FrameLevel);
	}
	bLayoutDirty = true;
}

void FWowFrameManager::SetFrameLevel(int64 Handle, int32 Level)
{
	FFrameEntry* Entry = Frames.Find(Handle);
	if (!Entry) return;
	const int32 Delta=Level-Entry->Def.FrameLevel; if(!Delta) return;
	TArray<int64> Descendants={Handle};
	for(int32 I=0;I<Descendants.Num();++I) Descendants.Append(GetChildHandles(Descendants[I]));
	for(const int64 Child:Descendants)
	{
		auto& E=Frames[Child]; E.Def.FrameLevel=FMath::Max(0,E.Def.FrameLevel+Delta);
		UpdateFrameSlotOrder(Child, E, E.Def.FrameLevel);
	}
	bLayoutDirty = true;
}

int64 FWowFrameManager::GetParentHandle(int64 Handle) const
{
	const FFrameEntry* Entry = Frames.Find(Handle);
	return Entry ? Entry->ParentHandle : -1;
}

TArray<int64> FWowFrameManager::GetChildHandles(int64 Handle) const
{
    if(const auto* E=Frames.Find(Handle)) return E->Children;
	TArray<int64> Children;
	for (const auto& Pair : Frames)
	{
		if (Pair.Value.ParentHandle == Handle)
		{
			Children.Add(Pair.Key);
		}
	}
	return Children;
}

UWidget* FWowFrameManager::GetWidgetForHandle(int64 Handle) const
{
	const FFrameEntry* Entry = Frames.Find(Handle);
	return Entry && Entry->Widget.IsValid() ? Entry->Widget.Get() : nullptr;
}

UButton* FWowFrameManager::GetButtonWidget(int64 Handle) const
{
	const TWeakObjectPtr<UButton>* Found = ButtonWidgets.Find(Handle);
	return (Found && Found->IsValid()) ? Found->Get() : nullptr;
}

UEditableTextBox* FWowFrameManager::GetEditBoxWidget(int64 Handle) const
{
	const TWeakObjectPtr<UEditableTextBox>* Found = EditBoxWidgets.Find(Handle);
	return (Found && Found->IsValid()) ? Found->Get() : nullptr;
}

USlider* FWowFrameManager::GetSliderWidget(int64 Handle) const
{
	const TWeakObjectPtr<USlider>* Found = SliderWidgets.Find(Handle);
	return (Found && Found->IsValid()) ? Found->Get() : nullptr;
}

UWowMultiLineEditBox* FWowFrameManager::GetMultiLineEditBoxWidget(int64 Handle) const
{
    const auto* Found=MultiLineEditBoxWidgets.Find(Handle); return Found?Found->Get():nullptr;
}

UTextBlock* FWowFrameManager::GetPrimaryTextWidget(int64 Handle) const
{
	const TWeakObjectPtr<UTextBlock>* Found = PrimaryTextWidgets.Find(Handle);
	return (Found && Found->IsValid()) ? Found->Get() : nullptr;
}

UTextBlock* FWowFrameManager::GetNamedFontString(const FString& Name) const
{
	const TWeakObjectPtr<UTextBlock>* Found = NamedFontStringWidgets.Find(Name);
	return (Found && Found->IsValid()) ? Found->Get() : nullptr;
}

void FWowFrameManager::SetFrameMouseEnabled(int64 Handle, bool bEnabled)
{
	if (FFrameEntry* Entry = Frames.Find(Handle))
	{
		Entry->bMouseEnabled = bEnabled;
        Entry->Def.bEnableMouse=bEnabled; Entry->Def.bHasEnableMouse=true;
	}
}

void FWowFrameManager::SetFrameKeyboardEnabled(int64 Handle, bool bEnabled)
{
	if (FFrameEntry* Entry = Frames.Find(Handle))
	{
		Entry->bKeyboardEnabled = bEnabled;
	}
}

bool FWowFrameManager::DispatchKeyboard(const FString& Key,bool bDown)
{
    const int64 Best = FindKeyboardReceiver(bDown);
    return Best>=0 && EventSystem->RunFrameScript(Best,bDown?TEXT("OnKeyDown"):TEXT("OnKeyUp"),{Key});
}

bool FWowFrameManager::HasKeyDownReceiver() const
{
    return FindKeyboardReceiver(true) >= 0;
}

int64 FWowFrameManager::FindKeyboardReceiver(bool bDown) const
{
    if(!EventSystem) return -1;
    int64 Best=-1; int32 BestZ=MIN_int32;
    for(const auto& Pair:Frames)
    {
        const auto& E=Pair.Value; if(!E.bKeyboardEnabled || E.Def.Type==EWowFrameType::EditBox || !IsFrameDrawn(Pair.Key)) continue;
        if(!EventSystem->HasFrameScript(Pair.Key,bDown?TEXT("OnKeyDown"):TEXT("OnKeyUp"))) continue;
        const int32 Z=int32(E.Def.Strata)*1000+E.Def.FrameLevel;
        if(Z>BestZ || (Z==BestZ && Pair.Key>Best)) { Best=Pair.Key; BestZ=Z; }
    }
    return Best;
}

void FWowFrameManager::SetFrameMouseWheelEnabled(int64 Handle, bool bEnabled)
{
	if (FFrameEntry* Entry = Frames.Find(Handle))
	{
		Entry->bMouseWheelEnabled = bEnabled;
	}
}

void FWowFrameManager::SetFrameRegisteredClicks(int64 Handle, const TArray<FString>& ClickTypes)
{
	if (FFrameEntry* Entry = Frames.Find(Handle))
	{
		Entry->bHasExplicitClickRegistration = true;
		Entry->RegisteredClicks.Reset();

		for (const FString& ClickType : ClickTypes)
		{
			const FString Normalized = NormalizeClickRegistrationToken(ClickType);
			if (!Normalized.IsEmpty())
			{
				Entry->RegisteredClicks.Add(Normalized);
			}
		}
	}
}

bool FWowFrameManager::IsFrameMouseEnabled(int64 Handle) const
{
	const FFrameEntry* Entry = Frames.Find(Handle);
    return Entry && (Entry->bMouseEnabled || (!Entry->Def.bHasEnableMouse && EventSystem && (EventSystem->HasFrameScript(Handle,TEXT("OnEnter")) || EventSystem->HasFrameScript(Handle,TEXT("OnLeave")))));
}

bool FWowFrameManager::IsFrameKeyboardEnabled(int64 Handle) const
{
	const FFrameEntry* Entry = Frames.Find(Handle);
	return Entry ? Entry->bKeyboardEnabled : false;
}

bool FWowFrameManager::IsFrameMouseWheelEnabled(int64 Handle) const
{
	const FFrameEntry* Entry = Frames.Find(Handle);
	return Entry ? Entry->bMouseWheelEnabled : false;
}

bool FWowFrameManager::IsFrameClickRegistered(int64 Handle, const FString& Button, bool bMouseDown) const
{
	const FFrameEntry* Entry = Frames.Find(Handle);
	if (!Entry)
	{
		return false;
	}

	if (Entry->bHasExplicitClickRegistration)
	{
		return HasRegisteredClickToken(Entry->RegisteredClicks, Button, bMouseDown);
	}

	return UsesDefaultButtonClickRegistration(Entry->Def, Button, bMouseDown);
}

// ── Template Inheritance ──────────────────────────────────────────────────────

void FWowFrameManager::MergeTemplate(FWowFrameDef& Target, const FWowFrameDef& Template)
{
	// Type — template sets the base type if target doesn't override
	// (typically the inheriting frame specifies its own type, so only fallback)

	// Size — use template size if target doesn't specify
	if (Target.Scale == 1.f) Target.Scale = Template.Scale;
    if(Target.ModelScale==1.f) Target.ModelScale=Template.ModelScale;
    if(Target.ModelFile.IsEmpty()) Target.ModelFile=Template.ModelFile;
	if (Target.Width == 0.f && Template.Width > 0.f) Target.Width = Template.Width;
	if (Target.Height == 0.f && Template.Height > 0.f) Target.Height = Template.Height;
    if(Target.MessageDuration<0) Target.MessageDuration=Template.MessageDuration; if(Target.MessageFade<0) Target.MessageFade=Template.MessageFade;
    if(Target.MessageFading<0) Target.MessageFading=Template.MessageFading; if(Target.MessageInsertMode.IsEmpty()) Target.MessageInsertMode=Template.MessageInsertMode;
    if(Target.MessageFont.IsEmpty()) Target.MessageFont=Template.MessageFont; if(Target.MessageJustifyH.IsEmpty()) Target.MessageJustifyH=Template.MessageJustifyH;
    if(Target.MessageIndented<0) Target.MessageIndented=Template.MessageIndented;
    if(Target.MessageNonSpaceWrap<0) Target.MessageNonSpaceWrap=Template.MessageNonSpaceWrap;

	// Strata/level — use template if target is at default
	if (Target.Strata == EWowFrameStrata::MEDIUM && Template.Strata != EWowFrameStrata::MEDIUM)
		Target.Strata = Template.Strata;
	if (Target.FrameLevel == 0 && Template.FrameLevel != 0)
		Target.FrameLevel = Template.FrameLevel;

	if (!Target.bHiddenSpecified && !Target.bHidden)
	{
		Target.bHidden = Template.bHidden;
		Target.bHiddenSpecified = Template.bHiddenSpecified;
	}
	if (Target.ParentKey.IsEmpty()) Target.ParentKey = Template.ParentKey;
	if (Target.Parent.IsEmpty()) Target.Parent = Template.Parent;

	// EnableMouse / EnableKeyboard — inherit from template
    if(!Target.bHasEnableMouse && Template.bHasEnableMouse) {Target.bEnableMouse=Template.bEnableMouse; Target.bHasEnableMouse=true;}
	Target.bMovable|=Template.bMovable; Target.bResizable|=Template.bResizable; Target.bClampedToScreen|=Template.bClampedToScreen;
	if(!Target.bDontSavePositionSpecified && !Target.bDontSavePosition)
	{
		Target.bDontSavePosition=Template.bDontSavePosition;
		Target.bDontSavePositionSpecified=Template.bDontSavePositionSpecified;
	}
	Target.bMotionScriptsWhileDisabled|=Template.bMotionScriptsWhileDisabled;
	if(Target.HitInsets.Equals(FVector4(0,0,0,0))) Target.HitInsets=Template.HitInsets;
	if (Template.bEnableKeyboard && !Target.bEnableKeyboard) Target.bEnableKeyboard = true;

	// SetAllPoints
	if (Template.bSetAllPoints && !Target.bSetAllPoints) Target.bSetAllPoints = Template.bSetAllPoints;

	// Anchors — template anchors are used if target has none
	if (Target.Anchors.IsEmpty() && !Template.Anchors.IsEmpty())
	{
		Target.Anchors = Template.Anchors;
	}

	// Layers — merge: template layers first, then target layers (target overrides by draw layer level)
	for (const FWowLayer& TplLayer : Template.Layers)
	{
		bool bFound = false;
		for (FWowLayer& TargetLayer : Target.Layers)
		{
			if (TargetLayer.Level == TplLayer.Level)
			{
				// Target already has this layer — prepend template textures/fontstrings
				TArray<FWowTextureElement> Merged = TplLayer.Textures;
				Merged.Append(TargetLayer.Textures);
				TargetLayer.Textures = MoveTemp(Merged);

				TArray<FWowFontStringElement> MergedFS = TplLayer.FontStrings;
				MergedFS.Append(TargetLayer.FontStrings);
				TargetLayer.FontStrings = MoveTemp(MergedFS);
				bFound = true;
				break;
			}
		}
		if (!bFound)
		{
			Target.Layers.Add(TplLayer);
		}
	}

	// Scripts — concatenate: template scripts run first
	TArray<FWowScriptHandler> MergedScripts = Template.Scripts;
	MergedScripts.Append(Target.Scripts);
	Target.Scripts = MoveTemp(MergedScripts);

	for (const FString& NamedObject : Template.NamedObjectGlobals)
	{
		Target.NamedObjectGlobals.AddUnique(NamedObject);
	}
    TArray<FWowAnimationDef> MergedAnimations=Template.Animations;
    for(const auto& Animation:Target.Animations)
    {
        MergedAnimations.RemoveAll([&](const auto& Base){return (!Animation.ParentKey.IsEmpty() && Animation.ParentKey==Base.ParentKey) || (!Animation.Name.IsEmpty() && Animation.Name==Base.Name);});
        MergedAnimations.Add(Animation);
    }
    Target.Animations=MoveTemp(MergedAnimations);

	// Children — template children are prepended
	TArray<FWowFrameDef> MergedChildren = Template.Children;
	MergedChildren.Append(Target.Children);
	Target.Children = MoveTemp(MergedChildren);

	// Backdrop — use template if target doesn't have one
	if (!Target.Backdrop.IsSet() && Template.Backdrop.IsSet())
	{
		Target.Backdrop = Template.Backdrop;
	}

	// Type-specific properties — use template values if target is empty
	if (Target.ButtonText.IsEmpty()) Target.ButtonText = Template.ButtonText;
    if(Target.NormalFont.IsEmpty()) Target.NormalFont=Template.NormalFont;
    if(Target.EditFont.IsEmpty()) Target.EditFont=Template.EditFont;
    if (Target.SimpleHtmlFont.IsEmpty()) Target.SimpleHtmlFont = Template.SimpleHtmlFont;
    if(Target.HighlightFont.IsEmpty()) Target.HighlightFont=Template.HighlightFont;
    if(Target.DisabledFont.IsEmpty()) Target.DisabledFont=Template.DisabledFont;
	Target.bMultiLine|=Template.bMultiLine;
	if(!Target.EditBoxLetters) Target.EditBoxLetters=Template.EditBoxLetters;
	for(const auto& Pair:Template.ButtonTextureRegions) if(!Target.ButtonTextureRegions.Contains(Pair.Key)) Target.ButtonTextureRegions.Add(Pair.Key,Pair.Value);
	if (Target.NormalTexture.IsEmpty()) { Target.NormalTexture = Template.NormalTexture; Target.NormalTextureName = Template.NormalTextureName; Target.NormalTextureParentKey = Template.NormalTextureParentKey; }
	if (Target.PushedTexture.IsEmpty()) { Target.PushedTexture = Template.PushedTexture; Target.PushedTextureName = Template.PushedTextureName; Target.PushedTextureParentKey = Template.PushedTextureParentKey; }
	if (Target.HighlightTexture.IsEmpty()) { Target.HighlightTexture = Template.HighlightTexture; Target.HighlightTextureName = Template.HighlightTextureName; Target.HighlightTextureParentKey = Template.HighlightTextureParentKey; }
	if (Target.DisabledTexture.IsEmpty()) { Target.DisabledTexture = Template.DisabledTexture; Target.DisabledTextureName = Template.DisabledTextureName; Target.DisabledTextureParentKey = Template.DisabledTextureParentKey; }
	if(Target.CheckedTexture.IsEmpty()) Target.CheckedTexture=Template.CheckedTexture;
	if (Target.Orientation.IsEmpty()) Target.Orientation = Template.Orientation;
    if(!(Target.SliderProperties&1) && (Template.SliderProperties&1)) Target.MinValue=Template.MinValue;
    if(!(Target.SliderProperties&2) && (Template.SliderProperties&2)) Target.MaxValue=Template.MaxValue;
    if(!(Target.SliderProperties&4) && (Template.SliderProperties&4)) Target.DefaultValue=Template.DefaultValue;
    if(!(Target.SliderProperties&8) && (Template.SliderProperties&8)) Target.ValueStep=Template.ValueStep;
    Target.SliderProperties|=Template.SliderProperties;
    if (!Target.BarTexture.IsSet()) Target.BarTexture = Template.BarTexture;
    if (!Target.BarDrawLayer.IsSet()) Target.BarDrawLayer = Template.BarDrawLayer;
	if(!Target.BarColor.IsSet()) Target.BarColor=Template.BarColor;
}

// Preserve the XML's registration sequence independently of the layer arrays used for drawing.
static int32 OffsetRegionOrder(FWowFrameDef& Def, int32 FirstOrder)
{
    int32 NextOrder = 0;
    for (const FWowLayer& Layer : Def.Layers)
    {
        for (const auto& Texture : Layer.Textures) NextOrder = FMath::Max(NextOrder, Texture.XmlRegionOrder + 1);
        for (const auto& Text : Layer.FontStrings) NextOrder = FMath::Max(NextOrder, Text.XmlRegionOrder + 1);
    }
    const auto Offset = [&](auto& Region)
    {
        if (Region.XmlRegionOrder == INDEX_NONE) Region.XmlRegionOrder = NextOrder++;
        Region.XmlRegionOrder += FirstOrder;
    };
    for (FWowLayer& Layer : Def.Layers)
    {
        for (auto& Texture : Layer.Textures) Offset(Texture);
        for (auto& Text : Layer.FontStrings) Offset(Text);
    }
    return NextOrder;
}

FWowFrameDef FWowFrameManager::ResolveInherits(const FWowFrameDef& Def) const
{
	FWowFrameDef Resolved = Def;
    if (Def.Inherits.IsEmpty())
    {
        OffsetRegionOrder(Resolved, 0);
        return Resolved;
    }

	// Parse comma-separated template names
	TArray<FString> TemplateNames;
	Def.Inherits.ParseIntoArray(TemplateNames, TEXT(","), true);

    TArray<FWowFrameDef, TInlineAllocator<2>> Sources;
    int32 NextRegionOrder = 0;
	for (FString& TplName : TemplateNames)
	{
		TplName.TrimStartAndEndInline();
		const FWowFrameDef* Tpl = Templates.Find(TplName);
		if (Tpl)
		{
			FWowFrameDef& ResolvedTpl = Sources.Add_GetRef(ResolveInherits(*Tpl));
            NextRegionOrder += OffsetRegionOrder(ResolvedTpl, NextRegionOrder);
			UE_LOG(LogWowFrame, Verbose, TEXT("Applied template '%s' to frame '%s'"), *TplName, *Def.Name);
		}
		else
		{
			UE_LOG(LogWowFrame, Warning, TEXT("Template '%s' not found for frame '%s'"), *TplName, *Def.Name);
		}
	}

    OffsetRegionOrder(Resolved, NextRegionOrder);
    for (const FWowFrameDef& Source : Sources) MergeTemplate(Resolved, Source);

	// Clear the inherits field so we don't re-resolve
	Resolved.Inherits.Empty();

	return Resolved;
}

// ── Anchor Positioning ────────────────────────────────────────────────────────

/** Get the screen position offset of an anchor point on a frame */
FVector2D FWowFrameManager::GetAnchorPointOffset(EWowAnchorPoint Point, float Width, float Height)
{
	switch (Point)
	{
	case EWowAnchorPoint::TOPLEFT:     return FVector2D(0.0f, 0.0f);
	case EWowAnchorPoint::TOP:         return FVector2D(Width * 0.5f, 0.0f);
	case EWowAnchorPoint::TOPRIGHT:    return FVector2D(Width, 0.0f);
	case EWowAnchorPoint::LEFT:        return FVector2D(0.0f, Height * 0.5f);
	case EWowAnchorPoint::CENTER:      return FVector2D(Width * 0.5f, Height * 0.5f);
	case EWowAnchorPoint::RIGHT:       return FVector2D(Width, Height * 0.5f);
	case EWowAnchorPoint::BOTTOMLEFT:  return FVector2D(0.0f, Height);
	case EWowAnchorPoint::BOTTOM:      return FVector2D(Width * 0.5f, Height);
	case EWowAnchorPoint::BOTTOMRIGHT: return FVector2D(Width, Height);
	default: return FVector2D(Width * 0.5f, Height * 0.5f);
	}
}

/** Recursively invalidate cached FrameRects for a frame and all its children */
void FWowFrameManager::InvalidateFrameRectsRecursive(int64 Handle)
{
	const FFrameEntry* Entry = Frames.Find(Handle);
	if (!Entry) return;

	if (!Entry->Def.Name.IsEmpty())
	{
		FrameRects.Remove(Entry->Def.Name);
	}

    for(int64 Child:Entry->Children) InvalidateFrameRectsRecursive(Child);
}

UTextBlock* FWowFrameManager::CreateTextBlock(UObject* Outer)
{
    auto* Text=NewObject<UWowTextBlock>(Outer); Text->InitializeLabel(this,UIScale); RichTextWidgets.Add(Text); return Text;
}

// CSimpleButton::SetFontString in build 12340 anchors a caption without points
// using the normal font. Subsequent visual states replace the style only.
static FWowAnchor DefaultButtonCaptionAnchor(const FWowEventSystem* Events, const FString& NormalFont)
{
    const FString Justification = Events ? Events->GetFontObjectHorizontalJustification(NormalFont) : FString();
    const EWowAnchorPoint Point = Justification == TEXT("LEFT") ? EWowAnchorPoint::LEFT :
        Justification == TEXT("RIGHT") ? EWowAnchorPoint::RIGHT : EWowAnchorPoint::CENTER;
    return {Point, FString(), Point, 0, 0};
}

void FWowFrameManager::CreateLayerContent(UCanvasPanel* Container, const FWowFrameDef& Def, int64 OwnerHandle, bool bStatusBarFill)
{
	if (!Container) return;

	// Resolve effective parent dimensions for element anchoring.
	// Frames with SetAllPoints=true or no explicit size have Width/Height=0 in the def,
	// but their actual size is computed during ApplyAnchors and cached in FrameRects.
	float EffectiveParentW = Def.Width;
	float EffectiveParentH = Def.Height;
	if (EffectiveParentW <= 0.f || EffectiveParentH <= 0.f)
	{
		if (FrameRects.Contains(Def.Name))
		{
			const FFrameRect& Rect = FrameRects[Def.Name];
			if (Rect.W > 0.f) EffectiveParentW = Rect.W;
			if (Rect.H > 0.f) EffectiveParentH = Rect.H;
		}
		if (EffectiveParentW <= 0.f || EffectiveParentH <= 0.f)
		{
            // Lua can create regions before SetSize/SetPoint or reparent them
            // from a hidden, zero-size staging frame. RefreshLayout resolves
            // those regions after the script has supplied their final anchors.
			UE_LOG(LogWowFrame, Verbose, TEXT("CreateLayerContent: %s parent size is deferred until layout (def=%.0fx%.0f rect=%.0fx%.0f)"),
				*Def.Name, Def.Width, Def.Height, EffectiveParentW, EffectiveParentH);
		}
	}

	int32 TotalTextures = 0, TotalFontStrings = 0, NamedTextures = 0;
	for (const FWowLayer& L : Def.Layers) { TotalTextures += L.Textures.Num(); TotalFontStrings += L.FontStrings.Num(); for (const auto& T : L.Textures) { if (!T.Name.IsEmpty()) NamedTextures++; } }
	if (TotalTextures > 0 || TotalFontStrings > 0)
	{
		UE_LOG(LogWowFrame, Verbose, TEXT("CreateLayerContent: %s — %d layers, %d textures (%d named), %d fontstrings, effectiveSize=%.0fx%.0f"),
			*Def.Name, Def.Layers.Num(), TotalTextures, NamedTextures, TotalFontStrings, EffectiveParentW, EffectiveParentH);
	}

	UObject* Outer = Container->GetOuter();
	if (!Outer) Outer = GetTransientPackage();

    struct FCreatedRegion
    {
        int32 Order;
        FString Name;
    };
    TArray<FCreatedRegion, TInlineAllocator<8>> CreatedRegions;

	// Layer draw order: BACKGROUND(0), BORDER(1), ARTWORK(2), OVERLAY(3), HIGHLIGHT(4)
	int32 LayerZBase = 0;

	for (const FWowLayer& Layer : Def.Layers)
	{
		int32 ZOrder = static_cast<int32>(Layer.Level) * DrawLayerStride;

		// Create UImage widgets for textures
		for (const FWowTextureElement& SourceTexture : Layer.Textures)
		{
            FWowTextureElement Tex = ResolveTexture(SourceTexture);
            if (Tex.Name.IsEmpty())
            {
                Tex.Name = AllocateAnonymousRegionName();
                Tex.bAnonymous = true;
            }
			UImage* ImgWidget = NewObject<UImage>(Outer);
			// Start with transparent brush — prevents default UE white/grey square
			// from showing before the BLP texture is loaded (or for empty textures).
			FSlateBrush TransparentBrush;
			TransparentBrush.DrawAs = ESlateBrushDrawType::NoDrawType;
			ImgWidget->SetBrush(TransparentBrush);
			auto Tint=Tex.VertexColor;
            ImgWidget->SetRenderOpacity(Tex.Alpha);
            ImgWidget->SetColorAndOpacity(Tint);
			if (Tex.bHidden)
			{
				ImgWidget->SetVisibility(ESlateVisibility::Collapsed);
			}

			// Register named texture regions for Lua access + create Lua global
			if (!Tex.Name.IsEmpty())
			{
				NamedTextureWidgets.Add(Tex.Name, ImgWidget);

				// Create a Lua global table for this texture region so scripts can call
				// MainMenuBarLeftEndCap:SetTexture("Interface\\...")
				if (EventSystem)
				{
					EventSystem->CreateTextureRegionGlobal(Tex.Name, OwnerHandle, TEXT("Texture"), FString(), bStatusBarFill,
                        Tex.bAnonymous, !SourceTexture.Name.IsEmpty() && !Tex.ParentKey.IsEmpty());
					const TCHAR* LayerNames[]={TEXT("BACKGROUND"),TEXT("BORDER"),TEXT("ARTWORK"),TEXT("OVERLAY"),TEXT("HIGHLIGHT")};
					EventSystem->InitializeTextureRegion(Tex,LayerNames[static_cast<int32>(Layer.Level)]);
					UE_LOG(LogWowFrame, Verbose, TEXT("    Registered texture region global: %s"), *Tex.Name);
				}
				else
				{
					UE_LOG(LogWowFrame, Warning, TEXT("    NO EventSystem for texture region: %s"), *Tex.Name);
				}
			}

			// XML Color defines a solid texture even without an image file.
			if (Tex.File.IsEmpty())
			{
				if(Tex.bHasColor)
				{
					FSlateBrush Solid; Solid.DrawAs=ESlateBrushDrawType::Box; Solid.ImageSize=FVector2D(1,1);
					ImgWidget->SetBrush(Solid);
				}
				else ImgWidget->SetRenderOpacity(0.0f);
			}

			// Load the BLP texture if specified
			if (!Tex.File.IsEmpty())
			{
				UTexture2D* LoadedTexture = LoadUITexture(Tex.File);
				if (LoadedTexture)
				{
					// Create slate brush with texture and UV coordinates
					FSlateBrush SlateBrush;
					SlateBrush.SetResourceObject(LoadedTexture);
					if(Tex.bAdditive) if(auto* Base=LoadObject<UMaterialInterface>(nullptr,TEXT("/Game/Materials/M_WowUiAdditive.M_WowUiAdditive")))
					{
						auto* Material=UMaterialInstanceDynamic::Create(Base,ImgWidget); Material->SetTextureParameterValue(TEXT("Image"),LoadedTexture); SlateBrush.SetResourceObject(Material);
					}
					SlateBrush.DrawAs = ESlateBrushDrawType::Image;
					float FullW = (float)LoadedTexture->GetSizeX();
					float FullH = (float)LoadedTexture->GetSizeY();
					SlateBrush.Tiling = ESlateBrushTileType::NoTile;

					// Apply texture coordinates if specified (default is 0,0,1,1 for full texture)
					bool bHasSubRegion = (Tex.Left != 0.0f || Tex.Right != 1.0f || Tex.Top != 0.0f || Tex.Bottom != 1.0f);
					if (bHasSubRegion)
					{
						// WoW uses Left,Right,Top,Bottom UV coordinates.
						// FBox2D expects Min < Max, but WoW uses Left > Right for horizontal flip
						// and Top > Bottom for vertical flip.  Normalize the UVs and apply
						// a RenderTransform to handle flipping.
						float UVLeft  = FMath::Min(Tex.Left, Tex.Right);
						float UVRight = FMath::Max(Tex.Left, Tex.Right);
						float UVTop   = FMath::Min(Tex.Top, Tex.Bottom);
						float UVBot   = FMath::Max(Tex.Top, Tex.Bottom);

						FBox2D UVRegion(FVector2D(UVLeft, UVTop), FVector2D(UVRight, UVBot));
						SlateBrush.SetUVRegion(UVRegion);

						// ImageSize = visible sub-region size (not full atlas)
						// so fallback sizing uses correct dimensions
						SlateBrush.ImageSize = FVector2D(
							FullW * (UVRight - UVLeft),
							FullH * (UVBot - UVTop));

						// Apply render transform for flipped texcoords
						bool bFlipH = Tex.Left > Tex.Right;
						bool bFlipV = Tex.Top > Tex.Bottom;
						if (bFlipH || bFlipV)
						{
							FVector2D Scale(bFlipH ? -1.0f : 1.0f, bFlipV ? -1.0f : 1.0f);
							ImgWidget->SetRenderTransformPivot(FVector2D(0.5f, 0.5f));
							ImgWidget->SetRenderTransform(FWidgetTransform(FVector2D::ZeroVector, Scale, FVector2D::ZeroVector, 0.0f));
						}
					}
					else
					{
						SlateBrush.ImageSize = FVector2D(FullW, FullH);
					}

					ImgWidget->SetBrush(SlateBrush);
					if (Tex.Left > Tex.Right || Tex.Top > Tex.Bottom)
					{
						UE_LOG(LogWowFrame, Verbose, TEXT("  FLIPPED texture: %s in frame %s (UV: L=%.3f R=%.3f T=%.3f B=%.3f) flipH=%d flipV=%d"),
							*Tex.File, *Def.Name, Tex.Left, Tex.Right, Tex.Top, Tex.Bottom,
							Tex.Left > Tex.Right ? 1 : 0, Tex.Top > Tex.Bottom ? 1 : 0);
					}
					UE_LOG(LogWowFrame, Verbose, TEXT("  Applied texture: %s (UV: %.3f,%.3f to %.3f,%.3f)"),
						*Tex.File, Tex.Left, Tex.Top, Tex.Right, Tex.Bottom);
				}
				else
				{
					UE_LOG(LogWowFrame, Warning, TEXT("  Failed to load texture: %s for frame %s"), *Tex.File, *Def.Name);
				}
				// Log texture with position info
				UCanvasPanelSlot* DbgSlot = Cast<UCanvasPanelSlot>(ImgWidget->Slot);
				FVector2D DbgPos = DbgSlot ? DbgSlot->GetPosition() : FVector2D::ZeroVector;
				FVector2D DbgSize = DbgSlot ? DbgSlot->GetSize() : FVector2D::ZeroVector;
				UE_LOG(LogWowFrame, Verbose, TEXT("  TEX: %s -> %s (%s) xmlSize=%.0fx%.0f slot=(%.0f,%.0f) slotSz=(%.0f,%.0f) anchors=%d setAll=%d"),
					*Tex.File, LoadedTexture ? TEXT("OK") : TEXT("FAIL"), *Def.Name, Tex.Width, Tex.Height,
					DbgPos.X, DbgPos.Y, DbgSize.X, DbgSize.Y, Tex.Anchors.Num(), Tex.bSetAllPoints ? 1 : 0);
			}

			UCanvasPanelSlot* Slot = Container->AddChildToCanvas(ImgWidget);
			if (Slot)
			{
				Slot->SetZOrder(ZOrder++);
			}

			ApplyElementAnchors(ImgWidget, Container, Tex.Anchors, Tex.Width, Tex.Height,
				Tex.bSetAllPoints || (Tex.Anchors.IsEmpty() && Tex.Width <= 0 && Tex.Height <= 0), EffectiveParentW, EffectiveParentH);
			ApplyRegionDrawLayer(AddRegionLayout({ImgWidget, Def.Name, Tex.Anchors, Tex.Width, Tex.Height,
				Tex.bSetAllPoints || (Tex.Anchors.IsEmpty() && Tex.Width <= 0 && Tex.Height <= 0), false, false, Layer.Level}));
			RegionOwners.Add(Tex.Name, Def.Name);
            CreatedRegions.Add({Tex.XmlRegionOrder, Tex.Name});
            if(Tex.bSliderThumb) SliderThumbRegions.Add(OwnerHandle,Tex.Name);
            if (Tex.ColorSelectPart != EWowColorSelectPart::None)
                RegisterColorSelectRegion(OwnerHandle, Tex.ColorSelectPart, Tex.Name, *ImgWidget, Tex.Alpha);

			// Register named texture elements so other frames can anchor to them
			if (!Tex.Name.IsEmpty())
			{
				// Calculate and store absolute rect for this texture element.
				// WoW XML allows frames to anchor relativeTo a named texture/fontstring.
				UCanvasPanelSlot* TexSlot2 = Cast<UCanvasPanelSlot>(ImgWidget->Slot);
				if (TexSlot2)
				{
					// Get the parent frame's absolute position
					FFrameRect ParentAbsRect = FrameRects.Contains(Def.Name)
						? FrameRects[Def.Name]
						: FFrameRect(0.f, 0.f, EffectiveParentW, EffectiveParentH);

					// Element position within parent canvas (in WoW coords, pre-scale)
					FVector2D SlotPos = TexSlot2->GetPosition();
					FVector2D SlotSize = TexSlot2->GetSize();
					float ElemX = ParentAbsRect.X + SlotPos.X / UIScale;
					float ElemY = ParentAbsRect.Y + SlotPos.Y / UIScale;
					float ElemW = SlotSize.X / UIScale;
					float ElemH = SlotSize.Y / UIScale;

					// Named-region bounds are resolved from their current owner and slot.
					UE_LOG(LogWowFrame, Verbose, TEXT("  Registered texture rect: %s abs=(%.1f,%.1f) sz=(%.1f,%.1f)"),
						*Tex.Name, ElemX, ElemY, ElemW, ElemH);
				}
			}
		}

		// Create UTextBlock widgets for fontstrings
		for (const FWowFontStringElement& SourceText : Layer.FontStrings)
		{
            FWowFontStringElement FS = SourceText;
            if (FS.Name.IsEmpty())
            {
                FS.Name = AllocateAnonymousRegionName();
                FS.bAnonymous = true;
            }
			UTextBlock* TextWidget = CreateTextBlock(Outer);
            if (FS.Name == TEXT("PlayerName") || FS.Name == TEXT("FocusFrameTextureFrameName") ||
                FS.Name == TEXT("TargetFrameTextureFrameName"))
            {
                CastChecked<UWowTextBlock>(TextWidget)->EnableUnitNameEllipsis();
            }
			TextWidget->SetVisibility(FS.bHidden ? ESlateVisibility::Collapsed : ESlateVisibility::SelfHitTestInvisible);

			const bool IsCaption=FS.Name==Def.Name+TEXT("Text") || FS.Name==Def.Name+TEXT("NormalText") || FS.ParentKey==TEXT("normalText");
            if (IsCaption && FS.Anchors.IsEmpty() && (Def.Type == EWowFrameType::Button || Def.Type == EWowFrameType::CheckButton))
                FS.Anchors.Add(DefaultButtonCaptionAnchor(EventSystem, Def.NormalFont));
			const FString Caption=FS.Text.IsEmpty() && IsCaption?Def.ButtonText:FS.Text;
			const FString ResolvedCaption=EventSystem?EventSystem->ResolveText(Caption):Caption;
			if (!Caption.IsEmpty())
			{
				TextWidget->SetText(FText::FromString(ResolvedCaption));
			}

			// Anonymous XML regions inherit font colors without creating a Lua global.
			FLinearColor TextColor = FS.Color;
			if (EventSystem && FS.bAnonymous && !FS.bHasColor && !FS.Inherits.IsEmpty())
			{
				const auto InheritedColor = EventSystem->GetFontObjectColor(FS.Inherits);
				if (InheritedColor.IsSet()) TextColor = InheritedColor.GetValue();
			}
			UWowTextBlock::SetWowTextColor(*TextWidget, TextColor);

			// Apply font from font manager or fallback to default
			FSlateFontInfo FontInfo;
			if (FontManager && FontManager->IsInitialized())
			{
				// Try to get the font based on inheritance or use default
				FString FontName = FS.Inherits.IsEmpty() ? TEXT("GameFontNormal") : FS.Inherits;
				// Scale font size with UI scale for proper sizing
				const float ScaledFontSize = (FS.FontHeight>0?FS.FontHeight:FontManager->GetFontSize(FontName)) * UIScale;
				FontInfo = FontManager->GetFont(FontName, ScaledFontSize);
			}
			else
			{
				// Fallback to default UE font (also scale the size)
				FontInfo = TextWidget->GetFont();
				FontInfo.Size = FMath::Max(1,FMath::RoundToInt((FS.FontHeight>0?FS.FontHeight:12) * UIScale*.75f));
			}
			TextWidget->SetFont(FontInfo);
			if(auto* Label=Cast<UWowTextBlock>(TextWidget)) Label->SetVerticalJustification(FS.JustifyV);

			// Apply justification
			if (FS.JustifyH == TEXT("LEFT"))
				TextWidget->SetJustification(ETextJustify::Left);
			else if (FS.JustifyH == TEXT("RIGHT"))
				TextWidget->SetJustification(ETextJustify::Right);
			else
				TextWidget->SetJustification(ETextJustify::Center);

			UCanvasPanelSlot* Slot = Container->AddChildToCanvas(TextWidget);
			if (Slot)
			{
				Slot->SetZOrder(ZOrder++);
			}

			ApplyElementAnchors(TextWidget, Container, FS.Anchors, FS.Width, FS.Height, false, EffectiveParentW, EffectiveParentH);
            bool NativeTooltipRow=false;
            const auto* OwnerDef=GetFrameDef(OwnerHandle);
            if(Def.Type==EWowFrameType::GameTooltip || (OwnerDef && OwnerDef->Type==EWowFrameType::GameTooltip))
            {
                FString Suffix=FS.Name;
                if(Suffix.RemoveFromStart(Def.Name) && (Suffix.RemoveFromStart(TEXT("TextLeft")) || Suffix.RemoveFromStart(TEXT("TextRight"))))
                {
                    const int32 Row=FCString::Atoi(*Suffix);
                    NativeTooltipRow=Row>0 && Suffix==FString::FromInt(Row);
                }
            }
			ApplyRegionDrawLayer(AddRegionLayout({TextWidget, Def.Name, FS.Anchors, FS.Width, FS.Height, false, false, NativeTooltipRow, Layer.Level}));
			RegionOwners.Add(FS.Name, Def.Name);
            CreatedRegions.Add({FS.XmlRegionOrder, FS.Name});

			if (!FS.Name.IsEmpty())
			{
				// Create a Lua global for this fontstring so scripts can access it
				if (EventSystem)
				{
					EventSystem->CreateTextureRegionGlobal(FS.Name, OwnerHandle, TEXT("FontString"), ResolvedCaption, false,
                        FS.bAnonymous, !SourceText.Name.IsEmpty() && !FS.ParentKey.IsEmpty());
				}
				NamedFontStringWidgets.Add(FS.Name, TextWidget);
				if (EventSystem)
					EventSystem->ApplyRegionFont(FS.Name, FS.Inherits, &FS);
				// Warn if fontstring name still contains unresolved $parent
				if (FS.Name.Contains(TEXT("$parent")))
				{
					UE_LOG(LogWowFrame, Warning, TEXT("  UNRESOLVED $parent in fontstring: %s (frame: %s)"), *FS.Name, *Def.Name);
				}

				if (!Def.Name.IsEmpty() && (FS.Name == (Def.Name + TEXT("Text")) || FS.Name == (Def.Name + TEXT("NormalText")) || FS.ParentKey==TEXT("normalText")))
				{
					PrimaryTextWidgets.Add(OwnerHandle, TextWidget);
				}

				// Register fontstring rect so other frames can anchor to it
				UCanvasPanelSlot* FSSlot = Cast<UCanvasPanelSlot>(TextWidget->Slot);
				if (FSSlot)
				{
					FFrameRect ParentAbsRect = FrameRects.Contains(Def.Name)
						? FrameRects[Def.Name]
						: FFrameRect(0.f, 0.f, EffectiveParentW, EffectiveParentH);
					FVector2D SlotPos = FSSlot->GetPosition();
					FVector2D SlotSize = FSSlot->GetSize();
					float ElemX = ParentAbsRect.X + SlotPos.X / UIScale;
					float ElemY = ParentAbsRect.Y + SlotPos.Y / UIScale;
					float ElemW = SlotSize.X / UIScale;
					float ElemH = SlotSize.Y / UIScale;
					// Named-region bounds are resolved from their current owner and slot.
				}
			}
		}
	}
    CreatedRegions.StableSort([](const FCreatedRegion& Left, const FCreatedRegion& Right)
    {
        const int32 LeftOrder = Left.Order == INDEX_NONE ? MAX_int32 : Left.Order;
        const int32 RightOrder = Right.Order == INDEX_NONE ? MAX_int32 : Right.Order;
        return LeftOrder < RightOrder;
    });
    for (const FCreatedRegion& Region : CreatedRegions) TrackRegion(Region.Name, OwnerHandle);
}

// ── Backdrop Creation ────────────────────────────────────────────────────────

void FWowFrameManager::SetFrameBackdropColor(int64 Handle,const FLinearColor& Color)
{
    auto* Entry=Frames.Find(Handle); if(!Entry || !Entry->Def.Backdrop.IsSet()) return;
    auto& Backdrop=Entry->Def.Backdrop.GetValue(); Backdrop.Color=Color.GetClamped();
    if(auto* Widget=BackdropWidgets.Find(Handle); Widget && Widget->IsValid()) (*Widget)->SetColors(Backdrop.Color,Backdrop.BorderColor);
}
void FWowFrameManager::SetFrameBackdropBorderColor(int64 Handle,const FLinearColor& Color)
{
    auto* Entry=Frames.Find(Handle); if(!Entry || !Entry->Def.Backdrop.IsSet()) return;
    auto& Backdrop=Entry->Def.Backdrop.GetValue(); Backdrop.BorderColor=Color.GetClamped();
    if(auto* Widget=BackdropWidgets.Find(Handle); Widget && Widget->IsValid()) (*Widget)->SetColors(Backdrop.Color,Backdrop.BorderColor);
}
void FWowFrameManager::SetFrameBackdrop(int64 Handle,const TOptional<FWowBackdrop>& Backdrop)
{
    auto* Entry=Frames.Find(Handle); if(!Entry) return;
    if(auto* Existing=BackdropWidgets.Find(Handle); Existing && Existing->IsValid()) (*Existing)->RemoveFromParent();
    BackdropWidgets.Remove(Handle); Entry->Def.Backdrop=Backdrop;
    if(Backdrop.IsSet()) CreateBackdrop(Cast<UCanvasPanel>(Entry->Widget.Get()),Backdrop.GetValue(),Handle);
}
void FWowFrameManager::CreateBackdrop(UCanvasPanel* Container,const FWowBackdrop& Backdrop,int64 Handle)
{
    if(!Container) return;
    auto* Widget=NewObject<UWowBackdropWidget>(Container);
    Widget->Configure(Backdrop,LoadUITexture(Backdrop.BgFile),LoadUITexture(Backdrop.EdgeFile),UIScale);
    Widget->SetVisibility(ESlateVisibility::HitTestInvisible);
    if(auto* Slot=Container->AddChildToCanvas(Widget))
    {
        Slot->SetZOrder(-1000); Slot->SetAnchors(FAnchors(0,0,1,1)); Slot->SetOffsets(FMargin(0));
    }
    BackdropWidgets.Add(Handle,Widget);
}

// ── Widget Creation ──────────────────────────────────────────────────────────

int32 FWowFrameManager::GetFrameSlotOrder(const FWowFrameDef& Def, int64 ParentHandle, int32 Level) const
{
	int32 Order = static_cast<int32>(Def.Strata) * 1000 + Level;
	if (const auto* Parent = Frames.Find(ParentHandle); Parent && Parent->Widget.IsValid())
	{
		// A canvas holds both regions and child frames. Reserve its middle for
		// the owner's backdrop and draw layers, independent of the owner's strata.
		Order -= static_cast<int32>(Parent->Def.Strata) * 1000 + Parent->Def.FrameLevel;
		// At the same frame level, the default status-bar texture paints in ARTWORK
		// alongside the parent's regions. Mirror timers lower their bar to this level.
		if (Order == 0 && Def.Type == EWowFrameType::StatusBar)
			return static_cast<int32>(EWowDrawLayer::ARTWORK) * DrawLayerStride;
		Order += Order >= 0 ? 1000 : -1000;
	}
	// Background decoration wins the earlier paint position among tied siblings.
	if (Def.Backdrop.IsSet() && Def.Layers.IsEmpty() && Def.Children.IsEmpty() && !Def.bEnableMouse && Def.Type == EWowFrameType::Frame)
		--Order;
	return Order;
}

void FWowFrameManager::UpdateFrameSlotOrder(int64 Handle, const FFrameEntry& Entry, int32 Level)
{
	UWidget* Widget = Entry.Widget.Get();
	const auto* ScrollChild = ScrollChildHandles.Find(Entry.ParentHandle);
	if (ScrollChild && *ScrollChild == Handle)
		Widget = ScrollViewports.FindRef(Entry.ParentHandle).Get();
	if (Widget)
		if (auto* Slot = Cast<UCanvasPanelSlot>(Widget->Slot))
			Slot->SetZOrder(GetFrameSlotOrder(Entry.Def, Entry.ParentHandle, Level));
}

UWidget* FWowFrameManager::CreateWidgetForFrame(const FWowFrameDef& Def, int64 Handle, int64 ParentHandle)
{
	UCanvasPanel* Canvas = RootCanvas.Get();
	if (!Canvas)
	{
		UE_LOG(LogWowFrame, Error, TEXT("No root canvas for frame creation"));
		return nullptr;
	}

	bool bForceHidden = false; // Set to true for orphaned frames whose parent doesn't exist

	// Determine parent canvas: use parent frame's canvas if it exists, otherwise root canvas
	UCanvasPanel* ParentCanvas = Canvas; // Default to root canvas

	if (ParentHandle != -1)
	{
		UWidget* ParentWidget = GetWidgetForHandle(ParentHandle);
		if (ParentWidget)
		{
			if (UCanvasPanel* ParentCanvasPanel = Cast<UCanvasPanel>(ParentWidget))
			{
				ParentCanvas = ParentCanvasPanel;
				UE_LOG(LogWowFrame, Verbose, TEXT("  %s: Using parent canvas from frame %lld"), *Def.Name, ParentHandle);
			}
			else
			{
				UE_LOG(LogWowFrame, Warning, TEXT("  %s: Parent frame %lld is not a canvas, using root canvas"), *Def.Name, ParentHandle);
			}
		}
		else
		{
			// Parent frame exists but has no widget (like UIParent or other virtual frames)
			// Use root canvas
			const FFrameEntry* ParentEntry = Frames.Find(ParentHandle);
			if (ParentEntry)
			{
				UE_LOG(LogWowFrame, Verbose, TEXT("  %s: Parent frame %lld (%s) is virtual, using root canvas"),
					*Def.Name, ParentHandle, *ParentEntry->Def.Name);
			}
		}
	}
	else if (!Def.Parent.IsEmpty())
	{
		UE_LOG(LogWowFrame, Warning, TEXT("  %s: Parent '%s' not found, using root canvas (hidden)"), *Def.Name, *Def.Parent);
		// Force-hide orphaned frames — they belong inside a container that doesn't exist yet
		bForceHidden = true;
	}

	UE_LOG(LogWowFrame, Verbose, TEXT("CreateFrame: %s type=%d canvas=%p parent=%p hidden=%d"),
		*Def.Name, (int32)Def.Type, Canvas, ParentCanvas, Def.bHidden);

	UObject* Outer = ParentCanvas->GetOuter();
	if (!Outer) Outer = GetTransientPackage();

	UWidget* Widget = nullptr;

	// WorldFrame is the 3D world viewport — skip widget creation (it's handled by UE5's viewport)
	if (Def.Type == EWowFrameType::WorldFrame)
	{
		UE_LOG(LogWowFrame, Verbose, TEXT("  %s: WorldFrame type — skipping widget (3D viewport)"), *Def.Name);
		return nullptr;
	}

	// ALL frame types use UCanvasPanel so they can contain children (WoW allows children on any frame type).
	// Button/EditBox/StatusBar/Slider behavior is handled through Lua scripts and event routing,
	// not UMG widget types. Using non-canvas widgets (UButton etc.) breaks the parent-child hierarchy
	// because UButton can't contain arbitrary positioned children.
	{
		UCanvasPanel* Container = NewObject<UCanvasPanel>(Outer);
		// WoW frames do NOT clip their layer content by default.
		// Layer textures (portraits, borders, decorations) regularly extend
		// beyond the frame bounds. Only clip if XML explicitly sets clipsChildren.
        // Only the designated ScrollChild is clipped. Scroll bars and frame
        // decorations often live outside a ScrollFrame's viewport.
        Container->SetClipping(EWidgetClipping::Inherit);
		Widget = Container;
	}

	if (!Widget)
	{
		return nullptr;
	}

	UCanvasPanel* ContainerWidget = Cast<UCanvasPanel>(Widget);
	if (ContainerWidget)
	{
		auto AddFillChild = [this, ContainerWidget](UWidget* Child, int32 ZOrder, ESlateVisibility Visibility)
		{
			if (!Child) return;
			Child->SetVisibility(Visibility);
			if (UCanvasPanelSlot* ChildSlot = ContainerWidget->AddChildToCanvas(Child))
			{
				ChildSlot->SetAnchors(FAnchors(0.f, 0.f, 1.f, 1.f));
				ChildSlot->SetOffsets(FMargin(0.f));
				ChildSlot->SetZOrder(ZOrder);
			}
		};

		if (Def.Type == EWowFrameType::Button || Def.Type == EWowFrameType::CheckButton)
		{
			UButton* Button = NewObject<UButton>(ContainerWidget);
			// Make button transparent — WoW buttons have no default background.
			// Visual appearance comes from NormalTexture/PushedTexture/HighlightTexture.
			FButtonStyle TransparentStyle;
			FSlateBrush EmptyBrush;
			EmptyBrush.DrawAs = ESlateBrushDrawType::NoDrawType;
			TransparentStyle.SetNormal(EmptyBrush);
			TransparentStyle.SetHovered(EmptyBrush);
			TransparentStyle.SetPressed(EmptyBrush);
			TransparentStyle.SetDisabled(EmptyBrush);
			TransparentStyle.SetNormalPadding(FMargin(0));
			TransparentStyle.SetPressedPadding(FMargin(0));
			Button->SetStyle(TransparentStyle);
			Button->SetBackgroundColor(FLinearColor::Transparent);
			// HitTestInvisible — clicks are routed via our custom HitTestFrames(),
			// not UMG's Slate hit-testing.
			AddFillChild(Button, -100, ESlateVisibility::HitTestInvisible);
			ButtonWidgets.Add(Handle, Button);

			bool HasCaptionRegion=false;
			for(const auto& Layer:Def.Layers) for(const auto& Text:Layer.FontStrings) HasCaptionRegion|=Text.Name==Def.Name+TEXT("Text") || Text.Name==Def.Name+TEXT("NormalText") || Text.ParentKey==TEXT("text") || Text.ParentKey==TEXT("normalText");
			if (!HasCaptionRegion)
			{
				UTextBlock* ButtonText = CreateTextBlock(ContainerWidget);
				const FString Caption=EventSystem?EventSystem->ResolveText(Def.ButtonText):Def.ButtonText;
				ButtonText->SetText(FText::FromString(Caption));
				ButtonText->SetJustification(ETextJustify::Center);
				UWowTextBlock::SetWowTextColor(*ButtonText, FLinearColor(1,.82f,0));
				FSlateFontInfo FontInfo = FontManager?FontManager->GetDefaultFont(FMath::RoundToInt(12.f*UIScale)):ButtonText->GetFont();
				if(!FontManager) FontInfo.Size=FMath::Max(1,FMath::RoundToInt(9.f*UIScale));
				ButtonText->SetFont(FontInfo);
				AddFillChild(ButtonText, 250, ESlateVisibility::HitTestInvisible);
                const FWowAnchor CaptionAnchor = DefaultButtonCaptionAnchor(EventSystem, Def.NormalFont);
                if (auto* TextSlot = Cast<UCanvasPanelSlot>(ButtonText->Slot))
                {
                    const FVector2D Alignment = GetAnchorPointOffset(CaptionAnchor.Point, 1.f, 1.f);
                    TextSlot->SetAnchors(FAnchors(Alignment.X, Alignment.Y));
                    TextSlot->SetAlignment(Alignment);
                    TextSlot->SetPosition(FVector2D::ZeroVector);
                    TextSlot->SetAutoSize(true);
                }
				PrimaryTextWidgets.Add(Handle, ButtonText);

				if (!Def.Name.IsEmpty())
				{
					const FString ButtonTextName = Def.Name + TEXT("Text");
					NamedFontStringWidgets.Add(ButtonTextName, ButtonText);
					RegionOwners.Add(ButtonTextName,Def.Name);
					AddRegionLayout({ButtonText,Def.Name,{CaptionAnchor},0,0,false});
					if (EventSystem)
					{
						EventSystem->CreateTextureRegionGlobal(ButtonTextName, Handle, TEXT("FontString"),Caption);
					}
				}
			}
		}
		else if (Def.Type == EWowFrameType::SimpleHTML)
		{
			auto* Text = CastChecked<UWowTextBlock>(CreateTextBlock(ContainerWidget));
			Text->SetJustification(ETextJustify::Left);
			Text->SetVerticalJustification(TEXT("TOP"));
			Text->SetAutoWrapText(true);
			AddFillChild(Text, 50, ESlateVisibility::HitTestInvisible);
			PrimaryTextWidgets.Add(Handle, Text);
		}
		else if (Def.Type == EWowFrameType::EditBox && (Def.bMultiLine || (Def.Name.Contains(TEXT("ChatFrame")) && Def.Name.EndsWith(TEXT("EditBox")))))
		{
			auto* Edit=NewObject<UWowMultiLineEditBox>(ContainerWidget);
			const bool Chat=!Def.bMultiLine;
            if(Chat)
            {
                Edit->EnableChatMarkup();
                Edit->ChatCommand=[this,Handle](const FString& Event,const FString& Arg)
                {if(EventSystem) EventSystem->RunFrameScript(Handle,Event,Arg.IsEmpty()?TArray<FString>():TArray<FString>{Arg});};
            }
			FTextBlockStyle Style=Edit->WidgetStyle; Style.SetColorAndOpacity(FLinearColor::White);
			if(FontManager) Style.SetFont(FontManager->GetDefaultFont(FMath::RoundToInt(12.f*UIScale)));
			Edit->SetWidgetStyle(Style); Edit->SetAutoWrapText(!Chat); Edit->SetSelectAllTextWhenFocused(false);
			Edit->SetClearKeyboardFocusOnCommit(false); Edit->SetRevertTextOnEscape(false);
			AddFillChild(Edit,50,ESlateVisibility::Visible); MultiLineEditBoxWidgets.Add(Handle,Edit);
			EditBoxMinimumHeight.Add(Handle,Def.Height);
			if(Def.EditBoxLetters>0) EditBoxMaxLetters.Add(Handle,Def.EditBoxLetters);
		}
		else if (Def.Type == EWowFrameType::EditBox)
		{
			auto* EditBox = NewObject<UWowSingleLineEditBox>(ContainerWidget);
			if (!SingleLineFrameKey)
			{
				SingleLineFrameKey = MakeShared<TFunction<bool(int64, const FKey&)>>(
					[this](int64 Frame, const FKey& Key)
					{
						if (!EventSystem || !IsFrameHierarchyShown(Frame)) return false;
						const TCHAR* Script = Key == EKeys::Enter ? TEXT("OnEnterPressed") : TEXT("OnEscapePressed");
						if (!EventSystem->HasFrameScript(Frame, Script)) return false;
						EventSystem->RunFrameScript(Frame, Script);
						return true;
					});
			}
			EditBox->FrameHandle = Handle;
			EditBox->FrameKey = SingleLineFrameKey;
			// Make edit box background transparent — WoW edit boxes use XML textures for appearance
			FEditableTextBoxStyle& BoxStyle = EditBox->WidgetStyle;
			FSlateBrush EmptyBrush;
			EmptyBrush.DrawAs = ESlateBrushDrawType::NoDrawType;
			BoxStyle.SetBackgroundImageNormal(EmptyBrush);
			BoxStyle.SetBackgroundImageHovered(EmptyBrush);
			BoxStyle.SetBackgroundImageFocused(EmptyBrush);
			BoxStyle.SetBackgroundImageReadOnly(EmptyBrush);
			BoxStyle.SetPadding(FMargin(2.f));
			if(FontManager) BoxStyle.SetFont(FontManager->GetDefaultFont(FMath::RoundToInt(12.f*UIScale)));
            else { auto Font=BoxStyle.TextStyle.Font; Font.Size=FMath::Max(1,FMath::RoundToInt(9.f*UIScale)); BoxStyle.SetFont(Font); }
			EditBox->SetWidgetStyle(BoxStyle);
			AddFillChild(EditBox, 50, ESlateVisibility::Visible);
			EditBoxWidgets.Add(Handle, EditBox);
			if(Def.EditBoxLetters>0) EditBoxMaxLetters.Add(Handle,Def.EditBoxLetters);
		}
		else if (Def.Type == EWowFrameType::Slider)
		{
			USlider* Slider = NewObject<USlider>(ContainerWidget);
			if (Def.Orientation.Equals(TEXT("VERTICAL"), ESearchCase::IgnoreCase))
			{
				Slider->SetOrientation(EOrientation::Orient_Vertical);
			}
			// Use transparent bar — WoW sliders use XML textures
			Slider->SetSliderBarColor(FLinearColor::Transparent); Slider->SetLocked(true);
            auto Style=Slider->GetWidgetStyle(); FSlateBrush Empty; Empty.DrawAs=ESlateBrushDrawType::NoDrawType;
            Style.SetNormalThumbImage(Empty); Style.SetHoveredThumbImage(Empty); Style.SetDisabledThumbImage(Empty); Slider->SetWidgetStyle(Style);
			AddFillChild(Slider, 50, ESlateVisibility::Visible);
			SliderWidgets.Add(Handle, Slider);
            Slider->SetMinValue(Def.MinValue); Slider->SetMaxValue(FMath::Max(Def.MinValue,Def.MaxValue));
            Slider->SetValue(Def.Orientation==TEXT("VERTICAL")?Slider->GetMaxValue()+Slider->GetMinValue()-Def.DefaultValue:Def.DefaultValue);
		}
	}

	// Walk the full parent chain to check if ANY ancestor is hidden
	bool bParentHidden = false;
	{
		int64 CheckHandle = ParentHandle;
		int32 MaxDepth = 20; // prevent infinite loops
		while (CheckHandle >= 0 && MaxDepth-- > 0)
		{
			const FFrameEntry* AncestorEntry = Frames.Find(CheckHandle);
			if (!AncestorEntry) break;
			if (AncestorEntry->Def.bHidden || (AncestorEntry->Widget.IsValid() &&
				AncestorEntry->Widget->GetVisibility() == ESlateVisibility::Collapsed))
			{
				bParentHidden = true;
				break;
			}
			CheckHandle = AncestorEntry->ParentHandle;
		}
	}

	Widget->SetVisibility(Def.bHidden || bForceHidden || bParentHidden
        ? ESlateVisibility::Collapsed : ESlateVisibility::SelfHitTestInvisible);

	// Add to parent canvas (may be root canvas or a parent frame's canvas)
	UCanvasPanelSlot* Slot = ParentCanvas->AddChildToCanvas(Widget);

	if (Slot)
	{
		const int32 ZOrder = GetFrameSlotOrder(Def, ParentHandle, Def.FrameLevel);
		Slot->SetZOrder(ZOrder);
		UE_LOG(LogWowFrame, Verbose, TEXT("  Added to canvas: slot=%p ZOrder=%d"), Slot, ZOrder);
	}
	else
	{
		UE_LOG(LogWowFrame, Error, TEXT("  Failed to add widget to canvas!"));
	}

	// Apply anchor positioning
	ApplyAnchors(Widget, Def);

	// Ensure frame has minimum size if not auto-sizing
	// A setAllPoints child follows its parent's rect, including zero before a popup is placed.
	if (Slot && Def.Width > 0.f && Def.Height > 0.f && !Def.bSetAllPoints && !Def.Anchors.IsEmpty())
	{
		// Double-check that size was set (in case ApplyAnchors didn't handle it)
		FVector2D CurrentSize = Slot->GetSize();
		if (CurrentSize.X == 0.f && CurrentSize.Y == 0.f)
		{
			Slot->SetSize(FVector2D(Def.Width * UIScale, Def.Height * UIScale));
			UE_LOG(LogWowFrame, Warning, TEXT("  %s: Fallback size set to %.1fx%.1f (scaled)"), *Def.Name, Def.Width * UIScale, Def.Height * UIScale);
		}
	}

	// Create UProgressBar child for StatusBar frames
	if (Def.Type == EWowFrameType::StatusBar)
	{
		UProgressBar* Bar = NewObject<UProgressBar>(Widget);
		// FrameXML draws the border and background in separate regions.
		FSlateBrush EmptyBrush;
		EmptyBrush.DrawAs = ESlateBrushDrawType::NoDrawType;

		FSlateBrush FillBrush;
		FillBrush.DrawAs = ESlateBrushDrawType::Image;
        if (Def.BarTexture.IsSet() && !Def.BarTexture->File.IsEmpty())
            FillBrush.SetResourceObject(LoadUITexture(Def.BarTexture->File));

		FProgressBarStyle BarStyle;
		BarStyle.SetBackgroundImage(EmptyBrush);
		BarStyle.SetFillImage(FillBrush);
		Bar->SetWidgetStyle(BarStyle);
		Bar->SetBorderPadding(FVector2D::ZeroVector);
        const auto FillColor = Def.BarTexture.IsSet() ? Def.BarTexture->VertexColor : FLinearColor::Green;
        Bar->SetFillColorAndOpacity(Def.BarColor.Get(FillColor));
		Bar->SetPercent(0.0f);
		UCanvasPanel* CanvasPanel = Cast<UCanvasPanel>(Widget);
		UCanvasPanelSlot* BarSlot = CanvasPanel ? CanvasPanel->AddChildToCanvas(Bar) : nullptr;
		if (BarSlot)
		{
			BarSlot->SetAnchors(FAnchors(0, 0, 1, 1));
			BarSlot->SetOffsets(FMargin(0));
		}
		StatusBarWidgets.Add(Handle, Bar);
	}

	// Create backdrop (9-slice background) if specified
	if (UCanvasPanel* BackdropCanvas = Cast<UCanvasPanel>(Widget); Def.Backdrop.IsSet() && BackdropCanvas)
	{
		CreateBackdrop(BackdropCanvas, Def.Backdrop.GetValue(),Handle);
	}

	if (auto* FrameCanvas = Cast<UCanvasPanel>(Widget)) CanvasNames.Add(FrameCanvas, Def.Name);

	return Widget;
}

// ── $parent Resolution ───────────────────────────────────────────────────────

void FWowFrameManager::ResolveParentReferences(FWowFrameDef& Def, const FString& ParentName)
{
	// Resolve $parent in the frame name itself
	if (Def.Name.StartsWith(TEXT("$parent")) && !ParentName.IsEmpty())
	{
		FString ResolvedName = Def.Name;
		ResolvedName.ReplaceInline(TEXT("$parent"), *ParentName);
		Def.Name = ResolvedName;

		UE_LOG(LogWowFrame, Verbose, TEXT("Resolved frame name: $parent -> %s"), *Def.Name);
	}

	// Resolve $parent in anchor RelativeTo fields
	for (FWowAnchor& Anchor : Def.Anchors)
	{
		if (Anchor.RelativeTo.StartsWith(TEXT("$parent")) && !ParentName.IsEmpty())
		{
			FString ResolvedRelativeTo = Anchor.RelativeTo;
			ResolvedRelativeTo.ReplaceInline(TEXT("$parent"), *ParentName);
			Anchor.RelativeTo = ResolvedRelativeTo;

			UE_LOG(LogWowFrame, Verbose, TEXT("Resolved anchor RelativeTo: $parent -> %s"), *Anchor.RelativeTo);
		}
	}

	// Resolve $parent in layer content (textures and fontstrings)
	// $parent in layer content refers to the FRAME itself. For anonymous frames
	// (no name), fall back to using ParentName (the frame's parent).
	const FString& FrameName = Def.Name.IsEmpty() ? ParentName : Def.Name;
	for (FWowLayer& Layer : Def.Layers)
	{
		// Resolve in texture elements
		for (FWowTextureElement& Texture : Layer.Textures)
		{
            if (Texture.Name.IsEmpty() && !Texture.ParentKey.IsEmpty())
            {
                FString Suffix = Texture.ParentKey;
                Suffix[0] = FChar::ToUpper(Suffix[0]);
                Texture.Name = FrameName + Suffix;
                Texture.bAnonymous = true;
            }
			// Resolve texture name: $parentBorder → ActionButton1Border
			if (Texture.Name.Contains(TEXT("$parent")) && !FrameName.IsEmpty())
			{
				Texture.Name.ReplaceInline(TEXT("$parent"), *FrameName);
			}

			// Resolve texture anchor RelativeTo fields
			for (FWowAnchor& TexAnchor : Texture.Anchors)
			{
				if (TexAnchor.RelativeTo.Contains(TEXT("$parent")) && !FrameName.IsEmpty())
				{
					TexAnchor.RelativeTo.ReplaceInline(TEXT("$parent"), *FrameName);
				}
			}
		}

		// Resolve in fontstring elements
		for (FWowFontStringElement& FontString : Layer.FontStrings)
		{
			ResolveFontStringTemplate(FontString);
            if (FontString.Name.IsEmpty() && !FontString.ParentKey.IsEmpty())
            {
                FString Suffix = FontString.ParentKey;
                Suffix[0] = FChar::ToUpper(Suffix[0]);
                FontString.Name = FrameName + Suffix;
                FontString.bAnonymous = true;
            }
			// Resolve fontstring name: $parentName → PlayerFrameName
			if (FontString.Name.Contains(TEXT("$parent")) && !FrameName.IsEmpty())
			{
				FontString.Name.ReplaceInline(TEXT("$parent"), *FrameName);
			}

			// Resolve fontstring anchor RelativeTo fields
			for (FWowAnchor& FSAnchor : FontString.Anchors)
			{
				if (FSAnchor.RelativeTo.Contains(TEXT("$parent")) && !FrameName.IsEmpty())
				{
					FSAnchor.RelativeTo.ReplaceInline(TEXT("$parent"), *FrameName);
				}
			}
		}
	}

	// Resolve $parent in button texture names (NormalTexture, PushedTexture, etc.)
	if (!FrameName.IsEmpty())
	{
		if (Def.NormalTextureName.Contains(TEXT("$parent")))
			Def.NormalTextureName.ReplaceInline(TEXT("$parent"), *FrameName);
		if (Def.PushedTextureName.Contains(TEXT("$parent")))
			Def.PushedTextureName.ReplaceInline(TEXT("$parent"), *FrameName);
		if (Def.HighlightTextureName.Contains(TEXT("$parent")))
			Def.HighlightTextureName.ReplaceInline(TEXT("$parent"), *FrameName);
		if (Def.DisabledTextureName.Contains(TEXT("$parent")))
			Def.DisabledTextureName.ReplaceInline(TEXT("$parent"), *FrameName);
	}

	for (FString& NamedObject : Def.NamedObjectGlobals)
	{
		if (NamedObject.Contains(TEXT("$parent")) && !FrameName.IsEmpty())
		{
			NamedObject.ReplaceInline(TEXT("$parent"), *FrameName);
		}
	}

	// Recursively resolve $parent in child frames.
	// For anonymous frames (empty name), pass the effective name (ParentName)
	// so grandchildren can still resolve $parent.
	const FString& EffectiveName = Def.Name.IsEmpty() ? ParentName : Def.Name;
	for (FWowFrameDef& Child : Def.Children)
	{
		ResolveParentReferences(Child, EffectiveName);
	}
}

// ── Frame Creation ───────────────────────────────────────────────────────────

int64 FWowFrameManager::CreateFrame(const FWowFrameDef& Def)
{
	// Resolve template inheritance first
	FWowFrameDef Resolved = ResolveInherits(Def);
    if(Resolved.Type==EWowFrameType::Slider && Resolved.Orientation.IsEmpty()) Resolved.Orientation=TEXT("VERTICAL");
	if(Resolved.Name==TEXT("UIParent"))
	{
		const auto Root=GetFrameRect(TEXT("UIParent"));
		Resolved.Width=Root.W; Resolved.Height=Root.H; Resolved.bSetAllPoints=true;
		// Stock FrameXML replaces the bootstrap root after the first viewport calculation.
		Resolved.Scale = GetFrameScale(FindFrame(Resolved.Name));
	}
	if (Resolved.Name.IsEmpty() && !Resolved.bVirtual)
	{
		Resolved.bAnonymous = true;
		Resolved.Name = FString::Printf(TEXT("__WowAnonymous_%lld"), NextHandle);
	}

	// Resolve $parent references in frame names and anchors.
	// SKIP for virtual frames — they are templates whose children should keep
	// $parent unresolved so it gets resolved during instantiation.
	if (!Resolved.bVirtual)
	{
		// Always resolve, even if Parent is empty — layer content ($parent in
		// texture/fontstring names) uses the frame's OWN name, not the parent.
		FString ParentForResolution = Resolved.Parent.IsEmpty() ? Resolved.Name : Resolved.Parent;
		ResolveParentReferences(Resolved, ParentForResolution);
	}

	int64 Handle = NextHandle++;
	FFrameEntry Entry;
	Entry.Def = Resolved;
	Entry.bMouseEnabled = Resolved.bHasEnableMouse ? Resolved.bEnableMouse : (Resolved.bEnableMouse ||
		Resolved.Type == EWowFrameType::Button ||
		Resolved.Type == EWowFrameType::CheckButton ||
		Resolved.Type == EWowFrameType::EditBox ||
		Resolved.Type == EWowFrameType::Slider ||
        Resolved.Type == EWowFrameType::ColorSelect);
	Entry.bKeyboardEnabled = Resolved.bEnableKeyboard ||
		Resolved.Type == EWowFrameType::EditBox;
	Entry.bMouseWheelEnabled = Resolved.Scripts.ContainsByPredicate([](const FWowScriptHandler& Script){return Script.Event==TEXT("OnMouseWheel");});

	// A virtual definition can refer to a parent declared later in the same XML.
	// Keep the name for inheritance and resolve it only when the widget is instantiated.
	if (!Resolved.bVirtual && !Resolved.Parent.IsEmpty())
	{
		Entry.ParentHandle = FindFrame(Resolved.Parent);
		if (Entry.ParentHandle == -1)
		{
			UE_LOG(LogWowFrame, Warning, TEXT("Parent frame '%s' not found for frame '%s'"), *Resolved.Parent, *Resolved.Name);
		}
	}

	// Only concrete children should inherit a live parent's strata and level.
	if (const auto* Parent = Frames.Find(Entry.ParentHandle))
	{
		if (Resolved.FrameLevel == 0) Resolved.FrameLevel = Parent->Def.FrameLevel + 1;
		if (Resolved.Strata == EWowFrameStrata::MEDIUM) Resolved.Strata = Parent->Def.Strata;
		Entry.Def = Resolved;
	}
	if (Resolved.bVirtual)
	{
		// Virtual frames don't get widgets but are stored for reference/inheritance
		Entry.Widget = nullptr;
		Frames.Add(Handle, MoveTemp(Entry));

		if (!Resolved.Name.IsEmpty())
		{
			NameToHandle.Add(Resolved.Name, Handle);
			RegisterTemplate(Resolved.Name, Resolved);
		}

		UE_LOG(LogWowFrame, Verbose, TEXT("Created virtual frame [%lld] %s"), Handle, *Resolved.Name);
		return Handle;
	}

	// Create the widget for non-virtual frames
	Entry.Widget = CreateWidgetForFrame(Resolved, Handle, Entry.ParentHandle);

	Frames.Add(Handle, MoveTemp(Entry));
    if(auto* Parent=Frames.Find(Frames[Handle].ParentHandle)) Parent->Children.Add(Handle);
    if (!Resolved.Anchors.IsEmpty() || !Resolved.Layers.IsEmpty()) bStatusBarAnchorTargetsDirty = true;

	if (!Resolved.Name.IsEmpty())
	{
		NameToHandle.Add(Resolved.Name, Handle);
	}

	// Applying font properties can invalidate the layout cache during layer creation.
	// The layer anchors must be able to resolve this frame again by name.
	if (Resolved.Layers.Num() > 0)
	{
		if (UCanvasPanel* Container = Cast<UCanvasPanel>(GetWidgetForHandle(Handle)))
		{
			CreateLayerContent(Container, Resolved, Handle);
		}
	}

    if (Resolved.Type == EWowFrameType::StatusBar && Resolved.BarTexture.IsSet() && !Resolved.BarTexture->Name.IsEmpty())
        EnsureStatusBarTexture(Handle);
    if(Resolved.Type==EWowFrameType::Slider) SetSliderValue(Handle,Resolved.DefaultValue);
    if (Resolved.Type == EWowFrameType::ColorSelect) RefreshColorSelect(Handle, false);
    if(Resolved.Type==EWowFrameType::MessageFrame || Resolved.Type==EWowFrameType::ScrollingMessageFrame)
    {
        auto& State=MessageFrames.FindOrAdd(Handle); const bool Transient=Resolved.Type==EWowFrameType::MessageFrame;
        State.TimeVisible=Resolved.MessageDuration>=0?Resolved.MessageDuration:Transient?10:120; State.FadeDuration=Resolved.MessageFade>=0?Resolved.MessageFade:3;
        State.Fading=Resolved.MessageFading>=0?Resolved.MessageFading!=0:Transient; State.InsertTop=Resolved.MessageInsertMode.Equals(TEXT("TOP"),ESearchCase::IgnoreCase);
        State.Indented=Resolved.MessageIndented>0;
        State.NonSpaceWrap=Resolved.MessageNonSpaceWrap>0;
    }

	// Register frame as Lua global FIRST (so children and scripts can find it)
	UpdateFrameVisibility(Handle);
	if (EventSystem && !Resolved.Name.IsEmpty())
	{
		EventSystem->CreateFrameObject(Handle, Resolved.Name, Resolved.FrameID);
        if(Resolved.Type==EWowFrameType::EditBox && !Resolved.EditFont.IsEmpty()) EventSystem->ApplyRegionFont(Resolved.Name,Resolved.EditFont);
        if (Resolved.Type == EWowFrameType::SimpleHTML && !Resolved.SimpleHtmlFont.IsEmpty())
            EventSystem->ApplyRegionFont(Resolved.Name, Resolved.SimpleHtmlFont);
        if(!Resolved.MessageFont.IsEmpty()) EventSystem->ApplyRegionFont(Resolved.Name,Resolved.MessageFont);

		if (Entry.ParentHandle != -1)
		{
			const FString ParentName = GetFrameName(Entry.ParentHandle);
			const FString AliasName = BuildParentFrameAliasName(ParentName, Resolved.Name);
			if (!AliasName.IsEmpty())
			{
				EventSystem->AliasGlobalObject(Resolved.Name, AliasName);
			}
		}

		// Create Lua globals for button texture names (e.g., ActionButton1NormalTexture)
		// These are needed by GetNormalTexture() etc.
		if (!Resolved.NormalTextureName.IsEmpty())
			EventSystem->CreateTextureRegionGlobal(Resolved.NormalTextureName, Handle, TEXT("Texture"));
		if (!Resolved.PushedTextureName.IsEmpty())
			EventSystem->CreateTextureRegionGlobal(Resolved.PushedTextureName, Handle, TEXT("Texture"));
		if (!Resolved.HighlightTextureName.IsEmpty())
			EventSystem->CreateTextureRegionGlobal(Resolved.HighlightTextureName, Handle, TEXT("Texture"));
		if (!Resolved.DisabledTextureName.IsEmpty())
			EventSystem->CreateTextureRegionGlobal(Resolved.DisabledTextureName, Handle, TEXT("Texture"));
		for(const auto& Pair:Resolved.ButtonTextureRegions) EnsureButtonTexture(Handle,Pair.Key);
        if (GetButtonWidget(Handle) && (!Resolved.NormalFont.IsEmpty() ||
            !Resolved.HighlightFont.IsEmpty() || !Resolved.DisabledFont.IsEmpty()))
        {
            // Textureless buttons need their normal font before OnLoad measures text.
            ButtonVisualStates.FindOrAdd(Handle);
            RefreshButtonVisuals(Handle);
        }

		for (const FString& NamedObject : Resolved.NamedObjectGlobals)
		{
			if (!NamedObject.IsEmpty())
			{
				EventSystem->CreateTextureRegionGlobal(NamedObject, Handle, TEXT("Animation"));
			}
		}
	}

	// Create child frames BEFORE firing OnLoad (WoW creates children first,
	// then fires parent OnLoad — scripts like ActionButton_OnLoad expect
	// _G["ActionButton1Cooldown"] to exist when OnLoad runs)
	for (const FWowFrameDef& ChildDef : Resolved.Children)
	{
		FWowFrameDef ChildWithParent = ChildDef;
        // FrameXML only registers virtual templates at the document's top level.
        // CSimpleFrame::LoadXML creates nested <Frames> children directly.
        ChildWithParent.bVirtual=false;
		if (ChildWithParent.Parent.IsEmpty() && !Resolved.Name.IsEmpty())
		{
			ChildWithParent.Parent = Resolved.Name;
		}
		const int64 ChildHandle=CreateFrame(ChildWithParent);
        if(EventSystem && !ChildWithParent.ParentKey.IsEmpty()) EventSystem->BindFrameParentKey(Handle,ChildHandle,ChildWithParent.ParentKey);
		if(ChildWithParent.bScrollChild) SetScrollChild(Handle,ChildHandle);
	}

	// NOW compile and fire OnLoad — all children exist
	// Always call CompileFrameScripts so child-field mapping and self.name are set,
	// even for frames without scripts (they still need fields for parent scripts to access)
	if (EventSystem)
	{
		EventSystem->CompileFrameScripts(Handle, Resolved);
	}

	UE_LOG(LogWowFrame, Verbose, TEXT("Created frame [%lld] %s (type %d, %d layers, %d children, widget=%p)"),
		Handle, *Resolved.Name, (int32)Resolved.Type, Resolved.Layers.Num(), Resolved.Children.Num(), Entry.Widget.Get());
	return Handle;
}

// ── Texture Loading ──────────────────────────────────────────────────────

UTexture2D* FWowFrameManager::LoadUITexture(const FString& TexturePath)
{
	if (TexturePath.IsEmpty() || !MpqManager || !AssetCache)
	{
		return nullptr;
	}

	// Check cache first
	if (TWeakObjectPtr<UTexture2D>* CachedPtr = TextureCache.Find(TexturePath))
	{
		if (CachedPtr->IsValid())
		{
			return CachedPtr->Get();
		}
		else
		{
			// Remove stale entry
			TextureCache.Remove(TexturePath);
		}
	}

	// Check asset cache
	UTexture2D* ExistingTexture = AssetCache->FindTexture(TexturePath);
	if (ExistingTexture)
	{
		TextureCache.Add(TexturePath, ExistingTexture);
		return ExistingTexture;
	}

	// Convert interface path to BLP file path
	FString BlpPath = TexturePath;
	BlpPath.ReplaceInline(TEXT("/"), TEXT("\\"));
	// Replace known extensions with .blp
	if (BlpPath.EndsWith(TEXT(".tga"), ESearchCase::IgnoreCase))
	{
		BlpPath = BlpPath.Left(BlpPath.Len() - 4) + TEXT(".blp");
	}
	else if (BlpPath.EndsWith(TEXT(".png"), ESearchCase::IgnoreCase))
	{
		BlpPath = BlpPath.Left(BlpPath.Len() - 4) + TEXT(".blp");
	}
	else if (!BlpPath.EndsWith(TEXT(".blp"), ESearchCase::IgnoreCase))
	{
		BlpPath += TEXT(".blp");
	}

	// Read BLP file from MPQ
	TArray<uint8> BlpData;
	if (!MpqManager->ReadFile(BlpPath, BlpData))
	{
		UE_LOG(LogWowFrame, Warning, TEXT("Failed to read UI texture: %s"), *BlpPath);
		return nullptr;
	}

	// Parse BLP
	FBlpTexture BlpTexture = FBlpParser::Parse(BlpData);
	if (!BlpTexture.bIsValid)
	{
		UE_LOG(LogWowFrame, Warning, TEXT("Failed to parse UI texture: %s"), *BlpPath);
		return nullptr;
	}

	// Create UTexture2D
	// Build 12340 clamps minimap tiles. The opposite edge is unrelated terrain.
	const int32 Wrap = BlpPath.StartsWith(TEXT("Textures\\Minimap\\")) ? 0 : INDEX_NONE;
	UTexture2D* Texture = FWowTextureFactory::CreateTexture(BlpTexture, TexturePath, false, true, Wrap);
	if (!Texture)
	{
		UE_LOG(LogWowFrame, Warning, TEXT("Failed to create UI texture: %s"), *BlpPath);
		return nullptr;
	}

	// Cache the texture
	AssetCache->CacheTexture(TexturePath, Texture);
	TextureCache.Add(TexturePath, Texture);

	UE_LOG(LogWowFrame, Verbose, TEXT("Loaded UI texture: %s (%dx%d)"),
		*TexturePath, Texture->GetSizeX(), Texture->GetSizeY());

	return Texture;
}

int64 FWowFrameManager::CreateDebugFrame(const FString& Name, float Width, float Height, float X, float Y)
{
	// Create a simple debug frame with a background and text
	FWowFrameDef DebugDef;
	DebugDef.Name = Name;
	DebugDef.Type = EWowFrameType::Frame;
	DebugDef.Width = Width;
	DebugDef.Height = Height;
	DebugDef.Strata = EWowFrameStrata::DIALOG;
	DebugDef.FrameLevel = 10;

	// Add anchor to position it
	FWowAnchor Anchor;
	Anchor.Point = EWowAnchorPoint::TOPLEFT;
	Anchor.RelativePoint = EWowAnchorPoint::TOPLEFT;
	Anchor.OffsetX = X;
	Anchor.OffsetY = Y;
	DebugDef.Anchors.Add(Anchor);

	// Add a backdrop for visual feedback
	FWowBackdrop Backdrop;
	// For now, create a debug frame without backdrop since we need texture files
	// A real implementation would load Interface/DialogFrame/UI-DialogBox-Background.blp

	// Add a text layer to show the frame name
	FWowLayer TextLayer;
	TextLayer.Level = EWowDrawLayer::OVERLAY;

	FWowFontStringElement DebugText;
	DebugText.Name = Name + TEXT("_Text");
	DebugText.Text = Name + FString::Printf(TEXT(" (%.0fx%.0f)"), Width, Height);
	DebugText.FontHeight = 12.f;
	DebugText.Color = FLinearColor::Yellow;
	DebugText.JustifyH = TEXT("CENTER");

	// Center the text in the frame
	FWowAnchor TextAnchor;
	TextAnchor.Point = EWowAnchorPoint::CENTER;
	TextAnchor.RelativePoint = EWowAnchorPoint::CENTER;
	DebugText.Anchors.Add(TextAnchor);

	TextLayer.FontStrings.Add(DebugText);
	DebugDef.Layers.Add(TextLayer);

	int64 Handle = CreateFrame(DebugDef);
	UE_LOG(LogWowFrame, Warning, TEXT("Created debug frame '%s' [%lld] at (%.0f,%.0f) size %.0fx%.0f"),
		*Name, Handle, X, Y, Width, Height);

	return Handle;
}

void FWowFrameManager::UpdateFrameVisibility(int64 Handle)
{
    auto* Entry=Frames.Find(Handle);
    if(!Entry || !Entry->Widget.IsValid()) return;
    bool Visible=IsFrameHierarchyShown(Handle);
    // An unpositioned structural frame can own regions anchored elsewhere.
    // Its canvas stays transparent while those regions and their children paint.
    bool bAllowed = !WorldCinematicFrame.IsSet();
    int32 Depth=0;
    for(int64 Ancestor=Handle;Visible && Ancestor>=0 && Depth++<64;Ancestor=GetParentHandle(Ancestor))
    {
        const auto* Parent=Frames.Find(Ancestor);
        if(!Parent) break;
        if (WorldCinematicFrame.IsSet() && Ancestor == WorldCinematicFrame.GetValue()) bAllowed = true;
        if(!Parent->Def.bVirtual && !Parent->Def.bSetAllPoints && Parent->Def.Anchors.IsEmpty() && !HasExternalRegionAnchors(Parent->Def)) Visible=false;
        if(!Parent->Def.Parent.IsEmpty() && Parent->ParentHandle<0) Visible=false;
    }
    // The raised panel owns its Slate hit path, so clicks pass to the viewport
    // rather than hitting a native widget painted below it.
    const auto Shown = FrameAboveNativeWindows == Handle ? ESlateVisibility::Visible : ESlateVisibility::SelfHitTestInvisible;
    Entry->Widget->SetVisibility(Visible && bAllowed ? Shown : ESlateVisibility::Collapsed);
}

void FWowFrameManager::SetWorldCinematicFrame(TOptional<int64> Handle)
{
    if (Handle.IsSet() && !WorldCinematicFrame.IsSet())
    {
        if (MovingFrame >= 0) StopFrameMovement(MovingFrame);
        DraggingSlider = DraggingColorSelect = DraggingFrame = HyperlinkPressedFrame = -1;
    }
    WorldCinematicFrame = Handle;
    SyncChildVisibility();
}

void FWowFrameManager::SyncChildVisibility()
{
    // FrameXML owns Show/Hide state, including action bars and flash regions.
    // Reconcile native widgets without changing the Lua-visible definitions.
    for(const auto& Pair:Frames) UpdateFrameVisibility(Pair.Key);
}

void FWowFrameManager::SetCooldown(int64 Handle, double StartTime, double Duration)
{
	auto* Overlay = CooldownOverlayWidgets.FindRef(Handle).Get();
	const double EndTime = StartTime + Duration;
	if (!FMath::IsFinite(EndTime) || Duration <= 0.0 || EndTime <= FPlatformTime::Seconds())
	{
		CooldownEnds.Remove(Handle);
		if (Overlay) Overlay->SetVisibility(ESlateVisibility::Collapsed);
		return;
	}

	if (!Overlay)
	{
		auto* Container = Cast<UCanvasPanel>(GetWidgetForHandle(Handle));
		if (!Container) return;
		Overlay = NewObject<UNativeWidgetHost>(Container);
		Overlay->SetContent(SNew(SWowCooldownSwipe));
		auto* Slot = Container->AddChildToCanvas(Overlay);
		Slot->SetAnchors(FAnchors(0, 0, 1, 1));
		Slot->SetOffsets(FMargin(0));
		CooldownOverlayWidgets.Add(Handle, Overlay);
	}

	auto Swipe = StaticCastSharedPtr<SWowCooldownSwipe>(Overlay->GetContent());
	if (!Swipe)
	{
		Swipe = SNew(SWowCooldownSwipe);
		Overlay->SetContent(Swipe.ToSharedRef());
	}
	Swipe->SetInterval(StartTime, Duration);
	Overlay->SetVisibility(ESlateVisibility::HitTestInvisible);
	CooldownEnds.Add(Handle, EndTime);
}

void FWowFrameManager::TickCooldowns()
{
	const double Now = FPlatformTime::Seconds();
	for (auto It = CooldownEnds.CreateIterator(); It; ++It)
	{
		if (Now < It.Value()) continue;
		if (auto* Overlay = CooldownOverlayWidgets.FindRef(It.Key()).Get())
			Overlay->SetVisibility(ESlateVisibility::Collapsed);
		It.RemoveCurrent();
	}
}

void FWowFrameManager::AddMessage(int64 Handle, const FString& Text, FLinearColor Color, int32 Id,
	bool bBackfill, int32 AccessId, int32 ExtraData)
{
	if (Text.IsEmpty() || !Frames.Contains(Handle)) return;
	auto& State = MessageFrames.FindOrAdd(Handle);
	if (State.Lines.Num() >= State.Limit)
		State.Lines.RemoveAt(0, State.Lines.Num() - State.Limit + 1);
	FMessage Line{Text, Color, Id, FPlatformTime::Seconds(), AccessId, ExtraData};
	if (bBackfill)
		State.Lines.Insert(MoveTemp(Line), 0);
	else
	{
		State.Lines.Add(MoveTemp(Line));
		if (State.Offset > 0)
			State.Offset = FMath::Min(State.Offset + 1, State.Lines.Num() - 1);
	}
	DrawMessages(Handle);
}

int32 FWowFrameManager::CountMessages(int64 Handle, int32 AccessId) const
{
	const auto* State = MessageFrames.Find(Handle);
	if (!State) return 0;
	if (AccessId == 0) return State->Lines.Num();
	int32 Count = 0;
	for (const auto& Line : State->Lines)
		if (Line.AccessId == AccessId) ++Count;
	return Count;
}

const FWowFrameManager::FMessage* FWowFrameManager::FindMessage(int64 Handle, int32 Index, int32 AccessId) const
{
	const auto* State = MessageFrames.Find(Handle);
	if (!State || Index < 1 || Index > State->Lines.Num()) return nullptr;
	if (AccessId == 0) return &State->Lines[Index - 1];
	for (const auto& Line : State->Lines)
		if (Line.AccessId == AccessId && --Index == 0) return &Line;
	return nullptr;
}

void FWowFrameManager::RemoveMessagesByAccessId(int64 Handle, int32 AccessId)
{
	auto* State = MessageFrames.Find(Handle);
	if (!State) return;
	if (State->Lines.RemoveAll([AccessId](const FMessage& Line) { return Line.AccessId == AccessId; }) > 0)
	{
		State->Offset = 0;
		DrawMessages(Handle);
	}
}

void FWowFrameManager::UpdateMessageColorById(int64 Handle, int32 TypeId, const FLinearColor& Color)
{
	auto* State = MessageFrames.Find(Handle);
	if (!State || !TypeId) return;
	bool bChanged = false;
	for (FMessage& Line : State->Lines)
	{
		if (Line.Id != TypeId || Line.Color == Color) continue;
		Line.Color = Color;
		bChanged = true;
	}
	if (bChanged) DrawMessages(Handle);
}

void FWowFrameManager::SetChecked(int64 Handle,bool Checked)
{
	if(Checked) CheckedFrames.Add(Handle); else CheckedFrames.Remove(Handle);
    if(const auto* Def=GetFrameDef(Handle); Def && (!Def->CheckedTexture.IsEmpty() || Def->ButtonTextureRegions.Contains(TEXT("Checked"))))
        EnsureButtonTexture(Handle,TEXT("Checked"));
    RefreshButtonVisuals(Handle);
}

void FWowFrameManager::ScrollMessages(int64 Handle,int32 Offset,bool Absolute)
{
	auto& State=MessageFrames.FindOrAdd(Handle);
	if (!Absolute && Offset>0 && State.AtTop) return;
	State.Offset=FMath::Clamp(Absolute?Offset:State.Offset+Offset,0,FMath::Max(State.Lines.Num()-1,0));
	DrawMessages(Handle);
}

namespace
{
float MessageTextAspect(const FWowFrameDef* Def,const FVector2D& Viewport)
{
    if(!Def || Def->Type!=EWowFrameType::ScrollingMessageFrame || Viewport.Y<=0) return 1.f;
    // Wrath scales chat glyph advances horizontally relative to a 4:3 viewport.
    return FMath::Max(1.0,Viewport.X*.75/Viewport.Y);
}

float MessageOpacity(const FWowFrameManager::FMessageState& State,const FWowFrameManager::FMessage& Line,double Now)
{
    if(!State.Fading || State.Offset>0) return 1; const double Fade=Now-Line.At-State.TimeVisible; if(Fade<=0) return 1;
    return State.FadeDuration>0?FMath::Clamp(1.f-float(Fade/State.FadeDuration),0.f,1.f):0;
}
}
void FWowFrameManager::TickMessages(double Now)
{
    for(auto& Pair:MessageFrames)
    {
        auto& State=Pair.Value; if(State.Lines.IsEmpty()) continue;
        // Existing history must reflow even when no new message arrives (or
        // fading is disabled), including after resizing a docked chat window.
        if(IsFrameDrawn(Pair.Key))
        {
            const auto R=GetLayoutRect(Pair.Key);
            const float Scale=FMath::Max(.001f,GetEffectiveFrameScale(Pair.Key));
            const FVector2D Size(R.Z/Scale,R.W/Scale);
            const float TextScale=RawViewportScale/UIScale;
            if(!State.LayoutSize.Equals(Size,.01f) || State.AppliedFontScale!=UIScale ||
                !FMath::IsNearlyEqual(State.TextLayoutScale,TextScale) ||
                !FMath::IsNearlyEqual(State.ViewportTextAspect,MessageTextAspect(GetFrameDef(Pair.Key),LayoutViewport)))
                DrawMessages(Pair.Key,Now);
        }
        if(!State.Fading) continue;
        const auto* Def=GetFrameDef(Pair.Key);
        if(Def && Def->Type==EWowFrameType::MessageFrame && State.Lines.RemoveAll([&](const FMessage& Line){return Now-Line.At>=State.TimeVisible+State.FadeDuration;})>0) {DrawMessages(Pair.Key,Now); continue;}
        for(int32 I=0;I<State.Widgets.Num();++I) if(auto* Text=State.Widgets[I].Get()) {const int32 Index=State.Lines.Num()-1-State.Offset-I; if(State.Lines.IsValidIndex(Index)) Text->SetRenderOpacity(MessageOpacity(State,State.Lines[Index],Now));}
    }
}
void FWowFrameManager::SetMessageFont(int64 Handle, const FString& Path, float Height)
{
	auto* State = MessageFrames.Find(Handle);
	if (!State || (State->FontPath == Path && State->FontHeight == Height)) return;
	State->FontPath = Path;
	State->FontHeight = Height;
	State->AppliedFontScale = 0;
	if (!State->Lines.IsEmpty()) DrawMessages(Handle);
}

void FWowFrameManager::DrawMessages(int64 Handle,double Now)
{
	if(Now<0) Now=FPlatformTime::Seconds();
	auto* Canvas=Cast<UCanvasPanel>(GetWidgetForHandle(Handle)); if(!Canvas) return;
	auto& State=MessageFrames.FindOrAdd(Handle); const auto R=GetLayoutRect(Handle);
	const auto* Def=GetFrameDef(Handle);
	const bool bScrollingFrame=Def && Def->Type==EWowFrameType::ScrollingMessageFrame;
	// GetLayoutRect includes inherited frame scale. Children of this canvas
	// already inherit that transform, so their geometry is in local units.
	const float FrameScale=FMath::Max(.001f,GetEffectiveFrameScale(Handle));
	State.LayoutSize=FVector2D(R.Z/FrameScale,R.W/FrameScale);
	// Def.Scale is a render transform, not part of Slate's text layout scale.
	State.TextLayoutScale=RawViewportScale/UIScale;
	State.ViewportTextAspect=MessageTextAspect(Def,LayoutViewport);
	const float Height=FMath::Max(float(State.LayoutSize.Y),1.f),Width=FMath::Max(float(State.LayoutSize.X),1.f);
	const FString FontName = State.FontPath.IsEmpty() && Def ? Def->MessageFont : State.FontPath;
	const float FontHeight = State.FontHeight>0 ? State.FontHeight : FontManager ? FontManager->GetFontSize(FontName) : 12;
	const float RowSpacing = FontHeight+2;
	const int32 Visible=FMath::Clamp(FMath::CeilToInt(Height/RowSpacing),1,30);
	// FrameXML anchors the chat controls outside this frame. Only the message
	// content is clipped, so the adjacent buttons remain visible and usable.
	if (!State.Content.IsValid())
	{
		auto* Content=NewObject<UCanvasPanel>(Canvas);
		Content->SetVisibility(ESlateVisibility::HitTestInvisible);
		Content->SetClipping(EWidgetClipping::ClipToBounds);
		auto* ContentSlot=Canvas->AddChildToCanvas(Content);
		ContentSlot->SetAnchors(FAnchors(0,0,1,1));
		ContentSlot->SetOffsets(FMargin(0));
		ContentSlot->SetZOrder(200);
		State.Content=Content;
	}
	auto* Content=State.Content.Get();
	const int32 Existing = State.Widgets.Num();
	while(State.Widgets.Num()<Visible)
	{
		auto* Text=CreateTextBlock(Content); Text->SetVisibility(ESlateVisibility::HitTestInvisible);
		Text->SetRenderTransformPivot(FVector2D::ZeroVector);
		CastChecked<UWowTextBlock>(Text)->SetNonSpaceWrapping(State.NonSpaceWrap);
		Text->SetJustification(Def && Def->MessageJustifyH==TEXT("CENTER")?ETextJustify::Center:Def && Def->MessageJustifyH==TEXT("RIGHT")?ETextJustify::Right:ETextJustify::Left); Text->SetAutoWrapText(false);
		Content->AddChildToCanvas(Text); State.Widgets.Add(Text);
	}
	// Update already displayed history on SetFont. New pooled rows use the
	// same face and size as existing ones, including after a UI-scale change.
	const int32 FirstFontRow = State.AppliedFontScale == UIScale ? Existing : 0;
	if (FirstFontRow < State.Widgets.Num())
	{
		const float Pixels = FMath::Max(1.f,FontHeight*UIScale);
		FSlateFontInfo Font = GetDefault<UTextBlock>()->GetFont();
		if (FontManager) Font = FontName.IsEmpty() ? FontManager->GetDefaultFont(Pixels) : FontManager->GetFont(FontName,Pixels);
		else Font.Size = FMath::Max(1,FMath::RoundToInt(Pixels*.75f));
		// Arial Narrow's stock padded and rounded glyph advances measure wider than Slate's.
		State.FontWidthFactor=bScrollingFrame &&
			Font.TypefaceFontName==FName(TEXT("ARIALN")) ? 1.25f : 1.f;
		for (int32 I=FirstFontRow; I<State.Widgets.Num(); ++I)
			if (auto* Label=State.Widgets[I].Get())
			{
				Label->SetFont(Font);
				Label->SetShadowColorAndOpacity(State.ShadowColor);
				Label->SetShadowOffset(State.ShadowOffset*UIScale);
			}
		State.AppliedFontScale = UIScale;
	}
	State.TextAspect=State.ViewportTextAspect*State.FontWidthFactor;
	// Wrap in the row's untransformed coordinates. The clipping canvas stays in viewport units.
	const float RowWidth=Width*UIScale/State.TextAspect;
	const float ContinuationIndent=State.Indented?24.f*UIScale/State.FontWidthFactor:0.f;
	const float ViewHeight=Height*UIScale;
	float RemainingHeight=ViewHeight;
	State.Displayed=0;
	State.AtTop=false;
	for(int32 I=0; I<State.Widgets.Num(); ++I) if(auto* Text=State.Widgets[I].Get())
	{
		const int32 Index=State.Lines.Num()-1-State.Offset-I;
		if(I>=Visible || Index<0 || RemainingHeight<=0) { Text->SetVisibility(ESlateVisibility::Collapsed); continue; }
		auto* Label=CastChecked<UWowTextBlock>(Text);
		Label->SetContinuationIndent(ContinuationIndent);
		const auto& Line=State.Lines[Index]; Text->SetText(FText::FromString(Line.Text)); UWowTextBlock::SetWowTextColor(*Text, Line.Color);
		Text->SetWrapTextAt(RowWidth);
		Text->SetRenderScale(FVector2D(State.TextAspect,1));
		Label->TakeWidget(); Label->RefreshRichStyle(UIScale);
		const float RowHeight=FMath::Max(RowSpacing*UIScale,Label->MeasureRenderedText(State.TextLayoutScale).Y);
		// Wrath fits whole messages, while the first entry can exceed the viewport.
		if(bScrollingFrame && I>0 && RowHeight>RemainingHeight+UE_KINDA_SMALL_NUMBER)
		{
			Text->SetVisibility(ESlateVisibility::Collapsed);
			RemainingHeight=0;
			continue;
		}
		const float Y=State.InsertTop?ViewHeight-RemainingHeight:RemainingHeight-RowHeight;
		RemainingHeight-=RowHeight;
		++State.Displayed;
		State.AtTop=Index==0;
		if(auto* Slot=Cast<UCanvasPanelSlot>(Text->Slot)) { Slot->SetAnchors(FAnchors(0,0)); Slot->SetAlignment(FVector2D::ZeroVector); Slot->SetPosition(FVector2D(0,Y)); Slot->SetSize(FVector2D(RowWidth,RowHeight)); Slot->SetZOrder(200); }
		Text->SetRenderOpacity(MessageOpacity(State,Line,Now)); Text->SetVisibility(ESlateVisibility::HitTestInvisible);
	}
}

bool FWowFrameManager::MessageHyperlinkAt(int64 Handle,FVector2D Screen,FString& Data,FString& Text)
{
    const auto* State=MessageFrames.Find(Handle); if(!State || !State->Hyperlinks || !IsFrameDrawn(Handle)) return false;
    const auto Rect=GetLayoutRect(Handle); const float Scale=GetScreenScale();
    const FVector2D Point=Screen/FMath::Max(.001f,Scale)-FVector2D(Rect.X,Rect.Y);
    if(Point.X<0 || Point.Y<0 || Point.X>=Rect.Z || Point.Y>=Rect.W) return false;
    const FVector2D Native=Point*UIScale/FMath::Max(.001f,GetEffectiveFrameScale(Handle));
    for(const auto& Widget:State->Widgets) if(auto* Label=Cast<UWowTextBlock>(Widget.Get()); Label && Label->IsVisible() && Label->GetRenderOpacity()>0)
        if(const auto* Slot=Cast<UCanvasPanelSlot>(Label->Slot))
        {
            FVector2D Local=Native-Slot->GetPosition();
            Local.X/=State->TextAspect;
            if(const auto Link=Label->HyperlinkAt(Local); Link.IsSet()) {Data=Link->Data; Text=Link->Text; return true;}
        }
    return false;
}
bool FWowFrameManager::MessageHyperlinkPoint(int64 Handle,const FString& Data,FVector2D& Screen)
{
    const auto* State=MessageFrames.Find(Handle); if(!State || !State->Hyperlinks || !IsFrameDrawn(Handle)) return false;
    const auto Rect=GetLayoutRect(Handle); const float Scale=GetScreenScale(),Owner=GetEffectiveFrameScale(Handle);
    for(const auto& Widget:State->Widgets) if(auto* Label=Cast<UWowTextBlock>(Widget.Get()); Label && Label->IsVisible() && Label->GetRenderOpacity()>0)
    {
        Label->ForceLayoutPrepass(); const auto* Slot=Cast<UCanvasPanelSlot>(Label->Slot); if(!Slot) continue;
        for(const auto& Hit:Label->HyperlinkRects()) if(Hit.Link.Data==Data)
        {
            const FVector2D Center((Hit.Rect.X+Hit.Rect.Z*.5)*State->TextAspect,Hit.Rect.Y+Hit.Rect.W*.5);
            const FVector2D Local=(Slot->GetPosition()+Center)*Owner/FMath::Max(.001f,UIScale);
            if(Local.X<0 || Local.Y<0 || Local.X>=Rect.Z || Local.Y>=Rect.W) continue;
            Screen=(FVector2D(Rect.X,Rect.Y)+Local)*Scale;
            if(HitTestFrames(Screen.X,Screen.Y)==Handle) return true;
        }
    }
    return false;
}

void FWowFrameManager::DebugDumpLayout() const
{
	if (!UE_LOG_ACTIVE(LogWowFrame, Verbose)) return;
	// Dump key WoW UI frames with expected vs actual sizes
	static const TCHAR* KeyFrames[] = {
		TEXT("UIParent"), TEXT("PlayerFrame"), TEXT("TargetFrame"),
		TEXT("MainMenuBar"), TEXT("MainMenuBarArtFrame"), TEXT("MinimapCluster"),
		TEXT("Minimap"), TEXT("ActionButton1"), TEXT("MultiBarBottomLeft"),
		TEXT("ChatFrame1"), TEXT("BuffFrame"), TEXT("CastingBarFrame"),
	};

	UE_LOG(LogWowFrame, Verbose, TEXT("═══════════ LAYOUT DEBUG DUMP ═══════════"));
	UE_LOG(LogWowFrame, Verbose, TEXT("UIScale=%.3f  RootCanvas=%p  TotalFrames=%d"),
		UIScale, RootCanvas.Get(), Frames.Num());

	for (const TCHAR* FrameName : KeyFrames)
	{
		const int64* HandlePtr = NameToHandle.Find(FrameName);
		if (!HandlePtr) {
			UE_LOG(LogWowFrame, Verbose, TEXT("  %-25s  NOT FOUND"), FrameName);
			continue;
		}

		const FFrameEntry* Entry = Frames.Find(*HandlePtr);
		if (!Entry) continue;

		const FWowFrameDef& Def = Entry->Def;
		UWidget* W = Entry->Widget.IsValid() ? Entry->Widget.Get() : nullptr;

		// Get stored rect
		const FFrameRect* Rect = FrameRects.Find(FrameName);
		float RX = Rect ? Rect->X : -1, RY = Rect ? Rect->Y : -1;
		float RW = Rect ? Rect->W : -1, RH = Rect ? Rect->H : -1;

		// Get actual slot info
		FString SlotInfo = TEXT("no widget");
		if (W)
		{
			UCanvasPanelSlot* Slot = Cast<UCanvasPanelSlot>(W->Slot);
			if (Slot)
			{
				FVector2D Pos = Slot->GetPosition();
				FVector2D Size = Slot->GetSize();
				FAnchors Anch = Slot->GetAnchors();
				SlotInfo = FString::Printf(TEXT("slot=(%.0f,%.0f) sz=(%.0f,%.0f) anch=(%.1f,%.1f,%.1f,%.1f) vis=%d clip=%d"),
					Pos.X, Pos.Y, Size.X, Size.Y,
					Anch.Minimum.X, Anch.Minimum.Y, Anch.Maximum.X, Anch.Maximum.Y,
					(int32)W->GetVisibility(), (int32)W->GetClipping());
			}
			else
			{
				SlotInfo = TEXT("no slot");
			}
		}

		UE_LOG(LogWowFrame, Verbose, TEXT("  %-25s  rect=(%.0f,%.0f,%.0f,%.0f) hidden=%d setAll=%d parent='%s' %s"),
			FrameName, RX, RY, RW, RH, Def.bHidden, Def.bSetAllPoints, *Def.Parent, *SlotInfo);
	}

	if (RootCanvas.IsValid())
	{
		const auto RootGeometry = RootCanvas->GetCachedGeometry();
		for (const auto& Pair : NamedTextureWidgets)
		{
			UWidget* Image = Pair.Value.Get();
			if (!Image) continue;
			bool bVisible = true;
			for (UWidget* W = Image; W; W = W->GetParent())
				if (W->GetVisibility() == ESlateVisibility::Collapsed || W->GetVisibility() == ESlateVisibility::Hidden) { bVisible = false; break; }
			if (!bVisible) continue;
			const auto Geometry = Image->GetCachedGeometry();
			const auto P = RootGeometry.AbsoluteToLocal(Geometry.LocalToAbsolute(FVector2D::ZeroVector)) / UIScale;
			const auto End = RootGeometry.AbsoluteToLocal(Geometry.LocalToAbsolute(Geometry.GetLocalSize())) / UIScale;
			if ((P.X < 760 && End.X > 600 && P.Y < 420 && End.Y > 350) || (End.X - P.X > 600 && End.Y - P.Y < 100))
				UE_LOG(LogWowFrame, Verbose, TEXT("HudRegion: %s owner=%s actual=(%.1f,%.1f,%.1f,%.1f)"),
					*Pair.Key, *RegionOwners.FindRef(Pair.Key), P.X, P.Y, End.X-P.X, End.Y-P.Y);
		}
	}
	UE_LOG(LogWowFrame, Verbose, TEXT("═══════════ END LAYOUT DUMP ═══════════"));
}

// ── Mouse Hit-Testing & Click Dispatch ───────────────────────────────────────

int64 FWowFrameManager::HitTestFrames(float ScreenX, float ScreenY,bool ForWheel) const
{
    // OnUpdate animations can invalidate geometry before the pointer pass.
    // Rebuild the full cache so movement never becomes a spurious OnLeave.
    if(bLayoutDirty) const_cast<FWowFrameManager*>(this)->RefreshLayout();
    const float X = ScreenX / RawViewportScale, Y = ScreenY / RawViewportScale;
    int64 Best = -1;
    int32 BestZ = MIN_int32;
    bool bBestAboveNative = false;
    const auto* OverlayWidget = GetWidgetForHandle(FrameAboveNativeWindows);
    const auto* Overlay = OverlayWidget ? OverlayWidget->GetParent() : nullptr;
    const bool bOverlayVisible = Overlay && Overlay->IsVisible();
    for (const auto& Pair : Frames)
    {
        const auto& Entry = Pair.Value;
        if(!Entry.Widget.IsValid()) continue;
        if(!IsFrameMouseEnabled(Pair.Key) && !(ForWheel && Entry.bMouseWheelEnabled))
        {
            FString Data,Text;
            if(!const_cast<FWowFrameManager*>(this)->MessageHyperlinkAt(Pair.Key,FVector2D(ScreenX,ScreenY),Data,Text)) continue;
        }
        bool Visible = true;
        bool bAboveNative = false;
        int64 Ancestor = Pair.Key, Descendant=-1;
        for (int32 Depth = 0; Ancestor >= 0 && Depth < 64; ++Depth)
        {
            const auto* Parent = Frames.Find(Ancestor);
            if (!Parent) break;
            bAboveNative |= Ancestor == FrameAboveNativeWindows;
            if (Parent->Def.bHidden || (Parent->Widget.IsValid() && Parent->Widget->GetVisibility() == ESlateVisibility::Collapsed)) { Visible = false; break; }
            if(Parent->Def.Type==EWowFrameType::ScrollFrame && GetScrollChild(Ancestor)==Descendant)
                if(const auto* Clip=FrameRects.Find(Parent->Def.Name); Clip && (X<Clip->X || X>Clip->X+Clip->W || Y<Clip->Y || Y>Clip->Y+Clip->H)) { Visible=false; break; }
            Descendant=Ancestor; Ancestor = Parent->ParentHandle;
        }
        if (!Visible || (bAboveNative && !bOverlayVisible)) continue;
        const auto* Rect = FrameRects.Find(Entry.Def.Name);
        const auto Insets=Entry.Def.HitInsets*GetEffectiveFrameScale(Pair.Key);
        if (!Rect || X < Rect->X+Insets.X || X > Rect->X+Rect->W-Insets.Y || Y < Rect->Y+Insets.Z || Y > Rect->Y+Rect->H-Insets.W) continue;
        const int32 Z = static_cast<int32>(Entry.Def.Strata) * 1000 + Entry.Def.FrameLevel;
        if (bAboveNative != bBestAboveNative ? bAboveNative : Z > BestZ || (Z == BestZ && Pair.Key > Best))
        {
            Best = Pair.Key;
            BestZ = Z;
            bBestAboveNative = bAboveNative;
        }
    }
    return Best;
}
bool FWowFrameManager::IsMouseOverFrame(int64 Handle, float TopOffset, float BottomOffset, float LeftOffset, float RightOffset) const
{
	const FFrameEntry* Entry = Frames.Find(Handle);
	if (!Entry || !Entry->Widget.IsValid())
	{
		return false;
	}

	if (Entry->Widget->GetVisibility() == ESlateVisibility::Collapsed)
	{
		return false;
	}

	// Mouse handlers may move a child region before asking IsMouseOver().
	// Resolve this frame again after that cache invalidation.
	const FFrameRect CurrentRect=const_cast<FWowFrameManager*>(this)->GetFrameRect(Entry->Def.Name);
	const FFrameRect* Rect=&CurrentRect;
	if (Rect->W <= 0.f || Rect->H <= 0.f || RawViewportScale <= 0.f)
	{
		return false;
	}

	if (!FSlateApplication::IsInitialized())
	{
		return false;
	}

	const FVector2D CursorPos = LastPointerPosition;
	const float WowX = CursorPos.X / RawViewportScale;
	const float WowY = CursorPos.Y / RawViewportScale;

	const float Left = Rect->X + LeftOffset;
	const float Right = Rect->X + Rect->W + RightOffset;
	const float Top = Rect->Y - TopOffset;
	const float Bottom = Rect->Y + Rect->H - BottomOffset;
	return WowX >= Left && WowX <= Right && WowY >= Top && WowY <= Bottom;
}

void FWowFrameManager::TickWidgetEvents()
{
    SyncEditFocus();
    TickMessages(FPlatformTime::Seconds());
    if(EventSystem && FPlatformTime::Seconds()>=NextScrollRangeCheck)
    {
        NextScrollRangeCheck=FPlatformTime::Seconds()+.1;
        const auto Children=ScrollChildHandles;
        for(const auto& Pair:Children) if(IsFrameDrawn(Pair.Key) && EventSystem->HasFrameScript(Pair.Key,TEXT("OnScrollRangeChanged")))
        {
            const float Range=GetVerticalScrollRange(Pair.Key); const auto* Previous=LastScrollRanges.Find(Pair.Key);
            if(!Previous || !FMath::IsNearlyEqual(*Previous,Range,.5f))
            { LastScrollRanges.Add(Pair.Key,Range); EventSystem->RunFrameScript(Pair.Key,TEXT("OnScrollRangeChanged"),{TEXT("0"),FString::SanitizeFloat(Range)}); }
        }
    }
	// Poll EditBox widgets for text changes
	for (auto& Pair : EditBoxWidgets)
	{
		if (!Pair.Value.IsValid()) continue;
		FString CurrentText = Pair.Value->GetText().ToString();
		if(NumericEditBoxes.Contains(Pair.Key)) {FString Digits; for(TCHAR C:CurrentText) if(C>='0' && C<='9') Digits.AppendChar(C); CurrentText=MoveTemp(Digits);}
		if(const auto* Limit=EditBoxMaxLetters.Find(Pair.Key); Limit && *Limit>0 && CurrentText.Len()>*Limit) CurrentText.LeftInline(*Limit);
		if(const auto* Limit=EditBoxMaxBytes.Find(Pair.Key); Limit && *Limit>0)
			while(CurrentText.Len() && FTCHARToUTF8(*CurrentText).Length()>*Limit) CurrentText.LeftChopInline(1);
		if(CurrentText!=Pair.Value->GetText().ToString()) Pair.Value->SetText(FText::FromString(CurrentText));
		FString* LastText = EditBoxLastText.Find(Pair.Key);
		if (!LastText)
		{
			EditBoxLastText.Add(Pair.Key, CurrentText);
		}
		else if (*LastText != CurrentText)
		{
			*LastText = CurrentText;
			if (EventSystem)
			{
				EventSystem->RunFrameScript(Pair.Key, TEXT("OnTextChanged"),{TEXT("1")});
			}
		}
	}

	TArray<int64> Editors; MultiLineEditBoxWidgets.GetKeys(Editors);
	for(const int64 Handle:Editors)
	{
		auto* Edit=GetMultiLineEditBoxWidget(Handle); if(!Edit || !IsFrameHierarchyShown(Handle)) continue;
		FString Text=Edit->LuaText();
		if(NumericEditBoxes.Contains(Handle)) {FString Digits; for(TCHAR C:Text) if(C>='0' && C<='9') Digits.AppendChar(C); Text=MoveTemp(Digits);}
		if(const auto* Limit=EditBoxMaxLetters.Find(Handle); Limit && *Limit>0 && Text.Len()>*Limit) Text.LeftInline(*Limit);
		if(const auto* Limit=EditBoxMaxBytes.Find(Handle); Limit && *Limit>0) while(Text.Len() && FTCHARToUTF8(*Text).Length()>*Limit) Text.LeftChopInline(1);
		if(Text!=Edit->LuaText()) Edit->SetText(FText::FromString(Text));
		const bool Changed=!EditBoxLastText.Contains(Handle) || EditBoxLastText[Handle]!=Text;
		EditBoxLastText.Add(Handle,Text);
		FVector4 Cursor; float TextHeight=0;
		if(Edit->MeasureEditor(Cursor,TextHeight))
		{
			const float Scale=FMath::Max(UIScale,.001f); Cursor/=Scale;
			const auto Rect=GetLayoutRect(Handle); const float LocalScale=GetEffectiveFrameScale(Handle);
			if(!Edit->IsChatEditor()) SetFrameSize(Handle,Rect.Z/LocalScale,FMath::Max(EditBoxMinimumHeight.FindRef(Handle),TextHeight/Scale));
			if(Changed || !EditBoxLastCursor.Contains(Handle) || !EditBoxLastCursor[Handle].Equals(Cursor,.1f))
			{
				EditBoxLastCursor.Add(Handle,Cursor);
				if(EventSystem) EventSystem->RunFrameScript(Handle,TEXT("OnCursorChanged"),{FString::SanitizeFloat(Cursor.X),FString::SanitizeFloat(Cursor.Y),FString::SanitizeFloat(Cursor.Z),FString::SanitizeFloat(Cursor.W)});
			}
		}
		if(Changed && EventSystem) EventSystem->RunFrameScript(Handle,TEXT("OnTextChanged"),{TEXT("1")});
	}

	// Poll Slider widgets for value changes
	for (auto& Pair : SliderWidgets)
	{
		if (!Pair.Value.IsValid()) continue;
		float CurrentValue = GetSliderValue(Pair.Key);
		float* LastValue = SliderLastValue.Find(Pair.Key);
		if (!LastValue)
		{
			SliderLastValue.Add(Pair.Key, CurrentValue);
		}
		else if (!FMath::IsNearlyEqual(*LastValue, CurrentValue))
		{
			*LastValue = CurrentValue; SetSliderValue(Pair.Key,CurrentValue); CurrentValue=GetSliderValue(Pair.Key);
            if (EventSystem)
			{
				EventSystem->RunFrameScript(Pair.Key, TEXT("OnValueChanged"),
					{FString::Printf(TEXT("%.17g"),double(CurrentValue))});
			}
		}
	}
}

bool FWowFrameManager::DispatchEditBoxEnterPressed()
{
	for(const auto& Pair:MultiLineEditBoxWidgets) if(Pair.Value.IsValid() && IsFrameHierarchyShown(Pair.Key) && Pair.Value->HasEditFocus())
    {if(Pair.Value->IsChatEditor()) Pair.Value->ChatKey(EKeys::Enter); return true;}
	for (const auto& Pair : EditBoxWidgets)
	{
		if (!Pair.Value.IsValid()) continue;
		if (IsFrameHierarchyShown(Pair.Key) && HasEditFocus(Pair.Key))
		{
			if (EventSystem)
			{
				EventSystem->RunFrameScript(Pair.Key, TEXT("OnEnterPressed"));
			}
			return true;
		}
	}
	return false;
}

bool FWowFrameManager::DispatchEditBoxEscapePressed()
{
	for(const auto& Pair:MultiLineEditBoxWidgets) if(Pair.Value.IsValid() && IsFrameHierarchyShown(Pair.Key) && Pair.Value->HasEditFocus())
	{
		if(EventSystem) EventSystem->RunFrameScript(Pair.Key,TEXT("OnEscapePressed")); return true;
	}
	for (const auto& Pair : EditBoxWidgets)
	{
		if (!Pair.Value.IsValid()) continue;
		if (IsFrameHierarchyShown(Pair.Key) && HasEditFocus(Pair.Key))
		{
			if (EventSystem)
			{
				EventSystem->RunFrameScript(Pair.Key, TEXT("OnEscapePressed"));
			}
			return true;
		}
	}
	return false;
}

void FWowFrameManager::UpdateMouseHover(float ScreenX, float ScreenY, bool bNativeWindowUnderPointer)
{
	LastPointerPosition=FVector2D(ScreenX,ScreenY);
	UpdateFrameMovement(); UpdateSliderPointer();
    if (!bNativeWindowUnderPointer && ScreenX >= 0.f && ScreenY >= 0.f) UpdateColorSelectPointer();
	const int64 NewHover = bNativeWindowUnderPointer || ScreenX < 0.f || ScreenY < 0.f
		? -1 : HitTestFrames(ScreenX, ScreenY);

	if (NewHover != HoverFrameHandle)
	{
		const auto MotionAllowed=[&](int64 H) { const auto* B=GetButtonWidget(H); const auto* D=GetFrameDef(H); return !B || B->GetIsEnabled() || (D && D->bMotionScriptsWhileDisabled); };
		const int64 OldHover=HoverFrameHandle;
		HoverFrameHandle = NewHover;
		// The original installs the new focus before dispatching either callback.
		if (OldHover >= 0 && EventSystem && MotionAllowed(OldHover))
		{
			EventSystem->RunFrameScript(OldHover, TEXT("OnLeave"), {TEXT("0")});
		}
		RefreshButtonVisuals(OldHover); RefreshButtonVisuals(NewHover);

		// Dispatch OnEnter for the new frame
		if (HoverFrameHandle >= 0 && EventSystem && MotionAllowed(HoverFrameHandle))
		{
			EventSystem->RunFrameScript(HoverFrameHandle, TEXT("OnEnter"), {TEXT("0")});
		}
	}
    FString Data,Text; const int64 LinkFrame=MessageHyperlinkAt(NewHover,LastPointerPosition,Data,Text)?NewHover:-1;
    if(LinkFrame!=HyperlinkHoverFrame || Data!=HyperlinkHoverData)
    {
        if(EventSystem && HyperlinkHoverFrame>=0) EventSystem->RunFrameScript(HyperlinkHoverFrame,TEXT("OnHyperlinkLeave"),{HyperlinkHoverData,HyperlinkHoverText});
        HyperlinkHoverFrame=LinkFrame; HyperlinkHoverData=Data; HyperlinkHoverText=Text;
        if(EventSystem && LinkFrame>=0) EventSystem->RunFrameScript(LinkFrame,TEXT("OnHyperlinkEnter"),{Data,Text});
    }
}

void FWowFrameManager::DispatchMouseDown(int64 Handle, const FString& Button)
{
	if (!EventSystem || Handle < 0) return;
    FString LinkData,LinkText;
    HyperlinkPressedFrame=-1;
    if(MessageHyperlinkAt(Handle,LastPointerPosition,LinkData,LinkText))
    {HyperlinkPressedFrame=Handle; HyperlinkPressedData=LinkData; HyperlinkPressedButton=Button; return;}
    if(Button==TEXT("LeftButton"))
    {
        SetEditFocus(Handle,true);
    }
    BeginColorSelectDrag(Handle, Button);
    if(auto* Slider=GetSliderWidget(Handle); Slider && Button==TEXT("LeftButton")) { if(!Slider->GetIsEnabled()) return; DraggingSlider=Handle; UpdateSliderPointer(); }
    if(auto* Widget=GetButtonWidget(Handle))
	{
		if(!Widget->GetIsEnabled()) return;
		ButtonVisualStates.FindOrAdd(Handle).MousePressed=true; RefreshButtonVisuals(Handle);
	}
	EventSystem->RunFrameScript(Handle, TEXT("OnMouseDown"), {Button});
}

bool FWowFrameManager::DispatchDragStart(int64 Handle,const FString& Button)
{
    if(!EventSystem || EventSystem->GetFrameAttribute(Handle,TEXT("drag_")+Button)!=TEXT("1")) return false;
    if(const auto* B=GetButtonWidget(Handle); B && !B->GetIsEnabled()) return false;
    DraggingFrame=Handle;
    if(EventSystem->RunFrameScript(Handle,TEXT("OnDragStart"),{Button})) return true;
    DraggingFrame=-1; return false;
}

void FWowFrameManager::DispatchDragStop(int64 Handle,const FString& Button)
{
    if(EventSystem) EventSystem->RunFrameScript(Handle,TEXT("OnDragStop"),{Button});
    if(DraggingFrame==Handle) DraggingFrame=-1;
}

bool FWowFrameManager::IsFrameDragging(int64 Handle) const
{
    for(int32 Depth=0;Handle>=0 && Depth<64;++Depth,Handle=GetParentHandle(Handle)) if(Handle==DraggingFrame) return true;
    return false;
}

bool FWowFrameManager::DispatchMouseWheel(int64 Handle,float Delta)
{
    for(int32 Depth=0; Handle>=0 && Depth<64; ++Depth)
    {
        if(IsFrameMouseWheelEnabled(Handle) && EventSystem)
            return EventSystem->RunFrameScript(Handle,TEXT("OnMouseWheel"),{FString::SanitizeFloat(Delta)});
        Handle=GetParentHandle(Handle);
    }
    return false;
}

void FWowFrameManager::DispatchMouseUp(int64 Handle, const FString& Button)
{
    if (DraggingColorSelect >= 0 && ColorSelectDragButton == Button)
    {
        UpdateColorSelectPointer();
        DraggingColorSelect = -1;
    }
    if(Button==TEXT("LeftButton")) { UpdateSliderPointer(); DraggingSlider=-1; }
    const int64 LinkFrame=HyperlinkPressedFrame; HyperlinkPressedFrame=-1;
	if (!EventSystem || Handle < 0) return;
    if(LinkFrame>=0)
    {
        FString Data,Text; if(LinkFrame==Handle && Button==HyperlinkPressedButton && MessageHyperlinkAt(Handle,LastPointerPosition,Data,Text) && Data==HyperlinkPressedData)
            EventSystem->RunFrameScript(Handle,TEXT("OnHyperlinkClick"),{Data,Text,Button});
        return;
    }
	if(auto* Visual=ButtonVisualStates.Find(Handle)) { Visual->MousePressed=false; if(!Visual->PressLocked) Visual->ForcedPressed=false; RefreshButtonVisuals(Handle); }
	if(auto* Widget=GetButtonWidget(Handle); Widget && !Widget->GetIsEnabled()) return;
	EventSystem->RunFrameScript(Handle, TEXT("OnMouseUp"), {Button});
}

void FWowFrameManager::DispatchBindingClick(int64 Handle, const FString& Button, const FKey& SourceKey, bool bDown, bool bCancel)
{
	if (!EventSystem || !Frames.Contains(Handle)) return;
	const auto* Widget = GetButtonWidget(Handle);
	if (Widget)
	{
		auto& Visual = ButtonVisualStates.FindOrAdd(Handle);
		if (bDown)
		{
			if (!Widget->GetIsEnabled()) return;
			Visual.BindingPresses.Add(SourceKey);
		}
		else if (!Visual.BindingPresses.Remove(SourceKey))
		{
			return;
		}
		RefreshButtonVisuals(Handle);
	}
	if (bCancel || (Widget && !Widget->GetIsEnabled())) return;

	TGuardValue<FString> MouseButtonGuard(CurrentMouseButton, Button);
	EventSystem->RunFrameScript(Handle, bDown ? TEXT("OnMouseDown") : TEXT("OnMouseUp"), {Button});

	const auto* Entry = Frames.Find(Handle);
	const auto* Visual = ButtonVisualStates.Find(Handle);
	if (!Widget || !Entry || (bDown && (!Visual || !Visual->BindingPresses.Contains(SourceKey)))) return;

	// The mouse script can change registration for this edge. A virtual mouse
	// event uses the phase of any registered button and passes its own name.
	bool bRegistered = !bDown && !Entry->bHasExplicitClickRegistration;
	if (Entry->bHasExplicitClickRegistration)
	{
		const TCHAR* Phase = bDown ? TEXT("DOWN") : TEXT("UP");
		for (const FString& Token : Entry->RegisteredClicks)
			bRegistered |= Token.EndsWith(Phase);
	}
	if (bRegistered) DispatchClick(Handle, Button, bDown);
}

void FWowFrameManager::DispatchClick(int64 Handle, const FString& Button, bool bMouseDown)
{
	if (!EventSystem || Handle < 0 || FramesDispatchingClick.Contains(Handle)) return;
	if(const auto* Widget=GetButtonWidget(Handle); Widget && !Widget->GetIsEnabled()) return;

	// Suppress re-entry through scripts or secure delegates while this button is running.
	FramesDispatchingClick.Add(Handle);
	ON_SCOPE_EXIT
	{
		FramesDispatchingClick.Remove(Handle);
	};
	TGuardValue<FString> MouseButtonGuard(CurrentMouseButton, Button);
	EventSystem->RunFrameClickScript(Handle, TEXT("PreClick"), Button, bMouseDown);
	const FFrameEntry* Entry = Frames.Find(Handle);
	if(Entry && Entry->Def.Type==EWowFrameType::CheckButton && Button==TEXT("LeftButton")) SetChecked(Handle,!GetChecked(Handle));

	// Stock secure handlers now resolve wildcard attributes and execute their
	// action in Lua. Keep native dispatch only for buttons without an OnClick;
	// otherwise a single physical press would send the action twice.
	if (Entry && !EventSystem->HasFrameScript(Handle,TEXT("OnClick")) && (Entry->Def.Type == EWowFrameType::Button || Entry->Def.Type == EWowFrameType::CheckButton))
	{
		int32 ActionSlot = -1;

		// Method 1: Detect action buttons by name pattern
		// ActionButton1-12 → slots 1-12 (page 1)
		// MultiBarBottomLeftButton1-12 → slots 61-72
		// MultiBarBottomRightButton1-12 → slots 49-60
		// MultiBarRightButton1-12 → slots 25-36
		// MultiBarLeftButton1-12 → slots 37-48
		// BonusActionButton1-12 → slots 73-84
		const FString& Name = Entry->Def.Name;
		int32 ButtonNum = 0;

		if (Name.StartsWith(TEXT("ActionButton")) && Name.Len() <= 14)
		{
			ButtonNum = FCString::Atoi(*Name.Mid(12));
			if (ButtonNum >= 1 && ButtonNum <= 12) ActionSlot = ButtonNum;
		}
		else if (Name.StartsWith(TEXT("MultiBarBottomLeftButton")))
		{
			ButtonNum = FCString::Atoi(*Name.Mid(24));
			if (ButtonNum >= 1 && ButtonNum <= 12) ActionSlot = 60 + ButtonNum;
		}
		else if (Name.StartsWith(TEXT("MultiBarBottomRightButton")))
		{
			ButtonNum = FCString::Atoi(*Name.Mid(25));
			if (ButtonNum >= 1 && ButtonNum <= 12) ActionSlot = 48 + ButtonNum;
		}
		else if (Name.StartsWith(TEXT("MultiBarRightButton")))
		{
			ButtonNum = FCString::Atoi(*Name.Mid(19));
			if (ButtonNum >= 1 && ButtonNum <= 12) ActionSlot = 24 + ButtonNum;
		}
		else if (Name.StartsWith(TEXT("MultiBarLeftButton")))
		{
			ButtonNum = FCString::Atoi(*Name.Mid(18));
			if (ButtonNum >= 1 && ButtonNum <= 12) ActionSlot = 36 + ButtonNum;
		}
		else if (Name.StartsWith(TEXT("BonusActionButton")))
		{
			ButtonNum = FCString::Atoi(*Name.Mid(17));
			if (ButtonNum >= 1 && ButtonNum <= 12) ActionSlot = 72 + ButtonNum;
		}

		// Method 2: Check Lua attribute (if OnLoad managed to set it)
		if (ActionSlot < 0)
		{
			FString ActionType = EventSystem->GetFrameAttribute(Handle, TEXT("type"));
			if (ActionType.Equals(TEXT("action"), ESearchCase::IgnoreCase))
			{
				FString ActionAttr = EventSystem->GetFrameAttribute(Handle, TEXT("action"));
				if (!ActionAttr.IsEmpty())
				{
					ActionSlot = FCString::Atoi(*ActionAttr);
				}
				else
				{
					int32 FrameID = EventSystem->GetFrameID(Handle);
					if (FrameID > 0) ActionSlot = FrameID;
				}
			}
			else if (ActionType.Equals(TEXT("spell"), ESearchCase::IgnoreCase))
			{
				FString SpellAttr = EventSystem->GetFrameAttribute(Handle, TEXT("spell"));
				if (!SpellAttr.IsEmpty())
				{
					int32 SpellId = FCString::Atoi(*SpellAttr);
					if (SpellId > 0 && OnSecureSpellDispatch.IsBound())
					{
						OnSecureSpellDispatch.Execute(SpellId);
					}
				}
			}
		}

		// Stance/page scripts assign the actual slot. Prefer that live value to
		// the name fallback, which only represents the button's first page.
		const FString LiveAction=EventSystem->GetFrameAttribute(Handle,TEXT("action"));
		if (!LiveAction.IsEmpty()) ActionSlot=FCString::Atoi(*LiveAction);
		if (ActionSlot > 0 && OnSecureActionDispatch.IsBound())
		{
			OnSecureActionDispatch.Execute(ActionSlot - 1); // Convert to 0-based
			UE_LOG(LogWowFrame, Verbose, TEXT("Secure action dispatch: slot %d (frame %s)"),
				ActionSlot, *Entry->Def.Name);
		}
	}

	EventSystem->RunFrameClickScript(Handle, TEXT("OnClick"), Button, bMouseDown);
	EventSystem->RunFrameClickScript(Handle, TEXT("PostClick"), Button, bMouseDown);
}

bool FWowFrameManager::DispatchReceiveDrag(int64 Handle)
{
	if (!EventSystem || Handle < 0)
	{
		return false;
	}

	return EventSystem->RunFrameScript(Handle, TEXT("OnReceiveDrag"));
}

// ── ScrollFrame Implementation ──────────────────────────────────────────────

void FWowFrameManager::SetScrollChild(int64 ScrollFrameHandle,int64 ChildHandle)
{
    auto* Scroll=Frames.Find(ScrollFrameHandle); auto* Child=Frames.Find(ChildHandle);
    if(!Scroll || !Child || ScrollFrameHandle==ChildHandle || Scroll->Def.Type!=EWowFrameType::ScrollFrame) return;
    if(!ReparentFrame(ChildHandle,ScrollFrameHandle)) return;
    ScrollChildHandles.Add(ScrollFrameHandle,ChildHandle);
    Child=Frames.Find(ChildHandle);
    if(Child->Def.Anchors.IsEmpty()) { FWowAnchor A; A.Point=A.RelativePoint=EWowAnchorPoint::TOPLEFT; Child->Def.Anchors.Add(A); }
    auto* Canvas=Cast<UCanvasPanel>(Scroll->Widget.Get());
    if(Canvas && Child->Widget.IsValid())
    {
        auto* Viewport=ScrollViewports.FindRef(ScrollFrameHandle).Get();
        if(!Viewport)
        {
            Viewport=NewObject<UCanvasPanel>(Canvas); Viewport->SetClipping(EWidgetClipping::ClipToBoundsAlways);
            Viewport->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
            if(auto* Slot=Canvas->AddChildToCanvas(Viewport)) { Slot->SetAnchors(FAnchors(0,0,1,1)); Slot->SetOffsets(FMargin(0)); }
            ScrollViewports.Add(ScrollFrameHandle,Viewport);
        }
        Child->Widget->RemoveFromParent(); Viewport->AddChildToCanvas(Child->Widget.Get());
        UpdateFrameSlotOrder(ChildHandle,*Child,Child->Def.FrameLevel);
    }
    FrameRects.Reset(); bLayoutDirty=true;
}
int64 FWowFrameManager::GetScrollChild(int64 ScrollFrameHandle) const
{
	if (ScrollFrameHandle < 0)
		return -1;

	const auto* Child=ScrollChildHandles.Find(ScrollFrameHandle); return Child?*Child:-1;
}

void FWowFrameManager::SetVerticalScroll(int64 Handle,float Offset)
{
    if(!FMath::IsFinite(Offset)) return;
    // A nonpositive offset clamps to zero for every possible range.
    const float Value = Offset <= 0.f ? 0.f : FMath::Min(Offset, GetVerticalScrollRange(Handle));
    if(FMath::IsNearlyEqual(Value,ScrollVerticalOffsets.FindRef(Handle))) return;
    ScrollVerticalOffsets.Add(Handle,Value); FrameRects.Reset(); bLayoutDirty=true;
    if(EventSystem) EventSystem->RunFrameScript(Handle,TEXT("OnVerticalScroll"),{FString::SanitizeFloat(Value)});
}
float FWowFrameManager::GetVerticalScroll(int64 ScrollFrameHandle) const
{
	if (ScrollFrameHandle < 0)
		return 0.0f;

	return ScrollVerticalOffsets.FindRef(ScrollFrameHandle);
}

void FWowFrameManager::SetHorizontalScroll(int64 Handle,float Offset)
{
    if(!FMath::IsFinite(Offset)) return;
    const float Value=FMath::Clamp(Offset,0.f,GetHorizontalScrollRange(Handle));
    if(FMath::IsNearlyEqual(Value,ScrollHorizontalOffsets.FindRef(Handle))) return;
    ScrollHorizontalOffsets.Add(Handle,Value); FrameRects.Reset(); bLayoutDirty=true;
    if(EventSystem) EventSystem->RunFrameScript(Handle,TEXT("OnHorizontalScroll"),{FString::SanitizeFloat(Value)});
}
float FWowFrameManager::GetHorizontalScroll(int64 ScrollFrameHandle) const
{
	if (ScrollFrameHandle < 0)
		return 0.0f;

	return ScrollHorizontalOffsets.FindRef(ScrollFrameHandle);
}

float FWowFrameManager::GetVerticalScrollRange(int64 Handle) const
{
    const auto* Scroll=Frames.Find(Handle); const int64 Child=GetScrollChild(Handle);
    if(!Scroll || Child<0 || Scroll->Def.Type!=EWowFrameType::ScrollFrame) return 0;
    auto* Layout=const_cast<FWowFrameManager*>(this); if(bLayoutDirty) Layout->RefreshSubtreeLayout(Child);
    const auto ChildRect=Layout->GetLayoutRect(Child),ScrollRect=Layout->GetLayoutRect(Handle);
    const auto Descendant=[&](int64 Owner) { for(int32 Depth=0;Owner>=0 && Depth<64;++Depth,Owner=GetParentHandle(Owner)) if(Owner==Child) return true; return false; };
    float Bottom=ChildRect.Y+ChildRect.W;
    for(const auto& Pair:Frames) if(Descendant(Pair.Key) && IsFrameDrawn(Pair.Key)) { const auto R=Layout->GetLayoutRect(Pair.Key); Bottom=FMath::Max(Bottom,float(R.Y+R.W)); }
    for(const auto& Region:RegionLayouts)
    {
        const int64 Owner=FindFrame(Region.Owner);
        if(!Descendant(Owner) || !IsFrameDrawn(Owner) || !Region.Widget.IsValid() || Region.Widget->GetVisibility()==ESlateVisibility::Collapsed) continue;
        const auto* Slot=Cast<UCanvasPanelSlot>(Region.Widget->Slot); if(!Slot) continue;
        const auto R=Layout->GetLayoutRect(Owner); const float Scale=GetEffectiveFrameScale(Owner)/UIScale;
        Bottom=FMath::Max(Bottom,float(R.Y+(Slot->GetPosition().Y+Slot->GetSize().Y)*Scale));
    }
    return FMath::Max(0.f,(Bottom-ChildRect.Y-ScrollRect.W)/GetEffectiveFrameScale(Handle));
}
float FWowFrameManager::GetHorizontalScrollRange(int64 ScrollFrameHandle) const
{
	if (ScrollFrameHandle < 0)
		return 0.0f;

	const FFrameEntry* ScrollFrameEntry = Frames.Find(ScrollFrameHandle);
	if (!ScrollFrameEntry || ScrollFrameEntry->Def.Type != EWowFrameType::ScrollFrame)
		return 0.0f;

	int64 ChildHandle = GetScrollChild(ScrollFrameHandle);
	if (ChildHandle < 0)
		return 0.0f;

	const FFrameEntry* ChildEntry = Frames.Find(ChildHandle);
	if (!ChildEntry || !ChildEntry->Widget.IsValid() || !ScrollFrameEntry->Widget.IsValid())
		return 0.0f;

	// Get frame sizes in WoW coordinates (pre-scaling)
	float ScrollFrameWidth = ScrollFrameEntry->Def.Width;
	float ChildWidth = ChildEntry->Def.Width;

	// If frame width is 0 (auto-sized), get actual widget size
	if (ScrollFrameWidth <= 0.0f)
	{
		if (UCanvasPanelSlot* ScrollSlot = Cast<UCanvasPanelSlot>(ScrollFrameEntry->Widget->Slot))
		{
			ScrollFrameWidth = ScrollSlot->GetSize().X / UIScale;
		}
	}

	if (ChildWidth <= 0.0f)
	{
		if (UCanvasPanelSlot* ChildSlot = Cast<UCanvasPanelSlot>(ChildEntry->Widget->Slot))
		{
			ChildWidth = ChildSlot->GetSize().X / UIScale;
		}
	}

	// Maximum scroll is the difference between child width and frame width
	return FMath::Max(0.0f, ChildWidth - ScrollFrameWidth);
}

// ── Tooltip Implementation ──────────────────────────────────────────────────

namespace
{
bool TooltipOwnerPoints(const FString& Type, FWowAnchor& Out)
{
    using Point = EWowAnchorPoint;
    struct FPlacement
    {
        const TCHAR* Name;
        Point Tooltip;
        Point Owner;
    };
    static const FPlacement Placements[] = {
        {TEXT("ANCHOR_LEFT"),        Point::BOTTOMRIGHT, Point::TOPLEFT},
        {TEXT("ANCHOR_RIGHT"),       Point::BOTTOMLEFT,  Point::TOPRIGHT},
        {TEXT("ANCHOR_BOTTOMLEFT"),  Point::TOPRIGHT,    Point::BOTTOMLEFT},
        {TEXT("ANCHOR_BOTTOM"),      Point::TOP,         Point::BOTTOM},
        {TEXT("ANCHOR_BOTTOMRIGHT"), Point::TOPLEFT,     Point::BOTTOMRIGHT},
        {TEXT("ANCHOR_TOPLEFT"),     Point::BOTTOMLEFT,  Point::TOPLEFT},
        {TEXT("ANCHOR_TOP"),         Point::BOTTOM,      Point::TOP},
        {TEXT("ANCHOR_TOPRIGHT"),    Point::BOTTOMRIGHT, Point::TOPRIGHT},
    };
    for (const auto& Entry : Placements)
    {
        if (Type != Entry.Name) continue;
        Out.Point = Entry.Tooltip;
        Out.RelativePoint = Entry.Owner;
        return true;
    }
    return false;
}
}

void FWowFrameManager::TooltipSetOwner(int64 TooltipHandle, int64 OwnerHandle, const FString& AnchorType)
{
	FTooltipState* State = GetTooltipState(TooltipHandle);
	if (!State) return;

	State->OwnerHandle = OwnerHandle;
	State->AnchorType = AnchorType;
    State->AnchorOffset=FVector2D::ZeroVector; State->MinimumWidth=0;
    // Native SetOwner clears content even when owner and anchor are unchanged.
    TooltipClearLines(TooltipHandle);
    if(AnchorType!=TEXT("ANCHOR_PRESERVE")) SetFrameAnchors(TooltipHandle,{});
    if(AnchorType==TEXT("ANCHOR_NONE") || AnchorType==TEXT("ANCHOR_PRESERVE")) return;

	// Position the tooltip relative to owner frame if valid
	if (OwnerHandle > 0)
	{
		const FWowFrameDef* OwnerDef = GetFrameDef(OwnerHandle);
		if (OwnerDef)
		{
			// Create anchor based on anchor type
			TArray<FWowAnchor> NewAnchors;
			FWowAnchor TooltipAnchor;

			if (!TooltipOwnerPoints(AnchorType, TooltipAnchor))
			{
				TooltipAnchor.Point = EWowAnchorPoint::BOTTOMLEFT;
				TooltipAnchor.RelativePoint = EWowAnchorPoint::BOTTOMLEFT;
				TooltipAnchor.OffsetX = 5.f;
				TooltipAnchor.OffsetY = 5.f;
			}

			TooltipAnchor.RelativeTo = OwnerDef->Name;
			NewAnchors.Add(TooltipAnchor);
			SetFrameAnchors(TooltipHandle, NewAnchors);
		}
	}
}

void FWowFrameManager::TooltipAddLine(int64 TooltipHandle, const FString& Text, float R, float G, float B, bool bWrapText)
{
	FTooltipState* State = GetTooltipState(TooltipHandle);
	if (!State) return;

	FTooltipLine NewLine;
	NewLine.Text = Text;
	NewLine.Color = FLinearColor(R, G, B, 1.0f);
	NewLine.bWrapText = bWrapText;
	State->LineOrder.Add(State->Lines.Add(NewLine));

	TooltipUpdateDisplay(TooltipHandle);
}

void FWowFrameManager::TooltipSetAnchorType(int64 Handle,const FString& Type,float X,float Y)
{
    if(auto* State=GetTooltipState(Handle))
    {
        State->AnchorType=Type; State->AnchorOffset=FVector2D(X,Y);
        TooltipUpdateDisplay(Handle);
    }
}

void FWowFrameManager::TooltipSetPadding(int64 Handle, float Padding)
{
    auto* State = GetTooltipState(Handle);
    if (!State || !FMath::IsFinite(Padding) || (State->RightPadding.IsSet() && State->RightPadding.GetValue() == Padding))
        return;
    State->RightPadding = Padding;
    if (State->GetTotalLines() > 0) TooltipUpdateDisplay(Handle);
}

float FWowFrameManager::TooltipGetPadding(int64 Handle) const
{
    const auto* State = GetTooltipState(Handle);
    const auto View = GetLayoutViewport();
    const double Diagonal = View.Size();
    // 12340 exposes the stored diagonal-coordinate value, rather than Lua's input units.
    return State && Diagonal > 0 ? float(State->RightPadding.Get(0.f) * View.Y / (768.0 * Diagonal)) : 0.f;
}

void FWowFrameManager::TooltipSetMinimumWidth(int64 Handle,float Width)
{
    if(auto* State=GetTooltipState(Handle))
    {
        State->MinimumWidth=FMath::Max(0.f,Width); TooltipUpdateDisplay(Handle);
    }
}

void FWowFrameManager::TooltipAddDoubleLine(int64 TooltipHandle, const FString& LeftText, const FString& RightText,
											 float LR, float LG, float LB, float RR, float RG, float RB)
{
	FTooltipState* State = GetTooltipState(TooltipHandle);
	if (!State) return;

	FTooltipDoubleLine NewLine;
	NewLine.LeftText = LeftText;
	NewLine.RightText = RightText;
	NewLine.LeftColor = FLinearColor(LR, LG, LB, 1.0f);
	NewLine.RightColor = FLinearColor(RR, RG, RB, 1.0f);
	State->LineOrder.Add(~State->DoubleLines.Add(NewLine));

	TooltipUpdateDisplay(TooltipHandle);
}

void FWowFrameManager::TooltipClearLines(int64 TooltipHandle, bool bResize)
{
	FTooltipState* State = GetTooltipState(TooltipHandle);
	if (!State) return;

    const bool HadLines = State->GetTotalLines() > 0;
	State->ClearContent();
	TooltipUpdateDisplay(TooltipHandle, bResize);
    if (HadLines && EventSystem && EventSystem->HasFrameScript(TooltipHandle, TEXT("OnTooltipCleared")))
        EventSystem->RunFrameScript(TooltipHandle, TEXT("OnTooltipCleared"));
}

int32 FWowFrameManager::TooltipNumLines(int64 TooltipHandle) const
{
	const FTooltipState* State = GetTooltipState(TooltipHandle);
	return State ? State->GetTotalLines() : 0;
}

void FWowFrameManager::TooltipSetText(int64 TooltipHandle, const FString& Text)
{
	FTooltipState* State = GetTooltipState(TooltipHandle);
	if (!State) return;

	// SetText replaces line 1 or creates it
	TooltipClearLines(TooltipHandle);
    State = GetTooltipState(TooltipHandle);

	FTooltipLine NewLine;
	NewLine.Text = Text;
	NewLine.Color = FLinearColor::White;
	State->LineOrder.Add(State->Lines.Add(NewLine));

	TooltipUpdateDisplay(TooltipHandle);
}

void FWowFrameManager::TooltipAppendText(int64 TooltipHandle, const FString& Text)
{
	FTooltipState* State = GetTooltipState(TooltipHandle);
	if (!State) return;

    if(!State->LineOrder.IsEmpty() && State->LineOrder.Last()<0)
    {
        State->DoubleLines[~State->LineOrder.Last()].LeftText+=Text;
    }
	else if (State->Lines.Num() > 0)
	{
		// Append to the last line
		State->Lines.Last().Text += Text;
	}
	else
	{
		// Create new line if none exist
		FTooltipLine NewLine;
		NewLine.Text = Text;
		NewLine.Color = FLinearColor::White;
		State->LineOrder.Add(State->Lines.Add(NewLine));
	}

	TooltipUpdateDisplay(TooltipHandle);
}

void FWowFrameManager::TooltipUpdateDisplay(int64 TooltipHandle, bool bResize)
{
	FTooltipState* State = GetTooltipState(TooltipHandle);
	if (!State) return;

	const FWowFrameDef* TooltipDef = GetFrameDef(TooltipHandle);
	if (!TooltipDef) return;
	const FString Prefix=TooltipDef->Name;
	float TextY=8;
	const auto EnsureText=[&](int32 Line,bool Right)->UTextBlock*
	{
		const FString Name=FString::Printf(TEXT("%sText%s%d"),*Prefix,Right?TEXT("Right"):TEXT("Left"),Line);
		UTextBlock* Text=GetNamedFontString(Name);
		if(!Text) if(auto* Canvas=Cast<UCanvasPanel>(GetWidgetForHandle(TooltipHandle)))
		{
			Text=CreateTextBlock(Canvas); Canvas->AddChildToCanvas(Text);
			NamedFontStringWidgets.Add(Name,Text); RegionOwners.Add(Name,Prefix);
			const FString Style = Line == 1 ? TEXT("GameTooltipHeaderText") : TEXT("GameTooltipText");
			if(FontManager) Text->SetFont(FontManager->GetFont(Style,FMath::RoundToInt(FontManager->GetFontSize(Style)*UIScale)));
			if(EventSystem)
			{
				EventSystem->CreateTextureRegionGlobal(Name,TooltipHandle,TEXT("FontString"));
				EventSystem->ApplyRegionFont(Name,Style);
			}
		}
		if(Text)
		{
			Text->SetJustification(Right?ETextJustify::Right:ETextJustify::Left);
			if(auto* Slot=Cast<UCanvasPanelSlot>(Text->Slot))
			{
				Slot->SetAnchors(FAnchors(Right?1.f:0.f,0)); Slot->SetAlignment(FVector2D(Right?1.f:0.f,0));
				Slot->SetPosition(FVector2D((Right ? -(8 + State->RightPadding.Get(0.f)) : 8) * UIScale, TextY * UIScale));
				Slot->SetAutoSize(true); Slot->SetZOrder(100);
			}
		}
		return Text;
	};

    const float TextLayoutScale=RawViewportScale/UIScale;
    const auto Desired=[&](UTextBlock* Label)->FVector2D
    {
        if(auto* Rich=Cast<UWowTextBlock>(Label))
        {
            Rich->RefreshRichStyle(UIScale);
            return Rich->MeasureRenderedText(TextLayoutScale);
        }
        auto Widget=Label->TakeWidget();
        Widget->Invalidate(EInvalidateWidgetReason::Prepass);
        Widget->SlatePrepass(TextLayoutScale);
        return Widget->GetDesiredSize();
    };
    const auto Measure=[&](UTextBlock* Label,const FString& Text)->FVector2D
    {
        if(!Label) return FVector2D::ZeroVector;
        Label->SetText(FText::FromString(Text)); Label->SetAutoWrapText(false); Label->SetWrapTextAt(0);
        return Desired(Label)/UIScale;
    };
    float HeaderReserve=0;
    // A native padding request already reserves the trailing space for ItemRef's close button.
    if (!State->RightPadding.IsSet())
    for(int64 Child:GetChildHandles(TooltipHandle)) if(const auto* Def=GetFrameDef(Child); Def && !Def->bHidden && (Def->Type==EWowFrameType::Button || Def->Type==EWowFrameType::CheckButton))
        for(const auto& Anchor:Def->Anchors) if(Anchor.Point==EWowAnchorPoint::TOPRIGHT) HeaderReserve=FMath::Max(HeaderReserve,Def->Width+FMath::Max(0.f,-Anchor.OffsetX));
    // SetTooltipMoney passes the width of the money frame inside the tooltip.
    // CGTooltip applies both border insets after measuring the content.
    float ContentWidth=FMath::Max(1.f,State->MinimumWidth);
    for(int32 Row=0;Row<State->LineOrder.Num();++Row)
    {
        const int32 Ordered=State->LineOrder[Row];
        float Width=0;
        if(Ordered>=0 && State->Lines.IsValidIndex(Ordered))
        {
            const auto& Line=State->Lines[Ordered];
            const auto Size=Measure(EnsureText(Row+1,false),Line.Text);
            Width=Line.bWrapText?FMath::Min(300.,Size.X):Size.X;
        }
        else if(Ordered<0 && State->DoubleLines.IsValidIndex(~Ordered))
        {
            const auto& Line=State->DoubleLines[~Ordered];
            const auto Left=Measure(EnsureText(Row+1,false),Line.LeftText);
            const auto Right=Measure(EnsureText(Row+1,true),Line.RightText);
            Width=Left.X+Right.X+12;
        }
        ContentWidth=FMath::Max(ContentWidth,Width+(Row==0?HeaderReserve:0));
    }
    ContentWidth=(FMath::CeilToFloat(ContentWidth*RawViewportScale)+1)/RawViewportScale;

	int32 LineIndex=0;
    // FontString numbers follow insertion order, including mixed single/double rows.
    for(const int32 Ordered:State->LineOrder)
    {
        ++LineIndex;
        const auto* Single=Ordered>=0 && State->Lines.IsValidIndex(Ordered)?&State->Lines[Ordered]:nullptr;
        const auto* Double=Ordered<0 && State->DoubleLines.IsValidIndex(~Ordered)?&State->DoubleLines[~Ordered]:nullptr;
        if(!Single && !Double) continue;
        float Height=14;
        const auto Draw=[&](bool Right,const FString& Text,const FLinearColor& Color,bool Wrap)
        {
            if(auto* Label=EnsureText(LineIndex,Right))
            {
                Label->SetText(FText::FromString(Text)); Label->SetAutoWrapText(false);
                Label->SetWrapTextAt(Wrap?ContentWidth*UIScale:0);
                UWowTextBlock::SetWowTextColor(*Label, Color); Label->SetVisibility(ESlateVisibility::Visible);
                const FVector2D Size=Desired(Label);
                const float PixelsHigh=FMath::CeilToFloat(Size.Y*TextLayoutScale);
                Height=FMath::Max(Height,PixelsHigh/RawViewportScale);
                if(auto* Slot=Cast<UCanvasPanelSlot>(Label->Slot))
                {
                    const float Width=Wrap?ContentWidth*UIScale:(FMath::CeilToFloat(Size.X*TextLayoutScale)+1)/TextLayoutScale;
                    Slot->SetAutoSize(false);
                    Slot->SetSize(FVector2D(Width,PixelsHigh/TextLayoutScale));
                }
            }
        };
        if(Single)
        {
            Draw(false,Single->Text,Single->Color,Single->bWrapText);
            if(auto* Right=GetNamedFontString(FString::Printf(TEXT("%sTextRight%d"),*Prefix,LineIndex))) Right->SetVisibility(ESlateVisibility::Collapsed);
        }
        else
        {
            Draw(false,Double->LeftText,Double->LeftColor,false);
            Draw(true,Double->RightText,Double->RightColor,false);
        }
        TextY+=Height;
    }

	// Hide unused FontString widgets
    State->MaxRenderedLines=FMath::Max(State->MaxRenderedLines,LineIndex);
	for (int32 HideIndex = LineIndex + 1; HideIndex <= State->MaxRenderedLines; HideIndex++)
	{
		FString LeftFontStringName = FString::Printf(TEXT("%sTextLeft%d"),*Prefix,HideIndex);
		UTextBlock* LeftTextBlock = GetNamedFontString(LeftFontStringName);
		if (LeftTextBlock)
		{
			LeftTextBlock->SetVisibility(ESlateVisibility::Collapsed);
		}

		FString RightFontStringName = FString::Printf(TEXT("%sTextRight%d"),*Prefix,HideIndex);
		UTextBlock* RightTextBlock = GetNamedFontString(RightFontStringName);
		if (RightTextBlock)
		{
			RightTextBlock->SetVisibility(ESlateVisibility::Collapsed);
		}
	}

    if (!bResize) return;
    const float TooltipWidth = FMath::Max(1.f, ContentWidth + 16 + State->RightPadding.Get(0.f));
    const float TooltipHeight = TextY + 8;

	// Set the tooltip frame size
	SetFrameSize(TooltipHandle, TooltipWidth, TooltipHeight);
    // The resize handler may have created or cleared another tooltip.
    State = TooltipStates.Find(TooltipHandle);
    if (!State) return;
	if(State->AnchorType!=TEXT("ANCHOR_NONE") && State->AnchorType!=TEXT("ANCHOR_PRESERVE"))
	{
		const auto Root=GetFrameRect(TEXT("UIParent")); const auto Owner=GetLayoutRect(State->OwnerHandle);
		const float Scale = GetEffectiveFrameScale(TooltipHandle);
		// Cursor and owner geometry are in screen units. Convert them to tooltip units before setting the anchor.
		FVector2D P = LastPointerPosition / (RawViewportScale * Scale) + FVector2D(16, -TooltipHeight - 12);
		if(State->OwnerHandle>=0 && !State->AnchorType.Contains(TEXT("CURSOR")))
		{
			// A new line or a late item template changes the tooltip size, not the owner point.
			FWowAnchor Placement;
			if (TooltipOwnerPoints(State->AnchorType, Placement))
			{
				P = (FVector2D(Owner.X, Owner.Y)
					+ GetAnchorPointOffset(Placement.RelativePoint, Owner.Z, Owner.W)) / Scale
					- GetAnchorPointOffset(Placement.Point, TooltipWidth, TooltipHeight);
			}
			else P = FVector2D(Owner.X + Owner.Z, Owner.Y) / Scale + FVector2D(8, 0);
		}
        P+=FVector2D(State->AnchorOffset.X,-State->AnchorOffset.Y);
		FWowAnchor Anchor; Anchor.Point=Anchor.RelativePoint=EWowAnchorPoint::TOPLEFT; Anchor.RelativeTo=TEXT("UIParent");
		Anchor.OffsetX = FMath::Clamp(float(P.X), 4.f, FMath::Max(4.f, Root.W / Scale - TooltipWidth - 4));
		Anchor.OffsetY = -FMath::Clamp(float(P.Y), 4.f, FMath::Max(4.f, Root.H / Scale - TooltipHeight - 4));
		SetFrameAnchors(TooltipHandle,{Anchor});
	}
}

void FWowFrameManager::TooltipSetItem(int64 TooltipHandle, const FString& ItemLink)
{
	FTooltipState* State = GetTooltipState(TooltipHandle);
	if (!State) return;

	TooltipClearLines(TooltipHandle);
	State->ItemLink = ItemLink;
	State->SpellId = 0; // Clear other contexts
	State->UnitToken.Empty();

	// TODO: Parse item link and populate tooltip with item data
	// For now, just add a placeholder line
	TooltipAddLine(TooltipHandle, FString::Printf(TEXT("Item: %s"), *ItemLink), 1.0f, 1.0f, 1.0f, false);
}

void FWowFrameManager::SetSpellSource(UWowConnectionManager* Source)
{
    SpellSource=Source;
}

FString FWowFrameManager::DescribeSpell(int32 SpellId,int32 Level,bool Aura,const FAuraInfo* Applied) const
{
    FSpellTextStats Stats;
    const auto* Source=SpellSource.Get();
    const auto* Player=Source?Source->PacketHandler.EntityManager.GetLocalPlayer():nullptr;
    Stats.bKnown=Player && (!Applied || Applied->CasterGuid==Player->Guid);
    if(Stats.bKnown)
    {
        Stats.KnownSpells=&Source->PacketHandler.KnownSpells;
        const auto& Handler=Source->PacketHandler;
        if(Handler.TalentGroups.IsValidIndex(Handler.ActiveTalentGroup))
            for(uint16 GlyphId:Handler.TalentGroups[Handler.ActiveTalentGroup].Glyphs)
                if(const auto* Glyph=FDbcStore::Get().Glyph(GlyphId)) Stats.ActiveSpells.Add(Glyph->Spell);
        const auto AttackPower=[Player](uint16 Base)
        {
            const int32 Power=int32(Player->GetField(Base))+int32(Player->GetField(Base+1));
            return FMath::Max(0,Power)*(1.0+Player->GetFieldFloat(Base+2));
        };
        if(!Applied) Level=FMath::Max(1,Player->GetLevel());
        Stats.AttackPower=AttackPower(UnitField::ATTACK_POWER);
        Stats.RangedAttackPower=AttackPower(UnitField::RANGED_ATTACK_POWER);
        Stats.HolyPower=int32(Player->GetField(PlayerField::BASE+0x03FF+1))+int32(Player->GetField(PlayerField::BASE+0x0406+1));
        Stats.ShadowPower=int32(Player->GetField(PlayerField::BASE+0x03FF+5))+int32(Player->GetField(PlayerField::BASE+0x0406+5));
        Stats.Spirit=Player->GetSpirit();
        Stats.WeaponSpeed=Player->GetField(UnitField::BASE+0x0038)/1000.;
        Stats.RangedSpeed=Player->GetField(UnitField::BASE+0x003A)/1000.;
        Stats.WeaponMin=Player->GetFieldFloat(UnitField::BASE+0x0040);
        Stats.WeaponMax=Player->GetFieldFloat(UnitField::BASE+0x0041);
        Stats.RangedMin=Player->GetFieldFloat(UnitField::BASE+0x007B);
        Stats.RangedMax=Player->GetFieldFloat(UnitField::BASE+0x007C);
        if(const auto* Item=Source->PacketHandler.EntityManager.FindItem(Player->GetEquipmentItemGuid(15)))
            if(const auto* Template=Source->PacketHandler.ItemTemplates.Find(Item->Entry))
                Stats.WeaponHands=Template->InventoryType==17?2:1;
    }
    FString Description = FDbcStore::Get().Spells().Description(SpellId,Level,Aura,Stats);
    if (Description.Contains(TEXT("$z"), ESearchCase::CaseSensitive))
    {
        // Hearthstones, recall spells and scrolls all refer to the current bind point.
        const auto* Area = Source ? FDbcStore::Get().AreaTable().GetById(Source->PacketHandler.BindAreaId) : nullptr;
        FString Home = Area ? Area->Name : FString();
        if (Home.IsEmpty() && EventSystem) Home = EventSystem->ResolveText(TEXT("HOME_INN"));
        if (Home.IsEmpty() || Home == TEXT("HOME_INN")) Home = TEXT("your inn");
        Description.ReplaceInline(TEXT("$z"), *Home, ESearchCase::CaseSensitive);
    }
    return Description;
}

void FWowFrameManager::TooltipSetSpell(int64 TooltipHandle,int32 SpellId,int32 Level,bool Aura,const FAuraInfo* Applied,
    ETooltipSpellStyle Style,const FString& CooldownText)
{
	FTooltipState* State = GetTooltipState(TooltipHandle);
	if (!State) return;

	TooltipClearLines(TooltipHandle);
	State->SpellId = SpellId;
	State->ItemLink.Empty(); // Clear other contexts
	State->UnitToken.Empty();

	const auto& Spells=FDbcStore::Get().Spells(); const auto* Spell=Spells.GetById(SpellId);
	if(!Spell) { SetFrameVisible(TooltipHandle,false); return; }
    const bool bBrief = Style == ETooltipSpellStyle::RankOnTitleBrief;
    const bool RankOnTitle = Style == ETooltipSpellStyle::RankOnTitle || bBrief;
    if (RankOnTitle && !Spell->Rank.IsEmpty())
        TooltipAddDoubleLine(TooltipHandle, Spell->SpellName, Spell->Rank, 1, 1, 1, .7f, .7f, .7f);
    else
    {
	    TooltipAddLine(TooltipHandle,Spell->SpellName,1,1,1,false);
        if (Style != ETooltipSpellStyle::WithoutRank && !Spell->Rank.IsEmpty())
            TooltipAddLine(TooltipHandle, Spell->Rank, .7f, .7f, .7f, false);
    }
	if(!Aura && !bBrief)
	{
		if(Spell->ManaCost || Spell->ManaCostPercentage)
		{
			static const TCHAR* Power[]={TEXT("Mana"),TEXT("Rage"),TEXT("Focus"),TEXT("Energy"),TEXT("Happiness"),TEXT("Runes"),TEXT("Runic Power")};
			const FString Cost=Spell->ManaCostPercentage?FString::Printf(TEXT("%u%% of base mana"),Spell->ManaCostPercentage):FString::Printf(TEXT("%g %s"),Spell->ManaCost/(Spell->PowerType==1 || Spell->PowerType==6?10.f:1.f),Spell->PowerType<UE_ARRAY_COUNT(Power)?Power[Spell->PowerType]:TEXT(""));
			TooltipAddLine(TooltipHandle,Cost,1,1,1,false);
		}
		const auto* Range = Spells.GetRange(Spell->RangeIndex);
		if (Range && Range->Max[0] > 0.f && !(Spell->Attributes & 0x404u) && !(Spell->AttributesEx3 & 0x40000000u))
		{
			const bool bUnlimited = Range->Max[0] >= 50000.f;
			const FString Key = bUnlimited ? TEXT("SPELL_RANGE_UNLIMITED") : TEXT("SPELL_RANGE");
			FString Text = EventSystem ? EventSystem->ResolveText(Key) : Key;
			if (Text == Key) Text = bUnlimited ? TEXT("Unlimited range") : TEXT("%s yd range");
			if (!bUnlimited)
			{
				const int32 MaxYards = FMath::RoundToInt(Range->Max[0]);
				const FString Yards = Range->Min[0] > 0.f
					? FString::Printf(TEXT("%d-%d"), FMath::RoundToInt(Range->Min[0]), MaxYards)
					: FString::FromInt(MaxYards);
				Text.ReplaceInline(TEXT("%1$s"), *Yards, ESearchCase::CaseSensitive);
				Text.ReplaceInline(TEXT("%s"), *Yards, ESearchCase::CaseSensitive);
			}
			TooltipAddLine(TooltipHandle, Text, 1, 1, 1, false);
		}
		const float Cast=Spells.CastTime(Spell->CastingTimeIndex);
		TooltipAddLine(TooltipHandle,Cast>0?FString::Printf(TEXT("%g sec cast"),Cast):TEXT("Instant"),1,1,1,false);
		if(Spell->RecoveryTime) TooltipAddLine(TooltipHandle,FString::Printf(TEXT("%g sec cooldown"),Spell->RecoveryTime/1000.f),1,1,1,false);
	}
    if (!CooldownText.IsEmpty()) TooltipAddLine(TooltipHandle, CooldownText, 1, 1, 1, false);
    if (!bBrief)
    {
	    const FString Description=DescribeSpell(SpellId,Level,Aura,Applied);
	    if(!Description.IsEmpty()) TooltipAddLine(TooltipHandle,Description,1,.82f,0,true);
    }
	SetFrameVisible(TooltipHandle,true);
}

void FWowFrameManager::TooltipSetUnit(int64 TooltipHandle, const FString& UnitToken)
{
	FTooltipState* State = GetTooltipState(TooltipHandle);
	if (!State) return;

	TooltipClearLines(TooltipHandle);
	State->UnitToken = UnitToken;
	State->ItemLink.Empty(); // Clear other contexts
	State->SpellId = 0;

	// The Lua unit API supplies localized identity and level/class lines.
}

FTooltipState* FWowFrameManager::GetTooltipState(int64 TooltipHandle)
{
	// Ensure the tooltip state exists
	if (!TooltipStates.Contains(TooltipHandle))
	{
		TooltipStates.Add(TooltipHandle, FTooltipState());
	}
	return &TooltipStates[TooltipHandle];
}

const FTooltipState* FWowFrameManager::GetTooltipState(int64 TooltipHandle) const
{
	return TooltipStates.Find(TooltipHandle);
}

TArray<int64, TInlineAllocator<4>> FWowFrameManager::GetVisibleDynamicItemTooltips() const
{
    TArray<int64, TInlineAllocator<4>> Handles;
    for (const auto& Entry : TooltipStates)
        if ((Entry.Value.TimedItemGuid || Entry.Value.bPendingQuestItem || Entry.Value.PendingProfessionItem || Entry.Value.PendingHyperlinkAttributes ||
            Entry.Value.IndexedItem || !Entry.Value.PendingSetMembers.IsEmpty()) && IsFrameVisible(Entry.Key))
            Handles.Add(Entry.Key);
    return Handles;
}
