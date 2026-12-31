# World rendering, movement and interface checks

## NPC service and confirmation checks

Start with a temporary character and no accepted quests at the NPC.
Use the same control and compare the following pairs on Windows.

| Interaction | Immediate service | Explicit choice |
| --- | --- | --- |
| [Training](../Scripts/Verification/473-trainer-service-flags.json) | Alchemist Mallory | Herbalist Pomeroy |
| Home location | [Aelerya](../Scripts/Verification/474-automatic-binder-cancel.json) | [Remi Dodoso](../Scripts/Verification/475-forced-binder-cancel.json) |
| Merchant | [Hegnar Swiftaxe](../Scripts/Verification/476-hegnar-automatic-vendor.json) | [Sraaz](../Scripts/Verification/477-sraaz-manual-vendor.json) |

For a forced menu, check the service icon and the absence of 017C until
the row is clicked. For an automatic menu, check one 017C and the
corresponding service reply. Both innkeepers still require confirmation.
Cancel and verify that no 01B5 was sent and the player's home stayed the
same. Run the innkeeper pair outside Hallow's End, when the seasonal
option would add another row. Sraaz patrols the Great Forge.

Keep the first visit to an unknown flight master separate from the
second interaction. For Thor, 01AF and 01AB are followed by an empty
017D. His next menu offers the taxi map. Check 112 also verifies the
absence of the green marker after reconnecting. Check 128 declines one
spirit healer confirmation, requests another and accepts once. The
server receives a single 021C.

## Player transformation and instant casts

Use temporary characters for [301](../Scripts/Verification/301-winter-veil-snowman.json)
and [302](../Scripts/Verification/302-manabonked.json). The local player keeps
the same pawn during both changes. The creature form can supply sex 2 in
UNIT_FIELD_BYTES_0. Use the transformed display while it is active and read the
player's own sex from PLAYER_BYTES_3 for the return to the native model.
[Verify-PlayerTransform.py](../Scripts/Verification/Verify-PlayerTransform.py)
takes --form snowman or --form sheep, --probe pointing at the session's probe.json
and --captures pointing at its three PNGs. Both runs restored the original
13 material slots and equipment. An earlier client passed the packet checks
while still showing a white humanoid.

Check instant spell 59044 in Dalaran on entry 31400. A zero-duration start
has no interval for a held hand glow. The normal cast start event and completion
still run. Channeled beam rendering is a separate concern.

## Additive lamps in room fog

KalidarStreetLamp01 has two additive layers with material flags 0x13. Both keep their contribution in room fog. NE_LanternBlue01 uses the same blue texture with flags 0x11. Its contribution fades with the lantern depth. The material now reads the M2 NoFog bit per batch. With the SDR room pass enabled, it calculates the contribution relative to the fogged background and compensates for that pass using the opaque depth. The correction is capped at 4×. Fully obscured background pixels still lose the glow. Separate draws still read the same opaque color, so there is a small error where two glows overlap.

Use the [Hyjal entrance](../Scripts/Verification/Fixtures/hyjal-kalidar.json) with 1280 × 900 SDR and `-WowWorldEmitterSeed=500`. Set `r.BloomQuality 0`, `r.AntiAliasingMethod 0` and `ShowFlag.LocalExposure 0`. Keep camera and time fixed. In Development, collect `-WowAuditKalidarLayers=0`, 1, 2 and 3 in that order. Repeat with `-WowAuditNoIndoorDepthFog` and, for the old attenuation on the same renderer, with `-WowAuditOldFragmentFog`.

```powershell
python Scripts/Verification/Verify-AdditiveLayers.py --off clear0.png clear1.png clear2.png clear3.png --on room0.png room1.png room2.png room3.png --rect 902 283 29 30 --control 920 318 17 6 --control 488 272 40 30 --min-gain 2 --min-overlap 12
```

The room range was 43.75 to 350 yards with exponent 1.5. At 350 ms D3D12 had 307 active pixels, including 38 overlapping pixels. Mean absolute error against the sum of clear-layer gains and the fogged background fell from 9.76 to 0.84 codes. The 95th percentile fell from 30 to 3. At 1233 ms D3D11 had 374 active pixels, 51 overlapping pixels and mean error 0.96. Neither control had a gain reaching the two-code threshold. The strict check for individual darkened channels still flagged the green channel at (918, 296) on D3D11, down six codes. Retain the single-pixel diagnostic and the error across all overlaps separately. The adjacent fogged light has 21 active pixels. Turning off that light with `-WowAuditMuteFoggedBlueGlow` and using the farthest of the three source depths (121.73 yards) gave mean error 0.54 over 49 channels. Its previous mean error was 0.51. This is a control for the flag, with no measured improvement on that particular background.

On the final A7A5EA3F8D1B build after the depth change, D3D12 had 305 active pixels, 38 overlapping and mean error 0.858. D3D11 had 373 active pixels, 53 overlapping and mean error 1.015. Both had p95 of 3 codes and both control rectangles stayed inactive. The strict per-category two-code test still fails on D3D11. Its single darkened channel was six codes lower.

### Upscaling control

The six-code drop above reproduced on both D3D11 and D3D12 at 1233 ms with seed 500, SDR, 1280 × 900 and indoor fog disabled. At (918, 296), drawing the blue layer changed green from 104 to 98. With the default upscaler, one green sample in the 29 × 30 lamp rectangle at (902, 283) dropped by more than three codes. The D3D12 control changed only `r.Upscale.Quality` to 0. No channel dropped by more than one code anywhere in that rectangle. Gamma alone left the drop in place. The residual depends on the image reconstruction filter. The normal rendering path keeps the user's filter and the lamp material unchanged. The original two-code limit still fails with the normal filter at this phase.

### Cost of reading scene color

For an A/B build, regenerate the WMO additive material in a scratch Development stage with `-WowWmoPropAddOnly -WowAuditWmoAdditiveVariants` and cook the additional linear control there. The optional control material is excluded from the normal source tree. Run [the Hyjal sweep](../Scripts/Verification/Fixtures/hyjal-additive-cost.json) twice at 1280 × 900 on D3D12, 120 FPS cap, VSync off, and the same emitter phase and seed. Include `-trace=gpu,frame,bookmark -NoTraceTail -tracefile=<absolute path>` and add `-WowAuditWmoAddWithoutSceneColor` only on the control. In Unreal Insights export GPU timing events to events.csv with ThreadName, TimerName, StartTime, EndTime, Duration and Depth beside frames.csv and runtime.json. Run [Measure-SceneColor.py](../Scripts/Verification/Measure-SceneColor.py) with the normal and linear capture folders. Check the images for actual instances even if the instance counter is correct.

A development sweep on `0549821DCCB2` had 300 settled pass samples per stop per version. The first and last stops still contain the natural lamps. At every stop there was one CopySceneColor per RenderTranslucency event and zero on the linear control. Copy median was 6.3–6.4 µs. At 256 added lamps its p95 was 6.8 µs. The full pass cost includes shading, depth, overdraw and all the other transparent objects.

| Additional instances | 0 | 1 | 16 | 64 | 256 | 0 again |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Median RenderTranslucency, µs | 37.1 | 38.8 | 43.7 | 55.85 | 87.5 | 37.0 |

The 256-lamp linear control took 76.4 µs for the pass. The difference between passes includes shader work. Use the nested GPU event to estimate the copy itself. No 4K or multi-view GPU cost is inferred from this run.

### Moving crowds and doorway lighting

Live on the disposable realm, the light selection budget covered the player and up to 63 NPCs. Dalaran's initial scene contained 200 NPCs in range, Shattrath's contained 67. Track the server GUID and actor instance together as the observer moves away and comes back. There were 68 cases with room lighting cleared and restored on the same actor in Dalaran. Eight Shattrath cases cleared and restored nonzero ambient fill. The Dalaran ambient multiplier is zero, so it cannot establish that property.

At the Goldshire Inn the outdoor weights were 1, 0.81, 0.53, 0.25, 0, 0.19, 0.47 and 1. Compare both directions using the actual feet, since a walking character may stop short of the target. Each sample passed the 0.025 tolerance against the original WMO triangle and its byte-interpolated contribution. The player's material slots received the complementary indoor weight within 0.035.

### Moving mask checks

The [Hyjal flythrough](../Scripts/Verification/Fixtures/hyjal-mask-motion.json) adds 17 in-motion PNGs per leg. Use the recorded motionSamples in runtime.json for replays. In five paired views along each leg, all 26 detectable rope edges were retained. One sail edge was lost at the last sampled position. The high camera intersects the cave ceiling and part of the hull. These samples cover the visible strips only.

A separate [Northrend sweep](../Scripts/Verification/Fixtures/northrend-open-sail.json) covers the entire 24-triangle two-sided AlphaKey mesh at the shipwreck in The Seabreach Flow. Both sections were present in the front views. In the [reverse distance control](../Scripts/Verification/Fixtures/northrend-sail-reverse-distance.json), both appeared at 120 and 144 yards but disappeared at 156 and 175. The yardarm remained visible. Investigate the 150-yard fixed cull distance for instanced WMO props.

## Sampling room depth after upscaling

In Blackrock the transition on the near stone was at x=768 instead of the silhouette at x=843 on row 385. At 50 percent screen percentage the displaced copy of the transition moved to (421,193). Disabling translucent objects left the misplaced transition intact. Disabling the room post process removed it. A separate depth read in buffer coordinates no longer lined up with the scene after upscaling. The room material now requests the linear depth through SceneTexture and samples the same view as the color pass.

Run [the wall camera](../Scripts/Verification/Fixtures/blackrock-wall.json) at 1280 × 900 with `-timeofday=506` and `ShowFlag.Translucency 0`. Keep the default screen percentage and then use 50 and 100. At each scale capture the same camera with `-WowAuditNoIndoorDepthFog` too. Run [Measure-WallFog.ps1](../Scripts/Verification/Windows/Measure-WallFog.ps1) with `-Frame`, `-NoFog` and `-AssertAligned`. Test the near wall, the misplaced region at half resolution and the distant surface independently.

On A7A5EA3F8D1B, the red gain on the near wall was 1.35, 1.35 and 1.36 codes. The half-resolution strip stayed below 1.56. The distant surface gained 61.37, 61.35 and 61.30 respectively. Previously the near wall gained 99.44 at default settings. The comparison isolates depth fog. Translucent draw order is a separate property.

## Area sky selection

[The Outland route](../Scripts/Verification/IsolatedInteractions/sky-authored.json) follows Light, LightParams and LightSkybox through the source archives. Verify the list in the probe, including the archive checks, at 907 realm minutes. Of the 124 skybox records the two single-region views used no model in Shattrath and model 7 in Hellfire, at both 177 and 1277 far clip. At (1450, 2400, 300) models 10 and 7 had weights 0.19838 and 0.80823, within 0.001 of the independent table calculation. Returning to Shattrath cleared the list. Selection alone does not draw the sky models or verify the appearance of the original sky.

### Minimap coverage above the void

Use [252](../Scripts/Verification/252-minimap-boundary.json) and run [Verify-MinimapBoundary.py](../Scripts/Verification/Verify-MinimapBoundary.py) on the capture folder. The source tiles are mostly black here. The southern strip and road at zoom 0 and the void at zoom 5 distinguish legitimate absence of land from missing tiles. Wrapping the tile's edge into its opposite side leaked 68 colored pixels along the seam. Clamping addresses on minimap tiles removed all 68 while retaining 296 colored samples along the shore. At zoom 5 the void control had no colored samples and the Hellfire land control at zoom 0 had 1350.

## Skin color controls

The [Hyjal skin reference](../Scripts/Verification/IsolatedInteractions/hyjal-skin-reference.json) uses the same character appearance, camera, time and equipment as the original 12340 capture. On A7A5EA3F8D1B the floor matched to 1.33 codes or better and the first scalp sample had a red excess difference of 0.24. Nevertheless the per-channel scalp differences were +25.41, +15.91 and +34.43 and all three repeats missed the ±6 target. Turning off glow changes the sign of the blue discrepancy. Isolate glow from unit lighting before altering the tint.

## Prop distance and mount animation

The WMO model queue now checks the placement bounds, scale and environment detail before choosing the distance band for a prop. Previously the 150-yard budget for local effects hid geometry as well. A full-size 37-yard shipwreck sail uses the 750-yard visual band at normal detail. A one-tenth placement of the very same model stays pending at 175 yards. Light and particle activation keep their independent range. An unchanged camera can reuse an unsuccessful search until the queue, an anchor or detail changes.

Compare the [receding route](../Scripts/Verification/Fixtures/northrend-sail-distance.json), [cold approach](../Scripts/Verification/Fixtures/northrend-sail-cold.json) and [moving views](../Scripts/Verification/Fixtures/northrend-sail-approach.json). The independent mask uses the triangles from Shipwreck_Sails.m2 and the authored alpha of Shipwreck_TornSail.blp. Examine opaque texels and holes separately. On B54C3D17DD77, the fraction of solid samples changing by more than ten codes from the previous build was 0% at 120 and 144 yards, 51.8% at 156 yards and 49.4% at 175 yards. The hole samples at the last two distances changed by 3.2% and 2.5% respectively. At each distance no solid sample crossed that threshold between the receding route and the cold approach.

The [Golden Gryphon case](../Scripts/Verification/245-gryphon-hover-variations.json) uses the normal takeoff and a deterministic input to the variation selector. The two 2-second clips have weights 28672 and 4095. The client played 41/0 → 41/1 → 41/0 on the same actor. Four captures show both upper poses of the less frequent clip and the return to the first. The same choice logic runs for remote mounts in automation. The reference images lack a synchronized animation clock, so this confirms variation choice and timing only.

A second look at the Hyjal glow controls found that the head, shoulders and cloak shifted vertically by three to four pixels between idle frames. Across six comparisons in two builds the two background edges matched with zero displacement and at most 0.55 codes mean absolute error per channel. Correcting for the pose brought the scalp below 2.5 codes relative to the CPU glow pass. The absolute color difference against the original remains open.

The [phase-matched capture](../Scripts/Verification/IsolatedInteractions/hyjal-paired-skin-phase.json) uses the same stationary warrior. Run [Verify-HyjalGlow.py](../Scripts/Verification/Verify-HyjalGlow.py) with the directory containing the four PNGs and probe.json. On C148D85A92BF all four samples landed in Stand 0 at 748.10–748.61 ms. The scalp and both background edges needed zero displacement. At (641.5, 435.5) the player mesh contributed at 399 cm, ahead of the WMO at 1781 cm. The 11 material slots retained a room weight of 1 and area fill 0.78777. Comparing the final enabled image against a CPU replay of the disabled image gave scalp mean absolute RGB errors of 0.395, 0.395 and 0.630 codes. Both shoulders, the cloak and the three static controls stayed below 0.86 codes on each channel. These measurements isolate glow on the UE scene.

A second control used a fresh 12340 profile, the same warrior and the same camera. The addon captured six 1280 × 900 TGA images 2.667 s apart at 19:26 in Hyjal Summit, facing 2.53 radians, far clip 450. The recorded glow states were 1, 0, 0, 1, 1, 0. For the UE repeat, set both time steps and the expected clock to 1166 minutes. All observed material slots had room weight 1.

Against the median of the three original disabled images, UE's disabled image on 18046886CFF7 measured +19.07, +10.16, +20.26 codes on the scalp. The left shoulder differed by +16.01, +9.88, +19.38 and the right by +18.49, +7.59, +17.77. The floor differed by −0.68, −1.07, −0.85. The fixed scalp window's mean absolute RGB error against the CPU glow replay was 0.36, 0.46, 0.84. There is a color difference before glow. The original does not expose the active animation phase. The closest disabled silhouette is frame 02 and world edges still differ in position by up to 17 pixels vertically. Check projection and character lighting inputs separately before changing tint.

### WMO light on characters

Run [293](../Scripts/Verification/293-hyjal-lighting.json) with a disposable human warrior at the position specified by the scenario. Match the four-yard camera, Stand animation, 19:26 game time, 450-yard far clip and disabled glow. Keep the same character appearance and eleven slots for a direct comparison. The camera and pawn stay in WMO 4632, group 0.

The floor ray for unit lighting and the walkable surface serve different purposes. Two nearly coincident faces cover this point. Face 167 has MOPY flag 0x08 and supplies an interior hit. The build 12340 BSP ground rule selects face 32 with 0x24 from MOBR. The vertex weights are 108, 16 and 132 out of 256. Interpolating the original bytes before doubling produces RGB 10, 16, 30. The character shader also clamps vertex illumination before interpolating it across the triangle. Camera, support and minimap queries keep their ordinary floor trace.

On 1E6D681C6E4B, the portal snapshot identified face 32, the expected three bytes and the original physical floor, room color and outdoor weight. Compared with the three reference frames with glow disabled, the mean scalp difference fell from (+19.25, +10.29, +20.41) on CE632DDB401C to (−1.76, −2.67, −4.47). Changing only the interpolation and material, with the old face, gave (+13.57, +5.39, +15.29). The final left and right shoulder differences were (−1.67, −2.90, −4.31) and (−2.47, −4.39, −6.67). The remaining difference needs matched normals, pose and texture samples. The original screenshots lack an exact timestamp for the idle animation.

### Pose and texture controls

With glow off, the P13c color pass reports a Stand phase of 753.396 ms.
The albedo pass at the same camera is at 751.084 ms. Projecting the
HumanMale mesh, weighting its bone normals and sampling the skin atlas
at the resulting UVs reproduces the mean Unreal RGB in seven 7×7
patches to within 1.14 levels on the scalp and shoulders and 1.51 on
the arms. At those same UVs the 256² authored mip sample differs from
the Unreal albedo prediction by at most 1.10 levels. The original's
actual UV and filtering footprint are unknown.

To compare the three original frames without glow, fit four idle clips
to alternating silhouette samples and reserve the other half for
validation. Transfer each interior sample by triangle and barycentric
coordinates, then subtract the predicted lighting change from the
normal. The best estimates for the three original silhouettes have
scale factors 1.029, 1.021 and 1.047 relative to Unreal. The held-out
90th-percentile contour errors are 2.33, 2.19 and 1.17 pixels. A control
fit to the Unreal image itself gives 0.63 pixels, yet shifts mean blue
by 4.39 levels on the scalp and 3.05 on the right shoulder. Using the
recorded phase and projection on that image instead gives zero.

The original minus Unreal red residual after pose correction ranges
from −1.63 to +1.63 on the scalp and −2.09 to −1.98 on the right
shoulder. The right shoulder result varies with clip choice and the
scalp changes sign across frames. Keep the existing tint until the
pose and light response can be measured independently.

### Character ambient response

In a second local 12340 control the warrior remained in Hyjal, facing
2.53 radians at 20:41 with glow off. Six lossless frames sampled
`characterAmbient` at 0.0001, 0.9, 0.6, 0.6, 0.9 and 0.0001. Choose the
two best held-out contours before examining interior color. Frames 02
and 04 both fit Stand variation 2, at 240 and 225 ms with 90th-percentile
contour errors of 1.32 and 1.17 pixels. For each 7×7 sample subtract
the estimated change due to the normal. Compare the increase from 0.6
to 0.9 with 0.6 times the room floor RGB (10, 16, 30) multiplied by
the local atlas sample divided by 255.

| Area | Measured RGB increase | Expected RGB increase |
| --- | --- | --- |
| Scalp | 5.42, 7.39, 10.91 | 5.79, 7.91, 11.60 |
| Left shoulder | 6.11, 8.62, 13.08 | 5.86, 8.16, 12.28 |
| Right shoulder | 6.10, 8.98, 13.66 | 5.87, 8.19, 12.34 |

The response of these patches is consistent with the room floor.
The two lowest-setting frames have contour errors above 38 pixels.
Even the two 0.9 shots differ by 8.07 blue levels at the scalp after
pose correction. Do not use this sweep to infer an absolute tint or
to combine the evening captures with the earlier 19:26 control.

### Gryphon wing contours

[290](../Scripts/Verification/290-gryphon-phase-review.json) exercises two variations of animation 41 on the same Golden Gryphon and returns to variation 0. Use a disposable level 80 GM character. Pass the player's local build 12340 `Gryphon_Mount.m2` and the completed probe to [Verify-GryphonPose.py](../Scripts/Verification/Verify-GryphonPose.py) with `--m2 FILE --probe probe.json --seeded`. The checker reads the animation tracks independently of Unreal and compares eight observed bone positions and the clip phase. Keep both engine frame numbers. A screenshot callback alone cannot establish which pose reached the render thread.

On Development 2477AFE0DEA0, the observed clips and times were 41/0 at 575 ms, 41/1 at 581 and 1559 ms, then 41/0 at 576 ms. A separate projection of the 12340 M2 vertices through the SKIN indices and cutout mask matched the visible upper wing contour to 1.12 px mean error over 21 unambiguous sections, with a maximum of 5.5 px. Seven ambiguous sections were excluded. Swapping the variation at the same time raised the per-frame means to 39–131 px. The old reference JPEG has no known animation timestamp.

### Outland sky models

[291](../Scripts/Verification/291-sky-probe.json) is a performance scene route for Development builds. Set the viewport to 1280 × 900 in SDR with anti-aliasing, dynamic resolution, motion blur and bloom disabled and screen percentage 100. Use the same settings for each capture. Run once without extra flags for the fallback, once with `-WowSkyM2Probe` for the fixed-phase reference and once with `-WowSkyM2Probe -WowSkyM2ProbeContinuous` for the moving view. The optional switches `-WowSkyM2ProbeOnly=7` and `-WowSkyM2ProbeOnly=10` isolate the two models. [292](../Scripts/Verification/292-sky-empty.json) covers a view without those layers.

The reference path uses a small center sample to validate a settled capture. `-WowSkyM2ProbeAsync` queues that check on the GPU. The continuous experiment submits a capture before the main view without a CPU readback. `-WowSkyM2ProbeAnimate` advances the model clock only in this mode. Keep it off for a pose comparison. The normal renderer stays on the existing sky.

1. Run [Verify-SkyMotion.py](../Scripts/Verification/Verify-SkyMotion.py) with `MOVING --write-stop-spec stops.json`. Render the generated route into a fresh directory with the same continuous flags and phase. Use the actual motion samples of this run, as interpolation times vary.
2. Run the same script with `MOVING --legacy FALLBACK --old-static FIXED --stops STOPS --stop-spec stops.json --expect-pass`. Each argument in capitals is a capture directory. The controls compare a frozen start, the prior sample, shifted viewing angles and missing models.

On 1E6D681C6E4B, the two moving views and the first frame at the end of the turn matched their static controls. Mean maximum-channel errors at 9,234 sky points were 0.340, 0.353 and 0.288 codes. In the older readback path, all three images showed the fallback. In the overlap, Netherstorm (41 batches) and Hellfire (34 batches) have weights 0.198665 and 0.808653. The background differs between capture modes here. Verify the base layer, ordinary gameplay settings, occlusion and frame cost before enabling these models by default.

[294](../Scripts/Verification/294-outland-live-camera.json) uses the normal player camera in a disposable GM session with the same display settings. In the continuous mode on 1E6D681C6E4B, the 83 steps included walking on the Hellfire terrain, right-dragging, hovering over the two-layer overlap, then leaving and re-entering Outland. Four mouse input samples rotated the camera by 3.15 or 3.85 degrees. The log showed capture release on map 0 and resubmission on map 530. The fixed-phase images cover a moving camera. They cannot establish GPU frame ownership under temporal upscaling.

### First capture of the base sky

On the original stopped overlap view, sky model 10 alone produced RGB
20, 3, 16 at the center of the test patch. The same background with models
off was 168, 161, 166. Register the copy material with its transform before
the first capture, even when the initial diagnostic frame only displays the
model layers. Enable the base on the subsequent request.

On 87047F3BA4CD, with model weights 0.198665 and 0.808653, the 9×9 patch starting
at (466, 86) in void-overlap.png differed between the settled and continuous
modes by 0.42 codes on average and at most one code. The earlier
maximum was 42. Compare the maximum absolute RGB channel error of each
pixel at 1280×900 and phase zero. Use [Verify-BaseSky.ps1](../Scripts/Verification/Verify-BaseSky.ps1) with
four reference directories (off, only-10, mixed, continuous) and the
three candidate directories (only-10, mixed, continuous). The only-10
control and the unchanged
continuous view distinguish a restored background from simply dimming both
paths. The same build passed the 83 steps of [294](../Scripts/Verification/294-outland-live-camera.json)
in continuous mode. Both map transitions released or restored the expected
sky. Keep the renderer opt-in until ordinary temporal sampling, different
resolutions, streaming and the frame budget have been measured.

### Sky viewport transitions

On BC2A2B9A5035 compare three D3D12 runs at 100% in SDR with AA,
bloom and dynamic resolution off. Use the same view as the overlap
control, then resize the same game window from 1280×900 to 1024×720,
turn in Hellfire, return to the same overlap at 1280×900, then leave
map 530 for Westfall and return. Check the actual PNG dimensions and
the viewport state before comparing. The first attempt with synchronous
per-object log flushing lagged the actual size changes and was discarded.

In separate fixed and continuous runs the smaller viewport took the
ordinary rendering path. For a 9×9 patch centered at (376, 72) the
maximum RGB channel difference against the small control was one code.
At (470, 90) on return, the mean maximum channel difference from the
original full-size control with models off exceeded 96 codes. Comparing
each mode to its own pre-resize image gave 0.40 and 0.41 codes and a
maximum of one. The map change released and restored the capture. These
observations verify fallback and restoration at two window sizes. They
do not establish general support for resized M2 rendering or a GPU cost.

On D2260CE40B67 the same full-size view with TSR (AA 4, SDR, 100%)
kept the ordinary sky even with continuous model capture requested.
The client logged no M2 submissions and stayed on the view settings
guard at the settled overlap and both samples of the Hellfire turn.
Against the control without the probe, the settled 9×9 patch differed
by 0.27 codes on average and at most one code in any channel. The turn
was sampled at slightly different times in each run. This checks the
fallback only. M2 with temporal history still needs separate validation.

### Streaming between the overlap and Hellfire

On D2260CE40B67 fly from (1450, 2400, 300) to (−213, 3958.5, 120)
over four seconds within one map 530 step. Compare continuous capture to
an ordinary run at the same settings (1280×900, D3D12 SDR, AA 0, 100%).
The last submission before streaming was ticket 868 on frame 2036.
Frame 2037 retained that ticket and switched to the ordinary sky for
4.203 seconds. The fourth of 16 motion images was requested on frame
2075 and written within that interval. At its exact replay pose the
1290 sky samples differed by at most one code per channel. Ticket 869
restored the full Hellfire layer on frame 2739. Against the ordinary
view, the settled samples now differed by 153.66 codes on average.

The settled GPU median was 1.139 ms with capture and 0.644 ms without
(286 and 294 samples). Wall time medians were 2.37 and 1.78 ms. This
single pair measures the probe under these conditions only. The visible
switch during loading, other sizes, temporal history and repeated timing
controls remain open. The probe stays off by default.

### Local geometry during flight

Run [445](../Scripts/Verification/445-outland-loading-flight.json)
in the same scene probe with continuous M2 capture and with the ordinary
sky. Freeze the model phase at 0 and replay motion image 4 at its exact
camera pose. Keep 1280×900, D3D12 SDR, AA 0 and screen percentage 100.

With 6E2DA381BF53, the global streaming queue prevented all submissions
for 692 frames with pending work. The ordinary sky lasted 3.552 seconds.
With A2D7EADABAEC, the probe checks the camera tile and its neighbors,
nearby building bounds and actual collision readiness. It checks the
current roof and WMO floor even without camera motion. Failed building
starts yield to other eligible placements before a retry.

| Run | Submissions in frames with pending work | Motion image 4 difference | Settled GPU median on / off |
| --- | ---: | ---: | ---: |
| First | 1,461 / 1,645 | 155.06 | 1.093 / 0.611 ms |
| Second | 1,405 / 1,610 | 155.06 | 1.124 / 0.628 ms |

The difference is the mean maximum absolute channel difference across
1,290 sky pixels against the ordinary replay. The previous result was
0.25. Neither flight switched because of queued loading. Samples 10–13
still show an unsupported sky layer for 0.936 and 0.938 seconds.
The next sample is inside the rock, accounting for a further 0.302 and
0.303 seconds of covered camera time. Keep that protection in place.

The live [294](../Scripts/Verification/294-outland-live-camera.json)
rerun covered 83 steps and 251 submissions, including a ground walk,
mouse rotations, a two-layer overlap, map exit and return. The probe
is optional and these measurements use a fixed resolution and phase.

### Outdoor minimap tile names

The build 12340 index contains 7,534 outdoor keys in 63 directories.
Padding both coordinates to two digits fixes lookup of 381 distinct keys
in five directories. Check 455 stands on Quel’Danas in map44_07. Compare
the same inner annulus of 9,940 pixels at zoom 0, 3 and 5. The old client
had 22, 23 and 0 pixels above 18 on any RGB channel. The corrected view
has 9,940 at each zoom. Check 456 crosses from map45_09 to map45_10.

The dark center high above the void in check 294 is present in the two
source BLP files. At the same zoom the shore appears toward the bottom
of that view. No replacement texture is needed there.

### Forest sky in the Hellfire crossing

The opt-in continuous M2 probe now draws all 16 batches of
`BladesedgeForestSkyBox.m2` at pose zero. Repeat check 445 twice, pairing
each run with the ordinary sky at the same camera. Sample 10 blends layers
7 and 14, then 11–13 show layer 14 alone. The layer is submitted again
every frame through the transition. Sample 14 is correctly obscured by
geometry. A later wait for nearby models affected samples 15–16 in one run
(0.655 and 0.000 seconds in these two runs). Layer 7 resumes on the
other side. The ordinary client still uses its default sky.

### Minimap zoom on a fresh character

The outdoor and indoor defaults in build 12340 are both 3. Check 455
now records the initial view at 3 and then explicitly selects 0 and 5.
All 9,940 pixels in the sample remain above the brightness threshold
at each of those levels and on both sides of the row boundary in 456.

Check 459 walks into and out of the Lion's Pride Inn. Use the stock
zoom buttons to set indoor zoom to 5 and outdoor zoom to 0. Both
settings survive another crossing, ReloadUI and a separate client
login with the same character. The editor checks a different character
without saved values and switches zoom twice within the normal map
refresh interval. A zoom change must redraw the map immediately.

### Collision bounds during the sky transition

In the optional sky probe, a pending outdoor prop with known collision
bounds can only delay the sky when it can intersect the eye column.
The editor tests cover off-axis and overhead placements, missing data
and the arrival of real collision under a stationary camera. Unknown
geometry still blocks the probe.

In two replays of 445, samples 10–13 retained the forest blend and
sample 14 remained inside the rock. The first replay waited for props
on sample 15 and recovered on 16. The second waited through 16 before
recovering. Total waits were 205 and 610 ms. These timings do not
establish an improvement over the previous two runs. Identify the
remaining model and measure the cost of scanning tile components
before considering any change to the default sky.

### Player flight without a mount

In check 463, use the same equipped human character on the Terrace of
Light, in the air above it and on landing. Flight permission alone keeps
Stand (0) and Run (5). Actual unmounted flight selects SwimIdle (41)
for hovering and pure ascent or descent. Horizontal input selects 42
forward, 43 left, 44 right and 45 backward. The probe checks the playing
M2 clip at each step, the displacement when moving and the stationary
position on release. The eleven pictures include hovering, all four
directions, a fall after revocation and the landing. The weapon stays
equipped. Both permission changes receive an acknowledgement, and the
dry flight sends no start or stop swimming packets.

The editor covers local and remote playback and models with incomplete
clip lists. A valid AnimationData fallback wins. A missing row or cycle
can fall back to Stand or, if that too is absent, the reference pose.
The live controls use swimming in Crystal Lake (69) and the mounted
flight route (83). Remote players in a second client and other model
forms still need live comparison.

### First login and camera return

The default disposable player has already seen the introduction.
`qaFirstLoginCinematic` opts a newly created, offline character into
the normal first-login exchange once. The runner verifies ownership
and the server's first-login flag before changing the cinematic field.
A second session uses the state saved by the realm.

The client retains the server's sequence ID through login verification.
It loads CinematicSequences, CinematicCamera and the referenced camera
model from the current data archives. The camera moves independently of
the player. Terrain streaming follows the shot and retains the player's
nearby tiles. A request can contain up to eight cameras. Each camera
that starts sends one empty 00FB. Completion or a skip sends one empty
00FC for the active request. A replaced request, a transfer to a new
world or disconnect cannot complete the next request.

Run the following checks on an isolated realm with sound enabled.

* [Human, Escape and re-entry](../Scripts/Verification/467-first-login-skip.json)
  checks movement input during the shot, then after the skip. Check the yellow quest marker on Deputy Willem before
  the first step. The second
  login must show the normal HUD without any 00FA, 00FB or 00FC.
* [Human, full flight](../Scripts/Verification/468-first-login-complete.json)
  follows sequence 81 and camera 142 for 87.467 seconds. Inspect the opening,
  the road, the approach to Northshire and the restored character view.
* [Forsaken, repeated stop](../Scripts/Verification/469-first-login-stop-lua.json)
  uses sequence 2 and camera 2. Two calls to `StopCinematic()` during the
  same frame must produce one stop event and one completion.
* [Trade during the introduction](../Scripts/Verification/470-first-login-trade.json)
  checks one silent 0118 reply during the shot. After the skip, the same
  partner can open trade. Cancel the empty deal through the visible button.

`wait_cinematic` checks the viewport camera cache against the active view
target and the terrain streaming focus. It records camera position, angles,
field of view, time, local player position and audio bytes. The editor test
`WowUnreal.Cinematic.OriginalTracks` compares the human and orc tracks with
points calculated from the original camera keys and table origins.
It also checks missing and damaged assets. The realm uses the active camera
for visibility. Defer the questgiver status query until control returns,
then request the local list immediately even if the previous polling
interval has yet to expire.

On Windows Development 5E132981D7BB, the full shot ended at 87.470 s.
The earlier run made 40 status queries between the camera start and
completion. The repeat made zero during the shot. Both human runs
showed status 8 and the yellow marker before moving. At nine samples
across the four checks the maximum position difference from a separate
evaluation of the 12340 data was 0.0018 yards. The check used the recorded
elapsed time, the viewport aspect ratio and the original camera formulas.
Screen sizes were 1280 × 900, 1280 × 720 and 1024 × 768. These races each
use one camera. A live transition between two tracks remains untested.

## Live interface and movement checks

Use disposable characters as described in [Interface verification](InterfaceVerification.md). On Windows Development A7A5EA3F8D1B, the following live checks used a separate realm with sound disabled.

* [Teleport and flight removal](../Scripts/Verification/IsolatedInteractions/near-teleport-flight-revoke.json) reproduced a fall below Shattrath while the WMO loaded. The previous run died at the destination. Preserve the existing five-second support check across stationary flight and an immediate flight revoke. Keep movement possible in flight and release the guard on displacement. On the fixed run the client answered counter 5 with 0x0345 and flags 0 at Z = −12.43. Local support arrived 3.046 s after the transfer. Repeating three yards above the loaded surface gave flags 0x1000 at Z = −9.43 and an ordinary landing.
* [Camera input](../Scripts/Verification/IsolatedInteractions/camera-live-input.json) checked mouseInvertPitch at zero pitch. The same 45-unit vertical input produced +7.875° and −7.875°. The cameraDistanceMaxFactor slider range 1–2 limits normal zoom to 15–30 yards. Raising the cap preserves the view until wheel input. Lowering the cap pulls the camera in. A seat with its own zoom still uses its own limits.
* [Water collision](../Scripts/Verification/IsolatedInteractions/camera-live-water.json) toggled cameraWaterCollision at a fixed 15° pitch. Actual zoom was 0.722 → 5.55 → 0.722 yards. The requested arm stayed at 5.55 yards. With the crossing check disabled, a 1° endpoint still kept clearance from the surface. Looking back up restored full zoom.
* For blockTrades use two temporary clients in reach, starting with empty trade slots. Invite the same recipient three times, changing the recipient setting 0 → 1 → 0. The recipient replied 0x0117 → 0x0118 → 0x0117. The two open windows were canceled. Both inventories and balances stayed unchanged. The setting affects incoming proposals. A crossed request also gets a busy response. Duplicate and crossed proposals have separate automation coverage.
* [Action bar pages](../Scripts/Verification/action-bar-pages.json) use stock ActionButton.lua and MainMenuBar.lua in the offline warrior HUD. Click the upper arrow, press Shift+6, select page 2 in Lua, reload the UI and click the lower arrow. Check both the page text and slot indices 1 → 13 → 61 → 13 → 1. After reload an empty slot is hidden when showgrid is zero. FrameXML reads page 2 even though the button is hidden. Character reset clears the selected page. The live API inventory now reports 294 global names without a function at HUD load, down from 295. Method coverage is unchanged.
