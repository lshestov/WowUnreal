"""Generate paired GameplayProbe routes for a party-accept quest confirmation."""

import argparse
import json
from pathlib import Path
import re


QUESTS = {
    "historian": {
        "id": 3702, "title": "The Smoldering Ruins of Thaurissan", "npc": 8879,
        "spawn": 1753, "minimum_level": 50, "map": 0, "zone": 1537,
        "recipientPosition": [-4859.37, -1019.65, 505.80, 2.1293],
        "giverPosition": [-4859.98, -1018.63, 505.80, 2.1293],
    },
    "keeshan": {
        "id": 219, "title": "Missing In Action", "npc": 349,
        "spawn": 17874, "minimum_level": 19, "map": 0, "zone": 44,
        "recipientPosition": [-8759.72, -2186.60, 139.98, 6.10865],
        "giverPosition": [-8758.25, -2186.86, 139.98, 6.10865],
    },
}


def _lua(code):
    return {"op": "lua", "code": code}


def _wait(condition, timeout):
    return {"op": "lua_wait", "condition": condition, "timeout": timeout}


def _packet(name, direction, opcode, count, size=None, phase=None):
    expectation = {"name": name, "direction": direction, "opcode": opcode, "minCount": count, "maxCount": count}
    if size is not None:
        expectation.update(minBytes=size, maxBytes=size)
    if phase is not None:
        expectation["phase"] = phase
    return expectation


def make_routes(recipient_name, npc_accepter_name, fixture="historian", decision="accept"):
    if (not all(re.fullmatch(r"[A-Za-z]{2,12}", name) for name in (recipient_name, npc_accepter_name))
            or recipient_name.casefold() == npc_accepter_name.casefold()):
        raise ValueError("Provide two distinct character names of 2 to 12 Latin letters")
    if decision not in ("accept", "decline"):
        raise ValueError("Expected an accept or decline decision")
    quest = QUESTS[fixture]
    quest_id = quest["id"]
    title = quest["title"]
    accept = decision == "accept"
    popup_button = 1 if accept else 2
    confirm_bytes = 4 + len(title.encode("utf-8")) + 1 + 8

    def init(character, partner):
        return [
            {"op": "wait_world", "timeout": 140},
            {"op": "wait_floor", "timeout": 80},
            {"op": "assert_map", "id": quest["map"]},
            _lua(f"""
assert(UnitName('player') == '{character}' and UnitLevel('player') >= {quest['minimum_level']})
assert(GetNumPartyMembers() == 0 and GetNumRaidMembers() == 0 and not UnitIsDead('player'))
function QAQuestRow()
    for row = 1, GetNumQuestLogEntries() do
        if select(9, GetQuestLogTitle(row)) == {quest_id} then return row end
    end
end
function QAQuestPairReady()
    return GetNumPartyMembers() == 1 and UnitName('party1') == '{partner}' and UnitInRange('party1')
end
assert(not QAQuestRow())
""".strip()),
        ]

    receiver = [
        *init(recipient_name, npc_accepter_name),
        _lua(f"""
QAQuestConfirmations = {{}}
local observer = CreateFrame('Frame')
observer:RegisterEvent('QUEST_ACCEPT_CONFIRM')
observer:SetScript('OnEvent', function(_, _, who, title)
    table.insert(QAQuestConfirmations, {{who, title}})
end)
function QAQuestPopupReady()
    local event = QAQuestConfirmations[1]
    local popup = StaticPopup_FindVisible('QUEST_ACCEPT')
    if #QAQuestConfirmations ~= 1 or not event or not popup then return false end
    if event[1] ~= '{npc_accepter_name}' or event[2] ~= '{title}' or QAQuestRow() then return false end
    local label = _G[popup:GetName() .. 'Text']:GetText() or ''
    if not label:find(event[1], 1, true) or not label:find(event[2], 1, true) then return false end
    if popup.button1:GetText() ~= YES or popup.button2:GetText() ~= NO then return false end
    local button = popup.button{popup_button}
    if not button:IsVisible() or button:IsEnabled() ~= 1 then return false end
    QAQuestConfirmButton = button:GetName()
    return true
end
assert(not StaticPopup_FindVisible('QUEST_ACCEPT'))
print('QA_MOVE quest-confirm-wait')
InviteUnit('{npc_accepter_name}')
""".strip()),
        _wait("QAQuestPairReady()", 35),
        _wait("QAQuestPopupReady()", 40),
        {"op": "capture", "name": "01-stock-group-quest-confirmation"},
        _lua("assert(QAQuestPopupReady()); print('QA_MOVE quest-confirm-click')"),
        {"op": "click_frame", "nameFromGlobal": "QAQuestConfirmButton", "timeout": 8},
        _wait("not StaticPopup_FindVisible('QUEST_ACCEPT')", 8),
    ]
    if accept:
        receiver += [
            {"op": "wait_quest", "id": quest_id, "timeout": 15},
            _wait(f"QAQuestRow() and GetQuestLogTitle(QAQuestRow()) == '{title}' "
                  "and IsUnitOnQuest(QAQuestRow(), 'party1') == 1", 12),
            {"op": "key", "name": "L"},
            _wait("QuestLogFrame:IsVisible()", 8),
            _lua("QuestLog_SetSelection(QAQuestRow()); assert(IsUnitOnQuest(QAQuestRow(), 'player') == 1)"),
            {"op": "capture", "name": "02-confirmed-quest-in-recipient-journal"},
        ]
    else:
        receiver += [
            {"op": "wait", "seconds": 3},
            _lua("assert(#QAQuestConfirmations == 1 and QAQuestPairReady() and not QAQuestRow())"),
            {"op": "capture", "name": "02-declined-quest-absent"},
        ]

    giver = [
        *init(npc_accepter_name, recipient_name),
        _lua(f"""
local observer = CreateFrame('Frame')
observer:RegisterEvent('PARTY_INVITE_REQUEST')
observer:SetScript('OnEvent', function(_, _, inviter) QAQuestInviter = inviter end)
function QAQuestPartyInviteReady()
    local popup = StaticPopup_FindVisible('PARTY_INVITE')
    if QAQuestInviter ~= '{recipient_name}' or not popup or not popup.button1:IsVisible() then return false end
    QAQuestGroupButton = popup.button1:GetName()
    return true
end
print('QA_MOVE quest-giver-ready')
""".strip()),
        _wait("QAQuestPartyInviteReady()", 150),
        {"op": "click_frame", "nameFromGlobal": "QAQuestGroupButton", "timeout": 8},
        _wait("QAQuestPairReady()", 20),
        {"op": "select_entry", "entry": quest["npc"], "maxYards": 6, "timeout": 18},
        {"op": "interact"},
        {"op": "wait_menu", "timeout": 15},
        {"op": "quest", "id": quest_id, "timeout": 15},
        {"op": "wait_dialog", "id": quest_id, "timeout": 15},
        {"op": "wait", "seconds": 0.6},
        {"op": "capture", "name": "01-npc-quest-offer"},
        _lua("assert(QAQuestPairReady() and not QAQuestRow()); print('QA_MOVE quest-npc-accept')"),
        # The recipient owns the foreground. Invoke the active NPC dialog on its own client.
        {"op": "accept"},
        {"op": "wait_quest", "id": quest_id, "timeout": 15},
    ]
    if accept:
        giver += [
            _wait("QAQuestRow() and IsUnitOnQuest(QAQuestRow(), 'party1') == 1", 65),
            {"op": "capture", "name": "02-npc-accepted-and-member-confirmed"},
            {"op": "wait", "seconds": 5},
        ]
    else:
        giver += [
            {"op": "wait", "seconds": 20},
            _lua("assert(QAQuestRow() and not IsUnitOnQuest(QAQuestRow(), 'party1'))"),
        ]

    def spec(character, role, steps, packet_frames):
        return {
            "description": f"{role} in a live party-accept confirmation for quest {quest_id} ({decision})",
            "character": character,
            "width": 1280,
            "height": 900,
            "qaPacketFrames": packet_frames,
            "steps": steps,
        }

    receiver_packets = [
        _packet("total-live-confirmations", "rx", "019C", 1),
        _packet("one-live-party-confirmation", "rx", "019C", 1, confirm_bytes, "quest-confirm-wait"),
        _packet("total-confirm-responses", "tx", "019B", int(accept)),
        _packet("no-confirm-before-stock-button", "tx", "019B", 0, phase="quest-confirm-wait"),
        _packet("stock-button-response", "tx", "019B", int(accept), 4 if accept else None, "quest-confirm-click"),
        _packet("no-ordinary-quest-sharing", "rx", "0188", 0),
        _packet("no-ordinary-quest-accept", "tx", "0189", 0),
    ]
    giver_packets = [
        _packet("total-npc-accepts", "tx", "0189", 1),
        _packet("one-accept-at-npc", "tx", "0189", 1, 16, "quest-npc-accept"),
        _packet("no-manual-quest-sharing", "tx", "019D", 0),
    ]
    return spec(recipient_name, "recipient", receiver, receiver_packets), spec(npc_accepter_name, "NPC accepter", giver, giver_packets)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--recipient", required=True)
    parser.add_argument("--npc-accepter", required=True)
    parser.add_argument("--fixture", choices=QUESTS, default="historian")
    parser.add_argument("--decision", choices=("accept", "decline"), default="accept")
    parser.add_argument("--output-dir", required=True, type=Path)
    args = parser.parse_args()
    routes = make_routes(args.recipient, args.npc_accepter, args.fixture, args.decision)
    args.output_dir.mkdir(parents=True, exist_ok=True)
    for role, route in zip(("recipient", "npc-accepter"), routes):
        path = args.output_dir / f"{args.fixture}-{args.decision}-{role}.json"
        path.write_text(json.dumps(route, indent=2) + "\n", encoding="utf-8")
