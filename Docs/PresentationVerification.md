# Windows presentation verification

## Startup display settings

On Windows build 103882643CA9, check a clean temporary profile and a conflicting
saved window size of 1024×768 with D3D12 and -RenderOffscreen. Compare the
viewport, gxResolution and the stock menu before and after ReloadUI. With
-windowed the engine kept 1280×720. With just -ResX=1152 -ResY=680 both
profiles used 1152×680. Without geometry arguments the saved size returned.
The offscreen virtual display limits an ordinary 1152×800 request. With
-ForceRes both profiles reported 1152×800. The physical refresh rate was
outside this test.

Use -WowPresentationProbe for the Development latency marker. In a hidden
offscreen session it must report no game window swap chain. A run without
opt-in must keep the probe unavailable. During paired timing use the active
window, a single DXGI chain over the full interval and the same presentation
mode throughout. The earlier series below cannot establish an on/off result.


The 12340 Direct3D 9 and 9Ex clients wait for an event query before presenting when `gxFixLag` is enabled. `gxTripleBuffer` requests two D3D9 back buffers when VSync is enabled and one otherwise. The captured 12340 profile reported defaults of `1` for `gxVSync`, `0` for `gxTripleBuffer` and `1` for `gxFixLag`. Its active `gxFixLag` was `0`. The 12340 default is adapter-dependent. WowUnreal uses `1` as its default and retains saved overrides. [12340 Direct3D 9 implementation](../../wowdecomp/Engine/Source/Gx/CGxDeviceD3d/CGxDeviceD3d.cpp#L3229), [12340 option registration](../../wowdecomp/WoW/Source/ConsoleDevice/ConsoleDevice_CVar.cpp#L556)

WowUnreal uses `r.FinishCurrentFrame` for `gxFixLag` on the Direct3D RHIs. The installed UE 5.7 D3D12 present path reads the CVar after native presentation. The zero branch waits for the previous GPU frame before issuing the current frame event. The nonzero branch issues the current frame event and waits for it. The two clients place their waits on different sides of `Present`. [Unreal CVar documentation](https://dev.epicgames.com/documentation/unreal-engine/unreal-engine-console-variables-reference)

`gxTripleBuffer` remains a saved preference. UE's D3D12 viewport owns `NumBackBuffers` and the swap chain's backing resources. The project has no runtime buffer-count control. DXGI flip-model `BufferCount` includes the front buffer and has a minimum of two. `MaximumFrameLatency` is a separate queue setting that the probe reads when the current chain is waitable. [D3D12 swap chains](https://learn.microsoft.com/en-us/windows/win32/direct3d12/swap-chains), [DXGI maximum frame latency](https://learn.microsoft.com/en-us/windows/win32/api/dxgi1_3/nf-dxgi1_3-idxgiswapchain2-getmaximumframelatency)

## Verify the runtime settings

Run the Editor Automation test `WowUnreal.Graphics.PresentationSettings` for defaults, legacy profile values and reset. The Development package is required for the native window run. `Wow.Presentation manual` shows the current game window swap chain and engine settings in the client log. Use the offline fixture and the `dxgi-presentation-offline.json` spec for the complete matrix. The probe requires successful native DXGI queries and advancing `GetLastPresentCount` at every setting combination. A hidden or headless run may fail this check, and can never establish visible display behavior.

For a visible run from `D:\Games\idle_wow`, prepare a fresh output directory and disposable config profile. Run the package directly in a visible Windows desktop session. The fixture runs without a realm.

```powershell
$presentationRun = Join-Path (Get-Location) 'logs\dxgi-presentation-visible'
New-Item -ItemType Directory -Path $presentationRun -ErrorAction Stop | Out-Null
$presentationSpec = Join-Path $presentationRun 'steps.json'
$scenario = Get-Content -Raw 'src/WowUnreal/Scripts/Verification/IsolatedInteractions/dxgi-presentation-offline.json' | ConvertFrom-Json
$scenario | Add-Member -NotePropertyName output -NotePropertyValue $presentationRun
$scenario | ConvertTo-Json -Depth 8 | Set-Content -Encoding UTF8 $presentationSpec
$presentationData = Join-Path (Get-Location) 'runtime\client-enUS-3.3.5a\Data'
$presentationExe = 'runtime\client-wowunreal\WowUnreal\Binaries\Win64\WowUnreal.exe'
$presentationArgs = @('/Game/Maps/WowWorld?game=/Script/WowUnreal.WowViewerGameMode', '-testscene=ui', '-d3d12',
    "-wowdata=`"$presentationData`"", "-gameplayprobe=`"$presentationSpec`"", "-UserDir=`"$presentationRun/user`"",
    "-abslog=`"$presentationRun/client.log`"", '-windowed', '-ResX=1280', '-ResY=900', '-nosplash', '-nosound')
Start-Process -FilePath $presentationExe -ArgumentList $presentationArgs -PassThru
```

Check `probe.json` for `passed` and completed steps. The `LogWowPresentation` lines contain `BufferCount` from `IDXGISwapChain::GetDesc`, the swap effect, flags, and `GetLastPresentCount`. The six `begin` and `end` pairs encode `v` for VSync, `t` for the triple-buffer request and `f` for the input-lag setting. The four VSync/triple-buffer combinations are tested with the same lag setting. The final three intervals compare lag off, on and off with VSync on. The test records the actual buffer count and checks that it stays constant through all four combinations. The `rhi.SyncInterval.configured` field is Unreal's configuration for synchronized presentation.

## Observe Present and display timing

Start the PresentMon bundled with UE in a second PowerShell before starting the visible fixture above. Create the run directory before starting capture. Stop the trace with Ctrl+C after the fixture exits. Use the same Windows session and keep the game window visible throughout.

```powershell
$presentMon = 'deps\UE_5.7\Engine\Binaries\ThirdParty\PresentMon\Win64\PresentMon-1.8.0-x64.exe'
& $presentMon -process_name WowUnreal.exe -session_name WowUnrealPresentation -no_top -qpc_time `
    -output_file 'logs\dxgi-presentation-visible\presents.csv'
```

Match CSV rows to each `begin`/`end` interval using the logged PID, `SwapChainAddress` and the QPC bounds. Require nonempty rows from the exact process and swap chain. `SyncInterval` should be zero in the VSync-off intervals and positive in the VSync-on intervals. Check `PresentMode` and `Dropped` to see which presents reached the display. Without matching ETW data, the run establishes engine settings and native swap chain state only. [DXGI Present sync interval](https://learn.microsoft.com/en-us/windows/win32/api/dxgi/nf-dxgi-idxgiswapchain-present)

For a presentation-timing comparison, use `MsUntilDisplayed` from displayed frames with the same `PresentMode` across `v1-t0-f0` and `v1-t0-f1` intervals. Record the displayed sample counts, median and 95th percentile and repeat the run to check consistency. This interval begins at the application's Present call. Measuring input-to-display latency requires timing an input and the resulting visible frame separately.

## December 26 installed Windows run

The Development build on UE 5.7.4 used the D3D12 flip-model swap chain in a 1280×900 game window. DXGI returned three buffers throughout the six intervals. All 3108 matched ETW records used the selected SyncInterval, including both values of the saved triple-buffer request. One of the 3108 presents did not reach the display. The latency calculation excludes it.

| VSync on, triple-buffer request off | Displayed frames | Median ms to display | 95th percentile ms |
| --- | ---: | ---: | ---: |
| Reduce Input Lag off | 290 | 23.95 | 24.29 |
| Reduce Input Lag on | 290 | 17.91 | 18.16 |
| Reduce Input Lag off again | 289 | 23.92 | 24.26 |

All three intervals used hardware-composed independent flip. A preceding build gave medians of 24.00, 17.94 and 24.01 ms. This measures the time between Present and display on this system. It excludes input acquisition and the work that happens before Present. The physical refresh rate was left unchanged.

Run [the Resolution panel check](../Scripts/Verification/IsolatedInteractions/dxgi-triple-buffer-panel-offline.json) in separate Windows game processes with `-d3d11` and `-d3d12`. The two 29-step runs check Apply, Cancel, Okay and Defaults. Compare the disabled Triple Buffering indicator and its hover explanation with the window's DXGI flip-chain descriptor. Keep the saved preference available for addons even when it differs from the active count.

| Backend | Observed buffer count with VSync on and off | Indicator |
| --- | --- | --- |
| D3D11 | 2 | Unchecked, read-only |
| D3D12 | 3 | Checked, read-only |

On the previous D3D11 build the checkbox could be edited and saved while the count stayed at two. Independent 34-step checks on both backends verified the descriptor, increasing Present count, saved preference and both hover states. Editor, unknown descriptors and other backends retain stock panel behavior. The active 143.979 Hz monitor was displayed as 144 Hz. Switching physical modes and measuring the first displayed response to an input remain separate checks.

## Window without a swap chain

On Windows development build C46902DC90AD, launch the offline dwarf-warrior with `-RenderOffscreen -d3d12` and inspect the resolution panel. `IdleWowPresentationProbe` reported no game window swap chain, no buffer count and no Present count. With VSync on the checkbox was enabled. Clicking it changed the pending selection and Apply stored the preference. The RHI still supported the frame finish setting. No physical buffer count was inferred.

The normal 1280×900 window had a three-buffer DXGI flip-discard chain. At 5120×1440 the display reported 143.979 Hz. Windows rounded this to 144 Hz and also offered 120 Hz. Requesting 120 through `gxRefresh` in the window left the panel and the Windows signal at 144. This measures windowed behavior only.

The first packaged `-nullrhi` run hit the engine assertion in static mesh initialization. The same restriction applies to the sky dome, the late celestial texture retry and hand attachments. Runtime geometry needed for bounds and collision can still exist without GPU resources. The [headless panel check](../Scripts/Verification/IsolatedInteractions/display-null-offline.json) now passes all seven steps, including Apply, and exits normally. It reports no DXGI backend. The missing viewport triggers the existing 1920×1080 layout fallback warning. The separate `-RenderOffscreen` run tests the panel with an actual image.

## Input and display timestamps

Run [Build-MeasurementTools.ps1](../Scripts/Verification/Windows/Build-MeasurementTools.ps1) from an x64 Visual Studio developer PowerShell, then [Invoke-WindowLatency.ps1](../Scripts/Verification/Windows/Invoke-WindowLatency.ps1) with a fresh `-Name` and `-Trials 60`. The latter runs three isolated clients. It needs the local MPQs, the UE PresentMon executable and the active desktop. A Lua key handler alternates a small red and green marker. The helper posts to the matching client window and reads the marker pixels while it is unobstructed. It saves timestamps and color labels. It does not record desktop images or send system-wide keys.

For each key, the last old color and the first new one bound the response in desktop updates. If updates merged, keep the full interval. Compare single-frame transitions only to an unambiguous PresentMon display timestamp on the same PID and chain within 1 ms. The origin is a queued WM_KEYDOWN. Physical switch travel, device polling and panel light emission are outside the measurement.

| gxFixLag | Reactions | Bounds on median input to first desktop change (ms) | Single-frame observations | Unique ETW matches |
| --- | ---: | ---: | ---: | ---: |
| Off | 60 | 28.337–41.230 | 2 | 0 |
| On | 60 | 29.825–41.603 | 7 | 0 |
| Off again | 60 | 39.921–39.927 | 60 | 39 |

On EB62AC763F9F the last interval had 39 matched frames in hardware-composed independent flip. Median input to ETW display was 38.973 ms, with 15.048 ms to Present and 23.946 ms from Present to display. Medians are calculated independently. The other intervals bound input latency but do not support a comparison between settings. The first two series ran in background windows in Composed Flip. The last series ran in the foreground for all 60 trials. Keyboard focus was not recorded separately. A `-fullscreen` launch used a maximized window (`gxWindow=1`, `gxMaximize=1`). The 120 Hz request left the signal unchanged at 143.979 Hz. Exclusive hardware selection remains unverified.

### Foreground comparison in both orders

On EEDD321373A1 two D3D12 runs alternated `gxFixLag` in opposite orders at
143.979 Hz. Each run kept the same process, VSync at interval one and
the window in the foreground for all three blocks of 60 key presses.
All 360 reactions were observed. For 336 the first changed desktop
frame also had a unique ETW match in independent flip.

| Order | Median WM_KEYDOWN to first changed desktop frame by block (ms) | ETW matches by block | On minus off (ms) |
| --- | --- | --- | --- |
| Off, on, off | 40.810–40.816 / 34.406–34.412 / 40.670–40.677 | 50 / 55 / 57 | −6.341 to −6.328 |
| On, off, on | 34.071–34.078 / 40.598–40.606 / 34.185–34.192 | 58 / 59 / 57 | −6.479 to −6.462 |

These bounds reflect timestamp uncertainty. Compare the middle block
to the mean of the outer two. The matched frames put most of the
difference after Present (medians of 24.05–24.25 ms off and 17.90–18.02 ms
on). On this display and workload, enabling the option shortened the
time to the first desktop change by about 6.4 ms. This measurement
excludes the keyboard hardware and panel response. It does not establish
a physical refresh-rate change.
