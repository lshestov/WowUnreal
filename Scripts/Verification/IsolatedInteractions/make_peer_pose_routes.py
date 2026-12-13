"""Generate paired observer and arrival routes for the remote player motion checks."""

import argparse
import json
from pathlib import Path


HERE = Path(__file__).resolve().parent
NAMES = ("Banktester", "Bankkeeper")


def step(op, **fields):
    return {"op": op, **fields}


def mark(phase):
    return step("lua", code=f"print('QA_MOVE peers-{phase}')")


def motion(direction, measure):
    return [
        {"name": "stationaryHeartbeat", "direction": direction, "opcode": "0x00EE", "minCount": 2},
        {"name": "jump", "direction": direction, "opcode": "0x00BB", "minCount": 1, "maxCount": 1},
        {"name": "land", "direction": direction, "opcode": "0x00C9", "minCount": 1, "maxCount": 1},
    ] + ([
        {"name": "start", "direction": direction, "opcode": "0x00B5", "minCount": 1},
        {"name": "stop", "direction": direction, "opcode": "0x00B7", "minCount": 1},
    ] if measure else [])


def route(role, observer_role, measure):
    name = NAMES[role]
    remote = NAMES[1 - role]
    observer = role == observer_role
    steps = [
        step("wait_world", map=0, timeout=100),
        step("wait_floor", timeout=25),
        step("lua", code=f"assert(UnitName('player') == '{name}')"),
    ]
    if observer:
        steps += [mark("observer-ready")]
        if measure:
            steps += [
                step("observe_remote_player_pose", phase="spawn", label="stationary", guid=2 - role,
                     initialZ=100.59, timeout=100),
                step("lua", code=f"TargetUnit('{remote}')"),
                step("lua_wait", condition=f"UnitIsVisible('target') and UnitName('target') == '{remote}'", timeout=8),
                step("frame_camera_target", sideView=True, distance=400),
                step("capture", name="01-stationary-settled"),
                step("observe_remote_player_pose", phase="rise", label="jump", guid=2 - role, timeout=60),
                step("capture", name="02-jump-in-air"),
                step("observe_remote_player_pose", phase="jump", label="jump", guid=2 - role, timeout=60),
                step("capture", name="03-jump-settled"),
                step("observe_remote_player_pose", phase="walk", label="walk", guid=2 - role, timeout=25),
                step("capture", name="04-walk-settled"),
                step("lua_wait", condition=f"not UnitIsVisible('{remote}')", timeout=60),
                mark("peer-left"),
            ]
            return {"character": name, "steps": steps, "qaPacketFrames": motion("rx", measure)}
    else:
        steps += [mark("arriver-ready"), step("capture", name="01-arriver-ready")]
    steps += [
        step("lua_wait", condition=f"UnitIsVisible('{remote}')", timeout=100),
        mark("peer-present"),
        step("capture", name="02-peer-default-camera"),
        step("lua", code=f"TargetUnit('{remote}')"),
        step("lua_wait", condition=f"UnitIsVisible('target') and UnitName('target') == '{remote}'", timeout=8),
        step("frame_camera_target", sideView=True, distance=400),
        mark("first-side-sample"),
        step("capture", name="03-peer-side-initial"),
        step("view_depth_snapshot", name="03-peer-side-initial-depth", center=True),
    ]
    if observer:
        steps += [
            step("wait", seconds=1.5), mark("near-sample"),
            step("capture", name="04-peer-side-near"),
            step("wait", seconds=4), mark("middle-sample"),
            step("capture", name="05-peer-side-middle"),
            step("view_depth_snapshot", name="05-peer-side-middle-depth", center=True),
            step("wait", seconds=6), mark("late-sample"),
            step("capture", name="06-peer-side-late"),
            step("view_depth_snapshot", name="06-peer-side-late-depth", center=True),
            step("wait", seconds=3), mark("relay-sample"),
            step("capture", name="07-peer-relay"),
            step("wait", seconds=3), mark("relay-late"),
            step("capture", name="08-peer-relay-late"),
            step("wait", seconds=3), mark("relay-last"),
            step("capture", name="09-peer-relay-last"),
            step("lua_wait", condition=f"not UnitIsVisible('{remote}')", timeout=75),
            mark("peer-left"),
        ]
    else:
        steps += [
            step("wait", seconds=12), mark("arriver-jump"),
            step("jump"), step("wait", seconds=0.15), step("release_jump"), step("wait_landed", timeout=10),
            mark("arriver-landed"), step("capture", name="07-arriver-landed"),
        ]
        if measure:
            steps += [
                step("wait", seconds=3), mark("arriver-move"),
                step("walk", position=[-8929.8, 621.1, 99.55], direct=True, range=0.25, timeout=6),
            ]
        steps.append(step("wait", seconds=8))
    return {"character": name, "steps": steps, "qaPacketFrames": motion("rx" if observer else "tx", measure)}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--observer", choices=NAMES, default=NAMES[0])
    parser.add_argument("--measure", action="store_true", help="Assert correction and jump at the visual actor root")
    parser.add_argument("--output", type=Path, default=HERE / "peers")
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    for index, name in enumerate(NAMES):
        spec = route(index, NAMES.index(args.observer), args.measure)
        (args.output / f"{name.lower()}.json").write_text(json.dumps(spec, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
