"""Generate live routes to measure a remote player's height before their first position relay."""

import argparse
import json
from pathlib import Path

from make_peer_pose_routes import NAMES, mark, step


def route(name, args):
    observer = name == args.observer
    remote = next(other for other in NAMES if other != name)
    steps = [step("wait_world", map=args.map, timeout=100)]
    if observer and args.observer_swim_z is not None:
        steps.append(step("inspect_waterline", label="observer-swimming", swimming=True,
                          minFeetZ=args.observer_swim_z - 0.3, maxFeetZ=args.observer_swim_z + 0.3,
                          timeout=25))
    else:
        steps.append(step("wait_floor", timeout=25))
    steps.append(step("lua", code=f"assert(UnitName('player') == '{name}')"))
    direction = "rx" if observer else "tx"
    frames = [{"name": "stationaryHeartbeat", "direction": direction, "opcode": "0x00EE", "minCount": 2}]
    if not args.stationary_only:
        frames += [
            {"name": "jump", "direction": direction, "opcode": "0x00BB", "minCount": 1, "maxCount": 1},
            {"name": "land", "direction": direction, "opcode": "0x00C9", "minCount": 1, "maxCount": 1},
        ]
    if args.walk:
        frames += [
            {"name": "start", "direction": direction, "opcode": "0x00B5", "minCount": 1},
            {"name": "stop", "direction": direction, "opcode": "0x00B7", "minCount": 1},
        ]

    def observe(phase, label, timeout=25, **fields):
        return step("observe_remote_player_pose", phase=phase, label=label, guid=args.guid,
                    timeout=timeout, **fields)

    if observer:
        steps += [
            mark("observer-ready"),
            observe("entry", "stationary", timeout=105, initialZ=args.initial_z, floorZ=args.floor_z,
                    minCreateSeconds=args.min_create_seconds, captureName="01-peer-pre-relay"),
            # The joining client can spend most of its world-entry timeout loading the map.
            # Keep measuring the uncorrected packet until its first position update arrives.
            observe("relay", "stationary", timeout=100, floorZ=args.floor_z),
            step("capture", name="02-peer-settled"),
        ]
        if not args.stationary_only:
            steps += [
                observe("rise", "jump"), step("capture", name="03-peer-jump"),
                observe("jump", "jump"), step("capture", name="04-peer-landed"),
            ]
        if args.walk:
            steps += [observe("walk", "walk"), step("capture", name="05-peer-stopped")]
        steps += [step("lua_wait", condition=f"not UnitIsVisible('{remote}')", timeout=45), mark("peer-left")]
    else:
        steps += [mark("arriver-ready"), step("capture", name="01-arriver-floor"),
                  step("wait", seconds=8)]
        if not args.stationary_only:
            steps += [mark("arriver-jump"), step("jump"), step("wait", seconds=0.15), step("release_jump"),
                      step("wait_landed", timeout=10), mark("arriver-landed")]
        if args.walk:
            steps += [step("wait", seconds=3), mark("arriver-move"),
                      step("walk", position=args.walk, direct=True, range=0.25, timeout=6)]
        steps.append(step("wait", seconds=5))
    return {"character": name, "steps": steps, "qaPacketFrames": frames}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--observer", choices=NAMES, default=NAMES[0])
    parser.add_argument("--map", type=int, default=0)
    parser.add_argument("--guid", type=int, help="arriving player's GUID, defaults to the other bank fixture player")
    parser.add_argument("--initial-z", type=float, default=100.59, help="WoW feet Z expected in the create packet")
    parser.add_argument("--floor-z", type=float, default=99.543, help="expected WoW feet Z at the arriving player's floor")
    parser.add_argument("--observer-swim-z", type=float, help="wait for a submerged observer at this feet Z")
    parser.add_argument("--min-create-seconds", type=float, default=0.25,
                        help="minimum measured time before the first position relay")
    parser.add_argument("--stationary-only", action="store_true", help="omit the jump and landing checks")
    parser.add_argument("--walk", type=float, nargs=3, metavar=("X", "Y", "Z"), help="optional final walk destination")
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    if args.guid is None:
        args.guid = 2 - NAMES.index(args.observer)
    if args.guid < 1 or args.min_create_seconds < 0:
        parser.error("the GUID must be positive and the measurement window must be nonnegative")
    if args.stationary_only and args.walk:
        parser.error("the final walk requires the jump and landing checks")
    args.output.mkdir(parents=True, exist_ok=True)
    for name in NAMES:
        path = args.output / f"{name.lower()}.json"
        path.write_text(json.dumps(route(name, args), indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
