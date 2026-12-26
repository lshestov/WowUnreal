"""Write the two Deeprun Tram remote player entry scenarios for an isolated realm."""

import argparse
import json
from pathlib import Path
import re


MAP = 369
ZONE = 2257
FLOOR_Z = -4.29648638
OBSERVER_Z = -4.2765
ARRIVER_Z = -3.25
READY_MARKER = "QA_MOVE wmo-observer-ready"


def step(op, **fields):
    return {"op": op, **fields}


def route(case, role, observer, arriver, guid, output):
    name = observer if role == "observer" else arriver
    steps = [
        step("wait_world", map=MAP, timeout=100),
        step("wait_floor", timeout=25),
        step("lua", code=f"assert(UnitName('player') == '{name}')"),
    ]
    if role == "observer":
        steps.append(step("lua", code=f"print('{READY_MARKER}')"))
        if case == "race":
            steps.append(step("wait", seconds=0.5))
        steps.extend([
            step("observe_remote_player_pose", phase="entry", label="platform", guid=guid,
                 initialZ=ARRIVER_Z, floorZ=FLOOR_Z, minCreateSeconds=0.15,
                 captureName="01-platform-pre-relay", timeout=110),
            step("observe_remote_player_pose", phase="relay", label="platform", guid=guid,
                 floorZ=FLOOR_Z, timeout=100),
            step("capture", name="02-platform-relay"),
            step("lua_wait", condition=f"not UnitIsVisible('{arriver}')", timeout=75),
        ])
    else:
        steps.extend([step("capture", name="01-arriver-platform"), step("wait", seconds=12)])
    steps.extend([
        step("lua", code="QAPacketDeparture=false; QAPacketLogout=CreateFrame('Frame'); "
             "QAPacketLogout:RegisterEvent('PLAYER_LEAVING_WORLD'); "
             "QAPacketLogout:SetScript('OnEvent',function() QAPacketDeparture=true end); Logout()"),
        step("lua_wait", condition="QAPacketDeparture", timeout=45),
    ])
    return {
        "character": name,
        "output": str(output),
        "qaLogoutOnFailure": True,
        "steps": steps,
        "qaPacketFrames": [{
            "name": "stationaryHeartbeat", "direction": "rx" if role == "observer" else "tx",
            "opcode": "0x00EE", "minCount": 1,
        }],
    }


def write(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data, indent=2) + "\n", encoding="utf-8")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--observer", required=True, help="Observer's character name")
    parser.add_argument("--arriver", required=True, help="Arriving player's character name")
    parser.add_argument("--arriver-guid", required=True, type=lambda s: int(s, 0),
                        help="Arriving player's numeric GUID in decimal or 0x-prefixed hex")
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    names = (args.observer, args.arriver)
    if any(not re.fullmatch("[A-Za-z]+", name) for name in names) or names[0].lower() == names[1].lower():
        parser.error("Use two distinct English-client character names")
    if not 0 < args.arriver_guid < 2**31:
        parser.error("The arriving player's GUID must fit a positive probe integer")

    output = args.output.resolve()
    manifest = {
        "map": MAP, "zone": ZONE,
        "walkableFloorZ": FLOOR_Z,
        "commonLaunchArguments": ["-autologin", "-autologintimeout=120", "-windowed", "-nosplash",
                                  "-WowPacketAudit", "-resx=1280", "-resy=900"],
        "characters": {
            "observer": {"name": args.observer, "position": [66.3, 2490.91, OBSERVER_Z], "yaw": 0.0},
            "arriver": {"name": args.arriver, "guid": args.arriver_guid,
                        "position": [68.3, 2490.91, ARRIVER_Z], "yaw": 3.14},
        },
        "observerLogMarkers": {
            "created": f"Spawned player model: GUID={args.arriver_guid} ",
            "collisionReady": "Initial terrain loaded",
        },
        "cases": {},
    }
    for case in ("race", "ready"):
        routes = {}
        for role in ("observer", "arriver"):
            scenario = Path(case) / f"{role}.json"
            captures = Path(case) / f"{role}-captures"
            write(output / scenario, route(case, role, *names, args.arriver_guid, output / captures))
            routes[role] = {
                "route": scenario.as_posix(), "captures": captures.as_posix(),
                "extraLaunchArguments": ["-ExecCmds=t.MaxFPS 1"] if case == "race" and role == "arriver" else [],
            }
        manifest["cases"][case] = {
            "routes": routes,
            "launchOrder": ["arriver", "observer"] if case == "race" else ["observer", "arriver"],
            "firstClientMarker": (f"Sending CMSG_PLAYER_LOGIN for GUID {args.arriver_guid}"
                                  if case == "race" else READY_MARKER),
            "expectCreateBeforeCollision": case == "race",
        }
    write(output / "manifest.json", manifest)


if __name__ == "__main__":
    main()
