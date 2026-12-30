# Stock loot, rolls and master distribution

The original 3.3.5a LootFrame.xml/LootFrame.lua drive the interface. No extracted
Blizzard scripts, textures or icons are stored in the repository.

Loot responses are validated atomically, including exact payload size, unique
server slots and supported permissions. The Lua display list retains its money
row and original item positions until a new response opens the window. Removing
one item never renumbers another button. A separate open serial handles a fresh
response for the same corpse even when the UI has not ticked between requests.
Item names, quality and icons come from real item queries and MPQ display data.

Coin/item clicks send the original server slot. Locked rolls cannot be picked
up; the master slot opens the stock candidate menu. Bind-on-pickup confirmation
is tied to the active corpse/slot. Auto-loot uses the saved setting and Shift
toggle, waits for metadata, sends each available row once and waits for removal
or release acknowledgements. Closing a corpse leaves its group rolls active.

World corpse cursors use that same effective auto-loot policy: the original
Pickup texture for manual loot and LootAll for automatic loot. The saved
autoLootDefault value is inverted by the currently bound AUTOLOOTTOGGLE
modifier, including changes while the pointer stays still. Exhausted corpses
use Point. `WowUnreal.Hud.LootCursor` covers both defaults, Shift, a rebound
Ctrl modifier, and agreement with the collector's LOOT_OPENED behavior.

Right-clicking a dead NPC sends CMSG_LOOT only while its current server
dynamic flags contain LOOTABLE. The local death-animation cache is not proof
of remaining loot. Exhausted corpses remain selectable without another loot
request or a spurious permission error; genuine server loot denials remain
visible. The world interaction regression inspects the outgoing packet queue
for empty, lootable, removed, and resurrected units.

Rolls use small public Lua IDs while retaining full 64-bit protocol GUIDs.
Eligibility masks control Need/Greed/Disenchant, timers use server countdowns in
milliseconds, and typed start/cancel events control the four stock frames.
Votes, winners and all-passed results validate their complete item identity.
AzerothCore's empty-GUID votes are matched only to an unambiguous active drop;
its special zero/zero Need selection and reversed all-passed property/suffix
order are handled explicitly. Roll IDs and event sequences survive session
resets monotonically so old UI bookkeeping cannot suppress a later roll.

The master list is associated with the pending loot request because the server
sends it before the loot response. Candidate names use real group/name state.
Distribution requires the acknowledged master role, current corpse, master
slot and server-provided recipient, and sends the fixed-width original packet.

Actual item and currency notifications produce localized, linked messages with
the complete twelve-argument chat signature. Stack awards use the received
count, rather than total inventory count; money uses the confirmed personal
share. The General window enables Loot/Money by default. Empty GM history uses
an empty string, preventing a spurious previous-conversation window for [0].

Corpses stop at their current authoritative position, accept a final server
position correction and remain until server removal. The former local minute
timer could hide valid loot or remove a resurrected model; retaining models
after server removal could leave unlootable ghosts. Both paths are removed.
Target frames clear when a removed unit has no remaining remote group state.

## Selection on death and loot release

Build 12340 checks the dynamic dead flag together with party or raid membership
in `CGUnit_C::DropTargetOnDeath`. The client stops an active ranged repeat
even when it keeps the target. A normal kill on AzerothCore can have zero
health without flag 0x20. A unit with Feign Death can have the flag and
positive health. A flagged player or pet in the group stays selected. The
local player's own pet qualifies. The current charm takes priority over a
summoned pet, and a remote pet needs an online roster entry.

The controller handles one transition per unit. It checks the connection's
latest selection again after cancelling auto-repeat in case a Lua callback
selected someone else. The player can deliberately reselect a corpse. The
stock `LootFrame` can call `CloseLoot()` from its own hide handler.

As in `CGGameUI::CloseLoot`, releasing a selected dead unit clears selection
even with items or money left. The client sends 015F before 013D. A late
0161 for that close cannot clear the next target or a reopened window on
the same corpse. A matching server-initiated release can close active loot.
A living pickpocket victim, a container or a chest does not trigger corpse
deselection.

### Verification

- [412](../Scripts/Verification/412-manual-loot-release.json) uses the real
  close button, compares the contents before and after reopening, then
  checks the award. [45](../Scripts/Verification/45-target-death-loot.json)
  also covers a normal kill, reselection and completion.
- [413](../Scripts/Verification/413-party-death.json) and
  [414](../Scripts/Verification/414-other-player-death.json) compare ordinary
  player death in and out of a party. [415](../Scripts/Verification/415-hunter-pet-death.json)
  verifies the hunter's pet GUID and both owner fields before the kill.
- [416](../Scripts/Verification/416-party-feign.json) and
  [417](../Scripts/Verification/417-other-player-feign.json) apply aura 5384
  to a verified disposable peer. These check selection while the aura is
  active. They do not test casting Feign Death from a hunter's action bar.
- `WowUnreal.World.TargetDeathAndLootLifecycle` checks the write queue,
  remote raid pets, charm precedence, repeated and out-of-order state changes,
  Lua closure, malformed replies, reentrant closure and live loot sources.

### Feign Death animation

The living hunter and remote players can enter the death pose without entering
the corpse or spirit-release state. The animation uses the dynamic dead flag
and the Feign Death bit of UNIT_FIELD_FLAGS_2. It returns to the living pose
once both flags clear. The editor test `WowUnreal.Animation.FeignDeathPose`
checks the last frame of the fall, split field updates and a real death later.

[418](../Scripts/Verification/418-hunter-feign-death.json) casts learned spell
5384 on the hunter and checks health, cancellation and cooldown.
[419](../Scripts/Verification/419-party-feign-recovery.json) observes the pose
from another character with the same party target before, during and after
the aura. These checks cover standing characters on land.

Verification covers truncated/trailing payloads, duplicate slots/candidates,
signed random-property links, money rows, confirmed awards, roll eligibility,
monotonic IDs, typed stock events, repeated opens and corpse model lifetime.
Native scenarios use disposable owned accounts and compare all pre-existing
character/inventory records after cleanup. They exercise real server rewards,
stock roll buttons, the recipient menu, visible chat, coins and auto-loot;
captures use Unreal's screenshot API and are checked for content and inspected.

Windows UE 5.7.4 verification: 129 regression checks pass (125 clean and four
pre-existing warning cases, including the additionally selected ADT test).
Five final focused map/corpse/loot checks pass without warnings. The group
scenario completes 126 steps and eight captures, including Need versus Greed,
all-passed pickup and clicking the actual master-recipient entry. The separate
coin/auto-loot scenario completes 39 steps and three captures. All eleven PNGs
contain rendered content and are inspected. QA accounts/characters are deleted;
all pre-existing character and inventory rows remain unchanged. The group
route's final UI profile has a 0.83 ms median and 2.84 ms p95.
