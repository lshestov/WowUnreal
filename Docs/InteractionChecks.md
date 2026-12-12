# Recovery and interaction checks

Windows Development, enUS 12340, AzerothCore `4c60fb82dcf3`. The joint build includes the indicated changes up to the last commit in each section. Hashes identify the installed game executable. Local receipts are under `logs/wowunreal-packet-audit/20261212-recovery`, offline captures under `logs/wowunreal-hud` and editor reports under `logs/wowunreal-editor`. Credentials, logs and game assets stay local.

## A · Reconnect, quest boards and conditional macros

Build `46218EFD8E7314988A412EF8218E313305E8F08A4975DE8DE003018852171FAB` through `efc024f`. Editor selection `recovery-a2` passed 11 tests. Full `recovery-all-a2` passed 438 of 438 with no test warnings or skips. The four engine PNG load warnings before the tests remain separate. The four native routes passed 39 assertions. All four temporary fixtures closed, removed credentials and matched the pre-existing state. Across native and offline checks, 303 steps and 42 captures. No client warnings or errors.

| Change and owner | Before | Windows result and boundary |
| --- | --- | --- |
| A1 · Network and gameplay · `efc024f` | Read and write failures could leave the world worker without a session notification. A character change between processes cannot detect this. | `WowUnreal.Network.WorldSocketRecovery` observed one game-thread notification in 2 ms for idle FIN, 2 ms for mid-payload FIN and 7 ms for failed write. A prior connection's callback did not close the new one. Normal logout preserved the character list. [220](../Scripts/Verification/220-world-connection-reentry.json) in PID 34564 showed the disconnect screen once, then one HUD, fresh spawn and pet on the second login. The character moved again and logged out. No timeout claim for silently dropped traffic. Terrain below the login tabs remained visible on the first candidate. |
| A2 · World · `6566ebe` | On `8283148`, `219-recoverybefore` timed out at step 6 waiting for the board. | [219](../Scripts/Verification/219-questgiver-poster.json) at Westbrook Garrison, area 120. Poster 68 appeared, highlighted and offered Wanted: Hogger. Distance rejection, one object use, acceptance for the same GUID and quest 176, and the 0/1 objective in the log after closing. Routes 150 and 164 retained chest, switch, door, mailbox, page and hover checks. Conditional spawns were outside this sample. |
| A3 · Interface · `f3e6c98` | In the old HUD the title changed to Hearthstone while the icon stayed Heroic Strike. | 212 held the pointer still, changed only pet combat and checked icon, tooltip and slot notifications on entry, exit, repeat and removal. 213 kept the portrait while the unit existed after clearing its pet bar, then removed it on destruction. 218 checked command conditions. These were offline game captures. |

Native suffix `reca2` and HUD runs `recovery-mac-a2`, `recovery-pet-a2`, `recovery-cond-a2`. For 219 inspect captures 02 and 04. For 220 compare 02 and 03. For 212 compare 08–11 and for 213 compare 06–07.

The next candidate `8E70E2CEBDEC` kept the footer opaque under all three tabs in capture 02 of `220-recb3`. Reentry and logout passed again.

## B · Interactions and input

Changes in `49f004d`. The two installed joint candidates were `8E70E2CEBDEC` (suffixes `recb3`, `replayb3`, `caveb3`) and `C602DABD1C04` (`recc3`, `regc3`). The latter includes additional control, packet and rendering changes. Individual routes refer to the binary they actually ran. All listed successful realm checks verified fixture ownership, cleanup, removal of credentials and preservation of pre-existing state.

| Work | Evidence | Limits |
| --- | --- | --- |
| B1 · World and network | In 221-recb3 an early click got the expected rejection. The second bobber received the bite but did not show particles. Its emitter sampled Stand. In 221-regc3 one emitter followed the animated model. A splash appeared next to the lily pads with the cursor moved away, 20.29 yd out. Raw Brilliant Smallfish was visible in the loot window in 221-recc3. Both passed 15 packet and state checks, including one use per owned bobber, loot release and removal. | Foreign ownership is an editor case. The live clicks covered owned casts. |
| B2 · Gameplay | In 222-caveb3 selecting an empty point, Escape and a flame at 23 yd sent no use. At 7.06 yd one `CMSG_USE_ITEM` named spell 1538, the owned rod and the Flame of Azel with mask `0x0800`. In 222/229/230-recc3 each fresh character got a different single persisted count in quest 553. All three returned the clicked GUID in quest progress. 215 (`recovery-tracker-c3`) retained tracker removal. | These are independent objectives. They do not prove quest turn-in. The Uzel image clearly shows the flame and cast. At Azel and Veraz foreground geometry obscures the view even when picking succeeds. |
| B3 · Interface | 223-replayb3 passed all 48 steps and 7 checks. The split frame owned W, arrows still edited quantity, hiding while held produced one stop, late physical release produced none, M closed the map. | The original test frame lost its layout after hide. The corrected test explicitly verifies the visible keyboard owner. |
| B4 · Interface | 140-caveb3 and 140-regc3 each passed 99 steps and 15 checks. After the bar finished sliding, images 05 and 06 showed Health 40/100 and Mana 30/100 on their respective bars at rest. Dismissal and the seat tooltip still worked. 139-regc3 passed 93 steps and 32 checks. | The driver and seats use the realm. The changed gauge fields enter the real packet handler through a fixture. |

The editor selection `recovery-c3` passed the B behavior tests including trade, keys, focus and both item paths. Its new bidder test failed because a previous buyout still had an outstanding bidder refresh. That test is tracked with C3.

## Later checks

- The fishing test `221-regc3` showed No fish are hooked at 17.63 yards and the stock loot panel for Raw Brilliant Smallfish at 20.29 yards. AzerothCore at `4c60fb82dcf3` checks the spawned object, phase and 3D range in SpellHandler.cpp. The fishing-node base range for use is 100 yards plus the two object sizes. In GameObject.cpp the type-17 branch requires the owner before allowing loot, skill change or channel completion. The editor checks the foreign-owner rejection and the client range boundary. No foreign use reaches the server through the ordinary picker. The 100-yard limit and the server's rejection of a deliberately foreign use were inspected in source only.
- The [rendering checks](RenderingChecks.md) cover the repaired sight lines for all three flames. The [packet and control checks](ProtocolReadback.md) cover the corrected bidder test, fresh vehicle GUIDs, possessed movement, objective refresh and calendar reads.
