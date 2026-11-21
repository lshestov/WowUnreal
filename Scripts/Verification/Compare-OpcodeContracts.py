"""Compare WoWUnreal SMSG/CMSG declarations with a local AzerothCore checkout."""

import argparse
from collections import defaultdict
from pathlib import Path
import re


CLIENT_DECLARATION = re.compile(r"\s*inline\s+constexpr\s+uint16\s+([CS]MSG_\w+)\s*=\s*(0[xX][\dA-Fa-f]+)\s*;\s*")
SERVER_DECLARATION = re.compile(r"\s*([CSU]?MSG_\w+)\s*=\s*(0[xX][\dA-Fa-f]+)\s*,?\s*")
SERVER_ENUM = re.compile(r"\benum\s+Opcodes\b[^;{]*\{([^}]*)\}")
COMMENTS = re.compile(r"//[^\n]*|/\*.*?\*/", re.S)

# These pairs name the same packet in the two headers. A value alone does not establish an alias.
ALIASES = {
    "CMSG_FRIEND_LIST": "CMSG_CONTACT_LIST",
    "CMSG_LEARN_TALENTS_MULTIPLE": "CMSG_LEARN_PREVIEW_TALENTS",
    "SMSG_FRIEND_LIST": "SMSG_CONTACT_LIST",
    "SMSG_QUEST_UPDATE_ADD_KILL": "SMSG_QUESTUPDATE_ADD_KILL",
    "SMSG_QUEST_UPDATE_COMPLETE": "SMSG_QUESTUPDATE_COMPLETE",
}


def read_declarations(source, declaration, first_line=1):
    opcodes = {}
    for line, text in enumerate(source.splitlines(), first_line):
        match = declaration.fullmatch(text)
        if match:
            name, value = match.groups()
            if name in opcodes:
                raise ValueError(f"duplicate declaration for {name} at line {line}")
            opcodes[name] = (int(value, 16), line)
    if not opcodes:
        raise ValueError("no opcode declarations found")
    return opcodes


def without_comments(source):
    return COMMENTS.sub(lambda match: re.sub(r"[^\n]", " ", match[0]), source)


def read_client(source):
    return read_declarations(without_comments(source), CLIENT_DECLARATION)


def read_server(source):
    source = without_comments(source)
    enum = SERVER_ENUM.search(source)
    if not enum:
        raise ValueError("AzerothCore Opcodes enum not found")
    return read_declarations(enum[1], SERVER_DECLARATION, source.count("\n", 0, enum.start(1)) + 1)


def compare(client, server):
    server_by_value = defaultdict(list)
    for name, (value, line) in server.items():
        server_by_value[value].append(f"{name} (server line {line})")

    exact_matches = 0
    mismatches, aliases, unrecognized = [], [], []
    for name, (value, line) in sorted(client.items()):
        peer = name if name in server else ALIASES.get(name)
        label = f"{name} (client line {line}) = 0x{value:04X}"
        assigned = ", ".join(sorted(server_by_value.get(value, [])))
        collision = f" [server uses client value for {assigned}]" if assigned else ""
        if peer not in server:
            unrecognized.append(label + collision)
            continue
        expected, expected_line = server[peer]
        server_label = f"{peer} (server line {expected_line}) = 0x{expected:04X}"
        if value != expected:
            mismatches.append(f"{label}; expected {server_label}{collision}")
        elif peer != name:
            aliases.append(f"{label} -> {server_label}")
        else:
            exact_matches += 1
    return exact_matches, mismatches, aliases, unrecognized


def self_test():
    client = read_client("""// inline constexpr uint16 SMSG_COMMENT = 0x88;
/*
inline constexpr uint16 SMSG_BLOCK_COMMENT = 0x89;
*/
inline constexpr uint16 CMSG_MATCH = 0x002A; // a real declaration
inline constexpr uint16 SMSG_MISMATCH = 0x002B;
inline constexpr uint16 SMSG_FRIEND_LIST = 0x002C;
inline constexpr uint16 SMSG_UNKNOWN = 0x002D;
inline constexpr uint16 MSG_MOVE = 0x002E;
""")
    server = read_server("""enum Opcodes : uint16
{
    CMSG_MATCH = 0x02A, /* SMSG_UNKNOWN = 0x02D, */
    SMSG_OTHER = 0x02B,
    SMSG_CONTACT_LIST = 0x02C,
    CMSG_OTHER = 0x02D,
    // SMSG_COMMENT = 0x088,
    SMSG_MISMATCH = 0x02F,
};
""")
    exact, mismatches, aliases, unrecognized = compare(client, server)
    if (len(client), len(server), exact, len(mismatches), len(aliases), len(unrecognized)) != (4, 5, 1, 1, 1, 1):
        raise ValueError("unexpected category counts in test headers")
    if ("expected SMSG_MISMATCH (server line 8) = 0x002F" not in mismatches[0]
            or "client line 6" not in mismatches[0]
            or "SMSG_CONTACT_LIST" not in aliases[0]
            or "CMSG_OTHER" not in unrecognized[0]):
        raise ValueError("incorrect mismatch, alias or unrecognized name in test headers")
    print("Opcode contract self-test passed.")


def main():
    projects = Path(__file__).resolve().parents[3]
    parser = argparse.ArgumentParser(description=__doc__,
                                     epilog="Exit status 1 means a mismatch or unrecognized client name was found.")
    parser.add_argument("--client", type=Path, default=projects / "WowUnreal/Source/WowNetwork/Public/WowOpcodes.h")
    parser.add_argument("--server", type=Path,
                        default=projects / "azerothcore-wotlk/src/server/game/Server/Protocol/Opcodes.h")
    parser.add_argument("--self-test", action="store_true", help="verify the parser and comparison using test headers")
    args = parser.parse_args()
    if args.self_test:
        self_test()
        return 0

    try:
        client = read_client(args.client.read_text(encoding="utf-8-sig"))
        server = read_server(args.server.read_text(encoding="utf-8-sig"))
    except (OSError, ValueError) as error:
        parser.error(str(error))

    exact, mismatches, aliases, unrecognized = compare(client, server)
    print(f"Client header: {args.client.resolve()}")
    print(f"Server header: {args.server.resolve()}")
    print(f"Client SMSG/CMSG declarations: {len(client)}; exact names: {len(client.keys() & server.keys())}; "
          f"exact name and value matches: {exact}")
    for heading, rows in (("Value mismatches", mismatches), ("Reviewed aliases", aliases),
                          ("Unrecognized client names", unrecognized)):
        print(f"{heading} ({len(rows)})")
        for row in rows:
            print(f"  {row}")
    return int(bool(mismatches or unrecognized))


if __name__ == "__main__":
    raise SystemExit(main())
