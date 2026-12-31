# WoW 3.3.5 Unreal Engine Client — Implementation Plan

## Overview
Build a performant WoW 3.3.5a client in UE 5.7 that reads original MPQ data files, renders zones, supports the full native WoW UI (Lua + XML + addons), and connects to AzerothCore servers.

## Active queue after the December 12 audit

Use the [work and test plan](Docs/NextPass.md) for acceptance criteria and [Windows results](Docs/InteractionChecks.md) for evidence and outstanding cases.

- [x] **A1 · Session recovery.** Same-process reentry, normal logout and separate pet bar and portrait lifetime verified in 220 and 213. The December 13 follow-up also covers silent packet loss.
- [x] **A2 · Quest objects.** Restored questgivers and verified server acceptance of quest 176 from Wanted Poster 68. Rechecked 150 and 164.
- [x] **A3 · Dynamic macros.** Reproduced and fixed a stale icon when only pet combat changed. Verified stationary tooltip, slot notifications and pet removal in 212 and 218.
- [x] **B · Interaction and input.** Verified fishing loot, each of three flame credits, forwarded bindings and vehicle gauge focus. The two obstructed cave views were repaired in D.
- [x] **C · Control and protocol.** [Control, quest and packet results](Docs/ProtocolReadback.md) cover possession, summoned movement, red nest credit, seven indirect send paths and calendar reads.
- [x] **D · Rendering and compatibility.** [Windows checks and measurements](Docs/RenderingChecks.md) cover view distance, exposed surfaces in animated objects, portals, additive fog, tram minimaps, login audio, stock UI events and matched frame timing.

### December 13 follow-up

- [x] [Entry performance](Docs/EntryPerformance.md). Compare two launches at each revision on Windows. The mean time to control fell from 17.598 to 12.176 seconds. Report the first ordinary interval separately and retain its original start time.
- [x] [Server paths](Docs/ServerDirections.md). Classify the 101 outgoing and 76 incoming directions that needed review. Keep the historical sample and separate a code path from a request verified on the wire.
- [x] [Personal events](Docs/FollowupChecks.md). Confirm invitation cleanup before testing creation, invitation, acceptance and removal across two disposable accounts. Five sends and eight receive paths changed. 164 directions remain in the static review categories.
- [x] [Recovery, addons and paired actions](Docs/FollowupChecks.md). Exercise a silent authenticated loopback socket, original chat resizing, a foreign bobber and controller replacement through vehicle seat switches. Verify replacement of all three visible action textures in both directions. The coalesced field change is covered separately in Editor.
- [x] [Portal experiment](Docs/FollowupChecks.md). Compare the same camera and collision rays with and without selected static groups. Reject the current mask for production. It removes visible walls at Valiance Keep.

### December 13 guild and group interactions

See the [Windows results and replay conditions](Docs/IsolatedInteractions.md). The static review sample remains fixed at 893 directions. Four sends and two receives now have code paths and wire evidence. There are 158 directions left to review, 92 outgoing and 66 incoming.

- [x] Open a real guild vault, enforce view rights and finite allowances, show stacks and tooltips, clear the view on close and request a new list on reopening. Compare the same two tabs as a member and a leader.
- [x] Check both answers to a party-accept quest in two Windows clients. Verify the journal and database for each role. Check decline, accept and server timeout of a provisional raid bind.
- [x] Let a guest remove their own invitation. Confirm the owner retains the event until deleting it. Correct the shared tooltip placement that obscured part of the context menu.
- [x] Preserve the beginning of long unit names in the player, target and small focus frames at 1280 by 900. Keep full text available to Lua and restore short labels.

### December 13 calendar, vault, control and world entry

See the [Windows follow-up](Docs/IsolatedInteractions.md#december-13-follow-up-on-calendar-vault-and-creature-control) and [replay instructions](Scripts/Verification/IsolatedInteractions/README.md).

- [x] Save owner edits to personal events. Verify stale draft rejection, persistence across logins, Tentative, Declined and full cleanup. Exercise recovery after a rejected invitation in the client and a rejected edit in Editor.
- [x] Keep the guild vault open across changes to money, tab metadata, stacks and permissions. Verify that revocation removes hidden contents and that later slot deltas still arrive.
- [x] Switch control between the caster, Eye of Kilrogg, Dream Vision, the imp and two enslaved demons. Restore the command bar and dismiss the second demon from its portrait.
- [x] Verify background Slate button capture, the quest acceptance packet and both journals in two clients.
- [x] Enter Onyxia's Lair through trigger 2848. Fix placement on layered slopes, compare the entry and walk with the original geometry and server, and leave the instance without a permanent guest bind.

The fixed sample has 157 directions still under review, 91 outgoing and 66 incoming. The event update is a new player send observed on the wire. Four vault writes moved to QA-only and remain under review.

### December 13 guild logs, raid resets and camera fade

See the [Windows results](Docs/IsolatedInteractions.md#guild-logs-raid-resets-and-camera-fade) and [fixture details](Scripts/Verification/IsolatedInteractions/README.md#guild-vault-journals-and-item-links).

- [x] Read vault item and money journals with the correct title and balance. Check rights, cross-tab moves, an incompatible split, a partial transfer and merging the original stack. The fixture writer remains isolated.
- [x] Keep permanent enchants, socket positions, gem icons and random suffix bonuses through a guild item link and a stock chat click. Display charges when the vault supplies them. Fill missing set names without clicking the link a second time.
- [x] Extend and cancel a permanent Onyxia bind. Compare the calendar and raid panel with the database after relog. Preserve midnight across year boundaries.
- [x] Check the upper surface at two layered destinations with 36 samples. Fix the reverse side of the player's body showing through during camera fade and recheck both sites.

The two guild log directions, the extension request and the calendar lockout update all had live packet evidence. At that point 153 directions remained under review.

### December 13 follow-up on the disposable realm

- [x] [Guild bank interruption](Docs/IsolatedInteractions.md#guild-bank-interruption) after revocation, on an overdraw and on disconnect with both server outcomes. Reconciled inventory, money, journal and remaining allowance after re-entry.
- [x] [Weekly resets](Docs/IsolatedInteractions.md#weekly-raid-reset) with two open calendars and on restart. The extended Onyxia save survived for one more cycle. Both saves then expired. Eight Windows sessions matched the server.
- [x] [Hunter portrait menu](Docs/IsolatedInteractions.md#hunter-portrait-menu) now handles Rename and Abandon. Windows verified cancellation, invalid input, server confirmation, two new sessions and the untouched second pet.
- [x] [Remote player movement](Docs/IsolatedInteractions.md#remote-player-movement) after a corrected login position, while jumping, and at the end of a run. Confirmed the observer's actor height against movement relays on two clients.
- [x] [Four layered entry routes](Docs/IsolatedInteractions.md#layered-entry-checks) at Blackrock Mountain, Ahn'kahet and two elevations at Dalaran. Verified the WMO floor at 99 points and the submerged level in motion.

The [Windows results](Docs/IsolatedInteractions.md#verified-builds) cover 22 sessions. Rename, invalid-name feedback and abandonment account for three more directions in the fixed 893-direction sample. The 150 still under review include 87 outgoing and 63 incoming directions. Five of the 150 only have QA paths.

### December 26 follow-up

- [x] [Withdraw a guild stack](Docs/IsolatedInteractions.md#guild-bank-withdrawals) from the panel. Verify the visible slot, allowance, double clicks, full bags, merging, journal and both reconnect outcomes.
- [x] [Confirm paid NPC choices](Docs/IsolatedInteractions.md#paid-npc-choices) on Behsten. Check cancellation, insufficient funds, exact payment, the saved experience setting and another login.
- [x] [Position remote players before the first movement relay](Docs/IsolatedInteractions.md#height-before-the-first-movement-relay). Check natural delays of 16 to 30 seconds, a submerged observer on another floor, a valid saved height and a jump.
- [x] [Cross the Valiance Keep gate both ways](Docs/IsolatedInteractions.md#valiance-keep-in-both-directions) with ordinary visibility. Compare floor groups, camera rooms, collision and minimap.
- [x] [Separate the first viewport draw from streaming](Docs/IsolatedInteractions.md#first-viewport-draw) with a CPU trace and a 25-tile offline run.

[Windows results](Docs/IsolatedInteractions.md#installed-results) cover 21 sessions and 492 steps. Guild bank auto-store gives 03E9 a regular send path. Of the fixed 893 directions, 149 remain under review (86 outgoing, 63 incoming), including four with only QA paths.

### December 26 foreground and collision checks

- [x] [Verify foreground ownership](Docs/IsolatedInteractions.md#accepting-a-quest-in-the-foreground) before moving the cursor and while the NPC quest button holds capture. Check both players' saved quests.
- [x] [Restore UI scale](Docs/IsolatedInteractions.md#ui-scale-and-pet-names) across player and pet frames, input and detached overlays. Compare the long label with the original FrameXML and font. Check the Full Bags tutorial while starting the editor.
- [x] [Keep the cloak behind the nearer arm](Docs/IsolatedInteractions.md#close-camera-and-two-sided-equipment) during camera fade and retain both authored faces.
- [x] [Walk the Menethil ramp and swim below it](Docs/IsolatedInteractions.md#boarding-and-swimming-under-the-same-ramp). Preserve entry depth above a distant seabed. Check a bridge and two vertically separated Dalaran arrivals.
- [x] [Guard the visible vault stack](Docs/IsolatedInteractions.md#stale-and-concurrent-withdrawals) against a concurrent count change. Compare simultaneous requests, a held press across a refresh, a retry, scaled input and the original merged stack after a world restart.

### December 26 vault, chat and world entry

- [x] [Enable guild bank money deposits](Docs/IsolatedInteractions.md#a-deposit-from-the-guild-bank-window) and compare the member and observer journals with the committed transaction. Exercise cancel, insufficient funds, a full bank and retry. Hold a stale icon when the item changes but the count stays the same.
- [x] [Match automatic scaling and chat layout](Docs/IsolatedInteractions.md#scale-resolution-defaults-and-chat) at three heights, reset the Resolution panel and resize a moved chat window without changing scale. Check long pet labels and click a bank slot on the smaller panel.
- [x] [Keep remote players on global WMO floors](Docs/IsolatedInteractions.md#late-collision-in-deeprun-tram) before the first movement relay. Verify both orders of collision and character creation.

### December 26 guild bank controls

- [x] [Transfer stacks between the vault and bags](Docs/IsolatedInteractions.md#guild-bank-controls-and-inventory-refresh). Verify Shift selection, cancellation, Escape, partial merges, deposit permissions and soulbound refusal. Check the rendered bag count after an update that preserves the item GUID.
- [x] [Withdraw money through the stock dialog](Docs/IsolatedInteractions.md#guild-bank-controls-and-inventory-refresh). Compare limited, repair-only and unlimited ranks. Check the wallet ceiling, ledger and Enter for both directions.

### December 26 display controls

- [x] [Apply the resolution and window mode](Docs/IsolatedInteractions.md#display-modes-and-native-resize-controls), survive two reloads, retain the requested scale and lock the native Windows sizing border. Verify an external resize, Defaults and moved chat.

### December 26 close camera and ship approaches

- [x] [Reduce fine fade grain and check near-surface occlusion](Docs/IsolatedInteractions.md#close-camera-blending-and-additional-ramps). Check attachment, walking support and departure on the icebreaker stairs and the short night elf gangway.

### December 26 vault moves and session recovery

- [x] [Move items within and between tabs](Docs/IsolatedInteractions.md#guild-vault-moves-and-session-recovery). Check transfer rights, partial merges, equal-count replacements, delayed tooltip repaint and five classes of rejected deposits.
- [x] Verify an overlapping reward during withdrawal and interruption after sending each type of cash transfer. Confirm single writes and reentry in one process. Check unrelated wallet changes and reordered observations in Editor.

### December 26 guild bank administration

- [x] [Buy the six guild bank tabs, edit their names and icons and read, change or erase their notes](Docs/IsolatedInteractions.md#guild-bank-tab-administration-and-transfer-confirmation). Check leader, delegated editor and read-only access. Reopen the edited bank as a second character after a world restart.
- [x] Deposit backpack items with the right mouse button and transfer money with the cursor. Verify a partial stack plus an empty slot, a cancelled payment and an item that must remain in the bag.
- [x] Verify competing wallet expenses, loss before send and after a confirmed write, and a cross-tab selection interrupted by a second client's rank change. Check the visible state, packet counts, balances, stacks and journal after logout.

### December 26 guild bank persistence and display checks

- [x] [Verify the rebuilt guild bank](Docs/IsolatedInteractions.md#guild-bank-restart-and-concurrent-updates) on a separate realm. Spend 123 then 17 of 140 on an existing row. Restart only the world and check the zero allowance, unchanged balances and two journal entries.
- [x] Reopen a full backpack after merging a withdrawal, check the source GUID has gone and verify the remaining allowance. Reject a withdrawal if the item type changed while it was in flight. Unlock the slot on the fresh list and display one localized item error. Verify live note broadcasts against the receiving member's rights.
- [x] Settle complete money transfers before a subsequent click, including a fast deposit by Enter. Keep the write blocked if a required confirmation is missing.
- [x] [Compare pet names at three scales and verify desktop gamma](Docs/IsolatedInteractions.md#pet-names-and-display-settings). Test scaled cursor positions at two resolutions and compare windowed and fullscreen midtones. Record the 12340 defaults on the same adapter.

### December 26 text, pet power and presentation

- [x] [Compare FrameXML text at three scales](Docs/IsolatedInteractions.md#fontstring-measurements-and-wrapping). Check advances, shadows, bounds, reusing a label, forced breaks, large glyphs and six pet name samples against the same 12340 pixel grid.
- [x] [Verify pet resource updates](Docs/IsolatedInteractions.md#active-pet-power). Check the summoned imp's mana debit and every regeneration tick against the server. Cover maximum changes, duplicate packets and changing to focus and energy in the offline replay.
- [x] [Measure presentation on D3D12](Docs/PresentationVerification.md). Correlate actual SyncInterval and frame display timing with the viewport's swap chain. Check the three-buffer indicator, tooltip and saved preference after applying and cancelling changes.

### Next work

- [x] [Valiance Keep and the Deeprun Tram](Docs/ValianceVerification.md) — compare the exterior and character at the same clock minute, check the foot camera against 12340, and isolate the portal overlay from pipe steam at fixed particle phases. Verify a map with no Light.dbc rows and the return to Northrend.
- [x] [Kraken at stop 23501](Docs/ValianceVerification.md#kraken-at-valiance-keep) — cross the angled gangway in both clients. Verify one 038D per transition and the moving deck in Unreal. The original recording ends before departure.
- [x] [Font assignment and links](Docs/ValianceVerification.md#font-assignment) — check bare labels, failed font changes, detaching font objects, Cyrillic fallback and links containing inline textures.
- [x] [Hyjal Summit and Valiance Keep](Docs/HyjalVerification.md) — compare ground, room lighting and overlapping minimap tiles with 12340, including zoom 0, 3 and 4. Check ordering for coincident centres in Light.dbc, including Outland 451/755.
- [x] [Windows audio routing](Docs/HyjalVerification.md#windows-audio-output) — observe the active mixer and advancing world source on two endpoints. Check the logout transition and a new process using the same profile.
- [x] [Direct3D 11 and 12](Docs/PresentationVerification.md) — check the actual flip-chain count, disabled indicator, hover text, VSync, Defaults and addon preference on each backend.
- [x] [Default camera, mounts and swimming](Docs/CameraAndMaterialsVerification.md) — compare view 2 to 12340, test dry land, grounded gryphon, takeoff, surface, submersion and resurfacing. Verify first person, doors and explicit zoom sweeps.
- [x] [Indoor fog and lamp passes](Docs/CameraAndMaterialsVerification.md#interior-fog-and-lamps) — compare the wreck, lamp glass and additive layers in Hyjal. Move the camera across the Valiance Keep threshold without moving the player.
- [x] [WMO reflections](Docs/CameraAndMaterialsVerification.md#world-material-layers) — check MapObjEnv and MapObjEnvMetal on the Forge of Souls spike, Dalaran mirror and vault at multiple viewing angles.
- [x] [Exit after log close](Docs/ShutdownAndMaterialsVerification.md#shutdown-after-the-log-closes) — capture the shutdown stack, reproduce a first-frame access violation with XAudio2 and check device changes, logout and normal process exit.
- [x] [AlphaKey at distance](Docs/CameraAndMaterialsVerification.md#alphakey-at-distance) — preserve the authored mip chain for masked WMO props without changing ordinary meshes. Inspect the lamp core, ropes and fabric strips at four stops on the way to the wreck.
- [x] [Composite WMO surfaces](Docs/ShutdownAndMaterialsVerification.md#composite-wmo-surfaces) — compare shader 6 in the Forge of Souls against both source UV sets and check the number of UV channels on world objects, terrain and water.
- [x] [Kalidar halo measurement](Docs/ShutdownAndMaterialsVerification.md#remaining-light-comparison) — compare width, tint and light on the ground against the reference capture.
- [x] [Kalidar and world glow](Docs/WorldGlowAndEmitters.md#kalidar) — separate baked surface color, additive lamp geometry and local lights. Follow the zone's glow setting on SDR and compare the filter with a CPU reference.
- [x] [Moving unit lighting](Docs/WorldGlowAndEmitters.md#moving-units) — release room weight and local fill when a visible NPC leaves the 64-unit lighting budget, then restore it on re-entry.
- [x] [Room lighting](Docs/WorldAndControlChecks.md#additive-lamps-in-room-fog) — measure overlapping glows at fixed phases on D3D11 and D3D12 and check portal weights and live crowds in two cities.
- [x] [Moving masks](Docs/WorldAndControlChecks.md#moving-mask-checks) — sample ropes in Hyjal and the full shipwreck sail in motion. Separate two-sided rendering from distance culling.
- [x] [Prop visibility](Docs/WorldAndControlChecks.md#prop-distance-and-mount-animation) — distinguish large WMO geometry from local effects on cold and warm approaches and align the skin glow samples for pose.
- [x] [Upscaling control](Docs/WorldAndControlChecks.md#upscaling-control) — isolate the additive pixel loss at equal phases on both backends and repeat with a single sampling change.
- [x] [WMO light on characters](Docs/WorldAndControlChecks.md#wmo-light-on-characters) — separate the lighting and collision faces and check the clamped vertex light with glow disabled at 19:26.
- [x] [Check the room ambient response](Docs/WorldAndControlChecks.md#character-ambient-response) independently of the absolute tint in the original.
- [ ] Isolate the smaller residual at the shoulders and scalp using matched pose, atlas samples and normals.
- [x] [Underwater and intoxication effects](Docs/WorldGlowAndEmitters.md#liquid-and-intoxication) — verify two wave phases on D3D11 and D3D12, drink and aura priority, and recovery after surfacing and toggling the SDR filter.
- [x] [Ghost vision and spell effects](Docs/WorldGlowAndEmitters.md#ghost-vision-and-spell-effects) — check aura priority, death and revival, light and audio overrides, filter toggles and underwater output without a height fog component.
- [x] [HDR output](Docs/WorldGlowAndEmitters.md#hdr-output) — distinguish the active scene from a requested mode, verify the swap format and keep light and sound independent of the SDR composite.
- [x] [Scene color cost](Docs/WorldAndControlChecks.md#cost-of-reading-scene-color) — measure the copy and the enclosing GPU pass with 0–256 additional additive lamps.
- [x] [Netherworld fog](Docs/WorldGlowAndEmitters.md#netherworld-fog) — preserve the master FFX state at application, stop the animation clock while disabled and restore zone fog.
- [x] [Filter clocks](Docs/WorldGlowAndEmitters.md#mist-and-netherworld-animation-clocks) — pause mist while hidden, restart the blend and retain the Netherworld motion phase through reapplication.
- [ ] Compare the Netherworld and mist filters with the original's animated passes and check HDR appearance on a calibrated display.
- [x] [Flying mounts](Docs/CameraAndMaterialsVerification.md#takeoff-and-hover) — match the server ascent rate, play the takeoff once, measure stable hover and sample the upper and lower wing positions at similar altitude.
- [x] [Player flight without a mount](Docs/WorldAndControlChecks.md#player-flight-without-a-mount). Verify standing, running, hovering and directional clips, flight revocation, actual swimming and the mounted control.
- [ ] Compare unmounted flight from a second player's camera and check other character forms with different sets of M2 animations.
- [x] [Waterline camera](Docs/CameraAndMaterialsVerification.md#manual-pitch-at-the-waterline) — constrain the view on either side of the liquid during manual pitch, preserve solid obstacles and recover full zoom.
- [x] [Water between two dry endpoints and vehicle seats](Docs/CameraAndMaterialsVerification.md#manual-pitch-at-the-waterline) — trace the physical liquid triangles, test both sides of the shore and recover the original on-foot zoom after a vehicle exit.
- [x] [Sloped WMO and transition timing](Docs/CameraAndMaterialsVerification.md#sloped-wmo-and-transition-timing) — measure a real Blackrock quad and check liquid type and waves on consecutive frames at both crossings.
- [x] [Area skies and room depth](Docs/WorldAndControlChecks.md#sampling-room-depth-after-upscaling) — verify selected sky models independently of camera distance and align fog with the Blackrock wall at three screen percentages.
- [x] [Flight revoke and camera controls](Docs/WorldAndControlChecks.md#live-interface-and-movement-checks) — protect unloaded ground during teleport, connect pitch inversion, water collision and the zoom cap.
- [x] [Hover variations](Docs/WorldAndControlChecks.md#prop-distance-and-mount-animation) — apply M2 weights and replay both Golden Gryphon clips on the same actor.
- [x] [Outland minimap](Docs/WorldAndControlChecks.md#minimap-coverage-above-the-void) — check the void, border and road against tile coverage and keep sampling inside the tile.
- [x] [Outdoor minimap tile names](Docs/WorldAndControlChecks.md#outdoor-minimap-tile-names). Check three zoom levels on Quel’Danas and the crossing from row 09 to 10.
- [x] [Minimap zoom on a fresh character](Docs/WorldAndControlChecks.md#minimap-zoom-on-a-fresh-character). Match the default, redraw immediately and keep separate indoor and outdoor values through ReloadUI and relog.
- [x] [Gryphon wing contours](Docs/WorldAndControlChecks.md#gryphon-wing-contours) — compare both hover variations with the 12340 model at the observed clip times.
- [x] [Outland sky models](Docs/WorldAndControlChecks.md#outland-sky-models) — isolate the two selected models and compare stationary views with the rapid turn in the Development probe.
- [x] [Base sky at mixed weights](Docs/WorldAndControlChecks.md#first-capture-of-the-base-sky) — compare the stationary and continuous overlap, then recheck the gameplay camera on both sides of a map transfer.
- [x] [Sky viewport transitions](Docs/WorldAndControlChecks.md#sky-viewport-transitions). Resize an active Outland view, check fallback when the viewport is unsupported and restore the original size in both experimental modes.
- [x] [Check the TSR guard and streaming transition](Docs/WorldAndControlChecks.md#streaming-between-the-overlap-and-hellfire) on a moving Outland camera. Compare the ordinary sky during streaming and the restored Hellfire layer, and record a first paired timing.
- [x] [Keep supported skies visible during distant loading](Docs/WorldAndControlChecks.md#local-geometry-during-flight). Compare the same crossing with and without continuous sky capture. Test late collision under a stationary eye and a failed building load ahead of a valid one.
- [x] [Forest sky during flight](Docs/WorldAndControlChecks.md#forest-sky-in-the-hellfire-crossing). Check the blend and the full layer on samples 10–13 independently of the rock on 14.
- [x] [Collision bounds during the sky transition](Docs/WorldAndControlChecks.md#collision-bounds-during-the-sky-transition). Ignore known off-axis props and preserve the conservative result for unknown collision.
- [ ] Identify the remaining prop and the wait after leaving the rock on samples 15–16. Measure the cost of repeated component scans as the pending list shrinks.
- [ ] Verify actual M2 rendering at other resolutions and with temporal sampling, and repeat frame time measurements before enabling M2 skies by default.
- [x] [World emitter variations](Docs/WorldGlowAndEmitters.md#steam) — follow weighted Idle links on placed WMO props, verify the timing of tram pipes 03 and 04, and preserve the active clip on game objects.
- [x] [Font resources and inheritance](Docs/ShutdownAndMaterialsVerification.md#font-resources-and-inheritance) — reject non-font resources, propagate inherited changes, preserve local XML and Lua overrides, and load distinct addon faces sharing a filename.
- [x] [Stock fonts across profiles](Docs/ShutdownAndMaterialsVerification.md#stock-fonts-across-profiles) — compare rendered glyphs in concurrent clients, replace a loose stock font at ReloadUI and check malformed tables and non-Unicode faces.
- [x] [Window without a swap chain](Docs/PresentationVerification.md#window-without-a-swap-chain) — verify the buffer preference with offscreen D3D12 and compare a windowed refresh request with the active monitor signal.
- [x] [Input and display timestamps](Docs/PresentationVerification.md#input-and-display-timestamps) — measure a visible UI response separately from post-Present delay and verify the packaged Null RHI client.
- [x] [Startup display settings](Docs/PresentationVerification.md#startup-display-settings) — retain explicit engine geometry across ReloadUI, restore the saved profile on an ordinary start and reject mismatched latency samples.
- [x] [Compare input latency in both orders](Docs/PresentationVerification.md#foreground-comparison-in-both-orders) with the window in front and single-frame observations in both settings.
- [ ] Verify physical refresh-rate selection beyond the maximized window.
- [x] [Local transformation](Docs/WorldAndControlChecks.md#player-transformation-and-instant-casts) — render a snowman and sheep and restore the equipped character on the original pawn. Skip held precast effects when a spell starts instantly.
- [x] [Output recovery and packet timing](Docs/ShutdownAndMaterialsVerification.md#output-recovery-and-packet-timing) — exercise the client with simulated endpoint changes, real XAudio2 switches and per-process output measurements.
- [x] [Windows audio startup](Docs/ShutdownAndMaterialsVerification.md#windows-audio-startup-after-the-loopback-test) — verify the default endpoint, first-frame exit, ReloadUI and world login with sound enabled.
- [ ] Check physical hot-unplug, a real default change and output continuity on a separate endpoint test setup.

## Earlier December 12 Windows results

See the [first Windows results](Docs/DecemberQueue.md), [follow-up](Docs/DecemberFollowup.md), [world entry checks](Docs/WorldEntry.md) and [workspace queue](../../WOWUNREAL-TRIAGE.md) for local receipts. Earlier runs retain their own build identifiers. The [historical packet matrix](../../logs/wowunreal-packet-audit/20261212-review/matrix/packets.html) uses nine accepted routes on `FC616577A3B7`.

- [x] **Clean Windows release.** Rebuild the published branch from a clean checkout, compare staging, package and installed files, then repeat Editor and native checks. See the [installation receipt](../../logs/wowunreal-packet-audit/20261212-queue/installation-verified-release.json). The earlier Editor failures and the locale-dependent startup check are recorded in [the verification notes](Docs/DecemberQueue.md).
- [x] **First batch.** [Windows checks 148–152](../../logs/wowunreal-packet-audit/20261212-interactions/verification.json) cover equip cooldowns, ground jumps with a receiving peer, durability alerts, quest loot and tracker updates, chests, a lever, a gate, mail and a readable monument. Each receipt records its own executable. The last build was `F367B6020694`. Ammo thresholds and non-jump fall controls were checked in Editor. The receiving peer did not render another view.
- [x] **WMO placement, ground teleports and map transitions.** [Windows checks 153–155](../../logs/wowunreal-packet-audit/20261212-geometry/verification.json) on `BDB965FC5B54` passed 99 steps. The Stonewrought Pass floor agrees with the original inclined MODF geometry. The Deadmines near teleport to (-279.5, -508.6, 50) now clears a crease and lands near the Z=53 control. The neighboring X=-281 strip was walked. Both stock levers 17157 and 101832 opened their doors. Two points above the Dalaran plaza now report Runeweaver Square. Loading artwork was checked on maps 0, 36 and 571 in game and on two more maps in Editor.
- [x] **Interactive M2 collision.** Windows `023E1137F545` passed [156–161](../../logs/wowunreal-packet-audit/20261212-collision/verification.json). Checked rotation, placement independent of NPC grounding, closed and open doors 150137 and 16400, return after closure, and the lift and base height of 190352. The open gate is an original spawn. The closed copy and locked chest used temporary spawns in a private instance. Verified reusable and consumed keys, camera retraction and recovery, local on-foot fading, foam, text selection and recovery after a same-map teleport inside the Dalaran monument. [Screenshots](../../logs/wowunreal-packet-audit/20261212-collision/comparison.html)
- [x] **Interactive world models and hover.** Matched 21,580 server templates to the client DBC. Of 188 WMO templates, 106 are destructible buildings and none are doors or levers. [Ulduar and Goldshire checks](../../logs/wowunreal-packet-audit/20261212-interactive/verification.json) on Windows `759DBA745845` cover a live Storm Beacon state change, its upper and lower collision, exterior daylight, pointer highlighting, the mailbox and a locked gate. Checked level support at the gate after a same-map transfer and a single acknowledgement.
- [x] **Water, minimap and delayed key data.** [Windows comparisons](../../logs/wowunreal-packet-audit/20261212-interactive/comparison.html) show the Dalaran basin at two times and two angles, camera retraction and recovery, the first room map at Valiance Keep and the transition across the gate. Verified one delayed use of a consumable key, consumption and actual loot in a bag. The sun has a circular outline at noon. Nighttime rendering remains open.
- [x] **Occupied doors and bounded text.** [Windows `AC59EF2F8372`](../../logs/wowunreal-packet-audit/20261212-frames/verification.json) verified camera distance during closure, walking out of a gate that closed over the player and blocked re-entry. Rechecked 16400 and 190352. The stock loot buttons with fixed item names now respect the 93 × 38 bounds at two window sizes. Checked full GetText output, tooltip text, automatic height and reuse after a short replacement in the offline HUD.
- [x] **Indoor light, sky and discovery notices.** [Frame comparisons](../../logs/wowunreal-packet-audit/20261212-frames/comparison.html) cover the Valiance Keep threshold, sun and primary moon in Goldshire, and both moving moons over the Shimmering Flats at controlled game times. The packed game date drives the secondary orbit. A Goldshire discovery notice expired in Ulduar within the expected five seconds plus three seconds of fading. No change to its lifetime.
- [x] **Camera and world streaming.** Verified closing over the player, leaving and blocked re-entry, arrival inside a monument, minimum zoom, a vehicle camera and a bridge loaded after terrain (139, 170–172, 179). Editor covered door reversal and multiple WMO changes. Checked partial sunrise, the sky boundary, shadows, map time and the inn portals (173–175, 177, 207).
- [x] **Loot and quest updates.** Partial quest counts follow gains and losses (152). The stock backpack animation replaces its icon on a new ITEM_PUSH and clears it on completion (176, offline).
- [x] **Travel and recovery.** Checked taxi arrivals, transfer retry, raid restriction, seat cancellation, selective target clearing, raid countdown and the rotating Ulduar tram in both directions (180–185, 204, 206). Replayed a login rejection and retry offline (205).
- [x] **World and interface.** Checked original WMO liquids and swimming, camera submersion, fog distances and subzone PvP markers (174–175, 186–190). Editor tests cover the related faction and battleground queries. Separated the physical WMO minimap from gameplay indoor overrides (162, 204, 207).
- [x] **Professions and services.** Exercised First Aid, auction search and settlement, hunter ammunition, stable management, summons and talent resets (191–203). [Classified 71 calendar and economy directions](Docs/PacketEffects.md) by server effect.

Use the smallest check that distinguishes the fix from the known failure. Reuse earlier traces where they cover the input. Batch compatible changes for Windows verification and run the affected checks. Use a native route when the outcome depends on live state or an action sequence, or when requested. Reserve long waits for the behavior they measure and broad regression runs for shared changes or release candidates. See the [verification policy and next batch](../../WOWUNREAL-TRIAGE.md).

## Architecture
8 modules: WowUnreal (game shell), WowData (format parsers), WowAssets (UE conversion), WowWorld (streaming/rendering), WowUI (Lua/XML frames), WowNetwork (auth/world protocol), WowClient (convenience features), WowTests (testing utilities).

## Test Server
- Remote: 192.168.1.5 (Auth: 3724, World: 8085)
- Account: WowTestUser / WowTestPass
- Characters: Testhumanm (Level 3, tile 29,51), Northshire (Level 1, tile 32,48), Stormheart (Level 1, tile 32,48)

## Reference Projects (~/projects/)
- noggit3: ADT/WMO/M2 struct definitions
- pywowlib: Python format parsers
- wowmodelviewer: M2 rendering pipeline
- azerothcore-wotlk: Network protocol, SRP6, opcodes

---

## Completed (Verified Working)

### Core Systems
- [x] MPQ reading (StormLib, 18 archives)
- [x] BLP texture parsing (DXT passthrough, paletted)
- [x] DBC parsing (21 typed wrappers)
- [x] ADT/WDT/WDL terrain parsing
- [x] M2 model parsing (vertices, bones, animations, skins)
- [x] WMO parsing (root + groups)
- [x] Coordinate conversion (WoW ↔ ADT ↔ UE)

### Terrain Rendering
- [x] Terrain mesh building (256 chunks/tile, splatmap textures)
- [x] Explicit cooked runtime material-slot binding for terrain/WMO/doodads/liquids, cookable environment materials and movable skylight capture (verified packaged automatic world entry, colored world screenshots, material contract tests and clean shutdown).
- [x] Async tile streaming (camera-based load/unload with LOD)
- [x] WDL distant terrain, LOD1 mid-distance meshes
- [x] Runtime Virtual Textures
- [x] Terrain collision (complex-as-simple)
- [x] Water rendering (MH2O, ocean plane, WMO liquid)
- [x] Outdoor lake water uses Wrath's depth-dependent colors and 30 MPQ ripple frames. Packaged scenario 74 checks the half-cycle and the 1.25-second repeat from the same shore and records the night view for comparison with the original client.
- [x] Import older MCLQ terrain liquid into the shared water mesh and movement queries. The archive test matches all 636 legacy-only tiles against build 12340. Packaged scenarios 78–80 cover the lake in Redridge, the ocean at Longshore, and wading, swimming and returning to land at Serpent Lake.
- [x] Nanite for WMO static meshes

### World Objects
- [x] M2 doodad spawning (instanced rendering)
- [x] WMO building rendering (per-group meshes, full rotation)
- [x] Runtime WMO/M2 world collision and NPC support: MOPY collision faces, dedicated M2 bounds, static async collision meshes, local floor/capsule placement and budgeted visual NPC grounding (10 physics/player/NPC/animation regressions passed; native packaged screenshots verified outdoor terrain and abbey WMO support with a 2 cm foot gap, 41–59 FPS).
- [x] Distance-based object streaming

### Sky & Atmosphere
- [x] Packaged lighting polish: movable sun/moon cascades and world-space contact shadows, instanced foliage shadows, corrected day/night sun path and DBC diffuse/ambient balance, preserved WMO baked colors and bounded character-only interior fill. Verified six lighting/rendering/equipment regressions and a 22-step native day/night route with rendered outdoor/interior screenshots and GPU/UI profiles.
- [x] Time-of-day sky with Light.dbc zone blending
- [x] Sun/moon disc billboards
- [x] Fog from LightFloatParams.dbc
- [x] Cloud layer

### Character Rendering
- [x] M2 → USkeletalMesh with bone weights
- [x] Composite character textures (skin + face + hair + underwear from CharSections.dbc)
- [x] Hair split into separate skeletal mesh
- [x] Geoset visibility (hair/facial hair/equipment)
- [x] Equipment attachment via ItemDisplayInfo.dbc
- [x] All 10 races × 2 genders
- [x] Animation parsing (M2 → UAnimSequence)
- [x] Creature spawning by DisplayId

### Networking (Wrath build 12340)
- [x] SRP6 auth + ARC4 encryption
- [x] Realm selection, character enum/create/delete
- [x] Decode each complete Wrath character roster entry, including appearance,
  character flags, guild, pet preview and all 23 equipment display records.
  A truncated reply preserves the last complete roster.
- [x] Player login + SMSG_LOGIN_VERIFY_WORLD
- [x] Entity system (UPDATE_OBJECT, typed hierarchy)
- [x] Movement sync (heartbeat, server correction)
- [x] Chat, spells, combat, quest, talent, social, inventory handlers
- [x] Keep-alive, time sync
- [x] Inventory both directions of the build-12340 world and authentication protocols,
  retain the original and paired-server references, and publish hash-specific native
  and field evidence. [Verification procedure](Docs/InterfaceVerification.md#auditing-client-packets-by-executable)

### Login & World Entry Flow
- [x] WoW-themed login screen with expansion tabs (Classic/BC/WotLK)
- [x] Themed colors per expansion (gold/fel green/icy blue)
- [x] Credential prefill from WowCredentials.json
- [x] Realm select screen (WoW-styled)
- [x] Character select screen with class-colored names
- [x] Character creation screen with race/class/gender selectors
- [x] 3D character preview in character select (SceneCapture2D)
- [x] Deferred terrain loading (no world behind login screen)
- [x] Loading screen with tile progress
- [x] Long-lived loading screen Slate texture/brush lifetime stability (retain background resources while visible, release them before rebuilding the loading screen)
- [x] Ground snap after terrain loads (line trace to terrain surface)
- [x] Packaged player placement and visibility: asynchronous runtime terrain collision, feet-based server coordinates without repeated height drift, third-person camera and M2 skeletal render buffers (verified native world screenshot and three player regression tests).
- [x] `-autologin` flag (prefills and auto-submits through UI)
- [x] Reliable automatic world entry with saved account/realm/character selection, bounded verification runs and a screenshot after terrain loading and loading-screen removal (Windows; verified Editor/Game packaging, four login automation tests, rendered world PNG and exit 1 for a missing realm).
- [x] `-createchar` flag (auto-creates Human Mage, enters world)
- [x] Single-instance lockfile (prevents dual UE launches)

### Player Controller
- [x] WMO/M2 collision winding matches rendered geometry, preserving walkable capsule impact normals. Verified 20 Traversal/Gameplay/Hud/Player/Collision/Equipment tests and a rendered 23-step round trip: Northshire Abbey stairs and doorway in both directions, indoor jumping/landing and outdoor uphill/downhill movement. WotLK movement uses millisecond timestamps, matching time sync, complete fall/pitch fields and jump/landing transitions; keep-alive uses opcode 0x407.
- [x] 3rd-person chase camera (spring arm, zoom, orbit)
- [x] WASD movement, mouse look, jump, walk/run toggle, auto-run
- [x] Swim speed, fall damage tracking
- [x] Left-click targeting (CMSG_SET_SELECTION)
- [x] Entity model spawning from live server data

### Audio
- [x] Zone music from MPQ (MP3 with A/B crossfading)
- [x] Ambient sounds from MPQ (WAV)
- [x] Zone detection from MCNK area IDs

### WoW UI System (Lua + FrameXML)
- [x] [Targeting and pet controls](Docs/InterfaceStatus.md#targeting-and-pet-controls) — verify action timers, refusals, possession, self-casting, melee target changes, raid rank, script notifications and the shared sound preference.
- [x] [Spell books, bars and targets](Docs/InterfaceStatus.md#cursor-targeting-and-cooldowns) — verify secure targets, signed changes, held and pet timers, relogged actions, multicast slots and specialization changes.
- [x] [Party and raid frames](Docs/InterfaceStatus.md#group-frames-and-multiline-text) — verify marker position on both clients, pullout vehicle rows and multiline colors.
- [x] [Trainer, profession and duels](Docs/InterfaceStatus.md#stock-tooltips-and-duels) — display stock service and recipe hovers and exercise challenge, acceptance, surrender and cancellation with two clients.
- [x] [Journal rows and quest tracking](Docs/InterfaceStatus.md#journal-rows-and-quest-tracking) — separate visible rows from quest counts, preserve quest identity, sort watches and verify linked rewards, abandon confirmation and timed failure.
- [x] [Selecting targets and giving pet orders](Docs/InterfaceStatus.md#selecting-targets-and-giving-pet-orders) — cycle through visible targets, restore a previous target, assist a party member and verify ordinary hunter and warlock orders and autocast.
- [x] [Remaining reachable globals](Docs/InterfaceStatus.md#coverage-of-the-original-framexml-inventory) — verify pet control loss and icon recovery, item cursors, keyring slots, ground follow and dismount, death errors and play time.
- [x] [Quest text and item tooltips](Docs/InterfaceStatus.md#quest-text-and-item-tooltips) — check automatic and manual acceptance, interrupted reveal, tracker links and equipment comparison.
- [x] [Stock macros, animations, chat colors and gems](Docs/InterfaceStatus.md#macros-socketed-items-and-chat-colors) — verify long frames and overlapping animations, secure clicks, picker input and socketed trade links through the original UI.
- [x] [Lua argument errors](Docs/InterfaceStatus.md#invalid-arguments-to-lua-functions) — return to protected calls with valid currency and mail state in the editor and packaged client.
- [x] [Addon state and status bars](Docs/InterfaceStatus.md#addon-state-and-status-bars) — check addon enablement across ReloadUI and the texture and layout of stock loot and achievement bars.
- [x] [Stock raid positions, status bars, companions and temporary keys](Docs/InterfaceStatus.md#saved-positions-companions-and-temporary-keys) — restore the raid tables before ADDON_LOADED. Check HIGHLIGHT fills, two creature previews, dragging, summon and dismissal. Verify click, macro and spell bindings on a priest and a second player.
- [x] [Binding items](Docs/InterfaceStatus.md#confirmation-before-binding-an-item) — confirm before using or equipping, cancel on Escape and reload, reject a replaced item and compare ordinary bag moves.
- [x] [Token tooltips and currency categories](Docs/InterfaceStatus.md#token-tooltips-and-currency-categories) — resolve both vendor costs, track watched currencies through category changes and recheck tooltips after sorting.
- [x] [Stock panel keys](Docs/InterfaceStatus.md#stock-panel-keys) — dispatch 16 stock commands, check level limits and initialize the empty pet tab before the first summon.
- [x] [Chat and character panels](Docs/InterfaceStatus.md#reset-character-panels-and-pet-controls). Restore General, custom channels and colors, group skills and factions by their headers, and verify Defenses, Argent Dawn standing changes and all twelve Zone Map tiles in the client.
- [x] [Pet sheets and spells](Docs/InterfaceStatus.md#summons-and-visible-spells). Separate the sheet from a temporary summon, filter book entries consistently and check manual Firebolt and ground-targeted Freeze through the stock UI.
- [x] [Shaman multicast bar](Docs/InterfaceStatus.md#shaman-multicast-bar) — assign the three rows in spellbook order, select and clear spells, relog and call two elements with one cast.
- [x] [Arena and battleground sorting](Docs/InterfaceStatus.md#arena-and-battleground-sorting) — check faction filters, ties, reversed snapshots and selection by player GUID.
- [x] [Menus for players and friends](Docs/InterfaceStatus.md#menus-for-players-and-friends) — vary trade, duel and inspection range, guild membership, rank and selected target data.
- [x] [Charters and quest tooltips](Docs/InterfaceStatus.md#charters-and-quest-tooltips). Verify guild purchase, decline, signatures from both perspectives, refusal at 1/9, successful 2v2 registration and persistence on relog. Reopen the quest map after progress and compare the daily countdown with the realm.
- [x] [Player appearance, weapon previews and channel lists](Docs/InterfaceStatus.md#player-appearance-weapon-previews-and-channel-lists). Observe equipment changes and reentry, separate gun and axe previews, and check chat roster output independently of the channel pane.
- [x] [Equip before item data arrives](Docs/InterfaceStatus.md#equipping-an-item-before-the-template-arrives). Compare one bag click and the returned item GUID on both builds. Keep remote clothing queries separate from local inventory changes.
- [x] [Delayed item actions, remote clothing and foot placement](Docs/InterfaceStatus.md#delayed-item-actions-remote-clothing-and-foot-placement). Verify one-click equipment and food with a late reply, pace appearance requests and measure both feet against terrain. The 32-player query test is synthetic.
- [ ] Profile frame times and appearance latency in a populated city. Recheck peer placement on interior floors and moving platforms.
- [x] [Charters and banner colors](Docs/InterfaceStatus.md#charters-and-banner-colors). Verify a nine-signature guild, 3v3 and 5v5 teams and the banner color picker with confirmation and cancellation.
- [x] [Menu actions and confirmations](Docs/InterfaceStatus.md#menu-actions-and-confirmations). Check stale party, guild and arena selections, role changes and four occupied dialogs.
- [x] [Lua result lists and player logs](Docs/InterfaceStatus.md#lua-result-lists-and-player-logs). Restore unpack and select ranges, empty chat link fields, iteration results and both log commands. Verify the files after ReloadUI.
- [x] [Creatures made of particles](Docs/InterfaceStatus.md#creatures-made-of-particles). Render the Nagrand gas cloud and two related displays. Verify the hidden trigger and display transitions.
- [x] [Ignored trades and guild roster updates](Docs/InterfaceStatus.md#ignored-trades-and-guild-roster-updates). Check ignore and unblock in both directions, the initiator's message after retargeting and visible guild membership after removal.
- [x] [Regions and the frame stack](Docs/InterfaceStatus.md#regions-and-the-frame-stack). Verify the original map debug template and /fstack across hidden frames, levels and strata. See [the receiver audit](Docs/FrameXmlMethods-12340.md) for movie, input language and secure header methods.
- [x] [Guild information and channel invitations](Docs/InterfaceStatus.md#guild-information-and-channel-invitations). Check both guild commands, join, decline, ignore and the server's acknowledgement behavior.
- [x] [Closing the Skills tab](Docs/InterfaceStatus.md#closing-the-skills-tab). Verify Close, reopening and switching tabs with unchanged skill ranks and points.
- [x] [Battleground resurrection](Docs/InterfaceStatus.md#resurrection-at-a-battleground-spirit-guide). Check queue entry, timer, cancellation, rejoining and the actual resurrection wave in Warsong Gulch.
- [ ] Compare the Wintergrasp graveyard implementation with the ordinary battleground queue, including capture of an occupied graveyard.
- [x] [Calendar holidays](Docs/InterfaceStatus.md#calendar-holidays). Verify the fishing card, event boundaries across the new year and independent weekly and Darkmoon filters.
- [ ] Compare the separate raid reset rows and holiday display for other region and time settings.
- [x] [Stopping a cast with Escape](Docs/InterfaceStatus.md#stopping-a-cast-with-escape). Verify a heal, a channel, ranged auto fire, idle Escape, retained selection and private and public reports of one interruption.
- [x] [Ejecting a vehicle passenger](Docs/InterfaceStatus.md#ejecting-a-vehicle-passenger). Check the driver, passenger and stale seat menu, plus a non-ejectable seat in the editor.
- [x] [Barber shop and player appearance](Docs/InterfaceStatus.md#barber-shop-and-player-appearance). Check the chair, selection, reset, cancellation, insufficient funds, free and paid purchases and the new appearance after login.
- [x] [Help, ticket status and Auto-Unstuck](Docs/InterfaceStatus.md#help-ticket-status-and-auto-unstuck). Check retry after a Knowledge Base failure, two server destinations, cooldown, creating, editing and abandoning tickets on a disposable realm.
- [x] [Report Lag](Docs/InterfaceStatus.md#reporting-lag-from-help). Exercise cancellation, both end categories and the offline failure path. Compare all six category IDs and coordinates in the editor and verify the two actual rows on a disposable realm.
- [x] [GM ticket surveys](Docs/InterfaceStatus.md#gm-ticket-surveys). Resolve a local QA ticket with and without a survey. Verify lazy AddOn loading, six Lua functions, 032A, the enUS survey data, cancellation and all saved answers.
- [ ] Check Knowledge Base content if a provider is configured. Keep the error and retry path usable without it.
- [x] [Exit Game and Logout](Docs/InterfaceStatus.md#exit-game-and-logout). Verify Cancel, Escape, Exit Now and the full timer, plus immediate exit and the separate Logout action. Check process exit with sound enabled.
- [x] [Quest charges and PvP warnings](Docs/InterfaceStatus.md#quest-charges-and-pvp-warnings). Check the fee, cancellation, target change, PvE warning and ordinary positive rewards.
- [x] [Mail confirmations](Docs/InterfaceStatus.md#mail-confirmations). Keep the original COD attachment after reordering, reject changed gifts and recover from a missing response. Verify scrolling in mail and the guild bank.
- [x] [Incoming trade while browsing auctions](Docs/InterfaceStatus.md#incoming-trade-while-browsing-auctions). Verify BUSY, continued browsing and the next proposal after the auction closes.
- [x] [Camera inside a remote player](Docs/InterfaceStatus.md#camera-inside-a-remote-player). Compare the auction hall with a player at the camera and three yards to one side. Check targeting, walls, movement and the visible hall during trade requests.
- [ ] Synchronize trade offer versions with the realm. AzerothCore currently writes 7 into both revision fields of 0121 and ignores the four bytes of 011A. The first field acknowledges local edits. The second identifies the offer and the client sends the partner's version when accepting. Extend [269](Scripts/Verification/269-drop-trade.json) with rapid edits, a change between button press and release, and an isolated server test for a late confirmation. Check that balances and items stay unchanged until both parties confirm the current terms.
- [x] [Rest, AFK and DND](Docs/InterfaceStatus.md#rest-afk-and-dnd). Compare the portrait, XP tooltip and open Friends panel. Cover distant group member flags in the editor.
- [x] [Experience controls and the XP bar](Docs/InterfaceStatus.md#xp-gain-and-the-experience-bar). Check the flag, both XP events, cancelled and paid choices, both factions, XP from ordinary kills and the late arrival of an XP range without a manual UI refresh.
- [x] [Fog over elevated terrain](Docs/InterfaceStatus.md#fog-over-elevated-terrain). Keep the clear near view of the banner, target ring and buildings in Darnassus. Recheck the layer over Crystal Lake before and after the climb, in water and on resurfacing.
- [x] [Selection on death and loot release](Docs/Loot.md#selection-on-death-and-loot-release). Check a kill, player and pet deaths, group membership, Feign Death and manual closure before collection. Verify late acknowledgements and deliberate reselection.
- [x] [Feign Death animation](Docs/Loot.md#feign-death-animation). Check the hunter and a party observer, including the target, cooldown and absence of a real death.
- [x] [Depth in persistent spell effects](Docs/InterfaceStatus.md#depth-in-persistent-spell-effects). Check opaque model geometry against the scene depth and preserve the animated alpha of additive layers.
- [x] [Hand of Protection cutout](Docs/InterfaceStatus.md#hand-of-protection-cutout). Check the full-strength depth contribution, the 224/255 boundary, color during a fade and removal from the buff bar.
- [ ] Compare original spell depth during translucent fades, no-fog flags and the ordering of adjacent opaque passes.
- [x] [Profession windows and filters](Docs/InterfaceStatus.md#profession-windows-tools-and-enchanting). Verify different skill lines and the same opener twice. Compare Blacksmithing and Cooking near and away from the appropriate station.
- [x] [Profession tools](Docs/InterfaceStatus.md#profession-windows-tools-and-enchanting). Check category pairs, one knife for two requirements, exact tools, material counts and removal of inline colors in the native widget.
- [x] [Targeted enchantments](Docs/InterfaceStatus.md#profession-windows-tools-and-enchanting). Check missing rod, cancellation, wrong slot, making a rod with a pending cursor, successful permanent enchant and cancelled replacement.
- [x] [Profession links in chat](Docs/InterfaceStatus.md#profession-links-in-chat). Send a list, inspect a second player's recipes, block crafting during inspection and craft again after returning to the local list.
- [x] [Empty recipe searches and profession links](Docs/InterfaceStatus.md#empty-recipe-searches-and-profession-links). Compare required level and reagent filters on personal and linked lists, including zero matches, recovery and links for recipes with no fixed product.
- [x] [Forgetting an enchantment](Docs/InterfaceStatus.md#forgetting-an-enchantment). Create a scroll on vellum, remove the armed formula and use the scroll after the spellbook change. Check the service slot in trade.
- [ ] Compare uncommon area requirements, research without a fixed product and the original rejection wording for enchantments that require a specific slot.
- [x] [Self-target resources](Docs/InterfaceStatus.md#self-target-resources-and-mounted-poses). Verify the player and target bars at release and resurrection and compare the low health warning with build 12340.
- [x] [Mounted poses](Docs/InterfaceStatus.md#self-target-resources-and-mounted-poses). Check both drivers on a Chopper during and after the summon gesture, including the occupied sidecar.
- [x] [Chat language selection and comprehension](Docs/InterfaceStatus.md#chat-language-selection-and-comprehension). Verify both faction menus, named and numeric sends, translated speech, item links and a change of character.
- [x] [Linking items and spells from a quest dialog](Docs/InterfaceStatus.md#linking-items-and-spells-from-a-quest-dialog). Check required, fixed, choice and spell links, chat focus and the selected reward at turn-in.
- [x] [Compare suggested party sizes](Docs/InterfaceStatus.md#quest-offers-and-changing-requirements) on Wanted Poster 181147 and a solo offer. Check both stock journal pages after accepting.
- [x] [Check the initial item query, level cap and turn-in](Docs/InterfaceStatus.md#quest-offers-and-changing-requirements). Verify uncached and resolved fixed rewards, the actual coin increase at the cap and the same Continue button as an item leaves and returns.
- [x] [Quest menus and paid options](Docs/InterfaceStatus.md#quest-menus-and-paid-options). Check low-level and daily markers, progress, selections from Lua, duplicate input, insufficient funds, cancellation and a confirmed charge.
- [x] [Quest pages and trainer portraits](Docs/InterfaceStatus.md#quest-pages-and-trainer-portraits). Check offer, progress and reward text, Bronze and parchment pages and the trainer portrait after gossip closes.
- [x] [Quest decisions and the name above the page](Docs/InterfaceStatus.md#quest-decisions-and-the-name-above-the-page). Resolve a board, an item and a shared quest separately. Keep the native confirmations for PvP and payments, and send a reward decision once.
- [x] [Cancel quest offers, progress and rewards](Docs/InterfaceStatus.md#cancelling-a-quest-page). Compare direct offers with quest lists and gossip. Retry Continue manually after the server ignores an out-of-range request.
- [x] [First login and camera return](Docs/WorldAndControlChecks.md#first-login-and-camera-return). Check a fresh character, skip, full playback, incoming trade, movement and the second login.
- [ ] Check camera changes in a multi-segment sequence. Test the separate recorded movie path (0464 and 0465), including local codec support, a missing file and one completion on skip or playback end.
- [x] [Macro range on the action bar](Docs/InterfaceStatus.md#range-on-macro-buttons). Check focus, explicit unit, range changes, missing focus and the actual healing recipient.
- [x] [Single NPC services and ForceGossip](Docs/InterfaceStatus.md#when-a-single-npc-service-opens-directly). Verify [paired NPCs](Docs/WorldAndControlChecks.md#npc-service-and-confirmation-checks), flight discovery and separate confirmations. Keep paid, coded, quest and follow-up rows out of automatic selection.
- [ ] Check the empty replaceable texture slot on Draenei chandeliers in Area 52. Resolve the fallback without looking up directory names as BLP files. Recheck 475 and keep missing named textures diagnosable.
- [ ] Compare the two group loot chat modes and verify that merchant buyback links preserve enchants, gems and random properties.
- [ ] Continue the [classified inventory](Docs/InterfaceStatus.md#classifying-the-remaining-framexml-calls) and compare stock Lua helpers, item links and chat formatting with build 12340.
- [x] [Ground spell indicators](Docs/InterfaceStatus.md#ground-spell-indicators) show the radius and range on terrain and inn floors. Compare the pet spell on open ground with a cast by the rock and record the actual server response. Keep vehicle range and liquid surfaces for a separate check.
- [x] [Main menu performance tooltip](Docs/InterfaceStatus.md#main-menu-performance-tooltip) updates while open and reports sampled Lua usage including a newly loaded addon.
- [x] The stock Breath bar shows the server's remaining air, refill and stop. Packaged scenario 75 checks the caption over its fill and waits for the bar to disappear after resurfacing.
- [x] Wrapped chat rows use the same backing text for layout and painting. Verified the line that previously crashed the client during a dive and the Goldshire chat with indentation toggled (scenarios 75 and 53).
- [x] Moving a conversation from a player's name menu preserves its history and routes new whispers to the named tab. Packaged scenario 76 uses two server characters and checks the history, tab identity, report eligibility and colors before and after recoloring.
- [x] Functional inventory interface: server item metadata/icons, owned item counts, item/equipment tooltips, exact bag-slot moves and action-bar drag/drop. Native server round trips restore the original inventory and action slots.
- [x] Core interface: live player/target portraits, health/resource, auras, action/spell icons and cooldowns, minimap and zone map, UTF-8 chat round trips, menus, ReloadUI, saved character preferences, keyboard bindings and window/pointer focus.
- [x] Core panels: character/stats, skills, reputation, known spellbook, quest text/rewards/tracking/scrolling, audio/video/interface settings and key bindings. Native autologin scenarios verify controls at 1280x720 and 1920x1080. Re-entry streaming and lobby-preview timer lifetime are covered during the same workflow.
- [x] Button texture regions and micro menu: render XML/Lua normal, pushed, disabled and highlight states; preserve region identity, dimensions/UVs and explicit visibility; resolve mouse-over geometry after child reanchoring. Verified by 45 targeted tests and 40 rendered native steps.
- [x] Basic macro panel and action execution: account/character storage, immediate byte-safe persistence, stable action identities, multiline editor/caret/scroll, icon selection and original slash-command dispatch. Native tests verify creation, typing, drag/drop, execution and ReloadUI persistence. See [macro support](Docs/Macros.md) for remaining advanced syntax.
- [x] Live combat-log foundation: typed melee/spell/heal/environment/death events, bounded session history, filters and terminating cursors; original combat-log tab, quick-filter buttons and ReloadUI history are verified with real server healing. See [combat-log support](Docs/CombatLog.md) for remaining event families.
- [x] [Action bar pages and incoming trades](Docs/WorldAndControlChecks.md#live-interface-and-movement-checks) — use stock page controls, reload the UI and verify trade blocking on both clients.
- [ ] Remaining full FrameXML feature parity includes specialized frame and region methods, uncovered macro conditions and combat events, broader addon compatibility and unsupported legacy configuration controls. The seven requested interface stages below have their own verified scope. See [interface status](Docs/InterfaceStatus.md) for limitations.
  - [x] Wrath nonvisual animation timers: generic Animation objects, XML comments, OnLoad initialization, delays, pause/resume and reentrant callbacks. Verified: 147 regression checks and a 20-step rendered autologin/ReloadUI route with three inspected captures. Published revision and installed binary verified without local patches. See [UI animations](Docs/UiAnimations.md).
  - [x] Stock shadow-quality and fullscreen-glow controls apply to the renderer; horizontal slider XML/inheritance, native/XML ranges, valid defaults, old preferences, Apply/Cancel and ReloadUI are covered. Verified: 148 regression checks and a 46-step rendered route with five inspected captures. Clean published revision b563f37 and installed binary verified. See [video controls](Docs/RenderSettings.md).
  - [x] Combat UI: stock-only cast overlay, authoritative spell damage/healing and mana regeneration, and live character-stat events. Verified: 151 regression checks and a 37-step rendered route with six inspected captures, including Frost Armor updating the open panel. See [combat interface](Docs/CombatInterface.md).
  - [x] Correct duplicate cast-failure notifications and the stock casting bar's interruption feedback: real cast IDs, one complementary-packet result, INTERRUPTED and server STOP, actual status-bar colour getter. Verified: 152 regression checks and 28 native steps/four inspected captures. See [combat interface](Docs/CombatInterface.md).
  - [x] Keep animated player and target heads inside their original portrait cameras. Verified: 153 regression checks and a 29-step rendered route with five inspected captures. See [unit portraits](Docs/Portraits.md).
  - [x] Apply and persist original modified-click assignments, including the stock controls dropdowns, actual self/focus cast targets, modifier hotkey fallback and single-line link insertion. Verified: 155 regression checks and 77 native steps/seven inspected captures. See [modified clicks](Docs/ModifiedClicks.md).
  - [x] Render original hyperlink/colour markup in chat edit fields while retaining raw link identity and correct editing/cursor behavior. Exact item quality colours and build-12340 link field counts pass strict server validation. Verified: 158 regression checks and 49 native steps/six inspected captures, including actual self-whisper echo and Cyrillic after ReloadUI. Published revision and installed binary verified without local patches. See [chat editing](Docs/ChatEditor.md).
  - [x] Preserve the client focus identity and rebuild its original unit frame across ReloadUI. Verified: 158 regression checks and 31 native steps/four inspected captures cover NPC health/name, self focus, a real focus-modified cast and cleared focus. Published revision and installed binary verified without local patches. General user-placed frame layouts remain separate. See [focus reload](Docs/FocusReload.md).
  - [x] Complete byte-based editor cursor/selection APIs, GetUTF8CursorPosition, strlenutf8 and the named XML userInput argument used by original chat autocompletion. Verified: 159 regression checks and 43 native steps/five inspected captures cover original recipient suggestions, Cyrillic selection in chat/macro/name fields and saved macro content after ReloadUI. Published revision and installed binary verified without local patches. See [editor offsets](Docs/EditorOffsets.md).
- [x] Profile native UI/game/render/GPU frame times, reduce recurring OnUpdate GC slices from 1024 to 64 while preserving pressure checks and the 128 MiB sandbox, and move routine frame/model/animation traces to Verbose. Verified with 25 regression tests and the same 22-step native route: median UI time improves from about 3.1 ms to 0.7–0.8 ms, frame p95 from about 15 ms to 4.3 ms, with stable 56.6 MiB Lua memory. A transient-allocation test checks callback delivery and bounded heap use independently of timing.
- [x] Lua 5.1 VM (sandboxed, memory limited 128MB, instruction limited)
- [x] FrameXML parser (19 frame types, anchors, strata, templates)
- [x] Addon/TOC loader with dependency resolution (Kahn's algorithm)
- [x] SavedVariables persistence
- [x] Event system (OnEvent, OnLoad, OnClick, OnUpdate dispatch)
- [x] ~50 Lua API functions implemented
- [x] Frame methods (SetPoint, SetSize, Show/Hide, SetAlpha, etc.)
- [x] UMG widget integration
- [x] Packaged primary HUD layout and data: preserve anonymous containers, XML sizes, scaled anchors/input and region ordering; initialize live health/resource and stance actions; hide inactive menus and debug overlay (10 Hud/Player/Collision automation tests passed; native autologin screenshots verified at 1280x720 and 1920x1080).

---

## Recently Merged (from parallel agents, 2026-03-15)

- [x] **Lua API expansion**: ~50 → 150+ functions (string, table, math, unit, spell, action bar, chat, inventory, quest, social, CVar)
- [x] Report unsupported Warden modules to the realm at connection time. The native module and its checks cannot run in this client. Realms that require it may refuse access.
- [x] **Teleport handling**: MSG_MOVE_TELEPORT_ACK, SMSG_TRANSFER_PENDING, SMSG_NEW_WORLD with worldport ACK
- [x] **NPC waypoint movement**: SMSG_MONSTER_MOVE spline parsing + linear interpolation in tick
- [x] **Nameplates**: floating name + health bar above entities (UWidgetComponent, color-coded)
- [x] **Combat log**: scrollable color-coded widget (spells yellow, damage red, heals green)
- [x] **Loading screen images**: MapDbc → LoadingScreens.dbc → BLP background
- [x] **Death screen**: full overlay with "Release Spirit", health monitoring, CMSG_REPOP_REQUEST
- [x] **WoW cursors**: loads BLP from Interface/Cursor/ (Point, Attack, Speak, etc.)
- [x] **Tooltip system**: hover detection, entity name/level/health with WoW styling
- [x] **M2 particle effects**: basic point light + billboard for fire/smoke emitters

---

## In Progress / Needs Building

### P1: Fully Playable Character — Animation & Combat
Goal: Walk around, fight mobs, cast spells, see other players doing the same.

**Animation System (local player + networked players + NPCs):**
- [x] Animation state machine: idle, walk, run, jump, fall, swim, death, sit, sleep, kneel
- [x] Combat animations: attack (1H, 2H, bow, unarmed), parry, dodge, block
- [x] Spell cast animations: cast, channel, omni-cast (instant)
- [x] Emote animations: dance, wave, cheer, laugh, cry, etc. (AnimationData.dbc mapping)
- [x] Wire SMSG_EMOTE and SMSG_TEXT_EMOTE to animation playback
- [x] Map M2 animation IDs to UAnimSequence per-race/gender model
- [x] Packaged M2 animation playback without editor sequence generation: timestamp sampling, quaternion interpolation, short pose blends, idle/walk/run/jump selection and existing action/emote dispatch (verified Editor/Game builds, runtime playback regression and rendered idle/walk/run/jump captures).
- [x] Play correct animation based on entity movement flags (walking, running, falling, swimming)
- [x] Networked player animations: read movement flags from UPDATE_OBJECT, play matching anims

**Local Player Character Model:**
- [x] Render local SelfBot server splines with facing, follow camera and locomotion; preserve stop/arrival and return to manual control (2026-11-21: Windows installed, 7 automation tests, offline 23/23 and live QA 22/22; evidence ../../logs/selfbot-client-movement).
- [x] Preserve equipped starter clothing and attached item models in packaged play; fix WotLK item-display columns, copied-character-record lifetime, unique shoulder components and cooked equipment materials (verified native player/Willem captures and six equipment/NPC/animation regressions, including source destruction and GC).
- [x] Spawn local player character model using race/gender from SMSG_CHAR_ENUM
- [x] Attach to AWowPlayerCharacter pawn (skeletal mesh on the character)
- [x] Apply composite texture (skin + face + hair from customization)
- [x] Equipment rendering on local player (weapons, armor, helmet, cape from entity fields)
- [x] Update equipment when UNIT_FIELD changes (equip/unequip live)

**Networked Player Models:**
- [x] Spawn other player models by race/gender from UNIT_BYTES_0
- [x] Apply equipment from UPDATE_OBJECT equipment fields
- [x] Name query: send CMSG_NAME_QUERY for unknown player GUIDs, cache responses
- [x] Show player name on nameplate (from name query response)

**NPC/Creature Models:**
- [x] Packaged NPC placement, per-section skins, humanoid extra-display appearance and server-driven locomotion (verified DBC/MPQ and movement regression tests, native humanoid capture and actual server-driven wolf locomotion).
- [x] Spawn NPC by DisplayId (already works)
- [x] Name query: send CMSG_CREATURE_QUERY, cache creature name/title
- [x] Show NPC name + title on nameplate
- [x] NPC scale from CreatureDisplayInfo.dbc

**Combat — Attacking & Spells:**
- [x] Right-click to auto-attack targeted enemy (CMSG_ATTACKSWING)
- [x] Stop auto-attack (CMSG_ATTACKSTOP)
- [x] Cast spell by ID (CMSG_CAST_SPELL) — wire to action bar clicks
- [x] Show cast bar during spell casting (from SMSG_SPELL_START CastTime)
- [x] Show spell impact effects (basic: flash at target location)
- [x] Process SMSG_ATTACKERSTATEUPDATE for damage numbers
- [x] Floating combat text (damage/heal numbers above entities)

### P2: Action Bar & Spell Book UI
- [x] Action bar widget (12 slots × main bar + bonus bars)
- [x] Drag spells from spell book to action bar
- [x] Click action bar slot to cast spell
- [x] Cooldown sweep animation on action bar icons
- [x] Spell book UI (tabs per spell school)
- [x] Talent tree UI (read from SMSG_TALENTS_INFO)

### P3: Core Gameplay Systems
- [x] Packaged basic gameplay cycle: selectable NPC quest menus, WotLK quest/loot packets, authoritative quest log and loot acknowledgements, visible action clicks/keys and real spell ranges. Verified 19 Gameplay/Hud/Player/Collision/Equipment tests and a 60-step rendered run: world-ray NPC selection, quest acceptance, two fights using mouse/keyboard actions, two acknowledged loots, and boots removed/re-equipped with live model updates. Native inventory windows still use prototype slot visuals; broader quests and spells remain separate work.
- [x] Taxi node discovery and route map (scenarios 58 and 112).
- [x] Windows checks 182 and 183 completed same-map and cross-map taxi flights, including the final spline acknowledgement, the handoff on the second route and control after landing.
- [x] Loot window (SMSG_LOOT_RESPONSE → show loot UI → CMSG_AUTOSTORE_LOOT_ITEM)
- [x] Vendor/merchant window (SMSG_LIST_INVENTORY)
- [x] Quest dialog (SMSG_QUESTGIVER_QUEST_DETAILS, accept/decline/complete)
- [x] Bank (SMSG_SHOW_BANK)
- [x] Mail system (SMSG_MAIL_LIST_RESULT)
- [x] Trade window (SMSG_TRADE_STATUS)
- [x] Group/party UI (invite, accept, leave, ready check)
- [x] Raid UI (raid frames, marks, ready check)
- [x] Duel system (SMSG_DUEL_REQUESTED)
- [x] Pet/companion system (pet bar, pet actions)

### P4: Bag & Inventory
- [x] Bag UI (16-slot backpack + 4 equipped bags)
- [x] Item icons from ItemDisplayInfo.dbc → BLP
- [x] Item tooltips (name, stats, flavor text from item cache)
- [x] Equip/unequip items (CMSG_AUTOEQUIP_ITEM)
- [x] Item quality colors (poor/common/uncommon/rare/epic/legendary)
- [x] Stack splitting and cancellation through the stock container API (scenario 34).
- [x] Verified partial DeleteCursorItem cancellation and confirmation with five items, then three after relog (208).

### P5: Chat System
- [x] Chat input box with channel switching (/s /p /g /w /y /1 /2)
- [x] Chat window with tabs (General, Combat Log, Trade, etc.)
- [x] Whisper support (CMSG_MESSAGECHAT type WHISPER)
- [x] Channel join/leave (CMSG_JOIN_CHANNEL, CMSG_LEAVE_CHANNEL)
- [x] Click item, spell, whisper and wrapped links in the stock chat. See [chat links](Docs/ChatLinks.md).
- [x] Two chat achievement links opened distinct tooltips and an invalid link cleared the old tooltip (209).

### P6: Minimap
- [x] Circular minimap rendering from terrain height data
- [x] Player arrow (direction indicator)
- [x] Show loaded party and raid members, pets, service NPCs and eligible quest markers. See [marker rules](Docs/Minimap.md).
- [x] Zone name display
- [x] Minimap zoom
- [x] Match resource markers to PLAYER_TRACK_RESOURCES and Lock.dbc skill requirements.
- [x] Gathered herbs and ore, then checked disappearance and forced respawn by GUID in a private instance (210).

### P7: Effects & Polish
- [x] Verified both item motion trails and their fade with a spell event replay in the offline Windows client (211).
- [x] Authored world M2 light emitters: colour/intensity/range/visibility and bone/global tracks, selected WMO doodad sets and streamed ADT instances, bounded nearest-light rendering and owner cleanup. Seven lighting tests and eight inspected local-light captures repeated on clean published 78ce1f3 pass. Existing spell visuals remain separate. See Docs/WorldLighting.md.
- [x] WMO interior lighting: original MOHD/MOCV colours, batch/portal transitions, floor-sampled unit ambient/diffuse and corrected outdoor Light.dbc bands/coordinates. Verified 172 regressions, two sets of 21 inspected day/night/moving-camera captures and clean published source/stage/package/runtime identity; see Docs/WorldLighting.md.
- [x] Spell visuals (SpellVisual → SpellVisualKit → effect attachment chain)
  - [x] Add server-owned channel poses, StartAnimID intro-to-loop playback and an independent spell torso layer over locomotion. Original torso/head keybones and descendants select the mask after UE bone remapping; cast/counter/phase identity preserves clocks on refresh and rejects late completion. Cancellation, deadline expiry and death clear the layer. Verified: Windows builds, 170 regression checks, eight offline rendered scenarios repeated on clean published 8fd2705, 16 inspected captures, all 899 staged sources and three executable hashes matching. Servers and DB untouched. See [caster animations](Docs/CasterSpellAnimations.md).
  - [x] Correct character casting poses: use original PrecastKit/CastKit animation IDs instead of looping the directed release throughout every cast. Holy Light/Flash heals use ready 52 and release 54; Fireball uses ready 51 and release 53. Verified: 169 regression checks and repeated inspected offline HumanMale captures, including the original starter hammer; no server or DB operations. See [caster animations](Docs/CasterSpellAnimations.md).
  - [x] Correct build-12340 DBC layouts and real spell/kit/effect references. Verified: 150 regression checks and a 16-step rendered Fireball route with three inspected captures. Also repaired a packaged projectile material lookup crash. Published cdb9b92 and installed binary verified without local patches. See [spell visuals](Docs/SpellVisuals.md).
  - [x] Preserve server launch target/counter/timestamp and hit/miss lists; route unit missiles independently of current selection and use original spell speed/caster reach and elapsed time since launch for flight time. Verified: 161 regression checks and 18 native steps/three inspected captures, including changing selection before Fireball release and actual server damage to the retained wolf. Published revision and installed binary verified without local patches. See [spell visuals](Docs/SpellVisuals.md).
  - [x] Read actual 476-byte build-12340 M2 emitter records, scalar animation/global tracks and lifetime colour/alpha/scale/atlas curves; safely load emitter-only M2 files without a skin. Verified: 163 regression checks and 18 native steps/three inspected captures. Published revision and installed binary verified without local patches. See [M2 particle data](Docs/M2Particles.md).
  - [x] Render authored plane/sphere head sprites with MPQ textures, lifetime curves and atlas cells; attach precast effects to the original animated hand points and preserve per-caster ownership. Verified: 164 regression checks and 29 rendered native steps/six inspected captures, including cancellation/recast and three distinct texture objects on each hand. Active-cast frame mean 3.24 ms, p95 4.71 ms after repairing cast-bar layout invalidation. Published clean checkout, all 897 source files, packaged/installed binary and fixture restoration verified without local patches. See [hand effects](Docs/M2HandEffects.md) and [cast-bar layout](Docs/CastBarLayout.md).
  - [x] Extend authored effects to release, MPQ projectiles and unit/ground impacts; preserve all hit/miss/reflect routes, handle real pushback, channel/aura refresh/removal and Blizzard DynamicObjects. M2 geometry, material tracks, tails, ribbons, own bone animation and Stand/Hold/Decay support are implemented. Verified: 168 regression checks; repeated rendered Fireball (32 steps), healing/auras/three-target healing (58), frost/ground channel (31), and pushback/reflection (38), with 29 inspected engine captures. Renew refresh and shield Hold preserve component identity; channel, aura and vanished-owner cleanup pass. The user authorized a fresh protected-state baseline after the retained older checksum audit; all four repeated routes preserve that baseline and remove their QA accounts. See [spell lifecycle](Docs/SpellEffectLifecycle.md).
- [x] Custom terrain shader: batch original ordered texture sets with byte-preserved RGB alpha atlas, original UVs/holes/normals and current light. Clean published 8d996a2 verified: 6,395→750 sections, all 13,471 initial instanced placements and 590 WMO shadow casters retained, 179 regressions and 57 individually reviewed PNGs. See Docs/WorldPerformance.md for full distributions and limitations.
  - [x] Execute the previously skipped ADT test from the supplied MPQ path, treat absent optional atlas extensions correctly, and diagnose dynamic region size after layout. Four focused checks and two inspected captures, then clean published 183-test regression: zero warnings, failures or skips. See Docs/WorldPerformance.md (2 November).
  - [x] Fix native readiness and whole-route p99 regressions with time/count-bounded jobs, genuinely async collision registration, direct object/water buffers and shared four-slot WMO/WDL preparation. First cycle: 30 related checks and 14 inspected PNGs. Clean published repeat: whole-route p99 9.91→4.16/3.95 ms (original existing 4.39), native readiness 21.19→10.90 s (original 13.01); 183 clean tests, 57 individually inspected PNGs, six stable post-GC returns. Zero missing source coverage; placements, collision and shadows retained. Install/package/protected-character guards pass. See Docs/WorldPerformance.md.
  - [x] Reproducible rendered streaming/performance routes: two new-process/cache modes, raw frame/thread/GPU/draw distributions, capture overhead, section/material counts, memory and three unload/revisit cycles; 175 baseline regressions and a 19-step real UI/network route with cleaned owned fixtures. Unoptimized peaks range from 570 to 1,051 ms. See Docs/WorldPerformance.md.
  - [x] Bounded worker geometry/runtime buffers and round-robin tile/M2/WMO/LOD/WDL jobs: four active/ready results, budgeted roots and retained collision gates. Initial 1 November repeat improved initial p99 270→46 ms and Abbey return maxima 543–548→69–107 ms but regressed aggregate p99/native readiness. Those regressions are fixed and independently rechecked in the 2 November follow-up above; initial indivisible engine hitches remain documented.
  - [x] Bound parsed-model ownership and reuse live terrain/WMO meshes through weak caches. Clean six-cycle repeat retains identical post-collection scene populations with private memory 4,196–4,431 MiB, bounded model payloads and no sustained growth. Full regression, 19-step real UI/network route, fixture restoration and source/stage/package/runtime identity pass. No forced production collection. See Docs/WorldPerformance.md.
- [x] WMO shadow timing: per-frame celestial direction, realtime double clock, smooth horizon energy and one sky owner in the login scene. Verified 175 regressions and repeated 56 inspected world/shadow/M2 captures on clean published 670b291, retaining all 590 casters. Source/stage/package/runtime identity confirmed. See Docs/WorldLighting.md.

### P8: Full WoW UI Boot

Requested stock-interface sequence (complete in this order; each stage needs
build, automation, native autologin and rendered screenshot verification):

- [x] 1. Stock window rendering: backdrop edges/corners/tiling, fonts and inline icons.
  - [x] Shared backdrop renderer: XML dimensions/insets/colors, tiled backgrounds,
    complete border atlas, runtime replacement/clear/color APIs. Verified 65 tests
    and native original options/menu plus resized/scaled/colorized frames.
  - [x] Stock button texture templates and inherited font styles; normal,
    highlighted and disabled captions. Verified 66 tests and native menu,
    macro panel, hover/click and disabled-button screenshots.
  - [x] Shared rich labels: inline texture size/crop/offset, color runs, literal
    escaping, native width measurement, wrapping and scaling. Verified 67 tests
    and native options/category, Cyrillic chat, colored/icon labels and plain-text reset.
- [x] 2. Control behavior: movement/clamping, text alignment, region APIs and button states.
  - Native movement/resizing with bounds and screen clamps; shared dynamic/XML
    region anchors and size queries; horizontal/vertical text alignment, shadows,
    spacing and wrap controls; hit insets and disabled/pressed button input.
    Natural texture dimensions and unanchored-region visibility are retained;
    automatic text bounds reserve a physical pixel for fractional-scale glyphs.
    Verified 70 tests, 84 native probe steps and 22 rendered screenshots at
    1280x720 and 1920x1080, including original menu/video panels.
- [x] 3. Spellbook/class windows: hidden spells, ranks/tabs, talents, glyphs and specializations.
  - [x] Spellbook visibility, SkillRaceClassInfo grouping, alphabetical tabs,
    independent highest-rank indices and real spell-slot lookup. Automation:
    71 tests plus focused slot regression passed; native 21-step run verifies
    original general/class pages, tooltip, rank views, scaling and dragging into
    the active stance bar with the server action slot restored. Five screenshots.
  - [x] Talent wire state: player/pet payloads, two specs, free points, per-spec
    glyphs, atomic validation and typed change events. Verified 72 tests and native
    autologin assertions against authoritative player update fields, plus two screenshots.
  - [x] Original talent API/panels: DBC-backed tabs, player/pet ranks, per-spec
    previews, prerequisite/point validation, single and batch learning, spec
    activation requests and current/next rank tooltips. Fix independent anchor
    axes, editable check textures and scroll-child clipping/culling needed by
    these panels. Verified 75 tests and native learning/preview/reset/confirm;
    29-step learning run plus 22-step final run verify original panels, last tier,
    tooltips and restored zero talents/11 free points. Nine rendered screenshots.
  - [x] Slider thumb rendering/input: original vertical direction, XML range,
    default and step inheritance, exact numeric callbacks, native pointer drag,
    disabled input and editable/replaced/removed thumb regions. Verified 76 tests,
    targeted regressions and 46 native steps/10 screenshots at 720p and 1080p.
  - [x] Shared texture desaturation and arbitrary UV coordinates: preserve styles,
    alpha, cropped/flipped/rotated coordinates, additive modes and portrait masks
    through texture replacement. Own reproducible UI materials contain no game
    images. Verified 77 tests, focused highlight regression, 14 native steps and
    four screenshots including grayscale locked talents and circular portraits.
  - [x] Glyph metadata/socket APIs, targeting/application/removal and original panel.
    Real item targeting validates socket type/unlocks, item position and active spec;
    Escape cancels without consuming items. Apply/remove wait for server state.
    Texture templates retain real timed Alpha/Translation groups and parent keys;
    shared hit testing refreshes animation-invalidated geometry without false leave
    events. Spell descriptions evaluate numeric DBC expressions safely, and wrapped
    tooltips measure native text. Verified 81 tests plus focused regressions;
    final native 29-step use/cancel/apply/remove run and six nonempty screenshots
    show correct tooltips and restore all glyphs/items. No glyph/animation Lua errors.
  - [x] Live spell-rank replacement and complete class-window regression.
    Handle both learned and superseded spells: retain independently learned
    caster ranks, remove superseded inactive ranks, upgrade matching buttons and
    persist every changed slot. Numeric all-slot notifications refresh stance,
    auxiliary and paged bars. Verified 82 automation checks, native learning and
    saved upgraded actions after relog, then removal of the QA rank and restored
    rank-one button, talents and glyphs. Five rendered before/after screenshots.
- [x] 4. Inventory: split/delete, compare/try-on, merchant/bank/mail/trade round trips.
  - [x] Stock split-control text input and XML texture defaults: native viewport
    character events reach the top visible keyboard frame without stealing editor
    input. Digits, arrows, backspace, Enter and cancellation use original Lua.
    Unanchored XML textures stretch to the owner after inheritance, including
    explicitly sized backgrounds; Lua-created regions retain explicit positioning.
    Verified 84 tests and native 29-step/six-screenshot split/character/book/menu
    regression with the split panel and its number correctly aligned.
  - [x] Item cursor identity, actual split/merge operations and delete confirmation.
    Bind selections to source GUID/position, reject replaced or reduced stacks,
    preserve partial quantities during autostore and byte-sized destroy requests,
    and support full-stack selection/cancellation. Held items expose lock state;
    numeric bag events refresh visible counts. World drop opens the original
    quality-aware delete dialog, and Escape releases a selection. Verified 85
    tests plus native 36-step split/cancel/7+3/merge/delete-cancel/delete-confirm
    cycle and four nonempty screenshots. QA cloth restored to zero in server DB.
  - [x] Equipped-item comparison: original shopping-tooltip Lua, correct item
    name/link tuple, 3.3.5 equipment masks and dual-slot order, signed template
    stats/DPS/armor and automatic modifier/preference updates. Retain mixed
    tooltip row order, anchor adjustments and minimum widths; clear old contexts.
    Verified 86 automation tests and a native 20-step run/three screenshots for
    shield vs two-hander, armor gain, preference off and spellbook regression.
    Equipment is unchanged; comparison preference restored after verification.
  - [x] Independent character/dress-up model previews: build MPQ-backed UI actors
    with real customization/equipment, preserve per-slot try-on choices and handle
    two-handed/offhand replacement. Stock control-click, rotation buttons, Undress,
    Reset and reopen work without modifying world meshes or server inventory.
    Model scale is independent of frame layout; transparent HDR captures retain
    the original backdrop and fit physical mesh vertices, not animation bounds.
    Handle frames created before the network player and release hidden UI actors.
    Verified 87 automation tests plus focused regressions, native 26-step/six-image
    run with full-body paperdoll, shield/robe/boots, reset and unchanged gear/money.
  - [x] Shared FrameXML text alignment and texture replacement layout: retain
    original centered defaults, font-object alignment inheritance (including addon
    font definitions) and explicit per-region overrides. Preserve stretched texture
    anchors when setting a new image; canvas offsets are not natural file sizes.
    Native texture diagnostics expose real geometry, resources, UVs and opacity.
    Verified 88 tests and native 20-step/four-image character/dress-up/book/menu
    regression: centered titles, left spell labels and visible equipment/empty-slot
    icons with positive geometry. Natural image dimensions remain correct.
  - [x] Merchant protocol and authoritative cache: full GUIDs, sparse server slots,
    complete buy/buy-in-slot/buyback/repair requests, stock acknowledgements and
    separate buy/sell error results; direct interaction for plain vendor NPCs.
    Purchases use complete 21/29-byte requests; sales use uint32 counts (20 bytes),
    including stacks above 255. Stock and balances wait for server updates.
  - [x] Original merchant window, purchase/sale/buyback/repair server state.
    Original goods, buyback, stack selection, target bag slots, repair cursor and
    individual/all/guild repair APIs use cached server items and DBC costs.
    Refund quotes retain sparse token costs and online-played-time expiry;
    pending quotes cannot silently sell refundable items. Fix full guild-rank
    records, offline members and repair allowance queries. Render carried icons,
    stack counts and contextual cursors in engine captures; restore model brushes
    after static buyback art. Equipment highlights check real requirements.
    Verified Windows build, 91 automation tests plus focused regressions, native
    45-step/five-image buy/sell/buyback/buy-in-slot/cancel cycle and controlled
    individual repair of a temporary weapon. Server DB confirms original money,
    equipment, durability, bags and position restored; QA items removed.
  - [x] Original bank with authoritative deposit/withdraw, explicit slot drops,
    split/merge, bag-slot prices and purchase confirmation/result handling.
    Bind the server banker before opening FrameXML; support bank-bag inventory
    IDs and reject cached bank operations after close. Stock numeric bank events
    refresh icons/counts and slot availability. Nested virtual attributes no longer
    suppress concrete child frames, restoring the stock Purchase button while
    preserving top-level templates. Verified Windows build, 94 automation tests
    plus focused server-acknowledgement regressions, and a native 38-step/five-image
    bank-service cycle including the actual insufficient-funds response. Successful
    purchase/full-slot updates are tested in isolation; the live bankSlots value
    remains zero. Server DB confirms all original item GUIDs, counts, durability
    and money unchanged, with an empty bank after the round trip.
  - [x] Original mailbox and authoritative send/read/take/return/delete handling.
    Original inbox/composer, stationery and template subjects/bodies, sender names,
    currencies, attachment icons/tooltips, reply/invoice metadata and pending-mail
    notification. Serialize commands by message/item GUID and apply complete
    matching acknowledgements; preserve valid cache on truncated packets. Lock
    outgoing item identities, split real stacks into available carried bag space
    and require refund consent. Restore stock editor fonts/colors/focus, portrait
    name overloads and tooltip reset behavior. Verified Windows build, 97
    automation tests, focused parser/return/copy/automatic-collection cases, an
    86-step/14-image native receive/read/take/delete/composer/split/self-error
    cycle and a final 25-step/three-image money-tooltip cycle. Positive send,
    return and permanent-copy acknowledgements are isolated tests; live mail
    goes only to the test character itself. Original inbox message, item GUIDs,
    counts, durability and money are preserved; temporary QA mail is removed.
    See [mail support](Docs/Mail.md).
  - [x] Original trade window, local offers and authoritative transfer/accept/cancel.
    Match the original client: local offers/locks update after validated requests;
    AzerothCore sends extended snapshots to the counterpart. Inventory and money
    only change on server updates. Parse complete sparse records/state indices,
    preserve physical item identity, wait for real split stacks and cold metadata,
    revoke consent on changes and support money cursors/service-target packets.
    Original fields, counts, icons, tooltips, binding/replacement warnings and
    cancel/results are wired to FrameXML. Verified Windows build, 99 automation
    tests (two existing warnings), a native 74-step/seven-image completed exchange
    and return, then 27-step and 31-step final split/cancel/count/geometry checks.
    QA peers use native authentication/Warden and are deleted through the server;
    original inventory and zero money are verified after each run. See Docs/Trade.md.
- [x] 5. Chat/combat/macros: hyperlinks, remaining combat events and macro execution families.
  - [x] Native chat hyperlink areas from real text blocks, original click/hover
    signatures and default hyperlink-only mouse input, including wrapped links.
    Original item/spell references and player whisper editor; real GetSpell tuple,
    header control spacing and optional texture colors for ChannelFrame bootstrap.
    Verified Windows build, 100-test regression, added tooltip/geometry/color cases
    and two native 26-step/four-image runs. See Docs/ChatLinks.md.
  - [x] Channel membership/roster APIs and original channel-window state.
    Server-confirmed joins/leaves, atomic member lists/watch updates, local
    channel numbers, chat-window filters and moderation requests. Original
    categories, collapse/selection and owner roles; viewport-local cursor and
    nil-relative-frame SetPoint fixes restore stock context menus. Verified
    Windows build, 103-test regression, focused geometry/API checks and native
    private-channel round trips with rendered roster/chat/menu captures.
    Zone channel selection depends on the actual area resolver in stage 6.
  - [x] Remaining combat-log event families and original formatter integration.
    Periodic/resource/aura/cast/failure/miss/interrupt/dispel/shield/split/execute,
    enchantment/party-kill/instant-kill and building events, plus actual totem and
    gas-cloud death types. Atomic multi-effect/aura records, full spell-go target
    GUIDs, receipt-time flags, spell filters and original reverse/unfiltered cursor.
    Localized failure tokens and DBC named description formulas. Verified Windows
    build, 104-test regression, focused families/filter/metadata cases and native
    periodic healing, application/refresh/removal, cast rejection, links and reload.
  - [x] Advanced macro execution families and acknowledgement-driven sequences.
    Original MPQ sequence/random managers, matching spell/counter acknowledgements,
    target/combat/time/modifier resets, dynamic action icons and additional
    conditions. Native item-target/equipment/aura/form/cast/channel commands,
    typed cast events and distinct channel cancellation packets. Verified Windows
    build, 106-test regression (two existing warnings), focused request/reset
    checks and a native 35-step/five-image round trip with exact fixture cleanup.
    See Docs/Macros.md.
- [x] 6. Maps: points of interest, tracking, interior minimaps and original map bootstrap.
  - [x] Resolve actual zone/subzone from streamed terrain areas and join/replace
    built-in zone channels using their real DBC definitions and server replies.
    Centre-offset chunk coordinates, player-position resolver retained on reload,
    complete server-area fallback, real territory/flight flags and actual zone
    events. Preserve channel identities/ordinals across normalized names and
    replacements; respect explicit leaves and city-only Trade eligibility.
    Verified Windows build, 108 regression tests (two existing warnings) and a
    native 16-step/three-image roster/leave/rejoin/reload run with exact fixture
    restoration. See Docs/Areas.md and Docs/Channels.md.
  - [x] Server near teleports: actual 12340 MSG_MOVE_TELEPORT_ACK request and
    packed acknowledgement, atomic complete MovementInfo, shared actor/network
    position, capsule feet placement and inverse login/movement facing. Observer
    notifications remain distinct. Verified Windows build, 107 regression tests
    (two existing warnings), optional/truncated/invalid packet checks and a native
    two-metre server round trip with two rendered captures and exact position
    restoration. See Docs/Movement.md.
  - [x] Original world map: stock FrameXML bootstrap/panels, actual continent and
    localized zone selection, physical hit masks and transforms, explored
    overlays, dungeon floors, player arrows/ping, landmarks/gossip and real
    server quest POIs/polygons/tooltips. Corpse/release packet caches and strict
    malformed-packet handling; scoped scroll layout and indexed child traversal
    keep the map responsive. Verified Windows package, 111 regression tests
    (two existing warning tests), final focused API checks and 41 native steps
    with nine inspected captures, sub-second opening, an actual floor-button
    click, objective toggles and ReloadUI. Temporary quest and original
    position/UI were restored exactly. See Docs/Maps.md.
  - [x] Original minimap tracking: class-filtered learned spells and common
    services, real server quest dots, resource locks, mailboxes, loaded group
    members and pets, dot tooltips, original ObjectIcons UVs, stock zoom radii,
    rotating tiles/compass/player arrow, world-coordinate local/group pings,
    and character preferences retained across ReloadUI. Atomic questgiver,
    gameobject-query and ping packet caches. Verified Windows package, 113
    regression tests (two existing warning tests), focused tooltip/API checks
    and a final 31-step/six-image native menu/selection/zoom/ping/rotation/reload
    route; all images validated and inspected. See Docs/Minimap.md.
  - [x] WMO interior maps: actual root/name-set/group identities and room portal
    graph, collision-owned location, WMO area/room names, geographical zone
    retention, DungeonMapChunk floor resolution and current-zone auto selection.
    Original half-yard tiles and borders, portal eligibility/depth and room
    ordering; separate indoor/outdoor zoom and reload state. Verified Windows
    package, 115 regression tests (three warning tests, the same optional-DBC
    and fixture-size warnings), final focused checks and a 26-step/four-image
    native main-hall/upper-room/reload/outdoor round trip. The guarded route
    restores original position/UI and verifies unchanged health, inventory,
    money, level, XP and exploration. See Docs/IndoorMinimap.md.
- [x] 7. Group/special windows: party/loot, PvP, dungeon finder and achievements.
  - [x] Restore NPC/player portrait captures with authored M2 cameras and the
    runtime head-socket cache. Verified Windows build, 117 regression tests
    (three existing warning tests), corrected fixture and final two-test check,
    and an 11-step/three-image NPC/animal/ReloadUI route; see Docs/Portraits.md.
  - [x] Correct unit-frame reactions and selection colours from faction
    templates, directed reputation/At War, forced reactions, ownership, group,
    duel teams and PvP eligibility. Atomic forced-reaction packets; original
    party/pet membership API shapes. Verified Windows build, 119 regression
    tests (three existing warning tests), four final focused checks and a
    14-step/three-image native friendly/neutral/ReloadUI route with actual
    name-background colour assertions. See Docs/UnitReactions.md.
  - [x] Complete original party/raid frames, remote member state and group controls.
    Atomic roster/full/delta stats; remote players/pets and map positions; focus,
    typed ready checks and acknowledged controls. Original template parenting,
    name-label draw order, XML initializers and bounded Lua collection. Windows build, 124-test
    regression and a final 55-step/six-image native route; see Docs/Groups.md.
  - [x] Select terrain from the server's Map.dbc ID before world entry, discard
    stale map reads and finalize at most one terrain tile per tick. Verified
    Kalimdor login, grounded movement and a server-confirmed loot-roll win;
    four focused checks pass without warnings. See Docs/Maps.md.
  - [x] Complete loot slots, roll windows and master-looter selection.
    Stable money/item rows, bind prompts, eligibility/countdowns, votes/results,
    real candidate menus, confirmed chat receipts and saved auto-loot settings.
    Server-owned corpse position/lifetime. Windows build, 129-test regression,
    a 126-step/eight-image group route and 39-step/three-image coin/auto route;
    disposable accounts removed and existing characters unchanged. See Docs/Loot.md.
  - [x] Stream large WMO cities and wait for their building collision at login.
    Stormwind's 286 groups no longer hit the old 100-group skip. Nearest-first,
    one-group-per-frame jobs and bounded object starts keep streaming responsive.
    Verified 134-test regression and a native tabard/vendor route inside the
    loaded Stormwind shop. See Docs/Maps.md.
  - [x] Complete guild/inspect/tabard panels and their server-backed state.
    Atomic guild/inspect/emblem packets, original roster/rank/info/log controls,
    remote equipment/talents/honor and server-confirmed tabard customization.
    Windows build, 134-test regression and focused final checks; 78-step guild
    and 45-step physical tabard routes with 13 validated, inspected captures.
    Disposable accounts/guilds removed, existing characters unchanged.
    See Docs/GuildInspectTabard.md.
  - [x] PvP/battleground panels and tested queue, status and scoreboard messages.
    - [x] Verified subzone marker entry and exit on the realm (190) and faction lookup, battleground and inactivity checks on the selected units in Editor.
    - [x] Original browser/honor tabs, NPC arena queue, team roster controls,
      typed queue/score/world-PvP packets and live arena unit events. Verified
      Windows build, focused protocol/UI checks, 40-step BG queue and 47-step
      arena-team routes with 12 validated, inspected captures. See Docs/Pvp.md.
    - [x] Verify rendered multiplayer matches, invitation entry and final scores.
      Verified native 107-step four-account skirmish with nine inspected
      captures: physical action/entry/unit/leave buttons, live health bars,
      compact tooltips, frame options, final scores and return to the world.
      - [x] Load the new server map and collision on far transfers; preserve
        quests/inventory, clear old visible objects and acknowledge world entry.
  - [x] Complete dungeon-finder browsing, role/queue/proposal state and controls.
    - [x] Load original dungeon/group definitions and authoritative locks/rewards;
      restore the original browser, roles and queue controls.
      Verified Windows build, packet/catalog automation and a native 40-step
      queue/cancel route with six validated and inspected captures. See
      Docs/DungeonFinder.md.
    - [x] Complete role checks, five-player proposals, teleport and group controls;
      verify native disposable multiplayer routes and rendered screenshots.
      - [x] Premade role checks, accepted/declined proposals, original ready
        status and minimap teleport controls. Verified six focused checks and
        a 127-step five-account route with nine inspected captures and three
        explicit Unreal garbage collections between map transfers.
      - [x] Verify separate-player matchmaking, vote kicks, backfill and random
        completion rewards through rendered multiplayer routes.
        Verified eight focused checks and a 135-step five-account route with
        twelve inspected captures: separate queues, both vote outcomes, reason
        popup, replacement, real completion reward/tooltip and return.
      - [x] Load WDT global WMO maps and hold world entry until their collision
        is ready (required by Stockades/Ragefire Chasm dungeon transfers).
        Verified build, five focused checks and a native 30-step route through
        Stockades/Ragefire/world with three inspected, nonempty captures.
    - [x] Complete original raid-browser listings, search results and controls.
      Verified five focused checks and an 80-step two-account rendered route
      with eight inspected captures: original dropdown/choices, live solo/group
      listings, comment updates, role/group tooltips, sorting, refresh, invite,
      listing/unlisting and focus-driven comment submission.
    - [x] Fix stock character-frame bootstrap identity and timed notification
      fading discovered during the dungeon-finder routes.
      Verified six focused checks and a 21-step native route with four
      inspected captures. See Docs/MessageFrames.md.
  - [x] Complete achievements, criteria, tracking and comparison state.
    Original catalog/categories/ranks, authoritative snapshots and criteria,
    statistics, points/dates/icons, numeric earned notifications and chat links,
    per-character tracking/restoration and isolated player comparisons.
    Verified Windows build and 146 regression checks (142 clean, four previously
    recorded warning cases), native 84/89-step routes at 1280x720/1920x1080,
    and 23 validated, inspected captures. Tracking survives ReloadUI; server
    completion removes it and actual chat links open the original tooltip.
    Next-iteration verification confirmed the clean published package: 888
    matching source files, no extra sources or local patches, identical staged/
    packaged/installed executables, restored fixtures and no clients online.
    See Docs/Achievements.md.

- [x] Stock options category placement and text: numeric-offset SetPoint overloads, runtime $parent references, constrained description wrapping, and XML markup rendered without asset paths while Lua keeps original strings. Verified 64 automation tests and native category clicks, character/spellbook windows and rendered screenshots.
- [x] Stock FrameXML visibility: preserve hidden branches during parent Show/layout, respect explicit hidden=false, remove frame-name and Flash overrides. Verified 63 automation tests, native action-bar options/window clicks and rendered screenshots at 1280x720 and 1920x1080.
- [x] Load real Blizzard FrameXML from MPQ (action bars, minimap, chat, unit frames, buffs, bags)
- [x] Full addon loading from Interface/AddOns/
- [x] Font rendering with WoW .ttf fonts (in progress — P7 agent)
- [x] FrameXML child `OnLoad` bootstrap stability (preserve frame Lua objects across creation/compile, seed parent IDs before child `OnLoad`, keep RuneFrame bootstrap alive without reintroducing Lua heap blowups)
- [x] Secure attribute delegate dispatch for Blizzard dropdown bootstrap (`SetAttribute` now drives `OnAttributeChanged` so `UIDROPDOWNMENU_INIT_MENU`/unit popup dropdowns initialize)
- [x] Unit relationship API parity for Blizzard unit popup bootstrap (`UnitCanCooperate` and shared friend/hostile resolution for party/target dropdown setup)
- [x] UnitPopup utility API coverage for RAF/loot/difficulty gates (`IsReferAFriendLinked`, `GetOptOutOfLoot`, `HasLFGRestrictions`, `GetInstanceInfo`, `CanChangePlayerDifficulty`)
- [x] RAF summon helper API coverage for UnitPopup/FriendsFrame (`GetSummonFriendCooldown`, `CanSummonFriend`, `CanGrantLevel`, `SummonFriend`, `GrantLevel`)
- [x] Video options dropdown API shape parity (`GetMultisampleFormats`, `GetRefreshRates`, and no-op setters return the types Blizzard expects)
- [x] FrameXML animation-object global exposure for tutorial callouts (named `<Animations>` descendants resolve `$parent`, register in Lua, and support `Play`/`Stop`)
- [x] Show the original quest-completion tutorial using the realm's account flags, the saved Help preference and actual inventory readiness. Packaged scenario 77 verifies both Help settings, a full client restart, an adjacent tutorial, and its Close button over an open quest window.
- [x] Frame hover hit-testing parity for `IsMouseOver` (Lua method routes through cached frame rects and cursor position with WoW-style top/bottom/left/right offsets)
- [x] UIParent arena layout stub parity (`GetNumArenaOpponents` returns a safe non-arena default for watch-frame placement)
- [x] Scoped XML `OnLoad function="..."` parity for LFR browse bootstrap (`LFRBrowseFrame_OnLoad` is allowed without reopening broad handler compilation)
- [x] Logged-in FrameXML script override parity (same-event merged template handlers now use WoW-style override behavior; verified chat edit boxes, GM chat bootstrap, target spell bars, and casting bars survive world login)
- [x] Blizzard utility global parity for logged-in addon boot (added `table.wipe`, `CombatLogResetFilter`, and `CombatLogAddFilter`; verified GM chat loads cleanly and combat log advances to `CombatLogGetNumEntries` after world login)
- [x] Blizzard combat log cursor API parity for logged-in addon boot (added `CombatLogGetNumEntries`, `CombatLogGetCurrentEntry`, `CombatLogSetCurrentEntry`, and `CombatLogAdvanceEntry`; verified Blizzard combat log loads through world login and the logged-in screenshot stays valid)
- [x] Blizzard combat log entry tuple parity for quick-button refiltering (combat log current-entry helpers now return the WotLK `timestamp, event, sourceGUID, sourceName, sourceFlags, destGUID, destName, destFlags` tuple Blizzard_CombatLog expects)
- [x] Blizzard combat log object-flag helper parity for quick-button refiltering (`CombatLog_Object_IsA` now follows WotLK composite combat-log mask rules, the logged-in Blizzard_CombatLog quick-button path loads cleanly, and the delayed screenshot fired after world login)
- [x] Lua `TargetUnit` parity for bindings and unit-frame clicks (implemented WotLK-style unit-token resolution for bindings and unit-frame click paths, including chained `...target` tokens and name fallback; verified with editor build, game build, automation, and a delayed post-login screenshot)
- [x] WoW `RegisterForClicks` parity for Blizzard button down/up semantics (button click-edge registrations are now stored in the frame manager, `OnClick` receives a real Lua boolean `down` value, and gameplay controller UI clicks route through press/release semantics; verified with editor build, UI automation, game build, and a delayed post-login screenshot)
- [x] Character creation 3D preview with original Wrath customization arrows (functional verification at 2778f93: 193 tests, 3 server creation routes and world login; rendering update 6a49288: 36 reviewed captures across 10 races and both genders, four calibrated grey patches and 12 screen cycles)
- [x] Stock Wrath character selection layout and race/class scenes at 6a358e8: original MPQ art/fonts/strings, full enum appearance/equipment, single-click selection and double-click/Enter entry, retained GUID, typed deletion confirmation and duplicate-action guards. Verified published installed package, 25 individually reviewed offline captures across all races/genders and empty/single/full lists, real Slate input guards and 26 cleaned screen cycles; account actions were spies, with no server login or database access. Full logic/server regression was not rerun for this update.

- [x] Correct character-selection layout against the user's original-client reference: restore the list backdrop, separate rotation/entry hit areas and realm/header controls, use outlined stock text sizes and fixed row line heights, and bound long realm names. Published 0e81827 plus e14f823; verified Editor/Game packaging and the installed published package, 24 individually reviewed captures (8 cases in 1280x900, 1280x720 and 1024x768), 27 cleaned screen cycles and real Slate input guards. Covered full/four/nine/single/empty lists, bright/dark scenes, long realm names and typed deletion confirmation. All account actions used spies, without server login or database access; full logic/server regression was not rerun.

- [x] Replace the approximate character-deletion popup with the original CharacterDeleteDialog structure: source DialogFrame art, warning icon, native colour runs, dynamic 512-wide layout, 130x32 input and 220x40 Okay/Cancel buttons. Published/installed 06ad24c; verified Editor/Game packaging, 21 individually reviewed offline captures (7 cases in 1280x900, 1280x720 and 1024x768), repeated GC/screen cleanup and real Slate guards including Enter on focused Cancel with valid DELETE. Scene brightness is preserved. All account actions used spies, with no server/database access or real deletion. This verifies the modal update, without claiming whole-screen pixel parity or a fresh full logic/server regression.

- [x] Align the original additive character-selection highlight around all three text lines. Commit 4719946 built, installed and published to main with explicit user approval; 15 final captures individually reviewed at 1280x900, 1280x720 and 1024x768, with 18 cleaned screen cycles. First/middle/last rows, selected-plus-hovered rows and selection beneath the deletion dialog verified using synthetic appearances and real Slate input guards. Paired captures check the original additive colour without changing the scene. No server/database access or full logic regression; whole-screen pixel parity is not claimed.

### P9: 3D Login Screen Backgrounds
- [x] Classic portal preview with the local UI_MainMenu M2, its stonework, two point lights and separate ambient and directional sources.
- [x] Burning Crusade portal preview with the local Outland model, three point lights, title music and expansion logo.
- [x] Wrath retains the Icecrown scene, the dragon sequence and the working login form. Switching previews preserves the draft and cancels pending login callbacks.
- [x] Use the cameras in the installed M2 files. Classic and Burning Crusade have fixed positions, while Wrath supplies 93 position keys. All three tracks use the original SoundEntries records. See [login scenes](Docs/LoginScreen.md).

The two earlier tabs are previews. Only the Wrath client protocol is implemented.

---

## Test Infrastructure

- [x] Verify pet slot changes under a stationary pointer, minimap terrain on the first frame, login event ordering and persistent gameplay subscriptions. See [world entry checks](Docs/WorldEntry.md) for the offline and local realm boundaries.
- [x] Chain frame scripts through HookScript and evaluate named modifier bindings, left and right modifier transitions and pet combat in macro commands.

- [x] Run Windows checks with `Scripts/Verification/Invoke-EditorChecks.ps1`. The fast default covers all nine tests with previous warnings. Use `-Tests WowUnreal` for the full suite with offscreen D3D12 texture validation. Warnings, failures, skipped tests and missing requested groups fail the run.
- [x] Validate [macro presentation](Docs/Macros.md), pet and possession tooltips, delayed XML parents and quest tracker items. See [the December follow-up](Docs/DecemberFollowup.md) for the exact scenarios and remaining limits.
- `./run_game.sh` — Login screen (credentials prefilled)
- `./run_game.sh --autologin` — Auto-login with first character
- `./run_game.sh --autologin --createchar` — Create new char + enter world
- `./run_game.sh --build` — Build first, then launch
- `./Scripts/run_map.sh <MapName>` — Launch specific test map
- `./Scripts/run_model_viewer.sh` — Model viewer with orbit camera
- Network test: `-testscene=network` (headless E2E)

### Wrath movement and social packet regressions

- [x] Send start and stop events for forward, backward and strafe input. Verify
  the backward start and stop in the observing player's session on the local realm.
- [x] Acknowledge flight permission changes with the mover's current state and the
  server counter. Verify revocation in the air, descent and the next ground jump,
  including cancellation of a flying mount aura.
- [x] Load populated friend and ignore lists. Verify online presence, the last known
  zone at disconnect, persisted notes after a second login and removal from both lists.
- [x] Equip, overwrite and delete a saved set through the stock equipment manager.
  A second login verified the persisted equipment and set list.
  [Native equipment run](../../logs/wowunreal-packet-audit/phase4/p4-equipment-final/result.json)

### Player-facing Wrath packet coverage, November 29

- [x] Implement party rolls and loot preferences, voluntary PvP, pet action-bar editing, totem replacement and dismissal, quest history and failure messages, opening inventory items, spirit-healer resurrection, books, world inscriptions and saved letters. The installed Windows client exercised 24 new packet directions against the paired realm, including two letters with the same item entry and different text. [Scenario results and packet directions](../../logs/wowunreal-packet-audit/20261129-native-final/release-coverage.md)
- [x] Close the conversation when its NPC leaves view. At the Goldshire graveyard the dialog closed in the same frame as the healer disappeared after resurrection. [Timing and in-game capture](../../logs/wowunreal-packet-audit/20261129-native-final/spirit-healer-release-final/initial/resurrection-dialog-observation.json)

### Party quests, socketed gems and vehicles

The installed Windows build `082D273AB038` passed seven native scenarios across eight sessions and 390 steps. All 175 selected Editor tests passed, seven with warnings. The ordinary 893-direction census gained 22 tested client paths and has 231 directions open. [Native results](../../logs/wowunreal-packet-audit/20261129-party-gems-vehicles/native-verification.json) · [Packet coverage](../../logs/wowunreal-packet-audit/20261129-party-gems-vehicles/release-coverage.md)

- [x] Share quests in both directions through the original group journal, show the recipient's progress and report acceptance, refusal and already-held quests. Report declined group invitations to the inviter.
- [x] Socket bagged and equipped items with the stock socketing panel. Respect the meta socket restriction, apply the matching-colour bonus and retain the server's enchantments on relog. Read the correct one-based combat rating index and the level coefficient used to display it.
- [x] Board a spell-click vehicle or a party member's passenger mount. Route motion through the authoritative mover, animate the local and observed riders at their model attachments, and restore the player controls and camera after exit. For the Mekgineer's Chopper, deploy the sidecar model's occupied-seat animation independently of the driver's pose.
- [x] Show and interact with the original vehicle action bar and seat indicator. Resolve sparse seat numbers for both the stock seat buttons and the previous/next seat bindings. [Original FrameXML and baseline evidence](../../logs/wowunreal-packet-audit/20261129-party-gems-vehicles/vehicle-framexml-audit.md)
- [x] Acknowledge a server-directed reboarding with the confirmed vehicle GUID and physical seat. The previous Windows build accepted the first click and then ignored the next-seat key. The corrected seat-switch sequence passed all 82 steps. [Seat change and acknowledged position](../../logs/wowunreal-packet-audit/20261129-party-gems-vehicles/vehicle-seats-wave4-final-r6/initial/vehicle-reboard-ack.json)
- [x] Use the realm's vehicle spell slots for the driver. On a Demolisher the original buttons cast Hurl Boulder and Ram, the pitch controls change the actual launch angle, and the projectile starts at the model's authored position. An early repeat of Ram shows the realm's refusal and the original four-second cooldown expires. The player action buttons and camera return on exit. [Installed client and all 32 checks](../../logs/wowunreal-packet-audit/20261129-party-gems-vehicles/vehicle-motion-wave4-final-r6/result.json)
- [x] Localize unlimited spell range through the stock tooltip string. The mounted Hurl Boulder tooltip displays “Unlimited range” while Ram keeps its seven-yard range. [Hurl Boulder](../../logs/wowunreal-packet-audit/20261129-party-gems-vehicles/vehicle-motion-wave4-final-r6/initial/03-vehicle-hurl-boulder-button-and-tooltip.png) · [Ram](../../logs/wowunreal-packet-audit/20261129-party-gems-vehicles/vehicle-motion-wave4-final-r6/initial/05-vehicle-ram-button-and-tooltip.png)

### Temporary enchants, timed items and moving transports

Installed Windows build `FC616577A3B7` passed seven new scenarios over nine sessions and 262 steps. All 183 selected Editor tests passed, seven with existing warnings. Five new ordinary packet directions bring the remaining queue to 226 of 893. [Native results and coverage](../../logs/wowunreal-packet-audit/20261129-enchants-ships-lifts/release-coverage.md)

- [x] Sharpen both weapons, restore their remaining time on login and remove either hand’s temporary enchant through its stock HUD button. Retain permanent enchants and display each weapon’s visual at its authored model attachments. Scourgebane expired naturally after 300.3 seconds on the same drawn dagger. The stock Z binding cycled through melee, ranged and sheathed modes. [Visible effect and attachment measurements](../../logs/wowunreal-packet-audit/20261129-enchants-ships-lifts/route-145-r3-native-key/initial/weapon-enchant-observation.json)
- [x] Show remaining item time in the stock tooltip while the pointer stays still. The realm removed Dark Brewmaiden’s Brew after twenty seconds. Sam’s Tome retained its remaining time on login. [Item lifetime measurements](../../logs/wowunreal-packet-audit/20261129-enchants-ships-lifts/route-144-r3-final/initial/item-lifetime-observation.json)
- [x] Render and move ship decks and lift platforms from their original models and DBC routes. Board and disembark by moving across the physical edge. Walking and jumping on the ferry preserve the passenger attachment. The Thunder Bluff lift carried the character down to the lower landing. On the Menethil–Theramore crossing the client retained the same ship and deck-relative position through the worldport, then returned to ordinary foot movement at the pier. [Crossing and position measurements](../../logs/wowunreal-packet-audit/20261129-enchants-ships-lifts/route-146-r3-gangplank/initial/transport-measurements.json)
- [x] Restore the stock warrior stance tooltips after a real lift ride exposed a Lua error on hover. All three forms, the unused slot and compact display passed in the installed client. [Native tooltip verification](../../logs/wowunreal-packet-audit/20261129-enchants-ships-lifts/route-147-r3/result.json)
