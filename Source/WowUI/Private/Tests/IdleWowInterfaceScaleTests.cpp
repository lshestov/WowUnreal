#include "Misc/AutomationTest.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Engine/Engine.h"
#include "UObject/StrongObjectPtr.h"
#include "Widgets/SWidget.h"
#include "WowEventSystem.h"
#include "WowFrameManager.h"
#include "WowLuaVM.h"
#include "../LuaApi/LuaApiRegistry.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
namespace
{
struct FInterfaceScaleFixture
{
    TStrongObjectPtr<UCanvasPanel> Canvas{NewObject<UCanvasPanel>()};
    TStrongObjectPtr<UCanvasPanel> Overlay{NewObject<UCanvasPanel>()};
    FWowLuaVM Lua;
    FWowFrameManager Frames;
    FWowEventSystem Events;
    FWowLuaContext Context;

    FInterfaceScaleFixture()
    {
        Lua.Initialize(false);
        WowLuaApi::RegisterAll(Lua.GetState());
        Context.FrameManager = &Frames;
        Context.EventSystem = &Events;
        WowLuaApi::SetContext(Lua.GetState(), &Context);
        Events.SetLuaVM(&Lua);
        Events.SetFrameManager(&Frames);
        Frames.SetEventSystem(&Events);
        Frames.Initialize(Canvas.Get());
        Events.CreateFrameObject(Frames.FindFrame(TEXT("UIParent")), TEXT("UIParent"));
    }

    ~FInterfaceScaleFixture()
    {
        WowLuaApi::ClearContext(Lua.GetState());
        Lua.Shutdown();
    }
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowBootstrapScale, "WowUnreal.Hud.BootstrapScale",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowBootstrapScale::RunTest(const FString&)
{
    FInterfaceScaleFixture F;
    FWowFrameDef Root;
    Root.Name = TEXT("UIParent");
    const int64 Bootstrap = F.Frames.FindFrame(Root.Name);
    F.Frames.SetFrameScale(Bootstrap, .90f);
    const int64 Stock = F.Frames.CreateFrame(Root);
    TestNotEqual(TEXT("FrameXML installs a new root"), Stock, Bootstrap);
    TestEqual(TEXT("The root inherits the automatic scale without a manual preference"),
        F.Frames.GetFrameScale(Stock), .90f);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowInterfaceScale, "WowUnreal.Hud.InterfaceScale",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowInterfaceScale::RunTest(const FString&)
{
    FInterfaceScaleFixture F;
    const int64 BootstrapRoot = F.Frames.FindFrame(TEXT("UIParent"));
    const auto Screen = F.Frames.GetLayoutRect(BootstrapRoot);
    const float DpiAdjustedScale = F.Frames.GetUIScale();
    const float ScreenScale = F.Frames.GetScreenScale();
    if (!TestTrue(TEXT("A fresh VM starts with the stock resolution options"), F.Lua.ExecuteString(TEXT(R"LUA(
        assert(not GetCVarBool('useUiScale') and tonumber(GetCVar('uiScale')) == 1)
        assert(tonumber(GetCVarDefault('useUiScale')) == 0 and tonumber(GetCVarDefault('uiScale')) == 1)
        assert(math.abs(GetCVarMin('uiScale') - .64) < .001 and GetCVarMax('uiScale') == 1)
        SetCVar('UiScale', .8)
        assert(math.abs(tonumber(GetCVar('uiScale')) - .8) < .001 and UIParent:GetScale() == 1)
        SetCVar('useUiScale', 1)
    )LUA")))) return false;

    FWowFrameDef Root;
    Root.Name = TEXT("UIParent");
    const int64 RootHandle = F.Frames.CreateFrame(Root);
    const float ScaleCap = FMath::Max(.64f, FMath::Min(1.f, float(Screen.Z / Screen.W) * .75f));
    TestEqual(TEXT("FrameXML root creation preserves the preference already applied to the bootstrap root"),
        F.Frames.GetFrameScale(RootHandle), FMath::Min(.8f, ScaleCap));

    if (!TestTrue(TEXT("Install a clickable frame and authored descendant scales"), F.Lua.ExecuteString(TEXT(R"LUA(
        ScalePanel = CreateFrame('Frame', 'ScalePanel', UIParent)
        ScalePanel:SetSize(80, 40)
        ScalePanel:SetPoint('TOPLEFT', UIParent, 'TOPLEFT', 400, -300)
        ScaleButton = CreateFrame('Button', 'ScaleButton', ScalePanel)
        ScaleButton:SetSize(40, 20)
        ScaleButton:SetScale(1.25)
        ScaleButton:SetPoint('TOPLEFT', ScalePanel, 'TOPLEFT', 0, 0)
        SetCVar('uiScale', .25)
        local function near(actual, expected) return math.abs(actual - expected) < .001 end
        assert(near(tonumber(GetCVar('uiScale')), .64) and near(UIParent:GetScale(), .64) and ScalePanel:GetScale() == 1)
        assert(near(UIParent:GetEffectiveScale(), .64) and near(ScaleButton:GetEffectiveScale(), .8))
        assert(near(GetScreenWidth(), UIParent:GetWidth()) and near(GetScreenHeight(), 768 / .64))
    )LUA")))) return false;

    const int64 Panel = F.Frames.FindFrame(TEXT("ScalePanel"));
    const int64 Button = F.Frames.FindFrame(TEXT("ScaleButton"));
    const auto AtPoint = [&F, ScreenScale](float X, float Y)
    {
        return F.Frames.HitTestFrames(X * ScreenScale, Y * ScreenScale);
    };
    TestEqual(TEXT("Hit-testing follows the new visual position"), AtPoint(280, 200), Button);
    TestEqual(TEXT("Old button coordinates no longer hit"), AtPoint(425, 310), int64(-1));
    TestTrue(TEXT("Scaling retains the entire viewport for root anchors"), F.Frames.GetLayoutRect(RootHandle).Equals(Screen, .001));

    // The game viewport normally owns the Slate root used by overlay hit testing.
    F.Overlay->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
    const TSharedRef<SWidget> OverlayRoot = F.Overlay->TakeWidget();
    if (!TestTrue(TEXT("The raised canvas is visible to Slate"), OverlayRoot->GetVisibility().IsVisible())) return false;
    if (!TestTrue(TEXT("Promote the root child above native windows"), F.Frames.PlaceFrameAboveNativeWindows(Panel, *F.Overlay))) return false;
    auto* PanelWidget = F.Frames.GetWidgetForHandle(Panel);
    const auto* PanelSlot = Cast<UCanvasPanelSlot>(PanelWidget->Slot);
    TestTrue(TEXT("The detached canvas supplies the scale previously inherited from UIParent"),
        PanelSlot && PanelWidget->GetRenderTransform().Scale.Equals(FVector2D(.64, .64), .001) &&
        PanelSlot->GetPosition().Equals(FVector2D(256, 192) * DpiAdjustedScale, .001) &&
        PanelSlot->GetSize().Equals(FVector2D(80, 40) * DpiAdjustedScale, .001));
    TestEqual(TEXT("The raised button still hits at its visible position"), AtPoint(280, 200), Button);

    TestTrue(TEXT("Disable the override while retaining the selected slider value"), F.Lua.ExecuteString(TEXT(R"LUA(
        SetCVar('useUiScale', 0)
        assert(UIParent:GetScale() == 1 and math.abs(tonumber(GetCVar('uiScale')) - .64) < .001)
    )LUA")));
    TestEqual(TEXT("Disabling the override restores the original hit coordinates"), AtPoint(425, 310), Button);

    TestTrue(TEXT("Load a character profile with the override enabled"), F.Lua.ExecuteString(TEXT(
        "IdleWowUIState={cvar_useuiscale='1', cvar_uiscale='0.64'}")));
    WowLuaApi::ApplySavedUiSettings(F.Lua.GetState());
    TestEqual(TEXT("A saved preference goes through the same layout path as the slider"), AtPoint(280, 200), Button);
    TestTrue(TEXT("Resolution defaults leave the FrameXML scale controls and the effects page alone"),
        F.Lua.ExecuteString(TEXT(R"LUA(
            SetGamma(.2)
            SetCVar('windowResizeLock', 1)
            SetCVar('gxResolution', '1366x768')
            SetCVar('particleDensity', .5)
            RestoreVideoResolutionDefaults()
            assert(math.abs(GetGamma()) < .001 and not GetCVarBool('windowResizeLock'))
            assert(GetCVar('gxResolution') == '1280x720' and GetCVarDefault('gxResolution') == '1280x720')
            assert(GetCVarBool('gxWindow') and not GetCVarBool('gxMaximize') and GetCVarBool('gxVSync'))
            assert(GetCVarBool('useUiScale') and math.abs(UIParent:GetScale()-.64)<.001)
            assert(tonumber(GetCVar('particleDensity')) == .5)
        )LUA")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowDisplayOptions, "WowUnreal.Hud.DisplayOptions",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowDisplayOptions::RunTest(const FString&)
{
    FInterfaceScaleFixture F;
    TestTrue(TEXT("Requested window mode and numbered resolution remain independent"),
        F.Lua.ExecuteString(TEXT(R"LUA(
            assert(GetCVarBool('gxWindow') and not GetCVarBool('gxMaximize'))
            SetCVar('gxResolution', '1440X900')
            local function selected()
                return ({GetScreenResolutions()})[GetCurrentResolution()]
            end
            assert(selected() == '1440x900' and GetCVar('gxResolution') == selected())
            SetCVar('gxMaximize', true)
            SetCVar('gxWindow', false)
            assert(not GetCVarBool('gxWindow') and GetCVarBool('gxMaximize') and selected() == '1440x900')
            SetCVar('gxResolution', '1440x900bad')
            SetCVar('gxResolution', '10000x5000')
            SetScreenResolution(0)
            SetScreenResolution(10000)
            assert(selected() == '1440x900')
            SetCVar('gxWindow', true)
            assert(GetCVarBool('gxWindow') and GetCVarBool('gxMaximize') and selected() == '1440x900')
            local resolutions = {GetScreenResolutions()}
            for index, value in ipairs(resolutions) do
                if value == '1280x720' then SetScreenResolution(index) end
            end
            assert(selected() == '1280x720')
        )LUA")));

    TestTrue(TEXT("Saved profiles preserve both flags and discard stale or invalid display data"),
        F.Lua.ExecuteString(TEXT(R"LUA(
            IdleWowUIState = {cvar_gxwindow='0', cvar_gxmaximize='1', cvar_gxresolution='-1x-1', cvar_gxrefresh='987'}
        )LUA")));
    WowLuaApi::ApplySavedUiSettings(F.Lua.GetState());
    TestTrue(TEXT("The current refresh is live and indexed mode queries reject invalid indices"),
        F.Lua.ExecuteString(TEXT(R"LUA(
            assert(not GetCVarBool('gxWindow') and GetCVarBool('gxMaximize'))
            assert(GetCVar('gxResolution') == GetCVarDefault('gxResolution'))
            assert(select('#', GetRefreshRates(0)) == 0 and select('#', GetRefreshRates(10000)) == 0)
            local current = GetRefreshRates()
            local rates = {GetRefreshRates(GetCurrentResolution())}
            for index, rate in ipairs(rates) do
                assert(type(rate) == 'number' and rate > 1 and (index == 1 or rate > rates[index-1]))
            end
            assert(type(current) == 'number' and tonumber(GetCVar('gxRefresh')) == current and current ~= 987)
            SetCVar('gxRefresh', '991')
            assert(tonumber(GetCVar('gxRefresh')) == current)
        )LUA")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowDisplayGamma, "WowUnreal.Hud.DisplayGamma",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowDisplayGamma::RunTest(const FString&)
{
    FInterfaceScaleFixture F;
    const float EditorGamma = GEngine->DisplayGamma;
    TestTrue(TEXT("A fresh profile has neutral brightness and no desktop override"), F.Lua.ExecuteString(TEXT(R"LUA(
        assert(GetGamma() == 0 and tonumber(GetCVar('gamma')) == 1 and not GetCVarBool('desktopGamma'))
        assert(tonumber(GetCVarDefault('gamma')) == 1 and tonumber(GetCVarDefault('desktopGamma')) == 0)
        IdleWowUIState = {cvar_gamma='1.2', cvar_desktopgamma='1'}
    )LUA")));
    WowLuaApi::ApplySavedUiSettings(F.Lua.GetState());
    TestTrue(TEXT("Migrating the previous multiplier keeps the same slider position"), F.Lua.ExecuteString(TEXT(R"LUA(
        assert(math.abs(GetGamma() - .2) < .001 and tonumber(GetCVar('gamma')) == .8)
        assert(IdleWowUIState.gammaIsExponent and tonumber(IdleWowUIState.cvar_gamma) == .8)
        assert(GetCVarBool('desktopGamma'))
    )LUA")));
    WowLuaApi::ApplySavedUiSettings(F.Lua.GetState());
    TestTrue(TEXT("Reapplying the profile preserves the migrated exponent"), F.Lua.ExecuteString(TEXT(R"LUA(
        assert(tonumber(GetCVar('gamma')) == .8)
        SetGamma(-.25)
        assert(tonumber(GetCVar('gamma')) == 1.25 and GetGamma() == -.25 and GetCVarBool('desktopGamma'))
        SetCVar('desktopGamma', false)
        assert(tonumber(GetCVar('gamma')) == 1.25 and GetGamma() == -.25 and not GetCVarBool('desktopGamma'))
        SetGamma(1)
        assert(tonumber(GetCVar('gamma')) == .5 and GetGamma() == .5)
        SetCVar('gamma', 'bad')
        assert(tonumber(GetCVar('gamma')) == 1 and GetGamma() == 0)
        SetGamma(.25)
        SetCVar('desktopGamma', true)
    )LUA")));
    WowLuaApi::ApplySavedUiSettings(F.Lua.GetState());
    TestTrue(TEXT("New values reload without migration and a different empty profile uses neutral brightness"),
        F.Lua.ExecuteString(TEXT(R"LUA(
            assert(tonumber(GetCVar('gamma')) == .75 and GetGamma() == .25 and GetCVarBool('desktopGamma'))
            IdleWowUIState = {}
        )LUA")));
    WowLuaApi::ApplySavedUiSettings(F.Lua.GetState());
    TestTrue(TEXT("An empty profile does not reuse cached display preferences"), F.Lua.ExecuteString(TEXT(R"LUA(
        assert(GetGamma() == 0 and not GetCVarBool('desktopGamma'))
    )LUA")));
    TestEqual(TEXT("Lua preview and profile reload leave the editor's renderer alone"), GEngine->DisplayGamma, EditorGamma);
    return true;
}
#endif
