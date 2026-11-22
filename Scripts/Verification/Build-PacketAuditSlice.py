"""Publish a dated audit slice from accepted, build-matched native route receipts."""

import argparse
import hashlib
from html import escape
import json
from pathlib import Path
import subprocess
import sys


SCRIPTS = Path(__file__).resolve().parent
ROOT = SCRIPTS.parents[3]
RESTORED = ("ownedFixtureClosed", "credentialsRemoved", "preexistingStateMatched", "runtimeUnchanged", "realmOffline")


def read(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def write(path, data):
    path.write_text(json.dumps(data, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def relative(path):
    return path.resolve().relative_to(ROOT).as_posix()


def require(condition, message):
    if not condition:
        raise ValueError(message)


def run(script, *args):
    subprocess.run([sys.executable, str(SCRIPTS / script), *map(str, args)], cwd=ROOT, check=True)


def route_manifest(folder, install):
    path = folder / "result.json"
    route = read(path)
    sha = install["installedRuntimeSha256"].lower()
    require(route["accepted"] is True and route["baseline"] is False and route["routeExit"] == 0
            and all(route[key] is True for key in RESTORED), f"{path}: route or cleanup not accepted")
    require(route["runtimeSha256"].lower() == sha and route["sourceRevision"] == install["sourceRevision"],
            f"{path}: runtime SHA or source revision does not match the install")
    scenario = SCRIPTS / route["spec"]
    require(scenario.parent == SCRIPTS and route["specSha256"].lower() == digest(scenario),
            f"{path}: mismatched scenario")
    names = ("initial", "relog") if read(scenario).get("qaRelogSteps") else ("initial",)
    require(len(route["sessions"]) == len(names), f"{path}: missing session")
    sessions = []
    for name, aggregate in zip(names, route["sessions"]):
        session_path, trace = folder / name / "result.json", folder / name / "packets.tsv"
        receipt = read(session_path)
        require(all(receipt[key] == value for key, value in aggregate.items()), f"{session_path}: receipt mismatch")
        require(receipt["nativeProcessExit"] == 0 and receipt["nativeRoutePassed"] is True
                and receipt["nativeClientLog"]["status"] == "clean" and receipt["auditEnabled"] is True
                and receipt["plannedSteps"] == receipt["reportedSteps"] > 0
                and receipt["metadataRows"] > 0 and receipt["rejectedMetadataRows"] == 0
                and receipt["checks"] and all(value is True for value in receipt["checks"].values())
                and receipt["runtimeSha256"].lower() == sha,
                f"{session_path}: incomplete or failed native evidence")
        sessions.append({"name": f"{folder.name}/{name}", "receipt": relative(session_path), "trace": relative(trace),
                         "trace_sha256": digest(trace), "steps": receipt["reportedSteps"], "frames": receipt["metadataRows"],
                         "checks": receipt["checks"]})
    return {"route_type": route["route"], "receipt": relative(path), "scenario": relative(scenario),
            "scenario_sha256": route["specSha256"], "sessions": sessions}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--phase", type=Path, required=True, help="Audit slice directory relative to repository root")
    parser.add_argument("--install", type=Path, required=True)
    parser.add_argument("--stage", type=Path, required=True)
    parser.add_argument("--editor", type=Path, required=True)
    parser.add_argument("--editor-index", type=Path, required=True)
    parser.add_argument("--route", action="append", type=Path, required=True,
                        help="Accepted route directory. Repeat for each route in this installed slice.")
    args = parser.parse_args()
    phase = (ROOT / args.phase).resolve()
    require(phase.name.startswith("phase") and phase.name.removeprefix("phase").isdigit(),
            "Use a numbered phase directory")
    out = phase / "matrix"
    install_path, stage_path = phase / args.install, phase / args.stage
    editor_path, index_path = phase / args.editor, phase / args.editor_index
    install, stage, editor, index = map(read, (install_path, stage_path, editor_path, index_path))
    sha = install["installedRuntimeSha256"].lower()
    exe = ROOT / "runtime/client-wowunreal/WowUnreal/Binaries/Win64/WowUnreal.exe"
    require(digest(exe) == sha, "Selected executable is no longer installed")
    require(stage["sourceRevision"] == install["sourceRevision"] and stage["releaseReady"] is True
            and not stage["unexpectedSourceDifferences"]
            and stage["normalizedSourceManifestSha256"] == stage["normalizedStagedManifestSha256"],
            "Staging receipt does not confirm the runtime source manifest")
    for entry in stage["stagedChanges"]:
        if not entry["path"].startswith(("Source/", "Content/", "Config/")):
            continue
        require(digest(SCRIPTS.parents[1] / entry["path"]) == entry["source"].lower(),
                f"Staged runtime source changed since the build: {entry['path']}")
    require(editor["editorNetworkSha256"].lower() == install["editorNetworkSha256"].lower()
            and editor["exitCode"] == 0 and editor["failed"] == editor["notRun"] == editor["inProcess"] == 0
            and editor["testCount"] == len(index["tests"]), "Editor receipt/index differ from installation")

    routes = [route_manifest(phase / route, install) for route in args.route]
    sessions = {session["trace"]: session for route in routes for session in route["sessions"]}
    require(len(sessions) == sum(len(route["sessions"]) for route in routes), "Repeated route path")
    history = phase.parent / "historical.json"
    world, checks, current = (out / f"{name}.json" for name in ("world", "checks", "current"))
    shapes, ledger = SCRIPTS / "PacketShapeContracts.json", SCRIPTS / "Fixtures/PacketFieldReviews.json"
    run("Inventory-WorldOpcodes.py", "--output", world)
    run("Inventory-ProtocolChecks.py", "--output", checks)
    flags = [flag for trace in sessions for flag in ("--run", (ROOT / trace).parent)]
    run("Collect-PacketObservations.py", *flags, "--output", current)
    observations = read(current)
    require(len(observations["runs"]) == len(sessions), "Metadata collector omitted one or more sessions")
    for run_data in observations["runs"]:
        supplied = sessions[run_data["source"]]
        require(run_data["frames"] == supplied["frames"], f"{supplied['name']}: differing frame counts")
        run_data["run"] = supplied["name"]
    label = phase.name.removeprefix("phase")
    date = install["timestamp"]
    observations["scope"] = f"Phase {label} installation {date}. Accepted native sessions on this build only."
    write(current, observations)
    run("Report-ClientPackets.py", "--world", world, "--checks", checks, "--current", current, "--historical", history,
        "--shapes", shapes, "--field-review", ledger, "--install", install_path, "--editor", index_path, "--out", out)
    manifest = {"phase": int(label), "installation_timestamp": date, "installed_runtime_sha256": sha,
                "install_receipt": relative(install_path), "staging_receipt": relative(stage_path),
                "editor_receipt": relative(editor_path), "editor_index": relative(index_path),
                "source_revision": install["sourceRevision"], "ledger": relative(ledger), "ledger_sha256": digest(ledger),
                "shape_contracts_sha256": digest(shapes), "historical_input": relative(history), "routes": routes}
    write(out / "sources.json", manifest)
    page = out / "packets.html"
    html = page.read_text(encoding="utf-8")
    marker = "<h1>Пакеты WowUnreal</h1>"
    require(html.count(marker) == 1, "Generated report has an unexpected heading")
    heading = f'<h1>Пакеты WowUnreal · этап {label}</h1><p>Установка {escape(date)}. <a href="sources.json">Источники</a>.</p>'
    page.write_text(html.replace(marker, heading), encoding="utf-8")
    run("Reconcile-PacketCoverage.py", "--matrix-dir", out, "--output", out / "reconciliation.json")


if __name__ == "__main__":
    main()
