# Movement and near teleports

The 12340 near-teleport request uses MSG_MOVE_TELEPORT_ACK (0x0C7): packed
mover GUID, server order counter, then MovementInfo. Its reply contains the
packed GUID, unchanged order counter and timestamp. Only the local mover can
produce an acknowledgement. MSG_MOVE_TELEPORT (0x0C5) is an observer movement
notification and does not produce that reply. The obsolete 0x2F0 pet opcode
has no teleport handler.

MovementInfo parsing validates the entire payload before changing entity
state, including transport/interpolation, pitch, fall/jump and spline elevation.
It rejects truncated or non-finite data and retains separately received movement
speeds. A near teleport updates the shared network position and local actor;
the capsule is placed above the supplied feet coordinates, residual velocity is
cleared and camera pitch is retained. Login and movement use inverse facing
conversions so the first heartbeat does not reverse the server's orientation.

Tests cover optional fields, every truncated prefix, invalid coordinates,
observer notifications, packed acknowledgements and facing round trips. Native
verification sends two real server teleports, checks actor feet and shared
network coordinates, captures both results and exits. The root round-trip
wrapper snapshots and restores the exact original position/facing/zone after
logout, while verifying that health, inventory and money are unchanged.

Reverse input preserves character facing, uses the server's RunBackSpeed,
and selects the original Walkbackwards clip (13). Releasing input restores
the current forward speed. A stationary landing keeps JumpEnd (39), but
moving immediately resumes the appropriate ground animation instead of
sliding in the landing pose. Ordinary weapon one-shots are not interrupted
by this landing-specific transition. `WowUnreal.Animation.RuntimePlayback`
and `Scripts/Verification/39-backpedal-and-landing.json` cover these paths.

World mouse selection and right-click interaction complete on release. A
pointer drag, camera rotation with a captured pointer, or two-button movement
does not also select, clear, or interact. UI clicks remain consumed by the UI.
An empty right click preserves the target and does not interact with it.
An ordinary empty left click clears the target only when deselectOnClick is
enabled (the original default is 1); disabling it provides sticky targeting.
The pressed unit is revalidated on release in case it despawned. The
MouseClickRetainsTarget and MouseSelectionRespectsOcclusion world tests cover
these rules and existing world occlusion.

Stationary NPCs follow their authoritative UNIT_FIELD_TARGET visually, including
when the target moves without a new NPC movement packet. This matches the
original target-facing path without rewriting the server movement orientation.
Active splines, players, dead/stunned/turn-locked units and restricted casts retain
their movement facing. Spline completion and stop packets clear stale horizontal
movement flags. `WowUnreal.Npc.StationaryTargetFacing` covers target field updates,
spline stops, target removal and the restrictions; the disconnected rendered
route `44-keybinds-facing-offline.json` also checks target tracking and removal.

Local server-driven movement (including SelfBot) consumes the same world-space
`SMSG_MONSTER_MOVE` route as remote units. The local pawn follows its feet
coordinates and facing, keeps the camera's relative orbit, pitch and zoom, and
uses spline speed for locomotion animation. Character movement simulation,
manual movement input and position heartbeats are suspended while a route is
active. Each rendered position also refreshes the position used by speed-order
acknowledgements. Explicit stop packets apply their position immediately; natural
arrival applies the endpoint and final facing. Both restore manual movement with
the outgoing position baseline set to the server pose.

`WowUnreal.Network.LocalMonsterMove` and `WowUnreal.Player.SelfBotMovement`
cover packet validation, start/stop ordering, speed acknowledgements, the pawn,
camera and the return to manual control. Rendered verification routes
`66-selfbot-local-movement.json` and `67-selfbot-live-movement.json` cover packet
replay and a real SelfBot session on a disposable QA character, respectively.

## Directional movement packets

Forward and backward each send their own start opcode, and releasing the
longitudinal input sends `MSG_MOVE_STOP`. Left and right strafe have separate
start opcodes and share `MSG_MOVE_STOP_STRAFE`. The direction edges carry the
movement flags for that step. A switchover sends the new start opcode, and each
axis can stop while the other remains active. Heartbeats continue to report
position while a key is held. [Original movement event dispatch](../../wowdecomp/WoW/Source/Object/Movement.cpp#L4788)

`WowUnreal.Traversal.LocalMovementTransitions` covers direction changes and
their ordering alongside swim, jump and land transitions. The live
[`82-ground-movement-packets.json`](../Scripts/Verification/82-ground-movement-packets.json)
route verified backward, forward, strafe, jumps and held-input heartbeats.
A second connected client received the backward start and stop from the server.

## Flight permission

`SMSG_MOVE_SET_CAN_FLY` (0x0343) and `SMSG_MOVE_UNSET_CAN_FLY` (0x0344) for the
local player both receive `CMSG_MOVE_SET_CAN_FLY_ACK` (0x0345). The ACK contains
the packed mover GUID, the echoed order counter, the current MovementInfo and a
trailing float32 of 1.0 for grant or 0.0 for revoke. Space starts flight after
the grant. An airborne revoke clears flight and ascent flags, starts falling and
removes the permission before the ACK. A grounded revoke retains ground movement.
[AzerothCore order](../../azerothcore-wotlk/src/server/game/Entities/Unit/Unit.cpp#L16267) ·
[AzerothCore ACK receiver](../../azerothcore-wotlk/src/server/game/Handlers/MiscHandler.cpp#L1496) ·
[Original flight events](../../wowdecomp/WoW/Source/Object/Movement.cpp#L5087) ·
[Original ACK serialization](../../wowdecomp/WoW/Source/Object/ObjectClient/Unit_C.cpp#L11004)

`WowUnreal.Network.LocalFlightPermission` verifies the byte layout, the
grounded and airborne replies, and the handling of malformed or foreign orders.
[`83-flight-permission-packets.json`](../Scripts/Verification/83-flight-permission-packets.json)
verified the cold-login revoke, a server grant, takeoff, an airborne server
revoke, descent and a normal jump after landing.
[`83-flight-mount-aura-packets.json`](../Scripts/Verification/83-flight-mount-aura-packets.json)
verified takeoff after applying the Golden Gryphon aura to a temporary character
in Shattrath. Canceling the buff through `CancelUnitBuff` caused a server
revoke, a fall and the return to a normal jump. With
`-WowPacketAudit`, the socket log records the GUID and counter on both sides
and the serialized flags, Z and apply value on each ACK.

On build `64E2E1EA7F4C`, the mount display field creates the Golden Gryphon
(17697). The rider attaches to M2 attachment 0 in mounted pose 91. The model
plays its airborne animation (41) on takeoff. Canceling the aura cleared the
display and restored the rider to the character actor. During the same run
the client acknowledged the airborne revoke with order counter 8 and the
falling flag, landed and jumped normally.
[Mounted rider](../../../logs/wowunreal-packet-audit/phase4/p4-collision-release6/initial/00-gryphon-mounted-ground.png) ·
[Dismounted rider](../../../logs/wowunreal-packet-audit/phase4/p4-collision-release6/initial/02-after-dismount.png) ·
[Original mount presentation](../../wowdecomp/WoW/Source/Object/ObjectClient/Unit_C.cpp#L21363)

Two wider views on this executable revealed that the mount and rider tilted
sideways during vertical ascent. The network acknowledgements, seat and model
were present. On `A15EA84457AF`, 0.758 s into uninterrupted upward flight,
the mount and pawn both measured 1.000 on the world up axis. The animated
seat and the rider measured 0.9928.
[Airborne side view on 64E2](../../../logs/wowunreal-packet-audit/phase4/p4-collision-elevated6/initial/01b-mounted-flight-side.png)
· [Upright ascent on A15E](../../../logs/wowunreal-packet-audit/phase4/p4-collision-release7/initial/mount-flight-orientation.json)

On `F60D245374EB`, the mount mesh faces the same direction as its rider.
Holding W and Space together pitched the gryphon up 45 degrees. S and Space
pitched it down 45 degrees. Both signs reversed on descent, and strafing
while gaining height held the model level. The capsule remained upright in all
five cases. [Measured pitch and heading](../../../logs/wowunreal-packet-audit/phase4/p4-collision-release8/initial/directional-flight-pitch.json)
· [Rider in vertical flight](../../../logs/wowunreal-packet-audit/phase4/p4-collision-release8/initial/01a-upright-during-ascent.png)

A companion uses separate spline messages. On `64E2E1EA7F4C` the summoned
Gryphon Hatchling received 0x0422, 0x04D3, 0x0423 and 0x04D4 in order. Its
state lacked CAN_FLY, so the flight request correctly left FLYING clear. The
two gravity orders changed its gravity flag. The client only acknowledged the
separate player flight order. [Companion states](../../../logs/wowunreal-packet-audit/phase4/p4-gravity-release6/initial/spline-flight-fields.json)

## Flight pitch on the wire

On `F60D245374EB`, looking up and down while hovering produced no
`MSG_MOVE_SET_PITCH` on either connection. Repeating that mouse input on
`9B16C8039E87` captured +0.49087 and −0.65450 radians on both connections.
After releasing the right mouse button, pressing W sent the retained value.
The first movement raised Z from 10.602 to 18.310 yards. The second lowered Z
to 8.320 yards. In both cases the observer received the same start and stop
positions, with both dedicated vertical-input flags clear.
[Earlier trace](../../../logs/wowunreal-packet-audit/phase4/p4-flightlook-baseline8/initial/packets.tsv) ·
[Mouse-look and altitude on both connections](../../../logs/wowunreal-packet-audit/phase4/p4-flightlook-release9/initial/flight-mouse-look-wire.json)

In the same session Space sent `MSG_MOVE_START_ASCEND` (0x0359), X sent
`MSG_MOVE_START_DESCEND` (0x03A7), and releasing either sent
`MSG_MOVE_STOP_ASCEND` (0x035A). The observer received each transition and
the matching movement flags. [Vertical input fields](../../../logs/wowunreal-packet-audit/phase4/p4-flightlook-release9/initial/movement-edge-fields.json)

On the ground, pressing the walk/run binding sent 0x00C3 with bit 0x100 set
and 0x00C2 with the bit clear. The second client received both. Turning while
moving sent 0x00DA with the same facing on the two connections. Holding S
sent 0x00B6 followed by position heartbeats and 0x00B7 on release.
[Ground fields](../../../logs/wowunreal-packet-audit/phase4/p4-ground-release9/initial/movement-edge-fields.json) ·
[Two-client timeline](../../../logs/wowunreal-packet-audit/phase4/p4-ground-release9/initial/timeline.tsv)

On `D13299A02237`, the observing client applied the flight grant (0x03AD)
at Z −12.408 yards. The paired realm then relayed takeoff using 0x0346 at
the same height. The remote player's state changed from CAN_FLY alone to
CAN_FLY and FLYING on that packet. On revocation at Z 6.184 the observer
cleared both flags, set FALLING and cleared pitch. The grant, takeoff and
revoke messages occupied 33, 37 and 49 bytes in this session, including the
variable-length packed GUID. [Remote state at each packet](../../../logs/wowunreal-packet-audit/phase4/p4-flightlook-release10/initial/observer-flight-state.json) ·
[Flight trace](../../../logs/wowunreal-packet-audit/phase4/p4-flightlook-release10/initial/packets.tsv)

In an independent local-player run the revoke acknowledgement echoed counter
8 and the player's GUID with FALLING and apply value 0.0 at Z 36.79.
The character reached ground at Z −11.53. The ground route reproduced the
start, heartbeat and stop sequence for the S key on both connections.
[Local acknowledgement](../../../logs/wowunreal-packet-audit/phase4/p4-collision-release10/initial/flight-fields.json) ·
[Ground trace](../../../logs/wowunreal-packet-audit/phase4/p4-ground-release10/initial/timeline.tsv)

## Knockback in a duel

Blast Wave in Goldshire sent a knockback order for the local mage. The client
echoed the mover and order counter in its acknowledgement. The server then
relayed the trajectory to the second client. On Windows build `DA7939D3881E`,
wire Z was −8 yd/s and the first airborne sample measured +7.378 yd/s. The
observer measured 14.424 yd of displacement. The local client landed and sent
its ordinary landing packet. [Order and acknowledgement](../../../logs/wowunreal-packet-audit/phase4/p4-knockback-rel5-retry/initial/knockback-fields.json) ·
[Native measurements](../../../logs/wowunreal-packet-audit/phase4/p4-knockback-rel5-retry/initial/result.json)

## Fear and the active mover

Psychic Scream transferred movement to the server in a second duel on the same
build. The realm had already started the fear spline when control was taken
away. The original client omits the inactive-mover report on this branch.
Holding W produced no forward-start packet during fear. The observer saw the
victim move 11.06 yd on the server path. After control returned, the client
sent the eight-byte active-mover GUID and W produced a new forward start.
The no-spline branch that sends the previous mover's MovementInfo has separate
coverage in `WowUnreal.Network.KnockbackAndControl`. [Original branch](../../wowdecomp/WoW/Source/Object/ObjectClient/Unit_C.cpp#L13251) ·
[Control and movement results](../../../logs/wowunreal-packet-audit/phase4/p4-fear-fear-verify/initial/result.json)
