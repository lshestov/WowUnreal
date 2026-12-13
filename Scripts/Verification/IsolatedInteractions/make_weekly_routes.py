"""Build read-only Raid Info and Calendar probes for a weekly rollover."""

import argparse
from datetime import datetime
import json
from pathlib import Path

from make_extension_routes import lua, packet, wait


ROLES = ("Banktester", "Bankkeeper")
SAVE_IDS = (2, 1)
ROLLOVER = "weekly-rollover"
DAY = 86400
WEEK = 7 * DAY


def expected_calendar(epoch):
    date = datetime.fromtimestamp(epoch)
    return "{%d, %d, %d, %d, %d}" % (date.year, date.month, date.day, date.hour, date.minute)


def route(role, start_map, phase, initial, final=None, timeout=14):
    """A state is (absolute deadline in seconds, extended), or None for no save."""
    character, save_id = ROLES[role], SAVE_IDS[role]
    live = phase == "live"
    setup = f"""
assert(UnitName('player') == '{character}')
SetCVar('calendarShowLockouts', '1')
local _, month, _, year = CalendarGetDate()
CalendarSetAbsMonth(month, year)
function QAWeeklySave()
    local name, id, reset, difficulty, locked, extended, _, raid, players = GetSavedInstanceInfo(1)
    if GetNumSavedInstances() == 1 and id == {save_id} and difficulty == 1 and locked and raid
            and players == 10 and name and name:find('Onyxia', 1, true) then
        return reset, extended
    end
end
function QAWeeklyMarkers()
    local matches = {{}}
    for offset = -1, 2 do
        local month, year, days = CalendarGetMonth(offset)
        for day = 1, days do
            for index = 1, CalendarGetNumDayEvents(offset, day) do
                local name, _, _, kind = CalendarGetDayEvent(offset, day, index)
                if kind == 'RAID_LOCKOUT' and name and name:find('Onyxia', 1, true) then
                    local title, eventType, id, hour, minute, difficulty = CalendarGetRaidInfo(offset, day, index)
                    matches[#matches + 1] = {{year, month, day, hour, minute, offset, index, id, difficulty,
                                              title == name and eventType == kind}}
                end
            end
        end
    end
    return matches
end
function QAWeeklyState(deadline, extended, stamp)
    local markers = QAWeeklyMarkers()
    if not deadline then return GetNumSavedInstances() == 0 and #markers == 0 end
    local reset, flag = QAWeeklySave()
    if not reset or reset <= 0 or flag ~= extended or math.abs(time() + reset - deadline) > 45
            or #markers ~= 1 then return false end
    local marker = markers[1]
    for i = 1, 5 do if marker[i] ~= stamp[i] then return false end end
    return marker[8] == {save_id} and marker[9] == 1 and marker[10]
end
function QAWeeklyRaidPanel(hasSave, extended)
    if not RaidFrame:IsVisible() then return false end
    if not hasSave then
        if RaidFrameRaidInfoButton:IsEnabled() ~= 0 then return false end
        for _, row in ipairs(RaidInfoScrollFrame.buttons) do if row:IsVisible() then return false end end
        return true
    end
    if not RaidInfoFrame:IsVisible() then return false end
    for _, row in ipairs(RaidInfoScrollFrame.buttons) do
        if row:IsVisible() and row:GetID() == 1 and row.instanceID == {save_id} then
            RaidInfoInstance_OnClick(row)
            local label = extended and UNEXTEND_RAID_LOCK or EXTEND_RAID_LOCK
            return row.extended:IsVisible() == extended and RaidInfoExtendButton:IsEnabled() == 1
                and RaidInfoExtendButton:GetText() == label
        end
    end
    return false
end
function QAWeeklyOpenMarker()
    local marker = assert(QAWeeklyMarkers()[1])
    CalendarSetAbsMonth(marker[2], marker[1])
    CalendarFrame_Update()
    CalendarOpenEvent(0, marker[3], marker[7])
end
function QAWeeklyDetailMatches(stamp)
    if not CalendarViewRaidFrame:IsVisible() then return false end
    local detail = CalendarViewRaidDescription:GetText()
    return detail and detail:find('Onyxia', 1, true)
        and detail:find(GameTime_GetFormattedTime(stamp[4], stamp[5], true), 1, true)
end
QAWeeklyEvents = {{calendar = 0, raid = 0}}
QAWeeklyFrame = CreateFrame('Frame')
QAWeeklyFrame:RegisterEvent('CALENDAR_UPDATE_EVENT_LIST')
QAWeeklyFrame:RegisterEvent('UPDATE_INSTANCE_INFO')
QAWeeklyFrame:SetScript('OnEvent', function(self, event)
    local key = event == 'UPDATE_INSTANCE_INFO' and 'raid' or 'calendar'
    QAWeeklyEvents[key] = QAWeeklyEvents[key] + 1
end)
RequestRaidInfo()
OpenCalendar()
""".strip()
    steps = [{"op": "wait_world", "map": start_map, "timeout": 140}, lua(setup)]

    def lua_bool(value):
        return "true" if value else "false"

    def predicate(state):
        if state is None:
            return "QAWeeklyState()"
        deadline, extended = state
        return f"QAWeeklyState({deadline}, {lua_bool(extended)}, {expected_calendar(deadline)})"

    def raid_panel(state, label):
        has_save = state is not None
        extended = has_save and state[1]
        steps.extend([
            lua("SlashCmdList['RAID_INFO']('')" if has_save else "ToggleFriendsFrame(5)"),
            wait(f"QAWeeklyRaidPanel({lua_bool(has_save)}, {lua_bool(extended)})"),
            {"op": "capture", "name": label},
        ])

    def calendar_panel(state, label):
        if state is not None:
            steps.extend([
                lua("QAWeeklyOpenMarker()"),
                wait(f"QAWeeklyDetailMatches({expected_calendar(state[0])})"),
            ])
        steps.append({"op": "capture", "name": label})

    steps.append(wait(f"QAWeeklyEvents.raid > 0 and QAWeeklyEvents.calendar > 0 and {predicate(initial)}"))
    raid_panel(initial, "01-raid-info")
    steps.extend([
        lua("HideUIPanel(FriendsFrame); QAOpeningCalendarUpdates = QAWeeklyEvents.calendar; ToggleCalendar()"),
        wait("CalendarFrame and CalendarFrame:IsVisible() and QAWeeklyEvents.calendar > QAOpeningCalendarUpdates "
             f"and {predicate(initial)}"),
    ])
    calendar_panel(initial, "02-calendar")

    expectations = [
        packet("noExtensionRequest", "tx", "0x0292", 0),
        packet("noExtensionConfirmation", "rx", "0x0471", 0),
    ]
    for name, direction, opcode, size in [
        ("initialRaidRequest", "tx", "0x02CD", 0),
        ("initialCalendarRequest", "tx", "0x0429", 0),
        ("initialRaidSnapshot", "rx", "0x02CC", 26 if initial else 4),
        ("initialCalendarSnapshot", "rx", "0x0436", None),
    ]:
        requirement = packet(name, direction, opcode, 1, size, "login")
        requirement.pop("maxCount")
        expectations.append(requirement)
    if live:
        steps.extend([
            lua("QAOldRaidUpdates = QAWeeklyEvents.raid; QAOldCalendarUpdates = QAWeeklyEvents.calendar; "
                f"print('QA_MOVE {ROLLOVER}')"),
            {"op": "lua_wait", "timeout": timeout,
             "condition": "QAWeeklyEvents.raid > QAOldRaidUpdates and QAWeeklyEvents.calendar > QAOldCalendarUpdates "
                          f"and {predicate(final)}"},
            lua("print('QA_MOVE weekly-after'); assert(CalendarFrame:IsVisible())"),
        ])
        if final is None:
            steps.append(wait("not CalendarViewRaidFrame:IsVisible()"))
            calendar_panel(final, "03-calendar-after-reset")
        elif datetime.fromtimestamp(initial[0]).strftime("%Y-%m") == datetime.fromtimestamp(final[0]).strftime("%Y-%m"):
            steps.extend([
                wait(f"QAWeeklyDetailMatches({expected_calendar(final[0])})"),
                {"op": "capture", "name": "03-calendar-after-reset"},
            ])
        else:
            calendar_panel(final, "03-calendar-after-reset")
        steps.append(lua("ToggleCalendar()"))
        raid_panel(final, "04-raid-info-after-reset")
        expectations.extend([
            packet("weeklyCalendarPush", "rx", "0x0436", 1, phase=ROLLOVER),
            packet("weeklyRaidPush", "rx", "0x02CC", 1, 26 if final else 4, ROLLOVER),
            packet("weeklyRemovedPacket", "rx", "0x043F", int(final is None), 20, ROLLOVER),
            packet("noRaidRequery", "tx", "0x02CD", 0, phase=ROLLOVER),
            packet("noCalendarRequery", "tx", "0x0429", 0, phase=ROLLOVER),
        ])

    return {
        "description": f"Read-only Onyxia weekly reset, {character}, {phase}",
        "character": character,
        "width": 1280,
        "height": 900,
        "qaGm": False,
        "steps": steps,
        "qaPacketFrames": expectations,
    }

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("phase", choices=("baseline", "live", "after", "expired"))
    parser.add_argument("--due", type=int, help="Pre-reset deadline (Unix seconds)")
    parser.add_argument("--next", type=int, help="Expected server deadline after the reset")
    parser.add_argument("--start-map", type=int, default=0)
    parser.add_argument("--timeout", type=int, default=240)
    parser.add_argument("--output", type=Path, default=Path(__file__).parent)
    args = parser.parse_args()
    if args.phase in ("live", "baseline") and not args.due:
        parser.error("Provide the original instance_reset deadline with --due")
    if args.phase in ("live", "after") and not args.next:
        parser.error("Provide the following reset deadline with --next")
    if args.phase == "live" and (args.next <= args.due or args.timeout < 1):
        parser.error("Expected increasing timestamps and a positive timeout")
    args.output.mkdir(parents=True, exist_ok=True)
    for index, character in enumerate(ROLES):
        initial = final = None
        if args.phase in ("live", "baseline"):
            initial = (args.due + index * WEEK, bool(index))
        if args.phase == "after" and index:
            initial = (args.next, False)
        if args.phase == "live" and index:
            final = (args.next, False)
        spec = route(index, args.start_map, args.phase, initial, final, args.timeout)
        name = f"weekly-{args.phase}-{character.lower()}.json"
        (args.output / name).write_text(json.dumps(spec, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
