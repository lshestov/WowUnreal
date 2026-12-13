"""Write native-client raid lock probes without connecting to the realm."""

import argparse
import json
from pathlib import Path
import re


DECISIONS = ("accept", "decline", "timeout")
ONYXIA_MAP = 249


def lua(code):
    return {"op": "lua", "code": code}


def wait(condition, timeout):
    return {"op": "lua_wait", "condition": condition, "timeout": timeout}


def packet(name, direction, opcode, count, size=None, phase=None):
    expectation = {"name": name, "direction": direction, "opcode": opcode, "minCount": count, "maxCount": count}
    if size is not None:
        expectation.update(minBytes=size, maxBytes=size)
    if phase is not None:
        expectation["phase"] = phase
    return expectation


def make_route(character, raid_save_id, decision, *, enter_at_portal=False):
    if not re.fullmatch(r"[A-Za-z]{2,12}", character):
        raise ValueError("Provide a character name of 2 to 12 Latin letters")
    if not 1 <= raid_save_id <= 0xFFFFFFFF or decision not in DECISIONS:
        raise ValueError("Invalid raid save ID or decision")
    button = "button1" if decision == "accept" else "button2"
    steps = []
    if enter_at_portal:
        # Use the same entrance as the stock 206-onyxia-raid-boot-countdown route.
        steps.extend([
            {"op": "wait_world", "map": 1, "timeout": 140},
            {"op": "wait_floor", "timeout": 30},
            wait("GetNumRaidMembers() > 0", 12),
            {"op": "walk", "position": [-4757.0, -3752.75, 51.9], "range": 2.4,
             "direct": True, "enterMap": ONYXIA_MAP, "timeout": 15},
        ])
    steps.extend([
        {"op": "wait_world", "map": ONYXIA_MAP, "timeout": 140},
        lua(f"""
assert(UnitName('player') == '{character}' and UnitLevel('player') == 80 and not UnitIsDead('player'))
function QARaidLockReady()
    local name, kind = GetInstanceInfo()
    local popup = StaticPopup_FindVisible('INSTANCE_LOCK')
    local remaining, previous, total, completed = GetInstanceLockTimeRemaining()
    if not popup or kind ~= 'raid' or remaining <= 3 or remaining > 60 then return false end
    if previous or total ~= 1 or completed ~= 1 then return false end
    local encounter, _, defeated = GetInstanceLockTimeRemainingEncounter(1)
    if encounter ~= 'Onyxia' or not defeated then return false end
    local label = _G[popup:GetName() .. 'Text']:GetText() or ''
    if not name or not label:find(name, 1, true) or popup.button1:GetText() ~= ACCEPT
        or popup.button2:GetText() ~= INSTANCE_LEAVE then return false end
    if not popup.{button}:IsVisible() or popup.{button}:IsEnabled() ~= 1 then return false end
    QARaidLockButton = popup.{button}:GetName()
    return true
end
function QAHasPermanentRaidLock()
    for i = 1, GetNumSavedInstances() do
        local _, id, _, difficulty, locked = GetSavedInstanceInfo(i)
        if id == {raid_save_id} and difficulty == 1 and locked then return true end
    end
    return false
end
function QAWaitForPermanentRaidLock()
    if QAHasPermanentRaidLock() then return true end
    local now = GetTime()
    if not QANextRaidInfo or now >= QANextRaidInfo then
        RequestRaidInfo()
        QANextRaidInfo = now + 1
    end
    return false
end
""".strip()),
        wait("QARaidLockReady()", 10),
        {"op": "capture", "name": "01-stock-raid-lock-warning"},
        {"op": "assert_map", "id": ONYXIA_MAP},
        lua(f"assert(not QAHasPermanentRaidLock()); print('QA_MOVE raid-lock-{decision}')"),
    ])
    if decision == "timeout":
        steps.append(wait("GetInstanceLockTimeRemaining() == 0 and not StaticPopup_FindVisible('INSTANCE_LOCK')", 70))
    else:
        steps.extend([
            lua("assert(QARaidLockReady())"),
            {"op": "click_frame", "nameFromGlobal": "QARaidLockButton", "timeout": 8},
            wait("GetInstanceLockTimeRemaining() == 0 and not StaticPopup_FindVisible('INSTANCE_LOCK')", 8),
        ])
    if decision == "decline":
        steps.extend([
            wait("select(2, GetInstanceInfo()) == 'none'", 20),
            {"op": "wait_floor", "timeout": 45},
            {"op": "assert_map", "id": 1},
            lua("assert(not QAHasPermanentRaidLock())"),
            {"op": "capture", "name": "02-left-raid-without-permanent-bind"},
        ])
    else:
        steps.extend([
            wait("QAWaitForPermanentRaidLock()", 15),
            {"op": "assert_map", "id": ONYXIA_MAP},
            {"op": "capture", "name": "02-permanent-bind-inside-raid"},
        ])
    return {
        "description": f"Onyxia raid lock warning ({decision})",
        "character": character,
        "width": 1280,
        "height": 900,
        "steps": steps,
        "qaPacketFrames": [
            packet("realRaidLockWarning", "rx", "0x0147", 1, 9),
            packet("decisionPacketCount", "tx", "0x013F", int(decision != "timeout")),
            packet("decisionPacketShape", "tx", "0x013F", int(decision != "timeout"), 1,
                   f"raid-lock-{decision}"),
            packet("raidSaveCreated", "rx", "0x02CB", int(decision != "decline"), 4,
                   f"raid-lock-{decision}" if decision != "decline" else None),
        ],
    }


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--character", required=True)
    parser.add_argument("--raid-save-id", required=True, type=lambda value: int(value, 0))
    parser.add_argument("--decision", choices=DECISIONS, help="Generate all three outcomes when omitted")
    parser.add_argument("--enter-at-portal", action="store_true", help="Start outside Onyxia's portal in Dustwallow Marsh")
    parser.add_argument("--output-dir", required=True, type=Path)
    args = parser.parse_args()
    decisions = (args.decision,) if args.decision else DECISIONS
    routes = {decision: make_route(args.character, args.raid_save_id, decision, enter_at_portal=args.enter_at_portal)
              for decision in decisions}
    args.output_dir.mkdir(parents=True, exist_ok=True)
    for decision, route in routes.items():
        path = args.output_dir / f"raid-lock-{decision}.json"
        path.write_text(json.dumps(route, indent=2) + "\n", encoding="utf-8")
