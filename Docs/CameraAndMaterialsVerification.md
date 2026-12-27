# Camera and world materials • Windows, 27 December 2026

## Default camera

Run [default-camera-profiles](../Scripts/Verification/IsolatedInteractions/default-camera-profiles.json) with a fresh profile and a disposable male human warrior on a test realm. It exercises movement inputs and the normal gameplay camera. The two clients used the same starting position, facing and 1280 × 900 viewport. The original 12340 recording used camera view 2 at 09:13, the Unreal run used 09:07. Use those shots for framing. Compare colour at a fixed time in the separate Hyjal run.

* View 2 starts 5.55 yards behind the pivot at −10°. Preserving a 54° vertical field gives 71.859° horizontal here and 84.342° at 16:9. Previously the defaults were 4 yards, −20° and 90° horizontal. Authored horizontal views retain their settings. The tram and Wyrmrest zoom surveys now set their original 4-yard starting view explicitly before any wheel input.
* For HumanMale, compare sequence 42 and 91 maximum Z to stand, then use the saddle position from attachment 0 on the Golden Gryphon (32235). The tests also exercise height clamps, missing data and synthetic `$CMA` / `$CFM` events. With the new profile the head and heels at Valiance Keep are within about two pixels of the reference. On the grounded gryphon the head moved from about row 320 to 445, against 453 in 12340.
* Compare the airborne frame separately. The original overview lacks altitude and phase markers. Use the [takeoff and hover sequence](#takeoff-and-hover) for measurements.
* Walk into Crystal Lake with W, keeping the initial pitch. The probe's scripted `walk` command would turn the camera to face the destination. That produced a submerged view even on the first revision with the corrected zoom. In third person, the original camera bounds the pivot relative to the water after smoothing the model height. A surfaced swimmer gets at least 2/9 yard clearance. On submersion the ceiling follows the surface minus 5/6 yard, with a 5/6 yard minimum. Deep water restores the model height. Check both sides of the threshold in `WowUnreal.Player.OutdoorSwimming`. The client route samples the transition during descent, then checks the submerged and resurfaced views.

The initial surface correction moved the head from about row 371 to 419 (12340 about 423). Surface, crossing, deep water and resurfacing gave pivots of 1.756, 0.977, 1.455 and about 1.75 yards respectively. Camera Z was 58.817 both before and after the dive, with the surface at 57.631. Separate checks cover first person, a missing liquid surface and returning to dry land.

## Takeoff and hover

Run [gryphon-takeoff](../Scripts/Verification/IsolatedInteractions/gryphon-takeoff.json) on the same disposable character at 1280 × 900. On the Terrace of Light, spell 32235 gives the server's 17.5 yards/s. In 12340 two position reports bracketing the hover both gave Z −3.6780, 8.7502 yards above the floor at −12.4282. The earlier Unreal run rose only 2.68 yards on a nominal half-second press.

Measure the interval between press and release in the client log, including the frames around the wait. Keep the game clock running. The three key intervals of 520, 504 and 494 ms produced rises of 9.128, 8.855 and 8.651 yards respectively. The short wait in the fixture accounts for dispatch time. Compare the rate with the server and use the exact half-second interval in the movement test. Releasing input must hold the new height while a change to forward movement immediately levels the trajectory.

The one-time launch (37, 667 ms) leads to hovering (41, variation 0, 2 s). The mounted rider stays in 91. The animation test covers an observer joining after takeoff and a moving mount entering 42. A remote actor uses the transmitted pitch. In 12340 only the active mover uses the smoothed matrix with an explicit diagonal angle.

The closest run held Z −3.7571 at all 20 samples. The first eight span the loop at quarter-second steps. The other twelve alternate strokes near the upper pose at 60 ms phase intervals on each stroke, offset by 30 ms between strokes. At screen columns 400 and 900, average the two vertical distances from the top of the saddle to the upper wing edge. Across the coarse series the ranges were −54 to +220 pixels in 12 reference frames and −54 to +183 in eight Unreal frames. With finer sampling Unreal reached +202. Manual edge selection is approximate (about 10 pixels), and the reference JPEGs have no clip timestamps. These observations establish a range of poses, not exact synchronization.

## Manual pitch at the waterline

Use [crystal-lake-camera](../Scripts/Verification/IsolatedInteractions/crystal-lake-camera.json) with a disposable GM. Let the third-person camera settle before reading each manual angle. The lake surface is at Z 57.6310. At +15° on the surface, the camera used to reach Z 56.4168 and enter the underwater filter. At −75° underwater it reached Z 58.103 and lost the filter while breath was still draining. The corrected camera reads 57.8533 and 57.4088 respectively. Returning to −10° restores the requested 5.55 yards, as does leaving the water.

The arm first accounts for walls and the existing exclusions. A liquid crossing backs the camera away by 1/9 yard along the arm. It then tries to maintain 2/9 yard of vertical clearance without sweeping through an obstacle. Check both land and shallow water with the editor test. First person skips the water correction. A seat excludes its own hull from solid collisions while retaining the water check.

The camera visits wet MH2O and MLIQ cells crossed by the arm. Physical triangles use the top-left to bottom-right diagonal, including a nonplanar WMO quad. The separate bilinear liquid query still classifies the camera's environment. The OutdoorSwimming test crosses 34 cm of water between two dry endpoints, checks the neighboring dry ray and repeats the wet ray from a seat. It also checks the position over a nonplanar MLIQ quad.

At [Crystal Lake](../Scripts/Verification/IsolatedInteractions/crystal-lake-vehicle.json) a temporary Demolisher at pitch 12 degrees gave 12.587 yards, with the camera at 57.853 and the water at 57.631. Restoring pitch gave the full 50 yards and leaving via the vehicle menu restored the saved 5.55-yard walking zoom.

At this pitch the old vehicle camera stayed 50.002 yards away and went under the lake to Z 50.248. The old route reached the water check but timed out there with liquid type 5. The corrected view stays above the surface with type 0.

### Sloped WMO and transition timing

[The Blackrock route](../Scripts/Verification/IsolatedInteractions/blackrock-sloped-wmo.json) places a temporary GM on an authored collision-only triangle under the visible floor. The stone wall crosses the frame here. This location is for the liquid test, not for judging the visual alignment of a walking character. With group 38, cell (12,45), yaw 67.5602 and pitch 16.9981, the physical diagonal predicts distance 4.917 and eye Z 171.414 yards. The prior client gave 5.402 and 171.275. The corrected client gave 4.916 and 171.412, with the full 5.55-yard arm restored at negative pitch.

Run the Crystal Lake walking route with `-WowTraceLiquidCamera`. Pass the log to [Verify-Waterline.py](../Scripts/Verification/Verify-Waterline.py). Each post-camera sample is compared with the MH2O height 57.631, independently of the fog state. In 589 samples on 190665C24429 both crossings fell between normal lighting ticks. Frames 3919 and 3920 changed from Z 58.792 to 57.409 with type 0 to 5 and waves off to on. Frames 4645 and 4646 went from 57.409 to 58.858 with both states reversed.

During descent the controller moves the pivot before the spring arm updates. Sample the pivot at `06a-crossing` and check for the shortened arm and underwater camera at `06a-below`. Requiring the settled camera position on the pivot sample alone timed out. Use [the screen effect checks](WorldGlowAndEmitters.md#liquid-and-intoxication) for the appearance of the water and the return to dry land.

## Interior fog and lamps

Use [hyjal-default-light](../Scripts/Verification/IsolatedInteractions/hyjal-default-light.json) with farclip 450 and 08:26. The local 12340 MapObj shader uses depth along the view direction. Its visibility is the clamped fraction of the fog range still ahead of the surface, raised to the fog exponent. The cave's single MFOG record does not replace the map band. For map 534 the measured bounds are 45.625 and 450 yards, with exponent 1.5.

The interior pass mixes colour in display space before bloom. It reads scene depth per pixel, so translucent surfaces over distant geometry and partially lit portal faces need additional comparisons. Outdoor and underwater views retain the existing height fog. At Valiance Keep the camera is inside the doorway behind a player standing outside. Rotate it to face the building from outside without moving the player and verify the pass is removed. The light-zone counts on transfer are 97 → 1 → 97.

Sample means over 9 × 9 pixels in the four-yard view, rounded to the nearest byte. The comparison uses the older release at 08:26 and the same map transfer. The earlier capture specified 81.7° while the current reference uses the horizontal angle derived from the viewport. The extra `02b-previous-fov` frame retains the older setting. The samples compare areas of the same materials, with some difference in projection.

| Region (x, y) | 12340 | Prior release | Current |
| --- | --- | --- | --- |
| Wreck (481, 214) | 58, 48, 39 | 63, 75, 72 | 58, 50, 39 |
| Wreck (517, 243) | 64, 51, 39 | 64, 74, 72 | 53, 45, 36 |
| Floor (400, 500) | 9, 12, 17 | 10, 12, 17 | 10, 12, 17 |
| Head (640, 435) | 56, 80, 124 | 71, 82, 125 | 73, 84, 128 |

The yellow lamp glass and the blue halo are visible. WMO M2 batches respect unlit materials, additive texture weights and the AlphaKey threshold of 224/255. The Kalidar lamp at roughly 118 yards now also starts its particle emitter. WMO props use their existing 150-yard loading radius. Standalone game objects retain 50 yards. The shared budget remains 16 visible candidates, closest first. A visible component need not have been rendered in the preceding frame. `WowUnreal.Lighting.WmoEmitterSelection` checks the boundary, hidden components and selection in reverse distance order. The blue lamp remains dimmer than the reference and the character still has excess red.

### AlphaKey at distance

The Kalidar casing uses nine BLP levels. Sampling only the first at a distance replaced small transparent gaps with opaque pixels, obscuring the source behind them. WMO AlphaKey passes now load the original mip chain and use trilinear filtering. Their mesh and texture cache entries are separate from regular placements. The editor test binds both variants in the same cache and checks that repeated placements reuse the correct mesh. The additive and opaque lamp passes retain their original texture policy.

In the 15 × 15 region around (1044,225) in `02-four`, the mean blue channel increased from 97.0 to 128.4. The number of pixels above 120 increased from 53 to 156. The second framing at (980,262) gave 102.2 to 130.4. The reference around (1074,210) is brighter at 201.7. The samples cover the centre of the lamp at one animation phase. In the approach sequence use W four times for 1.25 seconds each, keeping the same orientation. Compare the rope, light core and silhouette against the distant frame before returning through the gate.

## World material layers

Use 1280 × 900 in the packaged client. Run [Dalaran](../Scripts/Verification/Fixtures/dalaran-reflections.json) and [Forge of Souls](../Scripts/Verification/Fixtures/forge-of-souls-reflections.json) separately with WowPerformanceTestGameMode. Run [the Dalaran lighting cases](../Scripts/Verification/Fixtures/dalaran-lighting.json) with WowLightingTestGameMode, which now resumes streaming at the first camera position after selecting the map. The original lighting capture stalled without producing its first frame.

* Dalaran, opaque MapObjEnvMetal (5). Compare both mirror angles and coins in the vault. The reflected layer moves across the glass. Check a wall region outside the glass for unintended changes.
* Forge of Souls, opaque MapObjEnv (3). Compare the metal spike on the skull at normal and oblique angles. Use 11 × 11 windows at (704,448) and (680,452) in the high-alpha area, then (564,348) and (600,356) where the mask is zero. Keep the comparison on the nearby object because the distant fog changed.
* The original effects sample the second BLP using reflected view coordinates interpolated across the triangle. The first texture's alpha masks this contribution. Only the metal variant also tints it with the first texture's RGB. This does not implement other multilayer or translucent WMO effects.

Regenerate the corresponding cooked assets with `CreateIndoorFogMaterial.py`, `CreateWmoPropMaterial.py` and `CreateWorldLightingMaterial.py` under Scripts. The editor tests verify the bound BLPs and material parameters.
