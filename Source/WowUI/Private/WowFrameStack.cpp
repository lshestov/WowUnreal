#include "WowFrameManager.h"

#include "Components/PanelWidget.h"
#include "Misc/ScopeExit.h"
#include "WowEventSystem.h"

namespace
{
struct FFrameStackRow
{
    FString Name;
    EWowFrameStrata Strata;
    int32 Level;
    int64 Handle;
    bool bDrawn;
    bool bMouseEnabled;
};

const FLinearColor MouseColors[] = {FColor(255, 153, 102).ReinterpretAsLinear(), FColor(221, 221, 136).ReinterpretAsLinear()};
const FLinearColor PassiveColors[] = {FColor(102, 153, 255).ReinterpretAsLinear(), FColor(136, 221, 221).ReinterpretAsLinear()};
const FLinearColor HiddenColors[] = {FColor(102, 102, 102).ReinterpretAsLinear(), FColor(153, 153, 153).ReinterpretAsLinear()};
const FLinearColor TitleColor = FColor(255, 210, 0).ReinterpretAsLinear();
}

const char* FWowFrameManager::FrameStrataName(EWowFrameStrata Strata)
{
    switch (Strata)
    {
    case EWowFrameStrata::BACKGROUND: return "BACKGROUND";
    case EWowFrameStrata::LOW: return "LOW";
    case EWowFrameStrata::MEDIUM: return "MEDIUM";
    case EWowFrameStrata::HIGH: return "HIGH";
    case EWowFrameStrata::DIALOG: return "DIALOG";
    case EWowFrameStrata::FULLSCREEN: return "FULLSCREEN";
    case EWowFrameStrata::FULLSCREEN_DIALOG: return "FULLSCREEN_DIALOG";
    case EWowFrameStrata::TOOLTIP: return "TOOLTIP";
    default: return "MEDIUM";
    }
}

void FWowFrameManager::TooltipSetFrameStack(int64 TooltipHandle, bool bShowHidden)
{
    const auto* Tooltip = GetFrameDef(TooltipHandle);
    if (!Tooltip || Tooltip->Type != EWowFrameType::GameTooltip || RefreshingFrameStacks.Contains(TooltipHandle))
        return;
    RefreshingFrameStacks.Add(TooltipHandle);
    ON_SCOPE_EXIT { RefreshingFrameStacks.Remove(TooltipHandle); };

    if (bLayoutDirty) RefreshLayout();
    const FVector2D Pointer = LastPointerPosition / RawViewportScale;
    const auto ContainsPointer = [&Pointer](const FFrameRect& Rect)
    {
        return Rect.W > 0 && Rect.H > 0 && Pointer.X >= Rect.X && Pointer.X <= Rect.X + Rect.W &&
            Pointer.Y >= Rect.Y && Pointer.Y <= Rect.Y + Rect.H;
    };
    const FFrameRect Root = GetFrameRect(TEXT("UIParent"));
    TArray<FFrameStackRow, TInlineAllocator<24>> Rows;
    if (ContainsPointer(Root))
    {
        const auto* OverlayFrame = GetWidgetForHandle(FrameAboveNativeWindows);
        const auto* OverlayCanvas = OverlayFrame ? OverlayFrame->GetParent() : nullptr;
        for (const auto& Pair : Frames)
        {
            const auto& Definition = Pair.Value.Def;
            // WorldFrame represents the actual game viewport and deliberately has no UMG widget.
            const bool bWorldFrame = Definition.Type == EWowFrameType::WorldFrame;
            if (Definition.bVirtual || (!Pair.Value.Widget.IsValid() && !bWorldFrame)) continue;
            const auto* CachedRect = FrameRects.Find(Definition.Name);
            if (!CachedRect && !bShowHidden && !bWorldFrame) continue;
            const FFrameRect Rect = CachedRect ? *CachedRect : GetFrameRect(Definition.Name);
            // The original reports drawn bounds, including frames that cannot take a click.
            if (!ContainsPointer(Rect)) continue;

            bool bDrawn = bWorldFrame ? IsFrameHierarchyShown(Pair.Key) : IsFrameDrawn(Pair.Key);
            bool bClipped = false;
            int64 Child = Pair.Key;
            for (int32 Depth = 0; Child >= 0 && Depth < 64; ++Depth)
            {
                if (Child == FrameAboveNativeWindows && (!OverlayCanvas || !OverlayCanvas->IsVisible()))
                    bDrawn = false;
                const int64 Parent = GetParentHandle(Child);
                const auto* ParentDefinition = GetFrameDef(Parent);
                if (ParentDefinition && ParentDefinition->Type == EWowFrameType::ScrollFrame &&
                    GetScrollChild(Parent) == Child && !ContainsPointer(GetFrameRect(ParentDefinition->Name)))
                {
                    bClipped = true;
                    break;
                }
                Child = Parent;
            }
            if (bClipped || (!bDrawn && !bShowHidden)) continue;
            const FString Name = Definition.bAnonymous ?
                FString::Printf(TEXT("<unnamed frame %lld>"), Pair.Key) : Definition.Name;
            Rows.Add({Name, Definition.Strata, Definition.FrameLevel, Pair.Key, bDrawn, IsFrameMouseEnabled(Pair.Key)});
        }
    }

    // The 12340 diagnostic groups by descending strata and level, then alphabetizes equal layers.
    Rows.Sort([](const FFrameStackRow& A, const FFrameStackRow& B)
    {
        if (A.Strata != B.Strata) return A.Strata > B.Strata;
        if (A.Level != B.Level) return A.Level > B.Level;
        const int32 NameOrder = A.Name.Compare(B.Name, ESearchCase::IgnoreCase);
        return NameOrder ? NameOrder < 0 : A.Handle < B.Handle;
    });

    const FString Coordinates = FString::Printf(TEXT("(%.2f, %.2f)"), Pointer.X, Root.H - Pointer.Y);
    const FString Title = EventSystem ? EventSystem->ResolveText(TEXT("DEBUG_FRAMESTACK")) : TEXT("Frame Stack");
    // Hide the old rows and send OnTooltipCleared without shrinking the frame on every tick.
    TooltipClearLines(TooltipHandle, false);
    // OnTooltipCleared can remove the frame or reallocate tooltip state.
    if (!GetFrameDef(TooltipHandle)) return;
    auto& State = *GetTooltipState(TooltipHandle);
    const int32 TitleIndex = State.DoubleLines.Add({Title, Coordinates, FLinearColor::White, TitleColor});
    State.LineOrder.Add(~TitleIndex);
    TOptional<EWowFrameStrata> Strata;
    int32 LastLevel = 0;
    int32 ColorIndex = 0;
    for (const auto& Row : Rows)
    {
        if (!Strata.IsSet() || Strata.GetValue() != Row.Strata)
        {
            Strata = Row.Strata;
            LastLevel = Row.Level;
            ColorIndex = 0;
            State.LineOrder.Add(State.Lines.Add({UTF8_TO_TCHAR(FrameStrataName(Row.Strata)), FLinearColor::White}));
        }
        else if (LastLevel != Row.Level)
        {
            LastLevel = Row.Level;
            ColorIndex ^= 1;
        }
        const auto& Palette = !Row.bDrawn ? HiddenColors : Row.bMouseEnabled ? MouseColors : PassiveColors;
        State.LineOrder.Add(State.Lines.Add({FString::Printf(TEXT(" <%d> %s"), Row.Level, *Row.Name), Palette[ColorIndex]}));
    }
    // Build the snapshot as one tooltip update instead of re-laying out once per printed row.
    TooltipUpdateDisplay(TooltipHandle);
    if (EventSystem) EventSystem->RunFrameScript(TooltipHandle, TEXT("OnTooltipSetFrameStack"));
    SetFrameVisible(TooltipHandle, true);
}
