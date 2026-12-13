"""Match the observed realm identities to the player actions in 237 and 238."""

import argparse
import csv
import hashlib
import json
from pathlib import Path
import re


REPORT_LINE = re.compile(r"GameplayProbe: foreign-fishing refusal bobber=(\d+) owner=(\d+) observer=(\d+)\s*$")
BITE = re.compile(r"LogWowPacketAuditGameObject: fishing-bite guid=(\d+) animation=(\d+)\s*$")
USE = re.compile(r"LogWowPacketAuditQuest: gameobject-use guid=(\d+)\s*$")


def read(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def packets(path):
    with path.open(encoding="utf-8-sig", newline="") as stream:
        rows = csv.DictReader(stream, delimiter="\t")
        for row in rows:
            yield row["channel"], row["direction"], int(row["opcode"], 16), row["body_bytes"]


def observer_checks(native_result, probe, wire, log):
    row = probe.get("ui", {}).get("foreignFishing", {})
    ids = tuple(str(row.get(field, "")) for field in ("guid", "ownerGuid", "observerGuid"))
    good_ids = all(re.fullmatch(r"[1-9][0-9]{0,19}", value) and int(value) <= (1 << 64) - 1 for value in ids)
    lines = log.splitlines()
    identities = [match.groups() for line in lines if (match := REPORT_LINE.search(line))]
    bites = [match.groups() for line in lines if (match := BITE.search(line))]
    uses = [match[1] for line in lines if (match := USE.search(line))]
    world = [(direction, opcode, size) for channel, direction, opcode, size in wire if channel == "world"]
    return {
        "pairedNativeAccepted": native_result.get("accepted") is True and probe.get("passed") is True,
        "sameForeignObjectAndDistinctActors": good_ids and len(set(ids)) == 3 and identities == [ids],
        "readyInOwnerSessionWithSameRealmBite": row.get("ownerState") == 0 and row.get("ownerBiteRevision") == 1
            and (ids[0], "0") in bites and ("rx", 0xB3, "12") in world,
        "oneOrdinaryCast": [size for direction, opcode, size in world if (direction, opcode) == ("tx", 0x12E)] == ["10"],
        "renderedUnoccludedWorldInputMiss": all(row.get(field) is True for field in
            ("visibleMesh", "clearViewRay", "worldPressAndRelease")) and row.get("pickerGuid") == "0"
            and isinstance(row.get("pixelX"), (int, float)) and 0 <= row["pixelX"] < 1280
            and isinstance(row.get("pixelY"), (int, float)) and 0 <= row["pixelY"] < 900
            and isinstance(row.get("distanceYards"), (int, float)) and 5 < row["distanceYards"] < 100,
        "noWorldUseOrLootOnEitherConnection": bool(world) and not uses and all((direction, opcode) not in
            {("tx", 0xB1), ("rx", 0x160)} for direction, opcode, _ in world),
    }


def vehicle_checks(log):
    lines = log.splitlines()
    phase_marker = re.compile(r"(?:\[Lua\]|ScrollingMessageFrame:AddMessage:) QA_MOVE replacement-([a-z]+)\s*$")
    guid_marker = re.compile(r"QA_REPLACEMENT_GUIDS (0x[0-9A-Fa-f]{16}) (0x[0-9A-Fa-f]{16}) (0x[0-9A-Fa-f]{16})\s*$")
    control_order = re.compile(r"LogWowMovement: client-control guid=([0-9A-Fa-f]{16}) allowed=([01]) active=[0-9A-Fa-f]{16}\s*$")
    mover_ack = re.compile(r"LogWowPacketAuditMovement: set-active-mover guid=(\d+)\s*$")
    identity = {match.groups() for line in lines if (match := guid_marker.search(line))}
    if len(identity) != 1:
        raise ValueError("The probe did not report a unique set of GUIDs")
    player, engine, turret = (int(value, 16) for value in next(iter(identity)))
    if len({player, engine, turret}) != 3:
        raise ValueError("Player, engine and turret must have distinct GUIDs")

    phases = {phase: {"orders": [], "acks": []} for phase in ("board", "child", "root", "exit", "cleanup")}
    phase = None
    for line in lines:
        if match := phase_marker.search(line):
            phase = match[1]
        if phase not in phases:
            continue
        if match := control_order.search(line):
            phases[phase]["orders"].append((int(match[1], 16), int(match[2])))
        if match := mover_ack.search(line):
            phases[phase]["acks"].append(int(match[1]))

    expected = {"board": engine, "child": turret, "root": engine, "exit": player}
    expected_switch = {
        "child": [(engine, 0), (player, 1), (turret, 1)],
        "root": [(turret, 0), (player, 1), (engine, 1)],
    }
    for phase, mover in expected.items():
        if phases[phase]["acks"] != [mover]:
            raise ValueError(f"{phase}: active mover acknowledgement differs from expected")
        if phase in expected_switch and phases[phase]["orders"] != expected_switch[phase]:
            raise ValueError(f"{phase}: client control orders differ from expected")

    return {
        "distinctActors": True,
        "controlledSeatTransitions": True,
        "activeMoverAcks": True,
        "returnedToPlayerAndSummonRemoved": "QA_REPLACEMENT_CLEANUP" in log,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run", type=Path, help="Public receipt directory from Run-NativePacketChecks")
    parser.add_argument("session", type=Path, help="Private session directory containing client.log and captures")
    args = parser.parse_args()
    result = read(args.run / "result.json")
    if not result["accepted"] or not result["preexistingStateMatched"] or not result["ownedFixtureClosed"]:
        parser.error("Expected a complete disposable run")
    if args.run.name != args.session.name or args.session.parent.name != args.run.name:
        parser.error("The receipt and session must refer to the same run")
    if result["spec"] not in ("237-foreign-fishing-bobber.json", "238-vehicle-control-replacement.json"):
        parser.error("Expected route 237 or 238")
    spec = Path(__file__).with_name(result["spec"])
    if hashlib.sha256(spec.read_bytes()).hexdigest() != result.get("specSha256"):
        parser.error("The receipt predates the current scenario or uses a different input")
    log = (args.session / "client.log").read_text(encoding="utf-8-sig", errors="replace")
    if result["spec"] == "237-foreign-fishing-bobber.json":
        probe = read(args.session / "captures/probe.json")
        checks = observer_checks(result, probe, packets(args.run / "initial/packets.tsv"), log)
    else:
        checks = vehicle_checks(log)
    print(json.dumps(checks, indent=2))
    return int(not all(checks.values()))


if __name__ == "__main__":
    raise SystemExit(main())
