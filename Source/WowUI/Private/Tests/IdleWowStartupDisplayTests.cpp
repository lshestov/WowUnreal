#include "Misc/AutomationTest.h"
#include "../WowStartupDisplay.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowStartupDisplay, "WowUnreal.Graphics.StartupDisplay",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowStartupDisplay::RunTest(const FString&)
{
    WowDisplay::FStartupDisplay Normal;
    Normal.bUseEngineGeometry = WowDisplay::FStartupDisplay::HasGeometryArguments(TEXT("-nosound -d3d12"));
    TestTrue(TEXT("A normal launch can restore the saved profile geometry"), Normal.ShouldRestoreProfileGeometry());

    for (const TCHAR* Arguments : {TEXT("-fullscreen"), TEXT("-windowed"), TEXT("-ResX=1280"),
        TEXT("-ResY=900"), TEXT("-fullscreen -ResX=1280 -ResY=900")})
    {
        WowDisplay::FStartupDisplay Explicit;
        Explicit.bUseEngineGeometry = WowDisplay::FStartupDisplay::HasGeometryArguments(Arguments);
        TestFalse(FString::Printf(TEXT("An explicit launch keeps engine geometry for %s"), Arguments),
            Explicit.ShouldRestoreProfileGeometry());
    }
    TestFalse(TEXT("Invalid dimensions and unrelated flags leave profile restoration enabled"),
        WowDisplay::FStartupDisplay::HasGeometryArguments(TEXT("-ResX=0 -ResY=-1 -fullscreenprobe")));

    WowDisplay::FStartupDisplay FullscreenLaunch;
    FullscreenLaunch.bUseEngineGeometry = true;
    const auto Borderless = EWindowMode::WindowedFullscreen;
    TestTrue(TEXT("UE borderless keeps gxWindow and gxMaximize enabled"),
        FullscreenLaunch.IsWindowed(Borderless) && FullscreenLaunch.IsMaximized(Borderless));
    TestEqual(TEXT("An existing UE fullscreen remains fullscreen"),
        int32(FullscreenLaunch.WindowMode(EWindowMode::Fullscreen)), int32(EWindowMode::Fullscreen));
    TestFalse(TEXT("The startup switch has no explicit in-session size"),
        FullscreenLaunch.RequestedSize.IsSet());

    FullscreenLaunch.SetWindowed(Borderless, false);
    TestEqual(TEXT("Explicit window mode may change after startup"),
        int32(FullscreenLaunch.WindowMode(Borderless)), int32(EWindowMode::Fullscreen));
    TestTrue(TEXT("The latent maximize flag is independent while fullscreen"),
        FullscreenLaunch.IsMaximized(EWindowMode::Fullscreen));
    FullscreenLaunch.SetMaximized(EWindowMode::Fullscreen, false);
    FullscreenLaunch.SetWindowed(EWindowMode::Fullscreen, true);
    TestEqual(TEXT("Later panel changes take precedence in the current window"),
        int32(FullscreenLaunch.WindowMode(EWindowMode::Fullscreen)), int32(EWindowMode::Windowed));

    FullscreenLaunch.RequestedSize = FIntPoint(1280, 900);
    const WowDisplay::FStartupDisplay Reloaded = FullscreenLaunch;
    TestFalse(TEXT("ReloadUI keeps engine geometry precedence"), Reloaded.ShouldRestoreProfileGeometry());
    TestTrue(TEXT("ReloadUI preserves the explicit in-session size"),
        Reloaded.RequestedSize.Get(FIntPoint::ZeroValue) == FIntPoint(1280, 900));
    TestEqual(TEXT("ReloadUI preserves the explicit in-session window mode"),
        int32(Reloaded.WindowMode(Borderless)), int32(EWindowMode::Windowed));
    return true;
}
#endif
