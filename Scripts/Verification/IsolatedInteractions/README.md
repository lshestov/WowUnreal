# Isolated interaction probes

Run the generators with Python 3 from this directory. They write GameplayProbe JSON and leave realm setup and client launches to the test runner. Use disposable characters on an isolated Wrath realm with the English client UI. The examples use fictional character names.

Launch each JSON with the Windows Development client and `-gameplayprobe=<route.json> -WowPacketAudit`. Use the route's `character` for login, set its `output` to a separate capture directory, and keep each client's log. The native wrapper supplies credentials, output and the normal logout steps. Check the probe result, screenshots and `qaPacketFrames` in the same run.

## Guild vault

Use two disposable members of the same guild, within 5 yards of entry 187329 in the Stormwind bank. Start each route in a fresh session with the designated character. The JSON deliberately omits character names. Inject the actor at launch. The two test roles must be the guild leader and an ordinary member without deposit rights.

Use a balance of 123456 copper. Give the member a daily allowance of three untouched stacks on Supplies and no access on Reserve. The table uses one-based Lua indices.

| Tab | Name | Icon suffix | Slot | Item | Count |
| --- | --- | --- | --- | --- | --- |
| 1 | Supplies | INV_Misc_Bag_10 | 14 | 2592 | 7 |
| 2 | Reserve | INV_Misc_Coin_01 | 14 | 2589 | 11 |

Keep all other slots empty. Run `239-guild-vault-member.json` then `240-guild-vault-leader.json`. Check the tab contents, permissions and money on the server before and after each run. Fail on any change.

## Unit name layout

Run `Invoke-OfflineHudCapture.ps1` from the parent directory with `-Name` set to a fresh capture name and `-Spec` set to the absolute path of `unit-name-ellipsis-offline.json`. Inspect the actual glyphs at all three capture points. The Lua checks still expect the complete string and its unshortened width.

## Party quest confirmation

```powershell
python -B make_party_quest_routes.py --recipient Dawnward --npc-accepter Ashwarden --output-dir party-routes
```

Place two eligible Alliance characters within interaction range of Royal Historian Archesonus in Ironforge. Both need level 50 or higher and no existing quest 3702 or party. The NPC spawn is 1753 on map 0 at `(-4861.04, -1016.93, 505.798)`. Example positions are `(-4859.37, -1019.65, 505.80)` for the recipient and `(-4859.98, -1018.63, 505.80)` for the NPC accepter, both facing `2.1293` radians.

Start the NPC accepter first. After its log shows `QA_MOVE quest-giver-ready`, start the recipient in a separate client profile. The recipient invites the other character, who joins and accepts the quest from the NPC. The background client invokes the active quest dialog's standard accept handler. The recipient clicks Yes in the resulting confirmation. Use `--decision decline` with fresh quest state to exercise No. `--fixture keeshan` uses quest 219 and Corporal Keeshan in Redridge instead. That alternate requires level 19 or higher and an available escort at spawn 17874 near `(-8756.77, -2187.12, 139.975)`.

## Guest leaves a personal calendar event

```powershell
python -B make_calendar_leave_routes.py --today 2026-12-13 --owner Ashwarden --guest Dawnward --guest-guid 0x102 --output-dir calendar-routes
```

Use the date shown by the realm calendar and the guest's player GUID, which the client exposes through `UnitGUID('player')`. Use an empty target day and start with no pending invitations. Follow the phase order in `calendar-manifest.json`, launching each listed character for its own session. The owner creates the event and invites the guest. The guest accepts, then uses **Remove Invitation** from the event's right-click menu in a new session. The owner verifies the remaining event and deletes it through the stock confirmation. The final guest session verifies absence. If a run stops early, reopen the exact event as its owner and delete it through the calendar.

The generator loads `../Calendar/calendar_route.py` from the repository. When running the draft from another directory layout, pass `--calendar-route <path-to-calendar_route.py>`.

## Onyxia raid lock confirmation

```powershell
python -B make_raid_lock_routes.py --character Dawnward --raid-save-id 42 --enter-at-portal --output-dir lock-routes
```

Use a level 80 character without a permanent bind and an ordinary raid led by a character already bound to the completed 10-player Onyxia save. Pass that save's numeric ID from the bound character's raid information. With `--enter-at-portal`, start the test character in Dustwallow Marsh beside the portal near `(-4747.17, -3753.27, 49.8122)`. The probe walks through the entrance and waits for the real warning. Omit the option when the isolated test runner prepares a login inside the save with a temporary bind.

The generator writes accept, decline and timeout routes. Use a fresh eligible character or fresh fixture state for each. Accept and timeout verify a permanent bind, while decline verifies return to Kalimdor without one. The server starts the stopwatch on entry. If loading consumes the warning window, repeat from fresh fixture state.

## Live vault updates

Run `python make_vault_sync_routes.py --output <directory>` with a disposable copy of the vault fixture above. Give the second tab a stored daily allowance of three and zero view rights for rank 4. Use guild Vault Packet QA, leader Bankkeeper and member Banktester at rank 4 (Quartermaster, rights 0x43). Start the leader at 10000 copper. The leader uses a Development-only probe with an opt-in flag and fixed operations. It requires a local test account with the QA_UI_ prefix and exactly one realm on 127.0.0.1 port 8085. The ordinary client supports withdrawing a full stack by right click. The leader’s scripted changes still require the isolated probe.

Take an offline snapshot of the disposable realm before starting. Start the observer first. Once its log contains `QA_MOVE sync-observer-ready`, run the leader route in a second profile. The observer should remain open through the deposit, rename, move, grant and all four inverse changes. Require zero observer writes and compare the final balances, rank rights, allowances and item positions with the original snapshot. The audit journal should record deposit and withdrawal. Restore the disposable snapshot after logout even if a run fails.

## Personal event edits

Run `python make_calendar_edit_routes.py --today YYYY-MM-DD --output <directory>` with the realm date. Keep the printed manifest and run its phases in order. Role 1 is the owner Bankkeeper and role 0 the guest Banktester. Start with no existing events or invitations and no character named Zzcalendrxqa. The generated title isolates each run. After each logout compare the server event ID, invite IDs and statuses with the previous phase. The update moves both stored times by 300 seconds. The stale editor must send no update. The owner removes the guest before deleting the test event. Confirm zero event and invite rows at the end.

## Spell control

Use a disposable level 40 human warlock named Banktester with spells 688, 126 and 1098. Start each independent fixture without a pet. The two Northshire routes run in order at approximately (-8949.95, -132.49, 83.53) on map 0. Keep permission to query the realm for positions using `.gps`. Give the warlock one Elixir of Dream Vision (9197). Run `imp-and-eye.json` then `dream-vision.json` with the restored imp. Compare its persistent pet row across logins. Check both the creature's movement and the stationary caster. The server temporarily removes the imp for Eye of Kilrogg. For Dream Vision its live GUID must survive.

Use a separate fresh warlock fixture in Ashenvale on map 1, near (2541, -2185, 197.5) facing 2.8 radians. Give it six Soul Shards (6265) and keep GM mode off during combat. Run `demon-replacement.json` with entries 3762 and 3763 in range. The final cleanup enables GM mode on this temporary character after the release capture to leave combat and log out. Discard the character and access grant afterward.

## NPC button in two windows

Use the quest 3702 positions above. Start Bankkeeper with `background-accept-giver.json`, then Banktester with `background-accept-receiver.json` after the ready marker. Keep the giver in the background. Require capture and release by the virtual user, an unchanged Windows foreground window and unchanged system cursor. Inspect the giver's single 16-byte `0189` request and both journals.

For a separate foreground check, reset the party and quest state. Use `foreground-accept-giver.json` with the same receiver. The giver needs a visible game window. Inspect the position and held-button observations. A visible window and a successful packet do not establish foreground ownership. Require `gameInForeground` as well as `insideGameWindow` and `onTarget` for that claim.

## Onyxia entrance

Run `python make_onyxia_entry_route.py --output <route.json>`. Use the 10-player raid fixture with Bankkeeper as offline leader, save ID 1 and one completed encounter. The guest Banktester must have no permanent bind. Start with a level 80 guest on Kalimdor at (-4747.17, -3753.27, 49.8122) facing 3.087 radians. Walk through area trigger 2848. Verify the ordered transfer packets, the loading and first ready frames, and the walkable start of the ramp using the floor survey. Compare its center with (29.1607, -71.3372, -8.18032) on map 249. After Leave Instance, check that the guest returned to map 1 and that only the leader has a permanent bind.

## Guild vault journals and item links

Run `python -B make_vault_journal_routes.py --output <directory>` with the isolated live vault fixture. Start with an empty audit journal, 123456 copper in the vault, 10000 copper on Bankkeeper, seven Wool Cloth (2592) in Supplies and eleven Linen Cloth (2589) in Reserve. Each stack starts in UI slot 14. Leave slot 13 empty on both tabs.

Add three items to Supplies before starting the disposable world. Item slots in the table are one-based. Enchantment indices in the item data are zero-based. Use the template's default durability.

| UI slot | Item | Test data | Expected bank tooltip |
| --- | --- | --- | --- |
| 10 | Soulcloth Vest (21865) | Enchants 3832 at index 0, 2728 at 3 and 2731 at 4 | +10 All Stats, empty yellow socket, +9 Spell Power, +12 Stamina |
| 11 | Outlander's Tunic (24583) | Random property -6, factor 37, enchants 2804 at 7 and 2803 at 8 | of the Eagle, +24 Intellect, +37 Stamina |
| 12 | Wizard Oil (20750) | First charge field -3 | 3 Charges |

Run the following on separate logins with a normal logout after each phase.

1. Run `properties-member.json` as Banktester and `properties-leader.json` as Bankkeeper. Inspect each tooltip and require zero writes.
2. Run `leader.json` as Bankkeeper and `member.json` as Banktester. Check the visible log title, balance, operations and inaccessible tab. Expect one deposit, one withdrawal and two cross-tab moves in the server journal. Same-tab moves create no rows.
3. Run `split.json` as Bankkeeper. The incompatible split should leave both stacks intact. Check the four and three units after the successful split, the merge back into the original stack and one log query per side-tab switch. Expect two extra journal entries and no changes to final balances, rights, item IDs, stack counts or GUIDs.
4. Run `chat.json` as Banktester. It closes the vault, whispers each link to the same test character and clicks the resulting link in ChatFrame1. Compare the vest and tunic effects with the bank tooltips. Keep the first link open while the server returns the names of the shoulders and gloves. All three set names should appear after one click. The oil link carries the use effect. Remaining charges belong to the bank snapshot.

The two-way scripted moves use the opted-in, loopback-only Development probe. See [Right-click withdrawals](#right-click-withdrawals) for the ordinary bank control. Discard the isolated world snapshot after the database comparison.

## Raid extension

Run `python -B make_extension_routes.py --output <directory>` using the Onyxia fixture with Bankkeeper on map 0. Keep save ID 1, map 249, normal difficulty, one completed encounter and a permanent unextended owner bind. The guest has no bind. Start at least 30 minutes before the usual reset on a seven-day schedule.

Use Bankkeeper for `raid-extend.json`, `raid-cancel.json` and `raid-relog.json` in that order. Check the saved instance, calendar date and owner bind after every logout. The extension flag should change from zero to one and back to zero, then remain zero. Verify a single 0292 write and 0471 reply per change and no repeat write on relog.

## Weekly raid reset

Use `make_weekly_routes.py` on the same local time zone as the client. The generator is read-only and writes two routes per phase. On a disposable realm use two permanent ten-player Onyxia saves (map 249, difficulty 0). Give Banktester save 2 with no extension and Bankkeeper save 1 with an extension. Both players start outside the raid. Supply absolute Unix seconds from the test realm's reset schedule.

* Run `live --due <current> --next <following>` with both clients connected before the deadline. The initial extended deadline includes seven extra days. The following deadline is aligned to the server's reset hour. The open event card must update or close without another request. In the rollover phase expect 043F, 0436 and 02CC for the expired save and only 0436 and 02CC for the retained save. Afterward the retained raid should offer extension again.
* Repeat with the realm stopped at the first deadline. Use `after --next <following>` on restart. At the second rollover use `expired`. Both lists must then be empty.
* Compare the two saved-instance lists with the server's instance and character_instance rows at each boundary. An unextended retained save expires on the next reset. Neither client should send 0292. Use a disposable realm schedule and leave the machine clock alone.

## Layered entry and camera

Prepare level 80 characters without GM privileges at the `qaPosition` coordinates in the two login routes. Use Banktester for `2173-deeprun-tram-login.json` and Bankkeeper for `5872-ruby-sanctum-exit-login.json`. These routes start at the destinations. They test placement and walking. The transfer itself needs a separate route. Compare the two nine-point surveys per route against the upper VMAP surface and check the stored position after logout.

Keep the resulting positions for `tram-static-zoom.json` and `wyrmrest-static-zoom.json`. Each route moves the camera from four yards to 1.5, then zero, then four. The close view should fade the back of the model without revealing its face. Check that the body disappears in first person and returns at full opacity.

For the equipped variant, give Banktester a visible Frayed Cloak (1376) in the back slot at the tram checkpoint. Run `tram-cloak-zoom.json` and inspect the near view from behind and the front quarter view. The HumanMale cape uses the two-sided geoset 1505. Discard the temporary equipment afterward.

## Pet label reference

Use the offline HUD runner with `pet-name-scales-offline.json`. This observational fixture supplies two display names through the original PetFrame event handler. It captures both at scales 0.75, 1 and 1.25 before restoring the previous name function and scale. Compare the label bounds with an original-client capture before changing the auto-sized PetName region.

## Hunter portrait menu

Run `make_hunter_routes.py` with a disposable level 40 hunter named Banktester beside Erma (6749) in Goldshire. Use a renameable level 40 wolf named Trailwolf, the active slot and an unlocked stable slot containing Bramble, a different level 40 boar. The realm must reject one-letter pet names. The second route permanently removes the active pet. Keep the fixture separate from any existing account.

Launch `hunter/rename.json`, `hunter/abandon.json` and `hunter/cleanup.json` in order with fresh sessions. After each logout, compare character_pet, pet_spell and the original stored pet number. Expect Ashrunner with the original active number, then an empty active slot twice. Never substitute a GM rename for the portrait and two confirmation dialogs. Erma's service is selected by its English option text.

## Remote player position and jump

Use `make_peer_pose_routes.py --measure` with Banktester (GUID 1) and Bankkeeper (GUID 2) near the Stormwind guild vault. Start the observer at (-8932.72, 619.49, 100.59) and the other player at (-8932.37, 619.68, 100.59). Let the first client reach the floor and log `peers-observer-ready` before connecting the second. Restore both positions between runs. The test deliberately starts above the local floor so the first movement relay carries a measurable correction.

The observer compares the visual actor root with the last position of the same network entity. The test allows a 5 cm error 0.7 seconds after the first correction, after landing and after stopping. The jump needs at least 140 cm of network rise and 130 cm of visual rise, with peaks within 15% of each other. These are regression tolerances for this fixture. Check both ends of the jump, landing and motion packets. Without `--measure`, the generator outputs a visual control compatible with earlier builds.

## Interrupted guild bank actions

Use `make_vault_interruption_routes.py` with the isolated vault fixture above and no other players. The Development client restricts these test writes to the expected local realm, guild, identities, objects and balances. Give the leader 10000 copper, the member none and both characters empty bags. Keep the two original stack identifiers, unused allowances and an empty journal. Save a server snapshot before each case.

1. Run `bank/money.json` as Bankkeeper. Recheck balances and the empty money journal after the one-copper overdraw.
2. Run `bank/revoke-member.json`. Start `bank/revoke-leader.json` at the member-ready marker. The routes use in-game whispers between the temporary members. Verify the revoked tab is empty on the member, visible to the leader and untouched in storage. An outdated request must not move any items.
3. Run `bank/disconnect.json` as Banktester, with automatic login and re-entry enabled. Repeat on a restored fixture with `-WowQaHoldVaultRead` to give the realm time to commit the withdrawal before dropping the reply. Each run must send exactly one 03E9, see no bank response before reconnecting, and load a fresh bank snapshot in the same process. Compare both visible tabs, bags, money, quota, item identifiers and guild journal with the server. An uncommitted request changes nothing. A committed request moves all seven wool under the original item identifier, consumes one withdrawal and adds one journal row.

## Ramps and stacked floors

Use the qaPosition in each file for a separate offline start on an isolated realm, with no transport or saved instance. Assign the disposable character at launch. These are login and locomotion tests at the destinations. They do not operate the portals.

* `2890-blackrock-ramp.json` walks eight yards. The center at six yards has floor Z 181.91507 and normal Z 0.83233.
* `5213-ahnkahet-lip.json` descends from Z 2.47005 to Z 1.78731. The overlapping faces are about half a yard apart at the first yard.
* `5273-dalaran-upper.json` starts on the floor at Z 615.29415. `5273-dalaran-lower.json` starts below it at the same XY. The lower floor is submerged. Require swimming, breath loss and ascent on Space below the WMO water surface at 609.38190.

For each survey compare all nine quarter-yard offsets with the walkable VMAP faces on the indicated layer. Check that height and normal Z both agree within 0.002, the capsule fits and the final character position persists on the same level.

## Right-click withdrawals

Use `make_vault_withdraw_routes.py --output <directory>` with the isolated vault fixture. Restore the initial state before each test with both characters offline and the world stopped. Run as Banktester, with Supplies visible and Reserve unavailable. Keep seven Wool Cloth in the fourteenth slot of Supplies. Verify the default right click through the viewport and compare the resulting bag and vault snapshots, balance, remaining allowance and journal with the database after logout. For successful withdrawals, also wait for the source count to vanish and the visible allowance to change to two stacks. A packet snapshot can precede the next panel redraw.

* `withdraw` starts with an empty backpack. The original stack should appear there with one fewer withdrawal remaining.
* `double` clicks twice from the same frame and checks the lock before the server replies. Only one 03E9 may be sent.
* `limit` starts with all three allowances used. Expect the withdrawal limit error and no transfer packet.
* `full` fills backpack slots 23 through 38 with twenty units of item 159 each. Equip no other bags. After one 03E9, expect one 03E7 readback and an unchanged 03E8. The player should see the inventory full message.
* `merge` replaces the first water stack in that full backpack with thirteen Wool Cloth. The resulting stack should hold twenty with its original bag item identifier.
* Repeat the interrupted withdrawal from `make_vault_interruption_routes.py`. The Development step arms the loopback socket. It accepts only the expected payload from the subsequent right click. An old recipe that submits a fixture move directly is obsolete.

## Paid dialog confirmation

Generate the five routes with `make_paid_gossip_routes.py --output <directory>`. Use the default ToggleXP.Cost of 100000 on the isolated realm. Place the two players near Behsten (35365) in Stormwind, map 0 at (-8419, 282.6, 120.986), facing 3.35. Start both characters with experience enabled. Give Banktester 200000 copper and Bankkeeper 99999. Run `cancel` on Banktester, `low` on Bankkeeper, then `stop`, `resume` and `relog` on Banktester in separate processes without resetting that account. Compare the balance and bit 0x02000000 of playerFlags after each logout. Only stop and resume may submit 017C.

## Other players at login

Run `make_peer_entry_routes.py --output <directory> --walk -8929.8 621.1 99.55` at the Stormwind fixture positions described above. Start Banktester first. Launch Bankkeeper after `peers-observer-ready`. Compare the actor and network heights during create and at the first movement relay. Inspect the pre-relay screenshot as well as jump, landing and stop.

Repeat with `--map 571 --initial-z 616.34 --floor-z 615.314 --observer-swim-z 605.77 --stationary-only`. Place both characters at (5878.56, 666.423), facing 4.0, with Banktester underwater at 605.77 and Bankkeeper upstairs at 616.34. Repeat with Bankkeeper already at the VMAP floor, setting both the character height and initial-z to 615.294. The observer may not see the upper floor through the ceiling. Check the actor coordinates in the observer report and the arriving player's own frame.

## Valiance Keep gate

Use `valiance_gate.py generate <directory>`. Each route specifies its own starting position. Run each with the ordinary visibility settings and validate its capture directory with `valiance_gate.py validate 02 <probe.json>` or `03`. Compare the outward arch and both stone supports, the inside wall and floor, camera room, collision rays and minimap across both traversal orders.

## Foreground, cloak and pet checks

The foreground giver must own the foreground window before the pointer moves and while the button is held. Check `buttonCapturedWhileHeld` and both `gameInForeground` observations. Use the same equipment as the tram route for `tram-cloak-fade-distances.json`. Inspect the nearer arm, both sides of the cloth, first person and restored distance.

Run the offline HUD capture script with `IsolatedInteractions/pet-name-parent-scales-offline.json` to scale the player and pet together. Compare with the local-only pet scale measurements. Use `IsolatedInteractions/pet-name-ui-scale-setting-offline.json` to exercise the resolution controls and verify their saved slider value, effective scale, label and gap. Inspect all four captures.

## Ramp and bridge checks

Use a fresh non-GM warrior at each recipe's `qaPosition` and level. The transport must follow its normal schedule. Leave attachment clear and permit up to 250 seconds for docking.

* `mehley-ramp.json` walks up The Lady Mehley's ramp, over the deck and back to the pier. Check the same ship identifier, grounded local poses and exactly one 038D per boarding or departure. Compare the floor surveys with map and VMAP data.
* `mehley-ramp-underpass.json` starts in the water below the pier. Check the first waterline sample, passage under the docked ramp, return and saved position without boarding or falling to the bottom.
* `bridge-underpass.json` uses a fixed Hillsbrad bridge as a control. Check the deck survey and swimmer's height separately. Run both `5273-dalaran-*.json` routes to distinguish a walkable upper floor from a lower volume of water.

## Concurrent guild withdrawals

Generate the four recipes with `python -B make_vault_concurrent_routes.py --output <directory>`. Restore the two-tab fixture before each pair. Launch the leader first, then the member at the leader's `QA_MOVE concurrent-ready` marker. Both clients must share the same monotonic clock. The two temporary characters use whispers to agree on a time.

* In `race`, require a 25-byte withdrawal request from each client within 100 ms of the other. Compare both visible tabs, bags and allowances with the saved records. Only one player should own the original seven units. Both sessions should report one journal entry.
* In `split`, the leader moves three units to Reserve using the test action. The member delays the panel redraw while the real packet updates the cached count. The old click and a simulated held press across the redraw must send no withdrawal. The explicit retry on four must send one 25-byte request. Check both players, the two journal entries and the unused allowance before the retry.
* Repeat with `scaled` from `make_vault_withdraw_routes.py` on a fresh fixture. The right button must still hit the displayed slot after the open panel shrinks to 75%.

## HUD resizing, vault deposits and tram entry

### Offline HUD

Run `Invoke-OfflineHudCapture.ps1` from the verification directory. Use a fresh name and a disposable profile for each invocation. Pass `-Spec IsolatedInteractions/<file>`.

* Use `resolution-defaults-offline.json` with `-ResX 1280` and `-ResY` set to 900, 800 and 720. Check the initial scales of 0.90, 0.96 and 1.00. The route chooses These Settings in the stock Defaults confirmation, verifies a windowed 1280 by 720 viewport and checks that far clip is unchanged.
* Run `chat-width-change-offline.json` at 1280 by 900. With a fixed 90% scale the left offset should remain 20% after the width changes to 1440. Verify one floating chat update. Use `chat-wrapped-scroll.json` at the same initial size. Inspect the upper edge at the bottom of history and scroll back to the violet marker.
* Run `pet-name-ui-scale-setting-offline.json` at 1280 by 900. Use the automatic scale as the baseline for the 75%, 90% and 100% comparisons.

### Guild vault writes

Generate the five routes with `python -B make_vault_deposit_routes.py --output <directory>`. Restore the isolated two-tab fixture between cases with both players offline and the world stopped. Run each pair with the leader first and start the member on the leader's `QA_MOVE vault-ready`. The deposited amounts below are in copper. Check the ledger after ordinary logout.

* For `deposit`, give Banktester 10000 and keep Bankkeeper at 10000. Cancel and try 10001, then accept 123. Check one 12-byte 03EC and one money log event on tab 100. Compare both visible journal rows and the final balance of 123579 with the server.
* For `cap-member`, give Banktester 10000 and set the guild balance to 2251799813685246, one below AzerothCore's limit. Use only Banktester. Expect one refusal for two copper and a successful retry for one copper in the same window. Require two requests, one journal row and no second error after the timeout interval.
* For `replace`, set the Reserve linen count to seven. The leader exchanges the two stacks using the isolated fixture. While the member holds the old wool icon, the cache already contains linen. Require zero withdrawals until the member repaints the slot and clicks again. Check the original linen GUID in the backpack, the original wool in Reserve and a remaining allowance of two.

### Remote player entry in Deeprun Tram

```powershell
python -B make_global_wmo_routes.py --observer Dawnward --arriver Ashwarden --arriver-guid 42 --output tram-routes
```

Use the arriving character's actual numeric GUID. The generator writes `manifest.json` and two GameplayProbe inputs for each case. Before each case restore both disposable Alliance characters on an isolated Wrath realm to the manifest's positions and orientations on map 369, zone 2257. Use level 80, full health, completed intro cinematics and no active transport, taxi or instance bind. The arriving player must start at the stored Z of −3.25 yards.

Prepare two local auto-login profiles. Launch the Windows Development clients with the manifest's common and per-role arguments, plus the appropriate `-wowdata`, `-character`, `-UserDir`, `-abslog` and `-gameplayprobe` values. Start the second process as soon as the first log contains the specified marker. In `race` the arriving client's frame cap keeps it from sending a movement relay before the observer can load. In `ready` the observer logs its marker once its floor is ready. Each generated route includes ordinary logout.

Compare the observer's create and collision-ready markers in its Unreal log. The `race` case requires the model to spawn before collision is ready. The `ready` case requires the reverse sequence. Verify `platform-pre-relay` in `probe.json` still reports `positionFromCreate=true`, network Z near −325 cm and visual Z within 5 cm of the independently measured −429.6486 cm floor. Verify `platform-settled` after the relay and a received `00EE` heartbeat. Inspect the pre-relay and settled captures. If the measured order misses its expected sequence, repeat from fresh fixture positions. Use the resulting log order before interpreting a pose result.

## Guild bank stack and cash controls

Run `python -B make_vault_transfer_routes.py --output <directory>` with the other vault generators alongside it. Use a fresh copy of the isolated Supplies and Reserve fixture before each case. Stop the test world with both accounts offline for each reset. Keep the two existing member withdrawal rows. Start the world and launch the named character through the installed client. Confirm ordinary logout before comparing balances, item GUIDs, quantities, owners, tab allowances and journal entries.

* `items`, `merge`, `room` and `bound` need view and deposit access on Supplies for rank 4 (rights 3). The first three withdraw two of the seven wool with Shift and a left click. Expect a 23-byte 03E9 for each selected-slot transfer. In `items` both the split dialog cancellation and Escape after accepting the split must be write-free. The return goes into empty slot 13. In `merge` the player splits one back into slot 14. In `room` add 19 wool in slot 12 before launch and place the entire two on it. Check the count label after the cursor moves away. The last two cases must leave a single unnumbered unit in the backpack. Slot numbers here are one-based.
* `bound` starts with a single Red Linen Robe (2572) with the soulbound instance flag in the first backpack slot. Require the localized error, the retained cursor and zero writes.
* `restricted` keeps Supplies view-only (rights 1), with the rank repair flag 0x40000 and 140 copper per day. Only the withdrawal to the bag may write. The deposit and cash attempt must leave the ledger unchanged.
* `allowance` and `wallet` instead add cash rights 0x80000 with 140 copper per day. Start with zero and 2147483644 copper respectively. Reject 141 or 2, then take 123 and 17 or just 1. Each accepted withdrawal must send a single 12-byte 03ED followed by 03FE. Check the remaining allowance, updated balances and visible money journal.
* `leader` uses Bankkeeper with 10000 copper. Reject one copper above the entire bank balance. Send Enter through Slate in the focused copper fields to take and return 123. Check one 03ED, one 03EC and two journal rows.

After `allowance`, restart the isolated world without restoring the fixture. A fresh read should return zero remaining. Record any discrepancy separately from the visible balance and journal. Do not retry the withdrawal.

### Camera opacity and two more docks

Use `tram-cloak-fade-distances.json` with an isolated level 80 warrior in Deeprun Tram (map 369, 64.4707, 2490.98, −4.27649, facing 3.12192) wearing cloak 1376 in equipment slot 14. Compare the body and cloth from front and back, the closest approach, first person and return to four yards. Check clean and smoky frames separately. At 1280×900, compare the mean absolute deviation of each red sample from its four direct neighbors in the rectangle [540,700) × [540,660) in 02e and 02f. This measures fine spatial variation, not color accuracy.

Use `kraken-stormwind.json` and `moonspray-darkshore.json` on separate temporary characters, at each recipe's `qaPosition` with no active attachment or taxi. Both are ordinary scheduled ships. Use a full dock interval. Check support on the pier, the two ramp samples and the deck in both directions. The icebreaker also has a fixed landing. Compare the reported floor surveys against the original VMAP triangles at those X/Y coordinates. Look for one 038D per transition, no jump and one ship GUID from lower ramp to deck and back. The measured floor is distinct from the foot height of the moving capsule.

### Moves inside the vault, stale selections and interrupted transfers

Generate the cases with `python -B make_vault_slot_routes.py --output routes`, `python -B make_vault_tooltip_routes.py --output routes` and `python -B make_vault_resilience_routes.py --output routes`. Restore the isolated two-player guild before each scenario. The selection pair shares a single restore. Use the same Supplies and Reserve tabs as the transfer cases, with seven Wool Cloth and eleven Linen Cloth in UI slot 14. Start with three withdrawals per tab and rights 3 for the member on both tabs unless specified below.

* In `slot-local`, set the member's Supplies allowance to zero and put another 19 wool in slot 12. Check the split, canceled cursor, partial merge and stale paint. Expect 5, 20 and 1 wool in the resulting slots, no transfer journal rows and no allowance charge.
* In `slot-cross`, verify the move, refused incompatible split, return and exchange. Expect three 26-byte 03E9 writes, two withdrawals on each tab and four move rows. In `slot-denied`, make Reserve view-only. A drop into an empty slot must leave the cursor intact and send nothing.
* In `slot-tooltip` and `slot-selection-*`, use seven linen as well as seven wool. The hover route deliberately delays a repaint for one exchange. A stale wool icon must never offer a linen tooltip or a withdrawal. After repaint, confirm the linen tooltip. For the pair, launch both character profiles together. For the pair only, also place 19 wool in Supplies slot 12. The writer moves it to slot 11, then swaps the original pair. Verify the neighbor move keeps the two-unit selection open and the swap closes it. Check the observer sends no write, loses the old selection and can split the replacement. Compare the two item GUIDs and two move rows after both logouts.
* In `protected`, set the test character's logout time to the current time so the realm keeps conjured food. Put entries 5043, 1113, 1164, 25 and 2572 in the first five backpack slots. Use instance flag 8 for the gift, a 300-second timer on 1164, enchant 1 on the weapon and instance flag 1 on the robe. Check the localized error, retained cursor and zero item writes after each drop.
* For the cash recovery and overlap cases give Banktester 10000 copper, permission 0x80000 and a daily limit of 140. The `cash-overlap` reward requires temporary local GM command access. Withdraw 123 then 17 and put 157 back. Verify the three journal rows, initial wallet and net guild increase of 17. Remove that grant on restore.
* For `withdraw-drop` and `deposit-drop`, run the Development client against the disposable loopback world with `-WowQaHoldVaultRead`. Interrupt after the 123-copper request leaves the socket, before applying its response. Verify one write across reentry in the same process, a fresh activation and the authoritative balances. Compare the daily counter separately from the ledger.

### Tab administration, right-click deposits and access changes

Use only the disposable guild described above. Keep the 123456 copper guild balance and the default AzerothCore tab prices. Generate the administration and transfer recipes in **separate** output directories because both include a `leader.json`.

```powershell
python -B make_vault_admin_routes.py --output admin
python -B make_vault_shortcut_routes.py --output admin
python -B make_vault_revocation_routes.py --output admin
python -B make_vault_resilience_routes.py --output transfers
```

* `leader` starts with two tabs, 5010000 copper on Bankkeeper, 10010000 on Banktester and the Supplies note in `SUPPLIES_NOTE`. Cancel once, buy the third tab and set the name, icon and note. Check the three writes in order, the character's remaining 10000 copper, unchanged guild money and the UTF-8 fields on database tab 2. Compare the icon to the logged selection.
* Run `member` on the same guild after a restart. Give rank 4 view only on database tab 2, with no withdrawal slots. Verify that Banktester can read the saved note and cannot buy, rename or save. Restore the original guild for each subsequent case.
* `edit-first` and `note-editor` start with the same Supplies note. The leader cancels a draft before changing name, icon and note. For the member set Supplies rights to 5 (view and update text). Save and erase the note, reopen it and confirm an empty value. Keep the original item and rank restrictions.
* For `first-purchase` and `full-bank`, start with zero tabs, no bank items or tab rights, and 1010000 or 93500000 copper on Bankkeeper respectively. The full run buys all six tabs, cancels once per tab and ends with an empty wallet. For `short-funds` use the original two tabs and 4999999 copper. No purchase should be sent.
* For `shortcut`, give rank 4 rights 3 on Supplies and add 19 wool in slot 12. Right-click seven wool into the empty bag and back. Check 20 in slot 12, six in slot 1 and a single withdrawal. For `readonly`, keep view only, put bound 2572 in backpack slot 1 and check no equip, use or deposit. In `cash`, Bankkeeper picks up 123 copper through Lua, then uses native slot clicks to cancel, withdraw and return it. Closing the window clears the remaining bank cursor.
* Start both `revocation-*` recipes together with rank 4 rights 3 and three withdrawals per tab. Remove deposit and view on Reserve through Guild Control while Banktester holds wool over an empty Reserve slot. Verify one rank change, zero item writes, the fallback to Supplies, unchanged stacks and no journal entries.
* For `debit-overlap` use the same temporary command grant and wallet as `cash-overlap`. Deposit 123 while spending another 17, then deposit 17. Expect two deposits, 9843 personal copper and 123596 guild copper. For `deposit-unsent` and `withdraw-unsent` use `-WowQaDropVaultBeforeSend` on the loopback fixture in place of the post-send flag. Compare both balances and the empty journal after reentry. Never replay a payment during recovery.
