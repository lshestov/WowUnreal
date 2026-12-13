#!/usr/bin/env python3
"""Prepare and validate stationary WMO render-mask comparisons on native routes."""

import argparse
import json
import math
from pathlib import Path
import runpy


ROUTES = {
    "207": "207-goldshire-inn-portal-lighting.json",
    "162": "162-minimap-valiance-keep.json",
    "171": "171-world-entry-inside-monument.json",
}
PROTECTED_FLAGS = 0x10048
POSITION_TOLERANCE_CM = 2.0
ANGLE_TOLERANCE_DEGREES = 0.1
RAY_TOLERANCE_YARDS = 0.02


def read(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def write(path, value):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


def snapshot(roots, label):
    return {"op": "inspect_wmo_portals", "roots": roots, "label": label, "auditRenderMask": True, "timeout": 12}


def profile(label):
    return {"op": "profile", "label": label, "seconds": 5}


def wait(seconds):
    return {"op": "wait", "seconds": seconds}


def samples(probe):
    if not probe.get("passed"):
        raise ValueError(f"Native probe failed: {probe.get('failure')}")
    return {key[4:]: sample for key, sample in probe["ui"].items() if key.startswith("wmo:")}


def unchanged_pose(a, b):
    for xyz in ("cameraUE", "pawnUE"):
        if math.dist(a[xyz], b[xyz]) > POSITION_TOLERANCE_CM:
            raise ValueError(f"{xyz} moved more than {POSITION_TOLERANCE_CM} cm")
    delta = max(abs((x - y + 180) % 360 - 180) for x, y in zip(a["cameraRotation"], b["cameraRotation"], strict=True))
    if delta > ANGLE_TOLERANCE_DEGREES:
        raise ValueError(f"Camera rotated {delta:.3f} degrees")
    if any(a[key] != b[key] for key in ("mapId", "viewRect", "projectionScale")):
        raise ValueError("Map, viewport or projection changed")
    if not math.isclose(a["timeOfDay"], b["timeOfDay"], rel_tol=0, abs_tol=.01):
        raise ValueError("Time of day changed")
    if not b["streamingIdle"] or b["pendingWmoGroups"]:
        raise ValueError("WMO streaming was active")


def mask_from_samples(begin, end, compare_root):
    unchanged_pose(begin, end)
    a, = begin["roots"]
    b, = end["roots"]
    found = []
    for root in (a, b):
        prediction = compare_root(root)
        if (root["moving"] or prediction["seedBasis"] != "physical-camera-room" or
                prediction["missingConnectedGroups"]):
            return []
        found.append(set(prediction["observedInteriorGroupsOutsidePrediction"]))
    floor = begin["physicalFloor"]
    protected = {a["cameraGroup"]}
    if floor["root"] == a["root"]:
        protected.add(floor["group"])
    eligible = {group["index"] for group in a["groups"]
                if group.get("renderMainPass") and not group["flags"] & PROTECTED_FLAGS}
    return sorted(found[0] & found[1] & eligible - protected)


def prepare(source, route, command, baseline=None, order="AB", visual=False):
    prepare_world = runpy.run_path(str(source / "Prepare-WorldDiagnostics.py"))
    filename = ROUTES[route]
    roots, anchor_settings = prepare_world["PORTAL_CAPTURES"][filename]
    anchors = list(anchor_settings)
    if route == "207":
        anchors.insert(anchors.index("08-noon-porch-settled"), "07-midnight-porch-settled")

    additions = {}
    if route == "162":
        additions["assert_map", 571] = [{"op": "time", "minutes": 720}]
    if command == "collect":
        for label in anchors:
            additions["capture", label] = [
                wait(.8), snapshot(roots, label), wait(.6), snapshot(roots, label + "-end"),
            ]
    else:
        compare_root = runpy.run_path(str(source / "Analyze-WmoPortals.py"))["compare_root"]
        recorded = samples(read(baseline))
        for label in anchors:
            a, end = recorded[label], recorded[label + "-end"]
            if [root["root"] for root in a["roots"]] != roots:
                raise ValueError(f"{label}: baseline belongs to a different WMO route")
            group_ids = mask_from_samples(a, end, compare_root)
            if route == "171":
                group_ids = []
            mask = {"op": "set_wmo_render_mask", "map": a["mapId"], "roots": roots, "groups": group_ids,
                    "cameraGroup": a["cameraRoom"]["group"], "floorRoot": a["physicalFloor"]["root"],
                    "floorGroup": a["physicalFloor"]["group"], "label": label}
            restore = {"op": "restore_wmo_render_mask"}
            steps = []
            for arm in order:
                phase = f"{label}-{arm}"
                steps.extend([mask if arm == "B" and group_ids else restore, wait(.8),
                              snapshot(roots, phase), wait(.3)])
                if not visual:
                    steps.append(profile(phase))
                steps.append(snapshot(roots, phase + "-end"))
                if visual:
                    steps.append({"op": "capture", "name": phase})
            additions["capture", label] = [*steps, restore]
            print(f"{label}: {' '.join(map(str, group_ids)) if group_ids else 'no-mask control'}")

    scenario = prepare_world["insert_steps"](read(source / filename), additions, filename)
    if command == "pair":
        scenario["qaWmoCullDiagnostic"] = True
    if not visual:
        scenario["steps"] = [step for step in scenario["steps"] if step["op"] != "capture"]
    return scenario


def compare_collision(a, b):
    for room in ("cameraRoom", "physicalFloor"):
        for field in ("root", "group", "floor", "indoors", "minimap"):
            if a[room][field] != b[room][field]:
                raise ValueError(f"{room}.{field} changed")
    for initial, other in zip(a["cameraCollisionRays"], b["cameraCollisionRays"], strict=True):
        for field in ("pixel", "body", "root", "group", "faceIndex"):
            if initial.get(field) != other.get(field):
                raise ValueError(f"Camera ray {initial['pixel']} changed {field}")
        if abs(initial.get("distanceYards", 0) - other.get("distanceYards", 0)) > RAY_TOLERANCE_YARDS:
            raise ValueError(f"Camera ray {initial['pixel']} changed distance")


def compare_groups(initial, current, expected_mask):
    a, = initial["roots"]
    b, = current["roots"]
    if (a["root"], a["path"], a["cameraGroup"]) != (b["root"], b["path"], b["cameraGroup"]):
        raise ValueError("WMO placement selection changed")
    for begin, end in zip(a["groups"], b["groups"], strict=True):
        for field in ("index", "groupId", "meshVisible", "castsShadow", "castsDynamicShadow", "castsTwoSidedShadow",
                      "blocksPawn", "blocksCamera", "blocksVisibility"):
            if begin.get(field) != end.get(field):
                raise ValueError(f"WMO group {begin['index']} changed {field}")
        for field in ("renderMainPass", "renderDepthPass"):
            expected = False if begin["index"] in expected_mask else begin.get(field)
            if end.get(field) != expected:
                raise ValueError(f"WMO group {begin['index']} has unexpected {field}")


def validate(source, spec, probe):
    scenario = read(spec)
    if not scenario.get("qaWmoCullDiagnostic"):
        raise ValueError("Validation needs the generated pair spec used for this probe")
    report = read(probe)
    recorded = samples(report)
    profiles = {step["label"]: step["profile"] for step in report["steps"] if step["op"] == "profile"}
    masks = {step["label"]: set(step["groups"]) for step in scenario["steps"] if step["op"] == "set_wmo_render_mask"}
    captures = {step["name"] for step in scenario["steps"] if step["op"] == "capture"}
    anchors = [key[:-2] for key in recorded if key.endswith("-A")]
    expected_anchors = [step["label"][:-2] for step in scenario["steps"]
                        if step["op"] == "inspect_wmo_portals" and step["label"].endswith("-A")]
    if not anchors or set(anchors) != set(expected_anchors):
        raise ValueError("Comparison anchors are missing")
    compare_root = runpy.run_path(str(source / "Analyze-WmoPortals.py"))["compare_root"]
    for label in anchors:
        a = recorded[f"{label}-A"]
        mask = masks.get(label, set())
        try:
            unexpected = mask - set(mask_from_samples(a, recorded[f"{label}-A-end"], compare_root))
            if unexpected:
                raise ValueError(f"Mask no longer matches groups outside the current baseline prediction: {sorted(unexpected)}")
            for arm in ("A", "B"):
                phase = f"{label}-{arm}"
                for suffix in ("", "-end"):
                    sample = recorded[phase + suffix]
                    unchanged_pose(a, sample)
                    compare_collision(a, sample)
                    compare_groups(a, sample, mask if arm == "B" else set())
                if phase in captures and not (probe.parent / f"{phase}.png").is_file():
                    raise ValueError(f"Missing screenshot {phase}.png")
                if phase not in captures and not profiles.get(phase, {}).get("gpuMs", {}).get("samples"):
                    raise ValueError(f"Missing GPU profile {phase}")
        except ValueError as error:
            raise ValueError(f"{label}: {error}") from error
        print(f"{label}: {'groups ' + str(sorted(mask)) if mask else 'no-mask control'}")
        # Identical collision flags can conceal a missing wall in the masked view.
        # These sparse samples are evidence against culling, never proof of safety.
        hits = {ray.get("group") for ray in a["cameraCollisionRays"]
                if ray.get("root") == a["roots"][0]["root"]} & mask
        if hits:
            print(f"  Reject for culling. Camera rays hit masked groups {sorted(hits)}")
        elif mask:
            print("  Compare the images. Matching physics does not establish visibility.")
        for arm in ("A", "B"):
            results = profiles.get(f"{label}-{arm}")
            if results:
                columns = {"frameMs": "p99", "gpuMs": "median", "renderThreadMs": "median", "drawCalls": "median"}
                print(f"  {arm}: " + ", ".join(f"{key} {stat}={results[key][stat]:.3f}" for key, stat in columns.items()))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="WowUnreal/Scripts/Verification directory")
    subcommands = parser.add_subparsers(dest="command", required=True)
    for name in ("collect", "pair"):
        command = subcommands.add_parser(name)
        command.add_argument("route", choices=ROUTES)
        command.add_argument("output", type=Path)
        if name == "pair":
            command.add_argument("--baseline", type=Path, required=True, help="raw probe.json from the collect route")
            command.add_argument("--order", choices=("AB", "BA"), default="AB")
            command.add_argument("--visual", action="store_true", help="take frames instead of collecting timing windows")
    verify = subcommands.add_parser("validate")
    verify.add_argument("spec", type=Path)
    verify.add_argument("probe", type=Path)
    args = parser.parse_args()
    try:
        if args.command == "validate":
            validate(args.source, args.spec, args.probe)
        else:
            scenario = prepare(args.source, args.route, args.command, getattr(args, "baseline", None),
                               getattr(args, "order", "AB"), getattr(args, "visual", False))
            write(args.output, scenario)
    except (OSError, KeyError, TypeError, ValueError) as error:
        parser.exit(2, f"{error}\n")


if __name__ == "__main__":
    main()
