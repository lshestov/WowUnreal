# Packet routing and client behavior

## Windows verification

The selected checks for auction and stable serialization passed on the December 13 candidate `538EF1A1F867` in `recovery-d2`. The selection had a separate failure on the closed pose of model 142214.

## C3 · Indirect requests

In the fixed set of 893 directions, the old scanner missed three auction lists selected by ListOpcode and four stable actions forwarded by Lua. Two failing fixtures reproduced the gap. After `1cccb5b`, the inventory finds all seven while unknown or disconnected selectors stay unresolved. The seven were already used by the game. Compare client serialization with AzerothCore at `4c60fb82dcf3` in AuctionHouseHandler.cpp and NPCHandler.cpp. The matrix below separates byte checks from older realm observations.

| Request | Static route | Body checked by editor | Realm observation | Player-facing result |
| --- | --- | --- | --- | --- |
| 0258 browse | QueryAuctions | NPC, filters, sorting, page | 194-q8, zero matches with trailer | Empty browse list |
| 0259 owner | QueryAuctions | NPC and offset, separate pending sales request | 196-q8, sale listed, indirect evidence for this request | One owned auction |
| 0264 bidder | QueryAuctions | NPC, offset, count and outbid auction IDs | No separate receipt | Unverified |
| 0270 stable | RequestStableAction | NPC only | 200-published, deposit | Current pet added to the stable list |
| 0271 retrieve | RequestStableAction | NPC and pet number | 200-published, retrieval | Named pet returned |
| 0272 buy | RequestStableAction | NPC only | 199-q9, stable result | One slot after confirmation |
| 0275 swap | RequestStableAction | NPC and pet number | No separate receipt | Unverified |

The server references for 194/196, 199 and 200 used executables `B0D7AB69F22A`, `E6391829754D` and `C0C1F8383F60`, respectively. The editor tests are `WowUnreal.Network.AuctionPackets` and `WowUnreal.Network.HunterServices`. The bidder test first completes the automatic refresh after a buyout. Until that response the next request must be suppressed.

## C1 · Remote control

With a hunter in [225](../Scripts/Verification/225-eyes-of-the-beast.json), the first client sent the right GUID for the boar but never started movement. Giving a proxy pawn physics after spawn still required initializing its movement mode at the server position. `40a18cb` also keeps input unavailable while control, creation and farsight disagree. The server handles CANCEL_CHANNELLING on the active mover. Cancelling the owner's channel through CANCEL_AURA during remote control lets the server revoke the other mover. Ordinary casts retain their counter and normal channels keep their original four-byte request.

In `225-recd2`, the realm reported 7.00 yd traveled by the pet and 0.00 yd by the hunter. Camera pivot error was zero before and after the UI reload. The screenshots center on the boar, then the hunter. In `225-recd4` (`617191E37E29`), all 15 assertions passed again. Network.PetControlTransfer separately exercises replacement and late orders. In [233](../Scripts/Verification/233-eye-of-kilrogg.json) the summoned Eye of Kilrogg is a puppet rather than the pet in the hunter's summon field. The eye moved 9.98 yd, the warlock's coordinates did not change, cancellation removed the eye, and the player could walk. 37 steps and 11 assertions passed. Simultaneous replacement of one live puppet with another has only packet-level coverage.

The first vehicle repetitions could target a previous temporary machine. On a fresh local realm, 139 and 140 recorded the baseline before summoning and observed different new GUIDs. Both required removal of that specific object. Results on `617191E37E29` were 94 steps / 32 assertions and 100 steps / 15 assertions. No matching unit existed at the start of either test.

## C2 · Objects without page text

`01cab39` covers the quest-dependent selection path. The local world data contains 1,065 modeled type-10 templates without a page. Of those, 229 have a positive quest ID, 73 match an objective of that quest, and 32 fall within the first audited group with no event, direct spell, linked trap, gossip or static script assignment. Script assignment is server-side. The client tests the replicated activation, local quest and exact outstanding objective, then uses the existing lock and key path. Meeting stones, scripted cases and the rod's explicit spell targeting remain separate.

In [227](../Scripts/Verification/227-red-raptor-nest.json), initially the nest could stay unselectable when activation arrived before the quest. After selection was repaired the red row still showed 0/1 on screen even after credit. The early 0199 credit and later replicated counters were separate updates. `01076fd` compares both counter words, even with no change to the quest ID or state. The earlier credit also prevents reuse before the field update. A new copy of the quest does not inherit that credit.

On `617191E37E29`, the inactive nest remained visible, clicking without a feather sent no use, and one click with the key sent item 5165, spell 5316, mask 0x0800 and the live GUID of 6906. The same GUID was credited. The server stored quest 905 at 0/0/0/1, the stack fell from three to two and stayed at two after another click. Captures 02 and 03 show the red row disappearing while blue and yellow stay at 0/1. This covers the red nest with seeded quest and items, excluding their acquisition and other nests.

## C4 · Calendar before the December 13 write checks

This section records the earlier read-only implementation. See [the Windows follow-up](FollowupChecks.md) for personal event creation, invitations, responses and deletion.

`d51e08c` handles pending counts (0447/0448), the calendar (0429/0436), a single event (042A/0437) and a changed event (0444). Seven of 34 directions in this calendar review have routes. The other 27 remain ungraded. The previous count was a constant. Check CalendarHandler.cpp alongside the stock Blizzard_Calendar UI.

- [224](../Scripts/Verification/224-calendar-read.json) on `617191E37E29` used an empty temporary character. The two empty requests, the four-byte zero and the 3,921-byte calendar response were captured. December and next January both opened in the stock window. The extended `224-red7` (`C2A49BF34CA6`) read the pending count after both replies and used the stock arrow. It matched every day of December 2026 and January 2027 against the empty realm. Counts of events and invitations were 0/0 both before and after the session. All 13 steps and four checks passed.
- [228](../Scripts/Verification/228-calendar-events-offline.json) injects server-shaped replies on the disconnected HUD. It covers the New Year boundary, one pending invitation, changed count, edited details, sorting and a delayed name response. The invitation changed from Unknown to Mira, Mage, and the tooltip showed the December 31 response time. The first run exposed errors in the calendar's smoothing animation. Both raw and smoothed progress are available to the stock scripts.
- When viewing an event, unsupported responses keep the invitation open and unchanged. In the first revision the client fired UI_ERROR_MESSAGE and no write request. On the screenshot the calendar covered that message. In `44aa752` the stock error dialog stays above the calendar. The 100 steps of `recovery-calendar-d7` show the message and close it with Okay. The four response buttons and signup leave the same status, and the closed calendar retains UI_ERROR_MESSAGE.

The populated event and its change are offline cases. No event, invitation or RSVP was created on the realm. Editing events and right-click actions are separate work. Verify invitation cleanup before enabling any calendar mutation.

## Packet review before the December 13 follow-up

For the December 12 sample of 893 directions, the first scanner counted 678 direct and 20 range paths. The December 12 comparison had 312 sends, 384 receive paths and 20 ranges. Seven of the direct paths were already present behind selectors. The other eleven changes cover fishing, remote sight and calendar reads. The scanner resolves all expressions. The remaining 177 directions (101 outgoing, 76 incoming) include 174 without a static path, one QA-only and two event-only cases. Check server registration and expected player effects before assigning implementation work. The separate inventory of 1,312 reference opcodes plus the reserved entry is a different population.

[Classification of these 177 directions](ServerDirections.md) and [the new counts after calendar changes](FollowupChecks.md) are available separately.
