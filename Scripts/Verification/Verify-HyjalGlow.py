"""Replay stock SDR glow on the measured Hyjal skin controls."""

import argparse
import json
from pathlib import Path
import runpy
from statistics import mean


HERE = Path(__file__).resolve().parent
REGIONS = {
    "floor": (400, 500),
    "staticShip": (624, 226),
    "staticArch": (868, 229),
    "scalp": (641, 435),
    "leftShoulder": (573, 514),
    "rightShoulder": (710, 514),
    "cloak": (640, 546),
}
STATIC_REGIONS = {"floor", "staticShip", "staticArch"}


def compare(run, oracle):
    base_path = run / "02-off.png"
    width, height, base = oracle["read_png"](base_path)
    if (width, height) != (1280, 900):
        raise ValueError(f"{base_path}: expected unscaled 1280 × 900")
    diagnostic = json.loads((run / "probe.json").read_text(encoding="utf-8-sig"))
    cave = diagnostic["ui"]["cave"]
    glow, blur = cave["glow"], cave["blurByte"] / 255.0
    if cave["hdr"] or cave["wave"] or cave["filter"]:
        raise ValueError(f"{run}: the glow control requires SDR without an active wave or filter")

    prediction = oracle["stock_effect"](width, height, base, glow, blur)
    maximum_glow = oracle["stock_effect"](width, height, base, 1.0, blur)
    predictions = {}
    registration = {}
    for frame_name in ("02-four.png", "02-four-repeat.png", "02-on-repeat.png"):
        frame_path = run / frame_name
        on_width, on_height, measured = oracle["read_png"](frame_path)
        if (width, height) != (on_width, on_height):
            raise ValueError(f"{frame_path}: dimensions differ from the disabled control")
        for label, (cx, cy) in REGIONS.items():
            points = [(x, y) for y in range(cy - 4, cy + 5) for x in range(cx - 4, cx + 5)]
            avg = lambda function: [mean(values) for values in zip(*(function(x, y) for x, y in points))]
            raw, expected, actual = avg(base), avg(prediction), avg(measured)
            err = avg(lambda x, y: tuple(abs(p - m) for p, m in zip(prediction(x, y), measured(x, y))))
            constant_maximum = avg(maximum_glow)
            per_region = predictions.setdefault(frame_name, {})
            per_region[label] = {
                "off": [round(x, 3) for x in raw],
                "predictedOn": [round(x, 3) for x in expected],
                "capturedOn": [round(x, 3) for x in actual],
                "predictedGain": [round(x - y, 3) for x, y in zip(expected, raw)],
                "observedGain": [round(x - y, 3) for x, y in zip(actual, raw)],
                "meanAbsoluteError": [round(x, 3) for x in err],
                "predictedOnAtMaximumStrength": [round(x, 3) for x in constant_maximum],
            }
            pixels = {p: measured(*p) for p in points}
            neighborhood = {
                (x, y): prediction(x, y)
                for y in range(cy - 10, cy + 11)
                for x in range(cx - 10, cx + 11)
            }
            dx, dy, best_error = min(
                ((dx, dy, mean(abs(c - m)
                               for (x, y), actual_rgb in pixels.items()
                               for c, m in zip(neighborhood[x + dx, y + dy], actual_rgb)))
                 for dy in range(-6, 7) for dx in range(-6, 7)),
                key=lambda candidate: candidate[2],
            )
            per_region[label]["bestShiftWithin6Pixels"] = [dx, dy]
            per_region[label]["bestShiftMeanAbsoluteError"] = round(best_error, 3)
        # Fit only the scalp, then use that offset on shoulders and cape.
        # The static world remains in its original screen coordinates.
        shift = per_region["scalp"]["bestShiftWithin6Pixels"]
        registered = {}
        for label, (cx, cy) in REGIONS.items():
            points = [(x, y) for y in range(cy - 4, cy + 5) for x in range(cx - 4, cx + 5)]
            dx, dy = (0, 0) if label in STATIC_REGIONS else shift
            aligned = [prediction(x + dx, y + dy) for x, y in points]
            actual = [measured(x, y) for x, y in points]
            errors = [tuple(abs(a - b) for a, b in zip(a_rgb, p_rgb)) for a_rgb, p_rgb in zip(actual, aligned)]
            registered[label] = {
                "predictedOn": [round(mean(ch), 3) for ch in zip(*aligned)],
                "capturedOn": [round(mean(ch), 3) for ch in zip(*actual)],
                "meanAbsoluteError": [round(mean(ch), 3) for ch in zip(*errors)],
            }
        registration[frame_name] = {"scalpFitOffsetInOffFrame": shift, "regions": registered}
    return {"glow": glow, "blur": blur, "regions": predictions, "registration": registration}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("runs", type=Path, nargs="+")
    args = parser.parse_args()
    oracle = runpy.run_path(str(HERE / "Verify-WorldGlow.py"))
    oracle["self_test"]()
    print(json.dumps({run.name: compare(run, oracle) for run in args.runs}, indent=2))


if __name__ == "__main__":
    main()
