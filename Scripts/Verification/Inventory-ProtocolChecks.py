"""Inventory auth socket paths and opcode references in Unreal automation tests."""

import argparse
from bisect import bisect_right
from collections import defaultdict
import json
from pathlib import Path
import re


CLIENT_AUTH = "Source/WowNetwork/Private/Net/WowAuthSocket.cpp"
SERVER_AUTH = "src/server/apps/authserver/Server/AuthSession.cpp"
CLIENT_WORLD = "Source/WowNetwork/Public/WowOpcodes.h"
SERVER_WORLD = "src/server/game/Server/Protocol/Opcodes.h"

AUTH_PATHS = {
    "AUTH_LOGON_CHALLENGE": ("logon_challenge", "SendLogonChallenge", "HandleLogonChallenge"),
    "AUTH_LOGON_PROOF": ("logon_proof", "HandleLogonChallenge", "HandleLogonProof"),
    "AUTH_RECONNECT_CHALLENGE": ("reconnect_challenge", None, None),
    "AUTH_RECONNECT_PROOF": ("reconnect_proof", None, None),
    "REALM_LIST": ("authenticated_realm_list", "Run", "HandleRealmList"),
}
TRANSFER_DIRECTIONS = {
    "XFER_INITIATE": "server_to_client",
    "XFER_DATA": "server_to_client",
    "XFER_ACCEPT": "client_to_server",
    "XFER_RESUME": "client_to_server",
    "XFER_CANCEL": "client_to_server",
}

CPP_NONCODE = re.compile(
    r'R"(?P<delimiter>[\w-]*)\(.*?\)(?P=delimiter)"|"(?:\\.|[^"\\])*"|'
    r"(?<!\w)'(?:\\.|[^'\\\r\n])*'|//[^\n]*|/\*.*?\*/",
    re.S,
)
OPCODE = r"(?:WowOpcode::[A-Z][A-Z_0-9]*|0[xX][0-9A-Fa-f]+[uUlL]*|[0-9]+[uUlL]*)"
REGISTER_TEST = re.compile(r'\bIMPLEMENT_(?:SIMPLE|COMPLEX)_AUTOMATION_TEST\s*\(\s*(\w+)\s*,\s*"([^"]+)"')
RUN_TEST = re.compile(r"\bbool\s+(\w+)::RunTest\s*\([^)]*\)\s*\{")
INJECT = re.compile(r"\b\w+(?:\.|->)HandlePacket\s*\(\s*(?P<argument>[^,\n]+?)\s*,")
DEQUEUE = re.compile(r"\bDequeueClientPacket\s*\([^,\n]+,\s*(\w+)\s*,")
SEND_CALLBACK = re.compile(
    r"\bOnSendPacket\.BindLambda\s*\(\s*\[[^\]]*\]\s*\(\s*uint32\s+(\w+)\s*,[^)]*\)\s*\{"
)
ASSERT_OPCODE = re.compile(
    rf"\bTestEqual\s*\(\s*TEXT\s*\(\s*\)\s*,\s*(?P<observer>\w+)\s*,\s*"
    rf"(?:(?:static_cast<\w+>|u?int(?:8|16|32|64))\s*\(\s*)?(?P<opcode>{OPCODE})\s*\)?\s*\)"
)
COMPARE_OPCODE = re.compile(rf"\b(?P<observer>\w+)\s*==\s*(?P<opcode>{OPCODE})(?![\w])")
ASSERT_TRUE = re.compile(r"\bTestTrue\s*\(")


class CppSource:
    def __init__(self, project, relative_path):
        self.path = Path(relative_path).as_posix()
        self.original = (project / relative_path).read_text(encoding="utf-8-sig")
        self.code = CPP_NONCODE.sub(lambda match: re.sub(r"[^\n]", " ", match[0]), self.original)
        self.line_breaks = [match.start() for match in re.finditer("\n", self.original)]

    def reference(self, position, kind):
        return {"path": self.path, "line": bisect_right(self.line_breaks, position - 1) + 1, "kind": kind}

    def excerpt(self, start, end):
        return self.original[start:end]


def declarations(source, pattern, required=True):
    found = {}
    for match in re.finditer(pattern, source.code, re.M):
        name, value = match.groups()
        if name in found:
            raise ValueError(f"Duplicate declaration for {name} in {source.path}")
        found[name] = int(value, 16), source.reference(match.start(), "declaration")
    if required and not found:
        raise ValueError(f"No opcode declarations found in {source.path}")
    return found


def matching_close(code, start, opening, closing):
    depth = 0
    for match in re.finditer(f"[{re.escape(opening + closing)}]", code[start:]):
        depth += 1 if match[0] == opening else -1
        if depth == 0:
            return start + match.start()
    raise ValueError(f"Unbalanced {opening}{closing} starting at source offset {start}")


def client_auth_path(client, function, operation, kind):
    if function is None:
        return []
    start = re.search(rf"\bFWowAuthSocket::{function}\s*\([^)]*\)\s*\{{", client.code)
    if not start:
        return []
    body_start = start.end()
    end = matching_close(client.code, body_start - 1, "{", "}")
    call = re.search(operation, client.code[body_start:end])
    if not call:
        return []
    location = client.reference(body_start + call.start(), kind)
    location["function"] = function
    return [location]


def auth_inventory(client, server):
    client_ops = declarations(client, r"^[ \t]*(CMD_\w+)\s*=\s*(0x[0-9A-Fa-f]+)[ \t]*,?[ \t]*$")
    server_ops = declarations(server, r"^[ \t]*((?:AUTH_|REALM_|XFER_)\w+)\s*=\s*(0x[0-9A-Fa-f]+)[ \t]*,?[ \t]*$")
    client_ops = {name.removeprefix("CMD_"): value for name, value in client_ops.items()}
    rows = []
    for name in sorted(client_ops.keys() | server_ops.keys()):
        client_opcode, client_declaration = client_ops.get(name, (None, None))
        server_opcode, server_declaration = server_ops.get(name, (None, None))
        phase, sender, receiver = AUTH_PATHS.get(name, ("legacy_patch_transfer" if name in TRANSFER_DIRECTIONS else "unclassified", None, None))
        handler = re.search(rf"\bhandlers\[{name}\]\s*=\s*\{{\s*(STATUS_\w+)", server.code)
        writers = list(re.finditer(rf"(?:<<\s*uint8\(\s*|\.cmd\s*=\s*){name}\b", server.code))
        directions = ["client_to_server", "server_to_client"] if name in AUTH_PATHS else [TRANSFER_DIRECTIONS.get(name, "unknown")]
        for direction in directions:
            server_state = None
            if direction == "client_to_server":
                client_path = client_auth_path(client, sender, rf"\b\w+\.Add\(\s*CMD_{name}\b", "writes_opcode")
                server_path = [server.reference(handler.start(), "handler_registration")] if handler else []
                server_state = handler[1] if handler else None
            elif direction == "server_to_client":
                client_path = client_auth_path(client, receiver, r"\bRecvBytes\s*\(", "reads_expected_reply")
                client_path += client_auth_path(client, receiver, rf"\bCmd\s*!=\s*CMD_{name}\b", "validates_reply_opcode")
                server_path = [server.reference(writer.start(), "writes_opcode") for writer in writers]
            else:
                client_path, server_path = [], []
            status = "paths_on_both_sides" if client_path and server_path else "server_path_only" if server_path else "client_path_only" if client_path else "declaration_only"
            if client_opcode is not None and server_opcode is not None and client_opcode != server_opcode:
                status = "opcode_value_mismatch"
            opcode = server_opcode if server_opcode is not None else client_opcode
            rows.append({
                "opcode": opcode, "hex": f"0x{opcode:02X}", "name": name, "direction": direction,
                "phase": phase, "status": status, "server_expected_state": server_state,
                "client_opcode": client_opcode, "server_opcode": server_opcode,
                "client": ([client_declaration] if client_declaration else []) + client_path,
                "server": ([server_declaration] if server_declaration else []) + server_path,
            })
    return {
        "client_source": client.path, "server_sources": [server.path],
        "notes": [
            "One row per direction on the auth socket. World socket authentication is a separate opcode space.",
            "Source paths establish operation and opcode usage. Optional fields, failure paths and runtime behavior require separate evidence.",
        ],
        "packets": sorted(rows, key=lambda row: (row["opcode"], row["direction"])),
    }


def packet_test_paths(client_root):
    return sorted(path.relative_to(client_root) for path in (client_root / "Source").rglob("*Test*.cpp"))


def test_bodies(source):
    registrations = {match[1]: match[2] for match in REGISTER_TEST.finditer(source.original)
                     if source.code.startswith("IMPLEMENT_", match.start())}
    for match in RUN_TEST.finditer(source.code):
        if match[1] in registrations:
            start = match.end()
            end = matching_close(source.code, start - 1, "{", "}")
            yield registrations[match[1]], start, source.code[start:end]


def opcode_assertions(body):
    observations = defaultdict(list)
    for dequeue in DEQUEUE.finditer(body):
        observations[dequeue[1]].append(dequeue.start())
    callback_parameters = []
    for callback in SEND_CALLBACK.finditer(body):
        start = callback.end()
        end = matching_close(body, start - 1, "{", "}")
        callback_parameters.append((start, end, callback[1], callback.start()))
        for assignment in re.finditer(rf"\b(\w+)\s*=\s*{callback[1]}\s*;", body[start:end]):
            observations[assignment[1]].append(callback.start())

    candidates = [(match, match.start(), match.end()) for match in ASSERT_OPCODE.finditer(body)]
    for assertion in ASSERT_TRUE.finditer(body):
        end = matching_close(body, assertion.end() - 1, "(", ")")
        for comparison in COMPARE_OPCODE.finditer(body, assertion.end(), end):
            candidates.append((comparison, assertion.start(), end + 1))
    for match, start, end in candidates:
        variable = match["observer"]
        origins = [pos for pos in observations[variable] if pos < match.start()]
        origins.extend(pos for lo, hi, param, pos in callback_parameters if lo <= match.start() < hi and param == variable)
        if origins:
            yield match["opcode"], start, end, max(origins)


def canonical_opcode(token, client_opcodes):
    if token.startswith("WowOpcode::"):
        return client_opcodes.get(token[11:], (None, None))[0]
    token = token.rstrip("uUlL")
    return int(token, 16 if token.lower().startswith("0x") else 10)


def world_checks(client_root, server_root):
    client = CppSource(client_root, CLIENT_WORLD)
    server = CppSource(server_root, SERVER_WORLD)
    client_opcodes = declarations(client, r"^[ \t]*inline\s+constexpr\s+uint16\s+(\w+)\s*=\s*(0x[0-9A-Fa-f]+)\s*;")
    server_opcodes = declarations(server, r"^[ \t]*([A-Z][A-Z0-9_]*MSG_\w+|MSG_\w+)\s*=\s*(0x[0-9A-Fa-f]+)\s*,")
    names_by_opcode = defaultdict(list)
    for name, (opcode, _) in server_opcodes.items():
        names_by_opcode[opcode].append(name)
    evidence, found_sources = [], set()
    unresolved_injections = 0
    for relative in packet_test_paths(client_root):
        source = CppSource(client_root, relative)
        for test_name, offset, body in test_bodies(source):
            exercises = []
            for match in INJECT.finditer(body):
                token = match["argument"].strip()
                if not re.fullmatch(OPCODE, token):
                    unresolved_injections += 1
                    continue
                end = matching_close(body, body.index("(", match.start()), "(", ")")
                exercises.append((token, match.start(), end + 1, None))
            exercises.extend(opcode_assertions(body))
            for token, start, end, origin in exercises:
                opcode = canonical_opcode(token, client_opcodes)
                if opcode is None:
                    raise ValueError(f"Unresolved literal opcode {token} in {source.path}")
                kind = "handler_fixture_call" if origin is None else "outbound_opcode_assertion"
                direction = "server_to_client" if origin is None else "client_to_server"
                evidence.append({
                    **source.reference(offset + start, kind), "automation_test": test_name,
                    "opcode": opcode, "hex": f"0x{opcode:04X}", "direction": direction,
                    "server_names": names_by_opcode[opcode], "test_token": token,
                    "exercise": source.excerpt(offset + start, offset + end),
                    "observation_source": source.reference(offset + origin, "outbound_capture") if origin is not None else None,
                })
                found_sources.add(source.path)
    return {
        "sources": sorted(found_sources), "unresolved_variable_injections": unresolved_injections,
        "opcode_sources": {"client": client.path, "server": server.path},
        "notes": [
            "Evidence indexes source exercises in registered C++ automation tests. It records neither a test run nor full field coverage.",
            "Receive entries call HandlePacket with a concrete opcode. An entry can exercise rejection or fallback instead of positive parsing.",
            "Outbound entries assert a concrete opcode previously observed through DequeueClientPacket or an OnSendPacket callback. Payload assertions are test-specific.",
            "Indirect cases through helper functions, variable opcodes, body-only builders, other test runners and raw log labels are outside this index.",
        ],
        "evidence": sorted(evidence, key=lambda row: (row["opcode"], row["direction"], row["path"], row["line"], row["exercise"])),
    }


def main():
    projects = Path(__file__).resolve().parents[3]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--client-root", type=Path, default=projects / "WowUnreal")
    parser.add_argument("--server-root", type=Path, default=projects / "azerothcore-wotlk")
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    try:
        inventory = {
            "schema_version": 1,
            "auth": auth_inventory(CppSource(args.client_root, CLIENT_AUTH), CppSource(args.server_root, SERVER_AUTH)),
            "world_checks": world_checks(args.client_root, args.server_root),
        }
        with args.output.open("w", encoding="utf-8", newline="\n") as output:
            json.dump(inventory, output, ensure_ascii=False, indent=2)
            output.write("\n")
    except (OSError, ValueError) as error:
        parser.error(str(error))


if __name__ == "__main__":
    main()
