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
