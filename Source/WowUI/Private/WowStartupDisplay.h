#pragma once

#include "CoreMinimal.h"
#include "GenericPlatform/GenericWindow.h"
#include "Misc/Parse.h"

namespace WowDisplay
{
struct FStartupDisplay
{
    static bool HasGeometryArguments(const TCHAR* CommandLine)
    {
        if (FParse::Param(CommandLine, TEXT("fullscreen")) || FParse::Param(CommandLine, TEXT("windowed")))
            return true;
        int32 Pixels = 0;
        return (FParse::Value(CommandLine, TEXT("ResX="), Pixels) && Pixels > 0)
            || (FParse::Value(CommandLine, TEXT("ResY="), Pixels) && Pixels > 0);
    }

    bool ShouldRestoreProfileGeometry() const { return !bUseEngineGeometry; }

    bool IsWindowed(EWindowMode::Type Current) const
    {
        return Windowed.Get(Current != EWindowMode::Fullscreen);
    }

    bool IsMaximized(EWindowMode::Type Current) const
    {
        return Maximized.Get(Current == EWindowMode::WindowedFullscreen);
    }

    EWindowMode::Type WindowMode(EWindowMode::Type Current) const
    {
        if (!IsWindowed(Current)) return EWindowMode::Fullscreen;
        return IsMaximized(Current) ? EWindowMode::WindowedFullscreen : EWindowMode::Windowed;
    }

    void SetWindowed(EWindowMode::Type Current, bool bValue)
    {
        if (!Maximized.IsSet()) Maximized = IsMaximized(Current);
        Windowed = bValue;
    }

    void SetMaximized(EWindowMode::Type Current, bool bValue)
    {
        if (!Windowed.IsSet()) Windowed = IsWindowed(Current);
        Maximized = bValue;
    }

    // Startup geometry and explicit window changes belong to this UI session.
    bool bUseEngineGeometry = false;
    TOptional<FIntPoint> RequestedSize;

private:
    TOptional<bool> Windowed;
    TOptional<bool> Maximized;
};
}
