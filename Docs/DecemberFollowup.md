# Windows verification on December 12, 2026

This pass follows the [earlier queue](DecemberQueue.md). It uses the owner's
build-12340 archives with UE 5.7 on Windows. The repository contains source
and replay instructions. Local reports and screenshots stay in the workspace.

## Editor checks

With the Windows editor target built and staged, run these from the project
repository in the idle_wow workspace. Choose a fresh name for each run.

```powershell
./Scripts/Verification/Invoke-EditorChecks.ps1 -Name warning-regressions
./Scripts/Verification/Invoke-EditorChecks.ps1 -Name full-editor -Tests WowUnreal
```

The first command runs nine tests on NullRHI. The full command uses
offscreen D3D12 because `BlpDistinctResources` needs two actual GPU resources.
Running it on NullRHI reproduced two null resource failures. Its assertions
are unchanged. Both commands isolate user settings, use en-US for the UE
structured logging self-test and omit the interactive performance toolbar, curve editor and Home panel.
The Home panel's external connectivity probe previously attributed unrelated
HTTP timeouts to 46 tests in the graphical run.
The user's regional settings are untouched. The test runner checks the
Unreal automation report and editor exit code. Startup log messages are
reviewed separately. Manual exposure is set in the
scalability profiles so changing a preset retains it without a priority warning.

| Earlier sample | Recorded warnings | Change verified |
| --- | ---: | --- |
| Tutorials | 2 | Load the original panel template before building its children. |
| NativeKeyBindings and ExhaustedCorpseDoesNotRequestLoot | 2 | Deliver the action event to a listener and remove the selected creature between press and release. |
| ContactList and ServerSpellCooldown | 2 | Require exactly one matching message for each intentionally rejected input. |
| CorpseLootAssignments | 2 | Resolve the named creature twice while retaining the loot owner assertions. |
| RealmAddonLoading | 99 | Probe loose files without opening absent MPQs or optional TOCs. Validate the denied version, a case variant, the allowed update and single execution. |
| DxtTexture and TreeModel | 2 | Read Elwynn grass and pine from the archives. Check the nine-level mip chain and the mesh's 47 vertices, 204 indices and section. Missing data fails the test. |

The first three rows came from the earlier 201-test run. The rest were
reproduced in a separate 24-test sample. The new test for creature response handling
takes the inventory to 430 project tests. The full D3D12 run covered all 430
including the previous 201. All passed with zero warnings and zero skips.
Before discovery the graphics editor logged four missing Slate PNG paths
(two VisionOS icons, doc_16x and ButtonHoverHint). They belong to the local
engine installation. No engine files or warning categories were changed.

The first full run also revealed two inconsistencies in label handling.
Single-line names now use a single-line ellipsis. A description retains the
32-unit height from the Controls XML until the constraint is removed. The
test verifies wrap width and both heights. The earlier label check had
required overflow beyond its own explicit bounds.

## Installed Windows client

| Replay | Steps | What was exercised |
| --- | ---: | --- |
| 33 | 11 | [Expansion previews](LoginScreen.md), animation and light sources, model emitters, audio playback, rapid selection, cancellation and draft retention. |
| 44 | 98 | Rebind keys in the stock editor, use modifier chords and replay the pending Heroic Strike and insufficient-rage response. |
| 212 | 32 | [Macro buttons](Macros.md), fixed and automatic icons, spell and item tooltips, the bind area, modifier and target changes under a stationary pointer. |
| 213 | 34 | Replay a pet bar packet, hover commands and reactions, verify compact and detailed Firebolt, apply a cooldown, press Ctrl+2 and release Ctrl first. A local recorder counts calls to CastPetAction. |
| 214 | 20 | Instantiate the stock taxi template using two fixture nodes and verify the parent and click. Resize the ready dialog for a new and an in-progress dungeon. |
| 215 | 10 | Use a WatchFrame item button for quest 11865 with carried item 35127, hover and click it, then remove its bag reference while retaining the cached entity. |
| 216 | 7 | Compare a short unit label with fixed and natural paragraph heights, then release the height constraint. |

Use `Invoke-LoginCapture.ps1` for 33 and `Invoke-OfflineHudCapture.ps1` for
44 and 212–216 in [Scripts/Verification](../Scripts/Verification). The captures are
1280 × 900. Replay 44 deliberately sends a cast failure for spell 78,
reason 85. The gameplay log records that one rejection and the script checks
the localized out-of-rage event. Route 33 simulates form submission. Only Wrath supports login.
A silent loopback peer and callback tests exercise cancellation separately.
Initial name resolution and TCP connection establishment are synchronous.

The editor also checks possession through Eyes of the Beast and Eye of Kilrogg,
with Sentry Totem as the negative case. It verifies a delayed item template
response, a carried quest source, the objective display flag and an item use
request with a merchant open. Fake Furs have no selected-unit range. Soul Gem
and Rod of Helcular exercise near and far checks for an enemy and a game object.

## Local realm

Route 122 uses a temporary warlock. After summoning an Imp, dragging Attack
onto Follow sent one 24-byte change. A drop onto the same slot sent none.
The second login restored Follow in the first slot without a client rewrite.
The server gives summoned demons individual names, so this check identifies
the Imp by creature family 23. Ctrl+1 with Ctrl released first produced one
20-byte pet command for Follow. The final hover checks the actual shortcut.

A template lookup now shares a pending request by entry on the current
realm connection. Timeout permits a retry after 15 seconds. The client
distinguishes a truncated response from a four-byte refusal. A cache version
change clears negative results. Newly created items and game objects no
longer request a creature template with the same numeric ID.

For the same two-login route, outgoing creature queries (0x0060) went from
101 and 119 to 20 and 20. Responses for the Imp alone went from 8 and 30 to
1 and 1. Across both sessions the client passed 31 steps and six packet checks.
The temporary account and character were removed. The tracked pre-existing
state matched and the local services were returned to their stopped state.

The final realm run still logged seven UnitName calls per logout after entity
removal and three UNIT_MANA notifications at login before listeners attached.
Each session also logged an unknown Warden opcode. The native checker
reported no Lua handler error or Unreal ensure. These checks cover outgoing
commands, without measuring the pet's subsequent movement.

## Next checks

- Track login and logout ordering for UNIT_MANA and UnitName on route 122.
  The first capture after relogging also shows an empty minimap until the map
  tiles appear in the following capture.
- Refresh a hovered pet slot when its action changes. After swapping buttons,
  capture 02 shows the updated icons and the old Follow (CTRL-2) tooltip.
  After a fresh hover on the next login, capture 04 shows Follow (CTRL-1).
  An isolated change to the value returned by GetPetActionInfo also left
  the old title visible after 1.2 seconds. Moving off and back refreshed it.
- Verify item targeting on a live realm, especially the object selection cursor
  and server acknowledgement for Rod of Helcular. The disconnected replay
  creates the original button directly and does not complete a quest.
- Verify possession during live summon replacement, UI reload and seat changes.
- Compare a long suspend and resume of the login scene, including timed
  sounds. The renderer is owned until scene exit. No OS suspend was simulated.
- Continue the [FrameXML compatibility list](InterfaceStatus.md) for missing
  frame and region methods, additional macro conditions, legacy settings,
  addon behavior and combat events.
