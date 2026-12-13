"""Build the Onyxia transfer and arrival checks on the two-player raid fixture."""

import argparse
import json
from pathlib import Path

from make_raid_lock_routes import lua, make_route, packet


MEMBER = "Banktester"
SAVE_ID = 1
ARRIVAL = [29.1607, -71.3372, -8.18032]
PORTAL_PHASE = "portal-entry"


def portal_route():
    spec = make_route(MEMBER, SAVE_ID, "decline", enter_at_portal=True)
    steps = spec["steps"]
    walk = next(i for i, step in enumerate(steps) if step.get("enterMap") == 249)
    steps[walk:walk] = [
        lua(f"assert(UnitName('player') == '{MEMBER}' and UnitLevel('player') == 80 and not UnitIsDead('player')); "
            f"assert(GetNumRaidMembers() == 2); print('QA_MOVE {PORTAL_PHASE}')"),
        {"op": "capture", "name": "00-outside-onyxia-portal", "timeout": 6},
    ]
    inside = next(i for i, step in enumerate(steps) if step["op"] == "wait_world" and step["map"] == 249)
    steps[inside]["timeout"] = 25
    steps[inside:inside] = [{"op": "capture", "name": "01-after-world-transfer", "timeout": 6}]
    steps[inside + 2:inside + 2] = [
        {"op": "capture", "name": "02-first-ready-world", "timeout": 6},
        {"op": "wait_floor", "timeout": 8},
        {"op": "assert_position", "position": ARRIVAL, "tolerance": 2.5, "timeout": 3},
        {"op": "survey", "name": "entrance-floor", "min": [ARRIVAL[0] - 1, ARRIVAL[1] - 1, ARRIVAL[2]],
         "max": [ARRIVAL[0] + 1, ARRIVAL[1] + 1, ARRIVAL[2] + 3], "spacing": 0.5},
    ]
    warning = next(step for step in steps if step.get("name") == "01-stock-raid-lock-warning")
    warning.update(name="03-grounded-raid-lock-warning", timeout=6)
    after_decline = next(step for step in steps if step.get("name") == "02-left-raid-without-permanent-bind")
    after_decline["name"] = "04-returned-to-kalimdor"
    return_floor = max(i for i, step in enumerate(steps) if step["op"] == "wait_floor")
    steps.insert(return_floor, {"op": "wait_world", "map": 1, "timeout": 40})
    spec.update(description="Onyxia portal entry, first available frames, entrance floor and ordinary refusal", qaGm=False)
    spec["qaPacketFrames"][:0] = [
        packet("realAreaTrigger", "tx", "0x00B4", 1, 4, PORTAL_PHASE),
        packet("portalNewWorld", "rx", "0x003E", 1, 20, PORTAL_PHASE),
        packet("portalWorldportAck", "tx", "0x00DC", 1, 0, PORTAL_PHASE),
        packet("noPortalRejection", "rx", "0x02B8", 0, phase=PORTAL_PHASE),
    ]
    return spec


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    args.output.parent.mkdir(exist_ok=True, parents=True)
    args.output.write_text(json.dumps(portal_route(), indent=2) + "\n", encoding="utf-8")
