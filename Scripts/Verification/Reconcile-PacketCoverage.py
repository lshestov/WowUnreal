"""Reconcile directional audit rows with the paired server and original client."""

import argparse
from collections import Counter, defaultdict
import json
from pathlib import Path
import re


ROOT = Path(__file__).resolve().parents[4]
ORIGINAL_ENUM = Path("src/wowdecomp/WoW/Source/Net/Types.h")
ORIGINAL_ENTRY = re.compile(r"^\s*((?:[CSU]?MSG_)[A-Z0-9_]+)\s*=\s*(0x[\da-fA-F]+|\d+),")
ORIGINAL_HANDLER = re.compile(r"\bSetMessageHandler\(\s*((?:[CSU]?MSG_)[A-Z0-9_]+)\s*,")
OBSOLETE = re.compile(r"OBSOLETE|UNUSED|DEPRECATED")
FAMILIES = {
    "movement": r"MOVE|TRANSPORT|TELEPORT|KNOCK_BACK|MONSTER_MOVE|ACTIVE_MOVER|COLLISION_HGT|SPLINE",
    "equipment_inventory": r"EQUIPMENT|ITEM|INVENTORY|BAG|BANK|DURABILITY|SOCKET_GEMS|ENCHANT",
    "combat_spells": r"SPELL|AURA|ATTACK|COMBAT|DAMAGE|THREAT|DUEL|RUNE|COOLDOWN|RESURRECT|CORPSE",
    "character_session": r"CHAR_|LOGOUT|LOGIN|ENTER_WORLD|WORLDPORT|AUTH_SESSION|PING|PONG|ACCOUNT_DATA|CACHE",
    "quests_npcs": r"QUEST|GOSSIP|NPC_TEXT|TRAINER|VENDOR|CREATURE_QUERY|BINDER",
    "group_guild": r"LFG|LFR|PARTY|GROUP|RAID|GUILD|INSTANCE_DIFFICULTY|DUNGEON_DIFFICULTY",
    "social_chat": r"CHAT|EMOTE|FRIEND|IGNORE|CONTACT|CHANNEL|WHO",
    "economy": r"AUCTION|MAIL|TRADE|BUY|SELL|LOOT|MONEY|PETITION",
    "pvp": r"BATTLE|ARENA|RATED|HONOR|PVP|COMMENTATOR",
    "character_progress": r"SKILL|TALENT|ACHIEV|TITLE|REPUTATION|PROFICIENCY|XPGAIN|FACTION",
    "pets_vehicles": r"PET_|VEHICLE|MOUNT",
    "world_interaction": r"GAMEOBJECT|OBJECT_|TAXI|SOUND|CINEMATIC|WORLD_STATE|WEATHER|ZONE|STANDSTATE|GAMETIME",
}
RECEIVER_STATES = {"STATUS_AUTHED", "STATUS_LOGGEDIN", "STATUS_TRANSFER", "STATUS_LOGGEDIN_OR_RECENTLY_LOGGOUT"}
CLIENT_PATHS = {"send_path", "decoded_or_dispatched", "range_dispatch"}
ROUTE_CHECKS = {
    "ground": {
        "backward": ("tx MSG_MOVE_START_BACKWARD", "tx MSG_MOVE_STOP"),
        "observerReceivedEdges": ("rx MSG_MOVE_START_BACKWARD", "rx MSG_MOVE_STOP"),
        "forward": ("tx MSG_MOVE_START_FORWARD",),
        "strafe": ("tx MSG_MOVE_START_STRAFE_LEFT", "tx MSG_MOVE_STOP_STRAFE"),
        "jump": ("tx MSG_MOVE_JUMP", "tx MSG_MOVE_FALL_LAND"),
        "heartbeatWhileHeld": ("tx MSG_MOVE_HEARTBEAT",),
    },
    "flight": {
        "grantFields": ("rx SMSG_MOVE_SET_CAN_FLY", "tx CMSG_MOVE_SET_CAN_FLY_ACK"),
        "airborneUnsetFields": ("rx SMSG_MOVE_UNSET_CAN_FLY", "tx CMSG_MOVE_SET_CAN_FLY_ACK"),
        "normalMountAuraCancel": ("tx CMSG_CANCEL_AURA",),
    },
    "social": {
        "populatedContactList": ("rx SMSG_CONTACT_LIST",),
        "friendStatus": ("rx SMSG_FRIEND_STATUS",),
        "addedFriend": ("tx CMSG_ADD_FRIEND",),
        "updatedNoteAndRefetchedList": ("tx CMSG_SET_CONTACT_NOTES", "tx CMSG_CONTACT_LIST"),
        "removedFriend": ("tx CMSG_DEL_FRIEND",),
        "addedAndRemovedIgnore": ("tx CMSG_ADD_IGNORE", "tx CMSG_DEL_IGNORE"),
    },
}


def load(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def originals(root):
    definitions, registrations = {}, defaultdict(list)
    for line, text in enumerate((root / ORIGINAL_ENUM).read_text(encoding="utf-8-sig").splitlines(), 1):
        match = ORIGINAL_ENTRY.match(text)
        if match:
            opcode = int(match[2], 0)
            if opcode in definitions:
                raise ValueError(f"Duplicate original name for {opcode:#x}")
            definitions[opcode] = {"name": match[1], "site": f"{ORIGINAL_ENUM.as_posix()}:{line}"}
    name_to_id = {entry["name"]: opcode for opcode, entry in definitions.items()}
    for path in sorted((root / "src/wowdecomp/WoW/Source").rglob("*.cpp")):
        source = path.read_text(encoding="utf-8-sig", errors="replace")
        for match in ORIGINAL_HANDLER.finditer(source):
            if match[1] in name_to_id:
                line = source.count("\n", 0, match.start(1)) + 1
                registrations[name_to_id[match[1]]].append(f"{path.relative_to(root).as_posix()}:{line}")
    return definitions, registrations


def family(row):
    if row["channel"] == "auth":
        return "auth"
    name = row["name"]
    if "WARDEN" in name:
        return "protection_envelope"
    return next((name_group for name_group, pattern in FAMILIES.items() if re.search(pattern, name)), "other")


def server_applicability(row, reference, original):
    if row["channel"] == "auth":
        if row["reference"] == "legacy_patch_transfer":
            return "legacy_declared_no_paired_path"
        if row["reference"].startswith("reconnect_"):
            return "paired_optional_reconnect_path"
        return "paired_auth_exchange"
    if family(row) == "protection_envelope":
        return "envelope_only"
    if not reference or row["reference"] == "opposite_direction":
        return "direction_conflict_or_unmapped"
    if not original and row["name"].startswith("TC9_"):
        return "extension_outside_original_namespace"
    if row["direction"] == "tx":
        receiver = reference["server"]["registrations"]
        if any(site["kind"] == "socket_receiver" for site in receiver):
            return "paired_socket_receiver"
        if any(site.get("status") in RECEIVER_STATES and site.get("target") != "Handle_NULL" for site in receiver):
            return "paired_session_receiver"
        if row["reference"] == "registration_without_receiver":
            return "paired_tx_disabled_or_unimplemented"
        return "paired_tx_no_registration"
    if row["current"]:
        return "paired_rx_live"
    if row["historical"]:
        return "paired_rx_historically_observed"
    if row["server_sites"]:
        return "paired_rx_static_writer_candidate"
    if OBSOLETE.search(row["name"] + " " + (original or {}).get("name", "")):
        return "obsolete_marked_no_paired_writer"
    return "paired_rx_production_unconfirmed"


def disposition(row, applicability, field):
    if applicability in {"envelope_only", "legacy_declared_no_paired_path", "paired_tx_disabled_or_unimplemented",
                         "obsolete_marked_no_paired_writer", "extension_outside_original_namespace",
                         "direction_conflict_or_unmapped"}:
        return applicability
    if field == "discrepancy":
        return "recorded_field_discrepancy"
    if row["channel"] == "auth":
        return "optional_client_exchange_missing" if row["client_state"] == "server_path_only" else "envelope_observed_or_static"
    if row["client_state"] in CLIENT_PATHS:
        return "client_path_with_reviewed_fields" if field == "reviewed_match" else "client_path_pending_field_review"
    if applicability in {"paired_session_receiver", "paired_socket_receiver", "paired_rx_live",
                         "paired_rx_historically_observed", "paired_rx_static_writer_candidate"}:
        return "paired_path_without_normal_client_coverage"
    return "applicability_unresolved"


def native_oracles(root, matrix, source_manifest):
    world = {f"{row['direction']} {row['name']}": row for row in matrix if row["channel"] == "world"}
    evidence = defaultdict(list)
    if not source_manifest.is_file():
        return evidence
    manifest = load(source_manifest)
    for route in manifest["routes"]:
        route_checks = ROUTE_CHECKS.get(route["route_type"], {})
        for session in route["sessions"]:
            receipt = load(root / session["receipt"])
            if (receipt["nativeRoutePassed"] is not True or receipt["nativeClientLog"]["status"] != "clean"
                    or receipt["runtimeSha256"].lower() != manifest["installed_runtime_sha256"].lower()
                    or receipt["checks"] != session["checks"]):
                raise ValueError(f"Route receipt fails behavior evidence check: {session['receipt']}")
            packets = {(row["direction"], int(row["opcode"], 16)) for row in receipt["packets"]
                       if row["channel"] == "world" and row["count"] > 0}
            for check, keys in route_checks.items():
                if receipt["checks"].get(check) is not True:
                    continue
                for key in keys:
                    row = world[key]
                    if not row["current"] or (row["direction"], row["opcode"]) not in packets:
                        raise ValueError(f"{session['receipt']} passed {check} without a live {key}")
                    evidence[key].append({"check": check, "receipt": session["receipt"], "scenario": route["scenario"]})
    return evidence


def reconcile(matrix, world, stock, stock_rx, oracles):
    reference = {row["number"]: row for row in world["rows"]}
    rows = []
    for row in matrix:
        opcode, channel, direction = row["opcode"], row["channel"], row["direction"]
        server_row = reference.get(opcode) if channel == "world" else None
        original = stock.get(opcode) if channel == "world" else None
        applicability = server_applicability(row, server_row, original)
        review = row.get("field_review") or {}
        field = review.get("status", "unreviewed")
        group = family(row)
        stock_sites = stock_rx.get(opcode, []) if direction == "rx" and channel == "world" else []
        evidence = [] if group == "protection_envelope" else row["server_sites"]
        rows.append({
            "channel": channel, "direction": direction, "opcode": opcode, "hex": row["hex"], "name": row["name"],
            "family": group, "applicability": applicability, "disposition": disposition(row, applicability, field),
            "server_reference_kind": row["reference"], "server_sites": evidence,
            "original_definition": original, "original_rx_registry": stock_sites if group != "protection_envelope" else [],
            "client_state": row["client_state"], "field": field, "field_sites": {
                side: review[side] for side in ("client", "server")
                if side in review and group != "protection_envelope"
            },
            "live_frames": (row.get("current") or {}).get("count", 0),
            "live_shape_frames": (row.get("shape_current") or {}).get("frames_checked", 0),
            "live_shape_discrepancies": (row.get("shape_current") or {}).get("different_sizes", {}),
            "historical_frames": (row.get("historical") or {}).get("count", 0),
            "fixtures_passed": sorted({test["automation_test"] for test in row["fixtures"] if test["editor_state"] == "Success"})
                if group != "protection_envelope" else [],
            "ordinary_behavior_oracles": oracles.get(f"{direction} {row['name']}", []) if channel == "world" else [],
        })
    keys = {(row["channel"], row["direction"], row["opcode"]) for row in rows}
    if len(keys) != len(rows):
        raise ValueError("Duplicate audit direction")
    missing_directions = set(reference) - {row["opcode"] for row in rows if row["channel"] == "world"}
    if missing_directions != {0}:
        raise ValueError(f"Unexpected missing world IDs {missing_directions}")
    return rows


def counts(rows):
    return {
        "directions": len(rows),
        "live_directions": sum(bool(row["live_frames"]) for row in rows),
        "live_frames": sum(row["live_frames"] for row in rows),
        "historical_only_directions": sum(bool(row["historical_frames"]) and not row["live_frames"] for row in rows),
        "fixture_directions": sum(bool(row["fixtures_passed"]) for row in rows),
        "mapped_native_behavior_directions": sum(bool(row["ordinary_behavior_oracles"]) for row in rows),
        "field": Counter(row["field"] for row in rows),
        "applicability": Counter(row["applicability"] for row in rows),
        "disposition": Counter(row["disposition"] for row in rows),
        "live_shape_frames": sum(row["live_shape_frames"] for row in rows),
        "live_shape_mismatched_frames": sum(sum(row["live_shape_discrepancies"].values()) for row in rows),
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--matrix-dir", type=Path, required=True)
    parser.add_argument("--root", type=Path, default=ROOT)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    stock, stock_rx = originals(args.root)
    world = load(args.matrix_dir / "world.json")
    matrix = load(args.matrix_dir / "matrix.json")
    oracles = native_oracles(args.root, matrix, args.matrix_dir / "sources.json")
    rows = reconcile(matrix, world, stock, stock_rx, oracles)
    world_ids = {row["number"] for row in world["rows"]} - {0}
    stock_ids = set(stock) - {0}
    groups = defaultdict(list)
    for row in rows:
        groups[row["family"]].append(row)
    out = {
        "schema_version": 1,
        "source": args.matrix_dir.as_posix(),
        "builds": load(args.matrix_dir / "summary.json")["builds_observed"],
        "namespaces": {
            "paired_world_ids": len(world_ids), "original_world_ids": len(stock_ids),
            "shared_world_ids": len(world_ids & stock_ids),
            "name_differences_in_shared_world": sum(row["name"] != stock[row["number"]]["name"]
                for row in world["rows"] if row["number"] in world_ids & stock_ids),
            "paired_only_world_ids": sorted(world_ids - stock_ids), "original_only_world_ids": sorted(stock_ids - world_ids),
            "reserved_zero": 0,
        },
        "summary": counts(rows),
        "by_namespace_direction": {f"{channel}_{direction}": counts(
            [row for row in rows if row["channel"] == channel and row["direction"] == direction])
            for channel in ("world", "auth") for direction in ("tx", "rx")},
        "by_family": {name: counts(group) for name, group in sorted(groups.items())},
        "rows": rows,
    }
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(out, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(f"{len(rows)} directions checked, {len(world_ids)} paired world IDs, {len(stock_ids)} original world IDs")


if __name__ == "__main__":
    main()
