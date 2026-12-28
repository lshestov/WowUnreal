# Windows checks for shutdown, fonts and WMO surfaces

December 27, 2026. The control was `af42158`. The updated executable has SHA-256 `7DB18601E1116F55989AAF74323D990EBAEC04E8AED1CE92584744499188B3B3`. We compared the installed executable and package artifacts against the frozen Windows inputs. Unreal Editor completed 508 tests on D3D12, with no test warnings, failures or skips. The four missing editor PNG warnings occur during UE startup.

## Shutdown after the log closes

Two older runs returned `0xC0000005` after completing the gameplay checks, signing out and closing the log. They had no dumps. To reproduce that symptom without a server, use [Test-ClientShutdown.ps1](../Scripts/Verification/Windows/Test-ClientShutdown.ps1) with a new `-Name`. It sets the game frame cap to 4, requests an automatic exit on the first frame and keeps XAudio2 enabled. Each process gets a fresh profile. Check the wait result, process code, shutdown markers and audio reference count even if the last log line looks normal.

| Trial | Control | Updated |
| --- | --- | --- |
| First frame, 4 FPS, ordinary process | 5/5 access violations after log close, two audio references | 5/5 clean exits, one reference |
| First frame, 4 FPS, debugger attached | 2/2 stopped at the same failing destructor | 3/3 clean exits |
| Uncapped, ordinary process | 5/5 clean exits | 3/3 clean exits |
| First frame, 4 FPS, sound disabled | 3/3 clean exits | Control only |

Under the debugger the terminal exception was a breakpoint (`0x80000003`). The stack ran from the CRT exit table through a queued game-thread closure from `AWowAudioManager::UpdateOutputDevice` to `FAudioDeviceHandle::~FAudioDeviceHandle`, assertion reporting and a pure virtual call. The audio manager had already shut down. The standalone access violation was reproducible with the same timing and reference count. We cannot recover stacks for the two historical processes.

The game thread now holds the device lease and consumes results on its next tick. An audio command only holds shared request data. EndPlay cancels undispatched work without waiting for a callback. It synchronizes with an active platform access before releasing the lease. A separate change joins deferred DBC work before MPQ shutdown. The observed shutdown stack did not involve DBC loading.

Run [audio routing](../Scripts/Verification/audio-output-device-native.json) on a disposable account with at least two active endpoints. Verify that the PCM counter advances for the same source, the mixer changes during logout, and a new process restores the chosen endpoint. We also copied only the temporary audio settings to fresh profiles and requested exit while XAudio2 was opening the saved output. In three out of three launches the quit request preceded completion of the swap and the process exited with code zero. Check the order of PreDeviceSwap, the quit request and PostDeviceSwap. Device removal and changes to the system default remain open.

On the disposable realm [camera and water](../Scripts/Verification/IsolatedInteractions/default-camera-profiles.json) finished all 74 steps and [Hyjal and return](../Scripts/Verification/IsolatedInteractions/hyjal-default-light.json) finished all 73 steps. Both processes exited normally. One earlier control attempt timed out waiting for submersion and returned zero. We excluded it from the route passes.

## Output recovery and packet timing

The selected driver, the applied setting and the actual mixer output have separate lifetimes. If the chosen endpoint disappears, follow the active default temporarily. Retry a request that was rejected or accepted without opening the new endpoint. When the original selection becomes available again, restore it. An explicit selection survives a change of default. With no available endpoints there is no request for a stale device.

The Windows Development audio probe supplies a changing list of available devices to the routing decision. It does not change Windows settings. XAudio2 opens real endpoints. A single procedural source generates a quiet 997 Hz tone. Validate its identity and advancing byte count as well as the actual mixer endpoint and that process's Windows audio session. The seven stable phases on EB62AC763F9F were A, A, B, A, A, B, A. The second A verifies that an explicit selection ignores a default change. The first B and next A cover removal and return. The final three follow the simulated default.

For an existing trace use [Measure-ClientEndpointTrace.ps1](../Scripts/Verification/Windows/Measure-ClientEndpointTrace.ps1) with `-AnalyzeDirectory` pointing to the control or swap folder and `-EndpointMeters`. It reads packet timestamps, probe events and session peaks offline. It rejects traces missing per-packet clock data. The independent control had 6.926 s of confirmed tone with no internal gap. The source advanced in all phases. Sum of the intervals without packets and the silent PCM per switch was 318, 323, 383 and 312 ms. Missing packets do not prove acoustic silence. Physical removal, a real OS default change and speaker output remain untested.

A repeat of process loopback measurement stalled after its client had exited. Subsequent startup failed before the game audio manager ran, including on the previous release. Standalone shared-mode initialization returned 0x800706CC for all four endpoints. The exact cause is unresolved. The live recording utility is excluded from routine verification. No service restart or endpoint change is required for offline analysis.

## Windows audio startup after the loopback test

A later independent shared-mode check opened the default endpoint
successfully with four endpoints present. The cause of the earlier
0x800706CC and the intervening recovery is unknown. We did not restart
the service, switch the system default or repeat loopback recording.

The Windows client on EEDD321373A1 passed three first-frame shutdown runs
with XAudio2, [295](../Scripts/Verification/295-addon-recovery-offline.json)
with `Invoke-OfflineHudCapture.ps1 -WithAudio` across ReloadUI, and
a live priest run with Renew and logout. The client logs show mixer
startup and shutdown with a normal process exit. These checks cover
startup and lifetime. Physical hot-unplug and continuity at the speakers
during a real Windows default switch still need an endpoint test setup.

## Font resources and inheritance

Run [Invoke-FontResourceCheck.ps1](../Scripts/Verification/Invoke-FontResourceCheck.ps1) with a fresh `-Name`. It extracts Arial Narrow and Morpheus into separate temporary addon folders as two files named `Shared.ttf`. It refuses an existing fixture and removes the unchanged copies after the run. The local MPQ reader and original files are required. No font files are included here.

The original 12340 font face loader checks the Unicode charmap. The original fontable setters track which properties a parent can change. We checked these rules in the local client sources, including `CSimpleFontable::SetFontObject` and `CSimpleFontStringAttributes::Update`. The HUD comparison uses the [same Lua panel](../Scripts/Verification/IsolatedInteractions/font-resources-offline.json) in the two Unreal builds.

The control failed five of nine checks. The new build passed all nine. An existing XML document and a missing resource both fail without changing layout. After changing the parent, the top line matches the Morpheus reference in green. The detached line remains Arial Narrow. The local face remains Friz Quadrata. The two loose resources match their respective stock widths. Editor checks cover XML properties, parent changes, invalid files, cycle rejection and the stock tooltip definitions.

### Stock fonts across profiles

Run [Invoke-FontProfiles.ps1](../Scripts/Verification/Windows/Invoke-FontProfiles.ps1) with a fresh `-Name` in the workspace on Windows. The two processes use separate loose data and settings under `logs/wowunreal-fonts` and temporary read-only archive access via hard links. The first loads Arial Narrow under the stock Friz Quadrata name, then replaces it with Skurri before a real ReloadUI. The second keeps Morpheus loaded through both captures. The runner compares widths in Lua and checks the glyph masks against three rows rendered in the same frame.

On 7a9f905 the width after reload indicated Skurri while its glyph mask matched the Skurri reference by only 0.289. A path keyed by the font bytes keeps the old face valid for existing Slate users while a new profile can load a replacement. The four scores were 0.993 and 0.970 for the first process and 0.942 twice for its peer. `FontProfileIsolation` and `InvalidFontTables` also exercise the cache, corrupted tables and a face without a usable Unicode map. No loose font or game archive is committed.

## Composite WMO surfaces

Of 1,985 local WMO root candidates, 11 used shader 6. The sampled materials were opaque and associated with Icecrown. The stock Direct3D shader samples the second BLP with the second MOTV. Alpha in the second MOCV weights the first BLP in encoded color space before lighting. The mesh stores this weight in the third UV channel without overwriting baked light or portal alpha.

Run [two fixed cameras](../Scripts/Verification/Fixtures/forge-composite.json) at 1280 × 900 in WowPerformanceTestGameMode. For each frame average RGB on the grid centred at (640,450) with offsets −32, −16, 0, 16, 32 on each axis. The prediction uses the underlying mesh, vertex colors and both source textures at mip levels 0 and 1. The measurements are differences from the old build in 8-bit channel values.

| Camera | Predicted RGB change | Measured RGB change |
| --- | --- | --- |
| Ice | +35.4, +74.1, +82.9 | +35.20, +75.00, +83.84 |
| Mixed | +29.4, +67.8, +79.6 | +29.80, +69.16, +80.60 |

On the mixed camera the 25 pixels at x = 680–696 and y = 504–520 in steps of four lie on one triangle of material 23. The mean per-pixel sum of absolute RGB errors at mip 0 was 3.30 with UV1 and 65.50 when reusing UV0. At mip 1 it was 3.29 and 64.32. Below the seam, the separate material 4 changed by 1.24 between builds using the same RGB metric. These predictions are independent of Unreal output and do not establish parity for every instance. Editor also checks the input weights at 0, 127 and 255, the fallback when the second UV is absent and the number of UV channels per mesh. UE 5.7's array overload previously produced eight channels for each nonempty input. The explicit vertex view now supplies three for composite WMO and detailed terrain, two for terrain LOD1 and one for the tested reflective group and liquid.

## Remaining light comparison

We measured the right edge of the Kalidar halo in the saved 12340 frame and the Unreal Hyjal frame, away from the pole. Average the blue channel vertically over five pixels, then locate the last point above half the contrast from the local background at offsets 22–27. Correct for scale using the distance between the orange and blue lamps. At (1074,210) in 12340 and (1044,225) in Unreal the normalized right edges were 13 and 14 pixels. Mean halo RGB at offsets x = 4–8, y = −3 to 3 was (93,190,242) and (106,135,146). A patch on the ground 6–31 pixels right and 33–41 down in reference space gave (140,220,242) and (104,153,142). The captures have different camera framing. Use the blue and green channels of the floor and halo as separate follow-up targets.
