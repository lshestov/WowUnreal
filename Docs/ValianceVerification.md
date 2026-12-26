# Valiance Keep, the Kraken and the Deeprun Tram

The December 27 Windows pass used local 12340 data and two disposable level 80 warriors on an isolated realm. The final Development executable is `C493AE4558F0`. Gate samples, the door, first-person movement and ship checks used `8ADD1C8D3D67`. The two-phase tram comparison used `22A40D376FA2`. The last gameplay changes in `97233644FEFD` concerned Lua font assignment and default lighting for maps with no light records. The final rebuild updated the editor fixtures. The editor passed all 503 project tests with zero test warnings. Four PNG read warnings occurred during engine startup, before test execution.

## Gate lighting and camera

Run [the porch capture](../Scripts/Verification/IsolatedInteractions/valiance-gate-light.json) on a human male wearing cloak 1376. Compare the four-yard view with 12340 at minute 82 in a 1280 × 900 client area. The noon and return-to-night steps distinguish a bad time sample from an incorrect region. Walk back into the building and out again using the [threshold coordinates](../Scripts/Verification/162-minimap-valiance-keep.json).

The spherical lights alone leave the porch with the continent-wide profile 569. The camera lies inside the Borean Tundra contour for light 914, which selects profile 616. The client now evaluates all eleven Northrend contours in table order, with a 50-yard margin on each side. Local spheres apply afterwards. Sky, unit lighting, water and fog use the same selection. Tests cover a flight-height boundary crossing, Dragonblight, Sholazar, an overlap, local spheres and map changes.

Maps without any Light.dbc rows now receive record 1 when the map exists in Map.dbc. On an isolated GM character, the [map transfer](../Scripts/Verification/IsolatedInteractions/hyjal-default-light.json) uses the destination of area trigger 4319. Check LogWowSky for 97, 1, 97 zones on maps 571, 534 and 571 in order. The editor verifies the actual record ID and retains the unknown-map fallback. At the entrance the minimap switches to WMO 4632 group 0. Black areas on the map and soft ground detail remain after a second capture ten seconds later. Compare the indoor tiles and cave material with 12340 before treating this as a streaming issue.

The gate WMO root 5057 uses unified exterior lighting on group 003. A black vertex should contribute no extra colour there. Diffuse and opaque batches no longer use the default specular response. The adjacent interior keeps its ambient term. Server decorations of type GENERIC now use their display and authored collision geometry without inheriting a questgiver selection box. A Winter Veil tree is visible while event 2 is active.

The camera now pivots around attachment 17 on the local walking character. Its height uses the model scale and native collision limit. The earlier rotating socket offset put the head about 112 pixels too high. At the same probe angle and zoom the top of the head moved from row 309 to about 420 in Unreal, versus 421 in the original. This comparison uses an explicit probe angle. The full default camera profile and mounted, swimming and flying views remain separate checks.

Mean RGB values use 9 × 9 pixel patches. Coordinates in the second column are for the reference and final images. The old view used corresponding patches at (640,340), (638,446), (493,116) and (420,246).

| Surface | Centre | 12340 | Before | Final |
| --- | --- | --- | --- | --- |
| Head | 640,452 | 161 / 141 / 108 | 34 / 95 / 103 | 152 / 134 / 105 |
| Cloak | 638,553 | 168 / 97 / 54 | 42 / 76 / 61 | 169 / 99 / 58 |
| Wall | 493,136 | 67 / 71 / 70 | 95 / 90 / 88 | 62 / 66 / 64 |
| Arch | 420,260 | 82 / 81 / 74 | 113 / 101 / 94 | 72 / 71 / 65 |

The [door test](../Scripts/Verification/170-door-threshold-camera-recovery.json) measured 4.000 yards while open, 1.235 when closed and 4.000 after the door closed over the player. The player could step out and could not walk back through it. The [first-person test](../Scripts/Verification/172-first-person-visibility.json) reached zero by wheel input and restored the body and weapon at four yards. These two scenarios used the disposable player names in place of the usual Uiq prefix. Camera distance now uses the boom sweep pivot throughout the probe.

## Tram particles

Run the [cloak scenario](../Scripts/Verification/IsolatedInteractions/tram-cloak-fade-distances.json) at minute 86 with `-WowWorldEmitterPhaseMs=6000 -WowWorldEmitterSeed=12340`, then with phase 0, then repeat phase 6000. Both flags are required in Development. Each static world emitter advances in 16 ms steps, including any last partial step. The camera can still turn and change zoom. Unflagged sessions remain live. Separately, M2 sprites with the authoring flag 0x2 now draw back to front by view depth without reordering the simulation.

Both six-second runs produced 256 particles for the white instance portal and 170, 264 and 94 for pipes 04, 03 and 02. The control had zero. The half-yard and one-yard views retained a faint and a partial silhouette, respectively. First person hid the model. Before correcting emitter space, the four-yard view showed an orange arc and a pale overlay. In a 120 × 125 patch around the cloak, 13,099 pixels brightened by at least six average RGB levels on both runs while differing by less than six between them. The portal uses orange glow sprites and warm white dust. The pipes only emit white dust. A fixed phase separates the effect from the cloak fade. It does not synchronize the stock client's particles. The original four-yard captures lack this overlay.
In 12340 the emitter offset and velocity turn 90 degrees about model Z before the bone transform. The authored origin stays fixed. The portal has zero longitude. Its particle plane should span YZ instead of XZ, keeping the nearest particle at least 0.72 yards behind the camera in this view. Applying the transform removed the arc and cut the repeatably brightened pixel count from 13,099 to 5 at the same seed. The cloak sample starts at (580,440). Exclude the moving tram in the doorway from this comparison.

Sprite diameter inherits the transformed emitter X scale only for flag 0x20. The unflagged pipes used to draw at 59–69% of authored diameter. The tests include an unequal instance scale, animated bone scale, a nonzero origin, launch velocity and both flag states. The rare, stronger idle sequences of pipes 03 and 04 still need a separate check.

## Kraken at Valiance Keep

Use [boarding and return](../Scripts/Verification/IsolatedInteractions/kraken-valiance.json) and [boarding through departure](../Scripts/Verification/IsolatedInteractions/kraken-valiance-departure.json) with separate characters at stop 23501 on path 965. Both routes wait for entry 190536 to dock. The independent quay and ship geometry explains a misleading early check. The original target (3,13) in local coordinates can stop within the walking tolerance while the character still has a fixed support. The routes keep that survey and check attachment at (3.8,12.5), 0.614 yards from the nearest walkable quay face.

In 12340 the player used forward, strafe and backward keys across the angled edge. The deck position was approximately (6.011,4.231). On the return the final position was 0.053 yards from the start. The original capture ends before departure. The Unreal checks require one outbound 038D at each crossing, no jump and unchanged local position on the departing deck. The ship moved 26.209 yards while the local position changed by 0.00103 yards. The control build passed both routes, so this is new coverage of existing movement behavior.

## Font assignment

Run [localized-fonts-offline.json](../Scripts/Verification/IsolatedInteractions/localized-fonts-offline.json) with the offline HUD runner. All eighteen assertions passed, including clicks on a Russian item link adjacent to an icon and a spell link consisting entirely of an icon. The reference addon checked font assignment separately. Successful SetFont returned 1. A missing file returned nil and left face, size, flags and measured layout intact. At 1280 × 900 the failed request formerly changed the width from 279.704 to 577.191 UI units. It now remains 279.704. The 12340 run remained at 262.222 in its own UI grid. Detaching a font object clears its identity and preserves the applied values.

The enUS Friz Quadrata face lacks Cyrillic glyphs. Unreal keeps readable fallback glyphs where the original showed question marks. A label created from Lua without a template now reports (nil, 0, "") and no font object, matching the reference addon. Both SetText and SetFormattedText raise the name-specific error until the first valid assignment. The new tests failed five checks before this change. Editor fixtures that simulate XML labels now supply font templates. At 1024 × 768 the existing 60 size and 264 wrap cases stayed within 0.05 UI units of 12340 across scales 0.75, 1 and 1.25.
