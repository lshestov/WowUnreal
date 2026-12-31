# Interface status

The client uses the original 3.3.5a FrameXML read from the user's MPQ files.
Opening a Blizzard panel does not by itself establish that its underlying APIs
are implemented. This document distinguishes the verified core from remaining
compatibility work.

## Implemented core

- Player and target health, resource, auras and live model portraits with
  authored M2 cameras and runtime head sockets; see [portraits](Portraits.md). Action
  textures, item counts, cooldown swipes and spell/item tooltips.
- Known spellbook tabs and ranks, character attributes and combat statistics,
  skills, reputations, watched faction and character equipment preview.
- Inventory item metadata, stack counts and durability; exact bag-slot moves,
  equip/unequip and spell/item/action drag and drop. Action placement preserves
  a displaced action on the cursor and never deletes a physical item.
- Quest journal selection, objectives, formatted paragraphs, rewards and watch
  state. Reparented text measures and scrolls with the journal; the scrollbar
  uses the same units in Lua and native widgets.
- Original merchant, bank, mailbox and player-trade windows, including real
  inventory moves and stack splitting. Purchases, sales, repair, bank storage,
  mail operations and completed trades use the server protocol. Local trade
  offers follow the original client's rules; inventory and balances remain
  server-owned. See [mail](Mail.md) and [trade](Trade.md) for verification scope.
- Talent previews/learning, two specializations and six glyph sockets per spec,
  with original panels and separate player/pet wire state.
- UTF-8 chat, channel and recipient fields, bounded message history and input
  focus. A native round-trip test uses an otherwise empty local realm.
  Native hyperlink areas open original item/spell references and player whisper
  editors, including wrapped links and background mouse passthrough. See
  [chat hyperlinks](ChatLinks.md). The single-line input displays hyperlink labels
  and quality colours while preserving wire identity and UTF-8 cursor positions;
  see [rich chat editing](ChatEditor.md).
- Outdoor minimap and zone/continent map textures, player position and zoom.
  Original POIs, tracking and WMO room/floor handling are described in
  [maps](Maps.md), [minimap tracking](Minimap.md) and [indoor maps](IndoorMinimap.md).
- Original party frames, raid roster, remote members/pets, focus, subgroup and
  leadership controls, server-confirmed loot settings and ready checks. Remote
  group positions also appear on the map/minimap; see [groups](Groups.md).
- Original dungeon and raid browsers, roles, server locks/rewards, separate
  queues and premade role checks, five-player proposals, dungeon transfers,
  both vote-kick outcomes, replacement matchmaking and random completion
  rewards. Raid search includes actual player/group listings, comments, roles,
  invitation and unlisting. See [dungeon finder](DungeonFinder.md).
- Achievement categories, ranks, criteria, dates, points, statistics, links,
  earned notifications, per-character tracking and separate inspected-player
  comparison state. See [achievements](Achievements.md).
- Original loot window, money/item rows, bind prompts, Need/Greed/Disenchant
  eligibility and countdowns, confirmed results and master-recipient selection.
  Saved auto-loot/Shift behaviour and actual item/money chat notifications;
  see [loot](Loot.md). Corpse models follow server positions and lifetime.
- Original guild roster, notes, ranks/permissions, information and event log;
  read-only equipment/talent/honor inspection; and the tabard vendor's editor,
  acknowledged emblem purchase and equipped appearance. All use real server
  state; see [guild, inspection and tabards](GuildInspectTabard.md).
- Original PvP/honor tabs, battleground descriptions and rewards, real queue
  state and minimap cancellation, arena team roster controls and NPC skirmish
  queue. Packet/UI support and native verification limits are recorded in
  [PvP](Pvp.md).
- Game menu, window close order, logout and character re-entry, ReloadUI and
  saved per-character UI preferences. Windowed mode remains the initial mode.
- Audio volume/toggles, window mode and resolution, gamma, texture quality,
  VSync and frame limit. Cancel restores the tested audio settings.
- Keyboard binding editor, save/cancel/reset and native routing, including
  releasing a remapped key after an edit box takes focus.
- Account and character macro creation, editing, icon selection, deletion,
  action-bar placement and execution through the original chat command path.
  Stable identities preserve action assignments when another macro is deleted.
  Macro changes save immediately and survive ReloadUI, including UTF-8 text.
  The multiline editor supports caret placement, insertion, wrapping and scroll
  notifications. Engine font fallback renders Cyrillic absent from enUS fonts.
- Action-bar macro presentation follows the selected spell or carried item.
  The original button receives slot updates when Shift, Ctrl, Alt or the
  selected target changes the result. See [macro support](Macros.md).
- Pet actions provide the original command and stance tokens, spell rank,
  optional detailed descriptions and remaining cooldown. Possession uses
  control auras and puppet summons from SummonProperties.dbc. The ten
  Ctrl+number keys follow DefaultBindings.wtf. Each press highlights the
  button and release runs the action, even when Ctrl is released first.
  The visible tooltip follows the current action under a stationary cursor.
  See [world entry and UI callbacks](WorldEntry.md) for the minimap,
  pet lifetime, script hooks and macro replays.
- Quest tracker item links, tooltips, range, cooldown and use resolve one
  carried instance by quest log row. The verification checks a missing bag
  entry even when its entity is cached. Recall descriptions use the current
  server bind area or the localized inn label until that area is known.
- Title-screen MP3 playback is verified via the Windows master submix.
  See [login scenes](LoginScreen.md) for tab changes and audio lifetime.
- Live combat-log entries for melee damage/misses, direct spell damage and
  healing, environmental damage and observed unit deaths. Bounded history,
  event/GUID/object-mask filters and cursor traversal survive ReloadUI.
  Native self-healing verifies the original combat-log formatter and tab.

The UI bridge also supports anonymous frame identity, frame and region
reparenting, font objects, positional formatting, typed wheel/scroll callbacks,
numeric slider values, clipping, additive highlights and wrapped text geometry.
Button normal, pushed, disabled and highlight textures are real editable
regions. XML dimensions, anchors and UVs are retained, and custom mouse routing
updates their state. Micro-menu icons and panel clicks are verified natively.
CreateFrame recognizes Blizzard's uppercase type names. The uiScale CVar
reports the actual positive viewport scale, preventing invalid chat anchors.
Frame visibility follows the original FrameXML, including hidden intermediate
ancestors, explicit XML visibility overrides and action-bar grid options.
Bootstrap and layout refresh no longer force named buttons or flash textures
into a different state. See [stock interface references](StockInterfaceReference.md).
Runtime anchors accept an omitted relative point with frame/name arguments,
and resolve `$parent` references for frames and regions. Options category labels
stay inside their rows, and descriptions wrap inside explicit text widths even
when the original XML also supplies a height.
XML and runtime labels render inline texture icons, cropped/offset image runs,
color escapes and literal text safely. Their measured width includes the icons,
and wrapped/scaled labels retain their formatting. Lua FontString `GetText`
retains the original markup for category identity and script comparisons.
Native backdrops render tiled backgrounds, all eight border pieces, XML
insets/dimensions/colors and runtime SetBackdrop/clear/color changes. Geometry
is batched by texture and bounded for addon-supplied tiny tile sizes.
Virtual texture definitions and their inheritance supply the original panel
button skins and atlas crops. XML and Lua button font objects control normal,
highlighted and disabled captions.
Frames move and resize through native drag events, honor resize limits, local
scale and screen clamp insets. Hit-test insets affect actual picking. Buttons
release their pressed state when disabled, and disabled hover scripts follow
the requested motion-script flag. Dragging state is available to child regions.
Dynamic and XML regions share anchors, all-points sizing, visibility and layout
refresh. Region anchor queries, draw layers/sublevels and texture UV queries
retain their values. Labels support horizontal/vertical alignment, shadows,
spacing, wrap controls, text height and inherited runtime font properties.
Spellbook entries filter hidden/internal spells, crafting recipes and companion
summons. SkillRaceClassInfo flags place general/profession actions correctly;
skill tabs sort by their display names. Known-rank and highest-rank offsets use
separate views, with an explicit mapping back to the real spellbook slots.
The network cache decodes player and pet talent packets separately, retains both
specializations and six glyph IDs per group, and rejects incomplete updates
transactionally. Active-spec and glyph notifications preserve numeric arguments.

## Verification

The Windows Editor and packaged Development client are built from the same
source tree. `WowUnreal.Hud`, `WowUnreal.UI`, `WowUnreal.Gameplay` and the related
player, collision, equipment, lighting, rendering, traversal and performance
suites cover both isolated controls and live protocol state. See the
[December follow-up](DecemberFollowup.md) for the editor test inventory,
earlier warnings and installed-client scenarios.

Native gameplay probes exercise live server state and rendered UI at 1280x720
and 1920x1080. Tests restore moved inventory items, temporary action slots and
key assignments. Screenshots use `FScreenshotRequest`, with file-content and
visual checks. Probe operations include frame click, drag, hover, wheel, Lua
assertions, native key down/up and key-state assertions. Logic-only Editor tests
may use NullRHI; visual checks require a rendered client.

### FrameXML call sites and live subscriptions

The December 27 sample follows the local 12340 FrameXML table of contents and the 23 bundled Blizzard addons registered by the loader. It covered 181 Lua files and 162 XML files with no missing includes. [Audit-FrameXmlCalls.py](../Scripts/Verification/Audit-FrameXmlCalls.py) compiles source strings with the project's Lua 5.1 interpreter and inspects the resulting bytecode. It does not execute the stock files.

```powershell
python Scripts/Verification/Audit-FrameXmlCalls.py $ExtractedInterface $Lua51 audit.json --probe audit-hud.json
& Scripts/Verification/Invoke-OfflineHudCapture.ps1 -Name framexml-audit -Spec (Resolve-Path audit-hud.json).Path
python Scripts/Verification/Audit-FrameXmlCalls.py $ExtractedInterface $Lua51 audit.json --log $ClientLog
```

The sample found 18,459 colon-method sites using 323 names, plus 17,019 candidate direct calls. For globals the probe excluded names assigned by the scanned code. In Windows build `0549821DCCB2`, 295 of 1,669 sampled global names and 61 of 323 methods did not resolve to functions at HUD startup. The six widget samples shared the same method table. These numbers include Lua string operations, addon-defined methods, optional features and names bound only on demand. A callable placeholder also passes a type check. Verify the receiver and behavior before treating a name as a gap.

* Blizzard_DebugTools starts capture with `RegisterAllEvents`. BNet.lua queries chat registrations with `IsEventRegistered`. The [subscription probe](../Scripts/Verification/frame-event-subscriptions.json) delivered four CVar notifications to a regular subscriber and two to the frame that opted out and stopped itself. The test restores the original CVar. The editor test also covers typed event payloads, duplicate registration and exclusion reset.
* The original handlers in QuestInfo.xml, QuestFrameTemplates.xml and QuestLogFrame.xml use four item and spell methods. The dialog uses the active server offer or required items. The log reads the selected quest's template. The spell shown to the player can differ from the spell the server casts. Editor tests load all three stock handlers. The [live hover route](../Scripts/Verification/IsolatedInteractions/quest-reward-hovers.json) requires a disposable level-80 GM character and changes its quest log. On an isolated world the original log template showed Wolfskin Bracers, Pikeman Shield and Summon Imp in succession. It rejected choice zero. All 30 steps including logout passed.

### Targeting and pet controls

Windows Development B54C3D17DD77 ran these cases in a separate realm with temporary accounts and `-nosound`. All times are client seconds. Use [the native protocol runner](../Scripts/Verification/Run-NativePacketChecks.py) with the matching build receipt and an isolated character database. The tests that grant spells or issue GM commands require a disposable character.

* [Growl](../Scripts/Verification/239-hunter-growl.json) uses the normal action button with autocast off. The pet was 1.18 yards from its target. The server accepted 14916 once and sent 0x0134. The start remained constant while the five-second sweep advanced and the slot returned to ready. [Out of range](../Scripts/Verification/240-hunter-out-of-range.json) kept the pet still at 38.34 yards. 0x0138 reason 97 and 0x01DE produced one localized error, no launch and no residual timer. Neither case sent a vehicle cast. Scenario 139 still completed 94 steps with a moving vehicle.
* [Renew](../Scripts/Verification/242-renew-target-selection.json) healed nine points without overheal. With `autoSelfCast` on, both an empty selection and a selected boar allowed a self cast. The hostile target stayed selected. With it off the target cursor appeared, no 0x012E left the client until explicit selection, and cancellation sent nothing.
* [Melee](../Scripts/Verification/243-melee-target-change.json) checks both values of `stopAutoAttackOnTargetChange`. Changing from a boar to a spider stops the first attack. The second starts only with the option off. Repeating the same selection sends no further combat requests and selecting the player stops the swing. Restoring GM mode after sampling also ends incoming combat before logout. The editor tests exercise a drag, an empty click and clearing the target.
* [Master sound setting](../Scripts/Verification/244-master-sound-setting.json) verifies that the stock options panel and login mixer read one value across ReloadUI. Toggling it leaves the music preference unchanged. This check covers settings only.
* [Tame Beast](../Scripts/Verification/241-hunter-tame-rejection.json) on a higher-level boar produced one 0x0173 and a single localized reason on screen. The accompanying 0x0130 did not cause a second message. Calling a dead stabled pet still needs separate server coverage.
* [Eye of Kilrogg](../Scripts/Verification/246-pet-possession-expiry.json) starts with Summon Imp. The normal demon was player-controlled without possession. Spell 126 moved control to creature 4277. The pet token reported both charm and possession until the 45-second effect ended. The demon bar and portrait returned.
* In the two-client [leader](../Scripts/Verification/IsolatedInteractions/rank-leader.json) and [assistant](../Scripts/Verification/IsolatedInteractions/rank-assistant.json) routes, use the same unique whisper prefix for both clients and two dedicated QA characters with matching names. Start both at the Northrend gate with whispers enabled and no group. Check party leadership, conversion, two promotions and two demotions. The assistant logs out after the second promotion. The leader still sees the offline rank, removes it and disbands. Both clients closed normally.
* The [offline error dialog](../Scripts/Verification/Fixtures/script-errors-ui.json) uses harmless synthetic text with the original FrameXML handler. With script errors disabled the counter increases silently. With them enabled Blizzard_DebugTools opens. The editor tests separately fail an event, a click, a frame script and an update, then exercise a failing error handler and recovery. The compatibility helpers return no local-variable values. The first live capture showed literal color escapes in the multiline editor.

### Classifying the remaining FrameXML calls

The intermediate snapshot had 289 non-function globals. Review of the callers found 38 names on reachable paths, 58 conditional on the scene or data, 30 requiring feature checks, 50 bypassed by other UI paths, five possible Lua callbacks, 83 requiring a service or other prerequisite and 25 outside this Windows sample. For example, the normal trade request already takes the native path despite the old TRADE popup's missing helpers.

Of the 61 non-function method names, 34 were Lua callbacks or local methods and 11 used strings or animation objects instead of a generic frame. Sixteen lacked a method on the expected receiver. This includes debugging methods. On 18046886CFF7 the same inventory found 286 non-function globals and 59 methods. All three duel globals and the two profession tooltip methods now resolve. The probe checks registration at HUD startup. Their behavior has separate checks below.

### Cursor, targeting and cooldowns

Use isolated characters for cases 247–256. The server supplies the actual spell and action-bar packets. Capture both the first login and the relog when the case specifies `qaRelogSteps`.

* [Guardian Spirit](../Scripts/Verification/247-guardian-spirit.json) uses the glyph. The earlier Unreal build missed a signed −110000 ms in 0491 and still showed 169.7 s ten seconds into the cooldown. The spell book and bar now both show 59.7 s, followed by a successful second cast at about 70 s.
* [Elemental Mastery](../Scripts/Verification/248-elemental-mastery.json) and Nature's Swiftness share category 1202 with zero personal recovery in Spell.dbc. Verify that both views of the category show a held 180 s timer, the event releases it, and the set bonus on Lightning Bolt advances its expiry by exactly two seconds. Check a spell outside that category independently. This measures the client view of the shared timer. It does not establish that the server permits early casting of every other member.
* [Legacy targeting](../Scripts/Verification/249-legacy-targeting.json) checks the selected enemy, the friendly spell cursor, Tab and explicit unit overrides. Three successful casts to the player through the action bar, a binding and the book leave the enemy selected without target change events.
* [Pickup and relog](../Scripts/Verification/250-action-pickup-relog.json) checks the 12340 action-bar contract. Pickup immediately clears the source with a 0128 packet. Dropping on an occupied button holds its old contents. Clearing the cursor sends no second removal. The connection retains a spell ID and Lua exposes its one-based book slot and book type. A fresh server snapshot of the old source survives a later drop. On specialization changes the pending 0129 mode 2 blocks edits until a full 144-entry list arrives.
* [Pet book](../Scripts/Verification/253-hunter-pet-book.json) checks the learned list and the action bar separately. Growl rank 2 darkens in both places after a real cast and brightens on readiness. A pet event must leave player timers alone.
* [Totems](../Scripts/Verification/254-shaman-totem-slots.json) covers all three multicast rows. An incompatible action keeps the cursor and the destination intact without sending 0128. A different Fire totem may replace the first Fire entry. Check the three positions again after relog.

### Group frames and multiline text

* Run both [leader](../Scripts/Verification/IsolatedInteractions/marks-leader.json) and [assistant](../Scripts/Verification/IsolatedInteractions/marks-assistant.json) concurrently. Compare the three unmodified captures with their hidden-icon controls using [Verify-RaidTargetPixels.py](../Scripts/Verification/IsolatedInteractions/Verify-RaidTargetPixels.py) and the two capture directories. The icon was visible to Lua while painted over the player near (187, 19). Registering the owner before constructing its layers and refreshing collapsed regions on reveal puts the icon at (431, 19) in party, observer and assistant cases. The check derives both positions from the two owner frames without querying the icon rect.
* Pair [driver](../Scripts/Verification/IsolatedInteractions/pullout-driver.json) with [observer](../Scripts/Verification/IsolatedInteractions/pullout-observer.json). The observer's stock pullout follows `raidpet2` for Chopper seat 3005 and keeps `raid2` for Demolisher seat 5766. The seat flag 0x08 controls substitution independently of the vehicle icon. Both exits are by the active driver and send 046D with movement. The icon disappears on both exits.
* The [multiline script error fixture](../Scripts/Verification/Fixtures/script-error-colors.json) shows yellow labels and white details, with literal escapes preserved in the underlying Lua value. The separate chat editor keeps its own layout.

### Stock tooltips and duels

* [Trainer hover](../Scripts/Verification/255-trainer-tooltip.json) uses the stock icon over Frostbolt at Khelden Bremen. The offer and the spell it teaches can have different IDs. [First Aid](../Scripts/Verification/256-recipe-tooltips.json) hovers the output and a reagent. Compact reagent positions count occupied entries. Neither test buys a spell or crafts an item.
* Run [recipient](../Scripts/Verification/IsolatedInteractions/duel-recipient.json) and [initiator](../Scripts/Verification/IsolatedInteractions/duel-initiator.json) at the same meeting point. Exercise a named challenge, the target menu and a selected opponent. The request uses spell 7266. Accept and cancel refer to the current arbiter. The server decides the result through 016A. Confirm one decline, one surrender after the countdown and one withdrawal by the initiator. Repeated answers must send no extra packets.

For [256](../Scripts/Verification/256-recipe-tooltips.json), run [Verify-ReagentPrice.py](../Scripts/Verification/Verify-ReagentPrice.py) with the capture directory. The minimum width passed by SetTooltipMoney is content width. The 12340 tooltip adds two border insets afterward. On 18046886CFF7 the copper icon ended at x=136 and the right edge at 129. On D6ECEE81564F the icon remained at 136 and the edge moved to 147. The longer product description retained its width.

### Journal rows and quest tracking

The Lua journal counts visible rows first and quests second. AreaTable and QuestSort supply the headings. A collapsed quest remains accessible to the tracker, map and timer list. The native quest slot is resolved by quest ID when a request is sent.

* [Reward links](../Scripts/Verification/257-journal-reward-links.json) verifies item 6078, choice 6070 and the display spell Redemption (7328) on an isolated paladin. No reward is requested.
* [Three headings](../Scripts/Verification/258-journal-headers-watch-order.json) checks that the journal displays 3/25 with six rows. Collapse Westfall, open Poor Old Blanchy from its tracker link, reverse the difficulty sort and move the first watch to third. The selection follows quest 151. GetQuestSortIndex returns the visible header row because WatchFrame passes the number to ExpandQuestHeader. Addons expecting a section ordinal on mixed expanded and collapsed lists may see a different value. Distance ordering has an editor fixture with known POIs.
* [Abandon and timeout](../Scripts/Verification/259-journal-watch-abandon-timer.json) opens the stock confirmation for 151 with an oat in inventory while the prior selection is 62. The preview names the quest and Handful of Oats. The confirmation sends one 0194. Quest 62 stays in the journal and the item disappears. The real 40-second Torch Tossing timer exposes a tooltip, then leaves the timer list on failure. The realm sends objective drop IDs with a zero count. The warning uses owned quest-bound drops by ID. Unknown item names can require another hover after the response.
* [Full journal](../Scripts/Verification/129-quest-failures.json) checks the 25-quest limit, stale prerequisite and failed timer. [A Threat Within](../Scripts/Verification/51-northshire-first-quest.json) follows quest 783 through the journal, map and reward.

### Selecting targets and giving pet orders

* [History](../Scripts/Verification/IsolatedInteractions/target-history-primary.json) and [support](../Scripts/Verification/IsolatedInteractions/target-history-support.json) use a party at Valiance Keep. The helper has local test privileges and summons a temporary boar. The observer uses G, F, chat and macros. With assistAttack off the seven selections send no attack. Assisting a party member with no target preserves the existing selection.
* [Tab](../Scripts/Verification/IsolatedInteractions/target-nearest-primary.json) and [placement](../Scripts/Verification/IsolatedInteractions/target-nearest-support.json) use the Northshire clearing. The support client supplies independent GUIDs for three temporary creatures. Check each selection against those GUIDs, reset after 3.3 seconds and reverse with Shift-Tab. Candidate filtering combines the view frustum with recent rendering. This does not measure visibility at individual pixels.
* [Hunter](../Scripts/Verification/260-pet-commands-boar.json) and [warlock](../Scripts/Verification/261-pet-commands-imp.json) exercise chat, macros, focus, the spell book and bar. Run only on a temporary realm with disposable players. Check server coordinates for Stay and Follow, 0175 for orders and stances, 02F3 for autocast and spell execution by the expected pet. The instant Growl produces SPELL_CAST_SUCCESS. For Firebolt, verify SPELL_DAMAGE on the focus GUID after the cast and projectile travel. Right-clicking an action slot still uses 0174.

The HUD probe on D3888EBBB65C recorded 259 non-function globals and 59 method names. It gained 27 globals relative to D6ECEE81564F. Of the 38 initially reachable names, nine still need implementation or verification. The rest of the full inventory includes conditional features, local Lua methods and the other categories above.

### Coverage of the original FrameXML inventory

The next HUD sample found 246 non-function globals and 58 non-function method names. All 38 global names in the original reachable set now resolve. The earlier raw totals include conditional names and methods on other receiver types. Registration alone cannot detect an empty implementation or a missing control. Subsequent audits should exercise reachable behavior through stock controls and macros.

The two Development builds 72898F303463 and 350F28CAD64B each passed 552 editor tests with no test warnings. Their only runtime source difference was local pet event delivery in LuaGroupApi.cpp. Both used the same isolated realm and no audio. The second build repeated the pet and item routes, the death and recovery check, and the HUD cases. The native log checker also rejects a texture that failed to load, parse or instantiate, even if an invisible control accepted the click.

### Following players and leaving a mount

The two [leader](../Scripts/Verification/IsolatedInteractions/follow-leader.json) and [follower](../Scripts/Verification/IsolatedInteractions/follow-follower.json) probes start together on the temporary Northshire realm. As in 12340 ChatFrame.lua and UnitPopup.lua, the command and menu resolve a player without changing the current selection. The controller tracks that player's GUID, stops within 3 yards and waits until the gap reaches 4.5 yards at ordinary running speed before restarting. A manual movement or a disappearing target ends follow. Check the positions seen by the other client. This covers ground movement only. Swimming, flight, riding in vehicles and pathfinding around obstacles are outside this check.

[Dismount](../Scripts/Verification/270-dismount.json) sends one 0375 on the ground and another from a flying mount. A redundant request while on foot sends nothing. [Sentinel Hill to Stormwind](../Scripts/Verification/271-dismount-taxi.json) checks that the command does not cancel a taxi and that the ride completes at the destination.

### Quest text and item tooltips

The default for Instant Quest Text is enabled in the 12340 client. The Objectives checkbox now controls both the saved setting and the native offer. When disabled, the description advances at 70 characters per second with a 30-character fade. Accept unlocks at the end of the description. The objectives and rewards then fade in over half a second. The [FrameXML probe](../Scripts/Verification/273-gradient-stock-offline.json) runs the original QuestInfo functions in an isolated frame. Conversations with NPCs use a separate Slate widget.

* [Northshire](../Scripts/Verification/275-quest-fade-auto.json) starts at level 1 with an empty journal. The realm adds 783 on query. Acknowledging the offer sends **zero** 0189 requests. The early programmatic attempt leaves the dialog open.
* [Goldshire](../Scripts/Verification/276-quest-fade-manual.json) uses 62. The journal stays empty through the early attempt. Closing while the text appears and reopening starts a fresh reveal. Enable instant text, reopen and accept. The client sends exactly one 16-byte 0189 request. At 1280 × 900 the fully revealed and instant captures match pixel for pixel in the description (32,257 to 370,404) and the objectives and rewards (32,419 to 370,583).
* [Padding](../Scripts/Verification/272-itemref-tooltip-padding-offline.json) adds 16 UI units to the item reference tooltip without changing the lines or height. [Equipment](../Scripts/Verification/274-tooltip-equipped-instance-offline.json) uses the instance GUID to suppress automatic comparison of the item already equipped. The same template in the backpack can still be compared, as can an explicit modified click on equipment.

### Using and targeting carried items

A virtual item on an action button and a physical item on the cursor now follow separate paths. [Cursor checks](../Scripts/Verification/265-cursor.json) exercise the bag portrait and dropping onto the player. A template can create a shortcut without moving anything. The physical item equips through the server.

* [Targeted use](../Scripts/Verification/266-stone.json) arms and cancels, sharpens once and cancels a replacement. For a real bag or equipped item the link includes the permanent enchant, socket enchant IDs, signed random property, seed and level. The [two-copy test](../Scripts/Verification/267-link-copy.json) applies 250 to the second of two identical weapons. A secure button receives its link and applies 40 to the same weapon. Equip each in turn and check both enchantments. A link cannot distinguish two instances with identical encoded fields. Short item IDs and names still select a matching item. [Quest tracker](../Scripts/Verification/215-quest-tracker-item-offline.json) checks that the carried quest item and its tooltip return the same link.
* [Trade](../Scripts/Verification/269-drop-trade.json) verifies cancellation, cursor replacement and the first offer slot. The two connections share a packet trace. Wait for the other player's acceptance before accepting locally. Verify one 011A per side and the resulting inventory on each player.
* [Feeding](../Scripts/Verification/268-feed-pet.json) checks cancellation, inappropriate food and one real consumption. The negative control expects exactly one rejection of spell 6991 with code 135. The server leaves the food counts intact until the valid attempt.
* [Keyring](../Scripts/Verification/262-keyring.json) maps container −2 onto wire slots 86–117 and Lua slots 87–118. Opening and hovering the two keys and cancelling a pickup send no move. One 010C moves The Scarlet Key to the backpack. Shadowforge Key remains in the second keyring slot.
* [Death](../Scripts/Verification/264-dead-error.json) checks the localized message and a successful retry after resurrection. [Play time](../Scripts/Verification/263-played.json) verifies the two numbers from 01CD and the two corresponding chat lines on each request. Internal time refreshes still use the silent flag.

### Pet controls and control loss

The original PetActionBarFrame refreshes from UNIT_FLAGS and UNIT_AURA for the local pet. The client previously updated group pet tokens and missed this one. Commands were blocked but the icons stayed in color. [Hunter](../Scripts/Verification/260-pet-commands-boar.json) and [warlock](../Scripts/Verification/261-pet-commands-imp.json) now check three separate effects on the summoned unit. Verify the Wait and spell icons lose saturation under each effect, recover after removal and send no 0175, 02F3 or 01F0 during the lock. The DBC exemptions apply to each spell and disabling state separately. The live pets use ordinary spells. The exception for Bullheaded has editor coverage.

In the final run the two pets stayed in position, then followed to within 0.95 and 4.62 yards respectively. The server confirmed the boar's Growl (14916) and the imp's Firebolt (7799). Their action bars returned to full color. The tests use a private copy of the realm with temporary accounts and scripted auras.

### Macros, socketed items and chat colors

Scenarios 277 and 278 use disposable characters on the QA realm.

- Socketing a chest piece with three different gems preserves the enchantment
  fields in the backpack and in trade slot seven. The other player gets the
  separately offered shield. The chest stays with its owner. After the trade,
  opening the saved link in chat shows all three gems. The fixture checks the
  link, the gem names, the socket request, the two offers and the server reply.
  Item links keep signed random properties and suffix data. A gem whose item
  template is still loading does not have a name to return yet.
- A priest places Renew and a macro on two empty action buttons. The condition
  `[combat]` outside combat sends no cast. A down click mapped to an inactive
  right button also sends none. Direct activation and a macro click with no
  explicit phase each send one `0x012E`. Both yield a server-backed
  `SPELL_CAST_SUCCESS` for spell 139 on the caster. `GetClickFrame` checks the
  original registered object even when called from a coroutine.
- The [animation scenarios](UiAnimations.md#overlapping-animations-and-long-frames)
  use stock XML. Scenarios 284 and 285 drag the chat color wheel and value ramp,
  check Cancel and Okay, and toggle class-colored names for Say. This covers
  a known player with DBC class and race data. It does not establish that
  every remote name lookup is complete.

Scenario 287 starts with the achievement module unloaded. Two distinct server
completions produce two visible toasts. The first loads the module before
constructing the toast, the second reuses it and the full panel stays hidden.

### Invalid arguments to Lua functions

A malformed gem index once terminated the Win64 editor inside a protected
Lua call. Lua 5.1 can leave a function with a nonlocal jump on an argument
error. The affected callbacks validate inputs before entering functions
that own native string conversions and temporary arrays. Scenario 286 makes
15 invalid calls three times on the main thread and once in a coroutine.
Each returns an error to `pcall`, then valid calls still work. Editor tests
also check currency flags, mail state and event counts. This check covers
argument errors only. It does not simulate allocation failures or errors in
arbitrary add-on metamethods. Scenario 288 checks failed and valid calls to
SetPoint, CreateTexture, CreateFontString, CreateAnimationGroup and SetInsertMode.
It also checks that a rejected call does not leave a partial anchor or region.

The same inventory now returns 243 non-function globals and 58 method names.
The three newly callable globals are `GetClickFrame`, `GetPlayerInfoByGUID`
and `SetChatColorNameByClass`. The count cannot measure a stub that already
returned a function, such as the earlier color picker methods.

### Addon state and status bars

Run [295](../Scripts/Verification/295-addon-recovery-offline.json) in an isolated
offline profile. Disabling the bundled macro panel takes effect on ReloadUI.
The ordinary /macro handler reports DISABLED. Enabling the panel leaves it
unloaded until requested, then ADDON_LOADED fires once. Bulk operations affect
the indexed addon list. Explicit names also work for bundled modules. Required
dependencies are checked before their scripts run. The editor tests cover
separate Lua states, saved preferences and a disabled requirement.

[296](../Scripts/Verification/296-achievement-progress-offline.json) starts
with a previously earned achievement so the ordinary toggle opens the panel.
The quest count goes from 17 to 37 out of 50 and back to zero. A color and
layer change uses the same fill. [297](../Scripts/Verification/297-neighbor-bars-offline.json)
checks neighboring bars. [298](../Scripts/Verification/298-loot-bar-layout-offline.json)
changes the loot timer with direct and indirect anchors, then removes the fill.
[299](../Scripts/Verification/299-status-bar-arguments-offline.json) checks
invalid calls. [300](../Scripts/Verification/300-named-fill-offline.json) and
[303](../Scripts/Verification/303-status-bar-transfer-offline.json) retain
the Lua texture across a global name change and a transfer between two real
loot timers. Lua garbage collection releases the retired objects.

The startup inventory on Windows build 103882643CA9 recorded 241 global
names and 57 method names without functions. EnableAllAddOns,
DisableAllAddOns and GetStatusBarTexture now resolve. The counts still include
conditional calls and local callbacks.

### Saved positions, companions and temporary keys

[304](../Scripts/Verification/304-raid-positions-offline.json) runs the stock
Blizzard_RaidUI loader twice. The single unit and group positions must be
available during ADDON_LOADED after ReloadUI. Addon defaults run before the
saved tables are restored. [305](../Scripts/Verification/305-status-bar-highlight-offline.json)
checks HIGHLIGHT fills outside and inside the hovered region and after zero
progress. A value change alone used to expose the hidden fill.

[306](../Scripts/Verification/306-companion-actions.json) drags a Bombay Cat
and a Black Stallion through their respective tabs and onto the action bar.
[307](../Scripts/Verification/307-companion-summons.json) waits for both
creature queries and inspects the stock preview. Compare 1280×900 captures
with the empty cat panel from the previous release using
[Verify-CompanionPreview.py](../Scripts/Verification/Verify-CompanionPreview.py).
The query results select displays 5556 and 2402. The check also requires
server-side summon, dismissal of the active critter by GUID and dismount.
These tests cover those two creatures and one character.

[308](../Scripts/Verification/308-override-bindings-offline.json) checks
temporary bindings owned by frames. [310](../Scripts/Verification/310-override-binding-release-offline.json)
includes two held keys, changed click registration and a keyboard handler
which starts consuming input before key-up. [309](../Scripts/Verification/309-override-bindings-renew.json)
uses a temporary priest. The direct click, released click and spell binding
produce exactly three Renew requests. A rejected macro condition and clearing
the owner produce none. [311](../Scripts/Verification/311-override-selfcast.json)
uses a second player, a mage. A held Alt modifier survives early
release when F10 is bound. An explicit Alt-F10 consumes that modifier.
Compare the two recipients in the combat log with the player and target GUIDs.

### Confirmation before binding an item

[312](../Scripts/Verification/312-item-binding.json) starts with unbound
Worn Troll Dice. Opening, cancelling, pressing Escape with a selected target,
reloading the UI and confirming after cancellation must send zero 0x00AB
requests. The first accepted use and a later bound use send one each.
Check the localized tooltip for binding changes. The same run covers
auto-equip (0x010A), reverse drag (0x010C), explicit slot (0x010F) and
ordinary gear. [313](../Scripts/Verification/313-item-binding-replacement.json)
moves two copies through a witnessed empty slot, tries an old confirmation
and then accepts a fresh one. Only the replacement should bind, and only
after the new OK. Swapping robes between two bags needs no confirmation.

The editor also covers a changed destination, the boundary between bank
storage and equipped bank bags, and the absence of a popup. The 12340 merchant code buys into an empty slot directly with
0x01A3. A saved equipment set records gear already worn in each slot.
Neither path was part of these live confirmation checks.

### Remaining stock interactions

Windows build 87047F3BA4CD reported 233 global names and 57 method names
without functions on the sampled objects. Eight previously missing globals
are callable now, including PickupCompanion, ConfirmBindOnUse and six
binding functions. The startup inventory samples generic objects. A missing method there
may still exist on the specific widget. AchievementUI supplies Saturate
and Desaturate on its own rows, icons and shields. The stock send-money
and COD inputs call SetSendMailMoney and SetSendMailCOD. Four generic
MoneyFrame branches for picking up or adding amounts have no assigned
frame type in the sampled XML. The map debug template uses GetRegions
but the original and the client both report zero debug objects.

On EEDD321373A1 the same sample reported 232 globals and 54 method names.
ExpandCurrencyList and three tooltip methods became callable. No
previously callable name disappeared. These counts include conditional
calls and methods supplied by individual addons. Confirm each candidate
on its owning frame before treating it as a missing feature.

### Token tooltips and currency categories

With [314](../Scripts/Verification/314-merchant-cost-tooltips.json), hover
the two additional costs of Sanctified Bloodmage Shoulderpads (51155) at Rueben
Lauren in Dalaran. The buttons use the same vendor row and different
cost indices. Verify 52025 and 50279 by tooltip title, owner and item link.
The probe makes no purchase. Both OnEnter handlers previously raised
Lua errors. The editor also checks an uncached cost, a reused button and
a response after leaving the icon.

[315](../Scripts/Verification/315-currency-categories-and-tooltips.json)
starts on a temporary character with neither emblem. Discovery reveals
the tab without a scripted refresh. Compare Heroism and Valor in the
list and the backpack, including Valor changing from the second watched
position to the first. Adding three more emblems changes both visible
counts from 7 to 10, with a single display update. Move a watched emblem
to Unused, collapse both categories, expand Unused and move the emblem
back while its normal category is closed. The backpack still shows 10. Awarding Frost
then repopulates the two existing buttons with Frost and Heroism. Both
hover titles, item links and owners must follow the new order.

The list uses CurrencyCategory.dbc and the visible names within each
category. A late name can change the order. The backpack follows
CurrencyTypes.dbc record order, even while the corresponding category
is collapsed. See build 12340 CurrencyTypes.cpp and CurrencyTypes_Scripts.cpp.
The stock UI limits the backpack to three entries. This check covers
ordinary emblems. Honor and Arena have their own handlers. Preferences
use the client's existing per-character storage. Direct access to the four
stock currency bitmask CVars remains to be checked.

### Stock panel keys

The new commands use the scripts in 12340 Bindings.xml. Defaults come
from DefaultBindings.wtf. Existing player assignments take precedence.
The project's J shortcut for the guild stays available.

* [316](../Scripts/Verification/316-stock-panel-keys-offline.json) covers
  Y, Shift+Y, K, U, manual currency assignment, save and reload.
* [317](../Scripts/Verification/317-pet-and-group-keys-offline.json) covers
  H, I, O and Shift+I with and without a pet bar.
* [318](../Scripts/Verification/318-social-and-glyph-keys.json) checks
  the social tabs, Raid Browser and glyphs on a level 42 warrior with
  one server talent group. The offline warrior has zero groups, so
  the stock glyph toggle cannot select an active specialization there.
* [319](../Scripts/Verification/319-first-pet-keys.json) checks level
  limits and the character and spellbook tabs on a level 12 warlock
  before and after summoning an imp. With no pet or companions, a new
  character could previously open the character window with Shift+P.
  PetPaperDollFrame needs a bar update on entry even if there is no pet
  GUID change. After the summon the mouse and Shift+P select the same
  page. Shift+I opens and closes the imp's book. The first capture
  also showed internal scaling and DND spells. Check the visible spell
  list separately from opening the book.

### Reset, character panels and pet controls

On Windows Development D2260CE40B67, test with a fresh profile and the original
12340 FrameXML. The [call inventory](#classifying-the-remaining-framexml-calls)
now reports 224 global names and 54 method names without callable entries
across 2,796 sampled chunks. The previous scan found 232 and 54.
Conditional code, optional addons and aliases still
require an interaction check.

* [320](../Scripts/Verification/320-chat-reset-offline.json) cancels and then
  accepts Reset from the stock tab menu. Before the fix, acceptance removed
  General's subscriptions and stopped at FloatingChatFrame.lua line 1775.
  Check the selected General tab, 14-point font, General and Combat Log
  filters, SAY and YELL colors, message events and ReloadUI. Channel notices
  must carry the numeric channel suffix in argument 10.
* [326](../Scripts/Verification/326-chat-channel-reset.json) uses the stock
  /join handler in a disposable session. Keep the existing server membership
  when General resets. Rejoin using a different case, deliver one message
  to General, keep Combat Log separate and leave. The first implementation
  incorrectly reported an invalid channel name. Check 0097 only on the
  initial join and 0098 only on the final leave.
* [321](../Scripts/Verification/321-skill-and-reputation-groups.json) opens
  Skills and Reputation with K and U. Select rows, collapse and expand
  categories and inspect the watched faction. Only explicit watch and
  unwatch send 0318. Folding a row must never unlearn a skill, send a war
  toggle or change the watched identity. Editor also checks the AbandonSkill
  permission and packet, the 0313 flag mask, and the 0124 standing updates
  with racial base reputation. In [330](../Scripts/Verification/330-faction-at-war.json),
  a disposable GM moves Argent Dawn from −3000 to −3001 and back.
  Compare Hostile and Unfriendly, the checkbox, and the server's own
  character reputation report after each change. The server sends signed
  standing changes without an explicit war toggle.
* [325](../Scripts/Verification/325-character-defenses-offline.json) checks
  all six Defenses rows. Previously Armor remained in the last row after a
  missing GetMaxCombatRatingBonus call. Check the Resilience tooltip as well
  as its label. Editor checks the critical damage reduction cap for Lua
  rating indices 15 through 17 and the other ratings separately.
* [327](../Scripts/Verification/327-zone-minimap-offline.json) selects
  Always Show on the world map, then closes and reopens the zone map
  with Shift+M. Check the tab, opacity, icon scale and all 12 tile
  brushes. After repairing OnShow the first image was still missing
  tiles 9–12. A late capture hid the defect. Bind the small map's base
  tiles on first show and keep the full map and overlays deferred. Previously
  GetBattlefieldMapIconScale stopped both OnShow and WORLD_MAP_UPDATE.
  The outdoor UI and Editor cases for active battlegrounds have different
  inputs. Map.dbc field 58 is 1.25 in Arathi Basin and 1 in Warsong Gulch.

### Summons and visible spells

* [322](../Scripts/Verification/322-temporary-guardian.json) checks a
  mage's Water Elemental before and after the summon expires. Its control
  bar and book do not imply that it has a permanent pet sheet. Compare
  [323](../Scripts/Verification/323-hunter-pet-sheet.json) on a boar with
  [324](../Scripts/Verification/324-imp-spellbook.json) on an imp. Only
  the hunter pet has the experience bar. The visible spell list excludes
  hidden scaling and internal passive entries. Check the tooltip, link,
  cursor, two autocast changes, one manual Firebolt and combat damage.
  The unit cast still uses 0175.
* [Verify-PetPreview.py](../Scripts/Verification/Verify-PetPreview.py)
  compares the first, settled and rotated silhouettes with the empty panel.
  The 128×384 capture on the first frame previously stretched the model
  horizontally. The 318×224 frame uses a 544×384 capture. Use the authored
  paper doll camera and a separate standing actor. Pull back when necessary
  to clear the resistance icons throughout a turn. A repeat SetUnit keeps
  the actor alive for an unchanged pet. Editor also checks fallback to the
  native display, a display change, replacement by a new GUID and clearing.
  The check does not require the exact same animation timestamp as 12340.
* [328](../Scripts/Verification/328-pet-ground-book.json) and
  [329](../Scripts/Verification/329-pet-ground-bar.json) choose Freeze
  through the book and the action bar. Cancel once, place with the viewport
  and check the root on the intended creature, both cooldowns and loss of
  targeting when the elemental expires. Run
  [Verify-PetGroundSpell.py](../Scripts/Verification/Verify-PetGroundSpell.py)
  on each packet-audit log. Match the single 31-byte 01F0 request to
  the same pet and sequence in 0132. Require aura application and removal
  on the same target and an ordinary logout after combat ends.
  Use spawns 3932 and 3942 on open ground with an 11-yard starting
  offset. Allow a defeated target to respawn before reuse. An earlier
  attempt near 3911 had a rock in front of the camera and received a
  launch without a root. This is not a test of casting through obstacles.
  The Cast pointer does not preview an area radius on the terrain.

### Shaman multicast bar

The stock UI ran at 1280×900 in the isolated realm. Each
multicast button now uses page offset 6. The 12 actions occupy slots
133 through 144 in Lua, 132 through 143 on the wire. The first entry
is determined by learned order. A higher rank replaces the earlier
entry without changing its position. The per-character initialization
mask waits for the full initial spell and action snapshots. Clearing a
slot must survive a relog.

- [Ordinary totems](../Scripts/Verification/125-shaman-totem-packets.json)
  and [the three rows](../Scripts/Verification/254-shaman-totem-slots.json)
  cover replacement, active timers and dismissal. The latter also
  verifies initial placement before acquiring reagents, clears three
  slots explicitly and repeats manual placement, wrong-element and
  ordinary-spell rejection, replacement and the authoritative relog.
- [Earth menu](../Scripts/Verification/331-shaman-multicast.json).
  On D2260CE40B67 the first item arrived and the menu failed to
  appear. With the fix, learning assigns the empty slots and receiving
  item 5175 reveals the Earth controls. Change page two, leave the
  third preset alone, and clear the first one while its totem is
  active. Check two creation packets and a separate dismissal, then
  receive the restored actions without writing any back.
- [Call of the Elements](../Scripts/Verification/332-shaman-call.json).
  Acquiring Fire and then Earth reorders the two visible elements. One
  012E from the summon button produces two 0413 replies. Dismissing
  Stoneskin leaves Flametongue running. Dismissing both leaves the
  presets intact. Editor also rejects changes from another class and
  from specialization mode 2 until the next complete bar. The interval
  before the first server indication of a spec change remains untested.

### Arena and battleground sorting

[Scoreboard](../Scripts/Verification/333-battlefield-sort-offline.json)
and [roster](../Scripts/Verification/334-arena-sort-offline.json) inject
decoded wire inputs only in the disconnected HUD. Keep the sort
direction of previously used columns as tie breakers. Check the faction
filter, selected member GUID and the row rendered after the next packet
reverses the source order. The roster fixture provides season 8 through
the world states. Without an active season the stock panel hides teams.
Editor tests change name, race and class for the same GUID without a new
score snapshot and check the event and the newly visible order.

[Season roster](../Scripts/Verification/336-arena-roster-sort.json)
uses a real two-member team and the 034D request and 034E reply.
Select the first member and reverse the sort. The same member is
highlighted on the second line.
[Match results](../Scripts/Verification/337-arena-results-sort.json)
use four disposable characters in an isolated unrated 2v2. The
server ignores an active arena score query and sends 02E0 at match
end. Check the names and damage painted by FrameXML in both
directions, including equal scores, then leave via the stock button.
The fixture checks the four participating GUIDs, team assignment
and reciprocal visibility on the same map before changing health.

[Late names](../Scripts/Verification/340-battlefield-late-names-offline.json)
delays identity replies to a newer 02E0. FrameXML expects a faction
on every counted row. With a missing row its call to
GetBattlefieldTeamInfo raised a Lua error. Keep the previous complete
table available for sorting and filtering until every name, race and
class is present. Ignore an obsolete reply and publish the winner with
the new rows. An empty table must clear the old rows immediately.
The non-arena checks use a disconnected HUD. A full live battleground
with players on both sides is still open.

### Menus for players and friends

[Guild leader with an online friend](../Scripts/Verification/335-friend-guild-menu.json).
Check the menu before the invitation, after the friend joins and after
removal. With the guild tab open, check the selected member in the
leadership dialog and cancel it. The session must send no 0090.
The authoritative field of a visible player takes priority over an old
roster entry. Editor also checks the realm comparison and a guild change.

Use the stock target menu with a friendly peer at
[four yards](../Scripts/Verification/338-target-menu-near.json) and
[sixteen yards](../Scripts/Verification/339-target-menu-medium.json).
Before the fix, all four distance queries returned false at four
yards. Now all five actions are enabled there. Only Trade and Duel
disable at sixteen. Check both the menu and the API. Disabled buttons
return numeric zero. The test opens the dropdown with the original
Lua handler and does not start a trade or duel. Editor covers the
strict 3D thresholds including 10 and 30 yards.
In the near run only the name was available at selection. A single
013D carried the selected GUID. The first target health report arrived
114 ms after selection and the frame showed a portrait and full bar.
Keep the selected GUID even before fields arrive. Refresh the frame
when the matching unit becomes visible.

Windows builds BA67613F2173 and 89AB87436645 cover these cases.
The second changes PvP publication and arena verification. Repeat the
two live arena scenarios, Call of the Elements and the disconnected
HUD on that build. The final editor run passed 581 tests.
Across the two builds the 13 live client launches completed
445 steps. The ten disconnected HUD runs on 89AB87436645 completed
346 steps. On the same 2,796 sources the startup probe
now finds 218 global names and 54 method names without callable
entries. The six new callable globals cover two multicast functions,
both sorts and both membership checks. This counts registrations.
The behavior checks above are separate.

### Ground spell indicators

When a ground spell is pending, the game projects the 12340
SpellShadow textures onto collision triangles. Hover and placement
share the same world ray. Clip the receiver to the square around the
hit and fade across two yards of height on either side. The preview
does not intercept the click. Surfaces without collision, including
some decorative meshes and liquids, are outside this check.

The references are Spell_C_GetSpellRadius, Spell_C_HandleTerrainRay
and DrawSpellCursorShadow in 12340. Use the higher radius of effects
one and two at the caster's level, apply spell modifier 6 and cap
the indicator at 20 yards. Spell range uses a separate modifier.
The distance is measured from the player, controlled pet or vehicle.
Within range a green indicator marks the area. A red indicator of
1.39 yards marks points outside range up to four times the maximum.
Hide the preview beyond that and when a UI frame takes the pointer.
The server decides whether the spell succeeds.

- [Flamestrike](../Scripts/Verification/341-ground-player.json)
  has a five-yard radius. Before this change only the Cast pointer
  appeared. Inspect the terrain, move onto the portrait, return to
  the world and cancel with Escape without sending a spell packet.
  Check the [30-yard range](../Scripts/Verification/342-ground-range.json)
  separately from radius and compare two points on the
  [inn floor](../Scripts/Verification/343-ground-wmo.json) in Goldshire.
- [Spellbook](../Scripts/Verification/328-pet-ground-book.json) and
  [pet bar](../Scripts/Verification/329-pet-ground-bar.json) casts
  of Freeze use an eight-yard radius and a 45-yard range from the
  elemental. Match the pet and victim, one destination packet,
  the matching SPELL_GO and the application and removal of the root.
  Check cancellation and expiry of the pet with a second spell armed.
- [Obstructed terrain](../Scripts/Verification/344-ground-rock.json)
  uses a third boar near the rock at spawn 3911. The
  [log check](../Scripts/Verification/Verify-PetGroundObstruction.py)
  matches the caster, target and cast counter. A launch without an
  observed effect is distinct from an explicit line-of-sight refusal
  (0138 result 47). In this run the server sent SPELL_GO.
  There was no root or change in health over 4.011 seconds.
  The boar patrols. Check the aim again on repeat runs.

### Main menu performance tooltip

On 89AB87436645 the menu tooltip could draw the latency and frame
rate once, then MainMenuBar.lua line 519 failed on a missing
UpdateAddOnMemoryUsage. The UI disabled the button's OnUpdate.
The [stock test](../Scripts/Verification/345-main-menu-memory-offline.json)
checks the automatic refresh, re-entry and both levels of detail.
For [one load-on-demand addon](../Scripts/Verification/346-main-menu-addon-offline.json)
use [Invoke-AddonMemoryHud.ps1](../Scripts/Verification/Invoke-AddonMemoryHud.ps1)
with a fresh run name. The runner links the MPQ archives into a
private data directory and creates the fixture there. Check name
and index lookup, the unloaded state and the displayed usage after
loading 512 retained strings.

UpdateAddOnMemoryUsage samples live Lua payload bytes. Queries
return the last sample in KiB. Allocation headers count against the
VM budget. An allocation keeps its owner through resizing and is
removed from that owner's count when freed. The owner is the addon
being loaded or the addon script called by the engine. Nested calls
between addons within one Lua callback share that owner. This differs
from the original's VM-level tracking. Shared allocations outside
these contexts remain unattributed.

Windows Development 1B19A26B7490 passed 231 steps across 6 sessions
on the isolated realm and 251 steps in 7 offline HUD sessions.
All 583 editor tests passed without test warnings. In the 1280 by
900 range check the green indicator spanned 318 pixels before and
after moving beyond maximum range. The FrameXML scan now reports
216 global names and 54 method names without callable functions in this
sample. Verify vehicles, different owner and pet ranges and liquid
surfaces separately.

### Charters and quest tooltips

[347](../Scripts/Verification/347-quest-map-objectives.json) uses the
original Northshire quest pin. Hover it, close the map, kill one Kobold
Vermin and open the map again. Both the pin and the sidebar changed
from 0/8 to 1/8. Previously the hover first failed in WorldMapFrame.lua
and then retained 0/8 across a parent hide. A tooltip now releases its
owner when that owner's branch disappears. The editor separately covers
intermediate item objectives, including sparse slots and bank counts.

[348](../Scripts/Verification/348-daily-reset.json) completes quest 11945
with Utaik. The temporary character receives eight units of item 35711
via a GM command. Acceptance and turn-in use the quest panels. The
journal showed 1/25 and a localized countdown after turn-in and relog.
Pair each empty 01CE request with the eight-byte 01CF reply. Subtract
elapsed time from the second word and compare against GetQuestResetTime
at capture within two seconds. Both sessions identified the same reset.
Timer expiry, missing replies and the reset boundary have editor coverage.

Use two temporary accounts on the isolated realm for the next three
specs. The visible client runs the stock UI and the other player uses
the native test peer. The fixture must fund only the offline owner
and expand placeholders in both code and conditions, including relog.
For each suffix, map the first eight hex digits of the owner's fixture
token to letters a through p in order.

- [349](../Scripts/Verification/349-guild-charter.json) gives the primary
  3,000,000 copper. Use `${QA_CHARTER_NAME}` with prefix `QA UI `.
  Check the 1,000 copper purchase, refusal, next offer, signature and
  rejection on turn-in. The same item and signature must survive relog.
- [350](../Scripts/Verification/350-arena-charter.json) uses the same
  budget and `${QA_ARENA_NAME}` with prefix `QA Arena `. The signed
  2v2 charter cost 800,000 copper. The probe sets three banner colors
  programmatically and clicks the stock Accept button. Verify the
  captain, both members, chosen emblem and colors, and absence of the
  spent charter on the server before and after relog.
- [351](../Scripts/Verification/351-guild-signer.json) funds the peer
  with 1,000 copper and uses its `${QA_SIGNER_TITLE}` with prefix
  `QA UI `. The visible recipient declines, then signs. A third offer
  shows one signature with signing disabled. Inspect the system messages
  in both roles. Verify cleanup against the pre-run database snapshot.

A full nine-signature guild registration, 3v3 and 5v5 registration and
manual banner color selection remain open.

The live checks covered 276 steps across 8 sessions.
Windows Development C9E2BB6AA201 and 3C9FE91B6EE7 differ in the
argument checks of the editor test for system chat. The final build
repeated the recipient check.
The offline HUD checks passed 223 steps in 6 sessions. All 590 editor
tests passed without test warnings. The FrameXML inventory now lists
199 global names and 54 method names without callable functions in this sample.

### Player appearance, weapon previews and channel lists

[352](../Scripts/Verification/352-observe-player-outfit.json) uses a level
one human mage observing a human warrior on a second disposable account.
The native peer controls the warrior. Set the warrior's skin, face,
hairstyle, hair color and facial hair to 4, 1, 1, 4 and 0 in the offline
fixture. Pass its verified GUID as `qaOutfitPeerGuid` on both launches.
The mage starts with no templates for items 38, 39 or 40.

The control client received the right fields but displayed the default
body and no hair. Its body atlas checksum stayed at FF1BDD81 when the
warrior removed and re-equipped his shirt. The fixed client showed the
chosen appearance, trousers, boots and sword. Its atlas matched the
expected skin and clothing at each step. The checksum changed from
5D8C8712 to 46955369 and back to 5D8C8712 without moving. Verify
that the actor and sword disappear on logout and the same GUID returns
with the same clothes. The test positions the warrior with a horizontal
offset at the mage's elevation. It does not test foot contact on slopes.

The local and remote models use visible body slots, honoring hidden
helms and cloaks. Item.dbc can provide an early display, and an incoming
server template can supersede it. A missing ring template no longer
delays a local clothing change. The editor checks unavailable custom
items and late replies. Remote updates process at most four players per
frame. Check query load and unwanted inventory notifications in crowds.

[353](../Scripts/Verification/353-dressing-room-weapons.json) opens
the stock dressing room on a dwarf hunter with axe 12282 and gun 2508.
Inspect the right hand after opening and each Reset. The axe appears
alone. Trying on the gun replaces the axe. Bow 2504 appears in the left
hand. Both real weapons stay equipped throughout. No equip or swap
packet should be sent.

[354](../Scripts/Verification/354-channel-commands.json) uses the stock
chat box. Check /chatlist locally, /chatwho by name and number and
/owner. The channel pane shows both names and the owner's crown without
printing an extra roster in chat. After the other player leaves, a new
query returns only the owner. AzerothCore can reply with the same 009B
display flag for both the pane and a chat request. The client tracks
the outstanding request per channel.

Windows Development 1EAE503202BE passed 96 steps in four sessions
on the isolated realm and 153 steps in six offline HUD sessions. All
595 editor tests passed without test warnings. The FrameXML inventory
now lists 196 global names and 54 method names without callable functions
in the current sample.

### Equipping an item before the template arrives

[355](../Scripts/Verification/355-cold-shirt.json) starts with the human
warrior's shirt in his backpack. The test removes the cached record and
completed request marker for item 38 just before the stock button receives
a single right-button release. It leaves the bag item, its GUID and the
server response intact. The control client sent 0056 and received 0058.
The same shirt remained in the bag. The updated client followed the reply
with exactly one 010A and displayed the same item in the shirt slot.

An equipment action waiting for a template expires in ten seconds.
Check the player, slots, containers, bank and cursor again on completion.
The editor tests cover dismissing the action, moving the item, a missing
template reply, world transfer, duplicates and the bind confirmation.
The live shirt was unbound. Tests 357 through 361 below extend coverage
to commands, buttons and consumables.

[356](../Scripts/Verification/356-observer-bags.json) repeats the
[observer setup](#player-appearance-weapon-previews-and-channel-lists)
and counts BAG_UPDATE between peer arrival and targeting. In both
sessions three clothing replies reached the client and the observer
received zero bag events in that interval. A local consumer can join
an in-flight appearance request. Its reply must still notify the local
inventory. The same applies if the item enters a local bag while the
request is pending. The editor tests cover both orderings. See test 363 below for the traffic measurement.

Windows Development D4F50E83A6C1 passed 77 steps across 4 live sessions
and 153 steps in six offline HUD sessions. All 596 editor tests passed
without test warnings. The FrameXML inventory is unchanged.

### Delayed item actions, remote clothing and foot placement

On Windows the test removes just one completed template and its request
marker as the stock button receives a single mouse release. The control
builds sent 0056 and received 0058 in every case. The shirt or bread
remained untouched. With the new handler each reply led to one action.

| Input | Result |
| --- | --- |
| [357](../Scripts/Verification/357-cold-macro-equip.json) and [359](../Scripts/Verification/359-cold-action-equip.json), /equip item:38 and the item button | 010A and the same shirt GUID equipped |
| [358](../Scripts/Verification/358-cold-macro-equipslot.json), /equipslot 4 item:38 | 010F and the same shirt GUID in slot 4 |
| [360](../Scripts/Verification/360-cold-action-food.json) and [361](../Scripts/Verification/361-cold-bag-consumable.json), item 4540 on the bar and in the backpack | 00AB with the owned bread and its use spell, then inventory consumption |

The warrior's stance maps the last visible button to slot 84. The probe
checks the button actually hit. Recheck identity, stack size, action,
stance, combat, target, cursor and open services before resuming the
one pending action. Keep the ten-second expiry and binding confirmation.
Automatic delayed use is limited to food and potions whose DBC effects
target only the caster. A name with no known item ID, interactive targets,
letters and quest starters still require known item data.

[363](../Scripts/Verification/363-peer-crowd-queries.json) observes a
single player after eleven different pieces of equipment have persisted
on the server. On re-entry the control sent all eleven requests in one
frame. Four background queries and one priority request went first.
All eleven sends spanned 755 ms. The responses spanned 754 ms.
The four-request burst
and eight per second thereafter are local choices for background work
informed by the 512 item requests per minute in build 12340. An editor
test simulates 32 players, repeats, despawns and foreground consumers.
This measures query volume. Dense-city frame times remain unmeasured.

[362](../Scripts/Verification/362-peer-ground.json) compares the same
character at the same XY with two spawn heights. The old test placement
copied the observer's Z across a slope. The left and right gaps were -18.4 and
-18.1 cm at that height, 1.2 and 1.4 cm at terrain height plus two
centimetres, and 2.2 and 1.7 cm after walking three yards. The driver now samples
the realm terrain tile for outdoor peers in 352, 356 and 363. The probe
checks deformed sole vertices against the client floor at entry,
movement start, mid-stride and stop. Player movement and spawn coordinates
in normal play are unchanged. This check covers outdoor terrain on one
slope and one model. It does not resolve interior floors or platforms.

Windows Development 7B0D07803B3D passed 207 steps in 12 live sessions
and 153 steps in six offline sessions. All 598 editor tests passed
without test warnings. The FrameXML inventory is unchanged.

### Charters and banner colors

[364](../Scripts/Verification/364-guild-founders.json) uses the registrar
and ten characters on distinct disposable accounts. The owner received
turn-in result 4 with eight signatures and kept the charter. The owner
then collected a ninth signature, logged out and opened the same item
after login. The second turn-in returned 0. The roster contained the
online leader and the nine offline signers. We compared the participants
against the realm before and after registration.

[365](../Scripts/Verification/365-arena-3v3.json) and
[366](../Scripts/Verification/366-arena-5v5.json) exercise the two
larger brackets with two and four signatures. The owner picked the
emblem, border and three distinct colors through the registrar. The PvP
panel and database retained the choices and roster on a second login.
These checks cover registration, without playing a match.

The tests use the isolated Queue driver to prepare, fund and remove the
participants. Each partner has a separate world session in the test
client. The founder modes validate the exact bracket, names, character
IDs, ownership and roles. A partial team can only be removed when its
actual member list matches the verified subset, including the owner.
Successful registration requires the full roster.

[367](../Scripts/Verification/367-banner-color-cancel-offline.json)
checks the color picker shared by chat and the banner editor. Closing
the picker with Cancel used to leave the preview changed. Each opening
now supplies its own starting color and rollback callback. The check
accepts a Say color, cancels an emblem change, verifies both textures
and then accepts a second change and switches emblem designs.

### Menu actions and confirmations

[368](../Scripts/Verification/368-party-menu-offline.json),
[369](../Scripts/Verification/369-guild-menu-offline.json) and
[370](../Scripts/Verification/370-membership-menu-offline.json) run
the original dropdowns and StaticPopup dialogs in an offline HUD with
simulated group state and outgoing action callbacks. On the control
build a stale party menu focused a replacement actor with the same
name, a pending promotion targeted a different arena team and a full
dialog stack caused a Lua error. Bind the open menu to the unit GUID.
Recheck the guild, arena team, selected member and current permissions
before an action or a later confirmation. Check all three brackets,
a revoked role, a replaced roster and four occupied dialog slots.
[335](../Scripts/Verification/335-friend-guild-menu.json) also exercises
the guild menu with a real second account and cancels leadership transfer.

### Lua result lists and player logs

[371](../Scripts/Verification/371-lua-ranges-offline.json) checks
inclusive unpack ranges and negative select indices. The previous
wrappers returned the whole table, lost the last argument for -1 and
accepted index zero. Preserve the Lua 5.1 implementations registered
by the base library. Check nil holes, negative keys, empty ranges and
the number of results.

The stock /chatlog and /combatlog commands both failed at the missing
native functions. [372](../Scripts/Verification/372-player-logging-offline.json)
toggles the two logs independently and reloads the UI. With recording
enabled the client appends WoWChatLog.txt and WoWCombatLog.txt in its
Logs directory. Run [verify_player_logs.py](../Scripts/Verification/verify_player_logs.py)
on the capture folder after exit. It compares four chat and eight combat
records, including UTF-8 chat, falls, a critical swing, an aura and its
dispel. The plaintext log uses zeros for absent mitigation and unquoted
aura types. The UI continues to receive the original Lua values. The fixture
excludes addon payloads, malformed messages and unsupported notices.
This sample does not establish exact formatting of every combat event.

[373](../Scripts/Verification/373-lua-helpers-offline.json) opens the
standard player link menu with an empty line ID. Keeping that empty field
lets SetItemRef see WHISPER and offer a separate conversation window.
Check adjacent, trailing and mixed delimiters, piece limits, string.split
and return values of the standard table iteration helpers.

### Function references in XML

[Audit-FrameXmlCalls.py](../Scripts/Verification/Audit-FrameXmlCalls.py)
now records named handlers in script attributes separately from calls
in Lua bytecode. The original interface declares 897 names in 1,223
places. Its Lua code writes 876 of those names. Nine others are already
in the direct-call sample. Use --script-probe and --script-log with
[374](../Scripts/Verification/374-script-functions-offline.json) for the
remaining twelve. Ten were functions on BA79E7D7BDB8. The barber shop
now registers ApplyBarberShopStyle as well. The other absent name,
CalendarViewEventFrame_OnUpdate, appears only in the original XML.
A declaration alone does not establish that the handler runs.

Windows Development BA79E7D7BDB8 passed 420 steps in 7 live sessions
and 285 steps in 14 offline sessions. All 598 editor tests passed
without test warnings. The stock FrameXML inventory over 2,796 files fell
from 196 to 194 unresolved globals, with 54 method names per tested type.
These counts include optional and inactive paths.

During the arena tests the client also rejected the emitter-only gas
cloud in Nagrand (display 22460). The arena results above cover the
team and banner, with the creature rendering issue recorded separately.

### Ignored trades and guild roster updates

With a player on the server ignore list and blockTrades disabled, a
request from that player used to open the exchange window. The client
sent CMSG_BEGIN_TRADE (0117). It now checks the full sender GUID, replies
with CMSG_IGNORE_TRADE (0119) once and consumes the server's status 14
echo without opening a window. The initiator gets one system chat line
with the partner's name even if the selected unit has changed. If the
server never responds, the client releases the pending request after
ten seconds without resending the reply.

[375](../Scripts/Verification/375-ignore-trade.json) runs both directions
with two ordinary characters. Only the main player has a rendered UI.
The other session uses the normal network handler. Check the ignore
list, the order of the four requests, visible names, exactly one chat
line, and a normal exchange followed by cancellation after each removal
from the ignore list. No money or items are offered. The editor test
WowUnreal.Network.TradeProposalReplies also checks blockTrades, crossed
requests, stale replies and a different GUID with the same low word.

[335](../Scripts/Verification/335-friend-guild-menu.json) now checks the
visible roster names and counters in addition to the friend menu. With
the guild panel open, the old client could show two members after the
server returned one. Publish a new guild revision on the next UI tick
without waiting for the 200 ms periodic update. The test removes the
second character, checks the roster request and reply, and verifies a
single visible row and matching totals.

### Creatures made of particles

During arena registration the client rejected Nagrand's gas cloud on
every attempt to attach its model. It has a valid empty skin and four
particle emitters. Spawn the existing M2 effect renderer on the unit's
root, inherit display scale and opacity and keep the effect alive until
the actor is removed. Missing skins still fail validation. Invisible
trigger units remain hidden. WowUnreal.Npc.InvisibleCreatureModel covers
the switch from a skeletal unit to an invisible trigger to a cloud and
back, including reuse of the cloud during updates.

[376](../Scripts/Verification/376-windy-cloud.json) selects a Windy Cloud
in Nagrand and frames the same target again after 62 seconds. Check both
screenshots and verify that the log contains one spawn for this display
and no missing-geometry warnings. The camera follows the unit at each
capture, so the exact view depends on the cloud's path.

The Windows model viewer supports captures of emitter-only displays
using -capturecreatures=22460,17054,28065 with -capturecreatureoutput.
It frames the particles after they start, then records emitter and
particle counts and saves a PNG for each display. This covers both M2
files and a translucent variant. It does not measure exact particle
density or visual parity with a specific frame of the original game.

### Method calls by receiver

The [method inventory](FrameXmlMethods-12340.md) classifies all 54
method names that were absent on six generic objects during the stock
interface scan. The receiver at each call site matters. Of these names,
34 are Lua methods or callbacks, six are string operations, and seven
are available on ColorSelect or animation objects. Seven native methods
remain unimplemented. Three require a movie player, one switches input
languages, one belongs to secure group headers and one enumerates
regions for a debug map marker. The seventh displays the frame stack
under the pointer in the stock debug tools. These categories describe
the stock call sites, without assuming addon compatibility.

Two separate negative checks failed on this build as expected. Running
the stock /fstack handler stopped in Blizzard_DebugTools.lua at line 535
on the missing SetFrameStack. Constructing WorldMapDebugObjectTemplate
explicitly stopped in OnLoad at GetRegions. The latter is a debug-only
template. Both were excluded from this run's passing counts.
[The follow-up](#regions-and-the-frame-stack) covers both stock calls.

Windows Development F6C562E37FF5 passed 106 steps in three live sessions,
67 steps in four offline sessions and 598 editor tests. Each of the
three display captures contained four emitters and live particles.

### Barber shop and player appearance

Right-clicking a chair uses the original three-yard interaction limit.
Wait for the server to enable the shop and confirm a chair pose before
opening Blizzard_BarbershopUI. Changing a selector rebuilds the local
mesh with a temporary bib. Reset keeps the customer seated and Cancel
returns to the normal camera and clothing. Both leave the player's
world fields intact. Movement interrupts the interaction, including a
late seating reply. Map transfer and logout clear the pending order.

Use [377](../Scripts/Verification/377-barber-shop.json) on an isolated
realm with the original enUS data. The temporary level-one warrior
visits the middle Stormwind chair twice. Compare the rendered model
with the replicated skin, face, hair, color and facial style during
preview, after Reset and Cancel, after purchase and on the next login.
The one free order changes Bald to Peasant and sends style IDs 64 and
85 with color index 0 and no skin change. The server may acknowledge
the order before standing the player up and replicating the change.
Send BARBER_SHOP_APPEARANCE_APPLIED only when the new fields match.

[378](../Scripts/Verification/378-barber-cost.json) checks the paid
service at level 20 with an empty wallet. Inspect the error, retained
selection and absence of 0426. The same haircut with 1,088 copper
costs the full balance. The displayed total uses AzerothCore's debit,
including truncation after combining services. Build 12340 prices a
Tauren skin change at half the base rate, while this realm charges
three quarters. The selector cost preserves the original DBC value.
The Tauren selector and the 20 race and sex combinations are covered
in the editor.

Windows Development 52EB38CD662A passed 204 steps across five sessions
with temporary characters, 60 offline HUD steps and 604 editor tests.
The original inventory fell from 194 to 186 non-function globals.
The additional XML sample now resolves 11 of 12 named handlers.

A separate negative control on F6C562E37FF5 opened Help with the stock
micro button. The panel and the Stuck page appeared but HelpFrame.lua
line 61 and KnowledgeBaseFrame.lua line 48 raised Lua errors. The
GetGMTicket stub on that build also returned without querying the realm.
The stock /ginfo handler reached a missing GuildInfo in ChatFrame.lua
line 1921. Both negative controls are excluded from the passing counts.

### Regions and the frame stack

[379](../Scripts/Verification/379-frame-regions.json) creates the original
WorldMapDebugObjectTemplate on the open world map. Its OnLoad reads
the first unnamed texture. GetRegions returns each direct region as a
separate Lua result, retaining source order across texture and font
string layers. Reparenting changes the old and new lists. Child frames
and their regions stay separate. The editor also exercises inheritance,
changing a global alias, and a long list on a Lua coroutine. Native
composite backdrops do not expose nine individual texture objects.

[380](../Scripts/Verification/380-frame-stack.json) sends /fstack through
the stock command handler. Check the pointer position, rows grouped by
strata and sorted by level and name, moving to the Character button,
closing and reopening with /fstack true. The latter includes hidden
frames. A very long list can extend below the screen. The overlay respects scroll clipping and labels anonymous
frames with stable numbers instead of process addresses.

### Guild information and channel invitations

[381](../Scripts/Verification/381-guild-info.json) checks /ginfo with no
guild, then /ginfo and /guildinfo in a temporary guild with two and one
members respectively. Each command sends one empty 0087. Only a guild
member receives 0088. The two system messages show the guild name,
creation date, member count and distinct account count. The editor
checks malformed names, dates, lengths and multiple replies per frame.

[382](../Scripts/Verification/382-channel-invite.json) uses an ordinary
second character in the same process to create a temporary channel and
invite the player. The stock popup must show both names. Decline sends
0410. Accept sends 0097 and the stock popup's OnHide then sends 0410.
The realm logs the latter without reversing the join. The server
suppresses the next invitation when the sender is ignored. The editor
also checks the local filter and out-of-order name replies directly.

### Closing the Skills tab

[383](../Scripts/Verification/383-skills-close.json) clicks the bottom
Close button and reopens the character panel. SkillFrame.xml calls
CancelSkillUps on click and again on hide. Switching to the character
tab triggers only the latter. Both calls signal SKILL_LINES_CHANGED
even when there are no pending points. The editor checks the selected
skill, rank, bonus, cap and unspent points. The live check in [381](../Scripts/Verification/381-guild-info.json)
also compares every skill of a level 20 mage across reopen and excludes
0202, 021F and 0220. This panel reads committed ranks. Legacy point spending and tier purchases remain unsupported.

The Windows Development check passed all 609 editor tests without
test warnings. Seven offline client launches completed 144 steps, and
two realm sessions completed 80. The direct-call inventory over 2,796
source fragments went from 186 to 183 globals without a function in
the offline snapshot. The generic method probe went from 54 to 52.
Those inventories include conditional and specialized receivers.

### Help, ticket status and Auto-Unstuck

[384](../Scripts/Verification/384-help-offline.json) uses the Help
micro button. The project has no Knowledge Base provider. Setup, query
and article operations deliver the corresponding load failure on the
UI tick. Duplicate requests of one kind in that tick coalesce. Top
Issues retries setup, the error is localized and Cancel and Escape
still work. The server message fires both the 12340 event table's
KNOWLEDGE_BASE_SYSTEM_MOTD_UPDATED and KnowledgeBaseFrame.lua's
KNOWLEDGE_BASE_SYSTEM_MOTD_UPDATE once, after chat delivery.
An empty FontString returns nil while a cleared EditBox returns an
empty string. [Report Lag](#reporting-lag-from-help) works independently
of the knowledge base and keeps the panel open when offline.

[385](../Scripts/Verification/385-auto-unstuck.json) and
[386](../Scripts/Verification/386-auto-unstuck-fallback.json) select a
friendly NPC and use the stock Help button. The explicit empty target
mask keeps that selection out of the spell request. The learned spell has effect 84 in its
first slot, which selects 7355 on this realm. A ready Hearthstone
permits travel from Goldshire to the bind point in Northshire. An
unavailable Hearthstone gives a short local displacement. The Windows control measured 551.67 and 5.00 yards
respectively. A second attempt produces the localized ability cooldown message without
moving the player or creating a combat log entry.

[387](../Scripts/Verification/387-ticket.json) is **only for an isolated
disposable realm**. The player requests a reply, cancels a draft edit,
saves a change and declines and then accepts the confirmation to abandon.
The realm retains a closed ticket in memory. Stop this world and
discard its database copy after verification. Never run this scenario
on a shared realm.

The client reads status and the current ticket independently. A write
requires the matching displayed revision. Creation and editing require
an enabled queue. The request includes the current map and position
and two zero counts for chat history. No previous chat or private
messages are attached. Acknowledgements for creation and editing are
followed by a fresh snapshot. The editor covers switching queue status
while composing, stale revisions, a GM response split within UTF-8,
follow-up, resolution, the survey signal, malformed replies and session
reset. See [GM ticket surveys](#gm-ticket-surveys) and [Report Lag](#reporting-lag-from-help).
The Knowledge Base still needs a compatible service.

### Calendar holidays

[388](../Scripts/Verification/388-calendar-holidays.json) combines the
three enUS holiday tables with the schedules from the realm. As in
12340, a nonempty holiday list in SMSG_CALENDAR_SEND_CALENDAR
replaces the previous overrides. A zero count for the same player
keeps the previous list. A malformed packet cannot partly update
the calendar. A new session starts with the local schedule.

The December 2026 and January 2027 controls expect Winter Veil through
January 1. The next day has the Kalu'ak Fishing Derby at 14:00.
Darkmoon Faire runs from January 3 through January 9 after two hidden
setup days. On February 8 the server supplies Love is in the Air beyond
the dates in the original file. The fishing card opens with local
artwork and description, with no request for a player event.
Changing the weekly and Darkmoon filters independently preserves the
other rows. The earlier month and clock controls now count holiday
rows separately from invitations and raid lockouts.

This client uses region 1 with no extra timezone adjustment. The
calendar packet omits both settings. The tests cover the enUS client
and this realm's schedule. They do not check NPC availability during
the holidays or the separate raid reset list.

On Windows Development FC8F4F3B8D58 the inventory of 2,796 interface
fragments now reports 170 globals without functions, down from 183.
This includes conditional calls and optional services. A working
failure callback for a missing service counts as a function here.

### Resurrection at a battleground spirit guide

The original interface automatically joins the queue after receiving a
server timer. The client looks for a friendly guide within 20 yards
while the player is a ghost and keeps the selected guide up to 22
yards. It validates the returned GUID before raising the event.
A matching timer only opens a dialog. Aura 2584 confirms that the
realm actually added the player. A duplicate timer cannot extend a
wave. When the character comes back to life, the client asks
the realm to remove the waiting aura once, even if the countdown
already reached zero. The separate spirit healer at an ordinary graveyard still uses
its own resurrection offer and confirmation.

[389](../Scripts/Verification/389-spirit-guide-warsong.json) and
[390](../Scripts/Verification/390-spirit-guide-cancel.json) require
an isolated test realm with one-player battleground testing enabled
and a 15-second preparation time. The owned Alliance player enters
Warsong Gulch through the stock invitation, dies after preparation
and releases at the main graveyard. Compare the countdown with the
actual wave. In the cancellation case, verify that the character
remains a ghost after the wave, then interact again with the same
guide and wait for resurrection. The editor also exercises crossing
the distance thresholds, unmatched replies and cancellation before
the waiting aura arrives. Wintergrasp uses a different server
queue and still needs its own live check.

### Ejecting a vehicle passenger

[391](../Scripts/Verification/391-vehicle-passenger-eject.json) uses
two disposable group members. Check the indicator on the owner's
Chopper first with an empty seat and then with a passenger. The
owner's menu holds the exact passenger GUID, vehicle and seat until
the action is selected. A voluntary exit invalidates an old menu.
After the players switch roles, the passenger can leave and has no
eject action. The test peer observes its own transport GUID and
seat at both arrivals and both departures.

The realm accepts the eight-byte passenger GUID on the player's own
vehicle kit. The client checks the DBC seat flag and current occupant
again when submitting. There is no separate acknowledgement. A second
request for the same passenger stays blocked until the realm reports
a departure or a kit change. The editor covers two different seat
layouts, a non-ejectable seat and a nested vehicle. The live check
uses the stationary Chopper.

### World cinematic controls

On `CINEMATIC_START`, the stock CinematicFrame takes over the screen.
Its key handler resolves the menu and screenshot bindings. Movement,
world clicks and other gameplay shortcuts stay inactive until control
returns. `InCinematic()` returns 1 while active and nil otherwise.
`StopCinematic()` queues one stop. A call outside playback does nothing.
On `CINEMATIC_STOP` the interface restores the previous HUD visibility.

See [first login and camera return](WorldAndControlChecks.md#first-login-and-camera-return)
for the live checks. Prerecorded video sent through 0464 uses a separate
MovieFrame path. Playback of the local DXGM files remains open.

### Range on macro buttons

[Check 471](../Scripts/Verification/471-macro-focus-range.json) puts
Lesser Heal on the action bar twice. The direct button uses the selected
player. The macro uses a friendly focus. Walk away from the focus, clear
it, select it again and approach. The stock hotkey on the macro should
turn red out of range and return to grey when the focus is missing or
in range. The direct button should stay grey throughout. Confirm the
recipient with the realm's combat log.

The range query follows the displayed spell or item, including the target
of the matching conditional branch. An explicit valid unit argument has
priority. A missing conditional branch yields nil. A chosen action with
no resolved unit can fall back to the current selection. The editor test
`WowUnreal.Hud.MacroActionRange` covers both cases and an item with and
without a usable template. Item enchantments that supply a use spell
independently of the item template still need a separate comparison.

In the Goldshire run the macro initially returned nil for all four
observations. Build 5E132981D7BB returned 1, 0, nil and 1. The adjacent
direct button stayed at 1. The out-of-range hotkey turned red. After
approaching the focus the realm reported the heal on the other player.
[Check 278](../Scripts/Verification/278-macro-click.json) covers the
separate direct cast and button-down and button-up paths.


### Remaining direct calls after the first login checks

The same 2,796 source fragments contain 17,019 direct calls to 3,957
names. Of the 289 globals in the first classified list, 112 still
lack functions in this HUD snapshot. Their original classifications
are useful for choosing tests.

| Original caller classification | Names |
| --- | ---: |
| Requires another service or feature | 72 |
| Uses a different route in this client | 3 |
| Outside the current Windows sample | 25 |
| Conditional on a specific interaction | 7 |
| Lua callbacks | 5 |
| Missing gameplay feature | 0 |

The original eighth conditional name, `ForceQuit`, now has a runtime
binding. See [Exit Game and Logout](#exit-game-and-logout).

### Reading the remaining global names

The stock send-mail form uses MoneyInputFrame and the setters for money and
COD in MailFrame.lua. Four unused pickup and drop callbacks in MoneyFrame.lua
still reference old globals. The skill-point purchase controls in SkillFrame.xml
depend on rows that the ordinary skill list does not supply. AzerothCore marks
both 021F and 0220 as STATUS_NEVER. The trainer purchase path is separate.

The ordinary trade proposal uses native handling. The active trade buttons
use `CloseTrade`. See [incoming trade while browsing auctions](#incoming-trade-while-browsing-auctions)
for the busy reply and the next proposal after the auction closes.

The inventory counts only direct calls. For example, the stock
[GM survey](#gm-ticket-surveys) uses five direct globals. The client also
implements the sixth function `GMSurveyNumAnswers`.
A registered function may return a constant. A native panel may also
have functional defects even if it bypasses all of the original Lua
calls.

### Quest charges and PvP warnings

The quest dialog reads the signed amount in the detail and reward
packets. A negative amount is a fee. The original QuestFrame and
StaticPopup handlers ask the player to confirm a fee before selecting
a reward. The native dialog shows the fee on the parchment, then
repeats the amount in the confirmation. The choice, quest giver and
target must still match when the player confirms.

* [393](../Scripts/Verification/393-quest-charge.json) gives a new
  level 77 character exactly 10 gold and adds quest 13846 directly
  to the log on the test realm. It exercises turn-in at Squire Artie
  without the progression prerequisites. Cancel, Escape and changing
  the target all preserve the balance and the journal entry. The
  final confirmation sends one 018E, receives 0191 and spends
  100,000 copper. The pre-fix client displayed a reward of
  429,486 gold, 72 silver and 96 copper.
* [394](../Scripts/Verification/394-pvp-quest-warning.json) uses
  Blackriver Brawl on a PvE realm. The warning can be dismissed
  before the first 0189. Accepting it adds the quest to the journal.
  The editor covers PvP realms and normal positive rewards.
* [51](../Scripts/Verification/51-northshire-first-quest.json)
  exercises a normal quest from acceptance through the XP update.

### Mail confirmations

The open letter follows its message ID when the inbox order changes.
The client captures the mailbox session, the current amount and the
attachment's GUID when a COD prompt is shown. Closing the letter
clears the prompt. Delete and gift confirmation also check which
items and counts the player saw. A money gift requires the same
amount and recipient. A missing result triggers an inbox refresh and
a status query. The client never resends the original transaction
automatically.

[396](../Scripts/Verification/396-mail-confirmations.json) requires
a disposable, isolated pair of characters and control of delivery
time. The harness advances delivery only for the two test COD
letters between sessions. The sender tries changing the recipient
and amount before confirming the original 59 copper gift. The
recipient removes an empty letter, requests a fresh list and pays
137 copper for the same pair of boots at its new position. Closing
the other prompt leaves the 73 copper attachment in the inbox. The editor
exercises replacement of an attachment, changes to a gift and
recovery after a lost response. The spam popup also checks the sender
and original message. This last action uses a simulated socket in the
editor. The tests send no reports to a live service.

[397](../Scripts/Verification/397-mail-and-bank-scroll-offline.json)
loads the stock mail and guild bank text boxes. Inline XML handlers for
OnCursorChanged receive x, y, w and h. Width and height also remain
available under the longer names width and height. Both handlers
must pass a numeric line height to ScrollingEdit when text changes.
The mail test also exercises typing in the live sender's window.

### Rest, AFK and DND

[392](../Scripts/Verification/392-player-resting-offline.json) replays
player update fields with a fixed rested XP pool. The offline warrior
starts with no next-level XP. The probe initializes the original bars
once after supplying XP, before observing any flag changes. It does
not cover the order of updates during login. The stock portrait
and XP tooltip follow the rest area flag (0x20). Entering or leaving
rest emits PLAYER_UPDATE_RESTING without arguments. Build 12340
returns nil for GetTimeToWellRested. This avoids displaying a
fictitious wait of zero minutes.

[395](../Scripts/Verification/395-player-afk-dnd.json) changes the
status of a disposable character with an empty contact list. The
Friends panel stays open throughout /afk, /dnd and /dnd again.
The server owns each change. The visible unit's AFK and DND flags
are 0x02 and 0x04. A distant group member has a separate status
field with bits 0x40 and 0x80.

### Self-target resources and mounted poses

A unit can simultaneously be the local player and the selected
target. The controller compares a snapshot of health and power after
each object or power update and delivers each change to both aliases.
[389](../Scripts/Verification/389-spirit-guide-warsong.json) gives a
repeatable visual check on the two health bars at release and after
resurrection. The low health warning on release follows the original
Blizzard_CombatText threshold. The editor covers changing targets, maximum-only
changes and updates of the same value through two packet types.

The mounted aura selects a rider animation from its visual state
kit. [391](../Scripts/Verification/391-vehicle-passenger-eject.json)
uses a Chopper and swaps the rider roles. Compare both drivers with
the 484 clip. The editor checks the other faction's motorcycle, an
ordinary horse and a model missing this clip. The fallback for an
unavailable pose is 91. On summon, the upper body also plays the
brief casting gesture from visual kit 8569. Compare the seated pose
again after the gesture has finished.

### Stopping a cast with Escape

Escape uses the original menu handler during a spell. A modal
dialog can consume the key first. On a successful cancellation
SpellStopCasting returns the number 1. This keeps the selection
intact. Without an active action it returns one nil and sends no
cancel request, so ordinary targeting and menu behavior continues.

* [398](../Scripts/Verification/398-escape-cast.json) uses the press
  and release input path with Marshal Dughan selected. A priest casts
  Heal on themself. The first Escape closes a test dialog. The next
  interrupts Heal with a single 012F containing the counter and
  spell ID. One interruption reaches the bar, combat log and error
  display. A second Heal completes with the same target selected.
* [399](../Scripts/Verification/399-escape-channel.json) interrupts
  Evocation before its scheduled end using 013B. This checks the
  WowUnreal and AzerothCore channel contract. The exact behavior of
  Escape during an established channel in build 12340 remains
  unverified. [225](../Scripts/Verification/225-eyes-of-the-beast.json)
  exercises 0136 owner aura removal with a pet as mover. The verification
  now measures the camera against the standing hunter's eye height
  from M2 attachment 17 and the collision limits after control returns.
  During possession it still checks the moving pet. Both comparisons
  keep the 0.25 yard tolerance.
* [400](../Scripts/Verification/400-escape-auto-shot.json) uses a
  Darnassus training dummy. One 026D stops Auto Shot while keeping
  the dummy selected. A second Escape clears the target and a third
  opens the game menu. The dummy also exercises a 167 ms embedded
  Stand sequence with no bone keys. The runtime can select the
  reference pose for this loop when no keyed Stand is available.
  ReferenceStand checks the original model and its keyed hit reaction.

The client correlates the private failure (0130) and the two public
forms (0133 and 02A6) by caster, counter, spell and the last request
or start. A public zero can end a cast before its private reason
arrives. That later reason can add a missing error without ending the
cast again. A new request or start allows reuse of the same counter.
For a remote actor without a start or a known request, two identical
packets may represent separate actions. The client preserves those
repeated observations. The editor test CastFailureCorrelation covers
both orders and repeats. [88](../Scripts/Verification/88-spell-failure-packets.json)
checks the localized missing reagent message, combat log entry and a
direct interruption of Fireball.
Named spell rejections now retain the reason code and localization key
at normal log verbosity. The reagent case must still produce one
player message and one combat log entry. Generic errors, unknown results
and out-of-range reasons remain warnings. The editor sends 51 for
movement and 255 for an unknown result through the same controller.

### XP gain and the experience bar

`IsXPUserDisabled()` reads bit 25 of the local player's flags. It
returns no values before the local player exists and a boolean after
creation. A fresh snapshot, another player or a repeated flag does not
emit a toggle. A transition emits one argument-free `DISABLE_XP_GAIN`
or `ENABLE_XP_GAIN` after `PLAYER_FLAGS_CHANGED`. The cost comes from the
gossip option. The panel changes on the updated player field.

* [401](../Scripts/Verification/401-experience-lock.json) checks
  Behsten's two ten-gold choices, cancellation with the
  original menu still visible, the balance after each purchase and
  persistence at login. With Stormwind tracked, its
  reputation bar occupies the XP row at height 13 while locked. When
  XP resumes the height returns to 8. The level-six mage earns kill
  credit twice. Compare the enemy GUID in `PARTY_KILL` with the target
  saved before the fight. Both clients deselect the dead thug.
  Check the change to XP and 01D0 only during the fight because newly
  discovered areas can also grant XP. The driver funds the temporary
  character and moves it between the city and the fighting area.
* [402](../Scripts/Verification/402-experience-lock-low.json) uses an
  undead warrior at Slahtz, tracking Undercity. With 99,999 copper,
  accepting the confirmation gives the localized insufficient funds
  error and sends no 017C.
* [403](../Scripts/Verification/403-experience-bars-offline.json) starts
  with no range. TextStatusBar hides the empty bar. The stock XP bar's
  OnValueChanged returns immediately when hidden. As the range first
  becomes available, refresh the range and the stock reputation layout
  before dispatching the XP and rest updates. Check 90/400, the rested
  marker, unchanged and combined flags, both transitions and
  the tick after gaining a further point. The scenario never calls a
  bar update function to restore visibility. The editor case
  `Hud.ExperienceLock` also covers a zero numerator and the level cap.

### Fog over elevated terrain

[400](../Scripts/Verification/400-escape-auto-shot.json) observes the
Darnassus training dummy at about 1,330 yards above sea level. At
350 yards of view distance the original Light 219 gives a clear first
35 yards. The attached Horde banner and the selection ring are near
the camera. Previously both took on the horizon colour and buildings
vanished behind a solid wall of fog. Disabling height fog recovered them
but also removed the gradual haze on the distant buildings.

UE clamps the height of the fog observer and adds excess elevation to
the view ray. The client now moves the uniform fog layer vertically
when the eye moves more than half of the 65,536 cm allowance. The layer
has zero height falloff. The sky origin, view distance, zone colour and
density are unchanged. The diagnostic clamp distance is calculated from
component and camera transforms. It is not a GPU readback.

[404](../Scripts/Verification/404-fog-layer-waterline.json) raises only
the camera above Crystal Lake, moves it four yards higher and returns
to the same bank, then goes underwater and back. Verify the layer
moves to 1,400 yards, stays there at 1,404, returns to 59.15 on the
descent and preserves air and water fog. [175](../Scripts/Verification/175-serpent-lake-distance-fog.json)
checks the separate exponential range in Outland.

### Reporting lag from Help

The six labels on the Report Lag panel come from the original HelpFrame.
Constants.lua calls RegisterStaticConstants to populate STATIC_CONSTANTS.
The six values go from 1 for Loot to 6 for Spell. The 20-byte 0502
payload carries the zero-based category, map ID and the character's
three coordinates in yards. Use the current actor's feet when available.
The network position can lag behind, especially after a local move.

The public GMReportLag binding has no Lua results. A separate submission
result lets the Help buttons keep the panel open and show the localized
unavailable message offline. The stock success message means that the
client queued the report. AzerothCore does not send an acknowledgement.

* [405](../Scripts/Verification/405-report-lag.json) writes two rows to
  the realm's support database. **Use a disposable local realm only.**
  Cancelling must send no report. Submit Loot and Spell from the stock
  buttons, dismiss each message with Okay, and check one 0502 for each
  action. Before discarding the database, verify two lag_reports rows
  for the temporary character, types 0 and 5, map 1 and the character's
  position in Orgrimmar. Check ticket and survey counts separately.
* [384](../Scripts/Verification/384-help-offline.json) verifies the
  unavailable message, Escape handling, KB retry and return to Help.
  The editor test Hud.HelpLagReport checks all six categories, wire
  length, field order, a map change, stale network coordinates, invalid
  inputs, missing player and stopped or missing sockets.

## Profession windows, tools and enchanting

An opener now identifies a skill through SkillLineAbility. The frame uses its own rank, known trade spells and localized labels. Switching to another profession resets the selection, search and slot filter. Using the same profession again closes it. A recipe with an item target uses its skill's verb and the item cursor, even when the spell record also contains the ID of a scroll.

The reference for these checks is build 12340, particularly TradeSkillFrame, Spell_C_HaveSpellTokens and the stock TradeSkillFrame_SetSelection. A station or area describes a location. Its label stays white and the server decides whether the player is in range. The original interface counts crafts from consumable reagents. It colors each missing tool red and reports the first missing one before sending a cast. The native FontString now compares the source markup so changing a red requirement back to normal updates the screen even when the letters stay the same.

| Windows client check | Observed result |
| --- | --- |
| [Blacksmithing](../Scripts/Verification/406-blacksmithing.json) and [Cooking](../Scripts/Verification/407-cooking.json) | The realm refused 2663 far from an anvil and 2538 far from a fire. Copper Bracers and Charred Wolf Meat arrived at the corresponding Goldshire stations. |
| [Engineering](../Scripts/Verification/408-engineering.json) | With just the hammer the error named the missing spanner. Two separate tools and one Gnomish Army Knife each produced a Copper Modulator. |
| [Jewelcrafting](../Scripts/Verification/409-jewelcrafting.json) | The exact kit 20815 changed color without reopening the frame. Two of four Bronze Bars became one Bronze Setting. The kit remained in the bag. |
| [Enchanting](../Scripts/Verification/410-enchanting.json) | Escape, closing the window and making a rod cancelled the targeting cursor. The realm refused a belt. Applying 7418 to the bracers wrote enchant 41, consumed one dust and produced no scroll. Cancelling replacement preserved both the enchant and the remaining dust. |
| [Switching professions](../Scripts/Verification/411-profession-switch.json) | A smith at 75 selected Wrist from the slot menu, searched for Bracers and switched to Cooking at 36 and back. The stock panel restored the learned recipes and closed on the next use. |
| [First Aid](../Scripts/Verification/192-first-aid-single-and-batch.json) and [tooltips](../Scripts/Verification/256-recipe-tooltips.json) | One bandage followed by a batch of three each received a server item notification. The output and reagent tooltips retained their own quantities. |

The editor checks include WowUnreal.Hud.ProfessionTools, FirstAid, ProfessionTooltips and StockInlineLabels. The client scenarios use temporary characters on a disposable realm. See [profession links](#profession-links-in-chat) for read-only lists. Separate checks remain for uncommon recipes, vellum and additional locales.

## Exit Game and Logout

In the world, Exit Game and Logout remember different destinations and both
request logout with an empty 004B. Only the first pending request takes effect.
The server decides whether to wait. A delayed 004C triggers the original
`PLAYER_QUITING` or `PLAYER_CAMPING` event. UIParent opens the corresponding
20-second StaticPopup. The spelling of `PLAYER_QUITING` matches build 12340.

The window can call `CancelLogout()` through more than one handler. The client
sends one 004E, waits for 004F and keeps the character in the world. Completion
can win a race against cancellation. An immediate reply skips the dialog.
On 004D the client either asks for the character list on the same connection
or closes the process. Exit Now uses `ForceQuit()` without sending a second
request or a cancellation.

The following routes use the game menu on disposable characters. The timer
cases need an ordinary account outside a rest area.

- [Cancel](../Scripts/Verification/420-quit-cancel.json) and
  [Escape](../Scripts/Verification/421-quit-escape.json) stay in the world past
  the original deadline, then use a separate Logout.
- [Exit Now](../Scripts/Verification/422-quit-now.json),
  [full timer](../Scripts/Verification/423-quit-timer.json) and
  [immediate exit](../Scripts/Verification/424-quit-instant.json) set
  `qaExpectedNaturalExit`. The probe saves the completed steps without asking
  the engine to exit. The runner checks the actual process result, action,
  timing, packet order, server reply, log closure and character cleanup.
- [Logout](../Scripts/Verification/425-logout-timer.json) waits for
  `PLAYER_LEAVING_WORLD`, a new roster and the rendered character screen.
- `WowUnreal.Hud.LogoutLifecycle` checks the stock Lua popup handlers,
  malformed replies, rejection, duplicate clicks, expiry and cancellation
  races. `WowUnreal.Network.WorldSocketRecovery` covers the same-socket
  character list and incomplete packets.

## Depth in persistent spell effects

The emitter uses an opaque parent only for a fully opaque, depth-tested M2
pass with depth writes enabled. The material returns to the alpha path when
the sampled model alpha fades. Neighboring translucent and additive passes,
particles and ribbons keep their own materials. See the
[alpha-key measurement](#hand-of-protection-cutout) for masked effects.

[426](../Scripts/Verification/426-banner-depth.json) looks at the Horde banner
on the training dummy in Darnassus. With a fixed camera it samples scene depth
for the effect alone, the full scene and the scene without that effect. At
least 12 pixels must agree with the foreground effect within 3 cm and place it
at least 12 cm in front of actual background geometry. The two measured
views had 2,876 and 2,199 matching pixels at 480 by 338.

[427](../Scripts/Verification/427-ice-block-alpha.json) samples the same Ice
Block model over multiple frames, checks both additive sections, then cancels
the aura from the buff button. The editor test
`WowUnreal.Gameplay.PersistentSpellDepth` also covers a fading opaque pass
and the depth-test and depth-write flags.

### Hand of Protection cutout

[437](../Scripts/Verification/437-hand-of-protection-cutout.json) casts
spell 1022 from the action bar, checks the server aura and measures the
depth of BlessingofProtection_Base.m2 in front of the ground. Cancel via
the buff icon, wait for the removal and compare the three game frames.

The solid cutout uses a texture alpha threshold of 224/255. The translucent
pass keeps the same holes and scales the remaining coverage by the
animated alpha. The editor checks the six model batches and samples the
actual GPU parents with texture bytes 223, 224, 225 and 255 against a
separate opaque reference. This tests coverage and color. The translucent
fade does not write the original model's depth, and the original no-fog
flag and adjacent opaque passes still need separate comparisons.

## GM ticket surveys

A resolved response sends one empty 04F0. A 04F1 reply with the value 1
publishes `GMSURVEY_DISPLAY`. Opening the invitation loads the stock
Blizzard_GMSurveyUI AddOn on demand. A zero value closes the ticket without
opening a survey. A refresh of the Help panel may
send 0211 and receive the same 04EF again. The replay has to match the
original response and must not create another survey. The survey remains separate from the closed ticket while
0218 and the empty 0212 arrive. The visible invitation belongs to one
revision. Hiding the panel temporarily leaves the invitation available.
Cancel and X retire it. A withdrawal by the realm clears a stale panel.

GMSurveyCurrentSurvey, GMSurveySurveys, GMSurveyQuestions and GMSurveyAnswers
supply the survey, question IDs, prompts and ranks. The current enUS client
uses survey 9 and questions 35 through 41. The Lua API takes one-based
question and answer indices. The wire uses question IDs and zero-based
radio button ranks. Unanswered questions keep rank 0. Submission writes one
032A with a zero question terminator when fewer than ten questions are
present. There is no separate reply to this packet.

[Submit](../Scripts/Verification/429-ticket-survey-submit.json),
[Cancel](../Scripts/Verification/430-ticket-survey-cancel.json) and
[no invitation](../Scripts/Verification/431-ticket-no-survey.json) require
a disposable, loopback-only realm. The operator or isolated test driver
must first identify the one open ticket by the temporary character, GUID
and exact test marker. Resolve only that ticket through the local QA console
using the response marker from the scenario. The ordinary packet runner
alone cannot provide the operator response or verify persistence.

Check the offer byte in the audit log. Verify the closed ticket and
`gm_survey` and `gm_subsurvey` rows before removing the temporary character.
Submit must store ranks 11 and 2, then five zeros, with the exact UTF-8
comment. Cancel and no invitation must leave both counts unchanged.
`WowUnreal.Hud.GMSurvey` also covers duplicate submission, malformed
responses, a temporarily hidden form and a withdrawal.

### Character database prerequisite

Some Playerbot databases have an additional required `gm_survey.maxMMR`
column with no default. The stock survey insert omits this arena field.
MySQL error 1364 then rolls back both the survey and the answers even
though the client has sent 032A and displayed the normal confirmation.
Check the character database schema and server log if this occurs.
The companion character database update `rev_1798653755631725100.sql`
sets a default of zero only when this column is present, required and has
no default. It leaves existing data intact. The survey protocol itself
has no arena field.

## Incoming trade while browsing auctions

[428](../Scripts/Verification/428-auction-incoming-trade.json) uses the
auction house and a second temporary account. With trade blocking off
and the sender outside the ignore list, the recipient replies 0118 and
keeps browsing. Only the sender sees a busy notification. Closing the
auction house lets the next proposal use 0117. The Cancel button closes
the empty trade with one 011C. The network peer observes all three states.

`WowUnreal.Network.TradeProposalReplies` also checks the busy response
during loss of control and for a dead or ghost sender, plus ignore-list
precedence and late open-window packets.

### Camera inside a remote player

Compare [the aligned mage](../Scripts/Verification/438-camera-player-aligned.json)
with [the offset mage](../Scripts/Verification/439-camera-player-offset.json).
Keep the same camera pose in the auction hall. A second character stands
four yards behind the player and moves three yards sideways between runs.
The local view omits a remote character's body and equipment when the eye
or the center of the near plane is inside its oriented selection box.
Other views keep the mesh. The cursor skips only that box after checking
the current pose and attachment again.

Compare the actual viewport before the second player joins, while hovering
Auctioneer Jaxon, during the auction and after departure. The raw depth
snapshot includes the obstructing mesh. A separate diagnostic capture
applies the local exclusion. The two captures help explain the viewport
images. The native left click selects Jaxon. A separate interaction
opens the auction window, where the second player's trade request gets
a busy response. Closing the auction permits the next request.

The editor also covers a wall, a second collider on the same actor,
equipment replacement and a player moving or attaching to another
actor between the view update and a cursor trace. The live comparison
uses one unmounted obstruction. It does not cover stacked players,
passengers, or a right-click to open the auction.

## Chat language selection and comprehension

The original chat menu reads the default language from the character's
race and lists available languages in Languages.dbc order. Learning a
language, gaining or losing comprehension and switching characters can
change the list. Losing the local player clears its cached list silently.
The next available list triggers `LANGUAGE_LIST_CHANGED`. The client
resolves language names for `SendChatMessage` and also accepts numeric
language IDs.

The receiver checks learned language spells, the applicable race and
class rows, skill ranks, bonuses and comprehension auras. Full
comprehension preserves the text and hyperlinks. With less than full
skill the client removes markup, then selects words from LanguageWords.dbc
before delivering the message to Lua. Universal messages and AddOn
traffic bypass substitution. While the language data loads the original
message remains intact.

Use temporary characters and the enUS data from build 12340.

- [Dwarf hunter](../Scripts/Verification/432-dwarf-chat-language.json) and
  [Forsaken warrior](../Scripts/Verification/433-forsaken-chat-language.json)
  choose Dwarvish and Gutterspeak respectively in the stock submenu.
  Each then switches back to Common or Orcish. Check the two outgoing
  0095 messages and the languages of both echoes. Only the non-default
  language gets a bracketed prefix.
- [One item link in two languages](../Scripts/Verification/434-foreign-chat-links.json)
  uses one human listener and one dwarf sender. Use an isolated fixture that sets
  the secondary character to race 3 and class 3 before creation. The
  generic secondary character is a human mage and cannot run this case.
  Cross-faction chat must be off. The sender says the same line in Dwarvish and Common. Both
  incoming packets contain the original item link, with language IDs 6
  and 7 respectively. The listener sees `Mitta Mitta Frean GA` followed
  by one space for the first line. Only the second link can open the
  Linen Cloth tooltip for item 2589.
- `WowUnreal.UI.ChatLanguagePackets` also exercises an Orc, learned and
  unlearned speech, partial skill, name and ID arguments, malformed
  markup, a multibyte boundary, the GM flag and an aura change.

### Menu captions and shortcut columns

A button caption without an explicit point follows the left, right or
center alignment of the normal font. Apply that font even on buttons
without textures before the menu measures the label. Changing the state
can change the text color without moving the label. The right-aligned
shortcut remains independent. Check Battleground and Macro in the two
language menu captures. `WowUnreal.Hud.ButtonCaptionAnchors` also covers
an explicit point in XML and moving a caption from Lua.

### Item links before the template arrives

In the two-player chat check the first click on Linen Cloth sends 0056.
The open tooltip needs the 0058 result even if the pointer never moves.
Keep the original item fields while waiting and rebuild the visible
tooltip once from the received template. The title must say Linen Cloth
and the returned link must retain its level 10 field. Changing the
tooltip to a different item cancels the pending refresh. The editor
checks also add an extra line after the refresh and verify that the
client does not rebuild the tooltip again.

## Profession links in chat

The profession window and the second result of `GetSpellLink` share
a link for eligible skill lines. The bit positions follow the first
contiguous block in SkillLineAbility.dbc, including duplicate spell IDs
for different classes. The link encodes six entries per character,
starting at the low bit. For First Aid the opening ability and Linen
Bandage produce `FAAAAA` for a mage. The opener and Heavy Linen Bandage
produce `JAAAAA` for a mage and `BAAAIA` for a death knight.

Opening the link displays a read-only list. The recipes and rank come
from the link. Materials and tools come from the viewer's inventory.
The owner name can arrive later. Even a link to the current player
cannot start a craft or resume a series. Opening the learned profession
again restores the local list. Filters persist within one profession.

[First Aid links](../Scripts/Verification/435-profession-links.json)
uses two temporary mages. The first inserts a link with the stock button
and whispers it to the second. The second whispers a controlled Heavy
Linen Bandage list with its own GUID. Check that the received link opens
the other list, hides both craft buttons and sends no 012E on an explicit
`DoTradeSkill`. Reopen the local list and make one Linen Bandage. One
012E and a 0166 must accompany the change from four pieces of Linen Cloth
to three and from zero bandages to one.

`WowUnreal.Hud.ProfessionLinks` also checks malformed payloads, different
class rows, the player's own link, a delayed name and a replacement spell
set of the same size.

The link button uses the active chat edit box. An ordinary FrameXML button
can receive a mouse press through the game viewport. Keep the active chat
editor focused across that press so the click script can insert the link.
An explicit request to clear focus or transfer it to another field takes
precedence. [Active chat focus](../Scripts/Verification/436-active-chat-focus.json)
checks an ordinary click, insertion in the middle of a draft, the new caret
position and a transfer to a different edit box. Run this case in the
offline HUD with native mouse input.

## Linking items and spells from a quest dialog

The quest giver and the journal each have a separate set of rewards.
`GetQuestItemLink` uses the active dialog and a one-based row within
`required`, `reward` or `choice`. `GetQuestSpellLink` uses the display
spell. The Slate cards call the original modified-click handlers and keep
keyboard focus in the current editor between mouse press and release.
The editor tests run the original QuestInfo and QuestFrameTemplates
scripts and cover an uncached item, Control-click and a different journal
selection. If an item template arrives late, refresh only the same
still-visible preview. Switching to another item cancels the pending
update.

In each of the following checks, the chat editor has focus before and
after Shift-click. Compare the entire link including color, display name
and player level for items. Linking sends no chat message. Use the normal
button to finish the quest on a disposable character.

* [Wolves Across the Border](../Scripts/Verification/440-quest-link-choices.json)
  links the required Diseased Wolf Pelt (50432). Select the shoes with a
  normal click and link the Wolfskin Bracers (6070). Check the first
  choice stays selected through turn-in and the character receives the shoes.
* [Report to Goldshire](../Scripts/Verification/441-quest-link-reward.json)
  links Pikeman Shield (6078) from the fixed reward card.
* [Redemption](../Scripts/Verification/442-quest-link-spell.json) links
  the visible spell 7328. The teaching cast 7329 stays internal.
  Check the character learns 7328 on turn-in.

### Quest offers and changing requirements

[The Tranquillien poster](../Scripts/Verification/443-wanted-recommended-group.json)
opens a menu without setting a target. Select Wanted on the parchment.
Check **Suggested Players [3]** below the objectives and compare it with
the stock journal after accepting. The recommendation comes from the
offer's suggested group field. Party membership has no effect on it.
[Down the Dead Scar](../Scripts/Verification/444-solo-quest-offer.json)
shows no recommendation on either page. The first Decline leaves the
journal unchanged. Reopen the offer and accept it explicitly.

The three item counters and `GetQuestItemInfo` refer to the current
dialog. Keep choice, guaranteed and required slots separate. In 440,
compare the required eight pelts with the two single-item choices and
check both choices before linking the second. In 441, sample the shield
during the template request and after the reply. Its display icon and
count are available before its name and quality. Closing the window
clears the counts and makes cached rewards inaccessible to these calls.

[Poor Old Blanchy at the level cap](../Scripts/Verification/446-quest-level-cap.json)
checks the offer, reward and receipt against the character's balance.
Use the private maximum level from the realm. Keep the packet's XP when
the maximum is still unknown. At the cap omit the experience row on
both pages and retain the server's coin amount.

[Changing stacks](../Scripts/Verification/447-quest-stack-changes.json)
keeps the same request open at eight, seven and eight oats. The server
must allow completion and all required quantities must still be present.
The Slate button, `IsQuestCompletable` and outgoing request share this
check. Only the final Continue sends 018C. The Editor test also clicks
before Slate refreshes, moves a stack into a visible bank slot, checks
an equipped item and exercises a server refusal.

### Quest menus and paid options

The two quest lists and the gossip window expose 19 more stock Lua functions.
They use the same rows, greeting, item requirements and selection path as the
visible dialog. AzerothCore can send icon 4 for both stages of an accepted
quest. Check the journal state before displaying a gold question mark. The
quest template also retains both required faction IDs and the player kill
count, so these rows cannot be mistaken for quests without objectives.

Windows checks 448–450 compare Wanted poster 181147 at levels 27 and 28 and
the blue daily marker on 11945. The low-level label appears only at 28.
Checks 452 and 453 exercise both the quest list and the combined gossip
menu. Rathiel still requires the two heads. Utaik's question mark changes
from gray to gold when the last objective is met.

Check 454 starts with a balance below Behsten's fee, then cancels and
confirms the paid choice. Only explicit confirmation with enough money
sends the selection. The server charged 100,000 copper once. Choosing a
gossip option retires the old menu. A repeated quest request can be tried
manually after two seconds or a matching rejection. Check 54 covers binding
at the inn, the merchant and reopening the conversation in Goldshire.

### Empty recipe searches and profession links

Check 451 searches both personal and linked Blacksmithing lists for Copper
Bar, then filters Copper Bracers by required character level 2. Their item
level is 7. Linen Cloth finds Rough Weightstone through its second
reagent. Silverleaf clears the details and clearing the search restores
the selection. The stock selection handler
compares the maximum output even for index zero. Build 12340 returns a pair
of ones for this case and for a header.

Check 410 uses a regular click followed by Shift-click on the large icon.
Enchant Bracer - Minor Health inserts an enchant link without starting a
cast. A cached Runed Copper Rod links to the product. A pending template
can yield an enchant link until the item reply arrives. Checks 191–193
wait for the actual First Aid product and cover a trainer, a batch and
another login. The Development input probe keeps a simulated modifier
held across changes of viewport focus until its explicit key-up. Check
440 repeats the item links with an open chat editor on the reward panel.

### Quest pages and trainer portraits

The live page supplies `GetTitleText`, `GetQuestText`, `GetObjectiveText`,
`GetProgressText`, `GetRewardText` and `GetQuestBackgroundMaterial`.
Reading before opening or after closing returns empty text and nil
material. Progress and reward text belong to separate pages. Scenario
440 checks both while linking the required item and an optional reward.
The player still receives the selected shoes.

For a questgiver object the material comes from field 2 of its template.
The Un'Goro board 174682 uses row 5 of PageTextMaterial. Scenario 457
shows the four Bronze textures and gold headings for quest 4501. All
four textures must load together. The Westfall Deed in scenario 107
uses the normal parchment. Both tests read the active text from Lua.

After gossip closes, `npc` can still refer to the current trainer.
Scenario 191 checks Michelle Belle on both visits, including a visit
with the target cleared. The name, portrait request and rendered
portrait identify the trainer. The First Aid panel then shows the
player's own portrait. The editor also checks switching trainers and
closing the panel.

### Forgetting an enchantment

Scenario 458 applies Minor Health to Armor Vellum and creates scroll
38679. Forgetting another formula keeps the current target cursor.
Removing 7418 from the spellbook clears that cursor. No cast request
(`012E`) follows the attempted use. The owned scroll remains usable
through `00AB` and applies enchantment 41 to the bracers. The editor
also checks a replacement spell, a full spellbook update and the
enchanting service slot in trade. This guards against submitting
a spell the player no longer knows.

### Quest decisions and the name above the page

Checks 457, 449 and 107 read the painted source caption independently
of the title in the page body. The headers are Beware of Pterrordax,
Wanted Poster and Westfall Deed. `UnitName("questnpc")` and
`UnitGUID("questnpc")` refer to the current source, including items
and questgiver objects. Those objects keep the book icon. Closing
the panel clears the token. A party member sending a shared quest
supplies the name for that offer only.

The active page now serves `QuestFlagsPVP`, `QuestGetAutoAccept`,
`AcceptQuest`, `CompleteQuest`, `GetQuestReward`, `CloseQuest`,
`DeclineQuest` and `QuestChooseRewardError`. A submitted decision
cannot be repeated from the same page. Checks 460–462 cover the fee,
PvP warning and choice of reward.

- Contributin' To The Cause charges ten gold once. Cancel, Escape
  and a target change all keep the money. Lua can open the warning
  and the confirmation button gives consent.
- Blackriver Brawl adds one entry to the journal after the player
  confirms. Check 464 verifies an automatically accepted quest in
  Northshire. An early call during the text reveal and another after
  closing produce no duplicate acceptance.
- At Eagan, three calls on the progress page send a single request
  for the reward offer. An invalid choice leaves the offer open.
  A valid choice delivers one pair of shoes. The editor checks the
  three-second manual retry boundary, a stale page and a disconnected
  session. Check 478 exercises a missing reply.

Check 465 selects Utaik's daily quest from his menu. Declining the
offer through Lua or the button returns to the same NPC's menu with
one request each. Closing the third offer dismisses the window
locally. Check 466 declines a poster offer without using the object
again. The page and the giver determine whether to request a fresh
menu. See [cancelling a quest page](#cancelling-a-quest-page).

### When a single NPC service opens directly

The stock GossipFrame checks the number of quests and choices, the option
type and `ForceGossip()`. The native dialog now reads the same bit
(`0x08000000` in the creature type flags). With a known template, a
nonempty greeting and a single free service, one right click can open
a merchant, trainer, taxi map, arena panel or a separate confirmation.
The native handler uses the existing submission path and menu revision.
The first and second visits to Beka Zipwhistle in
[472](../Scripts/Verification/472-arena-single-service.json) each send
one 017C. Only the first needs a text request.

A manual dialog stays open for quest rows, multiple options, conversation,
a forced menu, money or confirmation text. Coded options remain disabled.
The client will also leave the choice to the player when the creature
flags are missing, the answer takes more than five seconds, or overlapping
requests to the same NPC make a response ambiguous. A late reply from
a different speaker cannot select an option on the current speaker's
behalf. A new menu returned by a choice gets no automatic selection.
These safeguards limit the cases in which the native dialog submits a
choice without a click. Ordinary gossip still uses the native panel.

The row texture follows the same option type returned to Lua. The local
enUS files have separate textures for types 1 through 9. There is no
`AuctioneerGossipIcon` in this archive set, so that row uses the
conversation icon.

### Cancelling a quest page

The footer of an offer, progress page or reward page calls the same
decline action as Lua. The same applies to Cancel and Escape in a quest
confirmation. An NPC with the gossip flag takes precedence over the page's
auto-launch field. The handler addresses the giver of the current page,
even when the page arrived without a preceding menu. A quest-only NPC
uses 0184 for a page with close-on-cancel cleared. A questgiver object
can re-enter its normal world interaction. Automatically launched pages
from either of these latter sources close locally. Item and shared offers
keep their separate handling. The close button and `CloseQuest()` only
dismiss the window or answer a pending share.

- [444](../Scripts/Verification/444-solo-quest-offer.json) receives
  Rathiel's offer directly and declines it without a second hello.
  [481](../Scripts/Verification/481-rathiel-decline-progress.json)
  cancels progress at the same NPC. Two Lua calls produce one 0184 and
  one 0185 with the original active and available rows.
- [479](../Scripts/Verification/479-utaik-cancel-progress.json) and
  [480](../Scripts/Verification/480-utaik-cancel-reward.json) return to
  Utaik's conversation before and after collecting the eight supplies.
  The active row retains its completion state. Neither case claims a
  reward. Checks 393 and 460 also return to Artie's menu after cancelling
  the ten-gold confirmation with the mouse or Escape.
- [478](../Scripts/Verification/478-quest-reward-request-retry.json)
  sends Continue outside Deputy Willem's interaction distance. The server
  sends no reward page. The button disables for three seconds and a Lua
  retry during that interval sends nothing. Walking back and clicking
  Continue again sends the second 018C, receives 018D and presents five
  choices. Declining preserves all eight bandanas.

## Remaining compatibility work

Stock notifications now honor their XML font, alignment, display time and
fading; scrolling chat preserves its history. Character stats initialize from
the selected server identity before player-object fields arrive. See
[message frames and bootstrap identity](MessageFrames.md).

Replacement matchmaking cancellation is fixed in the paired server fork:
it preserves the ongoing dungeon and selected random dungeon. See
[dungeon finder](DungeonFinder.md).

Full WoW UI compatibility is **not complete**. In particular:

- Specialized legacy frame/region methods and broader addon compatibility. Visible panels and
  readable category lists do not establish complete visual parity.
- Uncovered macro condition variants and additional combat event families.
  Cast sequences and acknowledged random actions are implemented. See
  [macro support](Macros.md) and [combat-log support](CombatLog.md).
- Legacy options without an engine-side implementation; persisting a CVar
  does not imply that its associated rendering or gameplay feature exists.

Some unimplemented panels still log missing Lua APIs at bootstrap. They must
not be advertised as working features or replaced by fabricated game data.

The original Wrath nonvisual animation countdown now initializes and completes
before and after `ReloadUI`; XML comments no longer create invalid animations.
See [UI animations](UiAnimations.md) for the verified API subset.

Stock video sliders now retain their XML orientation and full numeric ranges.
Shadow quality and fullscreen glow reach the renderer, and valid effect
defaults avoid false changes when opening the panel. Apply, Cancel, Defaults
and ReloadUI were exercised through the original window. See
[video controls](RenderSettings.md) for the remaining backend limitations.

Character spell bonuses and mana regeneration now read authoritative server
fields, and changed stat groups refresh the open character window. The legacy
cast overlay is hidden when the stock CastingBarFrame exists. See
[combat interface](CombatInterface.md) for authoritative values and the verified cancellation/completion contract.
Cast IDs reach the original FrameXML, complementary failure packets produce one
notification, and the stock red/green hold and fade follow the server result.

Animated portrait cameras follow the head bone while retaining their original
M2 view and field of view; casting no longer moves the player face below the
portrait circle. See [unit portraits](Portraits.md).

Original modified-click assignments now apply to actual casting and input,
including sided modifiers and mouse restrictions. The original Controls/Combat
dropdowns save/cancel changes, and preferences survive ReloadUI. Runtime hotkeys
retain unmodified actions unless a specific chord is assigned or unbound.
Single-line editor insertion and selection support real Shift-item links. See
[modified clicks](ModifiedClicks.md). Rich input displays link labels and supports
atomic link editing. Item hyperlinks use exact protocol colours and field counts
instead of the previous rounded RGB values and extra field; see
[chat editing](ChatEditor.md). ReloadUI now retains the session's focus identity
before FrameXML loads, rebuilding its original unit frame and retaining actual
focus-cast routing; see [focus reload](FocusReload.md).

Editor cursor/selection APIs now use UTF-8 byte positions for single-line, chat
and multiline inputs. GetUTF8CursorPosition and strlenutf8 count code points,
and compiled XML text-change handlers retain the named userInput flag. Original
whisper autocompletion and Cyrillic editing in chat, macro bodies and macro
names are verified through rendered native input; see [editor offsets](EditorOffsets.md).

Native hotkeys resolve the original modifier chord before dispatching discrete
actions, including side mouse buttons and wheel ticks. Key release retains the
action selected on press, even after focus, modifiers or assignments change;
multiple movement aliases cannot release each other. Text capture suppresses
new keyboard actions, and focus loss flushes held input. The
`WowUnreal.Input.NativeKeyBindings` regression includes actual key 2 dispatch
through warrior stance slot 73 into a Heroic Strike cast packet. This verifies
the outbound request, not server acceptance. The disconnected rendered route
`44-keybinds-facing-offline.json` covers the stock binding editor and native keys.
