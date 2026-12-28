#include "WowTextBlock.h"
#include "WowBackdropWidget.h"
#include "WowEventSystem.h"
#include "WowFrameManager.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/Image.h"
#include "Components/TextBlock.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Engine/UserInterfaceSettings.h"

FWowFrameManager::FRegionLayout& FWowFrameManager::AddRegionLayout(FRegionLayout Layout)
{
    const FObjectKey Key(Layout.Widget.Get());
    RegionLayoutIndices.FindOrAdd(Key, RegionLayouts.Num());
    if (!Layout.Anchors.IsEmpty()) bStatusBarAnchorTargetsDirty = true;
    return RegionLayouts.Add_GetRef(MoveTemp(Layout));
}

int32 FWowFrameManager::FindRegionLayoutIndex(const UWidget* Widget) const
{
    if (!Widget) return INDEX_NONE;
    const int32* Index = RegionLayoutIndices.Find(FObjectKey(Widget));
    return Index ? *Index : INDEX_NONE;
}

FWowFrameManager::FRegionLayout* FWowFrameManager::FindRegionLayout(const UWidget* Widget)
{
    const int32 Index = FindRegionLayoutIndex(Widget);
    return Index != INDEX_NONE ? &RegionLayouts[Index] : nullptr;
}

const FWowFrameManager::FRegionLayout* FWowFrameManager::FindRegionLayout(const UWidget* Widget) const
{
    const int32 Index = FindRegionLayoutIndex(Widget);
    return Index != INDEX_NONE ? &RegionLayouts[Index] : nullptr;
}

bool FWowFrameManager::IsFrameDrawn(int64 Handle) const
{
    const auto* Own = Frames.Find(Handle);
    if (!Own || Own->Def.bVirtual || !Own->Widget.IsValid()) return false;
    for (int32 Depth = 0; Handle >= 0 && Depth < 64; ++Depth)
    {
        const auto* Entry = Frames.Find(Handle);
        if (!Entry) break;
        if (Entry->Def.bHidden || (Entry->Widget.IsValid() && Entry->Widget->GetVisibility() == ESlateVisibility::Collapsed)) return false;
        Handle = Entry->ParentHandle;
    }
    return true;
}

bool FWowFrameManager::IsRegionOwnerDrawn(const FString& Name) const
{
    const auto* Owner=RegionOwners.Find(Name);
    return !Owner || IsFrameDrawn(FindFrame(*Owner));
}

bool FWowFrameManager::IsFrameHierarchyShown(int64 Handle) const
{
    if(Handle<0 || !Frames.Contains(Handle)) return false;
    for(int32 Depth=0; Handle>=0 && Depth<64; ++Depth)
    {
        const auto* Entry=Frames.Find(Handle);
        if(!Entry) return Depth>0;
        if(Entry->Def.bHidden) return false;
        Handle=Entry->ParentHandle;
    }
    return true;
}

float FWowFrameManager::GetFrameScale(int64 Handle) const
{
    const auto* Entry = Frames.Find(Handle);
    return Entry ? Entry->Def.Scale : 1.f;
}

float FWowFrameManager::GetEffectiveFrameScale(int64 Handle) const
{
    float Scale = 1;
    for (int32 Depth = 0; Handle >= 0 && Depth < 64; ++Depth)
    {
        const auto* Entry = Frames.Find(Handle);
        if (!Entry) break;
        Scale *= Entry->Def.Scale;
        Handle = Entry->ParentHandle;
    }
    return Scale;
}

void FWowFrameManager::SetFrameScale(int64 Handle, float Scale)
{
    auto* Entry = Frames.Find(Handle);
    if (!Entry || !FMath::IsFinite(Scale) || Scale <= 0 || FMath::IsNearlyEqual(Scale, Entry->Def.Scale)) return;
    Entry->Def.Scale = Scale;
    FrameRects.Empty(); bLayoutDirty=true;
    if(Entry->Widget.IsValid()) ApplyAnchors(Entry->Widget.Get(),Entry->Def);
}

void FWowFrameManager::SetInterfaceScaleOverride(TOptional<float> Scale)
{
    if (InterfaceScaleOverride == Scale) return;
    InterfaceScaleOverride = Scale;
    UpdateInterfaceScale();
}

void FWowFrameManager::UpdateInterfaceScale(bool bViewportChanged)
{
    const int64 Root = FindFrame(TEXT("UIParent"));
    if (Root < 0) return;

    float Scale = 1.f;
    if (InterfaceScaleOverride.IsSet())
    {
        const auto Screen = GetLayoutRect(Root);
        const float Aspect = Screen.Z / Screen.W;
        const float RequestedScale = InterfaceScaleOverride.GetValue();
        const float ConstrainedScale = Aspect < 4.f / 3.f ? FMath::Min(RequestedScale, Aspect * .75f) : RequestedScale;
        Scale = FMath::Max(ConstrainedScale, .64f);
    }
    else if (LayoutViewport.Y > 0)
    {
        // Wrath ScaleToScreenSize uses client pixels before Slate's DPI transform.
        // The automatic layout has a higher minimum than the manual slider.
        const float Height = LayoutViewport.Y;
        const float Aspect = LayoutViewport.X / Height;
        Scale = FMath::Clamp(FMath::Min(768.f / Height, .75f * Aspect), .90f, 1.f);
    }
    // Floating chat anchors are fractions of the screen and also change on a width-only resize.
    if (!bViewportChanged && FMath::IsNearlyEqual(Scale, GetFrameScale(Root))) return;
    SetFrameScale(Root, Scale);
    if (EventSystem) EventSystem->FireEvent(TEXT("UPDATE_FLOATING_CHAT_WINDOWS"));
}

bool FWowFrameManager::HasExternalRegionAnchors(const FWowFrameDef& Def)
{
    TSet<FString> Internal;
    TFunction<void(const FWowFrameDef&)> Collect=[&](const FWowFrameDef& F) {Internal.Add(F.Name); for(const auto& Layer:F.Layers) {for(const auto& T:Layer.Textures) Internal.Add(T.Name); for(const auto& T:Layer.FontStrings) Internal.Add(T.Name);} for(const auto& Child:F.Children) Collect(Child);}; Collect(Def);
    const auto External=[&](const auto& Region) {for(const auto& A:Region.Anchors) if(!A.RelativeTo.IsEmpty() && !Internal.Contains(A.RelativeTo)) {const auto* Owner=RegionOwners.Find(A.RelativeTo); if(Owner && Internal.Contains(*Owner)) continue; const auto R=GetFrameRect(A.RelativeTo); if(R.W>0 && R.H>0) return true;} return false;};
    for(const auto& Layer:Def.Layers) {for(const auto& T:Layer.Textures) if(External(T)) return true; for(const auto& T:Layer.FontStrings) if(External(T)) return true;} return false;
}
FWowFrameManager::FFrameRect FWowFrameManager::CalculateFrameRect(const FWowFrameDef& Def)
{
    const FFrameRect Parent = GetFrameRect(Def.Parent);
    if (Def.bSetAllPoints) return Parent;
    const float Scale = Def.Scale * GetEffectiveFrameScale(FindFrame(Def.Parent));
    FFrameRect Rect(Parent.X, Parent.Y,
        Def.Width > 0 ? Def.Width * Scale : Parent.W,
        Def.Height > 0 ? Def.Height * Scale : Parent.H);
    if (Def.Anchors.IsEmpty())
    {
        if(Def.Width<=0 && Def.Height<=0 && HasExternalRegionAnchors(Def)) return Parent;
        return FFrameRect(); // Unanchored frames have no screen rectangle in WoW.
    }
    const auto Target = [&](const FWowAnchor& A)
    {
        const auto Relative = GetFrameRect(A.RelativeTo.IsEmpty() ? Def.Parent : A.RelativeTo);
        return FVector2D(Relative.X, Relative.Y) + GetAnchorPointOffset(A.RelativePoint, Relative.W, Relative.H)
            + FVector2D(A.OffsetX, -A.OffsetY) * Scale;
    };
    // Edge anchors take precedence independently on each axis. LEFT/RIGHT
    // provide horizontal constraints, while a third BOTTOM anchors the height.
    for (int32 Axis=0; Axis<2; ++Axis)
    {
        int32 First=0;
        for(int32 I=1;I<Def.Anchors.Num();++I)
            if(FMath::Abs(GetAnchorPointOffset(Def.Anchors[I].Point,1,1)[Axis]-.5)>FMath::Abs(GetAnchorPointOffset(Def.Anchors[First].Point,1,1)[Axis]-.5)) First=I;
        const double P=Target(Def.Anchors[First])[Axis],Fraction=GetAnchorPointOffset(Def.Anchors[First].Point,1,1)[Axis];
        float& Size=Axis==0?Rect.W:Rect.H;
        for(const auto& A:Def.Anchors)
        {
            const double Other=GetAnchorPointOffset(A.Point,1,1)[Axis];
            if(FMath::Abs(Fraction-Other)>.99) Size=(Target(A)[Axis]-P)/(Other-Fraction);
        }
        Size=FMath::Max(0.f,Size);
        (Axis==0?Rect.X:Rect.Y)=P-Fraction*Size;
    }
    if(Def.bClampedToScreen)
    {
        const auto Screen=GetFrameRect(TEXT("UIParent"));
        const auto Insets=Def.ClampInsets*Scale;
        Rect.X=FMath::Clamp(Rect.X,float(-Insets.X),FMath::Max(float(-Insets.X),Screen.W-Rect.W+float(Insets.Y)));
        Rect.Y=FMath::Clamp(Rect.Y,float(-Insets.Z),FMath::Max(float(-Insets.Z),Screen.H-Rect.H+float(Insets.W)));
    }
    const int64 ParentHandle=FindFrame(Def.Parent);
    if(ScrollChildHandles.FindRef(ParentHandle)==FindFrame(Def.Name) && ScrollChildHandles.Contains(ParentHandle))
    {
        Rect.X-=ScrollHorizontalOffsets.FindRef(ParentHandle)*Scale;
        Rect.Y-=ScrollVerticalOffsets.FindRef(ParentHandle)*Scale;
    }
    return Rect;
}

FWowFrameManager::FFrameRect FWowFrameManager::GetFrameRect(const FString& Name)
{
    const FString Key = Name.IsEmpty() ? TEXT("UIParent") : Name;
    if (const auto* Cached = FrameRects.Find(Key)) return *Cached;
    if (Key == TEXT("UIParent"))
    {
        if(LayoutViewport.X>=100) return FFrameRect(0,0,LayoutViewport.X/RawViewportScale,768);
        if(const auto* Root=Frames.Find(FindFrame(Key)); Root && Root->Def.Width>0 && Root->Def.Height>0) return FFrameRect(0,0,Root->Def.Width,Root->Def.Height);
        return FFrameRect(0,0,1024,768);
    }
    if (ResolvingRects.Contains(Key)) return FFrameRect();
    ResolvingRects.Add(Key);
    FFrameRect Result;
    if (const auto* Entry = Frames.Find(FindFrame(Key)))
        Result = CalculateFrameRect(Entry->Def);
    else if (const auto* Owner = RegionOwners.Find(Key))
    {
        const auto Parent = GetFrameRect(*Owner);
        UWidget* Widget = GetNamedTexture(Key);
        if (!Widget) Widget = GetNamedFontString(Key);
        // Frames can anchor to paragraphs whose wrapped height changed in this
        // callback. Resolve those regions from their definitions before reading
        // their slots, rather than using geometry from the previous frame.
        const auto* Layout = FindRegionLayout(Widget);
        // Native tooltip rows already have measured slots. Reading a row via
        // FontString:GetBottom must not restore its original XML anchors.
        const bool Anchored = !Layout || Layout->bNativeTooltipRow || !Layout->bUnanchored;
        if (Layout && Anchored && !Layout->bNativeTooltipRow)
        {
            const float Scale = GetEffectiveFrameScale(FindFrame(*Owner));
            ApplyRegionPlacement(*Layout, Parent.W / Scale, Parent.H / Scale);
        }
        const auto* Slot = Widget ? Cast<UCanvasPanelSlot>(Widget->Slot) : nullptr;
        if (Slot && Anchored)
        {
            if(Slot->GetAutoSize()) Widget->ForceLayoutPrepass();
            const auto Anchors = Slot->GetAnchors();
            if (Anchors.Minimum != Anchors.Maximum) Result = Parent;
            else
            {
                const float Scale = GetEffectiveFrameScale(FindFrame(*Owner)) / UIScale;
                const auto S = Slot->GetAutoSize() ? Widget->GetDesiredSize() : Slot->GetSize();
                const auto P = Slot->GetPosition() - Slot->GetAlignment() * S;
                Result = FFrameRect(Parent.X+Parent.W*Anchors.Minimum.X+P.X*Scale,
                    Parent.Y+Parent.H*Anchors.Minimum.Y+P.Y*Scale,S.X*Scale,S.Y*Scale);
            }
        }
    }
    ResolvingRects.Remove(Key);
    // Missing forward references must not poison later lookups with a cached
    // rectangle at the center of the screen.
    if (FindFrame(Key) >= 0 || RegionOwners.Contains(Key)) FrameRects.Add(Key, Result);
    return Result;
}

FVector4 FWowFrameManager::GetLayoutRect(int64 Handle)
{
    const auto* Entry = Frames.Find(Handle);
    const auto Rect = GetFrameRect(Entry ? Entry->Def.Name : TEXT("UIParent"));
    return FVector4(Rect.X, Rect.Y, Rect.W, Rect.H);
}

FVector4 FWowFrameManager::GetRegionRect(const FString& Name)
{
    const auto R=GetFrameRect(Name); return FVector4(R.X,R.Y,R.W,R.H);
}

FVector2D FWowFrameManager::GetRegionSize(const FString& Name)
{
    UWidget* Widget=GetNamedTexture(Name); if(!Widget) Widget=GetNamedFontString(Name);
    if (const auto* Layout = FindRegionLayout(Widget); Layout && Layout->bUnanchored)
    {
        if (auto* Label = Cast<UWowTextBlock>(Widget))
        {
            const float Scale = GetEffectiveFrameScale(FindFrame(Layout->Owner));
            if (const auto Natural = Label->UpdateFontLayout(Scale, FVector2D(Layout->Width, Layout->Height)))
                return FVector2D(Layout->Width > 0 ? Layout->Width : FMath::Max(1., Natural->X),
                    Layout->Height > 0 ? Layout->Height : FMath::Max(1., Natural->Y));
        }
        Widget->TakeWidget(); Widget->ForceLayoutPrepass(); auto Size=Widget->GetDesiredSize()/FMath::Max(UIScale,.001f);
        if(const auto* Image=Cast<UImage>(Widget)) Size=Image->GetBrush().DrawAs==ESlateBrushDrawType::NoDrawType?FVector2D::ZeroVector:FVector2D(Image->GetBrush().ImageSize);
        if (const auto* Label = Cast<UWowTextBlock>(Widget); Label && !Label->HasDisplayContent()) Size.X=1;
        return FVector2D(Layout->Width>0?Layout->Width:Size.X,Layout->Height>0?Layout->Height:Size.Y);
    }
    // GetFrameRect measures the requested region and its anchor dependencies.
    // Rebuilding thousands of unrelated frames for every FontString query
    // makes FrameXML bootstrap and panel OnShow handlers stall for seconds.
    const auto R=GetFrameRect(Name);
    const float Scale=GetEffectiveFrameScale(FindFrame(RegionOwners.FindRef(Name)));
    return FVector2D(R.W,R.H)/FMath::Max(Scale,.001f);
}

void FWowFrameManager::InvalidateRegionLayout(const FString& Name)
{
    // A leaf texture such as CastingBarFrameSpark cannot move any frame.
    // Update its slot directly instead of measuring the entire addon tree.
    const auto* Owner=GetFrameDef(FindFrame(RegionOwners.FindRef(Name)));
    bool Leaf=!bLayoutDirty && Owner && (Owner->bSetAllPoints || !Owner->Anchors.IsEmpty());
    if(Leaf) for(const auto& Pair:Frames) if(Pair.Value.Def.Anchors.ContainsByPredicate([&](const auto& A){return A.RelativeTo==Name;})) {Leaf=false; break;}
    if(Leaf) for(const auto& Region:RegionLayouts) if(Region.Anchors.ContainsByPredicate([&](const auto& A){return A.RelativeTo==Name;})) {Leaf=false; break;}
    if(Leaf) {FrameRects.Remove(Name); GetFrameRect(Name);}
    else {FrameRects.Empty(); bLayoutDirty=true;}
}

void FWowFrameManager::InvalidateStatusBarFillLayout(const FString& Name)
{
    if (!bLayoutDirty && bStatusBarAnchorTargetsDirty)
    {
        StatusBarLayoutAnchorTargets.Reset();
        const auto AddTargets = [this](const TArray<FWowAnchor>& Anchors)
        {
            for (const auto& Anchor : Anchors)
                if (!Anchor.RelativeTo.IsEmpty()) StatusBarLayoutAnchorTargets.Add(Anchor.RelativeTo);
        };
        for (const auto& Pair : Frames)
        {
            const auto& Def = Pair.Value.Def;
            AddTargets(Def.Anchors);
            // External region anchors also affect the size of unanchored frames.
            for (const auto& Layer : Def.Layers)
            {
                for (const auto& Texture : Layer.Textures) AddTargets(Texture.Anchors);
                for (const auto& Text : Layer.FontStrings) AddTargets(Text.Anchors);
            }
        }
        for (const auto& Region : RegionLayouts) AddTargets(Region.Anchors);
        bStatusBarAnchorTargetsDirty = false;
    }
    if (bLayoutDirty || StatusBarLayoutAnchorTargets.Contains(Name))
    {
        // A dependent frame or region can have dependents of its own.
        FrameRects.Reset();
        bLayoutDirty = true;
        return;
    }
    FrameRects.Remove(Name);
    GetFrameRect(Name);
}

void FWowFrameManager::SetRegionSize(const FString& Name,float Width,float Height)
{
    UWidget* Widget=GetNamedTexture(Name); if(!Widget) Widget=GetNamedFontString(Name);
    if (auto* Layout = FindRegionLayout(Widget))
    {
        if((Width<0 || FMath::IsNearlyEqual(Layout->Width,Width)) && (Height<0 || FMath::IsNearlyEqual(Layout->Height,Height))) return;
        if(Width>=0) Layout->Width=Width; if(Height>=0) Layout->Height=Height;
        InvalidateRegionLayout(Name);
    }
}

void FWowFrameManager::SetRegionPoint(const FString& Name,const FWowAnchor& Anchor,bool Clear)
{
    UWidget* Widget=GetNamedTexture(Name); if(!Widget) Widget=GetNamedFontString(Name);
    if (auto* Layout = FindRegionLayout(Widget))
    {
        if(Clear && Layout->bUnanchored && Layout->Anchors.IsEmpty()) return;
        if(!Clear && !Layout->bAllPoints && !Layout->bUnanchored) if(const auto* A=Layout->Anchors.FindByPredicate([&](const auto& V){return V.Point==Anchor.Point;}))
            if(A->RelativePoint==Anchor.RelativePoint && A->RelativeTo==Anchor.RelativeTo && FMath::IsNearlyEqual(A->OffsetX,Anchor.OffsetX) && FMath::IsNearlyEqual(A->OffsetY,Anchor.OffsetY)) return;
        Layout->bAllPoints=false;
        Layout->bUnanchored=Clear;
        if(Clear) UnanchoredRegions.Add(Name); else UnanchoredRegions.Remove(Name);
        if(Widget->GetVisibility()!=ESlateVisibility::Collapsed) Widget->SetVisibility(Clear?ESlateVisibility::Hidden:ESlateVisibility::SelfHitTestInvisible);
        if (Clear)
        {
            bStatusBarAnchorTargetsDirty |= !Layout->Anchors.IsEmpty();
            Layout->Anchors.Reset();
        }
        else
        {
            if (auto* Existing = Layout->Anchors.FindByPredicate([&](const auto& A) { return A.Point == Anchor.Point; }))
            {
                bStatusBarAnchorTargetsDirty |= Existing->RelativeTo != Anchor.RelativeTo;
                *Existing = Anchor;
            }
            else
            {
                bStatusBarAnchorTargetsDirty |= !Anchor.RelativeTo.IsEmpty();
                Layout->Anchors.Add(Anchor);
            }
        }
        InvalidateRegionLayout(Name);
    }
}

TArray<FWowAnchor> FWowFrameManager::GetRegionPoints(const FString& Name) const
{
    UWidget* Widget=GetNamedTexture(Name); if(!Widget) Widget=GetNamedFontString(Name);
    if (const auto* Layout = FindRegionLayout(Widget))
    {
        if(Layout->bAllPoints) return {{EWowAnchorPoint::TOPLEFT,Layout->Owner,EWowAnchorPoint::TOPLEFT,0,0},{EWowAnchorPoint::BOTTOMRIGHT,Layout->Owner,EWowAnchorPoint::BOTTOMRIGHT,0,0}};
        return Layout->Anchors;
    }
    return {};
}
bool FWowFrameManager::IsRegionAnchored(const FString& Name) const
{
    return !UnanchoredRegions.Contains(Name);
}

bool FWowFrameManager::StartFrameMovement(int64 Handle,const FString& Point)
{
    auto* Def=GetMutableFrameDef(Handle);
    if(!Def || (Point.IsEmpty()?!Def->bMovable:!Def->bResizable)) return false;
    if(MovingFrame>=0) return true;
    MoveRect=GetLayoutRect(Handle);
    if(MoveRect.Z<=0 || MoveRect.W<=0) return true; // FlattenFrame fails silently for an unanchored frame.
    MovingFrame=Handle; SizingPoint=Point; MovePointerOrigin=LastPointerPosition;
    Def->bUserPlaced=true;
    // Flatten all constraints immediately, retaining the resolved dimensions.
    const float Scale=GetEffectiveFrameScale(Handle);
    SetFrameSize(Handle,MoveRect.Z/Scale,MoveRect.W/Scale);
    if (MovingFrame != Handle) return true;
    SetFrameAnchors(Handle,{{EWowAnchorPoint::TOPLEFT,TEXT("UIParent"),EWowAnchorPoint::TOPLEFT,float(MoveRect.X/Scale),float(-MoveRect.Y/Scale)}});
    return true;
}

void FWowFrameManager::StopFrameMovement(int64 Handle)
{
    if(MovingFrame!=Handle) return;
    UpdateFrameMovement();
    if (MovingFrame != Handle) return;
    SetFrameAnchors(Handle,{GetNearestScreenAnchor(Handle)});
    MovingFrame=-1; SizingPoint.Reset();
}

void FWowFrameManager::UpdateFrameMovement()
{
    if(MovingFrame<0) return;
    auto* Def=GetMutableFrameDef(MovingFrame);
    if(!Def) { MovingFrame=-1; return; }
    if(!IsFrameHierarchyShown(MovingFrame))
    {
        SetFrameAnchors(MovingFrame,{GetNearestScreenAnchor(MovingFrame)});
        MovingFrame=-1; SizingPoint.Reset(); return;
    }
    const auto Delta=(LastPointerPosition-MovePointerOrigin)/FMath::Max(RawViewportScale,.001f);
    const float Scale=GetEffectiveFrameScale(MovingFrame);
    double X=MoveRect.X,Y=MoveRect.Y,W=MoveRect.Z,H=MoveRect.W;
    if(SizingPoint.IsEmpty()) { X+=Delta.X; Y+=Delta.Y; }
    else
    {
        const bool Left=SizingPoint.Contains(TEXT("LEFT")),Right=SizingPoint.Contains(TEXT("RIGHT"));
        const bool Top=SizingPoint.Contains(TEXT("TOP")),Bottom=SizingPoint.Contains(TEXT("BOTTOM"));
        W=FMath::Clamp(W+(Right?Delta.X:Left?-Delta.X:0),Def->MinResize.X*Scale,Def->MaxResize.X*Scale);
        H=FMath::Clamp(H+(Bottom?Delta.Y:Top?-Delta.Y:0),Def->MinResize.Y*Scale,Def->MaxResize.Y*Scale);
        if(Left) X=MoveRect.X+MoveRect.Z-W;
        if(Top) Y=MoveRect.Y+MoveRect.W-H;
        const int64 ResizedFrame = MovingFrame;
        SetFrameSize(ResizedFrame,W/Scale,H/Scale);
        if (MovingFrame != ResizedFrame) return;
    }
    FWowAnchor Anchor; Anchor.Point=Anchor.RelativePoint=EWowAnchorPoint::TOPLEFT;
    Anchor.RelativeTo=TEXT("UIParent"); Anchor.OffsetX=X/Scale; Anchor.OffsetY=-Y/Scale;
    SetFrameAnchors(MovingFrame,{Anchor});
}

void FWowFrameManager::ApplyAnchors(UWidget* Widget, const FWowFrameDef& Def)
{
    auto* Slot = Widget ? Cast<UCanvasPanelSlot>(Widget->Slot) : nullptr;
    if (!Slot) return;
    const auto Parent = GetFrameRect(Def.Parent);
    const auto Rect = CalculateFrameRect(Def);
    const int64 ParentHandle = FindFrame(Def.Parent);
    const float ParentScale = GetEffectiveFrameScale(ParentHandle);
    // The bootstrap root and detached tooltip/modal canvases do not supply UIParent's Slate transform.
    const bool bApplyRootTransform = Def.Parent == TEXT("UIParent") && Widget->GetParent() != GetWidgetForHandle(ParentHandle);
    const float ParentRenderScale = bApplyRootTransform ? 1.f : ParentScale;
    const float RenderScale = bApplyRootTransform ? ParentScale * Def.Scale : Def.Scale;
    Slot->SetAutoSize(false);
    Slot->SetAnchors(FAnchors(0, 0));
    Slot->SetAlignment(FVector2D::ZeroVector);
    Slot->SetPosition(FVector2D(Rect.X - Parent.X, Rect.Y - Parent.Y) * (UIScale / ParentRenderScale));
    Slot->SetSize(FVector2D(Rect.W, Rect.H) * (UIScale / (ParentScale * Def.Scale)));
    Widget->SetRenderTransformPivot(FVector2D::ZeroVector);
    Widget->SetRenderScale(FVector2D(RenderScale));
    // CreateWidgetForFrame lays out the widget before registering its handle.
    const int64 Handle=FindFrame(Def.Name);
    if(GetWidgetForHandle(Handle)==Widget) UpdateFrameVisibility(Handle);
    else Widget->SetVisibility(Def.bHidden || (!Def.bSetAllPoints && Def.Anchors.IsEmpty())
        ? ESlateVisibility::Collapsed : ESlateVisibility::SelfHitTestInvisible);
    FrameRects.Add(Def.Name, Rect);
}

void FWowFrameManager::RefreshSubtreeLayout(int64 Handle)
{
    if(!Frames.Contains(Handle)) return;
    TArray<int64> Handles{Handle}; for(int32 I=0;I<Handles.Num();++I) Handles.Append(GetChildHandles(Handles[I]));
    TSet<int64> Members; for(int64 H:Handles) Members.Add(H);
    for(int32 Pass=0;Pass<2;++Pass)
    {
        FrameRects.Empty();
        for(int64 H:Handles) if(const auto* E=Frames.Find(H); E && E->Widget.IsValid()) ApplyAnchors(E->Widget.Get(),E->Def);
        for(const auto& S:SliderWidgets) if(Members.Contains(S.Key)) UpdateSliderThumb(S.Key);
        for(const auto& R:RegionLayouts) if(Members.Contains(FindFrame(R.Owner)) && R.Widget.IsValid())
        {
            if(R.bNativeTooltipRow) continue;
            if(R.bUnanchored) {if(R.Widget->GetVisibility()!=ESlateVisibility::Collapsed) R.Widget->SetVisibility(ESlateVisibility::Hidden); continue;}
            const auto Owner=GetFrameRect(R.Owner); const float Scale=GetEffectiveFrameScale(FindFrame(R.Owner));
            ApplyRegionPlacement(R, Owner.W / Scale, Owner.H / Scale);
            ApplyRegionDrawLayer(R);
        }
    }
    // Other dirty branches still receive the normal end-of-tick layout pass.
}
void FWowFrameManager::RefreshLayout()
{
    const auto Root = GetFrameRect(TEXT("UIParent"));
    TArray<int64> Handles;
    Frames.GetKeys(Handles); Handles.Sort();
    // Wrapped text is measured during layout. A second bounded pass places
    // frames anchored below it using the resulting paragraph height.
    for(int32 Pass=0;Pass<2;++Pass)
    {
    FrameRects.Empty(); FrameRects.Add(TEXT("UIParent"),Root);
    for (const auto Handle : Handles)
        if (const auto* Entry = Frames.Find(Handle); Entry && Entry->Widget.IsValid() && !Entry->Def.bVirtual && IsFrameHierarchyShown(Handle))
            ApplyAnchors(Entry->Widget.Get(), Entry->Def);
    for(const auto& Slider:SliderWidgets) UpdateSliderThumb(Slider.Key);
    for (const auto& Region : RegionLayouts)
    {
        // Hidden addon panels can contain thousands of paragraphs. Measure
        // them lazily if a visible anchor actually references one, or on Show.
        if(!Region.Widget.IsValid() || !IsFrameDrawn(FindFrame(Region.Owner)) || Region.Widget->GetVisibility()==ESlateVisibility::Collapsed) continue;
        if(Region.bNativeTooltipRow) continue;
        const auto Owner = GetFrameRect(Region.Owner);
        const float Scale = GetEffectiveFrameScale(FindFrame(Region.Owner));
        if (Region.Widget.IsValid())
        {
            if(Region.bUnanchored) { if(Region.Widget->GetVisibility()!=ESlateVisibility::Collapsed) Region.Widget->SetVisibility(ESlateVisibility::Hidden); continue; }
            ApplyRegionPlacement(Region, Owner.W / Scale, Owner.H / Scale);
            ApplyRegionDrawLayer(Region);
        }
    }
    }
    // WoW orders frames globally. UMG nests panels, so anonymous grouping
    // canvases must carry their highest descendant level above sibling bars.
    TMap<int64, int32> GroupLevels;
    for (int32 I=Handles.Num()-1; I>=0; --I)
    {
        const int64 Handle=Handles[I]; const auto& Entry=Frames[Handle];
        const int32 Level=FMath::Max(Entry.Def.FrameLevel, GroupLevels.FindRef(Handle));
        if (Entry.Def.bAnonymous)
            UpdateFrameSlotOrder(Handle, Entry, Level);
        const auto* Parent=Frames.Find(Entry.ParentHandle);
        if (Parent && Parent->Def.bAnonymous)
            GroupLevels.FindOrAdd(Entry.ParentHandle)=FMath::Max(GroupLevels.FindRef(Entry.ParentHandle),Level);
    }
    for(const auto& Pair:BackdropWidgets) if(Pair.Value.IsValid()) Pair.Value->SetUnitScale(UIScale);
    bLayoutDirty = false;
    // Stock scroll children can declare a height of 50 while their buttons
    // extend hundreds of units below it. Give Slate the content bounds so its
    // visibility culling does not discard the whole child after scrolling.
    for(const auto& Pair:ScrollChildHandles) if(IsFrameDrawn(Pair.Key))
        if(auto* Child=GetWidgetForHandle(Pair.Value)) if(auto* Slot=Cast<UCanvasPanelSlot>(Child->Slot))
        {
            const auto Viewport=GetLayoutRect(Pair.Key);
            const float ParentScale=GetEffectiveFrameScale(Pair.Key);
            const float Height=(Viewport.W/ParentScale+GetVerticalScrollRange(Pair.Key))*UIScale/GetFrameScale(Pair.Value);
            const auto Size=Slot->GetSize(); Slot->SetSize(FVector2D(Size.X,FMath::Max(Size.Y,double(Height))));
        }
}

void FWowFrameManager::ApplyElementAnchors(UWidget* Widget, UCanvasPanel* Parent,
    const TArray<FWowAnchor>& Anchors, float Width, float Height, bool bAllPoints,
    float ParentWidth, float ParentHeight)
{
    auto* Slot = Widget ? Cast<UCanvasPanelSlot>(Widget->Slot) : nullptr;
    if (!Slot) return;
    if (!Parent) Parent = Cast<UCanvasPanel>(Widget->GetParent());
    const FString Owner = CanvasNames.FindRef(Parent);
    const auto OwnerRect = GetFrameRect(Owner);
    const float OwnerScale = FindFrame(Owner) >= 0 ? GetEffectiveFrameScale(FindFrame(Owner))
        : (ParentWidth > 0 && OwnerRect.W > 0 ? OwnerRect.W / ParentWidth : 1.f);
    Slot->SetAutoSize(false);
    Slot->SetAlignment(FVector2D::ZeroVector);
    if (bAllPoints)
    {
        Slot->SetAnchors(FAnchors(0,0,1,1)); Slot->SetOffsets(FMargin(0));
        if (auto* Label = Cast<UWowTextBlock>(Widget))
        {
            Label->SetWrapTextAt(Label->CanWordWrap() ? ParentWidth * UIScale : 0.f);
            Label->SetTextOverflowPolicy(ETextOverflowPolicy::MultilineEllipsis);
            Label->SetClipping(EWidgetClipping::OnDemand);
            Label->SetUnitNameDisplayWidth(0);
            Label->RefreshRichStyle(UIScale);
            Label->UpdateFontLayout(OwnerScale, FVector2D(ParentWidth, ParentHeight));
        }
        return;
    }
    Slot->SetAnchors(FAnchors(0,0));
    bool bAutoSize = Cast<UTextBlock>(Widget) && (Width <= 0 || Height <= 0);
    if (const auto* Image = Cast<UImage>(Widget))
    {
        const bool Empty=Image->GetBrush().DrawAs==ESlateBrushDrawType::NoDrawType;
        if (Width <= 0) Width = Empty?0:Image->GetBrush().ImageSize.X;
        if (Height <= 0) Height = Empty?0:Image->GetBrush().ImageSize.Y;
    }
    const auto Target = [&](const FWowAnchor& A)
    {
        const auto Relative = A.RelativeTo.IsEmpty() ? OwnerRect : GetFrameRect(A.RelativeTo);
        return (FVector2D(Relative.X - OwnerRect.X, Relative.Y - OwnerRect.Y)
            + GetAnchorPointOffset(A.RelativePoint, Relative.W, Relative.H)) / OwnerScale
            + FVector2D(A.OffsetX, -A.OffsetY);
    };
    FVector2D Point(ParentWidth/2,ParentHeight/2), Fraction(.5,.5);
    if (!Anchors.IsEmpty())
    {
        for(int32 Axis=0;Axis<2;++Axis)
        {
            int32 First=0;
            for(int32 I=1;I<Anchors.Num();++I)
                if(FMath::Abs(GetAnchorPointOffset(Anchors[I].Point,1,1)[Axis]-.5)>FMath::Abs(GetAnchorPointOffset(Anchors[First].Point,1,1)[Axis]-.5)) First=I;
            Point[Axis]=Target(Anchors[First])[Axis]; Fraction[Axis]=GetAnchorPointOffset(Anchors[First].Point,1,1)[Axis];
            for(const auto& A:Anchors)
            {
                const double Other=GetAnchorPointOffset(A.Point,1,1)[Axis];
                if(FMath::Abs(Other-Fraction[Axis])>.99) { (Axis==0?Width:Height)=(Target(A)[Axis]-Point[Axis])/(Other-Fraction[Axis]); bAutoSize=false; }
            }
        }
    }
    if(auto* Text=Cast<UTextBlock>(Widget))
    {
        // A horizontal text constraint still needs its natural wrapped height.
        // Treating an unspecified height as zero erased quest descriptions.
        auto* Label=Cast<UWowTextBlock>(Text);
        // A bounded nameplate-sized FontString fits one line. Slate otherwise
        // expands a wrapped target name past its XML height into the HP bar.
        const bool SingleLine=Width>0 && Height>0 && Height*UIScale < Text->GetFont().Size*2.f;
        Text->SetWrapTextAt(Width>0 && !SingleLine && (!Label || Label->CanWordWrap())?Width*UIScale:0);
        const bool bBoundedHeight = Height > 0;
        const ETextOverflowPolicy Overflow = SingleLine ? ETextOverflowPolicy::Ellipsis
            : (bBoundedHeight ? ETextOverflowPolicy::MultilineEllipsis : ETextOverflowPolicy::Clip);
        Text->SetTextOverflowPolicy(Overflow);
        Text->SetClipping(bBoundedHeight ? EWidgetClipping::OnDemand : EWidgetClipping::Inherit);
        if (Label)
        {
            Label->SetUnitNameDisplayWidth(SingleLine ? Width * UIScale : 0);
            Label->RefreshRichStyle(UIScale);
        }
        if (Label)
        {
            Text->TakeWidget();
            if (const auto Natural = Label->UpdateFontLayout(OwnerScale, FVector2D(Width, Height)))
            {
                if (Width <= 0) Width = FMath::Max(1., Natural->X);
                if (Height <= 0) Height = FMath::Max(1., Natural->Y);
                const FVector2D Size(Width, Height);
                Slot->SetPosition((Point - Fraction * Size) * UIScale);
                Slot->SetSize(Size * UIScale);
                return;
            }
        }
        Text->TakeWidget()->Invalidate(EInvalidateWidgetReason::Prepass);
        Text->ForceLayoutPrepass(); const auto Desired=Text->GetDesiredSize()/UIScale;
        if(Width<=0)
        {
            // Fractional DPI/parent scales can clip the final glyph at its
            // advance boundary. Reserve a physical pixel for glyph overhang.
            const float Pixel=1/FMath::Max(.001f,RawViewportScale*OwnerScale);
            // CSimpleFontString::GetWidth uses one UI unit for an empty
            // region. There is no glyph or shadow to reserve space for.
            Width=Label && !Label->HasDisplayContent() ? 1.f : FMath::CeilToFloat(Desired.X/Pixel)*Pixel+Pixel;
        }
        if (!bBoundedHeight)
            Height = Desired.Y;
        else if (Desired.Y > Height && Label)
        {
            // Wrath grants even a short FontString enough space for one line.
            // A wrapped paragraph must still fit inside its declared height.
            const float OneLineHeight = Label->GetMinimumLineHeight() / UIScale;
            Height = FMath::Max(Height, FMath::Min(OneLineHeight, float(Desired.Y)));
        }
        bAutoSize=false;
    }
    if (bAutoSize)
    {
        Slot->SetAutoSize(true); Slot->SetAlignment(Fraction); Slot->SetPosition(Point*UIScale);
    }
    else
    {
        const FVector2D Size(FMath::Max(0.f,Width), FMath::Max(0.f,Height));
        Slot->SetPosition((Point-Fraction*Size)*UIScale); Slot->SetSize(Size*UIScale);
    }
}

void FWowFrameManager::UpdateViewportLayout()
{
    FVector2D Viewport = FVector2D::ZeroVector;
    if (GEngine && GEngine->GameViewport) GEngine->GameViewport->GetViewportSize(Viewport);
    if (Viewport.X >= 100 && Viewport.Y >= 100 && !Viewport.Equals(LayoutViewport))
    {
        LayoutViewport = Viewport;
        RawViewportScale = Viewport.Y / 768.f;
        const float Dpi = GetDefault<UUserInterfaceSettings>()->GetDPIScaleBasedOnSize(FIntPoint(Viewport.X, Viewport.Y));
        UIScale = RawViewportScale / FMath::Max(Dpi, 0.01f);
        FrameRects.Add(TEXT("UIParent"), FFrameRect(0, 0, Viewport.X / RawViewportScale, 768));
        if(auto* Root=Frames.Find(FindFrame(TEXT("UIParent")))) { Root->Def.Width=Viewport.X/RawViewportScale; Root->Def.Height=768; }
        UpdateInterfaceScale(true);
        bLayoutDirty = true;
    }
    if (bLayoutDirty) RefreshLayout();
    for(const auto& Text:RichTextWidgets) if(Text.IsValid() && Text->Markup().Formatted) Text->RefreshRichStyle(UIScale);
}
