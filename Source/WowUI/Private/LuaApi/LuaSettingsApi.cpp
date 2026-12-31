#include "LuaApiRegistry.h"
#include "WowConnectionManager.h"
#include "WowVisibleEquipment.h"
#include "WowEventSystem.h"
#include "WowCameraOptions.h"
#include "WowFrameManager.h"
#include "WowAudioManager.h"
#include "WowRenderSettings.h"
#include "../WowPresentationSettings.h"
#include "WowSavedVariables.h"
#include "WowAddonLoader.h"
#include "Formats/Dbc/DbcStore.h"
#include "GameFramework/GameUserSettings.h"
#include "Kismet/GameplayStatics.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "DynamicRHI.h"
#include "GenericPlatform/GenericWindow.h"
#include "RHIGlobals.h"
#include "UnrealClient.h"
#include "HAL/IConsoleManager.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Widgets/SWindow.h"

#if PLATFORM_WINDOWS
#include "Windows/WindowsHWrapper.h"
#include "Windows/AllowWindowsPlatformTypes.h"
#include <CommCtrl.h>
#include "Windows/HideWindowsPlatformTypes.h"
#endif

#if __has_include("lua.h")
extern "C" {
#include "lua.h"
#include "lauxlib.h"
}
namespace
{
void Register(lua_State* L,const char* Name,lua_CFunction Function) { lua_pushcfunction(L,Function); lua_setglobal(L,Name); }
int ShowingSlot(lua_State* L, uint8 Slot)
{
    const auto* Context = WowLuaApi::GetContext(L);
    const auto* Player = Context && Context->EntityManager ? Context->EntityManager->GetLocalPlayer() : nullptr;
    if (Player && WowVisibleEquipment::IsSlotShown(*Player,Slot)) lua_pushinteger(L,1);
    else lua_pushnil(L);
    return 1;
}
UWorld* World(lua_State* L)
{
    auto* C=WowLuaApi::GetContext(L); if(!C || !C->ConnectionManager || !C->ResolveActor) return nullptr;
    const auto* Actor=C->ResolveActor(C->ConnectionManager->PacketHandler.EntityManager.LocalPlayerGuid); return Actor?Actor->GetWorld():nullptr;
}
AWowAudioManager* ResolveAudioManager(lua_State* L) { auto* W=World(L); return W?Cast<AWowAudioManager>(UGameplayStatics::GetActorOfClass(W,AWowAudioManager::StaticClass())):nullptr; }
AWowAudioManager* ResolveAudioOutput(lua_State* L)
{
    auto* W = World(L);
    if (!W)
    {
        const auto* Context = WowLuaApi::GetContext(L);
        const auto* Owner = Context && Context->ConnectionManager
            ? Context->ConnectionManager->GetTypedOuter<AActor>() : nullptr;
        if (Owner) W = Owner->GetWorld();
    }
    return W ? Cast<AWowAudioManager>(UGameplayStatics::GetActorOfClass(W, AWowAudioManager::StaticClass())) : nullptr;
}
UWowCameraOptions* CameraOptions(lua_State* L, UWorld* SettingsWorld = nullptr)
{
    if (!SettingsWorld) SettingsWorld = World(L);
    if (!SettingsWorld)
    {
        const auto* Context = WowLuaApi::GetContext(L);
        const auto* Owner = Context && Context->ConnectionManager
            ? Context->ConnectionManager->GetTypedOuter<AActor>() : nullptr;
        if (Owner) SettingsWorld = Owner->GetWorld();
    }
    return SettingsWorld ? SettingsWorld->GetSubsystem<UWowCameraOptions>() : nullptr;
}
constexpr const TCHAR* SoundOutputDriverIndex = TEXT("sound_outputdriverindex");
constexpr const TCHAR* SoundOutputDriverName = TEXT("sound_outputdrivername");
bool IsSoundOutputOption(const FString& Name)
{
    return Name == SoundOutputDriverIndex || Name == SoundOutputDriverName;
}

bool IsCharacterMinimapZoom(const FString& Name)
{
    return Name == TEXT("minimapzoom") || Name == TEXT("minimapinsidezoom");
}

bool Preference(lua_State* L,const FString& Name,FString& Value);
struct FNumericOption { const TCHAR* Name; const TCHAR* Default; float Minimum,Maximum; };
constexpr FNumericOption UiScale{TEXT("uiscale"), TEXT("1"), .64f, 1.f};
constexpr FNumericOption UseUiScale{TEXT("useuiscale"), TEXT("0"), 0.f, 1.f};
constexpr FNumericOption Gamma{TEXT("gamma"), TEXT("1"), .5f, 1.5f};
constexpr FNumericOption StopAutoAttackOnTargetChange{TEXT("stopautoattackontargetchange"), TEXT("0"), 0.f, 1.f};
constexpr FNumericOption CameraWater{TEXT("camerawatercollision"), TEXT("1"), 0.f, 1.f};
constexpr FNumericOption InstantQuestText{TEXT("questfadingdisable"), TEXT("1"), 0.f, 1.f};
constexpr FNumericOption AutoSelfCast{TEXT("autoselfcast"), TEXT("1"), 0.f, 1.f};
constexpr FNumericOption CameraInvert{TEXT("mouseinvertpitch"), TEXT("0"), 0.f, 1.f};
constexpr FNumericOption CameraZoom{TEXT("cameradistancemaxfactor"), TEXT("2"),
    UWowCameraOptions::ZoomFactorMin, UWowCameraOptions::ZoomFactorMax};
constexpr const TCHAR* DesktopGamma = TEXT("desktopgamma");
constexpr const TCHAR* VSyncName = TEXT("gxvsync");
constexpr const TCHAR* TripleBufferName = TEXT("gxtriplebuffer");
constexpr const TCHAR* FixLagName = TEXT("gxfixlag");
constexpr const char* GammaFormatKey = "gammaIsExponent";
constexpr float NeutralDisplayGamma = 2.2f;
// Display defaults use the window and size shipped in DefaultGameUserSettings.ini.
// The stock resolution panel resets its own two UI scale controls separately.
struct FDisplayDefault { const TCHAR* Name; const TCHAR* Value; };
constexpr FDisplayDefault DisplayDefaults[] = {
    {TEXT("gxmaximize"), TEXT("0")}, {TEXT("gxwindow"), TEXT("1")},
    {TEXT("gxresolution"), TEXT("1280x720")}, {VSyncName, TEXT("1")},
    {TripleBufferName, TEXT("0")}, {TEXT("gxcursor"), TEXT("1")},
    {FixLagName, TEXT("1")}, {TEXT("windowresizelock"), TEXT("0")},
    {DesktopGamma, TEXT("0")}, {Gamma.Name, Gamma.Default}
};
const FIntPoint DefaultDisplaySize(1280, 720);

const TCHAR* DisplayDefault(const FString& Name)
{
    for (const auto& Option : DisplayDefaults)
        if (Name == Option.Name) return Option.Value;
    return nullptr;
}

bool IsPresentationOption(const FString& Name)
{
    return Name == VSyncName || Name == TripleBufferName || Name == FixLagName;
}

FViewport* DisplayViewport()
{
    return GEngine && GEngine->GameViewport ? GEngine->GameViewport->Viewport : nullptr;
}

UGameUserSettings* DisplaySettings(const UWorld* SettingsWorld = nullptr)
{
    if (!SettingsWorld && GEngine && GEngine->GameViewport)
        SettingsWorld = GEngine->GameViewport->GetWorld();
    return SettingsWorld && SettingsWorld->WorldType == EWorldType::Game && DisplayViewport()
        ? UGameUserSettings::GetGameUserSettings() : nullptr;
}

WowDisplay::FStartupDisplay* StartupDisplay(lua_State* L)
{
    auto* Context = WowLuaApi::GetContext(L);
    return Context && Context->StartupDisplay.bUseEngineGeometry && DisplaySettings()
        ? &Context->StartupDisplay : nullptr;
}

int32 FixedBufferCount()
{
    return DisplaySettings() ? WowPresentation::FixedWindowBufferCount() : 0;
}

bool IsDisplaySize(const FIntPoint& Size)
{
    return Size.X >= 640 && Size.X <= 7680 && Size.Y >= 360 && Size.Y <= 4320;
}

FIntPoint ParseDisplaySize(const FString& Value)
{
    FString Width, Height;
    if (!Value.Split(TEXT("x"), &Width, &Height) || !Width.IsNumeric() || !Height.IsNumeric())
        return FIntPoint::ZeroValue;
    const FIntPoint Size(FCString::Atoi(*Width), FCString::Atoi(*Height));
    return IsDisplaySize(Size) && Value.Equals(FString::Printf(TEXT("%dx%d"), Size.X, Size.Y), ESearchCase::IgnoreCase)
        ? Size : FIntPoint::ZeroValue;
}

FIntPoint DisplaySize(lua_State* L)
{
    if (const auto* Startup = StartupDisplay(L))
    {
        const FIntPoint Size = Startup->RequestedSize.Get(DisplayViewport()->GetSizeXY());
        if (IsDisplaySize(Size)) return Size;
        const FIntPoint EngineSize = DisplaySettings()->GetScreenResolution();
        return IsDisplaySize(EngineSize) ? EngineSize : DefaultDisplaySize;
    }
    FString Value;
    if (Preference(L, TEXT("gxresolution"), Value))
    {
        const FIntPoint Size = ParseDisplaySize(Value);
        if (IsDisplaySize(Size)) return Size;
    }

    if (const auto* Settings = DisplaySettings())
    {
        const auto* Viewport = DisplayViewport();
        if (Viewport->GetWindowMode() == EWindowMode::Windowed && IsDisplaySize(Viewport->GetSizeXY()))
            return Viewport->GetSizeXY();
        if (IsDisplaySize(Settings->GetScreenResolution())) return Settings->GetScreenResolution();
    }
    return DefaultDisplaySize;
}

FIntPoint PanelDisplaySize(lua_State* L)
{
    if (StartupDisplay(L)) return DisplaySize(L);
    const auto* Viewport = DisplaySettings() ? DisplayViewport() : nullptr;
    if (Viewport && Viewport->GetWindowMode() == EWindowMode::Windowed && IsDisplaySize(Viewport->GetSizeXY()))
        return Viewport->GetSizeXY();
    return DisplaySize(L);
}

bool IsDisplayModeOption(const FString& Name)
{
    return Name == TEXT("gxresolution") || Name == TEXT("gxwindow") || Name == TEXT("gxmaximize");
}

EWindowMode::Type DisplayMode(lua_State* L, EWindowMode::Type Current)
{
    FString Window, Maximize;
    const bool bWindowed = Preference(L, TEXT("gxwindow"), Window)
        ? Window.ToBool() : Current != EWindowMode::Fullscreen;
    const bool bMaximized = Preference(L, TEXT("gxmaximize"), Maximize)
        ? Maximize.ToBool() : Current == EWindowMode::WindowedFullscreen;
    if (!bWindowed) return EWindowMode::Fullscreen;
    return bMaximized ? EWindowMode::WindowedFullscreen : EWindowMode::Windowed;
}

void ApplyDisplayMode(lua_State* L, const UWorld* SettingsWorld = nullptr)
{
    auto* Settings = DisplaySettings(SettingsWorld);
    if (!Settings) return;

    const auto* Viewport = DisplayViewport();
    const EWindowMode::Type Mode = DisplayMode(L, Viewport->GetWindowMode());
    const FIntPoint Size = DisplaySize(L);
    if (Settings->GetFullscreenMode() == Mode && Settings->GetScreenResolution() == Size
        && Viewport->GetWindowMode() == Mode
        && (Mode == EWindowMode::WindowedFullscreen || Viewport->GetSizeXY() == Size))
        return;

    Settings->SetScreenResolution(Size);
    Settings->SetFullscreenMode(Mode);
    Settings->ApplyResolutionSettings(false);
    Settings->ConfirmVideoMode();
    Settings->SaveSettings();
}

void ApplyDisplayOption(lua_State* L, const FString& Name, const FString& Value, UWorld* SettingsWorld)
{
    if (auto* Startup = StartupDisplay(L))
    {
        const auto* Viewport = DisplayViewport();
        const EWindowMode::Type Current = Viewport->GetWindowMode();
        if (Name == TEXT("gxwindow")) Startup->SetWindowed(Current, Value.ToBool());
        else if (Name == TEXT("gxmaximize")) Startup->SetMaximized(Current, Value.ToBool());
        else Startup->RequestedSize = ParseDisplaySize(Value);

        const EWindowMode::Type Mode = Startup->WindowMode(Current);
        const FIntPoint Size = DisplaySize(L);
        if (Current != Mode || (Mode != EWindowMode::WindowedFullscreen && Viewport->GetSizeXY() != Size))
        {
            // SetCVar has saved the explicit profile choice. Keep the engine's startup geometry out of GameUserSettings.
            UGameUserSettings::RequestResolutionChange(Size.X, Size.Y, Mode, false);
        }
        return;
    }
    ApplyDisplayMode(L, SettingsWorld);
}

#if PLATFORM_WINDOWS
HWND NativeDisplayWindow()
{
    const TSharedPtr<SWindow> Window = GEngine && GEngine->GameViewport ? GEngine->GameViewport->GetWindow() : nullptr;
    const TSharedPtr<FGenericWindow> NativeWindow = Window ? Window->GetNativeWindow() : nullptr;
    return NativeWindow ? static_cast<HWND>(NativeWindow->GetOSWindowHandle()) : nullptr;
}

constexpr UINT_PTR ResizeLockId = 1;
LRESULT CALLBACK WindowResizeLock(HWND Window, UINT Message, WPARAM WParam, LPARAM LParam, UINT_PTR Id, DWORD_PTR)
{
    if (Message == WM_NCDESTROY)
        ::RemoveWindowSubclass(Window, WindowResizeLock, Id);
    if (Message == WM_SYSCOMMAND && (WParam & 0xFFF0) == SC_SIZE)
        return 0;

    const LRESULT Result = ::DefSubclassProc(Window, Message, WParam, LParam);
    if (Message == WM_NCHITTEST && (Result == HTGROWBOX || (Result >= HTLEFT && Result <= HTBOTTOMRIGHT)))
        return HTBORDER;
    return Result;
}

void ApplyWindowResizeLock(bool bLocked, const UWorld* SettingsWorld = nullptr)
{
    if (!DisplaySettings(SettingsWorld)) return;
    const HWND Window = NativeDisplayWindow();
    if (!Window) return;
    if (bLocked)
        ::SetWindowSubclass(Window, WindowResizeLock, ResizeLockId, 0);
    else
        ::RemoveWindowSubclass(Window, WindowResizeLock, ResizeLockId);
}
#endif

int32 CurrentDisplayRefresh()
{
#if PLATFORM_WINDOWS
    const HWND WindowHandle = NativeDisplayWindow();
    if (!WindowHandle) return 0;
    MONITORINFOEXW MonitorInfo{};
    MonitorInfo.cbSize = sizeof(MonitorInfo);
    const HMONITOR Monitor = ::MonitorFromWindow(WindowHandle, MONITOR_DEFAULTTONEAREST);
    if (!::GetMonitorInfoW(Monitor, reinterpret_cast<MONITORINFO*>(&MonitorInfo))) return 0;
    DEVMODEW Mode{};
    Mode.dmSize = sizeof(Mode);
    if (::EnumDisplaySettingsW(MonitorInfo.szDevice, ENUM_CURRENT_SETTINGS, &Mode) && Mode.dmDisplayFrequency > 1)
        return static_cast<int32>(Mode.dmDisplayFrequency);
#endif
    return 0;
}

const FNumericOption EffectOptions[]={
    {TEXT("farclip"),TEXT("350"),WowRenderPolicy::ViewDistanceSliderMin,WowRenderPolicy::ViewDistanceSliderMax}, {TEXT("terrainmip"),TEXT("0"),0,1},
    {TEXT("particledensity"),TEXT("1"),.1f,1}, {TEXT("environmentdetail"),TEXT("1"),.5f,1.5f},
    {TEXT("groundeffectdensity"),TEXT("16"),16,64}, {TEXT("groundeffectdist"),TEXT("70"),70,140},
    {TEXT("basemip"),TEXT("0"),0,1}, {TEXT("extshadowquality"),TEXT("3"),0,4},
    {TEXT("texturefilteringmode"),TEXT("1"),0,5}, {TEXT("weatherdensity"),TEXT("2"),0,3},
    // The character renderer currently builds the 512x512 (2^9) Wrath atlas.
    {TEXT("componenttexturelevel"),TEXT("9"),8,9}, {TEXT("specular"),TEXT("0"),0,1},
    {TEXT("ffx"),TEXT("1"),0,1}, {TEXT("ffxglow"),TEXT("1"),0,1}, {TEXT("ffxdeath"),TEXT("1"),0,1},
    {TEXT("ffxnetherworld"),TEXT("1"),0,1}, {TEXT("ffxspecial"),TEXT("1"),0,1},
    {TEXT("projectedtextures"),TEXT("0"),0,1}
};
bool IsInterfaceScaleOption(const FString& Name)
{
    return Name == UiScale.Name || Name == UseUiScale.Name;
}
const FNumericOption* NumericOption(const FString& Name)
{
    if (Name == UiScale.Name) return &UiScale;
    if (Name == UseUiScale.Name) return &UseUiScale;
    if (Name == Gamma.Name) return &Gamma;
    if (Name == StopAutoAttackOnTargetChange.Name) return &StopAutoAttackOnTargetChange;
    if (Name == CameraWater.Name) return &CameraWater;
    if (Name == AutoSelfCast.Name) return &AutoSelfCast;
    if (Name == InstantQuestText.Name) return &InstantQuestText;
    if (Name == CameraInvert.Name) return &CameraInvert;
    if (Name == CameraZoom.Name) return &CameraZoom;
    for(const auto& Option:EffectOptions) if(Name==Option.Name) return &Option;
    return nullptr;
}
FString SettingValue(const FString& Name,const FString& Value)
{
    if (Name == UseUiScale.Name || Name == DesktopGamma || IsPresentationOption(Name)
        || Name == CameraWater.Name || Name == CameraInvert.Name
        || Name == StopAutoAttackOnTargetChange.Name || Name == AutoSelfCast.Name
        || Name == InstantQuestText.Name || Name == TEXT("ffx"))
        return Value.ToBool() || FCString::Atoi(*Value) != 0 ? TEXT("1") : TEXT("0");
    if(const auto* Option=NumericOption(Name))
    {
        if(!Value.IsNumeric()) return Option->Default;
        const float Number=FCString::Atof(*Value);
        return FMath::IsFinite(Number)?FString::Printf(TEXT("%.6g"),double(FMath::Clamp(Number,Option->Minimum,Option->Maximum))):Option->Default;
    }
    return Value;
}

float FullscreenDisplayGamma = NeutralDisplayGamma;
FDelegateHandle GammaViewportResizeHandle;

void RefreshDisplayGamma(FViewport* Viewport)
{
    if (!GIsEditor && IsInGameThread() && Viewport && Viewport == DisplayViewport())
        GEngine->DisplayGamma = Viewport->GetWindowMode() == EWindowMode::Fullscreen
            ? FullscreenDisplayGamma : NeutralDisplayGamma;
}

void ApplyGammaSettings(lua_State* L, const UWorld* SettingsWorld = nullptr)
{
    if (GIsEditor || !DisplaySettings(SettingsWorld)) return;

    FString Exponent = Gamma.Default;
    Preference(L, Gamma.Name, Exponent);
    FString Desktop;
    const bool bDesktop = Preference(L, DesktopGamma, Desktop) && SettingValue(DesktopGamma, Desktop) == TEXT("1");
    // Wrath raises the output to the saved exponent. Unreal's SDR gamma adjustment uses 2.2 / DisplayGamma.
    FullscreenDisplayGamma = bDesktop ? NeutralDisplayGamma
        : NeutralDisplayGamma / FCString::Atof(*SettingValue(Gamma.Name, Exponent));
    if (!GammaViewportResizeHandle.IsValid())
    {
        // A mode change can reach the viewport after ApplyResolutionSettings, including via Alt+Enter.
        GammaViewportResizeHandle = FViewport::ViewportResizedEvent.AddLambda(
            [](FViewport* Viewport, uint32) { RefreshDisplayGamma(Viewport); });
    }
    RefreshDisplayGamma(DisplayViewport());
}

void MigrateSavedGamma(lua_State* L)
{
    lua_getglobal(L, "IdleWowUIState");
    if (lua_istable(L, -1))
    {
        lua_getfield(L, -1, GammaFormatKey);
        const bool bIsExponent = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
        FString LegacyGamma;
        if (!bIsExponent && Preference(L, Gamma.Name, LegacyGamma))
        {
            // Older profiles stored 1 + slider; 12340 stores 1 - slider.
            const float Exponent = 2.f - FCString::Atof(*SettingValue(Gamma.Name, LegacyGamma));
            const FString Value = FString::Printf(TEXT("%.6g"), double(Exponent));
            lua_pushstring(L, TCHAR_TO_UTF8(*Value));
            lua_setfield(L, -2, "cvar_gamma");
            lua_pushboolean(L, 1);
            lua_setfield(L, -2, GammaFormatKey);
        }
    }
    lua_pop(L, 1);
}
void ApplyInterfaceScaleSettings(lua_State* L)
{
    const auto* Context = WowLuaApi::GetContext(L);
    if (!Context || !Context->FrameManager) return;

    FString Enabled = UseUiScale.Default;
    Preference(L, UseUiScale.Name, Enabled);
    TOptional<float> Override;
    if (SettingValue(UseUiScale.Name, Enabled) == TEXT("1"))
    {
        FString Value = UiScale.Default;
        Preference(L, UiScale.Name, Value);
        Override = FCString::Atof(*SettingValue(UiScale.Name, Value));
    }
    Context->FrameManager->SetInterfaceScaleOverride(Override);
}
void SetGlow(const FString& Value)
{
    if(auto* Bloom=IConsoleManager::Get().FindConsoleVariable(TEXT("r.BloomQuality")))
        Bloom->Set(Value.ToBool() || FCString::Atof(*Value)!=0?5:0,ECVF_SetByScalability);
}
int CvarLimit(lua_State* L,bool Maximum)
{
    const FString Name=FString(UTF8_TO_TCHAR(luaL_checkstring(L,1))).ToLower();
    float Low=0,High=1;
    if(Name==TEXT("farclip")) { Low=WowRenderPolicy::ViewDistanceSliderMin; High=WowRenderPolicy::ViewDistanceSliderMax; }
    else if(Name==TEXT("extshadowquality")) High=4;
    else if(Name==TEXT("maxfps")) High=360;
    else if(Name==Gamma.Name) { Low=Gamma.Minimum; High=Gamma.Maximum; }
    else if(Name==UiScale.Name) { Low=UiScale.Minimum; High=UiScale.Maximum; }
    else if (Name == CameraZoom.Name) { Low = CameraZoom.Minimum; High = CameraZoom.Maximum; }
    else if(Name!=TEXT("terrainmip") && Name!=TEXT("ffxglow"))
    {
        // Unbounded/unknown CVars must leave the original FrameXML range intact.
        // A generic 0..1 range truncates every effects and interface slider.
        lua_pushnil(L); return 1;
    }
    lua_pushnumber(L,Maximum?High:Low); return 1;
}
bool NativeValue(lua_State* L,const FString& Name,FString& Value)
{
#if PLATFORM_WINDOWS
    if (Name == TEXT("windowresizelock") && DisplaySettings())
    {
        if (const HWND Window = NativeDisplayWindow())
        {
            DWORD_PTR Data = 0;
            Value = ::GetWindowSubclass(Window, WindowResizeLock, ResizeLockId, &Data) ? TEXT("1") : TEXT("0");
            return true;
        }
    }
#endif
    if (Name == TEXT("gxresolution"))
    {
        const FIntPoint Size = DisplaySize(L);
        Value = FString::Printf(TEXT("%dx%d"), Size.X, Size.Y);
        return true;
    }
    if (Name == TEXT("gxwindow") || Name == TEXT("gxmaximize"))
    {
        const bool bWindowedFlag = Name == TEXT("gxwindow");
        if (const auto* Startup = StartupDisplay(L))
        {
            const EWindowMode::Type Mode = DisplayViewport()->GetWindowMode();
            const bool bActive = bWindowedFlag ? Startup->IsWindowed(Mode) : Startup->IsMaximized(Mode);
            Value = bActive ? TEXT("1") : TEXT("0");
        }
        else if (Preference(L, Name, Value))
            Value = Value.ToBool() ? TEXT("1") : TEXT("0");
        else
        {
            const auto* Viewport = DisplaySettings() ? DisplayViewport() : nullptr;
            const auto Mode = Viewport ? Viewport->GetWindowMode() : EWindowMode::Windowed;
            Value = (bWindowedFlag ? Mode != EWindowMode::Fullscreen : Mode == EWindowMode::WindowedFullscreen)
                ? TEXT("1") : TEXT("0");
        }
        return true;
    }
    if (Name == TEXT("gxrefresh"))
    {
        Value = FString::FromInt(CurrentDisplayRefresh());
        return true;
    }
    if (Name == VSyncName)
    {
        const auto* Settings = DisplaySettings();
        if (!Settings) return false;
        Value = Settings->IsVSyncEnabled() ? TEXT("1") : TEXT("0");
        return true;
    }
    if (Name == CameraWater.Name || Name == CameraInvert.Name || Name == CameraZoom.Name)
    {
        const auto* Camera = CameraOptions(L);
        if (!Camera) return false;
        if (Name == CameraWater.Name) Value = Camera->bWaterCollision ? TEXT("1") : TEXT("0");
        else if (Name == CameraInvert.Name) Value = Camera->bInvertPitch ? TEXT("1") : TEXT("0");
        else Value = FString::SanitizeFloat(Camera->GetZoomFactor());
        return true;
    }
    auto* W=World(L); if(!W) return false;
    if(auto* Render=W->GetSubsystem<UWowRenderSettings>())
    {
        if(Name==TEXT("farclip")) {Value=FString::SanitizeFloat(Render->GetRequestedViewDistance()); return true;}
        if(Name==TEXT("particledensity")) {Value=FString::SanitizeFloat(Render->GetParticleDensity()); return true;}
        if(Name==TEXT("environmentdetail")) {Value=FString::SanitizeFloat(Render->GetEnvironmentDetail()); return true;}
    }
    const auto* Settings=UGameUserSettings::GetGameUserSettings();
    if(Name.StartsWith(TEXT("sound_"))) if(auto* Manager=ResolveAudioOutput(L); Manager && Manager->GetUiOption(Name,Value)) return true;
    if(Name==TEXT("extshadowquality") && Settings) Value=FString::FromInt(FMath::Clamp(Settings->GetShadowQuality(),0,4));
    else if(Name==TEXT("ffxglow"))
    {
        const auto* Bloom=IConsoleManager::Get().FindConsoleVariable(TEXT("r.BloomQuality"));
        if(!Bloom) return false;
        Value=Bloom->GetInt()>0?TEXT("1"):TEXT("0");
    }
    else if(Name==TEXT("terrainmip") && Settings) Value=FString::FromInt(FMath::Clamp(3-Settings->GetTextureQuality(),0,2));
    else if(Name==TEXT("maxfps") && Settings) Value=FString::SanitizeFloat(Settings->GetFrameRateLimit());
    else return false;
    return true;
}
void ApplyNative(lua_State* L,const FString& Name,const FString& Value,UWorld* SettingsWorld=nullptr)
{
    if (Name == AutoSelfCast.Name)
    {
        if (auto* C = WowLuaApi::GetContext(L); C && C->ConnectionManager)
            C->ConnectionManager->bAutoSelfCast = Value == TEXT("1");
        return;
    }
    if (Name == StopAutoAttackOnTargetChange.Name)
    {
        if (auto* C = WowLuaApi::GetContext(L); C && C->ConnectionManager)
            C->ConnectionManager->bStopAutoAttackOnTargetChange = Value == TEXT("1");
        return;
    }
    if (Name == CameraWater.Name || Name == CameraInvert.Name || Name == CameraZoom.Name)
    {
        if (auto* Camera = CameraOptions(L, SettingsWorld))
        {
            if (Name == CameraWater.Name) Camera->bWaterCollision = Value == TEXT("1");
            else if (Name == CameraInvert.Name) Camera->bInvertPitch = Value == TEXT("1");
            else Camera->SetZoomFactor(FCString::Atof(*Value));
        }
        return;
    }
#if PLATFORM_WINDOWS
    if (Name == TEXT("windowresizelock"))
    {
        ApplyWindowResizeLock(Value.ToBool(), SettingsWorld);
        return;
    }
#endif
    if (IsDisplayModeOption(Name))
    {
        ApplyDisplayOption(L, Name, Value, SettingsWorld);
        ApplyGammaSettings(L, SettingsWorld);
        return;
    }
    if (Name == Gamma.Name || Name == DesktopGamma)
    {
        ApplyGammaSettings(L, SettingsWorld);
        return;
    }
    if (Name == VSyncName)
    {
        if (auto* Settings = DisplaySettings(SettingsWorld))
        {
            const bool bEnabled = Value.ToBool();
            const bool bChanged = Settings->IsVSyncEnabled() != bEnabled;
            Settings->SetVSyncEnabled(bEnabled);
            WowPresentation::ApplyVSync(bEnabled);
            if (bChanged) Settings->SaveSettings();
        }
        return;
    }
    if (Name == FixLagName)
    {
        if (!GIsEditor && DisplaySettings(SettingsWorld)) WowPresentation::ApplyFixLag(Value.ToBool());
        return;
    }
    // Keep the 12340 preference for addons and profiles. UE's D3D viewports own their buffer count.
    if (Name == TripleBufferName) return;
    if (Name == TEXT("farclip"))
    {
        auto* W = SettingsWorld ? SettingsWorld : World(L);
        if (auto* Render = W ? W->GetSubsystem<UWowRenderSettings>() : nullptr)
            Render->SetViewDistance(FCString::Atof(*Value));
        return;
    }
    if (Name == TEXT("equipmentmanager"))
    {
        WowLuaApi::ApplyEquipmentSetOption(L, Value.ToBool() || FCString::Atof(*Value) != 0);
        return;
    }
    if(Name==TEXT("buffdurations"))
    {
        lua_pushstring(L,TCHAR_TO_UTF8(*Value));
        lua_setglobal(L,"SHOW_BUFF_DURATIONS");
        return;
    }
    auto* W=SettingsWorld ? SettingsWorld : World(L); if(!W) return;
    if(auto* Render=W->GetSubsystem<UWowRenderSettings>())
    {
        if(Name==TEXT("ffx")) { Render->bFullScreenEffects = Value.ToBool(); return; }
        if(Name==TEXT("ffxdeath")) { Render->bDeathEffect = Value.ToBool(); return; }
        if(Name==TEXT("ffxnetherworld")) { Render->bNetherEffect = Value.ToBool(); return; }
        if(Name==TEXT("ffxspecial")) { Render->bSpecialEffect = Value.ToBool(); return; }
        if(Name==TEXT("particledensity")) {Render->SetParticleDensity(FCString::Atof(*Value)); return;}
        if(Name==TEXT("environmentdetail")) {Render->SetEnvironmentDetail(FCString::Atof(*Value)); return;}
    }
    if(Name.StartsWith(TEXT("sound_"))) if(auto* Manager=ResolveAudioOutput(L); Manager && Manager->SetUiOption(Name,Value)) return;
    auto* Settings=UGameUserSettings::GetGameUserSettings(); if(!Settings) return;
    if(Name==TEXT("ffxglow"))
    {
        SetGlow(Value);
        return;
    }
    if(Name==TEXT("terrainmip")) Settings->SetTextureQuality(FMath::Clamp(3-FCString::Atoi(*Value),0,3));
    else if(Name==TEXT("extshadowquality")) Settings->SetShadowQuality(FMath::Clamp(FCString::Atoi(*Value),0,4));
    else if(Name==TEXT("maxfps")) Settings->SetFrameRateLimit(FMath::Clamp(FCString::Atof(*Value),0.f,360.f));
    else return;
    Settings->ApplyNonResolutionSettings();
    // Scalability also writes bloom. Reapply the independent stock checkbox
    // at the same priority, avoiding ignored-CVar warnings on quality changes.
    FString Glow; if(Preference(L,TEXT("ffxglow"),Glow)) SetGlow(Glow);
    Settings->SaveSettings();
}
bool Preference(lua_State* L,const FString& Name,FString& Value)
{
    lua_getglobal(L,"IdleWowUIState"); bool Found=false;
    if(lua_istable(L,-1)) { lua_getfield(L,-1,TCHAR_TO_UTF8(*(TEXT("cvar_")+Name))); if(lua_isstring(L,-1)) { Value=UTF8_TO_TCHAR(lua_tostring(L,-1)); Found=true; } lua_pop(L,1); } lua_pop(L,1); return Found;
}
int GetCvar(lua_State* L)
{
    const FString Name=FString(UTF8_TO_TCHAR(luaL_checkstring(L,1))).ToLower(); FString Value;
    if (IsSoundOutputOption(Name))
    {
        const auto* Audio = ResolveAudioOutput(L);
        if (!Audio || !Audio->GetUiOption(Name, Value))
            Value = Name == SoundOutputDriverIndex ? TEXT("0") : TEXT("System Default");
        lua_pushstring(L, TCHAR_TO_UTF8(*Value));
        return 1;
    }
    if(NativeValue(L,Name,Value) || Preference(L,Name,Value)) { Value=SettingValue(Name,Value); if(Name==TEXT("lasttalkedtogm") && Value==TEXT("0")) Value.Reset(); lua_pushstring(L,TCHAR_TO_UTF8(*Value)); return 1; }
    // A character without a saved zoom starts at the default even when the process has played another character.
    if (IsCharacterMinimapZoom(Name))
    {
        lua_pushfstring(L, "%d", FWowFrameManager::DefaultMinimapZoom);
        return 1;
    }
    if(Name==TEXT("showtutorials")) { lua_pushstring(L,"1"); return 1; }
    if(Name==DesktopGamma) { lua_pushstring(L,"0"); return 1; }
    if (IsPresentationOption(Name)) { lua_pushstring(L, TCHAR_TO_UTF8(DisplayDefault(Name))); return 1; }
    if(const auto* Option=NumericOption(Name)) { lua_pushstring(L,TCHAR_TO_UTF8(Option->Default)); return 1; }
    lua_pushvalue(L,lua_upvalueindex(1)); lua_pushvalue(L,1); lua_call(L,1,1); return 1;
}
int SetCvar(lua_State* L)
{
    const FString Name=FString(UTF8_TO_TCHAR(luaL_checkstring(L,1))).ToLower();
    FString Value=SettingValue(Name,lua_isboolean(L,2)?lua_toboolean(L,2)?TEXT("1"):TEXT("0"):UTF8_TO_TCHAR(luaL_checkstring(L,2)));
    if (Name == TEXT("gxresolution"))
    {
        const FIntPoint Size = ParseDisplaySize(Value);
        if (!IsDisplaySize(Size)) return 0;
        Value.ToLowerInline();
    }
    // The engine controls the monitor's active refresh rate. Do not retain an
    // unrelated value written by an old profile or a saved dropdown item.
    if (Name == TEXT("gxrefresh")) return 0;
    lua_getglobal(L,"GetCVar"); lua_pushvalue(L,1); lua_call(L,1,1); const FString Old=UTF8_TO_TCHAR(lua_tostring(L,-1)); lua_pop(L,1);
    if (IsSoundOutputOption(Name))
    {
        auto* Audio = ResolveAudioOutput(L);
        if (!Audio || !Audio->SetUiOption(Name, Value)) return 0;
        Audio->GetUiOption(Name, Value);
        if (Old != Value)
        {
            const FString Event = lua_isstring(L, 3) ? UTF8_TO_TCHAR(lua_tostring(L, 3)) : Name.ToUpper();
            if (auto* Context = WowLuaApi::GetContext(L); Context && Context->EventSystem)
                Context->EventSystem->FireEvent(TEXT("CVAR_UPDATE"), {Event, Value});
        }
        return 0;
    }
    const bool Changed=Old!=Value && !(Old.IsNumeric() && Value.IsNumeric() && FMath::IsNearlyEqual(FCString::Atod(*Old),FCString::Atod(*Value),1.e-6));
    lua_getglobal(L,"IdleWowUIState"); if(!lua_istable(L,-1)) { lua_pop(L,1); lua_newtable(L); lua_pushvalue(L,-1); lua_setglobal(L,"IdleWowUIState"); }
    lua_pushstring(L,TCHAR_TO_UTF8(*Value)); lua_setfield(L,-2,TCHAR_TO_UTF8(*(TEXT("cvar_")+Name)));
    if (Name == Gamma.Name)
    {
        lua_pushboolean(L, 1);
        lua_setfield(L, -2, GammaFormatKey);
    }
    lua_pop(L,1);
    if (!IsCharacterMinimapZoom(Name))
    {
        lua_pushvalue(L,lua_upvalueindex(1)); lua_pushvalue(L,1); lua_pushvalue(L,2); lua_call(L,2,0);
    }
    const bool bInterfaceScale = IsInterfaceScaleOption(Name);
    if (bInterfaceScale) ApplyInterfaceScaleSettings(L);
    else if (Changed || IsDisplayModeOption(Name) || IsPresentationOption(Name) || Name == TEXT("windowresizelock"))
        ApplyNative(L, Name, Value);
    if(Changed)
    {
        const FString Event=lua_isstring(L,3)?UTF8_TO_TCHAR(lua_tostring(L,3)):Name.ToUpper();
        if(auto* C=WowLuaApi::GetContext(L); C && C->EventSystem) C->EventSystem->FireEvent(TEXT("CVAR_UPDATE"),{Event,Value});
    }
    return 0;
}
int SetNamedValue(lua_State* L,const char* Name)
{
    lua_getglobal(L,"SetCVar"); lua_pushstring(L,Name); lua_pushvalue(L,1); lua_call(L,2,0); return 0;
}
FScreenResolutionArray MonitorModes()
{
    FScreenResolutionArray Modes;
    if (GDynamicRHI && !GUsingNullRHI) RHIGetAvailableResolutions(Modes, false);
    return Modes;
}

TArray<FIntPoint> Resolutions(lua_State* L)
{
    TArray<FIntPoint> Values;
    for (const auto& Mode : MonitorModes()) Values.AddUnique(FIntPoint(Mode.Width, Mode.Height));
    for(const FIntPoint Size:{FIntPoint(1280,720),FIntPoint(1600,900),FIntPoint(1920,1080)}) Values.AddUnique(Size);
    Values.RemoveAll([](const auto& Size) { return !IsDisplaySize(Size); });
    Values.Sort([](const auto& A,const auto& B){return A.X==B.X?A.Y<B.Y:A.X<B.X;});
    Values.AddUnique(DisplaySize(L));
    Values.AddUnique(PanelDisplaySize(L));
    return Values;
}

int InstallPresentationPanel(lua_State* L)
{
#if PLATFORM_WINDOWS
    if (GIsEditor || !GDynamicRHI || GUsingNullRHI) return 0;
    const auto Rhi = RHIGetInterfaceType();
    if (Rhi != ERHIInterfaceType::D3D11 && Rhi != ERHIInterfaceType::D3D12) return 0;

    constexpr char Script[] = R"LUA(
        local fixedBufferCount = ...
        local control = VideoOptionsResolutionPanelTripleBuffer
        if not control or not BlizzardOptionsPanel_SetupControl or control.__wowPresentationInstalled then return end
        control.__wowPresentationInstalled = true

        local setChecked = control.SetChecked
        local stockMotion = control:GetMotionScriptsWhileDisabled()
        local function showFixedState(self)
            local count = fixedBufferCount()
            self:SetMotionScriptsWhileDisabled(count > 0 or stockMotion)
            if count == 0 then return false end
            setChecked(self, count == 3)
            self:Disable()
            self.newValue = nil
            return true
        end

        control.SetChecked = function(self, ...)
            if not showFixedState(self) then return setChecked(self, ...) end
        end

        -- FrameXML installs new methods for check buttons on PLAYER_ENTERING_WORLD.
        hooksecurefunc("BlizzardOptionsPanel_SetupControl", function(frame)
            if frame ~= control then return end
            local enable, setValue = frame.Enable, frame.SetValue
            frame.Enable = function(self, ...)
                if not showFixedState(self) then return enable(self, ...) end
            end
            frame.SetValue = function(self, ...)
                if not showFixedState(self) then return setValue(self, ...) end
            end
        end)

        control:HookScript("OnShow", function(self) showFixedState(self) end)
        control:HookScript("OnEnter", function(self)
            local count = fixedBufferCount()
            if count > 0 then
                local backend = count == 3 and "DirectX 12 uses three buffers" or "DirectX 11 uses two buffers"
                GameTooltip:SetOwner(self, "ANCHOR_RIGHT")
                GameTooltip:SetText(backend.." for this window with or without vertical sync. The buffer count is fixed.", nil, nil, nil, nil, 1)
                GameTooltip:Show()
            end
        end)
    )LUA";
    if (luaL_loadbuffer(L, Script, sizeof(Script) - 1, "=InstallPresentationPanel") != 0) return lua_error(L);
    lua_pushcfunction(L, [](lua_State* S) -> int
    {
        lua_pushinteger(S, FixedBufferCount());
        return 1;
    });
    lua_call(L, 1, 0);
#endif
    return 0;
}

#if !UE_BUILD_SHIPPING
int PresentationProbe(lua_State* L)
{
    const auto Snapshot = WowPresentation::ReadSnapshot();
    if (lua_isstring(L, 1)) WowPresentation::LogSnapshot(Snapshot, UTF8_TO_TCHAR(lua_tostring(L, 1)));

    lua_newtable(L);
    lua_pushstring(L, TCHAR_TO_UTF8(*Snapshot.RhiName));
    lua_setfield(L, -2, "rhi");
    lua_pushstring(L, TCHAR_TO_UTF8(*Snapshot.SwapChainStatus));
    lua_setfield(L, -2, "swapChainStatus");
    lua_pushboolean(L, Snapshot.bSupportsFixLag);
    lua_setfield(L, -2, "fixLagSupported");
    const auto AddNumber = [L](const char* Field, const auto& Value)
    {
        if (!Value.IsSet()) return;
        lua_pushnumber(L, Value.GetValue());
        lua_setfield(L, -2, Field);
    };
    AddNumber("vSync", Snapshot.VSync);
    AddNumber("configuredSyncInterval", Snapshot.ConfiguredSyncInterval);
    AddNumber("finishCurrentFrame", Snapshot.FinishCurrentFrame);
    AddNumber("bufferCount", Snapshot.BufferCount);
    AddNumber("bufferFormat", Snapshot.BufferFormat);
    AddNumber("sceneFormat", Snapshot.SceneFormat);
    AddNumber("requestedHDR", Snapshot.RequestedHDR);
    AddNumber("sceneHDR", Snapshot.SceneHDR);
    AddNumber("swapEffect", Snapshot.SwapEffect);
    AddNumber("swapChainFlags", Snapshot.SwapChainFlags);
    AddNumber("lastPresentCount", Snapshot.LastPresentCount);
    AddNumber("maximumFrameLatency", Snapshot.MaximumFrameLatency);
    return 1;
}
#endif
}
bool WowLuaApi::IsInstantQuestTextEnabled(lua_State* L)
{
    FString Value = InstantQuestText.Default;
    if (L) Preference(L, InstantQuestText.Name, Value);
    return SettingValue(InstantQuestText.Name, Value) == TEXT("1");
}

void WowLuaApi::ReleaseDisplaySettings()
{
    if (GammaViewportResizeHandle.IsValid())
    {
        FViewport::ViewportResizedEvent.Remove(GammaViewportResizeHandle);
        GammaViewportResizeHandle.Reset();
    }
}

void WowLuaApi::ApplySavedUiSettings(lua_State* L, UWorld* SettingsWorld)
{
    MigrateSavedGamma(L);
    for (const FNumericOption* Option : {&CameraWater, &CameraInvert, &CameraZoom, &StopAutoAttackOnTargetChange, &AutoSelfCast})
    {
        FString Value = Option->Default;
        Preference(L, Option->Name, Value);
        ApplyNative(L, Option->Name, SettingValue(Option->Name, Value), SettingsWorld);
    }
    // The world subsystem can outlive a character's FrameXML VM and preferences.
    FString FarClip = NumericOption(TEXT("farclip"))->Default;
    Preference(L, TEXT("farclip"), FarClip);
    ApplyNative(L, TEXT("farclip"), SettingValue(TEXT("farclip"), FarClip), SettingsWorld);
    FString FixLag = DisplayDefault(FixLagName);
    Preference(L, FixLagName, FixLag);
    ApplyNative(L, FixLagName, SettingValue(FixLagName, FixLag), SettingsWorld);
    for (const TCHAR* Key : {TEXT("ffx"), TEXT("ffxdeath"), TEXT("ffxnetherworld"), TEXT("ffxspecial")})
    {
        FString Effect = TEXT("1");
        Preference(L, Key, Effect);
        ApplyNative(L, Key, SettingValue(Key, Effect), SettingsWorld);
    }
    lua_getglobal(L,"IdleWowUIState");
    if (lua_istable(L, -1))
    {
        lua_pushnil(L);
        while (lua_next(L, -2))
        {
            if (lua_type(L, -2) == LUA_TSTRING && lua_isstring(L, -1))
            {
                const FString Key = UTF8_TO_TCHAR(lua_tostring(L, -2));
                if (Key.StartsWith(TEXT("cvar_")))
                {
                    const FString Name = Key.Mid(5);
                    if (Name != TEXT("farclip") && Name != FixLagName && Name != TEXT("windowresizelock")
                        && Name != CameraWater.Name && Name != CameraInvert.Name && Name != CameraZoom.Name
                        && Name != StopAutoAttackOnTargetChange.Name && Name != AutoSelfCast.Name
                        && Name != Gamma.Name && Name != DesktopGamma
                        && !IsInterfaceScaleOption(Name) && !IsDisplayModeOption(Name) && !IsSoundOutputOption(Name))
                        ApplyNative(L, Name, SettingValue(Name, UTF8_TO_TCHAR(lua_tostring(L, -1))), SettingsWorld);
                }
            }
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);
    auto* Context = GetContext(L);
    if (Context)
        Context->StartupDisplay.bUseEngineGeometry = DisplaySettings(SettingsWorld)
            && WowDisplay::FStartupDisplay::HasGeometryArguments(FCommandLine::Get());

    FString Mode;
    if ((!Context || Context->StartupDisplay.ShouldRestoreProfileGeometry())
        && (Preference(L, TEXT("gxwindow"), Mode) || Preference(L, TEXT("gxmaximize"), Mode)
            || Preference(L, TEXT("gxresolution"), Mode)))
    {
        ApplyDisplayMode(L, SettingsWorld);
    }
    ApplyGammaSettings(L, SettingsWorld);
#if PLATFORM_WINDOWS
    FString Lock;
    ApplyWindowResizeLock(Preference(L, TEXT("windowresizelock"), Lock) && Lock.ToBool(), SettingsWorld);
#endif
    ApplyInterfaceScaleSettings(L);
}
void WowLuaApi::RegisterSettingsApi(lua_State* L)
{
    Register(L, "IdleWowInstallPresentationPanel", InstallPresentationPanel);
#if !UE_BUILD_SHIPPING
    FString ProbePath;
    if (FParse::Param(FCommandLine::Get(), TEXT("WowPresentationProbe")) ||
        (FParse::Value(FCommandLine::Get(), TEXT("-gameplayprobe="), ProbePath) && !ProbePath.IsEmpty()))
        Register(L, "IdleWowPresentationProbe", PresentationProbe);
#endif
    Register(L,"SetupFullscreenScale",[](lua_State* S)->int {
        auto* C=GetContext(S); luaL_checktype(S,1,LUA_TTABLE); lua_getfield(S,1,"__handle"); const int64 H=lua_tointeger(S,-1); lua_pop(S,1);
        if(C && C->FrameManager) {const auto R=C->FrameManager->GetLayoutRect(C->FrameManager->FindFrame(TEXT("UIParent"))); C->FrameManager->SetFrameScale(H,R.W>0?FMath::Min(float(R.Z/R.W*.75),1.f):1.f);} return 0;
    });
    Register(L, "InCinematic", [](lua_State* S)->int {
        const auto* Context = GetContext(S);
        if (Context && Context->InWorldCinematic && Context->InWorldCinematic()) lua_pushinteger(S, 1);
        else lua_pushnil(S);
        return 1;
    });
    Register(L, "StopCinematic", [](lua_State* S)->int {
        const auto* Context = GetContext(S);
        if (Context && Context->StopWorldCinematic) Context->StopWorldCinematic();
        return 0;
    });
    Register(L,"ShowingHelm",[](lua_State* S)->int { return ShowingSlot(S,PlayerField::EQUIPMENT_SLOT_HEAD); });
    Register(L,"ShowingCloak",[](lua_State* S)->int { return ShowingSlot(S,PlayerField::EQUIPMENT_SLOT_BACK); });
    Register(L,"ShowHelm",[](lua_State* S)->int { auto* C=GetContext(S); if(C && C->ConnectionManager) C->ConnectionManager->SendRawPacket(0x2B9,{uint8(lua_toboolean(S,1)!=0)}); return 0; });
    Register(L,"ShowCloak",[](lua_State* S)->int { auto* C=GetContext(S); if(C && C->ConnectionManager) C->ConnectionManager->SendRawPacket(0x2BA,{uint8(lua_toboolean(S,1)!=0)}); return 0; });
    lua_getglobal(L,"GetCVar"); lua_pushcclosure(L,GetCvar,1); lua_setglobal(L,"GetCVar");
    lua_getglobal(L,"SetCVar"); lua_pushcclosure(L,SetCvar,1); lua_setglobal(L,"SetCVar");
    lua_getglobal(L,"GetCVarDefault"); lua_pushcclosure(L,[](lua_State* S)->int {
        const FString Name=FString(UTF8_TO_TCHAR(luaL_checkstring(S,1))).ToLower();
        if(Name==TEXT("showtutorials")) { lua_pushstring(S,"1"); return 1; }
        if (Name == TEXT("gxrefresh"))
        {
            const FString Rate = FString::FromInt(CurrentDisplayRefresh());
            lua_pushstring(S, TCHAR_TO_UTF8(*Rate));
            return 1;
        }
        if (const TCHAR* Value = DisplayDefault(Name)) { lua_pushstring(S,TCHAR_TO_UTF8(Value)); return 1; }
        if (Name == SoundOutputDriverName) { lua_pushliteral(S, "Primary Sound Driver"); return 1; }
        if(const auto* Option=NumericOption(Name)) { lua_pushstring(S,TCHAR_TO_UTF8(Option->Default)); return 1; }
        lua_pushvalue(S,lua_upvalueindex(1)); lua_pushvalue(S,1); lua_call(S,1,1); return 1;
    },1); lua_setglobal(L,"GetCVarDefault");
    Register(L,"GetCVarMin",[](lua_State* S)->int { return CvarLimit(S,false); });
    Register(L,"GetCVarMax",[](lua_State* S)->int { return CvarLimit(S,true); });
    Register(L,"RestoreVideoResolutionDefaults",[](lua_State* S)->int {
        const bool bFixedTripleBuffer = FixedBufferCount() != 0;
        for (const auto& Option : DisplayDefaults)
        {
            if (bFixedTripleBuffer && Option.Name == TripleBufferName) continue;
            lua_getglobal(S, "SetCVar");
            lua_pushstring(S, TCHAR_TO_UTF8(Option.Name));
            lua_pushstring(S, TCHAR_TO_UTF8(Option.Value));
            lua_call(S, 2, 0);
        }
        return 0;
    });
    Register(L,"RestoreVideoEffectsDefaults",[](lua_State* S)->int {
        for(const auto& Option:EffectOptions)
        {
            lua_getglobal(S,"SetCVar"); lua_pushstring(S,TCHAR_TO_UTF8(Option.Name)); lua_pushstring(S,TCHAR_TO_UTF8(Option.Default)); lua_call(S,2,0);
        }
        return 0;
    });
    Register(L,"GetCVarBool",[](lua_State* S)->int { lua_getglobal(S,"GetCVar"); lua_pushvalue(S,1); lua_call(S,1,1); const FString Value=UTF8_TO_TCHAR(lua_tostring(S,-1)); lua_pushboolean(S,Value.ToBool() || FCString::Atof(*Value)!=0); return 1; });
    // FrameXML uses a signed slider whose value is one minus the saved gamma exponent.
    Register(L,"GetGamma",[](lua_State* S)->int {
        lua_getglobal(S,"GetCVar"); lua_pushstring(S,"gamma"); lua_call(S,1,1);
        const lua_Number Exponent = lua_tonumber(S,-1);
        lua_pop(S,1); lua_pushnumber(S,1.0-Exponent); return 1;
    });
    Register(L,"SetGamma",[](lua_State* S)->int {
        lua_pushnumber(S,1.0-luaL_checknumber(S,1)); lua_replace(S,1);
        return SetNamedValue(S,"gamma");
    });
    Register(L,"GetTerrainMip",[](lua_State* S)->int { FString Value; lua_pushnumber(S,NativeValue(S,TEXT("terrainmip"),Value)?FCString::Atoi(*Value):0); return 1; });
    Register(L,"SetTerrainMip",[](lua_State* S)->int { return SetNamedValue(S,"terrainMip"); });
    Register(L, "GetScreenResolutions", [](lua_State* S) -> int
    {
        const auto Values = Resolutions(S);
        luaL_checkstack(S, Values.Num(), "screen resolutions");
        for (const auto& Size : Values)
            lua_pushstring(S, TCHAR_TO_UTF8(*FString::Printf(TEXT("%dx%d"), Size.X, Size.Y)));
        return Values.Num();
    });
    Register(L, "GetCurrentResolution", [](lua_State* S) -> int
    {
        const auto Values = Resolutions(S);
        lua_pushinteger(S, Values.Find(PanelDisplaySize(S)) + 1);
        return 1;
    });
    Register(L, "SetScreenResolution", [](lua_State* S) -> int
    {
        const auto Values = Resolutions(S);
        const lua_Integer Index = luaL_checkinteger(S, 1);
        if (Index < 1 || Index > Values.Num()) return 0;
        const FIntPoint Size = Values[int32(Index - 1)];
        lua_pushstring(S, TCHAR_TO_UTF8(*FString::Printf(TEXT("%dx%d"), Size.X, Size.Y)));
        lua_replace(S, 1);
        return SetNamedValue(S, "gxResolution");
    });
    Register(L, "GetRefreshRates", [](lua_State* S) -> int
    {
        // The stock panel calls with no index. Only the active rate can be
        // selected through the current Unreal backends. Indexed callers can
        // still inspect the resolutions and rates reported by the active RHI.
        if (lua_isnoneornil(S, 1))
        {
            lua_pushinteger(S, CurrentDisplayRefresh());
            return 1;
        }
        const auto Values = Resolutions(S);
        const lua_Integer Index = luaL_checkinteger(S, 1);
        if (Index < 1 || Index > Values.Num()) return 0;
        const FIntPoint Size = Values[int32(Index - 1)];
        TArray<int32> Rates;
        for (const auto& Mode : MonitorModes())
            if (Mode.Width == uint32(Size.X) && Mode.Height == uint32(Size.Y) && Mode.RefreshRate > 1)
                Rates.AddUnique(int32(Mode.RefreshRate));
        Rates.Sort();
        luaL_checkstack(S, Rates.Num(), "refresh rates");
        for (const int32 Rate : Rates) lua_pushinteger(S, Rate);
        return Rates.Num();
    });
    Register(L,"RegisterForSave",[](lua_State* S)->int { for(int32 I=1;I<=lua_gettop(S);++I) { const FString Name=UTF8_TO_TCHAR(luaL_checkstring(S,I)); if(Name.IsEmpty() || Name.Contains(TEXT("/")) || Name.Contains(TEXT("\\"))) continue; FWowTocData Toc; Toc.SavedVariables.Add(Name); FWowSavedVariables::RegisterAddon(S,TEXT("FrameXML_")+Name,Toc); FWowSavedVariables::LoadForAddon(S,TEXT("FrameXML_")+Name,Toc); } return 0; });
    Register(L,"PlaySound",[](lua_State* S)->int {
        uint32 Id=0; if(lua_isnumber(S,1)) Id=lua_tointeger(S,1);
        else { const FString Name=UTF8_TO_TCHAR(luaL_checkstring(S,1)); for(const auto& Sound:FDbcStore::Get().SoundEntries().GetAll()) if(Sound.Name.Equals(Name,ESearchCase::IgnoreCase)) { Id=Sound.ID; break; } }
        if(Id) if(auto* Manager=ResolveAudioManager(S)) Manager->PlaySoundEffect(Id); lua_pushboolean(S,Id!=0); return 1;
    });
    Register(L, "Sound_GameSystem_GetNumOutputDrivers", [](lua_State* S) -> int
    {
        const auto* Audio = ResolveAudioOutput(S);
        lua_pushinteger(S, Audio ? Audio->GetNumOutputDrivers() : 0);
        return 1;
    });
    Register(L, "Sound_GameSystem_GetOutputDriverNameByIndex", [](lua_State* S) -> int
    {
        const lua_Number Index = luaL_checknumber(S, 1);
        const auto* Audio = ResolveAudioOutput(S);
        const FString Name = Audio && Index >= 0 && Index <= double(MAX_int32)
            ? Audio->GetOutputDriverName(int32(Index)) : FString();
        if (Index == 0 && !Name.IsEmpty())
        {
            lua_getglobal(S, "SYSTEM_DEFAULT");
            if (lua_isstring(S, -1) && lua_objlen(S, -1)) return 1;
            lua_pop(S, 1);
        }
        lua_pushstring(S, TCHAR_TO_UTF8(*Name));
        return 1;
    });
    Register(L, "Sound_GameSystem_RestartSoundSystem", [](lua_State* S) -> int
    {
        if (auto* Audio = ResolveAudioOutput(S)) Audio->RestartOutputDevice();
        return 0;
    });
}
#else
void WowLuaApi::RegisterSettingsApi(lua_State*) {}
void WowLuaApi::ReleaseDisplaySettings() {}
bool WowLuaApi::IsInstantQuestTextEnabled(lua_State*) { return true; }
void WowLuaApi::ApplySavedUiSettings(lua_State*, UWorld*) {}
#endif
