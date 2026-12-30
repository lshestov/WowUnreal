"""Verify the chat, combat-file format, and retained Lua tuple from the offline HUD run."""

import argparse
import json
from pathlib import Path
import re


ROOT = Path(__file__).resolve().parent
STAMP = r"\d{1,2}/\d{1,2} \d{2}:\d{2}:\d{2}\.\d{3}  "
FLAGS = r"0x[0-9a-f]+"
NO_SOURCE = rf"0x0{{16}},nil,{FLAGS},"
DESTINATION = rf'0x0{{15}}1,(?:"[^"\r\n]+"|nil),{FLAGS},'
SOURCE_NAME = re.escape(r'"QACombat, \"Source\\Name\""')
SOURCE = rf"0x0{{12}}1a04,{SOURCE_NAME},{FLAGS},"
CHAT = re.compile(STAMP + r"LogFixture says: QA_API26_(\d+) sample résumé")
FALL = re.compile(
    STAMP + rf"ENVIRONMENTAL_DAMAGE,{NO_SOURCE}{DESTINATION}FALLING,2600(\d),0,1,0,0,0,nil,nil,nil",
    re.IGNORECASE,
)
FORMATS = {
    "SWING_DAMAGE": re.compile(
        STAMP + rf"SWING_DAMAGE,{SOURCE}{DESTINATION}26131,0,1,0,0,0,1,nil,nil", re.IGNORECASE),
    "SPELL_AURA_APPLIED": re.compile(
        STAMP + rf'SPELL_AURA_APPLIED,{SOURCE}{DESTINATION}1243,"Power Word: Fortitude",0x2,BUFF', re.IGNORECASE),
    "SPELL_DISPEL": re.compile(
        STAMP + rf'SPELL_DISPEL,{SOURCE}{DESTINATION}527,"Dispel Magic",0x2,1243,"Power Word: Fortitude",2,BUFF',
        re.IGNORECASE),
    "LAVA": re.compile(
        STAMP + rf"ENVIRONMENTAL_DAMAGE,{NO_SOURCE}{DESTINATION}LAVA,26132,0,4,19,0,37,nil,nil,nil",
        re.IGNORECASE),
}


def get_log(capture, name):
    matches = list(capture.rglob(name))
    if len(matches) != 1:
        raise ValueError(f"Expected one {name} in the capture tree, got {len(matches)}")
    return matches[0]


def verify_chat(lines):
    markers = []
    for line in lines:
        if "QA_API26_" not in line:
            continue
        match = CHAT.fullmatch(line)
        if not match:
            raise ValueError("Unexpected chat fixture record")
        markers.append(int(match[1]))
    if markers != [2, 3, 4, 7]:
        raise ValueError(f"Unexpected chat markers {markers}")


def verify_combat(lines):
    actual = []
    for line in lines:
        if ",FALLING,2600" in line:
            match = FALL.fullmatch(line)
            if not match:
                raise ValueError("Environmental damage must write three integer mitigation fields")
            actual.append(int(match[1]))
        elif "QACombat" in line or "0x0000000000001a04" in line.lower() or ",LAVA,26132" in line:
            for kind, record in FORMATS.items():
                if record.fullmatch(line):
                    actual.append(kind)
                    break
            else:
                raise ValueError("Invalid combat fixture record")
    expected = [3, "SWING_DAMAGE", "SPELL_AURA_APPLIED", "SPELL_DISPEL", "LAVA", 4, 5, 7]
    if actual != expected:
        raise ValueError(f"Combat records {actual}, expected {expected}")


def verify(capture):
    probe = json.loads((capture / "probe.json").read_text(encoding="utf-8-sig"))
    spec = json.loads((ROOT / "372-player-logging-offline.json").read_text(encoding="utf-8-sig"))
    if probe.get("passed") is not True or probe.get("completedSteps") != len(spec["steps"]):
        raise ValueError("Offline combat-file probe did not complete")
    client_log = (capture / "client.log").read_text(encoding="utf-8-sig")
    if "QA_COMBAT25 CombatLog Lua tuple preserved" not in client_log or "Log file closed," not in client_log:
        raise ValueError("Missing unchanged Lua tuple or clean shutdown evidence")
    chat, combat = (get_log(capture, name) for name in ("WoWChatLog.txt", "WoWCombatLog.txt"))
    if chat.parent != combat.parent:
        raise ValueError("The two logs are not in the same profile directory")
    verify_chat(chat.read_text(encoding="utf-8").splitlines())
    verify_combat(combat.read_text(encoding="utf-8").splitlines())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture", type=Path, help="directory containing probe.json and the isolated user profile")
    args = parser.parse_args()
    try:
        verify(args.capture)
    except (OSError, ValueError) as error:
        parser.exit(1, f"{error}\n")
    print("Chat markers, retained combat tuple, and eight combat file records match.")


if __name__ == "__main__":
    main()
