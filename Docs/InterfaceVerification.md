# Isolated native UI scenarios

Scenarios that award items, spend currency, create guilds or update achievement
progress must use a disposable primary character, rather than restoring a
user's real progress after the fact. The project coordinator provisions a fresh
local QA account, records its salt/verifier registration hash, and checks that
it owns the exact character before changing or removing anything.

The Windows auction and Dwarf Hunter routes use the external workspace
coordinator `scripts/test-wowunreal-ui-primary.py`. The [coordinator
patch](../Scripts/Verification/Windows/fixture-driver.patch) applies from
the workspace root to the Windows file with SHA-256
`50661f011a5a114989373ad1b8709d25e36a123fdfc3aa9a9dea862be83cc434`.
With CRLF line endings the patched driver has SHA-256
`819ea3cd2ed747d313e9477c7bcacd01569a07ce3e355b1ad61f18404ec0c47f`.
Keep the existing peer helper and the single isolated local realm.
Use `git apply --check` on a matching checkout before applying the patch.

Route 196 checks the buyer, seller, balances, two matching auction letters
and the server's one-hour delay. It advances delivery only for the exact
offline fixture's payout letter. The second session collects the payment
through the mailbox. Route 197 uses 51 listings and checks both result
pages. The `cancel_auctions` commandlet verifies the expected owner,
auction IDs and absence of bidders before requesting cancellations via
the server. Investigate any held settlement before retrying cleanup.

`WowQaCharacter` is a headless commandlet for this lifecycle:

```
UnrealEditor-Cmd WowUnreal.uproject -run=WowQaCharacter -fixture=<private-path>/wowunreal-ui-primary-fixture.json -mode=prepare -nullrhi -unattended
```

`prepare` creates a Human Mage (or an explicitly selected Human Warrior QA peer) through the 12340 character-create protocol and
disconnects at the character list, before world entry. `delete` requires the
recorded nonzero GUID and removes that character through the ordinary protocol.
`disband` enters a recorded QA leader only after matching its guild ID/name and
verifying every roster GUID belongs to that fixture. It sends the ordinary guild
disband request, waits for the membership acknowledgement and disconnects.
`disband_arena` applies the same ID/name/complete-membership ownership checks to
the fixture's recorded QA arena team, then waits for its actual player-field
membership removal. It cannot delete or disband a user's arena team.
All modes require an isolated `QA_UI_` account, a matching `Uiq` character, a
hex ownership token, at most one character on the account, and the project's
single loopback realm at 127.0.0.1:8085. Unexpected identities fail closed.

Credentials are read from a private fixture and never passed on the command
line. The native scenario uses its own UserDir and credential store. The outer
coordinator waits for logout, validates registration ownership again, deletes
the temporary account, removes its credential file, and compares hashes of all
pre-existing characters and their inventory records. Failure leaves a recovery
fixture instead of deleting unrelated data or concealing a state difference.

Multiplayer probes accept indexed coordinator-owned peers. Every additional
connection has an independent class selection from warrior/priest/mage, so a
five-account dungeon route can supply actual tank/healer/damage roles. The
primary plus four peers retain separate ownership and cleanup checks.
Every additional peer has a fresh private fixture below the primary UserDir, its own registration
proof and an explicit cleanup guard. Every connection is stopped and deleted
before success; the outer coordinator closes all account guards. Arena damage
and completion require exactly four distinct owned players, active two-player
arena queues, the same map and two opposing team members. They cannot target
an existing character. Pointer movement uses the game's UI callbacks, and
captures continue to use Unreal's screenshot API.

The first lifecycle check successfully creates and prepares the character,
autologs into the rendered world, captures its original HUD with Unreal's
screenshot API, and deletes the character/account. All pre-existing character
and inventory records remain unchanged. The Windows Editor and packaged game
build successfully; the native image is nonempty and visually inspected.

Server credentials, fixture JSON and extracted MPQ data are private project
inputs and are not stored in this repository.

Native profiling skips the first observation because Unreal's frame and thread
counters describe the preceding frame, outside the requested interval. Profile
intervals run for their requested duration, up to 60 seconds. Initial FrameXML
bootstrap remains visible in the startup log and is separate from world-streaming
and steady gameplay measurements.

## Packet verification (Wrath 12340)

Run `Scripts/Verification/Inventory-WorldOpcodes.py --output world.json` against the local client
and matching AzerothCore checkout. The inventory scans the world opcode enum, server registrations
and packet producers, client socket dispatch, gameplay readers, numeric sends, movement tables
and the separate QA entry points. Each direction has its own state and source locations.
`Inventory-ProtocolChecks.py --output checks.json` inventories the independent auth command
namespace and literal opcode exercises in registered C++ tests. Run the named Editor tests
and keep the resulting automation index to identify which exercises actually ran.

Launch a normal owned client session with `-WowPacketAudit`. The `LogWowPacketAudit` category
records channel, direction and numeric ID. World rows also include the body size in bytes.
An outbound world row is emitted after its complete socket write. Incoming world rows include
socket-handled and unhandled messages. The auth trace covers the supported logon and realm-list exchange.
The flag defaults to off. Keep per-run executable hashes with the traces.

Run `Collect-PacketObservations.py --run <native-run-dir> --output current.json`, repeating
`--run` for each successful session. A directory may contain the native probe and log, or a
sanitized `packets.tsv` with its verified `result.json` receipt. The latter also checks frame
counts, cleanup and build identity. For earlier logs, the independent
`--history-through run-YYYYMMDD-HHMMSS-mmm` option collects labeled incoming world frames
up to the chosen cutoff. This historical mode has incomplete socket coverage.

In PowerShell, from the project's `Scripts/Verification` directory:

```powershell
python Report-ClientPackets.py --world world.json --checks checks.json --current current.json `
  --historical historical.json --shapes PacketShapeContracts.json --editor <automation-index.json> `
  --field-review <review.json> --install <installation.json> --out <report-directory>
```

The report includes a searchable HTML table, a JSON matrix, and totals. Field reviews name both
ends of the specific layout reviewed. Size checks enforce only the documented length or stride.
A registered handler, a frame seen on the socket and an in-game result are independent pieces
of evidence. Preserve rare, ungenerated and directionally inapplicable opcodes in the source inventory.

### Movement orders and contact lists

Run these checks from `Scripts/Verification` against the local AzerothCore realm. Use a fresh
run name and the installation receipt for the executable being tested. Each invocation creates
its own QA characters and keeps its captures and packet receipts under the output directory.

```powershell
python Run-NativePacketChecks.py ground ground-check --receipt $receipt --output $output
python Run-NativePacketChecks.py flight flight-check --receipt $receipt --output $output
python Run-NativePacketChecks.py social contacts-check --spec 84-contact-list-roundtrip.json --receipt $receipt --output $output
```

The ground route uses the normal bound keys and a second player to check the movement packets
forwarded by the server. The flight route pairs each order with its acknowledgement by mover
and counter, then checks the movement flags and height. The social route checks a populated
stock friends window, the change to offline status and the retained note after a fresh client
login. It finishes by removing the friend and exercising the ignore list.

### Auditing client packets by executable

The 3.3.5a inventory uses one row per opcode and direction. The stock client and the paired
AzerothCore sources establish the layout and the endpoints. Each release has a separate
matrix with its own executable hash, source snapshot, Editor results and native session
receipts. Open the reconciliation table to see which ordinary client paths still lack field
or gameplay coverage. A successful login exercises only a subset of the inventory.

Use `Run-NativePacketChecks.py protocol` with the selected numbered JSON scenario. Pass the
installation receipt for the running executable and use a fresh run name. The disposable
fixture verifies its pre-existing state after cleanup. The run records the exact scenario hash.
For example, scenario 85 saves, equips, overwrites and deletes sets through the character
window across two launches. Scenarios 89 and 90 compare actual quest money and attachment
enchantments with text shown in the stock UI.

On the Windows build `23894F302EE4`, eight complete scenarios produced 6,976 observed
frames in eleven client launches. The cast, mail, quest, equipment and movement receipts
are available alongside the individual results. The full original namespace and remaining
coverage are searchable in the same directory. [Native results](../../../logs/wowunreal-packet-audit/phase4/native-verification-phase4final.json) · [Build matrix](../../../logs/wowunreal-packet-audit/phase4/matrix/packets.html)

The cross-build [observed packet table](../../../logs/wowunreal-packet-audit/phase4/observed-union.html)
links each observed direction to its build and evidence. Filter by direction and origin to
distinguish ordinary rendered sessions, the observer used in two-player routes and older
name-only captures. The per-build tables separately record source-level field checks,
decoded values in a running client, and demonstrated gameplay.

On `8701E748C210`, two-player tests cover backward movement, revocation of flight, water
walking and the observer's movement speed during Sprint. On `2ECC38482DD0`, the same
resurrection target declines, accepts a second request and returns alive. Trainer purchases,
threat, inventory failures and social state have independent routes.
[Movement receipts](../../../logs/wowunreal-packet-audit/phase4/native-verification-phase4supplement.json) ·
[World and interface receipts](../../../logs/wowunreal-packet-audit/phase4/native-verification-phase4release.json)

On `12EBB899C38E`, a hearthstone cast returned the character to the Goldshire inn
and a cold login preserved the new bind. Other routes cover two-piece set bonus
text on actual equipped items, a creature created mid-route, runes, spell visuals
and corpse ownership. [Native receipts](../../../logs/wowunreal-packet-audit/phase4/native-verification-phase4release4.json)

On `DA7939D3881E`, eleven routes passed across twelve client sessions. They cover
the two-player knockback and fear paths, XP in stock combat chat, a real death,
durability loss and corpse recovery, a spell reward and a quest opened from a
carried item. The potion route checks the original cooldown both during combat
and after the enemy dies. The executable-specific report also lists attempts
with failed assertions or cleanup. [Native receipts](../../../logs/wowunreal-packet-audit/phase4/native-verification-phase4release5.json) ·
[Packet evidence](../../../logs/wowunreal-packet-audit/phase4/release5-matrix/packets.html)

The next Windows executable, `64E2E1EA7F4C`, received three four-byte spell
notices while an actual Warlock summoned an imp. The stock chat showed Phase
Shift, Firebolt (Rank 2) and Blood Pact (Rank 1), and the imp appeared on the
character screen after a restart. With two mage talents, the ordinary spell API
reported Fireball changing from 1500 to 1400 ms and Frostbolt from 30 to 33 yd.
Removing the talents restored the original values. In a four-character arena,
the original interface announced an ally joining and leaving. The primary
client subsequently loaded its outdoor map again.
[Imp notices](../../../logs/wowunreal-packet-audit/phase4/p4-petpreview-release6/initial/01-imp-summoned-in-world.png) ·
[Talent results](../../../logs/wowunreal-packet-audit/phase4/p4-spellmodifiers-release6/result.json) ·
[Arena](../../../logs/wowunreal-packet-audit/phase4/p4-arena-settle6/result.json)

The original Editor report contains 155 results. One test used Lua boolean
negation for a disabled button that returns the number zero. With that single
assertion corrected, the same test passed against the installed Game and
network-module hashes. The initial report and the targeted rerun each keep their
own record. [Full Editor results](../../../logs/wowunreal-packet-audit/phase4/editor-phase4release6-result.json) ·
[Corrected assertion](../../../logs/wowunreal-packet-audit/phase4/editor-phase4release6-pet-oracle-provenance.json)

On `A15EA84457AF`, two participants on each arena team were present when the
primary client requested the score. During the active match it sent one empty
`MSG_PVP_LOG_DATA`. The realm sent the 58-byte score after the match ended.
The route then returned the primary character to its outdoor map.
[Score request and reply](../../../logs/wowunreal-packet-audit/phase4/p4-arena-score7/initial/timeline.tsv)
· [Native checks](../../../logs/wowunreal-packet-audit/phase4/p4-arena-score7/initial/result.json)

## Final movement packet checks

Windows build `9B16C8039E87` reproduces the two-client S key, walk/run,
heading and flight mouse-look tests. Each pitch change on a stationary flying
character reached the observer. The subsequent forward and stop packets
retained the same signed value. The native swim route measured −3.01 yd/s
with X and +2.87 yd/s with Space, observed the shared stop for both keys
and returned to shore. The full Editor selection passed all 157 tests,
including seven with warnings. [Ground](../../../logs/wowunreal-packet-audit/phase4/p4-ground-release9/initial/result.json) ·
[Flight](../../../logs/wowunreal-packet-audit/phase4/p4-flightlook-release9/initial/result.json) ·
[Swimming](../../../logs/wowunreal-packet-audit/phase4/p4-swimkeys-release9/initial/result.json) ·
[Editor](../../../logs/wowunreal-packet-audit/phase4/editor-phase4release9-result.json)

On the installed Windows build `D13299A02237`, the observing client
applied permission, takeoff and airborne revocation in order. The S-key,
walk/run, directional mouse flight, landing and mounted orientation routes
also passed. The three native runs completed 179 steps and recorded 3,165
packets. All 158 selected Editor tests passed, seven with warnings.
[Verification report](../../../logs/wowunreal-packet-audit/phase4/native-verification-phase4release10.json) ·
[Observer state](../../../logs/wowunreal-packet-audit/phase4/p4-flightlook-release10/initial/observer-flight-state.json) ·
[Mounted ascent](../../../logs/wowunreal-packet-audit/phase4/p4-collision-release10/initial/01a-upright-during-ascent.png)
