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
