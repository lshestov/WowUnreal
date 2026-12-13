#!/usr/bin/env python3
"""Reconcile the remaining client directions with the paired AzerothCore sources."""

import argparse
import csv
import hashlib
import json
from collections import Counter, defaultdict
from pathlib import Path
import re
import sys


HERE = Path(__file__).resolve().parent
REVIEW_STATES = {"no_static_path", "event_only", "qa_only"}
IMPLEMENTED_STATES = {"decoded_or_dispatched", "send_path", "range_dispatch"}
HOLD_SCOPES = {"restricted", "no_effect", "unreferenced", "unconfirmed", "placeholder"}
SCOPES = HOLD_SCOPES | {"player", "conditional", "service", "alternative", "config"}
SOURCE_DIRS = ("src/server/game", "src/server/scripts", "modules")
SOURCE_SUFFIXES = {".cpp", ".h", ".hpp", ".cc", ".inl", ".ipp"}
HISTORICAL_FIELDS = ("fields", "server", "ui", "priorReceipt", "priorBinary")
REGISTRATION = re.compile(
    r"\bDEFINE_(HANDLER|SERVER_OPCODE_HANDLER)\(\s*(\w+),\s*(STATUS_\w+)"
    r"(?:,\s*(PROCESS_\w+),\s*&WorldSession::(\w+))?\s*\)"
)
HANDLER_DEFINITION = re.compile(r"\bWorldSession::(\w+)\s*\([^)]*\)\s*\{")
CPP_COMMENT_OR_LITERAL = re.compile(
    r'//[^\n]*|/\*[\s\S]*?\*/|"(?:\\.|[^"\\])*"|(?<!\w)\'(?:\\.|[^\'\\\n])*\''
)
UNCALLED_WRITERS = {
    "SMSG_QUESTUPDATE_ADD_ITEM": "SendQuestUpdateAddItem",
    "SMSG_CHAT_PLAYER_AMBIGUOUS": "SendPlayerAmbiguousNotice",
}
RELATED_OPCODES = {
    "SMSG_GUILD_BANK_LIST", "CMSG_CHANNEL_DISPLAY_LIST", "CMSG_GOSSIP_HELLO", "CMSG_SWAP_ITEM",
    "MSG_MOVE_SET_FACING", "MSG_MOVE_HEARTBEAT", "CMSG_CALENDAR_GET_EVENT",
    "SMSG_CALENDAR_SEND_EVENT", "SMSG_CALENDAR_EVENT_UPDATED_ALERT",
}


def require(condition, message):
    if not condition:
        raise ValueError(message)


def read_json(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def digest(data):
    return hashlib.sha256(data).hexdigest()


def canonical_digest(value):
    return digest(json.dumps(value, sort_keys=True, separators=(",", ":"), ensure_ascii=False).encode("utf-8"))


def site(path, line, kind):
    return {"path": path, "line": line, "kind": kind}


def lines_of(path):
    return path.read_text(encoding="utf-8-sig", errors="replace").splitlines()


def direction_keys(names):
    for name in names.split():
        if ":" in name:
            direction, opcode = name.split(":")
            yield direction, opcode
        elif name.startswith("CMSG_"):
            yield "tx", name
        elif name.startswith("SMSG_"):
            yield "rx", name
        else:
            require(name.startswith("MSG_"), f"unexpected opcode {name}")
            yield "tx", name
            yield "rx", name


def read_annotations(path):
    annotations = {}
    with path.open(encoding="utf-8-sig", newline="") as stream:
        for rule in csv.DictReader(stream, delimiter="\t"):
            scope = rule["scope"]
            priority = rule["priority"]
            require(scope in SCOPES, f"{path}: unknown scope {scope}")
            expected = {"hold"} if scope in HOLD_SCOPES else {"p1", "p2", "p3"}
            require(priority in expected, f"{path}: invalid priority {priority} for {scope}")
            for key in direction_keys(rule["directions"]):
                require(key not in annotations, f"{path}: duplicate rule for {key}")
                annotations[key] = {field: rule[field] for field in ("scope", "priority", "impact", "constraint")}
    return annotations


def follow_source_checks(path, root, annotations):
    checks = defaultdict(list)
    with path.open(encoding="utf-8-sig", newline="") as stream:
        for rule in csv.DictReader(stream, delimiter="\t"):
            relative = rule["path"]
            token = rule["token"]
            matches = [
                line for line, contents in enumerate(lines_of(root / relative), 1) if token in contents
            ]
            require(len(matches) == int(rule["expected"]), f"{relative}: {token!r}: found {matches}")
            for key in direction_keys(rule["directions"]):
                require(key in annotations, f"{path}: unknown direction {key}")
                checks[key].extend(site(relative, line, rule["role"]) for line in matches)
    return checks


def scan_source(root, handlers):
    definitions = defaultdict(list)
    writer_references = defaultdict(list)
    referenced = re.compile(r"\b(" + "|".join(UNCALLED_WRITERS.values()) + r")\b")
    writer_tokens = [name.encode("ascii") for name in UNCALLED_WRITERS.values()]
    declaration_or_definition = re.compile(r"void(?: (?:Player|WorldSession)::)?")
    manifest = hashlib.sha256()
    files = 0
    for scope in SOURCE_DIRS:
        paths = (root / scope).rglob("*")
        for path in sorted(p for p in paths if p.suffix in SOURCE_SUFFIXES and p.is_file()):
            relative = path.relative_to(root).as_posix()
            data = path.read_bytes()
            manifest.update(f"{relative}\0{digest(data)}\n".encode("utf-8"))
            files += 1
            if b"WorldSession::" not in data and not any(token in data for token in writer_tokens):
                continue
            source = data.decode("utf-8-sig", errors="replace").replace("\r\n", "\n")
            code = CPP_COMMENT_OR_LITERAL.sub(lambda m: re.sub(r"[^\n]", " ", m[0]), source)
            for match in HANDLER_DEFINITION.finditer(code):
                if match[1] in handlers:
                    line = code.count("\n", 0, match.start()) + 1
                    definitions[match[1]].append(site(relative, line, "session_handler_definition"))
            for match in referenced.finditer(code):
                # Count all code references, including declarations and definitions.
                line = code.count("\n", 0, match.start()) + 1
                context = code[code.rfind("\n", 0, match.start()) + 1:match.start()].strip()
                kind = (
                    "declaration_or_definition"
                    if declaration_or_definition.fullmatch(context)
                    else "other_reference"
                )
                writer_references[match[1]].append(site(relative, line, kind))
    for name in UNCALLED_WRITERS.values():
        references = writer_references[name]
        require(len(references) == 2 and all(r["kind"] == "declaration_or_definition" for r in references),
                f"source references for {name} changed: {references}")
    return definitions, writer_references, {"sha256": manifest.hexdigest(), "files": files, "roots": list(SOURCE_DIRS)}


def collect(args):
    source = read_json(args.directions)
    inventory = read_json(args.inventory)
    metadata = source["metadata"]
    reference = inventory["metadata"]
    metadata_fields = (
        ("source", "client_revision"),
        ("fingerprint", "client_source_fingerprint"),
        ("server", "server_revision"),
    )
    for old, new in metadata_fields:
        require(metadata[old] == reference[new], f"paired metadata differs for {old}")
    for entry in reference["server_reference_files"]:
        actual = digest((args.server_root / entry["path"]).read_bytes())
        require(actual == entry["sha256"], f"paired server source differs at {entry['path']}")

    sample = source["rows"]
    states = Counter(row["static"] for row in sample)
    require(len(sample) == len({(r["direction"], r["opcode"]) for r in sample}), "duplicate input direction")
    require(states == metadata["static"], "input static counts disagree with metadata")
    require(set(states) <= REVIEW_STATES | IMPLEMENTED_STATES, "unexpected input static state")
    selected = [r for r in sample if r["static"] in REVIEW_STATES]
    require(
        Counter(r["direction"] for r in selected) == metadata["review"],
        "input review counts disagree with metadata",
    )
    annotations = read_annotations(args.annotations)
    keys = {(r["direction"], r["opcode"]) for r in selected}
    require(
        keys == set(annotations),
        f"annotations mismatch: missing {sorted(keys - annotations.keys())}, extra {sorted(annotations.keys() - keys)}",
    )
    checks = follow_source_checks(args.source_checks, args.server_root, annotations)
    rows_by_opcode = {row["name"]: row for row in inventory["rows"]}
    handlers = {
        r["target"] for direction, opcode in keys if direction == "tx"
        for r in rows_by_opcode[opcode]["server"]["registrations"] if r.get("target")
    }
    definitions, writer_references, source_manifest = scan_source(args.server_root, handlers)
    rows = []
    files = {}
    for row in selected:
        key = row["direction"], row["opcode"]
        direction, opcode = key
        reviewed = rows_by_opcode[opcode]
        inventory_direction = "client_to_server" if direction == "tx" else "server_to_client"
        require(reviewed[inventory_direction]["state"] == row["static"], f"{key}: stale client direction")
        server = reviewed["server"]
        regs = server["registrations"]
        require(len(regs) == 1, f"{key}: unexpected registration shape")
        registration = regs[0]
        file_lines = get_lines(files, args.server_root, registration["path"])
        match = REGISTRATION.search(file_lines[registration["line"] - 1])
        require(match is not None, f"{key}: table registration does not match")
        syntax, reg_opcode, status, processing, target = match.groups()
        require((reg_opcode, status, processing, target) ==
                (opcode, registration["status"], registration.get("processing"), registration.get("target")),
                f"{key}: inventory registration disagrees with table")
        exact_handler = definitions[target] if target else []
        if direction == "tx":
            require(syntax == "HANDLER" and len(exact_handler) == 1, f"{key}: missing session handler")
        writers = server["writer_sites"] if direction == "rx" else []
        if direction == "rx":
            require(writers, f"{key}: server writer candidate missing")
        for writer in writers:
            contents = get_lines(files, args.server_root, writer["path"])[writer["line"] - 1]
            if writer["kind"] != "movement_relay_candidate":
                require(opcode in contents, f"{key}: writer has moved in {writer['path']}")
        historical_fields = {field: row[field] for field in HISTORICAL_FIELDS if row.get(field) is not None}
        rows.append({
            "direction": direction,
            "opcode": opcode,
            "hex": reviewed["hex"],
            "family": row["family"],
            "client_state": row["static"],
            **annotations[key],
            "registration": registration,
            "handler_definitions": exact_handler,
            "server_writer_sites": writers,
            "server_symbol_sites": server["symbol_sites"] if direction == "rx" else [],
            "context_sites": checks[key],
            "writer_reference_check": (
                writer_references[UNCALLED_WRITERS[opcode]] if opcode in UNCALLED_WRITERS else []
            ),
            "historical_fields": historical_fields,
        })
    related = [
        {**{field: r[field] for field in ("direction", "opcode", "static")},
         "priorReceipt": r.get("priorReceipt")}
        for r in sample if r["opcode"] in RELATED_OPCODES
    ]
    sample_data = [
        {field: row[field] for field in ("direction", "opcode", "family", "static")} for row in sample
    ]

    def counts(field):
        return dict(sorted(Counter(row[field] for row in rows).items()))

    def registration_counts(direction):
        return dict(sorted(Counter(r["registration"]["status"] for r in rows if r["direction"] == direction).items()))

    return {
        "schema_version": 1,
        "protocol_build": inventory["protocol_build"],
        "client_revision": metadata["source"],
        "client_fingerprint": metadata["fingerprint"],
        "server_revision_from_input": metadata["server"],
        "server_reference_files": reference["server_reference_files"],
        "scanned_source": source_manifest,
        "baseline_direction_data_sha256": canonical_digest(sample_data),
        "classified_direction_data_sha256": canonical_digest(rows),
        "annotations_sha256": digest(args.annotations.read_bytes()),
        "source_checks_sha256": digest(args.source_checks.read_bytes()),
        "sample_total": len(sample),
        "review_total": len(rows),
        "by_direction": counts("direction"),
        "by_client_state": counts("client_state"),
        "by_scope": counts("scope"),
        "by_priority": counts("priority"),
        "rx_by_registration_status": registration_counts("rx"),
        "tx_by_registration_status": registration_counts("tx"),
        "related_directions": related,
        "rows": rows,
    }


def get_lines(cache, root, relative):
    if relative not in cache:
        cache[relative] = lines_of(root / relative)
    return cache[relative]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--directions", type=Path, required=True)
    parser.add_argument("--inventory", type=Path, required=True)
    parser.add_argument("--server-root", type=Path, required=True)
    parser.add_argument("--annotations", type=Path, default=HERE / "review.tsv")
    parser.add_argument("--source-checks", type=Path, default=HERE / "source-checks.tsv")
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    try:
        result = collect(args)
    except (OSError, KeyError, ValueError, IndexError) as error:
        print(f"Server direction audit: {error}", file=sys.stderr)
        return 1
    with args.output.open("w", encoding="utf-8", newline="\n") as stream:
        json.dump(result, stream, indent=2, ensure_ascii=False)
        stream.write("\n")
    print(f"{result['review_total']} of {result['sample_total']} directions. "
          f"Priority {result['by_priority']}. Scope {result['by_scope']}.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
