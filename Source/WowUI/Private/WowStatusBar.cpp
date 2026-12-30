#include "WowFrameManager.h"
#include "WowEventSystem.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/Image.h"
#include "Components/ProgressBar.h"

namespace
{
void SetProgressBrush(UProgressBar& Bar, const FSlateBrush& Brush)
{
    auto Style = Bar.GetWidgetStyle();
    Style.SetFillImage(Brush);
    Bar.SetWidgetStyle(Style);
}
}

FString FWowFrameManager::GetStatusBarTextureName(int64 Handle) const
{
    const auto* State = StatusBarTextures.Find(Handle);
    return State ? State->Region : FString();
}

FString FWowFrameManager::EnsureStatusBarTexture(int64 Handle)
{
    auto* Bar = GetStatusBarWidget(Handle);
    const auto* Definition = GetFrameDef(Handle);
    auto* Canvas = Cast<UCanvasPanel>(GetWidgetForHandle(Handle));
    if (!Bar || !Definition || !Canvas) return {};

    auto& State = StatusBarTextures.FindOrAdd(Handle);
    if (!State.Region.IsEmpty()) return State.Region;
    if (State.ExplicitPath.IsSet() && State.ExplicitPath->IsEmpty()) return {};
    if (!State.ExplicitPath.IsSet() && !Definition->BarTexture.IsSet()) return {};

    FWowTextureElement Texture;
    if (State.ExplicitPath.IsSet()) Texture.File = *State.ExplicitPath;
    else Texture = *Definition->BarTexture;
    Texture.Name.ReplaceInline(TEXT("$parent"), *Definition->Name);
    if (Texture.Name.IsEmpty()) Texture.Name = FString::Printf(TEXT("__WowStatusFill_%lld_%u"), Handle, ++StatusBarTextureSerial);
    Texture.Anchors.Reset();
    Texture.bSetAllPoints = true;
    Texture.VertexColor = Bar->GetFillColorAndOpacity();

    FWowFrameDef Regions;
    Regions.Name = Definition->Name;
    auto& Layer = Regions.Layers.AddDefaulted_GetRef();
    Layer.Level = State.ExplicitPath.IsSet() ? State.PathLayer : Definition->BarDrawLayer.Get(EWowDrawLayer::ARTWORK);
    Layer.Textures.Add(Texture);
    CreateLayerContent(Canvas, Regions, Handle, true);

    if (auto* Layout = FindRegionLayout(GetNamedTexture(Texture.Name)))
    {
        Layout->StatusBarHandle = Handle;
        State.Region = Texture.Name;
        SetUnpromotedStatusBarTexture(Handle, nullptr, {});
        UpdateStatusBarTexture(Handle, true);
    }
    return State.Region;
}

void FWowFrameManager::SetUnpromotedStatusBarTexture(
    int64 Handle, UTexture2D* Texture, const FString& Path, EWowDrawLayer Layer)
{
    auto* Bar = GetStatusBarWidget(Handle);
    if (!Bar) return;
    auto& State = StatusBarTextures.FindOrAdd(Handle);
    if (State.Region.IsEmpty())
    {
        State.ExplicitPath = Path;
        State.PathLayer = Layer;
    }
    FSlateBrush Brush;
    Brush.DrawAs = Texture ? ESlateBrushDrawType::Image : ESlateBrushDrawType::NoDrawType;
    if (Texture) Brush.SetResourceObject(Texture);
    SetProgressBrush(*Bar, Brush);
}

void FWowFrameManager::ClearStatusBarTexture(int64 Handle)
{
    auto& State = StatusBarTextures.FindOrAdd(Handle);
    FString Name = MoveTemp(State.Region);
    if (EventSystem)
    {
        EventSystem->ReleaseStatusBarTextureObject(Name, true);
        EventSystem->ReleaseRegionObject(Name);
    }
    TrackRegion(Name, -1);
    if (auto* Image = GetNamedTexture(Name))
    {
        Image->RemoveFromParent();
        const int32 Index = FindRegionLayoutIndex(Image);
        if (Index != INDEX_NONE)
        {
            bStatusBarAnchorTargetsDirty |= !RegionLayouts[Index].Anchors.IsEmpty();
            RegionLayoutIndices.Remove(FObjectKey(Image));
            RegionLayouts.RemoveAtSwap(Index, 1, EAllowShrinking::No);
            if (RegionLayouts.IsValidIndex(Index) && RegionLayouts[Index].Widget.IsValid())
                RegionLayoutIndices.FindOrAdd(FObjectKey(RegionLayouts[Index].Widget.Get())) = Index;
        }
        NamedTextureWidgets.Remove(Name);
        RegionOwners.Remove(Name);
        UnanchoredRegions.Remove(Name);
        InvalidateStatusBarFillLayout(Name);
    }
    SetUnpromotedStatusBarTexture(Handle, nullptr, {});
}

bool FWowFrameManager::AdoptStatusBarTexture(
    int64 Handle, const FString& Name, EWowDrawLayer Layer)
{
    auto* Bar = GetStatusBarWidget(Handle);
    auto* Image = GetNamedTexture(Name);
    auto* Layout = FindRegionLayout(Image);
    if (!Bar || !Layout) return false;
    if (GetStatusBarTextureName(Handle) == Name) return true;
    if (!ReparentRegion(Name, Handle)) return false;

    ClearStatusBarTexture(Handle);
    Layout = FindRegionLayout(Image);
    Layout->StatusBarHandle = Handle;
    Layout->bUnanchored = false;
    UnanchoredRegions.Remove(Name);
    StatusBarTextures.FindOrAdd(Handle).Region = Name;
    SetRegionDrawLayer(Image, Layer);
    UpdateStatusBarTexture(Handle, true);
    return true;
}

void FWowFrameManager::SetStatusBarPercent(int64 Handle, float Percent)
{
    auto* Bar = GetStatusBarWidget(Handle);
    if (!Bar || !FMath::IsFinite(Percent)) return;
    const float Previous = Bar->GetPercent();
    Bar->SetPercent(FMath::Clamp(Percent, 0.f, 1.f));
    if (Previous != Bar->GetPercent()) UpdateStatusBarTexture(Handle, true);
}

void FWowFrameManager::SetStatusBarOrientation(int64 Handle, bool bVertical)
{
    auto* Bar = GetStatusBarWidget(Handle);
    if (!Bar) return;
    Bar->SetBarFillType(bVertical ? EProgressBarFillType::BottomToTop : EProgressBarFillType::LeftToRight);
    if (auto* Definition = GetMutableFrameDef(Handle)) Definition->Orientation = bVertical ? TEXT("VERTICAL") : TEXT("HORIZONTAL");
    UpdateStatusBarTexture(Handle, false);
}

void FWowFrameManager::SetStatusBarColor(int64 Handle, const FLinearColor& Color)
{
    if (auto* Bar = GetStatusBarWidget(Handle)) Bar->SetFillColorAndOpacity(Color);
    if (auto* Texture = GetNamedTexture(GetStatusBarTextureName(Handle))) Texture->SetColorAndOpacity(Color);
}

FLinearColor FWowFrameManager::GetStatusBarColor(int64 Handle) const
{
    if (const auto* Texture = GetNamedTexture(GetStatusBarTextureName(Handle))) return Texture->GetColorAndOpacity();
    if (const auto* Bar = GetStatusBarWidget(Handle)) return Bar->GetFillColorAndOpacity();
    return FLinearColor::White;
}

void FWowFrameManager::UpdateStatusBarTexture(int64 Handle, bool bUpdateVisibility)
{
    const auto* State = StatusBarTextures.Find(Handle);
    if (!State || State->Region.IsEmpty()) return;
    if (auto* Image = GetNamedTexture(State->Region))
    {
        if (bUpdateVisibility)
        {
            if (auto* Layout = FindRegionLayout(Image))
            {
                Layout->bUnanchored = false;
                UnanchoredRegions.Remove(State->Region);
                if (GetStatusBarWidget(Handle)->GetPercent() > 0.f)
                {
                    if (Image->GetVisibility() == ESlateVisibility::Collapsed)
                        Image->SetVisibility(ESlateVisibility::HitTestInvisible);
                    ApplyRegionDrawLayer(*Layout);
                }
                else Image->SetVisibility(ESlateVisibility::Collapsed);
            }
        }
        InvalidateStatusBarFillLayout(State->Region);
    }
}

void FWowFrameManager::ApplyRegionPlacement(const FRegionLayout& Region, float Width, float Height)
{
    if (const auto* Bar = Region.StatusBarHandle >= 0 ? GetStatusBarWidget(Region.StatusBarHandle) : nullptr)
    {
        if (auto* Slot = Cast<UCanvasPanelSlot>(Region.Widget->Slot))
        {
            const auto* Definition = GetFrameDef(Region.StatusBarHandle);
            const bool bVertical = Definition && Definition->Orientation.Equals(TEXT("VERTICAL"), ESearchCase::IgnoreCase);
            const float Fraction = Bar->GetPercent();
            Slot->SetAnchors(FAnchors(0,0));
            Slot->SetAlignment(FVector2D::ZeroVector);
            Slot->SetAutoSize(false);
            Slot->SetPosition(bVertical ? FVector2D(0, Height * (1.f - Fraction) * UIScale) : FVector2D::ZeroVector);
            Slot->SetSize(FVector2D(bVertical ? Width : Width * Fraction, bVertical ? Height * Fraction : Height) * UIScale);
        }
        return;
    }
    ApplyElementAnchors(Region.Widget.Get(), nullptr, Region.Anchors, Region.Width, Region.Height, Region.bAllPoints, Width, Height);
}
