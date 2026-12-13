# Follow-up checks on Windows

December 13, 2026. Timing pairs and the distinct startup trace are in [EntryPerformance.md](EntryPerformance.md). [ServerDirections.md](ServerDirections.md) records the historical set of 177 directions before the changes below. Use the SHA of each installation receipt to distinguish local verification builds. Source revisions in receipts identify the base commit and can include local changes recorded in the staging manifests.

## Calendar

Only personal events with a single date are in scope. The owner may create an event, invite a named character to the saved event, remove an ordinary guest and delete the event. An invited character can answer Available, Tentative or Declined. The client waits for server confirmation and keeps the selected event separate from the event targeted by the menu. A guest selection follows its GUID when the list is sorted. Unsupported actions include changing the title of a saved event, repeats, guild or team events, moderator controls, mass invitations and copying.

A list response belongs to the player active when it was received. Mutations check the snapshot, the creator, the invitation role and the local GUID. A timed-out request starts a new list query. Older outstanding list replies cannot certify a recovery. The recovery tests include a malformed response and a lost response. Client checks cannot replace server-side authorization or make checking and changing a record atomic.

### Reproducing the live check

Use an empty local project realm with the normal serial database workers and hard deletion, the installed Windows Development package and its installation receipt. From the workspace root use a unique name for every run. Do not start another fixture driver at the same time.

```powershell
$driver = 'src/WowUnreal/Scripts/Verification/Calendar/run_native_calendar.py'
& $python -B $driver calendar-owner-check --receipt $receipt --output $output --isolated-local-realm --recovery-coverage
& $python -B $driver calendar-personal-check --receipt $receipt --output $output --isolated-local-realm
```

The first invocation tests cleanup with an invitation outstanding. It removes the temporary owner from character selection, waits for the server to remove the event and invitations, and then removes the guest. The full route uses separate client processes to check persistence across logins. Its guest accepts through the original panel. The owner checks that response after logging in, removes the guest with the context menu and confirms deletion. The guest checks absence in a fifth session. Require clean client logs, exactly the intended writes, replies, normal logout and matching table fingerprints. A failed cleanup requires the original private registry and the same command with `--recover`. Keep credentials and raw logs private. Run the calendar driver's local unit tests with `python -B -m unittest discover -s src/WowUnreal/Scripts/Verification/Calendar`.

## Protocol inventory after the change

The same 893-direction sample now has 317 sends, 392 decoded or dispatched paths and 20 range paths. Five sends and eight incoming paths changed for calendar events. The remaining 164 comprise 96 outgoing and 68 incoming cases, including one QA-only and two event-only paths. The scanner follows the action argument into the shared calendar sender and the socket worker's actual send of a built probe. All expressions resolve in this revision. These counts describe the source. They do not measure feature completeness.

## Transport and addon callbacks

After authentication the socket worker sends a ping after 30 seconds with no complete server message. An unanswered ping and 30 more seconds of silence cause the ordinary transport failure callback. Outgoing keep-alives cannot postpone this. Echoes carry a 32-bit sequence and stay on the worker. The loopback test uses a real encrypted socket, a virtual clock offset and a live, unresponsive peer. Packet stalls and socket closure have independent tests.

An explicit frame resize now dispatches `OnSizeChanged` when the resolved dimensions change. The callback receives dimensions in the frame's own units. Opposing anchors can keep a dimension fixed. The tests cover direct setters, no-op resizing, native drag, scale and stock chat. Pure changes from viewport or parent layout alone remain separate. `hooksecurefunc` runs post-hooks in registration order for global functions and methods and preserves all original results. Testing the returned values and the error handler is separate from implementing the client's entire secure execution model.

## Observed actions on the installed client

`E366B1766E41` passed 18 selected editor tests with no test warnings. Two disposable invitations on separate pairs of characters exercised recovery with a pending invitation and then the full five-session route. All 14 protected table fingerprints matched and both runs removed their credentials. All seven sessions completed normal logout with clean client logs. The event was visible on January 15 after the move from December 2026 to January 2027. The guest saw a pending invite and chose Accept. Both rows showed Accepted. The owner saw the answer on reopening the event, removed the guest from the list and confirmed event deletion. The guest's next login showed an empty day and no pending invite. This test did not submit Tentative, Declined or a guest's request to leave an event. The guest-side Remove button cannot delete another player's event. The guest leave action is still unsupported.

| Action | Sent | Observed reply |
| --- | --- | --- |
| Create | 042D | 0437 plus refreshed 0436 |
| Invite a saved character | 0431 | 043A and refreshed details |
| Accept | 0432 | 043C and 04BB |
| Remove guest | 0433 | 043B |
| Delete event | 042F | 0443 |

The Windows checks used a local copy of the driver. Before check-in, its root was adjusted to the repository path, preflight reporting was improved and the write filter was extended to include invitation notes. Rechecked the 3,408 packet audit rows from the seven sessions against their receipts. There were no invitation notes (045F) or calendar command errors (043D). These observations cover directions, sizes, order and the UI and database effects. The public packet audit does not contain the event bodies.

The 100-step disconnected calendar still rejects mutation. The resize case failed on the old HUD and then exposed a second missing callback. At width 470 the dock had become dirty and the frame hook ran once, but the post-hook count stayed zero. The corrected build passed the nine steps of 236 including a return to width 430.

## Checking actions involving two units

Use `Run-NativePacketChecks.py protocol` with the numbered input, the installed receipt and a new output directory. Reserve a local empty realm for one case at a time. Then run `Check-PairedActions.py <public-run> <private-session>`. The second argument is the private directory with the matching client.log and captures. The helper requires an accepted run, protected state restored and the SHA-256 of the current numbered input. A previous run that only checked vehicle movement cannot certify the icon changes. Keep the private files local.

* 237 uses one rendered observer at Crystal Lake and an owned peer that casts Fishing. The ordinary right-button press and release target the projected selection position on a clear ray. Require one cast, a bite for the same object on the owner's session, a miss from the observer's picker and no use or loot traffic on either connection. The owner-side visual splash and loot are a separate result from route 221. In the 24-step observer run the splash was visible near the click at (557, 327) from 12.88 yards. The still image does not clearly resolve the resting float.
* 238 uses a temporary vehicle with its server-installed passenger vehicle in an isolated phase. Check both direct seat switches, the different action bars, the ordinary exit and disappearance of both summons. The server revoked one controller, granted the player and granted the next controller in sequence. For each switch the client acknowledged only the final vehicle. Exit selected the player. The editor case separately delivers a single coalesced field change. This does not cover replacing two simultaneous spell-controlled proxies.

### Stale buttons on the second vehicle

The original 238 checks for seat changes and control acknowledgements passed even when the rendered buttons were wrong. On `E366B1766E41`, all three action IDs and textures returned by the API changed to the turret. The button widgets kept the engine icons. This failed the revised scenario at step 46 after cleanup.

FrameXML refreshes the action textures on a numeric `ACTIONBAR_SLOT_CHANGED(0)`. The pet bar update can arrive before all control fields agree. A boolean comparison then misses a direct switch between two vehicles with the same page. Track the active action bar by its vehicle GUID and refresh the slots on replacement. Preserve page notifications for entering or leaving that page.

| State | First three spell IDs | Expected icon names in slot order |
| --- | --- | --- |
| Driver and return | 62345, 62522, 62346 | ability_vehicle_siegeengineram, INV_Misc_EngGizmos_12, ability_vehicle_siegeenginecharge |
| Turret | 62358, 62359, 64677 | ability_vehicle_siegeenginecannon, INV_Misc_MissileSmall_Red, ability_vehicle_shellshieldgenerator |

On `D187907F25D6` all 49 steps passed. The test compares the spell, action texture and widget texture to the local game data in all nine cases. It requires the icons to paint and records each view for inspection. The turret showed three distinct replacement icons and returning to the driver's seat restored the original three. Exit returned control to the player. The full Windows Editor run passed 469 tests with no test warnings. Before the test run the editor reported 4 warnings while reading its PNG resources.

## Measuring the effect of suppressing rooms

Use `Prepare-WmoCullChecks.py <verification-directory> collect 207 <output>` to generate a native input in the verification directory. Use the raw probe from that run as `--baseline` for `pair 207 <output>`. Run a separate `--visual` pair, then use `--order AB` and `--order BA` for independent five-second timing windows. Use the same verification directory before `validate <input> <raw-probe>` for each pair. The collected angles, collision rays, shadow settings, floor and camera rooms must agree, with no pending streaming. Repeat at Valiance Keep (162). The monument (171) is an unmasked control.

In mode A the regular renderer is unchanged. Mode B suppresses the main and depth passes of specified static groups only in a development probe. The collector intersects two samples and excludes the camera room, physical floor, exterior, portal and collision geometry. Movement takes place with the original render flags restored. A draw-count reduction alone cannot justify enabling culling during travel. This experiment omits the traversal cost of dynamic culling.

At the Lion's Pride Inn, 207 collected six matched viewpoints. Five had a group to mask. The hall was an unmasked control. Groups 2 and 5 were tested from the common room and porch respectively, in daylight and at midnight. Collision rays, room identity, shadow flags and projection passed validation. Inspection of the paired walls, door frames, beams, floor, windows and cast shadows found no new holes. The fading area name, actors and idle animation make full-frame equality inappropriate.

Each of the ten masked windows saved 12 to 37 median draw calls compared with its partner. Changes in p99 frame time ranged from −0.616 ms to +0.823 ms. Switching the order changed the sign at three of five viewpoints. The unmasked hall also differed by up to 0.813 ms. Keep production rendering unchanged. The late world checks used a shared workstation under variable load and cannot be compared directly to the entry timing pairs.

At Valiance Keep the same method fails visually. At positions 02 and 03 the masked view loses stone supports and part of the arch behind the first gate, revealing distant scenery. The near jamb, foreground floor and minimap remain intact. Position 05 faces another wall and showed no comparable loss. At position 03 the camera is in group 4 while the player stands in group 3. Two of the three camera collision samples still hit masked groups 2 and 21. The validator now reports such intersections. At 02 none of these sparse rays was sufficient to expose the hole. Review the paired images even when the comparison passes the pose and physics checks.

The rejected masks stay confined to the diagnostic. A candidate replacement must preserve geometry visible through successive openings in both directions. Check the boundary between indoor and outdoor rooms, passage through exterior groups and intermediate camera positions before testing a dynamic implementation.

At the monument (171) both views deliberately kept every group. The camera started inside and the wall still blocked re-entry after the camera moved outside. This guards the reference geometry independently of the rejected mask.
