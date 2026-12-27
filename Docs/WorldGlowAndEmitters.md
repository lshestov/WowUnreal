# World glow and placed M2 effects

Windows Development, 1280 × 900 SDR. Compared against the installed build from `9b1130d`, the project's 12340 data and the earlier 12340 entrance capture. The packaged game and editor were built from the same staged sources. Both SM5 and SM6 permutations cooked. All 509 editor tests passed without test warnings. Startup still reports four missing engine icon PNGs for VisionOS and Slate.

## Kalidar

The blue lamp in the Hyjal entrance has **zero point lights** in the M2. Turning off M2 lights on the old build barely changed the floor. Turning off translucency removed the halo and left the floor. The floor is a separate WMO surface in root 4632, group 4. In the affected shaders we doubled vertex colors and clamped them to a byte before multiplying by the surface texture. Preserve the prepared color, reconstruct the multiplier in the shader and keep probe sampling independent. On an intermediate build with post materials and translucency disabled the blue channel on the floor changed from 155.9 to 185.0. Sampling the source triangles and texture predicted 186.5. The control on the ship stayed within 0.1.

The two unlit additive layers on the lamp now face the viewer and use six scale keys over a 3267 ms global sequence. Only rigid root billboards with a supported scale track or no scale track take this path. Lighting changes preserve the instance start time. Unsupported skinning, inherited bones and unsupported animation retain their previous geometry. On the fixed camera, changing the phase from 350 to 1233 ms moved 361 of 870 pixels in the lamp region by more than two code values. No pixel exceeded that threshold on the 102-pixel floor control or the 1200-pixel control on the ship.

The unlit additive material computes the light increment in display space against opaque scene color. Each transparent layer reads the same opaque background. Overlap and depth fog can therefore differ from a sequential blend in 12340.

## SDR filter

The world filter uses a quarter-size box pass, two separable blur passes and a full-size composite. The strength comes from the blended LightParams value, quantized after interpolation. The fallback with no zone data is 127/255. Hyjal uses the map fallback record, yielding 165/255 on land, while the Valiance Keep gate uses 25/255. The camera chooses the liquid band and the player selects nearby light volumes. The filter replaces engine bloom when enabled in SDR. HDR retains the existing renderer path. See [liquid and intoxication checks](#liquid-and-intoxication) for the animated composite.

Use [hyjal-kalidar.json](../Scripts/Verification/Fixtures/hyjal-kalidar.json) as `-perfsteps` in `WowPerformanceTestGameMode`. Use the same view, time, fresh profile and `-WowWorldEmitterPhaseMs=350 -WowWorldEmitterSeed=500` on both runs. Add `-ExecCmds="r.BloomQuality 0"` to the off run. Keep scene quality, exposure and fog identical. Repeat with `-d3d11` and `-d3d12`.

```powershell
python Scripts/Verification/Verify-WorldGlow.py --self-test
python Scripts/Verification/Verify-WorldGlow.py off/entrance.png on/entrance.png --max-error 1
```

The check predicts the enabled pixels directly from the disabled image with an independent CPU implementation of the original filter. These are 8-bit values for 17 × 6 pixels at (920, 318).

| Renderer | Off RGB | Predicted RGB | Actual RGB | Mean absolute error per channel |
| --- | --- | --- | --- | --- |
| D3D12 | 105.75, 156.83, 171.98 | 128.69, 205.87, 231.70 | 128.88, 205.65, 231.70 | 0.41, 0.46, 0.59 |
| D3D11 | 105.66, 156.77, 171.83 | 128.66, 205.81, 231.83 | 128.99, 205.75, 231.81 | 0.57, 0.73, 0.49 |

The old enabled image fails this comparison with a mean blue error of 80.57. The same final-build comparison passed on the lamp, ship and two screen edges. Median GPU time on an RTX 5080 at the entrance was 1.49 ms on D3D12 with the effect both on and off, rounded to hundredths. The D3D11 sample was close to the frame cap. These short captures cannot establish an isolated GPU cost.

An additional D3D12 pair at 1279 × 899 exercised integer quarter dimensions with padded render targets. The largest mean absolute channel error across six areas including the last row and column was 0.56. The gameplay dive uses the default fog component. The filter now reads camera immersion even if no height fog component was created. That configuration still needs a separate image check.

## In-game comparison

Run [hyjal-default-light.json](../Scripts/Verification/IsolatedInteractions/hyjal-default-light.json) on an isolated test realm with a fresh profile. The 79-step run including logout recorded 97 → 1 → 97 light zones. The route switches `ffxGlow` from 1 to 0 and back with a fixed camera. The on-again floor at (1050, 256), size 23 × 7, was 122.84, 197.34, 218.54 against a prediction of 122.81, 197.57, 218.91. Animation continues during the live switch, so use the fixed-phase captures above to score the lamp itself.

The earlier 12340 JPEG and the UE captures have different projected sizes. The table uses corresponding landmark-relative areas in the entrance views. The previous UE column is the earlier matched gameplay capture, separate from the direct `9b1130d` controls above.

| Mean blue, 0–255 | Earlier UE | Current UE | 12340 |
| --- | ---: | ---: | ---: |
| Floor under lamp | 141.7 | 221.4 | 242.2 |
| Right halo | 144.0 | 179.8 | 242.2 |
| 15 × 15 core | 128.4 | 151.4 | 201.7 |

The floor is closer. The core remains too warm, and the halo is still weak. The live images have different phase, compression and camera framing. Use the fixed-phase test to distinguish a filter regression from a change in the lamp artwork or its animation.

## Liquid and intoxication

Use [crystal-lake-wave.json](../Scripts/Verification/Fixtures/crystal-lake-wave.json) with the same on/off procedure on D3D11 and D3D12 at 1280 × 900. Development captures can pin just the wave clock. Gameplay advances it each frame. The two axes cycle every 3174 and 2805 ms. The composite samples the scene and quarter-size blur at the same displacement (3 pixels and 0.75 texels respectively). A signed 128 × 128 lookup follows the cubic wave and bilinear interpolation in 12340.

```sh
python Scripts/Verification/Verify-WorldGlow.py off/lake0.png on/lake0.png --glow 1 --wave-time 0 --rect 735 594 66 79 --max-error 1
python Scripts/Verification/Verify-WorldGlow.py off/lake800.png on/lake800.png --glow 1 --wave-time 0.8 --rect 735 594 66 79 --max-error 1
```

Repeat on rectangles (371, 508, 51, 60) and (478, 445, 38, 38). All twelve comparisons with the independent CPU implementation stayed below 0.29 mean absolute error per channel on the 0–255 scale. Omitting `--wave-time` and keeping `--blur 0.329411765` gave mean RGB errors of 2.30–6.04. Substituting the other phase gave 3.17–6.91. These figures measure the filter on the same input image. They do not measure differences in scene geometry or lighting between clients.

The [lake route](../Scripts/Verification/IsolatedInteractions/crystal-lake-camera.json) needs a disposable GM. Use a fresh profile and restore or discard the character even if interrupted. The local player's drink byte and signed fake inebriation field compete by maximum. Spell 65607 supplies 60 and keeps the blur byte at 153 through a drink level of 25. Removing it exposes 63. A drink level of 80 selects 204. Immersion sets a minimum of 84, even when sober. Surfacing clears the wave. Check the effect disabled and restored with `ffxGlow` on both sides of the surface.

On the tree at (565, 140, 174, 157), comparing `05-blur-off` to `05-clear`, `05-goggles` and `05-blur` with glow 165/255 and blur 0, 0.6 and 0.8 gave mean RGB errors of 0.36, 0.30 and 0.28. The other two blur settings scored worse in every case. The reeds move between captures. Keep the HUD and player out of the reference area.

## Ghost vision and spell effects

The 12340 world frame selects the most recent occupied aura slot with effect 260, then checks the ghost flag outside arenas and the private invisibility bit. The light index selects a parameter in the map's global light row. Audio and lighting can change even when a graphics filter is disabled. See [the world frame](../../wowdecomp/WoW/Source/Ui/WorldFrame.cpp#L1303) and `ScreenEffect.dbc`.

Use [Crystal Lake](../Scripts/Verification/IsolatedInteractions/crystal-lake-screen-effects.json) and [release spirit](../Scripts/Verification/IsolatedInteractions/elwynn-spirit-release.json) on an isolated GM. At the lake, effect 82 changes the light slot to 4, ambience from 35 to 462 and zone music from 1 to 36. Effect 221 takes priority and removing it restores 82. Invisibility selects 81. Effect 141 uses ambience 472 and music 449 without a graphics filter. After releasing an actual corpse the sequence is 0, 1, 0 across death, release and revival. The death toggle preserves slot 4 during ghost vision.

With zone glow 165/255, compare the stationary tree using `Verify-WorldGlow.py ghost-light.png ghost-without-glow.png --death --rect 565 140 174 157 --max-error 1`. The two frames have the same light and ordinary glow disabled. Mean absolute errors on the three channels were 0.30, 0.41 and 0.43. Omitting the boost raised each error above 18. The Netherworld blur and animated mist use approximations. The checks cover mode selection, visible motion and recovery. They do not establish an exact pixel match for these two filters.

Repeat [the waterline route](../Scripts/Verification/IsolatedInteractions/crystal-lake-camera.json) with `-WowDisableHeightFog` in a development client and require `heightFog: false` on each `inspect_fog` step. Both runs completed 117 steps, including wave activation, manual pitch from either side of the waterline and recovery. The height fog component is optional for the post-process filter.

### Netherworld fog

[251](../Scripts/Verification/251-nether-ffx.json) applies 42786 at Crystal Lake. The original effect samples the master FFX preference at application. Disabling only the individual filter retains white fog, while applying the aura with master FFX off uses 76, 76, 99. Switching preferences mid-aura retains that choice. Verify pause and resume without resetting the animation, then remove the aura and run [Verify-NetherFog.py](../Scripts/Verification/Verify-NetherFog.py) on probe.json. On C148D85A92BF the effect clock resumed at 0.821 s after a sample at 0.800 s before the pause. The zone recovered RGB 85, 122, 127 and a 45.45–350 yard interval. Matching the original animated blur and history remains open.

### Mist and Netherworld animation clocks

The blend time for each application advances only while the material is drawing the selected filter. Replacing the aura restarts that blend. Netherworld has a separate motion phase which persists across applications. A world clock measured from the first draw used to count time spent with mist disabled. Reusing the blend time for both Netherworld inputs also restarted the moving texture.

Run [289](../Scripts/Verification/289-screen-effect-clocks.json) on a disposable character at Crystal Lake. Check the completed capture with [Verify-ScreenEffectClocks.py](../Scripts/Verification/Verify-ScreenEffectClocks.py) using `--probe probe.json --negative-control`. The control deliberately substitutes a restarted Netherworld phase in memory and must fail only the continuity assertion. The checks cover filter toggles, an interrupted blend, reapplication and the return to zone lighting. The material still approximates the original spatial blur. A comparison of its animated history requires separate reference frames.

### HDR output

Run [the HDR camera check](../Scripts/Verification/IsolatedInteractions/crystal-lake-hdr.json) with `-hdr` and `"-ExecCmds=r.HDR.EnableHDROutput 1"` on a supported D3D12 display. The camera check requires a native HDR scene and a 10-bit or floating-point chain. The display probe logs the request and actual output separately. On this host the command-line flag by itself yielded request 0, scene format 0 and DXGI format 24. With the explicit request UE reported HDR scene format 3 (1000-nit ST 2084) and the same DXGI format 24. The 10-bit buffer alone cannot establish the transfer function.

The world filter now follows the viewport that displays the scene. The SDR composite is bypassed in HDR. Spell 51671 still selected effect 82, light slot 4, ambience 462 and music 36. Removing the aura restored normal lighting and zone sound. The saved 8-bit previews looked darker. These checks cover path selection and restoration, not panel luminance or HDR color matching.

## Moving units

`WowUnreal.Lighting.MovingUnitBudget` drives a possessed character and 64 nearby actors in a game world in the editor. It moves a subject with an equipped mesh from 1 to 91 yards and back, without crossing the 100-yard cutoff. Both room weight and interior ambient are released on eviction. Moving back reapplies fill. Loss of the viewpoint releases the subjects. Suspending and resuming streaming updates world post-processing before the next one-second actor scan. A crowded server transition is still unmeasured.

## Steam

Use [tram-pipe-variations.json](../Scripts/Verification/Fixtures/tram-pipe-variations.json) as the performance steps. Supply both `-WowWorldEmitterPhaseMs` and `-WowWorldEmitterSeed`. Read `WorldEmitterCaptureSource` in the Development log. The keys below are source sequence indices and local times in milliseconds.

| Seed | Model age | Pipe 02 | Pipe 03 | Pipe 04 |
| ---: | ---: | --- | --- | --- |
| 12340 | 6800 | 0 at 134 | 0 at 134 | 0 at 134 |
| 500 | 6800 | 0 at 134 | 1 at 3467 | 1 at 3467 |
| 500 | 9950 | 0 at 3284 | 0 at 17 | 1 at 6617 |

The base animation lasts 3333 ms. At creation and on completion, follow the linked Idle chain with weights 29491 and 3276 on a 15-bit roll. The unused value falls back to the head. The burst durations are 6600 and 6633 ms. Emission shifts between outlets. The particle total can rise or fall depending on the active curves. For Pipe 04 at 6800 ms it rose from 142 to 271. The 48-step gameplay run on the tram also reported 271 particles at local phase 3467.

The selection applies only to placed WMO props with a linked Idle variation. The game object pool shares the emitter implementation. Choosing Idle unconditionally there would hide the flying machine and battlefield banner effects. At phase 900 ms and seed 500 the live client reported sequence 0 for both. The Alliance banner had 4 emitters with 17 particles during the Outland leg of [default-camera-profiles.json](../Scripts/Verification/IsolatedInteractions/default-camera-profiles.json). The flying machine had 12 emitters with 131 particles at the [Valiance quay](../Scripts/Verification/IsolatedInteractions/kraken-valiance.json). The dock check covered spawning at that position, settling and logout. It did not repeat the boat trip. The camera run also covered mounted flight, a dive and the return to dry land.
