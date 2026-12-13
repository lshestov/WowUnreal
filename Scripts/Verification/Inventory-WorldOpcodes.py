"""Inventory the 3.3.5a world opcodes in an Unreal and AzerothCore source pair.

Run with --output PATH to write JSON. Each row represents one reference world
opcode. `server` gives its definition, registration, and explicit writer sites.
`client_to_server` and `server_to_client` give reviewed static states and their
source sites. `unresolved` lists expressions the scanner could not classify.
Call sites show possible code paths; wire observations and payload conformance
are independent evidence. Authserver commands use a separate opcode namespace.
"""

import argparse
from bisect import bisect_right
from collections import Counter, defaultdict
from hashlib import sha256
import json
from pathlib import Path
import re
from runpy import run_path
import subprocess


NAME = r"(?:TC9_)?[CSU]?MSG_[A-Z0-9_]+"
HEX = r"0[xX][0-9A-Fa-f]+"
OPCODE = rf"(?:(?:WowOpcode::)?{NAME}|{HEX})\b"
CLIENT_DEFINITION = re.compile(rf"\b(?:inline|static)\s+constexpr\s+uint16\s+({NAME})\s*=\s*({HEX})\s*;")
SERVER_ENUM = re.compile(r"\benum\s+Opcodes\b[^;{]*\{([^}]*)\}")
SERVER_REGISTRATION = re.compile(
    rf"\b(?:DEFINE_HANDLER|DEFINE_SERVER_OPCODE_HANDLER)\s*\(\s*({NAME})\s*,\s*(STATUS_\w+)"
    r"(?:\s*,\s*(PROCESS_\w+)\s*,\s*&WorldSession::(\w+))?\s*\)"
)
SERVER_WRITER = re.compile(r"\b(?:WorldPacket\s+\w+|WorldPacket|ServerPacket|Initialize|SetOpcode)\s*\(")
MASK = re.compile(r"//[^\n]*|/\*[\s\S]*?\*/|\"(?:\\[\s\S]|[^\"\\\n])*\"|(?<!\w)'(?:\\.|[^'\\\n])*'")
QA_FILES = {"WowUiTestPeer.cpp", "WowGameplayProbe.cpp", "WowCharacterCreationProbe.cpp", "WowQaCharacterCommandlet.cpp"}
PRIMARY_SENDERS = ("SendRawPacket", "SendPacket", "SendMovementInfo", "SendMovement", "SendMovementOrderAck", "ChannelCommand",
                   "OnSendPacket.Execute", "OnSendPacket.ExecuteIfBound", "OnSendResponse.Execute",
                   "OnSendResponse.ExecuteIfBound")
LUA_SENDERS = {"LuaGuildApi.cpp", "LuaGroupApi.cpp", "LuaInspectApi.cpp", "LuaLfgApi.cpp", "LuaLootApi.cpp",
               "LuaPvpApi.cpp", "LuaRaidBrowserApi.cpp", "LuaSocialApi.cpp"}


class Source:
    def __init__(self, root, path):
        self.path = path.relative_to(root).as_posix()
        self.data = path.read_bytes()
        self.raw = self.data.decode("utf-8-sig", errors="replace")
        self.code = MASK.sub(lambda match: re.sub(r"[^\n]", " ", match[0]), self.raw)
        self.line_breaks = [match.start() for match in re.finditer("\n", self.raw)]

    def site(self, offset, kind, expression=None, target=None):
        line = bisect_right(self.line_breaks, offset) + 1
        entry = {"path": self.path, "line": line, "kind": kind}
        if expression is not None:
            entry["expression"] = " ".join(expression.split())
        if target:
            entry["target"] = target
        return entry


def body(source, anchor):
    found = re.search(anchor, source.code)
    if not found:
        raise ValueError(f"{source.path}: missing reviewed scope {anchor}")
    start = source.code.index("{", found.end())
    depth = 0
    for index in range(start, len(source.code)):
        if source.code[index] == "{":
            depth += 1
        elif source.code[index] == "}":
            depth -= 1
            if depth == 0:
                return start, index + 1
    raise ValueError(f"{source.path}: unbalanced body for {anchor}")


def arguments(code, start):
    """Return the top-level arguments and their offsets for a known call."""
    pairs = {"(": ")", "[": "]", "{": "}"}
    stack, result = [], []
    for offset in range(start, len(code)):
        char = code[offset]
        if char in pairs:
            stack.append(pairs[char])
        elif stack and char == stack[-1]:
            stack.pop()
        elif not stack and char in ",)":
            if code[start:offset].strip():
                result.append((code[start:offset].strip(), start))
            start = offset + 1
            if char == ")":
                return result
        elif not stack and char == ";":
            return result
    return result


def values_in_expression(expression):
    """Resolve literals/simple ternary branches and leave dynamic values visible."""
    expression = expression.strip()
    if re.fullmatch(OPCODE, expression):
        return [expression]
    if "?" not in expression:
        return []
    _, branches = expression.split("?", 1)
    single_colon = re.search(r"(?<!:):(?!:)", branches)
    if not single_colon:
        return []
    yes, no = branches[:single_colon.start()], branches[single_colon.end():]
    if re.fullmatch(OPCODE, yes.strip()) and re.fullmatch(OPCODE, no.strip()):
        return [yes.strip(), no.strip()]
    return []


def reference_rows(server_root):
    protocol = server_root / "src/server/game/Server/Protocol"
    header = Source(server_root, protocol / "Opcodes.h")
    registrations = Source(server_root, protocol / "Opcodes.cpp")
    world_socket = Source(server_root, protocol.parent / "WorldSocket.cpp")
    enum = SERVER_ENUM.search(header.code)
    if not enum:
        raise ValueError(f"world opcode enum missing in {header.path}")
    rows = {}
    for match in re.finditer(rf"^\s*({NAME})\s*=\s*({HEX})\s*,?\s*$", enum[1], re.M):
        name, literal = match.groups()
        number = int(literal, 16)
        if number in rows:
            raise ValueError(f"duplicate reference world opcode {name} at {literal}")
        rows[number] = new_row(name, number)
        rows[number]["server"]["definition"] = header.site(enum.start(1) + match.start(1), "world_enum", name)
    limit = re.search(rf"\bNUM_MSG_TYPES\s*=\s*({HEX})", enum[1])
    if not limit or set(rows) != set(range(1, int(limit[1], 16))):
        raise ValueError("reference world opcode enumeration has unexpected gaps")
    null = re.search(r"\bNULL_OPCODE\s*=\s*0[xX]0+\b", header.code)
    if not null:
        raise ValueError("reference world null opcode is missing")
    rows[0] = new_row("NULL_OPCODE", 0)
    rows[0]["server"]["definition"] = header.site(null.start(), "reserved_null", "NULL_OPCODE")
    numbers = {row["name"]: number for number, row in rows.items()}
    for match in SERVER_REGISTRATION.finditer(registrations.code):
        name, status, processing, handler = match.groups()
        if name not in numbers:
            raise ValueError(f"reference registration for unknown name {name}")
        site = registrations.site(match.start(), "client_receiver" if handler else "server_direction", name, handler)
        site.update(status=status, processing=processing)
        rows[numbers[name]]["server"]["registrations"].append(site)
    start, end = body(world_socket, r"\bWorldSocket::ReadDataHandler\s*\([^)]*\)")
    for match in re.compile(rf"\bcase\s+({NAME})\s*:").finditer(world_socket.code, start, end):
        rows[numbers[match[1]]]["server"]["registrations"].append(
            world_socket.site(match.start(1), "socket_receiver", match[1], "WorldSocket::ReadDataHandler")
        )
    server_sites(server_root, rows, numbers)
    return rows, numbers, (header, registrations, world_socket)


def server_sites(root, rows, numbers):
    # Movement broadcasts often preserve an opcode passed into the serializer.
    # The explicit constructor/setter matches are positive evidence only.
    other_use = re.compile(rf"\b({NAME})\b")
    for module in ("src/server/game", "src/server/scripts", "modules"):
        for path in sorted((root / module).rglob("*")):
            if path.suffix not in (".cpp", ".h") or not path.is_file() or path.name == "Opcodes.cpp":
                continue
            data = path.read_bytes()
            if b"MSG_" not in data:
                continue
            source = Source(root, path)
            explicit = set()
            for match in SERVER_WRITER.finditer(source.code):
                args = arguments(source.code, match.end())
                if not args:
                    continue
                for name in values_in_expression(args[0][0]):
                    if name in numbers and "CMSG_" not in name:
                        offset = source.code.index(name, args[0][1])
                        explicit.add(offset)
                        rows[numbers[name]]["server"]["writer_sites"].append(
                            source.site(offset, "explicit_writer_candidate", name)
                        )
            if path.name == "Opcodes.h":
                continue
            for match in other_use.finditer(source.code):
                name = match[1]
                if name not in numbers or "CMSG_" in name or match.start(1) in explicit:
                    continue
                rows[numbers[name]]["server"]["symbol_sites"].append(
                    source.site(match.start(1), "source_symbol_use", name)
                )
    movement = Source(root, root / "src/server/game/Handlers/MovementHandler.cpp")
    start, end = body(movement, r"\bWorldSession::HandleMovementOpcodes\s*\([^)]*\)")
    relay = re.compile(r"\bWorldPacket\s+(\w+)\s*\(\s*(?:Opcodes\s*\(\s*opcode\s*\)|opcode)\s*,", re.I)
    match = relay.search(movement.code, start, end)
    if match and re.search(rf"\bSendMessageToSet\s*\(\s*&{match[1]}\b", movement.code[match.end():end]):
        for row in rows.values():
            if row["name"].startswith("MSG_") and any(
                site.get("target") == "HandleMovementOpcodes" for site in row["server"]["registrations"]
            ):
                row["server"]["writer_sites"].append(
                    movement.site(match.start(), "movement_relay_candidate", row["name"], "HandleMovementOpcodes")
                )
    speed_table_writers(root, rows, numbers, movement)
    misc = Source(root, root / "src/server/game/Handlers/MiscHandler.cpp")
    start, end = body(misc, r"\bWorldSession::HandleMoveFlagChangeOpcode\s*\([^)]*\)")
    send_response = re.search(r"\bWorldPacket\s+(\w+)\s*\(\s*response\s*,", misc.code[start:end])
    if send_response and re.search(rf"\bSendMessageToSet\s*\(\s*&{send_response[1]}\b", misc.code[start:end]):
        assignment = re.compile(rf"\bresponse\s*=\s*({NAME})\s*;")
        for match in assignment.finditer(misc.code, start, end):
            rows[numbers[match[1]]]["server"]["writer_sites"].append(
                misc.site(match.start(1), "movement_ack_relay_candidate", match[1], "HandleMoveFlagChangeOpcode")
            )
    compound_movement(root, rows, numbers)


def speed_table_writers(root, rows, numbers, movement):
    unit_root = root / "src/server/game/Entities/Unit"
    header = Source(root, unit_root / "Unit.h")
    unit = Source(root, unit_root / "Unit.cpp")
    table = re.search(r"\bSetSpeed2Opc_table\s*\[[^\]]+\]\s*=\s*\{(.*?)\}\s*;", header.code, re.S)
    if not table:
        raise ValueError("could not find AzerothCore speed opcode mapping")
    groups = (
        ("PC", unit, "Unit::SendSpeedToController", "Forced speed order for a client-controlled mover"),
        ("NPC", unit, "Unit::SetSpeed", "Spline speed broadcast for another mover"),
        ("ACK_RESPONSE", movement, "WorldSession::HandleForceSpeedChangeAck", "Movement and speed relay after a player ACK"),
    )
    triples = re.compile(rf"\{{\s*({NAME})\s*,\s*({NAME})\s*,\s*({NAME})\s*\}}")
    for index, (column, source, target, applicability) in enumerate(groups, 1):
        start, end = body(source, rf"\b{target}\s*\([^)]*\)")
        write = re.compile(rf"\bWorldPacket\s+\w+\s*\(\s*speedOpcodes\[[^\]]*SpeedOpcodeIndex::{column}\b")
        found = write.search(source.code, start, end)
        if not found:
            raise ValueError(f"could not find AzerothCore speed packet writer for {column}")
        for match in triples.finditer(header.code, table.start(1), table.end(1)):
            name = match[index]
            site = source.site(found.start(), "table_writer_candidate", name, target)
            site["opcode_table"] = header.site(match.start(index), "table_entry", name, column)
            site["applicability"] = applicability
            rows[numbers[name]]["server"]["writer_sites"].append(site)


def compound_movement(root, rows, numbers):
    player = Source(root, root / "src/server/game/Entities/Player/Player.cpp")
    packet = re.search(r"\bWorldPacket\s+(\w+)\s*\(\s*SMSG_MULTIPLE_MOVES\b", player.code)
    if not packet:
        return
    variable = re.escape(packet[1])
    sent = re.search(rf"\bSendDirectMessage\s*\(\s*&{variable}\b", player.code[packet.end():])
    if not sent:
        return
    end = packet.end() + sent.start()
    contents = []
    nested = re.compile(rf"\b{variable}\s*<<\s*uint16\s*\(\s*({NAME})\s*\)")
    for match in nested.finditer(player.code, packet.end(), end):
        child = rows[numbers[match[1]]]
        site = player.site(match.start(1), "nested_writer", match[1], "SMSG_MULTIPLE_MOVES")
        contents.append(site)
        child["server"]["writer_sites"].append(site)
        child["server"]["containers"].append("SMSG_MULTIPLE_MOVES")
    container = rows[numbers["SMSG_MULTIPLE_MOVES"]]["server"]
    container["nested_packets"] = contents
    container["nested_delivery"] = player.site(end, "send_container", "SMSG_MULTIPLE_MOVES", "SendDirectMessage")


def new_row(name, number):
    return {"name": name, "number": number, "hex": f"0x{number:04X}",
            "server": {"definition": None, "registrations": [], "writer_sites": [], "symbol_sites": [], "containers": []},
            "client_declarations": [], "client_to_server": {"state": None, "sites": []},
            "server_to_client": {"state": None, "sites": []}}


class Inventory:
    def __init__(self, rows, numbers, aliases, client_header, world_socket):
        self.rows = rows
        self.numbers = numbers
        self.aliases = aliases
        self.unresolved = []
        self.declarations = {source.path: self.read_declarations(source) for source in (client_header, world_socket)}
        for scope, declarations in self.declarations.items():
            for name, (number, site) in declarations.items():
                expected = self.numbers.get(name, self.numbers.get(self.aliases.get(name)))
                status = "alias" if name in self.aliases else "match"
                if expected is None:
                    status = "unrecognized_name"
                elif number != expected:
                    status = "value_mismatch"
                site.update(name=name, value=number, reference_number=expected, status=status)
                self.row(number, name)["client_declarations"].append(site)
        self.default_declarations = self.declarations[client_header.path]

    @staticmethod
    def read_declarations(source):
        result = {}
        for match in CLIENT_DEFINITION.finditer(source.code):
            name, literal = match.groups()
            if name in result:
                raise ValueError(f"{source.path}: duplicate declaration {name}")
            result[name] = int(literal, 16), source.site(match.start(1), "world_constant", literal)
        return result

    def row(self, number, name=None):
        if number not in self.rows:
            self.rows[number] = new_row(name or f"UNKNOWN_{number:04X}", number)
        return self.rows[number]

    def value(self, source, expression):
        if re.fullmatch(HEX, expression):
            return int(expression, 16)
        name = expression.removeprefix("WowOpcode::")
        declarations = self.declarations.get(source.path, {}) if "::" not in expression else {}
        definition = declarations.get(name) or self.default_declarations.get(name)
        return definition[0] if definition else None

    def add(self, direction, source, offset, expression, kind, target=None):
        site = source.site(offset, kind, expression, target)
        number = self.value(source, expression)
        if number is None:
            self.unresolved.append({"direction": direction, **site})
            return
        sites = self.row(number, expression)[direction]["sites"]
        if site not in sites:
            sites.append(site)

    def out(self, source, offset, expression, kind="send", target=None):
        for value in values_in_expression(expression) or [expression]:
            self.add("client_to_server", source, offset, value, kind, target)

    def incoming(self, source, offset, expression, kind="payload_handler", target=None):
        self.add("server_to_client", source, offset, expression, kind, target)


def compare_uses(source, start, end):
    compare = re.compile(rf"\bOpcode\s*==\s*({OPCODE})")
    for match in compare.finditer(source.code, start, end):
        yield match.start(1), match[1]


def case_uses(source, start, end):
    cases = re.compile(rf"\bcase\s+({OPCODE})\s*:")
    return cases.finditer(source.code, start, end)


def scan_incoming(inventory, sources, world_socket):
    functions = {}
    handler_definition = re.compile(r"\bFWowPacketHandler::(Handle\w+)\s*\([^)]*\)\s*\{")
    for source in sources:
        if not source.path.startswith("Source/WowNetwork/Private/"):
            continue
        for match in handler_definition.finditer(source.code):
            start, end = body(source, rf"\bFWowPacketHandler::{match[1]}\s*\([^)]*\)")
            meaningful = source.code[start + 1:end - 1].strip() not in ("", "return;")
            functions[match[1]] = meaningful
    added = re.compile(r"\bHandlers\.Add\s*\(")
    for source in sources:
        if not source.path.startswith("Source/WowNetwork/Private/"):
            continue
        for match in added.finditer(source.code):
            call = arguments(source.code, match.end())
            if len(call) != 2:
                raise ValueError(f"{source.path}: unexpected Handlers.Add arguments")
            expression, offset = call[0]
            target = call[1][0].rsplit("::", 1)[-1]
            if expression == "Op" and target == "HandleMovement" and source.path.endswith("WowPacketHandler.cpp"):
                limits = re.search(rf"\buint16\s+Op\s*=\s*({OPCODE})\s*;\s*Op\s*<=\s*({OPCODE})\s*;\s*\+\+Op",
                                   source.code[:match.start()])
                if limits:
                    low, high = (inventory.value(source, value) for value in limits.groups())
                    for number in range(low, high + 1):
                        inventory.incoming(source, limits.start(), f"0x{number:04X}", "registered_range", target)
                    continue
            kind = "payload_handler" if functions.get(target) else "no_op" if target in functions else "possible_handler"
            inventory.incoming(source, offset, expression, kind, target)

    handler = one(sources, "WowPacketHandler.cpp")
    start, end = body(handler, r"\bFWowPacketHandler::HandlePacket\s*\([^)]*\)")
    for offset, expression in compare_uses(handler, start, end):
        inventory.incoming(handler, offset, expression, "inline_dispatch", "FWowPacketHandler::HandlePacket")
    combat = one(sources, "WowCombatPackets.cpp")
    start, end = body(combat, r"\bFWowPacketHandler::HandleCombatPacket\s*\([^)]*\)")
    for offset, expression in compare_uses(combat, start, end):
        inventory.incoming(combat, offset, expression, "decoder_branch", "FWowPacketHandler::HandleCombatPacket")

    net = one(sources, "WowConnectionManager.cpp")
    start, end = body(net, r"\bWorldSocket->OnPacket\.BindWeakLambda\s*\([^\n]*\)")
    for offset, expression in compare_uses(net, start, end):
        inventory.incoming(net, offset, expression, "session_dispatch", "WorldSocket->OnPacket")

    start, end = body(world_socket, r"\bFWowWorldSocket::Run\s*\([^)]*\)")
    for offset, expression in compare_uses(world_socket, start, end):
        # The authentication challenge is handled outside the encrypted switch.
        if expression == "SMSG_AUTH_CHALLENGE":
            inventory.incoming(world_socket, offset, expression, "socket_dispatch", "HandleAuthChallenge")
    cases = list(case_uses(world_socket, start, end))
    for index, case in enumerate(cases):
        next_offset = cases[index + 1].start() if index + 1 < len(cases) else end
        expression = case[1]
        following = world_socket.raw[case.end():next_offset].split("default:", 1)[0]
        ignored = "-- ignored" in following
        target = re.search(r"\b(Handle\w+)\(Payload\)", following)
        inventory.incoming(world_socket, case.start(1), expression, "explicit_skip" if ignored else "socket_dispatch",
                           target[1] if target else "FWowWorldSocket::Run")

    controller = one(sources, "WowGameplayController.cpp")
    scopes = (r"\bAWowGameplayController::OnOpcodeReceived\s*\([^)]*\)",
              r"\bOnOpcodeReceived\.AddLambda\s*\([^\n]*\)")
    for anchor in scopes:
        start, end = body(controller, anchor)
        for offset, expression in compare_uses(controller, start, end):
            inventory.incoming(controller, offset, expression, "observer", "OnOpcodeReceived")

    bridge = one(sources, "WowEventSystem.cpp")
    start, end = body(bridge, r"\bFWowEventSystem::OpcodeToEvent\s*\([^)]*\)")
    for case in case_uses(bridge, start, end):
        suffix = bridge.raw[case.end():end]
        output = re.match(r"\s*(?:case\s+[^;]+?:\s*)*return\s+(FString\(\)|TEXT\(\"([^\"]*)\"\))", suffix)
        if not output:
            inventory.incoming(bridge, case.start(1), case[1], "possible_handler", "FWowEventSystem::OpcodeToEvent")
            continue
        kind = "event_only" if output[2] else "event_no_op"
        inventory.incoming(bridge, case.start(1), case[1], kind, output[2] or "FWowEventSystem::OpcodeToEvent")


def one(sources, name):
    return next(source for source in sources if source.path.endswith("/" + name))


def review_service_send(inventory, sources, source, filename, expression, offset):
    """Follow a reviewed selector or parameter only inside its actual sender."""
    def inside(method):
        anchor = rf"\bFWowPacketHandler::{method}\s*\([^)]*\)\s*(?=\{{)"
        if not re.search(anchor, source.code):
            return False
        start, end = body(source, anchor)
        return start < offset < end

    if filename == "WowAuctionPackets.cpp" and expression == "ListOpcode(List)" and inside("QueryAuctions"):
        selector = r"\buint(?:16|32)\s+ListOpcode\s*\(\s*EWowAuctionList\s+List\s*\)\s*(?=\{)"
        if not re.search(selector, source.code):
            return False
        start, end = body(source, selector)
        returns = list(re.compile(r"\breturn\s+([^;]+);").finditer(source.code, start, end))
        if not returns or not all(values_in_expression(m[1]) for m in returns):
            return False  # Leave a new or unknown selector in the unresolved report.
        for result in returns:
            inventory.out(source, result.start(1), result[1], "opcode_selector", "ListOpcode")
        return True

    if filename == "WowCalendar.cpp" and expression == "Opcode" and inside("SendCalendarAction"):
        forwarded = False
        for call in re.finditer(r"\breturn\s+SendCalendarAction\s*\(", source.code):
            args = arguments(source.code, call.end())
            if args:
                value, position = args[0]
                inventory.out(source, position, value, "forwarded_send", "SendCalendarAction")
                forwarded = True
        return forwarded

    if filename == "WowHunterServicePackets.cpp" and expression == "Opcode" and inside("RequestStableAction"):
        forwarded = False
        for caller in sources:
            if not caller.path.endswith("/LuaPetStableApi.cpp"):
                continue
            for call in re.finditer(r"->\s*RequestStableAction\s*\(", caller.code):
                args = arguments(caller.code, call.end())
                if args:
                    value, position = args[0]
                    inventory.out(caller, position, value, "forwarded_send", "RequestStableAction")
                    forwarded = True
        return forwarded
    return False


def scan_send_calls(inventory, sources):
    transitions = next((source for source in sources if source.path.endswith("/WowLocalMovementTransitions.h")), None)
    for source in sources:
        filename = source.path.rsplit("/", 1)[-1]
        calls = dict.fromkeys(PRIMARY_SENDERS, 0)
        if filename in LUA_SENDERS:
            calls["Send"] = 1
        if filename == "LuaGuildApi.cpp":
            calls["Named"] = 1
        if filename == "LuaChannelApi.cpp":
            calls["Moderation"] = 1
        if filename == "WowUiTestPeer.cpp":
            calls["Packet"] = 0
        names = "|".join(map(re.escape, calls))
        pattern = re.compile(rf"\b({names})\s*\(")
        for match in pattern.finditer(source.code):
            arguments_found = arguments(source.code, match.end())
            arg = calls[match[1]]
            if len(arguments_found) <= arg:
                continue
            expression, offset = arguments_found[arg]
            if re.match(r"(?:const\s+)?(?:uint(?:16|32)|int32|lua_State\s*\*)\s*\w+", expression):
                continue
            kind = "qa_send" if filename in QA_FILES else "send"
            if filename == "WowGameplayProbe.cpp" and match[1] == "SendPacket" and expression.startswith("OfflineSpline"):
                continue  # The probe lambda calls FWowPacketHandler directly, with no world socket.
            if match[1] == "OnSendPacket.Execute" and review_service_send(
                    inventory, sources, source, filename, expression, offset):
                continue
            if review_forwarding(inventory, source, filename, match[1], expression, offset, transitions):
                continue
            inventory.out(source, offset, expression, kind, match[1])


def scan_opcode_assignments(inventory, source, start, end, kind, target):
    for match in re.compile(r"\bOpcode\s*=(?!=)\s*([^;]+);").finditer(source.code, start, end):
        if values_in_expression(match[1]):
            inventory.out(source, match.start(1), match[1], kind, target)


def review_movement_event_send(inventory, source, expression, offset, transitions):
    start, end = body(source, r"\bvoid\s+AWowGameplayController::SendMovementUpdate\s*\([^)]*\)")
    if not start < offset < end:
        return False
    if expression == "Event.Opcode":
        loop = re.compile(r"\bEvent\s*:\s*WowLocalMovement::BuildEvents\s*\(").search(source.code, start, offset)
        loop_args = arguments(source.code, loop.end()) if loop else []
        if not transitions or len(loop_args) < 3 or loop_args[2][0] != "Opcode":
            return False
        first, last = body(transitions, r"\bBuildEvents\s*\([^)]*\)")
        scan_opcode_assignments(inventory, transitions, first, last, "movement_event_assignment",
                                "WowLocalMovement::BuildEvents -> SendMovementInfo")
        direct = re.compile(rf"\bEvents\.Add\s*\(\s*\{{\s*({OPCODE})\s*,")
        for match in direct.finditer(transitions.code, first, last):
            inventory.out(transitions, match.start(1), match[1], "movement_event_literal",
                          "WowLocalMovement::BuildEvents -> SendMovementInfo")
    scan_opcode_assignments(inventory, source, start, offset, "opcode_assignment", "SendMovementInfo")
    return True


def review_forwarding(inventory, source, filename, sender, expression, offset, transitions):
    # These forward a value already accounted for at a scanned caller or table.
    passthrough = {
        ("WowConnectionManager.cpp", "SendPacket", "Opcode"),
        ("WowConnectionManager.cpp", "SendMovementInfo", "Opcode"),
        ("WowMovementPackets.cpp", "SendPacket", "uint32(Opcode)"),
        ("WowMovementPackets.cpp", "OnSendPacket.Execute", "Opcode"),
        ("WowMovementPackets.cpp", "OnSendPacket.Execute", "Order->Ack"),
        ("WowMovementPackets.cpp", "SendMovementOrderAck", "Effect->Ack"),
        ("WowPacketHandler.cpp", "OnSendPacket.Execute", "Opcode"),
        ("WowChannels.cpp", "SendPacket", "Opcode"),
        ("LuaChannelApi.cpp", "ChannelCommand", "Opcode"),
        ("LuaGuildApi.cpp", "Send", "Op"),
        ("WowUiTestPeer.cpp", "SendRawPacket", "Op"),
    }
    if (filename, sender, expression) in passthrough or (filename in LUA_SENDERS and sender == "SendRawPacket"
                                                        and expression in ("Op", "Opcode")):
        return True
    if filename == "WowMail.cpp" and sender == "SendPacket" and expression == "Opcode":
        for match in re.finditer(rf"\bOpcode\s*=\s*({OPCODE})\s*;", source.code[:offset]):
            inventory.out(source, match.start(1), match[1], "opcode_assignment", sender)
        return True
    if filename == "WowGameplayController.cpp" and sender == "SendMovementInfo" and expression in ("Opcode", "Event.Opcode"):
        return review_movement_event_send(inventory, source, expression, offset, transitions)
    if filename == "WowMovementPackets.cpp" and sender == "SendMovementOrderAck":
        if expression == "AckOpcode":
            anchor = r"\bFWowPacketHandler::HandleMovementOrder\s*\([^)]*\)"
            if not re.search(anchor, source.code):
                return False
            start, end = body(source, anchor)
            if start < offset < end:
                root_ack = re.compile(r"\bconst\s+uint16\s+AckOpcode\s*=\s*bRooted\s*\?\s*"
                                      r"(CMSG_FORCE_MOVE_ROOT_ACK)\s*:\s*(CMSG_FORCE_MOVE_UNROOT_ACK)\s*;")
                match = root_ack.search(source.code, start, offset)
                if match:
                    for group in (1, 2):
                        inventory.out(source, match.start(group), match[group], "opcode_assignment", sender)
                    return True
        if expression == "Order.AckOpcode":
            anchor = r"\bFWowPacketHandler::FinishVehicleSeatChange\s*\(\s*\)"
            if not re.search(anchor, source.code):
                return False
            start, end = body(source, anchor)
            if start < offset < end:
                return True  # The queue repeats the same reviewed root/unroot acknowledgements.
    if filename == "LuaPvpApi.cpp" and sender == "Send" and expression == "Op":
        pushed = list(re.finditer(r"\blua_pushinteger\(L,(\w+)\[I\]\)", source.code[:offset]))
        if pushed:
            array = re.escape(pushed[-1][1])
            declaration = re.search(rf"\b{array}\s*\[[^\]]*\]\s*=\s*\{{([^}}]+)\}}", source.code[:offset])
            if declaration:
                for match in re.compile(OPCODE).finditer(source.code, declaration.start(1), declaration.end(1)):
                    inventory.out(source, match.start(), match[0], "lua_upvalue_table", sender)
                return True
    return False


def scan_idle_probe(inventory, world_socket):
    start, end = body(world_socket, r"\bFWowWorldSocket::Run\s*\([^)]*\)")
    for build in re.compile(r"\bFQueuedPacket\s+(\w+)\s*=\s*BuildPacket\s*\(").finditer(world_socket.code, start, end):
        args = arguments(world_socket.code, build.end())
        if args and re.search(rf"\bSendFrame\s*\(\s*{build[1]}\s*\)", world_socket.code[build.end():end]):
            value, position = args[0]
            inventory.out(world_socket, position, value, "socket_send", "FWowWorldSocket::Run")


def scan_tables(inventory, sources, world_socket):
    scan_idle_probe(inventory, world_socket)
    value = re.search(rf"\bOpcodeLE\s*=\s*({OPCODE})\s*;", world_socket.code)
    if not value:
        raise ValueError("could not find the reviewed unencrypted world-auth send")
    inventory.out(world_socket, value.start(1), value[1], "socket_auth_send", "FWowWorldSocket::HandleAuthChallenge")
    movement = one(sources, "WowMovementPackets.cpp")
    table = re.search(r"\bFSpeedOrder\s+Orders\[\]\s*=\s*\{(.*?)}\s*;", movement.code, re.S)
    if not table:
        raise ValueError("could not find forced-speed order/ack table")
    pairs = re.compile(rf"\{{\s*({OPCODE})\s*,\s*({OPCODE})\s*,")
    for match in pairs.finditer(movement.code, table.start(1), table.end(1)):
        inventory.incoming(movement, match.start(1), match[1], "inline_dispatch", "HandleForcedSpeed")
        inventory.out(movement, match.start(2), match[2], "ack_table", "HandleForcedSpeed")
    order_handler = r"\bFWowPacketHandler::HandleMovementOrder\s*\([^)]*\)"
    if re.search(order_handler, movement.code):
        start, end = body(movement, order_handler)
        speed_orders = re.compile(r"\bFSplineSpeedOrder\s+(?:SplineOrders|ObserverOrders)\[\]\s*=\s*\{(.*?)\}\s*;", re.S)
        tables = list(speed_orders.finditer(movement.code, start, end))
        if not tables:
            raise ValueError("could not find the movement order speed table")
        entries = re.compile(rf"\{{\s*({OPCODE})\s*,\s*&FWowMovementInfo::\w+\s*\}}")
        for table in tables:
            for match in entries.finditer(movement.code, table.start(1), table.end(1)):
                inventory.incoming(movement, match.start(1), match[1], "inline_dispatch", "HandleMovementOrder")
        for offset, expression in compare_uses(movement, start, end):
            inventory.incoming(movement, offset, expression, "inline_dispatch", "HandleMovementOrder")
    effect_handler = r"\bFWowPacketHandler::HandleMovementEffect\s*\([^)]*\)"
    if re.search(effect_handler, movement.code):
        start, end = body(movement, effect_handler)
        effects = re.compile(r"\bFMovementEffect\s+Effects\[\]\s*=\s*\{(.*?)\}\s*;", re.S)
        table = effects.search(movement.code, start, end)
        if not table:
            raise ValueError("could not find the movement effect table")
        fields = re.compile(r"\{\s*" + r"\s*,\s*".join([rf"({OPCODE})"] * 6) + r"\s*,\s*\w+\s*\}")
        for match in fields.finditer(movement.code, table.start(1), table.end(1)):
            for index in (1, 2, 4, 5, 6):
                inventory.incoming(movement, match.start(index), match[index], "inline_dispatch", "HandleMovementEffect")
            inventory.out(movement, match.start(3), match[3], "ack_table", "HandleMovementEffect")


def set_states(inventory):
    decoded = {"payload_handler", "inline_dispatch", "decoder_branch", "session_dispatch", "socket_dispatch"}
    for row in inventory.rows.values():
        name = row["name"]
        outgoing, incoming = row["client_to_server"], row["server_to_client"]
        server = row["server"]
        if name == "NULL_OPCODE":
            for direction in (outgoing, incoming):
                direction.update(state="reserved" if not direction["sites"] else "reserved_use", reference="reserved")
            continue
        kinds = {site["kind"] for site in incoming["sites"]}
        outgoing["reference"] = outgoing_reference(name, server["registrations"])
        if any(site["kind"] != "qa_send" for site in outgoing["sites"]):
            outgoing["state"] = "send_path"
        elif outgoing["sites"]:
            outgoing["state"] = "qa_only"
        else:
            outgoing["state"] = "no_static_path" if "SMSG_" not in name else "opposite_direction"

        incoming["reference"] = incoming_reference(name, server)
        if kinds & decoded:
            incoming["state"] = "decoded_or_dispatched"
        elif "registered_range" in kinds:
            incoming["state"] = "range_dispatch"
        elif "explicit_skip" in kinds:
            incoming["state"] = "explicit_skip"
        elif kinds & {"observer", "event_only"}:
            incoming["state"] = "event_only"
        elif kinds & {"possible_handler"}:
            incoming["state"] = "possible_handler"
        elif kinds & {"no_op", "event_no_op"}:
            incoming["state"] = "no_op"
        else:
            incoming["state"] = "no_static_path" if "CMSG_" not in name else "opposite_direction"


def outgoing_reference(name, registrations):
    if any(site["kind"] == "socket_receiver" for site in registrations):
        return "socket_receiver"
    handlers = [site for site in registrations if site["kind"] == "client_receiver"]
    if any(site["status"] not in ("STATUS_NEVER", "STATUS_UNHANDLED") and site["target"] != "Handle_NULL" for site in handlers):
        return "session_receiver"
    if "SMSG_" in name:
        return "opposite_direction"
    return "registration_without_receiver" if handlers else "no_registration"


def incoming_reference(name, server):
    if server["writer_sites"]:
        return "writer_candidate"
    if "CMSG_" in name:
        return "opposite_direction"
    if server["symbol_sites"]:
        return "source_symbol_only"
    if "SMSG_" in name or any(site["kind"] == "server_direction" for site in server["registrations"]):
        return "reference_only"
    return "direction_unconfirmed"


def references(sources):
    return [{"path": source.path, "sha256": sha256(source.data).hexdigest()} for source in sources]


def git_revision(root):
    try:
        result = subprocess.run(["git", "-C", str(root), "rev-parse", "HEAD"], capture_output=True, text=True, check=False)
    except OSError:
        return None
    return result.stdout.strip() if result.returncode == 0 else None


def build_inventory(client_root, server_root):
    aliases = run_path(str(Path(__file__).with_name("Compare-OpcodeContracts.py")))["ALIASES"]
    rows, numbers, server_sources = reference_rows(server_root)
    sources = [Source(client_root, path) for path in sorted((client_root / "Source").rglob("*"))
               if path.suffix in (".cpp", ".h") and "Tests" not in path.stem
               and "WowTests" not in path.parts and "Tests" not in path.parts]
    header = one(sources, "WowOpcodes.h")
    socket = one(sources, "WowWorldSocket.cpp")
    inventory = Inventory(rows, numbers, aliases, header, socket)
    scan_incoming(inventory, sources, socket)
    scan_send_calls(inventory, sources)
    scan_tables(inventory, sources, socket)
    set_states(inventory)
    manager_header = one(sources, "WowConnectionManager.h")
    reflection = re.search(r"\bUFUNCTION\(BlueprintCallable\)\s+void\s+SendMovement\s*\(int32\s+Opcode\b",
                           manager_header.code)
    dynamic_entrypoints = []
    if reflection:
        dynamic_entrypoints.append(manager_header.site(reflection.start(), "possible_send", "SendMovement(int32 Opcode)",
                                                       "Uninspected Blueprint call sites"))
    audit = [rows[number] for number in sorted(rows)]
    counts = {direction: dict(Counter(row[direction]["state"] for row in audit))
              for direction in ("client_to_server", "server_to_client")}
    reference_counts = {direction: dict(Counter(row[direction]["reference"] for row in audit))
                        for direction in ("client_to_server", "server_to_client")}
    contract = Counter(site["status"] for row in audit for site in row["client_declarations"])
    return {
        "schema_version": 1,
        "protocol_build": 12340,
        "metadata": {
            "client_root": str(client_root), "server_root": str(server_root),
            "client_revision": git_revision(client_root), "server_revision": git_revision(server_root),
            "client_source_fingerprint": sha256(json.dumps(references(sources), sort_keys=True).encode()).hexdigest(),
            "server_reference_files": references(server_sources),
            "dynamic_entrypoints": dynamic_entrypoints,
            "scope": [
                "World opcode enum, server registrations, and socket early receivers from the paired AzerothCore tree.",
                "Client C++ source send expressions, Lua API wrappers, registrations, socket dispatch, typed receivers, and opcode events.",
                "QA peer and commandlet calls are marked separately. Test-only sources and offline injected packets are excluded.",
                "SMSG_COMPRESSED_UPDATE_OBJECT carries UPDATE_OBJECT payload blocks without inner world opcode IDs.",
                "SMSG_MULTIPLE_PACKETS, SMSG_COMPRESSED_MOVES and SMSG_MULTIPLE_MOVES require separate container dispatch to claim inner coverage.",
            ],
            "limits": [
                "Static paths indicate possible behavior. Socket connection, world/session state, build defines, and feature availability govern reachability.",
                "An explicit writer candidate creates or assigns an opcode in source. A symbol use can refer to an indirect writer, switch, or metadata.",
                "No static path is a statement about this scan. It does not exclude external C++, unmaterialized Blueprint calls, or generic paths.",
                "Blueprint-callable SendMovement exposes an opcode parameter. Packaged Blueprint bytecode is outside the source scan.",
                "An event-only or no-op case supplies no typed payload decoder. Registration, parser state, packet layouts, and observed wire traffic are separate checks.",
                "Generic C++ expressions that cannot be resolved into opcode values remain in unresolved, with file and line.",
            ],
        },
        "summary": {"reference_opcode_count": len(numbers) - 1, "rows": len(audit), "direction_states": counts,
                    "namespaces": dict(Counter(row["name"].split("_", 1)[0] for row in audit)),
                    "direction_reference": reference_counts,
                    "client_declarations": dict(contract), "unresolved": len(inventory.unresolved)},
        "rows": audit,
        "unresolved": inventory.unresolved,
    }


def main():
    client_root = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--client-root", type=Path, default=client_root)
    parser.add_argument("--server-root", type=Path, default=client_root.parent / "azerothcore-wotlk")
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    try:
        audit = build_inventory(args.client_root.resolve(), args.server_root.resolve())
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(json.dumps(audit, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    except (OSError, ValueError) as error:
        parser.error(str(error))
    print(json.dumps(audit["summary"], indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
