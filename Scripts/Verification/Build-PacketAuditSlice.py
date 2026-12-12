"""Publish a dated audit slice from accepted, build-matched native route receipts."""

import argparse
from collections import Counter
import hashlib
import json
import os
from pathlib import Path
import re
from runpy import run_path
import shutil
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


def verify_stage(stage, install, sources_root):
    require(stage["sourceRevision"] == install["sourceRevision"] and stage["releaseReady"] is True,
            "The staging receipt must be ready and belong to this installation")
    if "normalizedStagedManifestSha256" in stage:
        manifest = stage["normalizedStagedManifestSha256"]
        require(not stage["unexpectedSourceDifferences"] and stage["normalizedSourceManifestSha256"] == manifest,
                "Staging receipt does not confirm the runtime source manifest")
        for entry in stage["stagedChanges"]:
            if entry["path"].startswith(("Source/", "Content/", "Config/")):
                require(digest(sources_root / entry["path"]) == entry["source"].lower(),
                        f"Staged runtime source changed since the build: {entry['path']}")
        return manifest

    # Dated Windows receipts hash the entire staged tree, including the original QA recipes.
    # A recipe revised after packaging is checked against its native receipt in route_manifest.
    manifest = stage["stagedManifestSha256"]
    require(stage["differences"] == [] and stage["sourceManifestSha256"] == manifest == install["sourceManifestSha256"],
            "The installed and staged manifests differ")
    generated = {".git", ".claude", "Binaries", "Build", "Intermediate", "Saved", "DerivedDataCache", "__pycache__"}
    files = {}
    for folder, directories, names in os.walk(sources_root):
        directories[:] = [name for name in directories if name not in generated]
        for name in names:
            path = Path(folder) / name
            files[path.relative_to(sources_root).as_posix()] = digest(path).upper()
    for path, expected in stage["stagingLibraries"].items():
        if path in files:
            require(files.pop(path) == expected, f"Staging library changed: {path}")
    actual = hashlib.sha256(json.dumps(files, sort_keys=True).encode()).hexdigest().upper()
    require(len(files) == stage["runtimeSourceCount"] and actual == manifest,
            "Source snapshot differs from the installation. Pass its frozen tree with --client-root.")
    return manifest


def route_manifest(folder, install, source_scripts, scenario_archive):
    path = folder / "result.json"
    route = read(path)
    sha = install["installedRuntimeSha256"].lower()
    require(route["accepted"] is True and route["baseline"] is False and route["routeExit"] == 0
            and all(route[key] is True for key in RESTORED), f"{path}: route or cleanup not accepted")
    require(route["runtimeSha256"].lower() == sha and route["sourceRevision"] == install["sourceRevision"],
            f"{path}: runtime SHA or source revision does not match the install")
    scenario_name = Path(route["spec"])
    require(scenario_name.name == route["spec"], f"{path}: invalid scenario filename")
    archived = scenario_archive / folder.name / scenario_name
    expected_scenario_hash = route["specSha256"].lower()
    scenario = next((candidate for candidate in (source_scripts / scenario_name, SCRIPTS / scenario_name, archived)
                     if candidate.is_file() and digest(candidate) == expected_scenario_hash), None)
    require(scenario is not None, f"{path}: mismatched scenario")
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
    if archived != scenario:
        archived.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(scenario, archived)
    return {"route_type": route["route"], "receipt": relative(path), "scenario": relative(archived),
            "scenario_sha256": route["specSha256"], "sessions": sessions}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--phase", type=Path, required=True, help="Audit slice directory relative to repository root")
    parser.add_argument("--install", type=Path, required=True)
    parser.add_argument("--stage", type=Path, required=True)
    parser.add_argument("--frozen-stage", type=Path, help="Optional independent frozen staging hash receipt")
    parser.add_argument("--client-root", type=Path, default=SCRIPTS.parents[1],
                        help="Client source or frozen staging tree matching the install")
    parser.add_argument("--archived-executable", action="store_true",
                        help="Verify the exact packaged executable named in the installation receipt")
    parser.add_argument("--editor", type=Path, required=True)
    parser.add_argument("--editor-index", type=Path, required=True)
    parser.add_argument("--ledger", type=Path, default=SCRIPTS / "Fixtures/PacketFieldReviews.json")
    parser.add_argument("--shapes", type=Path, default=SCRIPTS / "PacketShapeContracts.json")
    parser.add_argument("--out", type=Path, default=Path("matrix"), help="Directory within the audit slice")
    parser.add_argument("--route", action="append", type=Path, required=True,
                        help="Accepted route directory. Repeat for each route in this installed slice.")
    args = parser.parse_args()
    phase = (ROOT / args.phase).resolve()
    require(phase.is_relative_to(ROOT) and re.fullmatch(r"phase[0-9]+|[0-9]{8}-[a-z0-9-]+", phase.name),
            "Use a numbered phase or dated audit directory")
    out = (phase / args.out).resolve()
    require(out.is_relative_to(phase) and out != phase, "Output must be a child of the audit directory")
    sources_root = args.client_root.resolve()
    source_scripts = sources_root / "Scripts/Verification"
    install_path, stage_path = phase / args.install, phase / args.stage
    editor_path, index_path = phase / args.editor, phase / args.editor_index
    install, stage, editor, index = map(read, (install_path, stage_path, editor_path, index_path))
    sha = install["installedRuntimeSha256"].lower()
    exe_rel = Path("WowUnreal/Binaries/Win64/WowUnreal.exe")
    binary_root = Path(install["package"]) if args.archived_executable else ROOT / "runtime/client-wowunreal"
    exe = (binary_root / exe_rel).resolve()
    require(exe.is_relative_to(ROOT) and digest(exe) == sha, "Executable does not match the installation receipt")
    stage_digest = verify_stage(stage, install, sources_root)
    if args.frozen_stage:
        freeze_path = phase / args.frozen_stage
        freeze = read(freeze_path)
        require(freeze["frozenManifestSha256"] == freeze["currentStagedManifestSha256"]
                == stage_digest and freeze["stagedInputsMatchFrozen"] is True
                and freeze["libraryHashesMatch"] is True, "Independent frozen snapshot does not match the stage")
    editor_states = Counter(test["state"] for test in index["tests"])
    require(editor["editorNetworkSha256"].lower() == install["editorNetworkSha256"].lower()
            and editor["exitCode"] == 0 and editor["inProcess"] == 0
            and editor["testCount"] == len(index["tests"])
            and editor_states["Success"] == editor["succeeded"] + editor["succeededWithWarnings"]
            and editor_states["Fail"] == editor["failed"], "Editor receipt/index differ from installation")

    scenarios = out / "scenarios"
    scenarios.mkdir(parents=True, exist_ok=True)
    routes = [route_manifest(phase / route, install, source_scripts, scenarios) for route in args.route]
    sessions = {session["trace"]: session for route in routes for session in route["sessions"]}
    require(len(sessions) == sum(len(route["sessions"]) for route in routes), "Repeated route path")
    history = phase.parent / "historical.json"
    world, checks, current = (out / f"{name}.json" for name in ("world", "checks", "current"))
    shapes, ledger = out / "shape-contracts.json", out / "field-reviews.json"
    shutil.copyfile(args.shapes, shapes)
    shutil.copyfile(args.ledger, ledger)
    run("Inventory-WorldOpcodes.py", "--client-root", sources_root, "--output", world)
    run("Inventory-ProtocolChecks.py", "--client-root", sources_root, "--output", checks)
    source_inventory = read(world)
    source_metadata = source_inventory["metadata"]
    if source_metadata["client_revision"] is None:
        source_metadata["client_revision"] = install["sourceRevision"]
        source_metadata["client_revision_origin"] = "install_receipt_base_revision"
        write(world, source_inventory)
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
        "--shapes", shapes, "--field-review", ledger, "--install", install_path, "--editor", index_path, "--out", out,
        "--json-only")
    manifest = {"phase": int(label) if label.isdigit() else label, "slice": out.name, "installation_timestamp": date, "installed_runtime_sha256": sha,
                "install_receipt": relative(install_path), "staging_receipt": relative(stage_path),
                "editor_receipt": relative(editor_path), "editor_index": relative(index_path),
                "editor_summary": {key: editor[key] for key in ("succeeded", "succeededWithWarnings", "failed", "notRun")},
                "source_revision": install["sourceRevision"], "client_source_root": relative(sources_root),
                "verified_executable": relative(exe),
                "ledger": relative(ledger), "ledger_sha256": digest(ledger),
                "shape_contracts": relative(shapes), "shape_contracts_sha256": digest(shapes),
                "historical_input": relative(history), "routes": routes}
    if args.frozen_stage:
        manifest["frozen_stage_receipt"] = relative(freeze_path)
    write(out / "sources.json", manifest)
    run("Reconcile-PacketCoverage.py", "--matrix-dir", out, "--output", out / "reconciliation.json")
    report = run_path(str(SCRIPTS / "Report-ClientPackets.py"))
    report["write_html"](read(out / "matrix.json"), read(out / "summary.json"), out, ROOT,
                         evidence=read(out / "reconciliation.json"), manifest=manifest)


if __name__ == "__main__":
    main()
