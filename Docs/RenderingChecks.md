# Windows rendering and compatibility checks

## D · Distance, picking and visibility

### View distance

[226](../Scripts/Verification/226-view-distance-serpent-lake.json) holds camera, weather inputs, time and environment detail fixed over Serpent Lake. Both slider extremes gave 350 yd before the change (`226-baselineb3`, `8E70E2CEBDEC`). In `226-recc3` (`C602DABD1C04`), Apply at 177 reached the original minimum of 183⅓ yd from World::ValidateFarClip. Cancel retained that boundary. Apply at 1277 changed the fog and ReloadUI retained the result. Compare captures 01, 02 and 03 at the same horizon.

| Applied fog limit | Frame p99 | Slowest frame |
| --- | --- | --- |
| 183⅓ yd | 4.99 ms | 14.83 ms |
| 1277 yd | 4.83 ms | 7.19 ms |

This comparison tests fog, including the interaction with the authored lighting bands. The streaming radii stayed fixed at detail 1. The same 20,837 resident props remained. An estimate of far-plane eligibility does not measure rendered triangles. No production culling or frame budget follows from this single comparison.

The follow-up at `617191E37E29` again showed the far shoreline changing with Apply and surviving ReloadUI. Frame p99 and maximum at minimum distance were 4.77 and 6.28 ms over 3,112 frames. At maximum distance they were 4.68 and 6.51 ms over 3,131 frames. Both ranges had a median of 3,787 draw calls. Measurements preceded the next build.

### Interaction and visibility

The client used the bind-pose selection box for animated switches without authored collision triangles. For those switches it now checks eligible geometry batches, the transformed vertices of the active pose and the nearest visible surface. The box supplies a broad-phase test. Compare CM2Scene::HitTestGeometry. The closed state 147 of Gnomeregan button 142214 carries 200 ms of embedded reference pose with no movement keys. It must not be discarded. The editor checks 147, the middle of opening 148 and open 149, followed by closing 146. A ray blocked by the closed surface reaches tram control 194437 through the reopened gap. In [234](../Scripts/Verification/234-gnomeregan-button.json) the server observed one use and a full ready → pressed → ready cycle.

Before `b5244c7`, LOD1 meshes lost their tile transform during root attachment. In the native depth probes the false foreground of tiles 29/33 and 34/29 was 41.58 and 89.20 cm from the camera. With the same camera in `recd4` (`617191E37E29`), the first visible geometry is the correct flame at 1,095.35 and 1,085.93 cm. The third flame stayed at 1,065.06 cm. Checked the images in 222, 229 and 230, and the objective and GUID on the realm for each. The character is visible in the stack split check 223 on a fresh realm as well.

Applying particle address modes and color space before uploading the texture removed the second resource update. The recursive rendering waits seen in 227, 162, 171 and 204 (1, 1, 15 and 7 respectively in `recd2`) did not recur in those four `recd4` runs.

### World geometry and portals

Use `Prepare-WorldDiagnostics.py` to instrument the ordinary native routes. In `recd2` (`538EF1A1F867`) the paired checks recorded camera position, floor, group bounds, collision and shadow state. The traversal estimates visibility using clipped portal polygons and the side and depth conditions from CMapObj::RenderThruPortals. Unreal's recent-render timestamp can include shadow work. Triangle counts below come from meshes in recently rendered interior groups outside that estimate. The timings cover the entire scene. The cost of the extra groups remains unknown.

| Native scene | Camera group / player floor | Extra triangles | p99 frame ms | Median GPU ms |
| --- | --- | --- | --- | --- |
| 207, inn common room at noon | 1 / 5 | 710 | 7.018 | 2.123 |
| 207, common room at midnight | 1 / 5 | 710 | 7.291 | 2.118 |
| 207, porch | 0 / 11 | 10,847 | 7.523 | 2.197 |
| 162, inside Valiance Keep | 4 / 4 | 4,520 | 8.356 | 2.763 |
| 162, threshold | 4 / 3 | 7,644 | 7.901 | 2.708 |
| 162, back inside | 3 / 4 | 15,213 | 8.099 | 2.627 |
| 204, Ulduar center before departure | Tram | 64,256 | 7.246 | 1.793 |
| 204, stopped at Mimiron | Tram | 39,544 | 7.074 | 1.629 |
| 204, Ulduar center after return | Tram | 64,256 | 7.636 | 1.822 |

Camera and floor did not move during the sampled stationary windows in 207 and 162. The portal prediction differs from the renderer, and the extra groups also participate in shadows and collision. The threshold screenshots show different indoor and outdoor maps with the camera still in group 4. In 171, camera and floor stayed fixed but the recent-render set changed during the sample. The monument blocked reentry. Culling based solely on the player's room would be unsafe. Keep geometry visible until a matched on/off comparison can establish the cost and check both sides of each portal.

In 204 both clicks on 194437 reached the realm and the tram returned to the center. The minimap briefly switched from the enclosing group 5202/41 to 5572/0 for 203 ms near Y=2025. The previous opposite-direction run showed 201 ms in the same area. Map 603 remained unchanged. The left ray intersected the same collision face 949 at both stops despite the different dark area. Collision rays alone cannot identify the visible surface.

### Tram and station corrections

Depth at the dark area in 204 on `617191E37E29` was 621.55 cm at the center and 328.99 cm at Mimiron. Turning off height fog or dynamic shadows separately left both pixels black. A ray reconstructed against the original ADT, MODD, M2 and SKIN data resolved both pixels to triangle 3 of HFJORD_FOG_01.m2, on placements 1321 and 1308. The matches were within 1.72 and 1.26 cm. This model uses source-alpha additive blending (4). The old WMO prop shader wrote a masked surface into the depth buffer.

In `204-recd7` (`C2A49BF34CA6`) additive sections retain the original BLP and placement lighting on single and instanced props. The same left sample now sees depth 669.51 cm at both stops. The right deck still measures 506.31 cm. The rail, crystal and smoke are visible at Mimiron. The test for this material originally required exact float equality for the tint. A one-bit rounding difference in 98/255 was 2.98e-8. Each RGB channel now has an absolute tolerance of 1e-6.

The map switch had a separate cause. In both directions a face of group 41 with vertical normal 0.472 failed the physical floor cutoff 0.5. The enclosing-room query now accepts an upward-facing static surface within the bounds of its group when looking past an exterior deck. Normal floor queries retain the original cutoff. Both trips remained in 5202 over that section. The 17 parent observations had no missing parent. Both control clicks and the return to center passed. At transfer, collision arrived on the next frame after 42 ms. A failed search still reports missing ground, and a pending transfer warns if collision is still unavailable after a second.

At Valiance Keep the original invisible display 11686 had produced 16 warnings for one Stabled Horse. The client now accepts the specific meshless model with a valid empty skin, retires the previous display and retains a hidden actor without collision. Damaged skins are still errors. In Dalaran a rat had received a swim animation absent from Rat.m2. The fallback in AnimationData.dbc maps 42 to Walk 4. Original rat and human models passed the swim checks. Routes 162, 171 and 207 passed with clean logs on the updated client. The swim transition itself did not recur in the last live 171 sample.

### Original UI scripts

[231](../Scripts/Verification/231-framexml-quest-wintergrasp.json) used stock FrameXML on the offline HUD. Selecting Skullsplitter Tusks left Up to Snuff gray and unhighlighted under a fixed pointer. The Wintergrasp invitation counted down from 25 to 23 seconds and closed. A hard-coded invitation time or a single quest-color threshold could not do that. On `E48F18FCD301` all 25 steps passed.

`dc2b749` feeds the original CombatFeedback.lua from live UNIT_COMBAT for the player and pet. The editor checks typed payloads, a miss, back-to-back identical damage and combat history reads. The first run of [235](../Scripts/Verification/235-unit-combat-feedback.json) on `E48F18FCD301` showed a 2 for melee damage and 49 in green for self-healing on the priest's portrait. A second attempt found a different wolf while the nearby spawn was absent. The scenario now requires a live target close to the test spawn and waits until feedback has faded in. At full brightness an incoming miss 117 ms after a heal could replace it before the capture. In `235-red7` the test starts casting as soon as the first wound arrives, then takes both pictures. The portrait showed a white 2 and a green 52. The separate 34 session retained combat log feedback for an invalid target and interruptions. An invalid target is an ordinary cast failure and still appears in the log at normal severity. Live pet feedback, all periodic events and third-party addons are outside these results.

### Login after a stall

[232](../Scripts/Verification/232-login-scene-pause.json) suspends just the login scene and its renderer while the real XAudio2 mixer continues. During 80.817 seconds on `C602DABD1C04`, the model advanced across six sound markers but the next tick submitted just four sounds. The chronology fix on `617191E37E29` reached all six in order. All six also started at the beginning at once. The stock FFX callback similarly ignores the elapsed time passed to it. This client deliberately separates the marker timeline from voice playback. It scans at most two sequence periods, drops finished voices and starts a surviving one at its current PCM frame. This prevents a long backlog from playing when the process resumes. This test does not suspend Windows or the audio device.

The final `recovery-login-d7` run on `C2A49BF34CA6` passed eight steps. The 80.817 s stall contained 80.8 seconds of generated music, with continuous XAudio2 output. The first update processed six markers and started only 14145 at source frame 160,327 of its 22,050 Hz clip, leaving 3.540 seconds. The next marker played 14146 normally. The camera advanced again, the form was visible, and the Options dialog opened and closed. The raw client log had no warnings or errors.

## Timing without captures

Each row is a new process. Runs A and B used the same route, installed package and cache policy within each pair. The offline runs reused the project cache. The OS file cache was left alone. There were no simultaneous builds or editor runs, and neither route took screenshots. Keep comparisons within a mode. The two routes have different inputs and camera paths.

| Executable | Run | Frames | p99 ms | Max ms | Over 50 ms | Tile jobs | Tile p99 ms | Tile max ms |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| C2A49BF34CA6 | offline A | 41674 | 5.470 | 221.633 | 2 | 116 | 20.332 | 20.710 |
| C2A49BF34CA6 | offline B | 41937 | 5.699 | 149.390 | 1 | 116 | 16.781 | 17.245 |
| C2A49BF34CA6 | native A | 5214 | 29.906 | 32.659 | 0 | 25 | 11.583 | 11.583 |
| C2A49BF34CA6 | native B | 5239 | 22.402 | 32.173 | 0 | 25 | 11.709 | 11.709 |
| 3A480D2D3E0F | offline A | 40874 | 5.830 | 150.654 | 1 | 116 | 18.696 | 19.151 |
| 3A480D2D3E0F | offline B | 41371 | 5.766 | 149.498 | 1 | 116 | 18.554 | 18.715 |
| 3A480D2D3E0F | native A | 5256 | 27.770 | 32.710 | 0 | 25 | 14.137 | 14.137 |
| 3A480D2D3E0F | native B | 5211 | 30.936 | 33.437 | 0 | 25 | 11.967 | 11.967 |

Offline frame statistics cover ordinary frames from the world route, excluding diagnostic frames. Native statistics cover ten sampled windows per run on a temporary character. Native p99 is the largest of the ten individual p99 values. The native maximum excludes login, loading and gaps between windows. Tile times measure individual finalizeTile calls across the run. With 25 samples the nearest-rank p99 equals the maximum.

| Executable | Run | First control frame | From process start, ms | From LOGIN_VERIFY_WORLD, ms | First grounded frame | Grounded from start, ms |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| C2A49BF34CA6 | A | 1082 | 17507.790 | 11823.256 | 1083 | 17598.507 |
| C2A49BF34CA6 | B | 1045 | 17686.382 | 12068.852 | 1046 | 17719.272 |
| 3A480D2D3E0F | A | 1047 | 17900.617 | 12148.329 | 1048 | 17932.293 |
| 3A480D2D3E0F | B | 1033 | 17295.316 | 11662.885 | 1034 | 17325.131 |

The native probe samples after ProcessPlayerInput. It requires the local mover, an active movement mode, spawn and collision readiness, a live HUD with no keyboard capture and a working W mapping and movement callback. This is input readiness. Actual displacement and server acknowledgment can follow later. Grounded readiness also requires a walkable floor.

In all four offline runs the first ordinary frame at initial-abbey was also the slowest. Only the first pair's run A had a second long frame over 100 ms while crossing Elwynn. In the final pair the only ordinary frames above 50 ms were the two initial ones. The slowest tile finalization on the realm occurred during wait_world in both final runs. Those individual jobs cannot explain the entire 11.66–12.15 s from world verification to control. Trace the initial load, game thread, renderer and queue waits together before assigning a cause or setting a budget. A fresh process does not guarantee cold system caches.

## Acceptance across the pass

For each of 23 numbered realm scenarios we retained one accepted Windows run. Together they cover 923 steps, 195 checks and 93 captures across six executable versions. Six offline HUD scenarios add 262 steps and 35 captures. The audio test and performance comparisons are separate. See [interaction checks](InteractionChecks.md) and [protocol readback](ProtocolReadback.md) for the earlier builds. The local summary `verified-play-checks.json` lists each recipe hash, build and result. Failures during development are excluded from these acceptance totals and included when checking cleanup. All 70 realm attempts with fixture reports confirmed removal of the temporary credentials and fixture, an offline character and unchanged pre-existing state.

The complete editor run `recovery-all-d8` exercised all 460 declared tests once. 459 passed, including the corrected prop color comparison. One old HUD assertion expected no limits for farclip, contrary to the stock 177–1277 slider and the new range test. The test now checks the farclip limits and preserves the unknown-addon case separately. `recovery-d9` and `recovery-d10` each passed RenderSettings, ViewDistance, WmoDoodadAdditive, LoginAndMapLighting, BlpDistinctResources and MinimapWorldEntry. This gives a passing result for every declared test across the full run and targeted repeat. No test warnings or skips. UE still logs four unavailable engine PNG files before the tests start.

### Builds and receipts

The last gameplay checks including 204, 224 and 235 ran on `C2A49BF34CA65937A4A7C975F10E3787F1533433334F42E516694102D1D0A312`. The PAK, UCAS, project UTOC and executable changed from `E48F18FCD301`. The global UTOC stayed the same. The executable and all listed archives matched the package.

The tint assertion and the timing of scenario 235 accounted for the only two changes among 2,152 staged inputs before the full editor run. Later edits covered the 224 recipe, an editor-only assertion, documentation, the timing report and the base test game mode. The game mode now skips debug HUD creation in scenes configured without a HUD. This removes a `SpawnActor` warning at startup in both offline 17 runs. The new Windows package `3A480D2D3E0F09F1E53C9F63ED139709623EB3F47E5FEB502130B8697738A9B3` was installed and checked with both types of 17. Local receipts in `20261212-recovery` retain the staged hashes and per-run input hashes. `verified-source-release.json` compares the installed executable and five archive files with the package, and the published inputs with the build. Temporary diagnostic profiles are archived separately.

## Repeating the checks

Use [the QA setup](InterfaceVerification.md) and a development build. Run `Scripts/Verification/Prepare-WorldDiagnostics.py` with the verification directory as both source and output to generate the ten JSON variants alongside their base cases. Use `--check` to validate them. The generated inputs are local test data. These variants keep the underlying native actions and the ordinary fixture cleanup. An editor build can regenerate the additive WMO material with `Scripts/CreateWmoPropMaterial.py` and `-WowWmoPropAddOnly`. The checked-in material is cooked with the rest of the materials.

- Use the depth variants of 222, 223, 229 and 230 for foreground selection. Read the output next to `probe.json` and compare the camera first.
- Use the portal variants of 162, 171 and 207. The additional trace variant for 204 contains the same portal steps, two pairs of light and depth samples and a parent-room trace. `Analyze-WmoPortals.py analyze <probe.json> <output.json>` compares recorded groups. `transitions <client.log> <output.json>` extracts the room changes.
- For the login scene, pass the full path of 232 to `Invoke-LoginCapture.ps1 -Name <fresh-name> -Spec <path>`. Run `Test-LoginScenePause.py --run <capture-directory>` against the original log, audio and report.
- Use `Invoke-PerformanceCapture.ps1 -Name <fresh-name> -NoScreenshots` for offline 17 and the generated `timing-17-native.json` for the isolated character. Use separate processes, no simultaneous builds or editor runs, and the same cache policy for both samples. Run `Compare-Performance.py <first-directory> <second-directory> --json <output.json>` for each mode. Native inputs are the private inner directories containing the client log and captures subdirectory. Keep their contents private.
