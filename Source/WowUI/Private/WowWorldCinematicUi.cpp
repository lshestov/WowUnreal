#include "WowUIManager.h"

#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Framework/Application/SlateApplication.h"
#include "LuaApi/LuaApiRegistry.h"
#include "Styling/CoreStyle.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"
#include "WowKeyBindings.h"

#if __has_include("lua.h")
extern "C" {
#include "lua.h"
}
#endif

#define LOCTEXT_NAMESPACE "WowWorldCinematic"

namespace
{
float CinematicBarHeight(float Width, float Height)
{
    // CinematicFrame.lua retains the 1024x128 XML bars at 4:3 and fits a 2:1 view on wider displays.
    return Width * 3.f > Height * 4.f ? FMath::Max(0.f, (Height - Width * .5f) * .5f) : Height / 6.f;
}

FString CinematicMenuBinding(FWowLuaVM* Vm)
{
#if __has_include("lua.h")
    if (lua_State* State = Vm ? Vm->GetState() : nullptr)
    {
        Vm->BeginCallback();
        lua_getglobal(State, "GetBindingKey");
        if (lua_isfunction(State, -1))
        {
            lua_pushliteral(State, "TOGGLEGAMEMENU");
            if (lua_pcall(State, 1, 1, 0) == 0)
            {
                const char* Key = lua_tostring(State, -1);
                const FString Result = Key ? UTF8_TO_TCHAR(Key) : TEXT("");
                lua_pop(State, 1);
                return Result;
            }
        }
        lua_pop(State, 1);
    }
#endif
    return {};
}
}

void UWowUIManager::BeginWorldCinematic()
{
    if (bWorldCinematicActive) return;
    bWorldCinematicActive = true;
    WorldCinematicStop = EWorldCinematicStop::None;
    if (FSlateApplication::IsInitialized() && GEngine && GEngine->GameViewport)
        FSlateApplication::Get().SetAllUserFocusToGameViewport();
    ApplyWorldUiVisibility();
    ShowWorldCinematicUi();
}

void UWowUIManager::EndWorldCinematic()
{
    if (!bWorldCinematicActive) return;
    bWorldCinematicActive = false;
    WorldCinematicStop = EWorldCinematicStop::None;
    bWorldCinematicStockBars = false;
    if (bWorldCinematicStartPublished)
    {
        bWorldCinematicStartPublished = false;
        EventSystem->FireEvent(TEXT("CINEMATIC_STOP"));
        FrameManager->SetFrameVisible(FrameManager->FindFrame(TEXT("CinematicFrame")), false);
        FrameManager->SetFrameVisible(FrameManager->FindFrame(TEXT("UIParent")), bWorldCinematicHudWasShown);
    }
    if (FrameManager) FrameManager->SetWorldCinematicFrame({});
    ApplyWorldUiVisibility();
}

void UWowUIManager::RequestWorldCinematicStop()
{
    if (bWorldCinematicActive && WorldCinematicStop == EWorldCinematicStop::None)
        WorldCinematicStop = EWorldCinematicStop::Pending;
}

bool UWowUIManager::ConsumeWorldCinematicStop()
{
    if (WorldCinematicStop != EWorldCinematicStop::Pending) return false;
    WorldCinematicStop = EWorldCinematicStop::Consumed;
    return true;
}

bool UWowUIManager::DispatchWorldCinematicKey(const FString& Key)
{
    if (!bWorldCinematicActive) return false;
    const int64 Handle = FrameManager ? FrameManager->FindFrame(TEXT("CinematicFrame")) : INDEX_NONE;
    if (bWorldCinematicStartPublished && FrameManager->IsFrameDrawn(Handle) &&
        EventSystem->RunFrameScript(Handle, TEXT("OnKeyDown"), {Key}))
    {
        if (bWorldCinematicEscapeFallback && Key == TEXT("ESCAPE")) RequestWorldCinematicStop();
        return true;
    }

    const FString Binding = FWowKeyBindings::Action(LuaVM ? LuaVM->GetState() : nullptr, Key, true, true);
    if (Key == TEXT("ESCAPE") || Binding == TEXT("TOGGLEGAMEMENU")) RequestWorldCinematicStop();
    else if (Binding == TEXT("SCREENSHOT") && UIContext && UIContext->RunBindingCommand)
        UIContext->RunBindingCommand(Binding, true);
    return true;
}

void UWowUIManager::ShowWorldCinematicUi()
{
    if (FrameManager && bUILoaded && !bWorldCinematicStartPublished)
    {
        const int64 Hud = FrameManager->FindFrame(TEXT("UIParent"));
        bWorldCinematicHudWasShown = FrameManager->IsFrameVisible(Hud);
        bWorldCinematicStartPublished = true;
        EventSystem->FireEvent(TEXT("CINEMATIC_START"));
        if (!bWorldCinematicActive) return;
        // The stock handler calls ShowUIPanel on the parentless full-screen frame.
        // Keep it usable if FrameXML is incomplete while still publishing the event.
        const int64 Handle = FrameManager->FindFrame(TEXT("CinematicFrame"));
        if (Handle >= 0 && !FrameManager->IsFrameVisible(Handle)) FrameManager->SetFrameVisible(Handle, true);
        FrameManager->SetWorldCinematicFrame(TOptional<int64>(Handle));
        bWorldCinematicStockBars = FrameManager->IsFrameDrawn(Handle) &&
            FrameManager->GetNamedTexture(TEXT("UpperBlackBar")) && FrameManager->GetNamedTexture(TEXT("LowerBlackBar"));
    }
    else if (FrameManager && !bWorldCinematicStartPublished)
    {
        FrameManager->SetWorldCinematicFrame(TOptional<int64>(INDEX_NONE));
    }

    const FString Key = CinematicMenuBinding(LuaVM.Get());
    bWorldCinematicEscapeFallback = Key.IsEmpty();
    FString KeyLabel = Key.IsEmpty() ? TEXT("ESCAPE") : Key;
    if (EventSystem)
    {
        const FString StringKey = TEXT("KEY_") + KeyLabel;
        const FString LocalizedKey = EventSystem->ResolveText(StringKey);
        if (LocalizedKey != StringKey && !LocalizedKey.IsEmpty()) KeyLabel = LocalizedKey;
    }
    if (KeyLabel == TEXT("ESCAPE")) KeyLabel = LOCTEXT("Escape", "Escape").ToString();
    WorldCinematicHint = FText::Format(LOCTEXT("SkipHint", "Press {0} to skip"), FText::FromString(KeyLabel));
    UpdateWorldCinematicBars();
    CreateWorldCinematicOverlay();
}

void UWowUIManager::UpdateWorldCinematicBars()
{
    if (!bWorldCinematicStockBars) return;
    const int64 Handle = FrameManager->FindFrame(TEXT("CinematicFrame"));
    const FVector4 Rect = FrameManager->GetLayoutRect(Handle);
    const float Scale = FrameManager->GetEffectiveFrameScale(Handle);
    const float Width = Rect.Z / Scale;
    const float Height = Rect.W / Scale;
    const float Bar = CinematicBarHeight(Width, Height);
    FrameManager->SetRegionSize(TEXT("UpperBlackBar"), Width, Bar);
    FrameManager->SetRegionSize(TEXT("LowerBlackBar"), Width, Bar);
}

void UWowUIManager::CreateWorldCinematicOverlay()
{
    if (WorldCinematicOverlay || !FSlateApplication::IsInitialized() || !GEngine || !GEngine->GameViewport) return;
    const TWeakObjectPtr<UWowUIManager> WeakThis(this);
    const auto MakeBar = [WeakThis]
    {
        return SNew(SBox)
            .Visibility_Lambda([WeakThis]
            {
                return WeakThis.IsValid() && !WeakThis->bWorldCinematicStockBars
                    ? EVisibility::HitTestInvisible : EVisibility::Collapsed;
            })
            .HeightOverride_Lambda([WeakThis]() -> FOptionalSize
            {
                const auto* Ui = WeakThis.Get();
                if (!Ui || !Ui->FrameManager) return FOptionalSize(0.f);
                const FVector4 Rect = Ui->FrameManager->GetLayoutRect(Ui->FrameManager->FindFrame(TEXT("UIParent")));
                return FOptionalSize(CinematicBarHeight(Rect.Z, Rect.W) * Ui->FrameManager->GetUIScale());
            })
            [
                SNew(SBorder)
                    .BorderImage(FCoreStyle::Get().GetBrush(TEXT("WhiteBrush")))
                    .BorderBackgroundColor(FLinearColor::Black)
            ];
    };
    WorldCinematicOverlay = SNew(SOverlay)
        .Visibility_Lambda([WeakThis]
        {
            return WeakThis.IsValid() && WeakThis->bWorldUiVisible && WeakThis->IsWorldCinematicActive()
                ? EVisibility::HitTestInvisible : EVisibility::Collapsed;
        })
        + SOverlay::Slot().VAlign(VAlign_Top)[MakeBar()]
        + SOverlay::Slot().VAlign(VAlign_Bottom)[MakeBar()]
        + SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Bottom).Padding(12.f)
        [
            SNew(STextBlock)
                .Text_Lambda([WeakThis] { return WeakThis.IsValid() ? WeakThis->WorldCinematicHint : FText::GetEmpty(); })
                .ShadowOffset(FVector2D(1.f, 1.f))
                .ShadowColorAndOpacity(FLinearColor::Black)
        ];
    GEngine->GameViewport->AddViewportWidgetContent(WorldCinematicOverlay.ToSharedRef(), 92);
}

#undef LOCTEXT_NAMESPACE
