#!/usr/bin/env python3
"""Generate native world diagnostic profiles from the base verification routes."""

import argparse
import json
from pathlib import Path


TRAM = "204-ulduar-tram-turns.json"
TIMING_SOURCE = "17-performance-native.json"
TIMING_OUTPUT = "timing-17-native.json"
DEPTH_CAPTURES = {
    "222-rod-of-helcular.json": "02-rod-targets-flame-of-azel",
    "229-flame-of-veraz.json": "02-rod-targets-flame-of-veraz",
    "230-flame-of-uzel.json": "02-rod-targets-flame-of-uzel",
    "223-stack-split-binding.json": "01-stack-split-retains-amount-during-movement",
}
CENTER_DEPTH = "223-stack-split-binding.json"
PORTAL_CAPTURES = {
    "162-minimap-valiance-keep.json": ([5057], {
        "02-minimap-stationary": 5,
        "03-minimap-across-threshold": 5,
        "05-stationary-after-return": 5,
    }),
    "171-world-entry-inside-monument.json": ([5164], {
        "01-login-inside": 0,
        "02-monument-blocks-reentry": 5,
    }),
    "207-goldshire-inn-portal-lighting.json": ([53], {
        "02-noon-transition-hall": 0,
        "04-noon-common-room-settled": 5,
        "05-midnight-common-room-settled": 5,
        "08-noon-porch-settled": 5,
        "10-noon-common-room-return-settled": 5,
    }),
    TRAM: ([5202, 5572], {
        "01-tram-center": 5,
        "04-stopped-at-mimiron": 5,
        "05-return-turn": 0,
        "06-stopped-at-center": 5,
    }),
}
LIGHTING_CAPTURES = ("01-tram-center", "04-stopped-at-mimiron")
LIGHTING_PIXELS = (("left", .18, .42), ("deck", .72, .56))


def read_json(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def anchor(step):
    op = step["op"]
    field = {"capture": "name", "assert_map": "id", "inspect_wmo_portals": "label"}.get(op)
    return (op, step[field]) if field else None


def insert_steps(scenario, additions, source):
    steps = []
    seen = set()
    for step in scenario["steps"]:
        steps.append(step)
        key = anchor(step)
        if key not in additions:
            continue
        if key in seen:
            raise ValueError(f"{source}: duplicate diagnostic anchor {key}")
        steps.extend(additions[key])
        seen.add(key)
    missing = additions.keys() - seen
    if missing:
        raise ValueError(f"{source}: missing diagnostic anchors {sorted(missing)}")
    return {**scenario, "steps": steps}


def portal_steps(roots, capture, seconds):
    inspection = {"op": "inspect_wmo_portals", "roots": roots, "label": capture, "timeout": 8}
    if not seconds:
        return [inspection]
    return [
        inspection,
        {"op": "wait", "seconds": .3},
        {"op": "profile", "seconds": seconds, "label": capture},
        {**inspection, "label": f"{capture}-after-profile"},
    ]


def generate(source):
    scenarios = {}
    for name, capture in DEPTH_CAPTURES.items():
        sample = {"op": "view_depth_snapshot", "name": f"{capture}-view-depth", "timeout": 12}
        if name == CENTER_DEPTH:
            sample["center"] = True
        scenarios[f"depth-{name}"] = insert_steps(read_json(source / name), {("capture", capture): [sample]}, name)

    for name, (roots, captures) in PORTAL_CAPTURES.items():
        additions = {("capture", label): portal_steps(roots, label, seconds) for label, seconds in captures.items()}
        if name == TRAM:
            additions["assert_map", 603] = [{"op": "time", "minutes": 720}]
        scenarios[f"portal-{name}"] = insert_steps(read_json(source / name), additions, name)

    portal_tram = f"portal-{TRAM}"
    lighting = {
        ("inspect_wmo_portals", f"{label}-after-profile"): [
            {"op": "view_depth_snapshot", "name": f"{label}-{side}", "x": x, "y": y, "compareLighting": True, "timeout": 12}
            for side, x, y in LIGHTING_PIXELS
        ]
        for label in LIGHTING_CAPTURES
    }
    scenarios[f"trace-{TRAM}"] = {
        **insert_steps(scenarios[portal_tram], lighting, portal_tram),
        "qaTramMinimapTrace": True,
    }

    timing = read_json(source / TIMING_SOURCE)
    scenarios[TIMING_OUTPUT] = {
        **timing,
        "steps": [step for step in timing["steps"] if step["op"] != "capture"],
        "qaStreamProfile": True,
        "qaMeasureFirstControllable": True,
    }
    return scenarios


def canonical(value):
    return json.dumps(value, sort_keys=True, ensure_ascii=False)


def check(scenarios, reference):
    mismatches = []
    for name, generated in sorted(scenarios.items()):
        saved = read_json(reference / name)
        if canonical(generated) == canonical(saved):
            settings = sorted(key for key in generated if key.startswith("qa"))
            flags = [f"{key}={canonical(generated[key])}" for key in settings if isinstance(generated[key], bool)]
            print(f"{name}: {len(generated['steps'])} steps, flags {', '.join(flags) or '(none)'}")
            continue
        if len(generated["steps"]) != len(saved["steps"]):
            mismatches.append(f"{name}: generated {len(generated['steps'])} steps, reference has {len(saved['steps'])}")
        for index, (actual, expected) in enumerate(zip(generated["steps"], saved["steps"])):
            if canonical(actual) != canonical(expected):
                mismatches.append(f"{name}: first differing step {index}: generated {canonical(actual)}, reference {canonical(expected)}")
                break
        keys = set(generated) | set(saved)
        for key in sorted(keys - {"steps"}):
            if key not in generated or key not in saved or canonical(generated[key]) != canonical(saved[key]):
                mismatches.append(f"{name}: top-level setting {key} differs")
    if mismatches:
        raise ValueError("\n".join(mismatches))
    print(f"Matched all {len(scenarios)} profiles step by step and all top-level settings.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="directory with the base verification routes")
    parser.add_argument("output", type=Path, help="output directory, or the reference profiles with --check")
    parser.add_argument("--check", action="store_true", help="compare generated profiles without writing any files")
    args = parser.parse_args()
    try:
        scenarios = generate(args.source)
        if args.check:
            check(scenarios, args.output)
        else:
            args.output.mkdir(parents=True, exist_ok=True)
            for name, scenario in sorted(scenarios.items()):
                (args.output / name).write_text(
                    json.dumps(scenario, ensure_ascii=False, indent=2) + "\n", encoding="utf-8", newline="\n"
                )
            print(f"Wrote {len(scenarios)} profiles to {args.output}")
    except (OSError, KeyError, TypeError, ValueError) as error:
        parser.exit(2, f"{error}\n")


if __name__ == "__main__":
    main()
