"""Generate ordinary Windows client probes for an existing Onyxia raid lock."""

import argparse
import json
from pathlib import Path
import re


def lua(code):
    return {"op": "lua", "code": code}


def wait(condition):
    return {"op": "lua_wait", "condition": condition, "timeout": 14}


def click(frame, *, dynamic=False):
    return {"op": "click_frame", "nameFromGlobal" if dynamic else "name": frame, "timeout": 10}


def packet(name, direction, opcode, count, size=None, phase=None):
    row = {"name": name, "direction": direction, "opcode": opcode, "minCount": count, "maxCount": count}
    if size is not None:
        row.update(minBytes=size, maxBytes=size)
    if phase:
        row["phase"] = phase
    return row


def spec(character, save_id, start_map, phase):
    mutating = phase != "relog"
    before_extended = str(phase == "cancel").lower()
    after_extended = str(phase == "extend").lower()
    initial_button = "UNEXTEND_RAID_LOCK" if phase == "cancel" else "EXTEND_RAID_LOCK"
    next_button = "UNEXTEND_RAID_LOCK" if phase == "extend" else "EXTEND_RAID_LOCK"
    shift = 7 if phase == "extend" else -7
    notice = "RAID_INSTANCE_LOCK_EXTENDED" if phase == "extend" else "RAID_INSTANCE_LOCK_NOT_EXTENDED"
    marker = f"raid-extension-{phase}"

    setup = f"""
assert(UnitName('player') == '{character}')
SetCVar('calendarShowLockouts', '1')
local _, month, _, year = CalendarGetDate()
CalendarSetAbsMonth(month, year)
function QARaidSave()
    for i = 1, GetNumSavedInstances() do
        local name, id, reset, difficulty, locked, extended, high, raid = GetSavedInstanceInfo(i)
        if id == {save_id} and difficulty == 1 and locked and raid and name:find('Onyxia', 1, true) then
            return i, reset, extended, name, high
        end
    end
end
function QARaidMarker()
    for offset = 0, 2 do
        local _, _, days = CalendarGetMonth(offset)
        for day = 1, days do
            for index = 1, CalendarGetNumDayEvents(offset, day) do
                local name, _, _, kind = CalendarGetDayEvent(offset, day, index)
                if kind == 'RAID_LOCKOUT' and name and name:find('Onyxia', 1, true) then
                    local title, eventType, id, _, _, difficulty = CalendarGetRaidInfo(offset, day, index)
                    if title == name and eventType == kind and id == {save_id} and difficulty == 1 then
                        return offset, day, index
                    end
                end
            end
        end
    end
end
function QAShiftRaidDay(offset, day, delta)
    local _, _, days = CalendarGetMonth(offset)
    day = day + delta
    if day > days then return offset + 1, day - days end
    if day < 1 then
        local _, _, previous = CalendarGetMonth(offset - 1)
        return offset - 1, day + previous
    end
    return offset, day
end
function QARaidState(expected)
    local index, reset, extended = QARaidSave()
    return index and reset > 0 and extended == expected
end
QAConfirmations = 0
QARaidMessages = CreateFrame('Frame')
QARaidMessages:RegisterEvent('CHAT_MSG_SYSTEM')
QARaidMessages:SetScript('OnEvent', function(self, event, message)
    local placeholder = {notice}:find('%', 1, true)
    local prefix = placeholder and {notice}:sub(1, placeholder - 1)
    if message and prefix and message:find(prefix, 1, true) and message:find('Onyxia', 1, true) then
        QAConfirmations = QAConfirmations + 1
    end
end)
RequestRaidInfo()
OpenCalendar()
""".strip()

    steps = [
        {"op": "wait_world", "map": start_map, "timeout": 140},
        lua(setup),
        wait(f"QARaidState({before_extended}) and QARaidMarker() ~= nil"),
        lua("QAOldOffset, QAOldDay = QARaidMarker(); local _, reset = QARaidSave(); "
            "QAOldReset = reset; SlashCmdList['RAID_INFO']('')"),
        wait("RaidInfoFrame:IsVisible() and #RaidInfoScrollFrame.buttons > 0"),
        lua("local slot = assert(QARaidSave()); for _, button in ipairs(RaidInfoScrollFrame.buttons) do "
            "if button:IsVisible() and button:GetID() == slot then QARaidRow = button:GetName(); break end end; "
            "assert(QARaidRow)"),
        click("QARaidRow", dynamic=True),
        wait(f"RaidInfoExtendButton:IsVisible() and RaidInfoExtendButton:GetText() == {initial_button}"),
        {"op": "capture", "name": f"01-{phase}-initial-raid-info"},
        lua(f"print('QA_MOVE {marker}')"),
    ]
    if mutating:
        steps += [
            click("RaidInfoExtendButton"),
            wait(f"QARaidState({after_extended}) and RaidInfoExtendButton:GetText() == {next_button} "
                 "and QAConfirmations == 1"),
            lua(f"local _, reset = QARaidSave(); assert(math.abs(reset - QAOldReset - ({shift} * 86400)) < 45); "
                f"local wantOffset, wantDay = QAShiftRaidDay(QAOldOffset, QAOldDay, {shift}); "
                "local newOffset, newDay = QARaidMarker(); assert(newOffset == wantOffset and newDay == wantDay); "
                "assert(QAConfirmations == 1)"),
            {"op": "capture", "name": f"02-{phase}-confirmed-raid-info"},
        ]
    steps += [
        lua("HideUIPanel(FriendsFrame); ToggleCalendar()"),
        wait("CalendarFrame and CalendarFrame:IsVisible() and QARaidMarker() ~= nil"),
        lua("local offset, day, index = QARaidMarker(); local month, year = CalendarGetMonth(offset); "
            "CalendarSetAbsMonth(month, year); CalendarFrame_Update(); CalendarOpenEvent(0, day, index)"),
        wait("CalendarViewRaidFrame:IsVisible() and CalendarViewRaidDescription:GetText():find('Onyxia', 1, true)"),
        {"op": "capture", "name": f"03-{phase}-calendar-lockout"},
    ]

    count = int(mutating)
    return {"description": f"Permanent 10-player Onyxia lock, {phase}", "character": character,
            "width": 1280, "height": 900, "qaGm": False, "steps": steps, "qaPacketFrames": [
                packet("onlyRequestedRaidWrite", "tx", "0x0292", count, 9 if count else None),
                packet("onlyCorrespondingCalendarUpdate", "rx", "0x0471", count, 20 if count else None),
                packet("ordinaryRaidRefresh", "tx", "0x02CD", count, 0 if count else None, marker),
                packet("ordinarySavedListResponse", "rx", "0x02CC", count, 26 if count else None, marker),
            ]}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--character", default="Bankkeeper")
    parser.add_argument("--save-id", type=int, default=1)
    parser.add_argument("--start-map", type=int, default=0)
    parser.add_argument("--output", type=Path, default=Path(__file__).parent)
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z]{2,12}", args.character) or not 1 <= args.save_id <= 0x7fffffff:
        parser.error("Use a regular character name and a positive 32-bit save ID")
    args.output.mkdir(parents=True, exist_ok=True)
    for phase in ("extend", "cancel", "relog"):
        route = spec(args.character, args.save_id, args.start_map, phase)
        (args.output / f"raid-{phase}.json").write_text(json.dumps(route, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
