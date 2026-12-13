#!/usr/bin/env python3
"""Compare two matching offline or native WowUnreal performance runs."""

import argparse
import csv
import json
import math
import re
import statistics
from collections import Counter, defaultdict
from datetime import datetime
from pathlib import Path


TIMESTAMP = re.compile(r"^\[([\d.\-:]+)\]\[\s*(\d+)\](.*)")
PHASE = re.compile(r"WorldPerformance step=(\S+) map=(\d+)")
SETTLED = re.compile(r"WorldPerformance settled=(\S+) seconds=([\d.]+) tiles=(\d+)")
SAMPLE = re.compile(r"WorldPerformance sample phase=(\S+) engineFrame=(\d+) wallMs=[\d.]+")
PROBE_STEP = re.compile(r"GameplayProbe: step (\d+) (\w+)")
SCOPE = re.compile(r"StreamPerf stage=(\w+) ms=([\d.]+)(?: frame=(\d+))?")
BUDGET = re.compile(r"StreamBudget jobs=(\d+) terrain=(\d+) ms=([\d.]+) frame=(\d+)")
INITIAL_TILE = re.compile(r"Initial tile (-?\d+),(-?\d+) loaded \((\d+)/(\d+)\)")
QUEUE = ("pendingTiles", "pendingWmoGroups", "pendingDoodadTiles", "pendingLod1", "preparedSlots")
OFFLINE_COLUMNS = ("wallFrameMs", "gameThreadMs", "renderThreadMs", "gpuMs", "presentMs", "drawCalls", *QUEUE)
FRAME_TIMESTAMPS = (
    "intervalStartSinceSetupMs", "intervalEndSinceSetupMs", "gameBeginSinceSetupMs",
    "lastGameEndSinceSetupMs", "initialSetupEndSinceSetupMs",
)
SNAPSHOT = (
    "workingSetMiB", "privateMiB", "peakPrivateMiB", "tiles", "lod1Tiles", "wdlTiles", "missingTerrainCoverage",
    "terrainSections", "terrainMaterialSlots", "wmoGroups", "wmoShadowCasters", "doodadInstances", "uobjects",
    "garbageCollections", "diagnosticCollection", *QUEUE,
)
NO_FRAME = (1 << 64) - 1


def summaries(values, *, milliseconds=False):
    ordered = sorted(values)
    if not ordered:
        return None

    def quantile(p):
        return ordered[math.ceil(p * len(ordered)) - 1]

    result = {
        "samples": len(ordered), "mean": statistics.fmean(ordered), "median": quantile(.5),
        "p95": quantile(.95), "p99": quantile(.99), "max": ordered[-1],
    }
    if milliseconds:
        result.update(above50=sum(value > 50 for value in ordered), above100=sum(value > 100 for value in ordered))
    return result


def load_json(path):
    return json.loads(path.read_text(encoding="utf-8-sig")) if path else {}


def first_file(*paths):
    return next((path for path in paths if path.is_file()), None)


def files(source):
    if source.is_file():
        root = source.parent.parent if source.name == "probe.json" and source.parent.name == "captures" else source.parent
    elif source.is_dir():
        root = source
    else:
        raise ValueError(f"{source} does not exist")
    nested = root / root.name
    return {
        "log": first_file(root / "client.log", nested / "client.log"),
        "frames": first_file(root / "frames.csv", nested / "frames.csv"),
        "offline": first_file(root / "runtime.json", nested / "runtime.json"),
        "native": first_file(root / "probe.json", root / "captures/probe.json", nested / "captures/probe.json", nested / "probe.json"),
        "metadata": first_file(root / "verification.json", root / "initial/result.json", root / "result.json"),
        "spec": first_file(root / "steps.json", root / "route.json", root.parent / "route.json", nested / "steps.json"),
    }


def event(when, modulo, line, first):
    return {"logTimestamp": when.isoformat(timespec="milliseconds"), "sinceFirstStampedLogSeconds": (when - first).total_seconds(),
            "logFrameModulo1000": modulo, "line": line}


def parse_log(path):
    scopes, budget_batches = [], []
    phases, probe_steps, markers, sample_events = {}, {}, {}, {}
    first = phase = None
    if path:
        with path.open(encoding="utf-8-sig", errors="replace") as stream:
            for number, line in enumerate(stream, 1):
                stamped = TIMESTAMP.match(line)
                if not stamped:
                    continue
                stamp, slot, message = stamped.groups()
                try:
                    when = datetime.strptime(stamp, "%Y.%m.%d-%H.%M.%S:%f")
                except ValueError:
                    continue
                if first is None:
                    first = when
                if match := PHASE.search(message):
                    phase = match[1]
                    phases.setdefault(phase, {})["start"] = event(when, int(slot), number, first)
                if match := SETTLED.search(message):
                    phases.setdefault(match[1], {})["settled"] = {
                        **event(when, int(slot), number, first), "secondsInPhase": float(match[2]), "tiles": int(match[3]),
                    }
                if match := SAMPLE.search(message):
                    sample_events[match[1], int(match[2])] = event(when, int(slot), number, first)
                if match := PROBE_STEP.search(message):
                    index = int(match[1])
                    phase = f"{index}:{match[2]}"
                    probe_steps[index] = {"op": match[2], **event(when, int(slot), number, first)}
                if match := SCOPE.search(message):
                    frame = int(match[3]) if match[3] else None
                    scopes.append({"stage": match[1], "ms": float(match[2]), "engineFrame": frame if frame != NO_FRAME else None,
                                   "thread": "worker" if frame == NO_FRAME else "game" if frame is not None else "unavailable",
                                   "phase": phase, **event(when, int(slot), number, first)})
                if match := BUDGET.search(message):
                    budget_batches.append({"jobs": int(match[1]), "terrain": int(match[2]), "ms": float(match[3]),
                                           "engineFrame": int(match[4]), "phase": phase, **event(when, int(slot), number, first)})
                for key, needle in (
                    ("initialTilesQueued", "Initial load: "),
                    ("engineInitEnd", "Leaving FEngineLoop::Init()"),
                    ("spawnTeleport", "Teleported to spawn:"),
                    ("autoTimersArmed", "Auto timers armed after initial terrain load"),
                ):
                    if key not in markers and needle in message:
                        markers[key] = event(when, int(slot), number, first)
                if "initialTerrainTilesLoaded" not in markers and (match := INITIAL_TILE.search(message)):
                    if int(match[3]) >= int(match[4]) > 0:
                        markers["initialTerrainTilesLoaded"] = {
                            **event(when, int(slot), number, first), "reportedTiles": int(match[3]), "expectedTiles": int(match[4]),
                        }
    return scopes, budget_batches, phases, probe_steps, markers, sample_events


def stream_summary(scopes, batches):
    by_stage = defaultdict(list)
    for row in scopes:
        by_stage[row["stage"]].append(row)
    work = defaultdict(Counter)
    batch_count = 0
    for row in batches:
        batch_count += 1
        frame = work[row["engineFrame"]]
        frame["jobs"] += row["jobs"]
        frame["terrain"] += row["terrain"]
        frame["ms"] += row["ms"]
    return {
        "stages": {
            stage: {"durationMs": summaries((row["ms"] for row in rows), milliseconds=True),
                    "threads": dict(Counter(row["thread"] for row in rows)), "worstLogEvent": max(rows, key=lambda row: row["ms"])}
            for stage, rows in sorted(by_stage.items())
        },
        "budget": {
            "batches": batch_count, "framesWithWork": len(work),
            "jobs": sum(frame["jobs"] for frame in work.values()), "terrainUploads": sum(frame["terrain"] for frame in work.values()),
            "maxJobsInFrame": max((frame["jobs"] for frame in work.values()), default=None),
            "maxTerrainUploadsInFrame": max((frame["terrain"] for frame in work.values()), default=None),
            "frameWorkMs": summaries((frame["ms"] for frame in work.values()), milliseconds=True),
        } if batch_count else None,
    }


def finite(string, column, line):
    if not string:
        return None
    result = float(string)
    if not math.isfinite(result) or result < 0:
        raise ValueError(f"invalid {column} at CSV line {line}")
    return result


def load_frames(path):
    phases = defaultdict(list)
    with path.open(encoding="utf-8-sig", newline="") as stream:
        reader = csv.DictReader(stream)
        if not {"phase", "kind", "elapsedSeconds", "wallFrameMs"}.issubset(reader.fieldnames or []):
            raise ValueError(f"unrecognized frame CSV header in {path}")
        for line, row in enumerate(reader, 2):
            if not row["phase"] or row["kind"] not in ("ordinary", "diagnostic"):
                raise ValueError(f"unrecognized phase or frame kind at {path}:{line}")
            result = {"phase": row["phase"], "kind": row["kind"], "csvLine": line}
            for column in ("elapsedSeconds", *OFFLINE_COLUMNS, *FRAME_TIMESTAMPS):
                value = finite(row.get(column), column, line)
                if value is not None:
                    result[column] = value
            for column in ("engineFrame", "previousSampleFrame"):
                if value := row.get(column):
                    if not value.isascii() or not value.isdecimal():
                        raise ValueError(f"invalid {column} at {path}:{line}")
                    result[column] = int(value)
            if "wallFrameMs" not in result or "elapsedSeconds" not in result:
                raise ValueError(f"missing wall frame or elapsed time at {path}:{line}")
            phases[row["phase"]].append(result)
    return phases


def frame_summary(rows):
    ordinary = [row for row in rows if row["kind"] == "ordinary"]
    diagnostic = [row for row in rows if row["kind"] == "diagnostic"]
    return {
        "ordinary": {column: values for column in OFFLINE_COLUMNS if (values := summaries(
            (row[column] for row in ordinary if column in row), milliseconds=column.endswith("Ms")))},
        "diagnosticWallFrameMs": summaries((row["wallFrameMs"] for row in diagnostic), milliseconds=True),
        "worstOrdinaryFrame": max(ordinary, key=lambda row: row["wallFrameMs"], default=None),
        "kindCounts": {kind: len(subset) for kind, subset in (("ordinary", ordinary), ("diagnostic", diagnostic))},
    }


def wall_segments(row):
    start = row.get("intervalStartSinceSetupMs")
    end = row.get("intervalEndSinceSetupMs")
    if start is None or end is None:
        return None
    begin = row.get("gameBeginSinceSetupMs")
    previous_end = row.get("lastGameEndSinceSetupMs")
    setup_end = row.get("initialSetupEndSinceSetupMs")
    chunks = {}
    has_begin = begin is not None and start <= begin <= end
    if setup_end is not None and start <= setup_end <= (begin if has_begin else end):
        chunks["setup"] = setup_end - start
        if has_begin:
            chunks["setupEndToGameBegin"] = begin - setup_end
        else:
            chunks["setupEndToSample"] = end - setup_end
    elif previous_end is not None and start <= previous_end <= (begin if has_begin else end):
        chunks["previousSampleToLastGameEnd"] = previous_end - start
        if has_begin:
            chunks["lastGameEndToGameBegin"] = begin - previous_end
        else:
            chunks["lastGameEndToSample"] = end - previous_end
    elif has_begin:
        chunks["intervalStartToGameBegin"] = begin - start
    if has_begin:
        chunks["gameBeginToSample"] = end - begin
    return chunks


def frame_detail(row, scopes_by_frame, budgets_by_frame, sample_events):
    engine_frame = row.get("engineFrame")
    sample_log = sample_events.get((row["phase"], engine_frame))
    detail = {"sample": row, "wallSegmentsMs": wall_segments(row), "sampleLog": sample_log}
    if engine_frame is not None:
        frames = dict.fromkeys((row.get("previousSampleFrame"), engine_frame))
        detail["streamingLogByFrame"] = [
            {"engineFrame": frame,
             "scopes": [scope for scope in scopes_by_frame[frame] if not sample_log or scope["line"] < sample_log["line"]],
             "batches": [batch for batch in budgets_by_frame[frame] if not sample_log or batch["line"] < sample_log["line"]]}
            for frame in frames if frame is not None
        ]
    return detail


def offline(paths, log_phases, markers, scopes, budgets, sample_events):
    report = load_json(paths["offline"])
    raw = load_frames(paths["frames"]) if paths["frames"] else {}
    snapshots = {row["name"]: row for row in report.get("steps", [])}
    phases = {}
    through_snapshot = []
    all_snapshots_identified = bool(raw)
    for name in dict.fromkeys((*raw, *snapshots, *log_phases)):
        snapshot = snapshots.get(name, {})
        timeline = log_phases.get(name, {})
        phase = frame_summary(raw[name]) if name in raw else {"ordinary": snapshot.get("ordinary", {}), "kindCounts": {}}
        ordinary = [row for row in raw.get(name, []) if row["kind"] == "ordinary"]
        count = snapshot.get("ordinary", {}).get("wallFrameMs", {}).get("samples")
        if isinstance(count, int) and 0 < count <= len(ordinary):
            through_snapshot.extend(ordinary[:count])
            phase["throughSnapshot"] = frame_summary(ordinary[:count])
        elif ordinary:
            all_snapshots_identified = False
        phase.update({"snapshot": {key: snapshot[key] for key in SNAPSHOT if key in snapshot},
                      "runtimeOrdinaryAtSnapshot": snapshot.get("ordinary"), "log": timeline,
                      "secondsToSettled": snapshot.get("secondsToSettled", timeline.get("settled", {}).get("secondsInPhase")),
                      "streaming": stream_summary((row for row in scopes if row["phase"] == name),
                                                  (row for row in budgets if row["phase"] == name))})
        phases[name] = phase
    initial = next(iter(phases.values()), {})
    all_rows = [row for rows in raw.values() for row in rows]
    first = all_rows[0] if all_rows else None
    scopes_by_frame = defaultdict(list)
    budgets_by_frame = defaultdict(list)
    for row in scopes:
        if row["engineFrame"] is not None:
            scopes_by_frame[row["engineFrame"]].append(row)
    for row in budgets:
        budgets_by_frame[row["engineFrame"]].append(row)
    slow = sorted((row for row in all_rows[1:] if row["wallFrameMs"] > 50), key=lambda row: row["csvLine"])
    initial_start = initial.get("log", {}).get("start", {}).get("sinceFirstStampedLogSeconds")
    engine_init_end = markers.get("engineInitEnd", {}).get("sinceFirstStampedLogSeconds")
    log_start_to_engine_init_end = None
    if initial_start is not None and engine_init_end is not None and initial_start <= engine_init_end:
        log_start_to_engine_init_end = (engine_init_end - initial_start) * 1000
    return {"mode": "offline", "passed": report.get("passed"), "phases": phases,
            "frames": frame_summary(all_rows) if raw else None,
            "framesThroughSettledSnapshots": frame_summary(through_snapshot) if all_snapshots_identified and through_snapshot else None,
            "firstReady": {"markers": markers, "firstSettledSecondsInPhase": initial.get("secondsToSettled"),
                           "firstSettledLog": initial.get("log", {}).get("settled"), "controllableFrame": None},
            "firstSample": frame_detail(first, scopes_by_frame, budgets_by_frame, sample_events) if first else None,
            "initialPhaseStartToEngineInitEndLogMs": log_start_to_engine_init_end,
            "laterSamplesAbove50Ms": [frame_detail(row, scopes_by_frame, budgets_by_frame, sample_events) for row in slow]}


def observed_wait(steps, logged, op):
    valid = next((index for index, row in enumerate(steps) if row.get("op") == op), None)
    index = valid if valid is not None else next((index for index, row in logged.items() if row["op"] == op), None)
    if index is None:
        return None
    start = logged.get(index)
    following = logged.get(index + 1)
    duration = steps[valid].get("seconds") if valid is not None else None
    end_seconds = start["sinceFirstStampedLogSeconds"] + duration if start and duration is not None else None
    return {"step": index, "probePollSeconds": duration, "startLog": start,
            "observedSinceFirstStampedLogSecondsApprox": end_seconds, "followingStepLogUpperBound": following}


def native(paths, logged, markers, scopes, budgets):
    report = load_json(paths["native"])
    spec = load_json(paths["spec"])
    timing = report.get("firstControlTiming", {})
    steps = report.get("steps", [])
    ranges = {}
    for index, row in enumerate(steps):
        if row.get("op") != "profile":
            continue
        frames = row.get("profile", {})
        source_steps = spec.get("steps", [])
        source = source_steps[index] if index < len(source_steps) else {}
        ranges[f"profile-{len(ranges) + 1:02d}"] = {
            "step": index, "label": row.get("label") or source.get("label"), "position": source.get("position"),
            "seconds": row.get("seconds"), "frames": frames, "privateMiB": row.get("privateMiB"), "workingSetMiB": row.get("workingSetMiB"),
            "startLog": logged.get(index), "nextStepLog": logged.get(index + 1),
            "streaming": stream_summary((value for value in scopes if value["phase"] == f"{index}:profile"),
                                        (value for value in budgets if value["phase"] == f"{index}:profile")),
        }
    timed = [(key, row["frames"]["frameMs"]) for key, row in ranges.items() if "frameMs" in row["frames"]]
    worst = max(timed, key=lambda pair: pair[1]["max"], default=None)
    return {
        "mode": "native", "passed": report.get("passed"), "completedSteps": report.get("completedSteps"),
        "ops": [step.get("op") for step in steps], "profiles": ranges,
        "profiledFrameCount": sum(metric["samples"] for _, metric in timed) if timed else None,
        "largestProfileP99Ms": max((metric["p99"] for _, metric in timed if "p99" in metric), default=None),
        "profiledAbove50Ms": sum(metric["above50"] for _, metric in timed) if timed and all("above50" in metric for _, metric in timed) else None,
        "worstProfiledFrame": {"profile": worst[0], "ms": worst[1]["max"]} if worst else None,
        "firstReady": {"markers": markers, "world": observed_wait(steps, logged, "wait_world"),
                       "floor": observed_wait(steps, logged, "wait_floor"),
                       "controllableFrame": timing.get("firstControllable"), "exactNativeTimings": timing},
    }


def run(path):
    paths = files(path)
    scopes, budgets, phases, probe_steps, markers, sample_events = parse_log(paths["log"])
    if paths["frames"] or paths["offline"] or phases:
        output = offline(paths, phases, markers, scopes, budgets, sample_events)
    elif paths["native"] or probe_steps:
        output = native(paths, probe_steps, markers, scopes, budgets)
    else:
        raise ValueError(f"No supported frame records or UE timing markers found in {path}")
    meta = load_json(paths["metadata"])
    output.update({
        "path": str(path), "files": {key: str(value) for key, value in paths.items() if value},
        "metadata": {key: meta[key] for key in ("sha256", "runtimeSha256", "specSha256", "cacheMode", "screenshots", "wallSeconds")
                     if key in meta},
        "streaming": stream_summary(scopes, budgets),
    })
    return output


def value_at(root, *keys):
    for key in keys:
        if not isinstance(root, dict):
            return None
        root = root.get(key)
    return root


def differences(a, b):
    result = {}

    def add(metric, left, right):
        if left is not None or right is not None:
            result[metric] = {"first": left, "second": right, "delta": right - left if left is not None and right is not None else None}

    def compare(metric, *keys):
        add(metric, value_at(a, *keys), value_at(b, *keys))

    compare("tileFinalization count", "streaming", "stages", "finalizeTile", "durationMs", "samples")
    compare("tileFinalization p99 (ms)", "streaming", "stages", "finalizeTile", "durationMs", "p99")
    compare("tileFinalization max (ms)", "streaming", "stages", "finalizeTile", "durationMs", "max")
    for metric in ("framesWithWork", "jobs", "terrainUploads", "maxJobsInFrame", "maxTerrainUploadsInFrame"):
        compare(metric, "streaming", "budget", metric)
    if a["mode"] == "offline":
        compare("first settled in initial phase (s)", "firstReady", "firstSettledSecondsInPhase")
        compare("first sampled interval (ms)", "firstSample", "sample", "wallFrameMs")
        compare("initial phase start to engine init end, log (ms)", "initialPhaseStartToEngineInitEndLogMs")
        for label, key in (("initial setup", "setup"), ("setup end to game frame begin", "setupEndToGameBegin"),
                           ("game frame begin to first sample", "gameBeginToSample")):
            compare(f"{label}, wall (ms)", "firstSample", "wallSegmentsMs", key)
        for stat in ("p99", "max", "above50", "above100"):
            compare(f"ordinary frame {stat}", "frames", "ordinary", "wallFrameMs", stat)
        for stat in ("samples", "p99", "max"):
            compare(f"ordinary frame {stat} through settled snapshots", "framesThroughSettledSnapshots", "ordinary", "wallFrameMs", stat)
        for kind in ("ordinary", "diagnostic"):
            compare(f"{kind} frame count", "frames", "kindCounts", kind)
    else:
        for op in ("world", "floor"):
            compare(f"wait_{op} poll (s)", "firstReady", op, "probePollSeconds")
            compare(f"wait_{op} observed since first stamped log (approx s)", "firstReady", op, "observedSinceFirstStampedLogSecondsApprox")
            compare(f"wait_{op} following step since first stamped log (upper marker s)", "firstReady", op,
                    "followingStepLogUpperBound", "sinceFirstStampedLogSeconds")
        for marker in ("firstControllable", "firstGroundedControllable", "waitWorld", "waitFloor"):
            for field in ("engineFrame", "sinceProcessStartMs", "sinceLoginVerifyWorldMs"):
                compare(f"{marker} {field}", "firstReady", "exactNativeTimings", marker, field)
        compare("profiled frame count", "profiledFrameCount")
        compare("largest per-profile p99 (ms)", "largestProfileP99Ms")
        compare("profiled frames above 50 ms", "profiledAbove50Ms")
        compare("worst profiled frame (ms)", "worstProfiledFrame", "ms")
    return result


def fmt(value):
    if value is None:
        return "n/a"
    if isinstance(value, float):
        return f"{value:.3f}"
    return str(value)


def print_summary(a, b, delta):
    print(f"# {a['mode'].capitalize()} performance")
    for label, record in (("A", a), ("B", b)):
        print(f"\n- {label} `{record['path']}` (passed {fmt(record['passed'])})")
        if record["metadata"]:
            print("  " + ", ".join(f"{key}={value}" for key, value in record["metadata"].items()))
    print("\n| Metric | A | B | B - A |\n|---|---:|---:|---:|")
    for key, row in delta.items():
        print(f"| {key} | {fmt(row['first'])} | {fmt(row['second'])} | {fmt(row['delta'])} |")

    group = "phases" if a["mode"] == "offline" else "profiles"
    print(f"\n| {group.title()} | A frames | B frames | A p99 ms | B p99 ms | A max ms | B max ms | A draw p99 | B draw p99 |")
    print("|---|---:|---:|---:|---:|---:|---:|---:|---:|")
    column = ("ordinary", "wallFrameMs") if group == "phases" else ("frames", "frameMs")
    for key in dict.fromkeys((*a[group], *b[group])):
        rows = (a[group].get(key), b[group].get(key))
        entries = [fmt(value_at(row, *column, metric)) for metric in ("samples", "p99", "max") for row in rows]
        entries.extend(fmt(value_at(row, column[0], "drawCalls", "p99")) for row in rows)
        print(f"| {key} | " + " | ".join(entries) + " |")
    for label, record in (("A", a), ("B", b)):
        if record["mode"] == "offline":
            worst = value_at(record, "frames", "worstOrdinaryFrame")
            if worst:
                print(f"\n- {label} worst ordinary frame {worst['wallFrameMs']:.3f} ms in {worst['phase']} at phase time "
                      f"{worst['elapsedSeconds']:.3f} s, CSV line {worst['csvLine']}, engine frame {fmt(worst.get('engineFrame'))}.")
        else:
            worst = record["worstProfiledFrame"]
            if worst:
                step = record["profiles"][worst["profile"]]["step"]
                print(f"\n- {label} worst sampled frame {worst['ms']:.3f} ms in {worst['profile']}, probe step {step}.")
        worst_tile = value_at(record, "streaming", "stages", "finalizeTile", "worstLogEvent")
        if worst_tile:
            print(f"- {label} worst tile finalization {worst_tile['ms']:.3f} ms, log line {worst_tile['line']}"
                  f", engine frame {fmt(worst_tile['engineFrame'])}, phase {fmt(worst_tile['phase'])}.")
    if a["mode"] == "offline":
        print("\nThe first interval starts during test-scene setup. Timing segments are wall-clock markers. "
              "Game, render, GPU and present counters are observations of the engine pipeline. "
              "The JSON includes game-thread streaming scopes by frame for the first sample and later intervals above 50 ms.")
    print("\nUse matched builds, scenarios and cache arrangements. See Docs/RenderingChecks.md for sampling limits.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("first", type=Path)
    parser.add_argument("second", type=Path)
    parser.add_argument("--json", type=Path, help="write the detailed comparison JSON")
    args = parser.parse_args()
    try:
        a = run(args.first)
        b = run(args.second)
        if a["mode"] != b["mode"]:
            raise ValueError("Compare two runs from the same mode")
        delta = differences(a, b)
        print_summary(a, b, delta)
        if a["passed"] is False or b["passed"] is False:
            print("\nA run failed. Its timings describe only the work it reached.")
        if (a["mode"] == "native" and a["ops"] != b["ops"]) or (
            a["mode"] == "offline" and list(a["phases"]) != list(b["phases"])
        ):
            print("\nThe phase or step sequence differs. Treat the results as a diagnostic comparison.")
        for key in ("specSha256", "cacheMode", "screenshots"):
            left, right = a["metadata"].get(key), b["metadata"].get(key)
            if left is not None and right is not None and left != right:
                print(f"\nThe runs differ in {key}.")
        if args.json:
            args.json.write_text(json.dumps({"first": a, "second": b, "differences": delta}, indent=2) + "\n", encoding="utf-8")
    except (OSError, ValueError, TypeError, KeyError) as error:
        parser.exit(2, f"{error}\n")


if __name__ == "__main__":
    main()
