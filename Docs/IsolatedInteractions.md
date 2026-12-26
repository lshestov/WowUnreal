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

## December 13 follow-up on calendar, vault and creature control

All runs below used disposable characters on an isolated local realm. The session directories and readbacks are under `logs/wowunreal-packet-audit/20261213-sync/`. See the [replay instructions](../Scripts/Verification/IsolatedInteractions/README.md).

### Calendar and live vault

In seven independent logins (`edit1-*`), Bankkeeper created a personal event, attempted an invitation to a nonexistent player, retried with Banktester and changed the event. Closing an unsaved draft and submitting with no current selection sent no update. The owner sent one `042E`. Its `0444` reply and the stored row agreed on the new title, description, meeting type and both times advanced by five minutes. The guest saw the change after login, chose Tentative, logged in again and declined. The owner saw Declined and removed the invitation before deleting the event. The guest saw an empty day. The database had no remaining event or invite. The server error for editing a deleted event is covered by the editor test, separately from the live invitation error.

In `sync1` the leader and member opened the same Stormwind vault. With the member window continuously open, the leader deposited 123 copper, changed the first tab's title and icon, moved seven Wool Cloth and granted view access to Reserve. The observer saw 11 Linen Cloth and three remaining withdrawals. Revoking visibility discarded the contents and returned the member to the first tab. The subsequent inverse move reached the client as a 43-byte `03E8` without a tab query. Each rank change requested fresh permissions and renewed the vault subscription. The original name, icon, stacks, money and rights matched the initial snapshot. The member sent no writes. The two money journal entries were checked on the server. AzerothCore does not journal moves within one tab. Leader writes are fixed local probe operations. Regular players still have read-only bank controls.

### Control changes

The old build showed Unknown for the first Eye of Kilrogg and retained the imp portrait throughout Dream Vision. The new one updates the frame when the charm changes and when a late creature query supplies its name. In `eye2`, two Eyes moved 6.45 and 6.50 yards while the caster stayed still. AzerothCore temporarily removes the imp during this spell. Both returns restored its name, Firebolt and Follow. The imp's persistent row matched the next session.

In `dream2` the imp stayed alive under its original runtime GUID. Dream Vision moved 9.57 yards without moving the caster. After the server cleared the puppet bar, the client requested the remaining pet once and received the 124-byte action bar. Follow sent a 20-byte pet command and normal player movement resumed. In `demon3`, two casts of Enslave Demon transferred commands between two different Felmusk demons. Dismiss on the second portrait sent the release command and both pet frames disappeared before the test-only combat cleanup. Editor checks exclude a stale bar and hunter pets from that command.

### Paired window input

The two `bg2` sessions used the real quest 3702 Accept button. Slate granted and released capture to an isolated virtual pointer in a background window. The desktop pointer and foreground window remained unchanged. Both characters received the quest in their journals and on the server. Two additional native pointer attempts (`fg3` and `fg4`) hit and held the visible button, and both quests persisted. Windows reported that the game did not own the foreground. Those attempts are excluded from the accepted count. The probe change is confined to automated dialog input.

### Layered entry floors

Area trigger 2848 sends a character to (29.1607, -71.3372, -8.18032). Both the client WMO and the server VMAP put the upper floor at Z -8.18033 in SpiralDown, group 4, ID 13556. Four collision faces cover the first ten yards along heading 4.58. The former vertical clearance check embedded the bottom sphere about 4 cm into the incline. It selected a lower surface at Z -12.77182, leaving a visible gap across the corridor. The capsule center was 0.90 yards above that lower surface. The two numbers refer to different points.

The corrected overlap check and the actual placement share the same center calculation. The vertical lift above flat placement is radius times (1 / normalZ - 1). The editor covers two levels, a flat floor and an obstructed ceiling. A repeated server position check (`onyxia/onygps` and `onyxia/onygps3`) reduced the support height error on arrival from 4.59 yards to less than 0.001 yard. The floor remained on the expected slope after 7.89 yards. See `floor/portal-agreement.json` and `onyxia/entrance-floor-source.json`.

A separate run without elevated character permissions (`onyxia/ony3`) verified the ordered `00B4`, `003E`, `00DC` transfer, the loading screen, the first ready frame and the 25-point entrance survey. The ramp was continuous. Leave Instance returned the guest to Kalimdor. Only the leader retained a permanent bind.

### Follow-up results by executable

| Installed SHA-256 prefix | Sessions | Steps | Scope |
| --- | ---: | ---: | --- |
| `C3677F77514C` | 9 | 255 | Calendar and vault pair |
| `703B773E29A9` | 5 | 171 | Controlled units and background quest pair |
| `843F8046DD0D` | 4 | 163 | Onyxia transfer twice and vault pair again |

In the final vault replay, the first attempt clicked before the stock button reflected the new access. Guild UI events run on a 0.2-second update. The revised observer requires a visible, enabled button with the expected tab title before clicking. It observes the actual callback, one tab query and the stack in the same run. The nine database states and final journal in `sync4` match `sync1`.

The 18 accepted sessions include 589 steps and normal logouts. Their logs contained zero warnings and errors. Each build passed 477 editor tests without warnings in the tests. Four engine PNG warnings remain during editor startup. `verified-pass.json` separates accepted runs from foreground diagnostics. The fixed 893-direction review now leaves 157 to investigate, 91 outgoing and 66 incoming. Four new vault probe sends remain in that count. Only the calendar update moved from the review list into player-facing code.

## Guild logs, raid resets and camera fade

On December 13 we used a disposable copy of AzerothCore at `4c60fb82d` with two temporary characters. The Windows probe used the original UI, normal logout and packet capture. The local evidence root is `logs/wowunreal-packet-audit/20261213-next`. See [replay conditions](../Scripts/Verification/IsolatedInteractions/README.md#guild-vault-journals-and-item-links).

### Raid lockouts

The three `raid/c2-*` sessions on Windows build `62241875FFFA` completed 59 steps. Raid Info sent 0292 once per change. The server replied with 0471. The saved-instance request 02CD and reply 02CC confirmed the state. Onyxia remained save 1 on map 249, difficulty 0. The owner's extension flag changed from 0 to 1, then to 0 and stayed 0 on the third login. The calendar moved the reset by a week and restored December 20 at 07:00 after cancellation. No other character acquired a bind.

The packed update has only minute precision. The client preserves the exact reset from the calendar snapshot plus the server delta, or requests a new snapshot when the old deadline is unavailable. The editor tests the last second of December 31, duplicate notifications, a stale reply during cancellation and a personal event on the same day. An actual weekly reset still needs a separate run.

### Floor and camera

The VMAP survey covered 276 portal destinations. We found an upward static WMO face near 234 destinations and a lower face 0.5 to 28 yards below it at 38. We selected the station platform at Deeprun Tram (2173) and the upper slope outside Ruby Sanctum (5872). The characters logged in at the destination coordinates and walked about four yards. These checks cover arrival and walking only.

On `62241875FFFA`, both login routes passed 33 steps. The first tram survey missed one edge column because of floating-point rounding in the loop bound. We widened only the survey bound by 0.000001 yard and repeated both routes. The two grids at each site yielded 36 points. Every recorded height matched the upper VMAP face within 0.000062 yard. After logout the server placed the characters 0.020 and 0.068 yards above those faces. See `floor/comparison-f2.json`.

A separate stationary zoom check reproduced a face and chest showing through the player's back at both locations. The shared masked material renders both sides. During fade the client now reads the original sidedness flag for each visible M2 pass. The same 60 steps and camera distances on `4858AB39A433` and `62241875FFFA` showed that the face and dark facets disappeared at the 1.5-yard arm setting. The background remained visible through the intended fade. First person hid the body and zooming out restored it. The equipped front quarter view on `07C5AFBFC079` revealed a separate depth issue. The two-sided orange cape can appear over the nearer arm during partial fade. There are also faint boundaries at overlapping arms and torso. The editor also checks an opaque two-sided cape after filtering out a different cape variant.

### Guild journals, links and transfers

An initial replay found a missing ScrollingMessageFrame method and repeated journal queries. On `B9229489AD92`, all six routes passed their original assertions. Inspecting the actual frames exposed a stale money label after a deposit and a tab name in place of the money log title. The revised checks read all three coin buttons and the localized title directly. They also switch side tabs without leaving the log. The editor covers a full tab snapshot and log response arriving in one tick, plus a transaction while an older log query is pending.

The leader deposited and withdrew 123 copper, moved seven Wool Cloth within a tab and returned them, then moved them between tabs and back. The server logged only the money changes and the two cross-tab moves. The member could read the permitted logs. Querying the hidden tab and querying after close produced no 03EE requests.

A split onto an incompatible stack returned 0112 without changing either stack. The successful split left four units in Supplies and three in Reserve. Merging them back restored the original stack. The database had six journal entries and the initial item GUIDs, counts, rights, slots and balances. These operations use the existing isolated Development probe. Regular player controls remain read-only.

Both roles saw a permanent enchant, a gap before two gems, the suffix and its scaled bonuses, and three remaining oil charges. The member closed the bank and clicked the same three links after a server round trip in a whisper to self. Enchant, socket and suffix data survived. The chat link provides no remaining-charge or current durability fields.

The first Soulcloth Vest capture showed one of three set names. After waiting 1.3 seconds on `7691D3464374`, the bank hover had both remaining names but the stationary chat link still showed only the vest. The shared tooltip now reserves rows in DBC order and fills them as item templates arrive. The bank and chat replay wait for Soulcloth Shoulders and Soulcloth Gloves without another hover or click. An editor regression supplies a reply out of order and switches to a Hearthstone before the last reply.

### Open comparisons

The pet name fixture measured the original PetFrame callback at local scales 0.75, 1 and 1.25 in Unreal. The long name extended about 84–86 UI units beyond the frame. The original XML supplies no fixed width. A matching original-client capture is still needed before constraining the region. Two attempts at the foreground quest click reached both journals, but Windows left another application in the foreground. We excluded them from the accepted sessions.

### Accepted checks

The installed 07C5AFBFC079 executable completed the six vault and chat sessions (g1-*, 434 steps) and the equipped camera route (cloak-n7, 35 steps). The equipped route checked item 1376 in the back slot, both close views and first person at the tram. The seven earlier sessions on 62241875FFFA covered the raid, layered entrances and both unequipped camera cycles. The 14 accepted online sessions total 621 steps with ordinary logout and clean client log checks. The offline label probe adds 29 steps. The latest editor run passed 480 tests with zero warnings in the tests. Four missing engine PNG files still produce editor startup warnings.

The fixed sample has 153 directions under review (89 outgoing and 64 incoming). Both directions of 03EE, outgoing 0292 and incoming 0471 now have live evidence. The extra fixture writes do not increase player-facing protocol coverage.

## December 13 follow-up on the disposable realm

The Windows captures, frame checks and server comparisons for this pass are under `logs/wowunreal-packet-audit/20261213-wave/` in the workspace.

### Weekly raid reset

Eight Windows sessions (112 steps, 07C5AFBFC079) covered two permanent ten-player Onyxia saves. On the isolated realm we set the next deadline for this map and difficulty, kept the normal seven-day period and let the world server perform the actual reset. With both calendars open, the ordinary marker and detail card disappeared on 043F, 0436 and 02CC. The extended marker and detail card updated to the aligned reset hour on 0436 and 02CC. The raid panel offered another extension. Neither client sent a calendar or raid query during the rollover. After a second reset both lists were empty. Starting the server with an overdue deadline gave the same results. Both clients agreed with the persisted instances and binds. No client change was required for these cases.

### Hunter portrait menu

The old build raised a Lua error at StaticPopup.lua line 1115 when the confirmation called the missing PetRename function. On C91C1A5EB763 the three h2 sessions completed 122 steps. Cancelling either action sent no request. The server rejected A with 0178. The player saw the short-name error and could retry. A second 0177 succeeded and the client fetched Ashrunner with 0052 and 0053. The next session showed Ashrunner in the portrait and at the stable. Confirming Abandon sent one eight-byte 0176. AzerothCore cleared the bar twice (SetMinion and RemovePet). The last login and database readback showed no active pet and the original Bramble still in slot 1. No pet spells were left without an owner.

The stock portrait menu and dialogs ran in the Windows client. The stable check selected the English service by text. A separate hidden-window mouse trial did not deliver the click and provides no evidence about foreground Windows input.

### Remote player movement

Two Windows clients stood next to the Stormwind guild vault. On C91C1A5EB763 the observer still saw the other player in the air after several position relays. Each packet advanced the model for only a single rendered frame. The first correction fixed standing height but still showed only 13.57 cm of a 155.78 cm jump. The final change follows on-foot position updates every frame with a shorter response time in the air.

On 138FF1F0CA79 the initial discrepancy was 104.73 cm. The actor root matched the first corrected position after 0.70 s. During the jump both sampled peaks were 159.00 cm above the floor. After landing and after a short run and stop the measured differences were below 0.01 cm at 0.70 s. The two motion sessions completed 47 steps. Before the first relay the observer still has only the position supplied at spawn. Separate motion sources for vehicles, transport, splines, knockback, flight and swimming remain outside this check.

### Guild bank interruption

Five Windows sessions (178 steps) compared UI state, packet order and persisted items, bags, money, permissions, quotas and journals. On C91C1A5EB763 an overdraw of 123457 copper against a 123456 balance and a stale move from Reserve after revocation were both rejected silently. A subsequent read returned unchanged data. The member lost access while the vault was still open and the leader still saw all eleven linen.

Both disconnect cases sent one 25-byte 03E9, lost the connection before consuming any vault reply and re-entered the world in the same process. With an immediate disconnect, all seven wool stayed in Supplies, three withdrawals remained and the journal stayed empty. With a held read on 138FF1F0CA79 the original item identifier moved to the bag exactly once. Two withdrawals remained and one journal entry was added. Neither run retried the transfer. The ordinary bank UI stays read-only. The interruption uses a guarded Development probe on the isolated realm.

### Layered entry checks

Four Windows routes completed 84 steps. The first two on C91C1A5EB763 covered the Blackrock ramp and the sloped lip at Ahn'kahet. The two Dalaran routes on 138FF1F0CA79 started at the same XY on different levels. The lower route swam four yards and rose 0.27 yards with Space while the breath bar was draining. No transfer or layer change occurred. The server saved the character 3.23 yards below the surface. Across 11 surveys (99 samples), the maximum difference between the Unreal floor and the original VMAP surface was under 0.00003 yards. These destinations required no collision changes.

### Verified builds

The final Windows build (138FF1F0CA79) repeated all 122 hunter steps in h3 after the duplicate request guard was added. Editor also checked a second abandonment request for the same pet while the name timestamp changed.

The accepted report counts h3 once, excludes diagnostic trials and records the executable hash for each of the 22 Windows sessions (543 steps). The weekly reset used 07C5AFBFC079. The bank and floor checks span C91C1A5EB763 and 138FF1F0CA79. All accepted client logs passed the Lua, engine and protocol checks. The final Editor run passed 482 tests without test warnings. Four engine PNG warnings remain during Editor startup.

The workspace report `logs/wowunreal-packet-audit/20261213-wave/verified-pass.json` lists the sessions and frames. The adjacent `proof-r3-final.json` compares the installed package with the build artifacts and records any documentation or verification changes since staging.

## Player withdrawals, paid dialogs and positions at login

The installed Windows Development passes are recorded under `logs/wowunreal-packet-audit/queue-5285a94` in the workspace. Each row in `verified-pass.json` identifies the installed executable and the route. Baseline screenshots, diagnostic builds that used an earlier package and incomplete runs are excluded.

### Paid NPC choices

On the previous Unreal build 138FF1F0CA79 the paid option was disabled. On 02CFC440E46C five sessions (96 steps) used the rendered Slate rows and confirmation buttons for Behsten in Stormwind. The game displayed the server question and a cost of ten gold. Cancelling preserved the menu and the balance. With 99999 copper the player saw the insufficient funds message. Neither case sent 017C.

At 200000 copper, accepting the stop option sent a single 16-byte selection and left 100000 copper. The persisted NO_XP_GAIN bit was set. After logging in again, the reverse option cost exactly the remaining balance and cleared the bit. A further login offered the original option and showed zero copper. These checks cover the player flag and the charge. The test did not award any experience. They use Slate input and do not establish foreground Windows mouse ownership. Coded options that require text input remain disabled.

### Height before the first movement relay

Six installed sessions (75 steps) compared actor roots with actual create and movement packets. In Stormwind the previous Unreal build displayed the saved Z of 100.590 until the first correction. The floor is at about 99.543. With the fix the observer saw the arriving player on that floor while the network height was still 104.73 cm higher. The first movement update arrived after 16.49 s. Both players' feet were visible on the tiles in the pre-relay screenshot. The jump reached 152.72 cm visually and 155.44 cm in network samples. The model and network positions agreed after landing and stopping.

In Dalaran the observer was submerged at Z 605.79 and the arriving player was on the passage directly overhead. With a saved Z of 616.34 the model displayed 615.314 before the relay, matching the later server position. A control at 615.294 preserved that height until the first relay moved it by about 2 cm. The two waits were 23.60 and 29.75 s. These were measured login delays on loopback. The observer could not see through the ceiling, so these checks use the measured model transform and the arriving client's view.

### Valiance Keep in both directions

Two 44-step routes sampled the gate with each side as the starting point. All twelve samples had complete WMO streaming. The player crossed between floor groups 4 and 3. At the outside stop looking out, the camera remained in group 4 with collision hits in 2, 3 and 21. At the inside stop looking in, all three rays hit group 4 while the camera was in group 3. The arch and supports remained visible and the minimap changed between rooms in both orders. The earlier experimental render mask stays disabled.

### Guild bank withdrawals

The earlier read-only descriptions refer to previous builds. On AF39D5E724C7 a member can right-click a visible stack to withdraw it in full. Gold, split stacks and deposits have separate controls and are outside this change. The client checks access, allowance, cursor and pending state before sending a single 25-byte 03E9. The UI locks the source until the tab and the inventory reflect the move. If the realm is silent, the client queries the tab once. A timeout closes the panel and requires a fresh activation.

Eight sessions covered 233 steps. Each started with fresh disposable characters and bank data. The test compared the open panel, the packet directions, the guild journal and the persisted inventory.

* A normal click moved all seven Wool Cloth under the original identifier. Two right clicks on the same FrameXML button before the next update still sent one request. The source became empty, the label dropped from three stacks to two and the journal gained one row. The first captures were early enough to show the old slot after the bag changed. The accepted routes wait for both the visible label and the slot count before capture. The panel stayed open.
* With all 16 slots occupied and 13 Wool Cloth in the first stack, the result was 20 in that stack. The original source row survived in the server's item_instance table with owner zero. The separate source-links.json check found no reference in the character inventory, guild vault, mail or auction. This is a server cleanup issue. Never remove all rows with owner zero, since live bank items also use that value.
* No allowance produced an error with no 03E9. With no room for the item, the server gave no direct result. One 03E7 readback and the unchanged 03E8 matched the no-space condition. The player saw the inventory full message instead of the earlier generic error. Both the standard and fresh-tutorial checks preserved the inventory, quota and journal. The Full Bags text, Close button and HUD were readable in tutorial4-full. A glyph issue from one mixed-package trial did not recur in this installed run.
* In both disconnect cases a right click sent one transfer before the connection closed. After login in the same process, the immediate case showed three withdrawals remaining and an untouched source. With reads held briefly the request committed and the player had seven cloth, two withdrawals left and one journal entry. Neither session retried the transfer.

AzerothCore's auto-store handler addresses the current occupant of the slot. It reads the supplied item information without enforcing an atomic match. Test replacement by a second member before treating the operation as safe against concurrent slot reuse.

### First viewport draw

One offline run on AF39D5E724C7 used just the initial-abbey step from route 17 at 1280 × 900. With a fresh user directory and uncontrolled system file cache, the first scene draw under WaitForMovieToFinish began 42.982 ms after setup began. Scene submission was at 85.088 ms and the draw ended at 90.344 ms. The first ordinary sample was at 214.682 ms with all 25 terrain tiles pending. The first tile loaded about 120 ms later. The stream took 315 ms to the first tile and 1572 ms to the last tile from queueing.

These are game-thread CPU timings. They do not measure display presentation, first playable frame or online entry. Insights reported allocation tag errors during import. Only CPU timing events and the independent client log and frame samples were used.

To replay the analysis, capture the isolated step with `-wowstreamprofile -wowperfnoimages -trace=cpu,frame,bookmark,rendercommands,rhicommands -NoTraceTail -tracefile=<path>`. Export `TimingInsights.ExportTimingEvents <events.csv> -columns=ThreadName,TimerName,StartTime,EndTime,Duration,Depth -threads=GameThread` in Unreal Insights. Put events.csv beside frames.csv, client.log and runtime.json. Run `node Scripts/Verification/Measure-FirstViewport.mjs <directory>` with a current Node.js installation. The local timing and input evidence is in `viewport/v4-a`.

### Installed results

The accepted sample includes 21 Windows client sessions, 492 steps and clean client logs across two installed builds. The separate offline trace is excluded. Editor passed 487 tests without test warnings. Startup still reports four unavailable engine PNG files. The final package check compares all six deployed artifacts and runtime sources with the staged inputs. See `proof-v4-final.json` for the verification and documentation differences after staging. Reproduction instructions are in the [isolated route guide](../Scripts/Verification/IsolatedInteractions/README.md#right-click-withdrawals).

## Foreground, camera and water checks

The December 26 follow-up used Windows Development at 1280 × 900. The workspace receipts are in `logs/wowunreal-packet-audit/queue-bd2f311/`, with offline pet captures in `logs/wowunreal-hud/queue-bd2f311-pet-*`. Build identifiers below are installed executable SHA-256 prefixes.

### Accepting a quest in the foreground

On AF39D5E724C7 the quest worked, but the development probe could also report success while Windows gave another application focus. On 28E3A6C28F4E, the foreground route waits for the game window before moving the cursor and requires focus again while Slate holds the button. The two observations in `party/fg-q1-capture.json` show the visible game window in front and the cursor on the target. Slate's simulated primary press retained capture. One 16-byte 0189 accepted quest 3702 from the Royal Historian. Both party members had status 3 after logout. This tightened the probe. The player's quest acceptance code is unchanged.

### Close camera and two-sided equipment

Compare `cloak-base/02b-cloak-near-front-quarter.png` with the same view in `cloak-q1`. On the original build the far side of the cloak appeared over the nearer arm. The body and equipment now share a depth-writing dither mask during camera fade and retain the authored sides of each section. The shoulder occludes the cape and the back view still shows the outer fabric. The original translucent effects keep their blend path. The second route (`close-q1`) also held the angle, moved into first person and restored the four-yard camera distance. Fine grain remains visible at very close range, especially at half a yard.

### Boarding and swimming under the same ramp

At Menethil, the pier, ramp and deck on 6AFC64643C60 were within 0.003 yards of the independent collision data. The round trip on The Lady Mehley used one 038D per crossing and no jump. The Hillsbrad bridge control also kept the swimmer below the deck on the original build and on B2170F226F37.

A separate entry beneath the pier exposed a login problem. With feet at −0.75 yards the floor search placed the swimmer on the seabed at −11.0552. The same recipe now lets movement apply its normal immersion threshold when the local player arrives in clear liquid and has no walkable floor within a step. All four samples through and beyond the ramp and back under the pier read −1.5275 yards. There was no transport attachment. At the same horizontal coordinates in Dalaran a submerged arrival could swim and ascend while a dry arrival stayed on the upper floor. The outdoor swimming test also covers shallow water and a tunnel ceiling between the player and exterior water.

### Reopening a merged stack

In `repeat-q2-merge` a member with a full backpack right-clicked seven Wool Cloth. The existing stack of thirteen became twenty. After the test world restarted, `merge-reentry-q2/post-restart.json` confirmed an empty source slot, two remaining withdrawals and the same bag item. The old source `item_instance` row still existed with no references from inventory, guild storage, mail or auctions. The check did not remove the row or alter server code.

### UI scale and pet names

On 28E3A6C28F4E every slider request returned 1.4068 at this resolution. The client now stores the requested value separately from viewport conversion, respects the checkbox and applies the saved setting to UIParent. At 75%, 90% and 100% the effective root scale was 1.0551, 1.2661 and 1.4068 on FEDCC5C1B5EC. The pet and player scaled together. The long name remained on a single line with a positive gap below the resource bar. The 23-step fixture calls the stock controls' callbacks. A separate editor check verifies old and new input coordinates and the lifetime of a detached Slate overlay.

The original PetFrame XML anchors PetName once and supplies no fixed width. The original font string code derives the missing width from the text. Independent measurements using FRIZQT__.TTF and the six local-scale captures support retaining the full name. Forcing only the pet frame to 75% can overlap the player bar. Scaling the pair or using the normal UI scale control kept them separate. We did not obtain a matching live 12340 screenshot. The supported manual range is the stock slider's 0.64 to 1.00. With the override off, the existing automatic Unreal layout remains in effect.

### Stale and concurrent withdrawals

A member saw seven Wool Cloth but received four on the earlier build. A second client had moved three before the first panel repainted. The button now checks the last displayed item fields against the current slot and the right-button press. A change discards the action without automatically retrying it.

In `concurrent/split-q3-comparison.json` the real server update preceded a deliberately delayed panel refresh. The old click and the simulated held release both left the allowance at three and sent no 03E9. The next click on four sent one request, moved four to the member and left three in Reserve. In `concurrent/race-q4-comparison.json` both clients saw seven and clicked 1.6 ms apart. Each sent one valid request. Only one bag received seven and the journal gained one entry. B2170F226F37 also moved the intended stack by native viewport input after the open panel shrank to 75%.

The list supplies no item instance GUID. An indistinguishable replacement or a swap after transmission still requires server-side validation. The Full Bags tutorial was readable at first login with a reset tutorial state while the editor was starting. The refusal kept all sixteen bag slots, the bank and the daily limit unchanged.

### Windows sample

The accepted sample in `verified-pass.json` includes the controls on earlier builds. The 24 online sessions completed 700 steps with normal logout and no client errors. Eight offline HUD runs completed 212 more steps. One client on 28E3A6C28F4E reported a 1.62 ms shader preload wait. The final editor run passed 488 tests with no test warnings. Four missing engine PNG files still produced startup warnings. Between FEDCC5C1B5EC and B2170F226F37 only the editor test fixture changed to keep its Slate root alive. The final package receipt is `proof-q4-final.json`. See the [replay guide](../Scripts/Verification/IsolatedInteractions/README.md#foreground-cloak-and-pet-checks).

## December 26 vault deposits, chat and world entry

The Windows evidence is under workspace `logs/wowunreal-packet-audit/queue-e229ffc`, with offline runs under `logs/wowunreal-hud/queue-e229ffc-*`. The starting installation was B2170F226F37 at e229ffc. The [replay guide](../Scripts/Verification/IsolatedInteractions/README.md#hud-resizing-vault-deposits-and-tram-entry) describes the temporary profiles, amounts and controls.

### A deposit from the guild bank window

The original Guild Bank button and confirmation call `DepositGuildBankMoney`. The client had disabled the button and registered a stub. A member can now deposit money even without permission to deposit items in the selected tab. No client-side balance is credited before the reply. A pending transfer survives closing the window and blocks duplicate sends. The client handles an explicit bank-full result immediately. For an ambiguous response the guard checks the player's balance for ten seconds and never retries automatically. A concurrent wallet adjustment coalesced with the deposit can still cause an unconfirmed result.

* In `vault/deposit-r3`, both characters opened the bank. The member used the Slate button and the original popup's input helpers and acceptance callbacks. Cancelling and attempting 10001 copper with 10000 in the wallet each sent zero requests. The accepted 123 copper produced one 12-byte 03EC body. The member ended with 9877 and the guild with 123579. Both windows displayed the same new money log row and the database had one event. The route waits for the text in the scrolling frame as the cache can update before FrameXML paints the transaction.
* The capped fixture starts one copper below the server limit. Two copper elicited guild command 22 and result 28. The stock string refers to a full tab. The same open window accepted one copper immediately afterwards. Both requests produced just one committed event, and there was no delayed second error.
* In the equal-count replacement the leader swapped seven wool for seven linen. The member's first right click while the painted wool lagged behind the cache sent no 03E9. The next click after repaint sent one 25-byte withdrawal. The original linen GUID moved to the member's bag, the wool remained in Reserve and two withdrawals remained. The scaled control also matched the ledger after the UI changed to 75%. This covers an update delivered before input. AzerothCore dispatches the inventory transfer by tab and slot, leaving server-side validation after send unresolved.

Within the existing sample of 893 directions, `CMSG_GUILD_BANK_DEPOSIT_MONEY` moved from QA-only to a player send path with wire evidence. The 148 review entries consist of 85 sends and 63 receives. The sample contains 144 directions without a static path, three QA-only sends and one event-only direction.

### Scale, resolution defaults and chat

Wrath's `ScaleToScreenSize` applies the automatic scale from viewport pixels. Replacing the bootstrap root during FrameXML load used to lose this value. In the 1280 by 900 control the scale was 1 even though automatic mode was enabled. The fixed client started at 0.90, 0.96 and 1.00 at heights 900, 800 and 720. The same long pet name retained a positive gap from the player's resource bar through manual scale changes and return to automatic.

The original Resolution panel used to hit a missing `RestoreVideoResolutionDefaults`. After changing the scale to 73%, locking the window and changing gamma, the stock These Settings confirmation restored automatic scale, neutral gamma and an unlocked 1280 by 720 window. The project configuration supplies that size in place of Wrath's adapter selection. The Effects page's far clip was unchanged. These checks cover the tested display settings. Fullscreen persistence, adapter format selection and support for each legacy graphics switch require separate checks.

At 75%, 90% and 100% a partially visible older message used to extend through the upper edge. The scrolling frame now admits whole preceding messages while permitting the newest message to exceed the view. A single upward scroll exposes both the previous long entry and the oldest marker. At a fixed 90%, a 1280 to 1440 width change used to shift the moved window's left margin from 20% to 17.78%. The client now fires one floating chat update and keeps 20% in both manual and automatic modes.

### Late collision in Deeprun Tram

An observer could receive a remote player's create before the first global WMO group streamed. There is no local ADT on map 369. The early ground check used to stop retrying and the observer still saw the original height of −325 cm after loading the platform. The independently sampled VMAP floor is −429.65 cm. An arrival after the platform had loaded already worked on the starting build.

The client now waits for the global WMO's initial collision before settling the model. In the late case the model was created 693 ms before the observer completed streaming. Both orderings put the model at −427.65 cm, 2 cm above the floor, while the network height was still −325 cm. The first movement relay reconciled the network state without a vertical jump. The editor fixture also covers a partial load with a different lower group already present. See `peers/reference.json`, `peers/base-race-pair.json`, `peers/r3-ready-pair.json` and `peers/r3-race-pair.json`.

### Windows verification on E654AD757E66

The final sample includes ten online client sessions with 253 completed steps, ordinary logout and a clean Lua and protocol scan. Eight offline HUD runs completed 119 steps with no warnings. In the equal-count run both clients logged one XAudio2 warning during the same change of Windows output device. Audio continuity during a device switch remains open. Editor ran 491 tests with zero failures and zero test warnings. Four engine PNG files still produced startup warnings. See `verified-pass.json` and `proof-r3-final.json` in the workspace evidence directory.

## Guild bank controls and inventory refresh

The December 26 follow-up uses the [stack and money recipes](../Scripts/Verification/IsolatedInteractions/README.md#guild-bank-stack-and-cash-controls) and Windows build `F8A497DE2DB6`. Local evidence is under `logs/wowunreal-packet-audit/queue-1ee41e4/` in the workspace. Each case uses disposable characters. The vault starts with 123456 copper. The scripts drive the original controls, check packet counts, read the visible labels and compare the final state with server records after logout.

### Selecting an amount

On `E654AD757E66`, the member's Shift modifier was down but the split dialog never opened. The leader saw an unlimited allowance with a disabled withdrawal button. The reference controls are the stock GuildBankFrame, StackSplitFrame, ContainerFrame and StaticPopup scripts. The selected-slot branch in the 12340 guild bank implementation limits an incoming stack to the available space. AzerothCore's bank swap handler distinguishes a 23-byte selected-slot transfer from the existing 25-byte right click.

On the revised client, cancelling the dialog or pressing Escape after selecting two leaves all seven units in Supplies and sends nothing. A fresh selection puts two in the first backpack slot. Returning two into an empty slot leaves five in the original slot, two in its neighbor and two withdrawals remaining. The view-only member can take the same two but cannot deposit them. A soulbound robe stays on the cursor with the localized error and no transfer.

The first merge test passed the item and journal checks while the backpack still showed two instead of one. Repeating the test with an assertion on the visible count reproduced the stale label for 15 seconds on `7D0B62B54694`. A values update can change a stack without touching the player's slot GUID. The client now refreshes after applying the packet's changes to owned stacks and bag slots. The same test on the final build shows six in the vault and a single unnumbered unit in the backpack. Placing two on a stack of nineteen moves only one. Compare `tx/final-merge/failure.png`, `tx/release-merge/03-final.png` and `tx/release-room/03-final.png`.

### Withdrawing cash

A focused Slate single-line editor consumed Enter before the popup handler. The same Enter route stopped at step 38 on `F789BC502FA9` and finished all 61 steps on the final build. One 03ED withdrew 123 and one 03EC put it back. The two transactions are visible in `tx/release-leader/04-money-log.png`. The amount is set through MoneyInputFrame and the confirmation uses a Slate key event. Typing each digit is outside this check.

The repair-only member could not withdraw. A member starting at 2147483644 copper could take one but not two. A member with a 140-copper daily allowance could take 123 then 17. Each accepted withdrawal generated one 12-byte 03ED followed by a 03FE allowance query. Cancellation and local rejection sent no write. The wallet, bank balance and journal matched the database.

### Server persistence discrepancy

The member saw zero available after the final 17. Restarting the isolated world without restoring the seed brought the available amount back to 140. The bank still held 123316 and the member still held 140. No additional withdrawal was attempted. AzerothCore's `CHAR_INS_GUILD_MEMBER_WITHDRAW` inserts the money field but only updates the six tab counters for an existing row. See `tx/release-allowance/server-persistence-failure.json` and `tx/release-restart/01-after-restart.png`. A candidate query was replayed on temporary tables only. The server remains unchanged.

The client still requires an exact wallet update to confirm its own transfer. A second wallet change in the same interval can leave the result unconfirmed. Moving a selected stack directly between vault slots is a separate path. The client also cannot guarantee the server slot's identity after the request leaves the client.

### Windows verification on F8A497DE2DB6

Ten sessions completed 494 steps, including the read after restarting the world and the original right click at 75% scale. There were no client log warnings, Lua errors or malformed packet records. All 493 Editor tests passed without test warnings. The four missing engine PNG warnings remain at startup. The workspace report `verified-pass.json` tracks the client routes and the failing server persistence check separately.

## Display modes and native resize controls

The stock Resolution panel uses the actual game viewport and keeps the selected window size across borderless, fullscreen and ordinary windowed modes. Changing a dropdown does not apply the mode until Apply. Returning to the saved resolution after an external resize reconciles it with the live viewport. The window flags and the UI scale survive ReloadUI. On Windows the resize lock suppresses sizing edges and system size commands on the game window only.

On Windows `080B9233FCA8`, run `display-settings-reload-offline.json`, `resolution-defaults-offline.json` and `chat-width-change-offline.json` using the offline HUD runner at 1280×900. The four display captures measured 1280×720, 5120×1440, 1280×720 and 1280×720. The selected scale was 0.73 after both reloads. The panel reported 144 Hz on this display. Indexed resolution queries expose the rates reported by the active RHI. Changing the hardware refresh rate or display adapter is outside this check.

Run `Scripts/Verification/Test-DisplayResizeLock.ps1 -Name <unique-name>` on Windows with the packaged client installed. This uses a separate offline profile. The driver monitors the hidden client window by PID and class. It checks the response to sizing hit tests and applies an external programmatic resize. Eight points on the corner permitted sizing before locking, zero after locking, zero after reload and eight after unlocking. The dropdown restored 1280×720 after an external resize to 1440×900. All four scenarios passed 63 steps including the Defaults popup and width-only chat resize.

## Close camera blending and additional ramps

Windows `41F1B4055A7B` completed 46 camera steps and 82 steps on two additional ship paths. Reuse the [camera and dock recipes](../Scripts/Verification/IsolatedInteractions/README.md#camera-opacity-and-two-more-docks).

The local character fade now blends the nearest surface using custom depth during the transition. The fade retains the original cutouts and face rules. First person hides the model. Moving the camera back or detaching an item restores the previous materials and releases the temporary depth setting.

On the same cloak and route as `F8A497DE2DB6`, the high-frequency red residual at half a yard fell from 6.389 to 0.302 levels and at one yard from 5.972 to 0.384. The near shoulder occluded the cloak. In first person no model remained. At four yards the cloak was opaque again. The close view has a weak warm tint. Steam on a front view and highlights on the moving model merit separate checks with a fixed particle state.

The Kraken in Stormwind and the Moonspray at Auberdine each had one attach and one detach without jumping. The same GUID was retained across each ramp and deck. The maximum absolute error between the nine vertical floor samples and the independent VMAP survey was 0.0024 yards. These paths required no collision changes.

## Guild vault moves and session recovery

Use the [slot, tooltip and resilience generators](../Scripts/Verification/IsolatedInteractions/README.md#moves-inside-the-vault-stale-selections-and-interrupted-transfers). Each case restores a disposable realm. The two-player case keeps both players in the same guild.

* Before the fix a click on a second tab loaded the list but never sent the move. With the new cursor the client keeps the source across tabs and checks both endpoints. Within one tab the player can rearrange a stack even at zero remaining withdrawals. A two-unit split onto 19 out of 20 adds one. Cross-tab moves, returning a stack, swapping two different items and a denied partial exchange have separate packet counts and checks of both tab limits. A view-only tab denies the drop.
* The tooltip used to show Linen Cloth over the stale Wool Cloth icon. The stock button now uses the same slot revision for tooltip, mouse-down, release and quantity selection. In a pair of Windows clients an unrelated move kept the two-unit choice open. Replacing the selected seven wool with seven linen closed it. Only the writer sent item moves. A new selection picked up the replacement.
* A wrapped present initially reached the bank. Wrapped, conjured, time-limited, enchant-bound and soulbound items now stay in the backpack, with the appropriate stock error and no transfer packet. The item query parser also preserves area and map restrictions. Tests in Editor cover the two location fields and a cold template cache.
* A concurrent 17-copper reward had left the next request blocked. With a 140-copper limit the client withdrew 123 and 17 and deposited 157. The wallet returned to 10000 and the bank rose from 123456 to 123473. The write guard reconciles the personal wallet, bank observations and the ordered allowance response. An unrelated change alone cannot unlock an in-flight write.
* Development-only interruption checks use an exact outgoing request on the loopback world. Both the 123-copper deposit and withdrawal survived reentry in the same process, with one write and a fresh bank activation. These cases cover a transfer the server committed before the client saw the reply. A lost request before the server sees it remains untested.

The isolated AzerothCore world still omits money from the update of an existing daily withdrawal record. Wallet, bank and journal changes are checked separately from this failing persistence invariant. No server patch was applied.

### Windows verification on 080B9233FCA8

Eighteen bank sessions completed 977 steps. All reported a clean native client log and matched the expected packet counts, balances, items and journal. The separate daily spending check failed on the five withdrawal cases with existing member records. Four additional offline display sessions completed 63 steps. All 495 Editor tests passed without test warnings. Four missing engine PNG files still generate warnings at Editor startup.

## Guild bank tab administration and transfer confirmation

The stock tab buttons now offer the next purchase to the guild leader. The confirmation remembers the tab and price shown. The client reads the new permissions and catalog back from the realm and requests the new tab's contents even if the purchase button was already selected. Prices follow the six standard AzerothCore defaults. A realm with custom prices still decides what it charges.

Right-clicking a tab opens the original name and icon selector. Its item icon list excludes files absent from the installed MPQs. The Info page distinguishes an unread note from an empty one, keeps a draft while the same tab refreshes, and requires both view and text-update rights to save. A member can have those rights without permission to rename the tab or deposit an item. FrameXML receives one-based tab numbers. The protocol uses zero-based tabs.

Right-clicking an eligible backpack item sends a single move with destination slot 255. The server chooses partial stacks and open cells. The client checks the source bag slot and the total quantity of that item across the tab. The money cursor tracks the source of the copper, so returning guild money to a bank slot cancels the gesture. Clicking an inventory slot withdraws guild money. Clicking a bank slot deposits the player's money.

A second expense can be folded into the same wallet update as a deposit. An exact guild credit and a wallet balance lower than expected now trigger a read of the money log. Only a fresh final deposit entry for that player and amount in the same guild and journal revision can confirm it. A read from before the payment cannot confirm the write. The protocol has no per-payment ID. A newer unrelated entry can still leave the action unconfirmed. The client times out without replaying the transfer.

### Windows verification on 8796E3D16B75

[Reproduction instructions](../Scripts/Verification/IsolatedInteractions/README.md#tab-administration-right-click-deposits-and-access-changes) use a disposable loopback realm with two temporary characters. The installed client on `080B9233FCA8` previously stopped at the missing purchase tab, never sent the return of a right-clicked stack, and skipped the second deposit after a simultaneous wallet debit.

* Starting from an empty bank, the leader bought all six tabs with exactly 9350 gold. Each cancelled confirmation sent nothing. The sixth purchase exhausted the wallet without changing the vault's 123456 copper. A separate attempt one copper below the third price was disabled.
* A fresh login as the member after a world restart read the saved Russian title and note and saw the selected icon. A read-only member sent no writes. A member with view and text-update rights saved and then cleared a note. Opening the bank again returned an empty string.
* Seven wool returned from the bag filled a stack of 19 and left six in the first free cell. The receipt and journal recorded one withdrawal and one deposit. With two clients open, revoking access while a cross-tab drag was held removed the inaccessible stack and cancelled the selection. Releasing over the old slot sent no move.
* The cash cursor was picked up through Lua and delivered with native mouse clicks. The ordinary cash dialogs were exercised separately. A concurrent 17-copper expense plus deposits of 123 and 17 produced an ending wallet of 9843 and a guild balance of 123596.
* The loopback check interrupted each cash action before the first send and after sending it while the client had not consumed the reply. The original process logged back in and opened a fresh bank snapshot. Before-send runs had no writes or ledger changes. The two after-send runs each had one 123-copper transaction and no duplicate.

**Earlier realm result.** The previous server lost the amount spent on an existing daily withdrawal record. The wallet, guild balance and journal remained correct. Testing the old and corrected prepared statements against a temporary table gave stored totals of 0 then 0 and 123 then 140 respectively. The [rebuilt realm results](#guild-bank-restart-and-concurrent-updates) supersede this finding.

The final Windows run completed 33 sessions, 1691 steps and 95 captures on the same installed executable. All 17 bank and permission directions were observed across 03E6–03EE, 03FD–03FE and 040A–040B. Six runs recorded the separate daily spending discrepancy above. Client logs had no errors or warnings. All 497 Editor tests passed without test warnings. Four missing engine PNG warnings preceded the tests.

### Guild bank restart and concurrent updates

A separate loopback realm with two temporary characters ran the local AzerothCore revision `44c702a70`. The client and the world are separate builds. The daily counter and item persistence fixes require the server changes. Use the existing isolated guild setup and generate the following routes under `Scripts/Verification/IsolatedInteractions` with `--output` directed to a temporary directory per generator. Restore the seed between cases, keeping the same database throughout each restart case.

| Generator and case | Setup and observation |
| --- | --- |
| `make_vault_transfer_routes.py` / `allowance`, then `restart` | Give the member a daily limit of 140 copper with an existing spending row, an empty wallet and 123456 in the vault. Withdraw 123 and 17. Log out, restart only worldserver, then run the second route. The wallet held 140, the vault 123316 and the spending row 140. The two journal rows survived. The next one-copper request raised a UI error and sent no 03ED. |
| `make_vault_withdraw_routes.py` / `merge-run`, then `merge-restart` | Fill the backpack with a stack of 13 wool in the first slot and 15 other full stacks. Right-click the seven wool in Supplies. Keep the first stack GUID with 20, remove the source from both guild storage and item_instance, retain two withdrawals and one journal row. Repeat the readback after restarting the world. |
| `make_vault_broadcast_routes.py` / `member` and `leader` | Set both initial notes to the generator's OLD_NOTES and run the two routes together. The leader wrote Reserve then Supplies. A member with view access only to Supplies received no hidden 040A and one live Supplies update without querying again. Both UTF-8 notes persisted. |
| `make_vault_transfer_routes.py` / `inflight` | Set both stacks to seven. The isolated development probe has the leader swap them and request the old linen before processing the reply. The fresh tab showed seven wool, an unlocked slot and a single ERR_ITEM_NOT_FOUND. Both bag and withdrawal log stayed empty. Only the swap was recorded. |
| `make_vault_resilience_routes.py` / `cash-overlap` | An unrelated credit of 17 coincides with a 123 withdrawal. Withdraw the remaining 17 and return 157 by Enter. The ledger contains exactly three transactions. The client can act on complete confirmations before the next 200 ms HUD poll. |

The slot identifiers on the wire describe item types. Two instances of the same type cannot be distinguished by those fields. The server also checks the destination type on a bank swap, requires leadership for purchases and tab names, and requires both view and edit rights for note writes.

### Pet names and display settings

The local Windows 12340 client selected 1024×768. A summoned imp and the Unreal offline imp used the same two strings in the stock name handler. At scales 0.75, 1 and 1.25, the complete name was visible in both clients. At 0.75 it overlapped the player resource bar in both. The Lua effective scale now agrees in all six samples. Previously the 1.0 sample returned 1.4074 because of the Slate DPI adjustment. The cursor test checks a scaled button in the same 768-unit coordinate system at 1024×768 and 1280×900. The remaining difference in text metrics is shared with font rendering. The 12340 long string widths were 196.27, 179.20 and 183.04, compared with 159 for all three Unreal measurements.

For gamma, 12340 reported slider +0.25 for an exponent of 0.75, and writing +0.25 returned the same exponent. The client migrates existing multiplier settings once. Run `gamma-offline.json` through the offline HUD runner at 1280×720 and pass the run directory to `Test-UnrealGammaCapture.ps1 -Run`. The test opens Resolution, checks the forced Desktop Gamma box in a window and samples four solid gray regions across nine frames, including native D3D12 mode transitions. The neutral values were 97, 149, 188 and 223. They stayed fixed in a window and with Desktop Gamma enabled. Fullscreen at exponent 0.75 gave 124, 171, 203 and 231. At 1.25 it gave 75, 130, 174 and 216. The run restored the starting preferences.

## FontString measurements and wrapping

The earlier cold-window reference above used a 1024×768 configuration before the stock renderer had updated its pixel grid. The same glyphs reproduced those readings with a 640×480 grid. Resize the disposable 12340 window, return it to a measured 1024×768 client area and wait for layout before sampling. Use the same extracted fonts on both sides. Check the effective parent scale independently. A Windows client area alone cannot confirm the font grid.

In build 12340 the long pet name measured 190.67, 171 and 179.20 UI units at scales 0.75, 1 and 1.25. The short name measured 24, 22 and 21.60. All six pairs of region width, text width, height and effective scale now agree within 0.05. At 1280×900 a separate check uses the stock font object at equivalent pixel densities. The long name occupies 162, 186 and 209 physical pixels at root scales 0.75, 0.90 and 1. Rounding each glyph advance makes the local width change in steps.

Run from the client repository in PowerShell with a fresh run name for each capture.

```powershell
$verify = 'Scripts/Verification'
$specs = "$verify/IsolatedInteractions"
foreach ($case in 'font-metrics','font-wrapping','font-boundaries','unit-name-ellipsis','pet-name-scales') {
    & "$verify/Invoke-OfflineHudCapture.ps1" -Name "check-$case" -Spec "IsolatedInteractions/$case-offline.json" -ResX 1024 -ResY 768
}
& "$specs/Compare-FontMetrics.ps1" -UnrealRun '../../logs/wowunreal-hud/check-font-metrics'
& "$specs/Compare-FontMetrics.ps1" -Wrapping -UnrealRun '../../logs/wowunreal-hud/check-font-wrapping'
```

The two numeric references are independent 12340 measurements. At each scale create the same fields as in the Lua steps and record GetWidth, GetHeight, GetStringWidth and GetStringHeight in that order. The wrapping reference includes six widths from 42 to 72, both settings of SetNonSpaceWrap, six strings, bounded fields, explicit line breaks and font sizes 32 to 64. Use both GetStringWidth and GetText on constrained labels. The former can describe a shortened prefix ending in dots while the latter still returns the complete string.

On the previous release none of the first 60 rows agreed on all four dimensions. The installed build matched all 60, all 264 additional rows and the 12 reuse checks for fields with no inherited shadow. The capture also checks that GameFontNormal retains its own shadow. Inspect the four Goldshire labels in the wrapping capture. At scale 1 they share the same 32-pixel cell even when the requested size exceeds 32. The two W strings compare a single shortened line and a four-line box.

FreeType supplies advances and glyph bounds. Slate still draws the text, so smoothing and individual pixels can differ. Fallback glyphs, inline textures, hyperlinks, hanging indents and wrapped multi-style runs retain the Slate path. The Latin reference suite does not establish localized font coverage. Bare labels still have a fallback face if an addon calls SetText before setting a font.

## Active pet power

On the isolated Northshire fixture use the disposable level 40 warlock Banktester with Summon Imp and Fire Shield rank 3, no active Fire Shield, autocast off, full pet mana and an empty target. The `imp-power-live.json` route uses the pet action button and waits for the owner's aura, spell 8317. Use a disposable character and append the native runner's two logout checks. Compare only packets and UNIT_MANA events for that same pet GUID.

Before this change the server sent the mana debit and regeneration, but the client failed to deliver the pet event. In the installed run one cast spent 115 of 1156 mana. The visible bar matched 1041 and returned to 1156. Each power update agreed with the corresponding Lua event, including intermediate ticks. The live route passed 17 steps including logout. The 38-step `pet-power-offline.json` capture also covers object field updates, duplicate values, maximum changes, focus, energy, control handoff and removal. Run the offline case at 1280×900 with the same HUD runner.
