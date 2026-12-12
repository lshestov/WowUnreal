"""Aggregate opcode-only evidence from completed, owned native gameplay runs."""
import argparse
from collections import Counter
import json
from pathlib import Path
import re


PREFIX = rb"^\[[^\]\r\n]+\]\[ *\d+\]"
AUDIT = re.compile(PREFIX + rb"LogWowPacketAudit: (?:Display: )?channel=(world|auth) direction=(tx|rx) opcode=0x([0-9A-Fa-f]+)(?: bytes=(\d+))?\s*$")
OLD_RX = re.compile(PREFIX + rb"LogWowWorld: (?:Verbose: )?Recv (?:unencrypted )?opcode=0x([0-9A-Fa-f]+) size=(\d+)\s*$")
NO_HANDLER = re.compile(PREFIX + rb"LogWowPacket: Verbose: Unhandled opcode 0x([0-9A-Fa-f]+)\b")
PACKET_VERBOSE = re.compile(PREFIX + rb"LogWowPacket: (?:Very)?Verbose:")
RUN = re.compile(r"run-\d{8}-\d{6}-\d{3}")
WORLD_ENTRY = [
    ("auth", "tx", 0x00), ("auth", "rx", 0x00), ("auth", "tx", 0x01), ("auth", "rx", 0x01),
    ("auth", "tx", 0x10), ("auth", "rx", 0x10), ("world", "rx", 0x01EC), ("world", "tx", 0x01ED),
    ("world", "rx", 0x01EE), ("world", "tx", 0x0037), ("world", "rx", 0x003B), ("world", "tx", 0x003D),
    ("world", "rx", 0x0236),
]


def read_run(folder, current):
    probe_path = folder / "probe.json"
    if current and not probe_path.is_file():
        probe_path = folder / "captures/probe.json"
    if not probe_path.is_file():
        return None
    probe = json.loads(probe_path.read_text(encoding="utf-8-sig"))
    if probe.get("passed") is not True:
        return None
    counts = {}
    unhandled = Counter()
    saw_verbose_dispatch = False
    entry_lines = []
    with (folder / "client.log").open("rb") as log:
        for line_no, line in enumerate(log, 1):
            match = (AUDIT if current else OLD_RX).match(line)
            if match:
                if current:
                    channel, direction, opcode, size = match.groups()
                    key = channel.decode(), direction.decode(), int(opcode, 16)
                    length = int(size) if size is not None else None
                    if (key[0] == "auth") != (length is None):
                        raise ValueError(f"{folder.name}:{line_no}: invalid audit size")
                else:
                    opcode, size = match.groups()
                    key = "world", "rx", int(opcode, 16)
                    length = int(size) - 2
                if length is not None and length < 0:
                    raise ValueError(f"{folder.name}:{line_no}: negative payload size")
                if current and len(entry_lines) < len(WORLD_ENTRY) and key == WORLD_ENTRY[len(entry_lines)]:
                    entry_lines.append(line_no)
                item = counts.setdefault(key, {"count": 0, "sizes": Counter(), "first": line_no})
                item["count"] += 1
                if length is not None:
                    item["sizes"][length] += 1
            else:
                if not saw_verbose_dispatch and PACKET_VERBOSE.match(line):
                    saw_verbose_dispatch = True
                missing = NO_HANDLER.match(line)
                if missing:
                    unhandled[int(missing[1], 16)] += 1
    return counts, unhandled if saw_verbose_dispatch else None, entry_lines


def read_receipt(folder):
    receipt = json.loads((folder / "result.json").read_text(encoding="utf-8-sig"))
    if (not all(receipt.get(k) is True for k in ("auditEnabled", "nativeRoutePassed", "ownedFixtureClosed",
                                                  "credentialsRemoved", "preexistingStateMatched", "runtimeUnchanged"))
            or receipt.get("rejectedMetadataRows") != 0):
        raise ValueError(f"{folder}: incomplete or failed native route")
    build = receipt["runtimeSha256"].upper()
    if not re.fullmatch(r"[0-9A-F]{64}", build):
        raise ValueError(f"{folder}: invalid build hash")
    counts, entry_lines = {}, []
    with (folder / "packets.tsv").open(encoding="utf-8-sig") as stream:
        if stream.readline().rstrip() != "channel\tdirection\topcode\tbody_bytes":
            raise ValueError(f"{folder}: unexpected transcript columns")
        for number, line in enumerate(stream, 2):
            channel, direction, code, size = line.rstrip("\r\n").split("\t")
            if channel not in ("auth", "world") or direction not in ("rx", "tx") or (channel == "auth") != (size == ""):
                raise ValueError(f"{folder}:{number}: invalid transcript row")
            key = channel, direction, int(code, 16)
            if len(entry_lines) < len(WORLD_ENTRY) and key == WORLD_ENTRY[len(entry_lines)]:
                entry_lines.append(number)
            item = counts.setdefault(key, {"count": 0, "sizes": Counter(), "first": number})
            item["count"] += 1
            if size:
                item["sizes"][int(size)] += 1
    expected = {(r["channel"], r["direction"], int(r["opcode"], 16)): r["count"] for r in receipt["packets"]}
    if expected != {k: v["count"] for k, v in counts.items()} or sum(expected.values()) != receipt["metadataRows"]:
        raise ValueError(f"{folder}: transcript differs from native receipt")
    return (counts, None, entry_lines), build


def collect(folders, current, root):
    total = {}
    runs = []
    skipped = Counter()
    for folder in sorted(folders):
        build = None
        try:
            if current and (folder / "result.json").is_file():
                found, build = read_receipt(folder)
            else:
                found = read_run(folder, current)
        except (UnicodeError, json.JSONDecodeError):
            if current:
                raise
            skipped["invalid historical probe"] += 1
            continue
        if found is None:
            if current:
                raise ValueError(f"No passed probe: {folder}")
            skipped["missing or unsuccessful probe"] += 1
            continue
        counts, unhandled, entry_lines = found
        if current and not counts:
            raise ValueError(f"No dedicated audit events: {folder}")
        if not counts:
            skipped["no labeled socket frames"] += 1
            continue
        path = (folder / ("packets.tsv" if build else "client.log")).resolve().relative_to(root).as_posix()
        run_info = {"run": folder.name, "frames": sum(x["count"] for x in counts.values())}
        login_count = counts.get(("auth", "tx", 0x00), {}).get("count", 0)
        if current:
            run_info["full_login_order_observed"] = len(entry_lines) == len(WORLD_ENTRY)
            # Lines refer to the selected source. Native receipts use the exported TSV.
            run_info["login_order_tsv_lines" if build else "login_order_log_lines"] = entry_lines
            run_info["source"] = path
            run_info["build_sha256"] = build
            run_info["auth_logon_requests"] = login_count
        runs.append(run_info)
        for key, value in counts.items():
            item = total.setdefault(key, {"count": 0, "runs": 0, "sizes": Counter(), "unhandled_log_count": None,
                                          "frames_by_build": Counter(), "current_single_login_frames": 0,
                                          "first": {"path": path, "line": value["first"]}})
            item["count"] += value["count"]
            item["sizes"].update(value["sizes"])
            item["runs"] += 1
            if build:
                item["frames_by_build"][build] += value["count"]
            if current and login_count == 1:
                item["current_single_login_frames"] += value["count"]
            if key[:2] == ("world", "rx") and unhandled is not None:
                item["unhandled_log_count"] = (item["unhandled_log_count"] or 0) + unhandled[key[2]]
    rows = [{"channel": channel, "direction": direction, "opcode": opcode, **info}
            for (channel, direction, opcode), info in sorted(total.items())]
    return {"runs": runs, "skipped": skipped, "observations": rows}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument("--run", action="append", type=Path, help="Successful native run with -WowPacketAudit. Repeat for each run.")
    group.add_argument("--history-through", help="Inclusive last run name for older partial inbound logging.")
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[4])
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    root = args.root.resolve()
    if args.run:
        folders = [(root / folder).resolve() for folder in args.run]
        if len(folders) != len(set(folders)):
            parser.error("Duplicate native run")
    else:
        if not RUN.fullmatch(args.history_through):
            parser.error("Invalid last historical run name")
        folders = [p for p in (root / "logs/wowunreal-gameplay").glob("run-*")
                   if p.is_dir() and RUN.fullmatch(p.name) and p.name <= args.history_through
                   and (p / "client.log").is_file()]
    output = collect(folders, bool(args.run), root)
    output["scope"] = ("Current native client, completed world frames and recognized auth exchanges" if args.run else
                       "Historical successful native runs, labeled inbound world frames only. Socket-special cases and other directions are omitted.")
    output["schema_version"] = 1
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(output, indent=2) + "\n", encoding="utf-8")
    print(f"{len(output['runs'])} runs, {len(output['observations'])} distinct directional opcodes")


if __name__ == "__main__":
    main()
