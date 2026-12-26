#!/usr/bin/env python3
"""Generate and validate the unmasked Valiance Keep gate crossings from route 162."""

import argparse
import json
import math
from pathlib import Path
import struct


MAP = 571
ROOT = 5057
ZONE = 4032
VIEW_RECT = [0, 0, 1280, 900]
POINTS = {"02": (2125.47536, 5290.55537, 24.70), "03": (2131.54464, 5288.52463, 24.68148)}
FLOOR_GROUPS = {"02": 4, "03": 3}
GROUP_IDS = {2: 23343, 3: 23344, 4: 23345, 21: 23354}
RAY_PIXELS = ((230.4, 378), (588.8, 540), (972.8, 378))
OUT_ANGLE = 5.9603013
IN_ANGLE = (OUT_ANGLE + math.pi) % math.tau
# MOPT portal 3 sits 2.17 yards from 02, roughly 34% of the way to 03.
POINTS["gate"] = tuple(a + .34 * (b - a) for a, b in zip(POINTS["02"], POINTS["03"], strict=True))


def read(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def write(path, value):
    path.write_text(json.dumps(value, indent=2) + "\n", encoding="utf-8")


def checkpoints(start):
    other, direction, reverse = ("03", "out", "in") if start == "02" else ("02", "in", "out")
    return [
        (f"01-{start}-start-{direction}", start, direction, -20),
        (f"02-gate-crossing-{direction}", "gate", direction, 0),
        (f"03-{other}-arrival-{direction}", other, direction, 0),
        (f"04-{other}-turn-{reverse}", other, reverse, 0),
        (f"05-gate-crossing-{reverse}", "gate", reverse, 0),
        (f"06-{start}-return-{reverse}", start, reverse, 0),
    ]


def scenario(start):
    stops = checkpoints(start)
    position = POINTS[start]
    facing = OUT_ANGLE if start == "02" else IN_ANGLE
    steps = [
        {"op": "wait_world", "timeout": 120},
        {"op": "assert_map", "id": MAP},
        {"op": "time", "minutes": 720},
    ]
    for index, (label, point, direction, _) in enumerate(stops):
        if index == 3:
            # Walk sets yaw and pitch before its range check. The next room is within 5 yards
            # of the midpoint, so this faces it and leaves the pawn at the current anchor.
            steps.append({"op": "walk", "position": POINTS["gate"], "range": 5, "direct": True, "timeout": 2})
        elif index:
            reach = {"gate": .22, "02": .36, "03": .43}[point]
            steps.append({"op": "walk", "position": POINTS[point], "range": reach, "direct": True, "timeout": 8})
        steps.extend([
            {"op": "wait_floor", "timeout": 12},
            {"op": "assert_position", "position": POINTS[point], "tolerance": .65, "timeout": 5},
        ])
        if point != "gate":
            zoom = "minimapInsideZoom" if point == "02" else "minimapZoom"
            steps.append({"op": "lua_wait", "condition": f"Minimap:GetZoom()==tonumber(GetCVar('{zoom}'))", "timeout": 5})
        steps.extend([
            {"op": "wait", "seconds": .4},
            {"op": "inspect_wmo_portals", "roots": [ROOT], "label": label, "auditRenderMask": True, "timeout": 15},
            {"op": "capture", "name": label},
        ])
    return {
        "description": f"Valiance Keep gate from route 162, starting at historical capture {start} and returning there.",
        "qaClass": 1,
        "qaLevel": 80,
        "qaPosition": dict(zip(("x", "y", "z"), position, strict=True), map=MAP, zone=ZONE, facing=facing),
        "width": VIEW_RECT[2],
        "height": VIEW_RECT[3],
        "steps": steps,
    }


def require(condition, message):
    if not condition:
        raise ValueError(message)


def validate_frame(picture):
    with picture.open("rb") as stream:
        header = stream.read(24)
        stream.seek(-12, 2)
        footer = stream.read()
    require(len(header) == 24 and header[:16] == b"\x89PNG\r\n\x1a\n\0\0\0\rIHDR" and
            struct.unpack(">II", header[16:]) == tuple(VIEW_RECT[2:]) and
            footer == b"\0\0\0\0IEND\xaeB`\x82", f"Unexpected or incomplete frame {picture}")


def validate_room(room, allowed, name):
    group = room["group"]
    require(room["root"] == ROOT and group in allowed and room["floor"] == 0, f"Unexpected {name} {room}")
    require(room["indoors"] is (group == 4) and room["minimap"] is (group == 4), f"Incorrect {name} room flags")
    return group


def validate_snapshot(sample, point, direction, pitch):
    require(sample["mapId"] == MAP and sample["viewRect"] == VIEW_RECT, "Map or viewport differs")
    require(sample["streamingIdle"] and sample["pendingWmoGroups"] == 0, "WMO still streaming")
    require(math.isclose(sample["timeOfDay"], 720, rel_tol=0, abs_tol=.01), "Time of day differs from noon")
    facing = OUT_ANGLE if direction == "out" else IN_ANGLE
    actual_pitch, actual_yaw, roll = sample["cameraRotation"]
    yaw_error = (actual_yaw + math.degrees(facing) + 180) % 360 - 180
    require(abs(yaw_error) <= 5 and abs(actual_pitch - pitch) <= .15 and abs(roll) <= .15,
            f"Camera facing {sample['cameraRotation']} differs from {direction}, pitch {pitch}")

    root, = sample["roots"]
    require(root["root"] == ROOT and not root["moving"], "Wrong WMO placement")
    groups = {item["index"]: item for item in root["groups"]}
    for index, group_id in GROUP_IDS.items():
        group = groups[index]
        require(group["groupId"] == group_id and all(group[field] for field in
                ("meshVisible", "renderMainPass", "renderDepthPass", "blocksCamera")),
                f"Group {index} is missing, masked or absent from camera collision")
    floors = (FLOOR_GROUPS[point],) if point in FLOOR_GROUPS else (3, 4)
    floor = validate_room(sample["physicalFloor"], floors, "physical floor")
    # Eye and pawn can occupy different rooms across the portal. The outward view at 03
    # is only about a tenth of a yard from the portal, so allow either group at the plane.
    portal_side = root["portals"][3]["eyeSide"]
    if direction == "out":
        cameras = (4,) if point != "03" or portal_side > .18 else (3, 4)
    else:
        cameras = (3,)
    camera = validate_room(sample["cameraRoom"], cameras, "camera")
    require(root["cameraGroup"] == camera, "Room and WMO camera group disagree")

    hits = []
    for ray, pixel in zip(sample["cameraCollisionRays"], RAY_PIXELS, strict=True):
        require(math.dist(ray["pixel"], pixel) < .02, "Unexpected ray pixel")
        if ray.get("root") == ROOT:
            group = ray["group"]
            distance = ray["distanceYards"]
            require(math.isfinite(distance) and 0 < distance < 100 and ray["faceIndex"] >= 0 and
                    groups[group]["blocksCamera"], f"Invalid WMO collision hit {ray}")
            hits.append(group)
        else:
            hits.append(None)
    require(any(group is not None for group in hits), "Camera rays missed the WMO entirely")
    if point == "03" and direction == "out":
        require(hits == [2, 3, 21], f"03 outward must hit the far support, porch and opposite support: {hits}")
    if point == "02" and direction == "in":
        require(hits == [4, 4, 4], f"02 inward must hit the hall in all three rays: {hits}")
    return floor, camera, hits


def validate(start, probe_path, pictures):
    report = read(probe_path)
    require(report["passed"], f"Native probe failed: {report.get('failure')}")
    observed_ops = [step["op"] for step in report["steps"]]
    expected_ops = [step["op"] for step in scenario(start)["steps"]]
    require(observed_ops in (expected_ops, expected_ops + ["lua", "lua_wait"]) and
            report["completedSteps"] == len(observed_ops), "Probe step sequence differs from the generated route")
    samples = report["ui"]
    stops = checkpoints(start)
    require({key[4:] for key in samples if key.startswith("wmo:")} == {stop[0] for stop in stops},
            "Missing or unexpected WMO samples")
    pawns = []
    for label, point, direction, pitch in stops:
        try:
            sample = samples[f"wmo:{label}"]
            floor, camera, hits = validate_snapshot(sample, point, direction, pitch)
            validate_frame(pictures / f"{label}.png")
            pawn = sample["pawnUE"]
            require(len(pawn) == 3 and all(math.isfinite(value) for value in pawn), "Invalid pawn position")
            pawns.append(pawn)
        except (KeyError, OSError, TypeError, ValueError) as error:
            raise ValueError(f"{label}: {error}") from error
        print(f"{label} floor={floor} camera={camera} rays={hits}")

    # Validate that the transit samples were made along the route, including the stationary turn.
    near, crossing, far, turn, crossing_back, returned = pawns
    delta = [far[i] - near[i] for i in range(2)]
    length = math.hypot(*delta)
    require(550 <= length <= 690, "Endpoints do not span the gate")
    require(math.dist(far, turn) < 3, "Pawn moved during the turn")
    require(math.dist(near, returned) < 65, "Pawn did not return to the start")
    for crossing_position in (crossing, crossing_back):
        offset = [crossing_position[i] - near[i] for i in range(2)]
        progress = sum(a * b for a, b in zip(offset, delta, strict=True)) / length**2
        sideways = abs(offset[0] * delta[1] - offset[1] * delta[0]) / length
        require(.23 <= progress <= .77 and sideways < 45, "Transit sample lies outside the gate corridor")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    generate = commands.add_parser("generate")
    generate.add_argument("output", type=Path)
    verify = commands.add_parser("validate")
    verify.add_argument("start", choices=("02", "03"))
    verify.add_argument("probe", type=Path)
    verify.add_argument("--pictures", type=Path, help="directory of screenshots, defaults to the probe directory")
    args = parser.parse_args()
    try:
        if args.command == "generate":
            args.output.mkdir(parents=True, exist_ok=True)
            for start in ("02", "03"):
                path = args.output / f"from-{start}.json"
                write(path, scenario(start))
                print(path)
        else:
            validate(args.start, args.probe, args.pictures or args.probe.parent)
    except (OSError, KeyError, TypeError, ValueError) as error:
        parser.exit(2, f"{error}\n")


if __name__ == "__main__":
    main()
