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
were present. Their world-space orientation needs its own regression check.
[Airborne side view on 64E2](../../../logs/wowunreal-packet-audit/phase4/p4-collision-elevated6/initial/01b-mounted-flight-side.png)

A companion uses separate spline messages. On the same build the summoned
Gryphon Hatchling received 0x0422, 0x04D3, 0x0423 and 0x04D4 in order. Its
state lacked CAN_FLY, so the flight request correctly left FLYING clear. The
two gravity orders changed its gravity flag. The client only acknowledged the
separate player flight order. [Companion states](../../../logs/wowunreal-packet-audit/phase4/p4-gravity-release6/initial/spline-flight-fields.json)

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
