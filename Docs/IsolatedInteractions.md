# Isolated guild, group and instance checks

December 13, 2026. Windows Development, enUS, 1280 × 900. See the [replay inputs](../Scripts/Verification/IsolatedInteractions/README.md).

## Scope and evidence

The local realm used its own loopback services, data directory and two disposable characters. It held a copy of static world data and empty account and character schemas. No existing player, guild or saved instance was a test subject. A native run required the installed executable hash, successful GameplayProbe steps, a clean client error check, expected wire direction and body length, ordinary logout and no bank writes. Compare the database before and after each interaction. Captures and redacted results are in the workspace under `logs/wowunreal-packet-audit/20261213-bank/`.

## Guild vault

The original Windows executable `D187907F25D6` received 61 bytes of guild permissions at login. Standing next to Stormwind vault 187329, the camera probe could not find a rendered target. There was no vault on the wall and no activation on the wire (`old239c`). The client now recognizes guild bank objects by game object type 34, uses the display from the server and checks interaction distance. The human vault here resolved to display 7607.

The stock guild bank addon references shared templates through `..\..\FrameXML`. The loader now resolves relative paths against the including directory before collapsing parent segments. A separate editor check covers the shared path, a local script, a rooted include and an attempt to leave Interface.

1. With the member, click the vault in the world. Check the first tab, slot 14, adjacent empty slot, money, quota, view and deposit flags and disabled money buttons. The expected stack is 7 Wool Cloth, with 3 stacks of daily allowance and a balance of 123456 copper.
2. Try the second tab with the member. No tab request may leave the client and no item link may be exposed. Close the window with Escape. Contents and balance must clear. Reopen, require another full list and explicitly refresh.
3. With the leader, open the same vault, select Reserve and check 11 Linen Cloth, then return to Supplies. Check both players against the same immutable ledger.

The server sources are AzerothCore's guild permission, activation and tab handlers and guild bank list serializer. The client requests current permissions before activation. A full list replaces the selected tab, a partial list updates individual slots, and permission loss clears cached contents. A response after closure must not reopen the window. Editor tests also cover stale, truncated and restricted responses.

This pass is read-only. Item movement, deposits, withdrawals, purchase, log and tab editing are outside it.

## Party confirmation

Quest 3702, The Smoldering Ruins of Thaurissan, carries the party-accept flag. Two eligible level 54 characters form a fresh group at Royal Historian Archesonus in Ironforge. The giver opens the NPC menu and selects the quest. The foreground recipient is the subject of this test. The background client invokes the active quest dialog's `AcceptCurrentQuest`, which calls the regular button handler. Two initial attempts to use a pointer in the background window produced no NPC acceptance packet. Background pointer behavior remains unverified.

Use the quest handler on the server as the reference. The NPC accepter sends one 16-byte `0189`. The recipient should see `019C` with the quest id, the localized title and the sender's GUID. Its name must resolve to the other player. Assert the displayed text and Yes and No buttons, no quest in the recipient's journal before choosing and no ordinary quest-sharing exchange. A Yes sends one four-byte `019B` and creates a journal entry. No sends no confirmation and leaves the quest only on the NPC accepter.

## Raid warning

The test character logged into map 249 with a provisional bind to the raid leader's completed 10-player Onyxia save. The reference is AzerothCore's instance-entry warning, instance lock response handler and automatic bind on timeout. The client received a nine-byte `0147`, resolved Onyxia using the matching map, difficulty and encounter mask, and displayed the stock instance name, time left, 1/1 completed encounters and two buttons.

| Choice | Client response | Server readback after logout |
| --- | --- | --- |
| Leave Instance | One byte in `013F` | Map 1, no permanent bind |
| Accept | One byte in `013F` | Map 249, permanent bind to the leader's save |
| Wait for expiry | No `013F` | Map 249, automatic permanent bind |

The server kept the completed encounter mask of 1 but serialized its internal boss script state as `O L 0` on unload after the first decline. The initial QA assertion expected the supplied `O L 3`. Rechecked the actual map, save, mask, leader, membership and permanent flags on that same run. Preparation restored the input state before each subsequent run. This checks the bind decision. It does not certify boss persistence, combat, the entrance portal or extension of an older save.

The client waits for a free popup slot before presenting either decision. A click on a superseded offer cannot answer its replacement. `WowUnreal.Hud.QueuedWorldConfirmations` simulates four busy slots with the real packet handler and Lua bridge. The paired client runs cover stock FrameXML with available slots.

## Calendar and tooltips

An owner created a private event and invited the other character. The guest accepted, logged back in and selected Remove Invitation from the month menu. The sole mutation was `0433`, followed by `0441` and `043B`. After refresh the guest had no invitation. The owner logged back in, saw the original event with only the owner on the list and confirmed deletion with `042F`. The final guest session and the database both showed no event or invitation.

The first run also caught a visible overlap between the day tooltip and the context menu. The stock calendar uses `ANCHOR_RIGHT`. The original game tooltip implementation positions the tooltip's lower left at the owner's upper right. The client now uses the same eight owner point pairs before and after the tooltip grows, retaining screen bounds and separate cursor placement. Compare `leave4-guest-leave/05-guest-remove-invitation-menu.png` with `leave5-guest-leave/05-guest-remove-invitation-menu.png`. Both captures use the same right-click sequence. Also check the occupied and empty adjacent bank slots.

## Unit names

The name from vehicle route 238 and a wider string were applied to the standard player, target and small focus labels in an offline HUD session. The old build showed the middle of the name. The fixed client fits the prefix plus an ellipsis where needed and restores the entire short string. This is a label test, with no vehicle movement. The editor checks the Slate text, a width change and the complete string returned to Lua. The three capture points are in `logs/wowunreal-hud/bank-names-b4/`, with controls in `bank-names-c7/`.

## Results by executable

| Installed SHA-256 prefix | Client sessions | Checks |
| --- | --- | --- |
| `09BB0E089E68` | 15 connected sessions and one offline HUD run | 320 connected steps, 15 offline steps, 475 editor tests |
| `C8FFF8951BDC` | 8 connected sessions after the tooltip change | 198 connected steps and 476 editor tests |

The second build changes tooltip placement and its editor coverage. It reruns both vault roles and all six calendar phases. Quest and raid results refer to the first build. Counts are for accepted runs, including their logout steps. Both editor suites had zero failed or warning-bearing tests. The editor still reported four missing engine image files during startup. The accepted client sessions logged zero warnings or errors.

Local result files are `verified-pass.json`, `tooltip-pass.json`, the individual session directories, `proof-b5-staged.json` and `directions-final.json`. Vault runs use `m4`, `l4`, `m5` and `l5`. Party runs use `pb4` and `pdb4` with giver and receiver suffixes. Raid runs use `raid4-no`, `raid4-yes` and `raid4-time`. Calendar runs use `leave4` and `leave5` with phase suffixes. The fixed 893-direction review finds 92 outgoing and 66 incoming directions still needing investigation. The 158 include conditional and unsupported paths. Each requires a separate applicability check.
