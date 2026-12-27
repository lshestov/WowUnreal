#include "WowPresentationSettings.h"

#include "DynamicRHI.h"
#include "HAL/IConsoleManager.h"
#include "RHIGlobals.h"

#if PLATFORM_WINDOWS
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "UnrealClient.h"
#include "Framework/Application/SlateApplication.h"
#include "Rendering/SlateRenderer.h"
#include "RHIResources.h"

#include "Windows/WindowsHWrapper.h"
#include "Windows/AllowWindowsPlatformTypes.h"
#include <dxgi1_3.h>
#include "Windows/HideWindowsPlatformTypes.h"
#endif

#if !UE_BUILD_SHIPPING
#include "HAL/PlatformProcess.h"
DEFINE_LOG_CATEGORY_STATIC(LogWowPresentation, Log, All);
#endif

namespace WowPresentation
{
namespace
{
constexpr const TCHAR* VSync = TEXT("r.VSync");
constexpr const TCHAR* FinishCurrentFrame = TEXT("r.FinishCurrentFrame");

bool IsDirect3D()
{
    if (!GDynamicRHI || GUsingNullRHI) return false;
    const auto Rhi = RHIGetInterfaceType();
    return Rhi == ERHIInterfaceType::D3D11 || Rhi == ERHIInterfaceType::D3D12;
}

#if PLATFORM_WINDOWS
IDXGISwapChain* GameWindowSwapChain()
{
    // Slate owns the swap chain that presents the game window, even when the scene renders to a separate texture.
    const auto Window = GEngine && GEngine->GameViewport ? GEngine->GameViewport->GetWindow() : nullptr;
    if (!Window || !FSlateApplication::IsInitialized()) return nullptr;
    const auto Renderer = FSlateApplication::Get().GetRenderer();
    const auto* Viewport = Renderer ? static_cast<const FViewportRHIRef*>(Renderer->GetViewportResource(*Window)) : nullptr;
    return Viewport && Viewport->IsValid() ? static_cast<IDXGISwapChain*>((*Viewport)->GetNativeSwapChain()) : nullptr;
}
#endif

void SetUserSetting(const TCHAR* Name, bool bEnabled)
{
    auto* Variable = IConsoleManager::Get().FindConsoleVariable(Name);
    if (!Variable || Variable->TestFlags(ECVF_ReadOnly)) return;

    const auto Priority = Variable->GetFlags() & ECVF_SetByMask;
    if (Priority < ECVF_SetByGameSetting || (Priority == ECVF_SetByGameSetting && Variable->GetBool() != bEnabled))
        Variable->Set(bEnabled ? 1 : 0, ECVF_SetByGameSetting);
}

#if !UE_BUILD_SHIPPING
TOptional<int32> ConsoleSetting(const TCHAR* Name)
{
    if (const auto* Variable = IConsoleManager::Get().FindConsoleVariable(Name)) return Variable->GetInt();
    return {};
}

template <typename T>
FString FormatValue(const TOptional<T>& Value)
{
    return Value.IsSet() ? LexToString(Value.GetValue()) : FString(TEXT("unavailable"));
}
#endif
}

void ApplyVSync(bool bEnabled)
{
    SetUserSetting(VSync, bEnabled);
}

void ApplyFixLag(bool bEnabled)
{
    // D3D waits for the current GPU frame in place of waiting for the previous one.
    if (IsDirect3D()) SetUserSetting(FinishCurrentFrame, bEnabled);
}

int32 FixedWindowBufferCount()
{
#if PLATFORM_WINDOWS
    if (GIsEditor || !IsInGameThread() || !IsDirect3D()) return 0;
    DXGI_SWAP_CHAIN_DESC Desc{};
    auto* Chain = GameWindowSwapChain();
    if (!Chain || FAILED(Chain->GetDesc(&Desc)) ||
        (Desc.SwapEffect != DXGI_SWAP_EFFECT_FLIP_DISCARD && Desc.SwapEffect != DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL))
        return 0;
    // Both UE backends own the allocation independently of gxTripleBuffer.
    // Expose only configurations confirmed in a real standalone game window.
    const UINT Expected = RHIGetInterfaceType() == ERHIInterfaceType::D3D12 ? 3u : 2u;
    if (Desc.BufferCount == Expected) return static_cast<int32>(Desc.BufferCount);
#endif
    return 0;
}

#if !UE_BUILD_SHIPPING
FSnapshot ReadSnapshot()
{
    check(IsInGameThread());

    FSnapshot Result;
    Result.RhiName = GDynamicRHI ? GDynamicRHI->GetName() : TEXT("None");
    Result.VSync = ConsoleSetting(VSync);
    Result.ConfiguredSyncInterval = ConsoleSetting(TEXT("rhi.SyncInterval"));
    Result.FinishCurrentFrame = ConsoleSetting(FinishCurrentFrame);
    Result.bSupportsFixLag = IsDirect3D() && Result.FinishCurrentFrame.IsSet();
    Result.SwapChainStatus = TEXT("no DXGI backend");
    Result.RequestedHDR = ConsoleSetting(TEXT("r.HDR.EnableHDROutput"));

#if PLATFORM_WINDOWS
    if (GEngine && GEngine->GameViewport && GEngine->GameViewport->Viewport)
    {
        const auto* Viewport = GEngine->GameViewport->Viewport;
        Result.SceneHDR = Viewport->GetSceneHDREnabled() ? 1 : 0;
        Result.SceneFormat = static_cast<uint32>(Viewport->GetDisplayOutputFormat());
    }
    if (!IsDirect3D()) return Result;
    Result.SwapChainStatus = TEXT("no game window swap chain");

    auto* Chain = GameWindowSwapChain();
    if (!Chain) return Result;

    DXGI_SWAP_CHAIN_DESC Desc{};
    const HRESULT DescStatus = Chain->GetDesc(&Desc);
    if (FAILED(DescStatus))
    {
        Result.SwapChainStatus = FString::Printf(TEXT("GetDesc failed: 0x%08x"), static_cast<uint32>(DescStatus));
        return Result;
    }
    Result.SwapChainStatus = TEXT("DXGI");
    Result.SwapChainAddress = reinterpret_cast<UPTRINT>(Chain);
    LARGE_INTEGER Counter{};
    if (::QueryPerformanceCounter(&Counter)) Result.QueryPerformanceCounter = static_cast<uint64>(Counter.QuadPart);
    Result.BufferCount = Desc.BufferCount;
    Result.BufferFormat = static_cast<uint32>(Desc.BufferDesc.Format);
    Result.SwapEffect = static_cast<uint32>(Desc.SwapEffect);
    Result.SwapChainFlags = Desc.Flags;

    UINT PresentCount = 0;
    if (SUCCEEDED(Chain->GetLastPresentCount(&PresentCount))) Result.LastPresentCount = PresentCount;
    if ((Desc.Flags & DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT) != 0)
    {
        TRefCountPtr<IDXGISwapChain2> WaitableChain;
        if (SUCCEEDED(Chain->QueryInterface(IID_PPV_ARGS(WaitableChain.GetInitReference()))))
        {
            UINT MaximumLatency = 0;
            if (SUCCEEDED(WaitableChain->GetMaximumFrameLatency(&MaximumLatency))) Result.MaximumFrameLatency = MaximumLatency;
        }
    }
#endif
    return Result;
}

void LogSnapshot(const FSnapshot& Snapshot, const FString& Label)
{
    const FString Address = Snapshot.SwapChainAddress.IsSet()
        ? FString::Printf(TEXT("0x%llx"), static_cast<unsigned long long>(Snapshot.SwapChainAddress.GetValue()))
        : TEXT("unavailable");
    UE_LOG(LogWowPresentation, Display,
        TEXT("%s pid=%u rhi=%s r.VSync=%s rhi.SyncInterval.configured=%s r.FinishCurrentFrame=%s fixLagSupported=%d swapChain=%s address=%s qpc=%s bufferCount=%s swapEffect=%s flags=%s presentCount=%s maxFrameLatency=%s"),
        *Label, FPlatformProcess::GetCurrentProcessId(), *Snapshot.RhiName, *FormatValue(Snapshot.VSync),
        *FormatValue(Snapshot.ConfiguredSyncInterval), *FormatValue(Snapshot.FinishCurrentFrame), Snapshot.bSupportsFixLag,
        *Snapshot.SwapChainStatus, *Address, *FormatValue(Snapshot.QueryPerformanceCounter),
        *FormatValue(Snapshot.BufferCount), *FormatValue(Snapshot.SwapEffect),
        *FormatValue(Snapshot.SwapChainFlags), *FormatValue(Snapshot.LastPresentCount), *FormatValue(Snapshot.MaximumFrameLatency));
    UE_LOG(LogWowPresentation, Display, TEXT("%s hdrRequest=%s sceneHDR=%s sceneFormat=%s bufferFormat=%s"),
        *Label, *FormatValue(Snapshot.RequestedHDR), *FormatValue(Snapshot.SceneHDR),
        *FormatValue(Snapshot.SceneFormat), *FormatValue(Snapshot.BufferFormat));
}

static FAutoConsoleCommand PresentationCommand(
    TEXT("Wow.Presentation"), TEXT("Log the game window swap chain and presentation CVars."),
    FConsoleCommandWithArgsDelegate::CreateLambda([](const TArray<FString>& Args)
    {
        LogSnapshot(ReadSnapshot(), Args.IsEmpty() ? TEXT("manual") : Args[0]);
    }));
#endif
}
