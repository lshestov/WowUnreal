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
