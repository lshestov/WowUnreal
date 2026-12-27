# Hyjal Summit, interior lighting and audio output

Windows Development, UE 5.7.4. The comparison uses a disposable level 80 warrior on an isolated realm and the enUS 12340 data installed on the test machine.

## Cave entrance

Run [hyjal-default-light](../Scripts/Verification/IsolatedInteractions/hyjal-default-light.json) with a fresh profile. Travel from the Valiance Keep porch to the destination of area trigger 4319 on map 534, then return to map 571. Expect 97, 1 and 97 light zones. At the entrance check WMO 4632, group 0, near 4259.61, −4233.77, 868.20. Compare the settled 12340 shot at 08:26, farclip 450, heading 2.53 radians, pitch −9°, four-yard camera arm and 1280 × 900. The first 12340 frame after transfer still has a transient tint.

The sand texture in both clients has broad bands. All 66 materials in this WMO use the single-texture diffuse shader. The visible triangle under the player uses vertices 17, 21 and 22 with negative UVs. The separate collision triangle uses 17, 20 and 19. Interpolating the latter agrees with the floor light probe within 0.00002 per channel. The packed MOCV bytes must reach the material without another sRGB conversion. The material combines the texture and light in display space before returning linear output. Authored mip levels and per-axis clamp flags are part of WMO texture selection. The regression test is `WowUnreal.Rendering.HyjalWmoSurface`.

Character materials now apply the room contribution to each unit, its equipment and its camera fade. An exterior character beside an interior character no longer shares a helper point light. Characters dropped from the nearby update list release their room weight. The world post-process preserves the authored shadow and highlight contrast. An isolated local-exposure toggle showed that the automatic contrast adjustment alone raised the near floor from about (10, 12, 17) to (18, 22, 28).

Average RGB over 9 × 9 pixels in the four-yard view, rounded to the nearest byte. The previous build used its default farclip 350. The near samples are in front of the start of fog in both configurations.

| Centre | 12340 | Previous client | Updated client |
| --- | --- | --- | --- |
| Floor (400, 500) | 9, 12, 17 | 60, 63, 64 | 10, 12, 17 |
| Head (641, 435) | 57, 82, 127 | 147, 149, 148 | 73, 83, 127 |
| Cloak (640, 546) | 36, 31, 29 | 111, 72, 47 | 48, 35, 36 |

The character still has excess red in this light. At equal farclip the wreck remains hazier and the blue lamp is dimmer in Unreal. A diagnostic run with fog disabled separated distant fog from the near lighting changes. Keep normal fog enabled for acceptance. Check lamp emission, fog blending and the intermediate portal weights independently. WMO shaders with several texture layers need their own references.

## Minimap

The original minimap alpha-tests the indoor tiles. A fully transparent texel in the last room used to cover the neighbouring floor. Project the BLP masks into the north-up minimap and exclude the arrow, border and uncertain boundary texels. Count only pixels where an opaque draw and an alpha-tested draw predict different floor coverage.

| Zoom | Previous client | Updated client |
| --- | --- | --- |
| 3, initial and settled | 0 / 595 | 595 / 595 |
| 0 | 0 / 1226 | 1226 / 1226 |
| 4 | No stable overlap | All 52 darker samples within two pixels of a tile edge |

At zoom 3 only one of 4,999 unpainted samples was bright before and after the change. The remaining black area is expected. Check `WowUnreal.Hud.MinimapWorldEntry` as well as a live threshold crossing at Valiance Keep.

## Light zone ordering

Scanning 715 Light.dbc rows found one qualifying pair with centres within a third of a yard. Outland lights 451 and 755 share a centre. Place the larger inner radius first, about 593 then 218 yards. This pair was already ordered in the installed table. Exercise reversed input and the distance boundary in automation as well.

## Windows audio output

Use [audio-output-device-native](../Scripts/Verification/audio-output-device-native.json) with a new UserDir, at least two active Windows playback endpoints and a playing world source. The tested machine reported five entries in 12340 and in the updated client, including the default alias. The old client reported one and lacked the restart function.

1. Check index zero, reject invalid indices and select the second physical output. Switch back to default. Check the actual mixer endpoint at each step. The same procedural sound must produce more PCM bytes after the new endpoint becomes active.
2. Request the alternate output again during logout. Verify one 004B request and one 004D response, then confirm the alternate endpoint on the character selection screen. World playback ends during this transition.
3. Reopen the same profile in a new process. Verify the saved endpoint without another selection and the 40% effects and 30% ambience settings. AudioOptionsPanels.lua defines a 0.1 step for both sliders. Compare device IDs privately. No device ID needs to appear in the report.

This checks routing, source progress and persistence. Measuring an audible gap, unplugging a device and changing the Windows default are separate tests.
