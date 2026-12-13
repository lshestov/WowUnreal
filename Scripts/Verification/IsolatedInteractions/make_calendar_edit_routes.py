"""Generate GameplayProbe phases for updating a saved personal calendar event."""

import argparse
from datetime import date
import json
from pathlib import Path
import re
import secrets
import sys


sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Calendar"))
from calendar_route import capture, click, frame, lua, make_probe, wait


OWNER = "Bankkeeper"
GUEST = "Banktester"
MISSING_GUEST = "Zzcalendrxqa"
DESCRIPTION = "Disposable calendar edit check"
EDITED_DESCRIPTION = "Meet five minutes later at the bridge"


def updated_title(title):
    match = re.fullmatch(r"QA Calendar ([a-f0-9]{16})", title)
    if not match:
        raise ValueError("Invalid fixture title")
    return "QA Updated " + match[1]


def make_route(today: date, title: str):
    edited = updated_title(title)
    target = date(today.year + (today.month == 12), today.month % 12 + 1, 15)
    if not 2000 <= target.year <= 2031:
        raise ValueError("The target month exceeds Wrath packed dates")

    def base(phase, player, saved_title=title, description=DESCRIPTION):
        return make_probe(phase, player, OWNER, GUEST, saved_title, description, today, target)

    def open_event(player, *, after_edit=False):
        args = (edited, EDITED_DESCRIPTION) if after_edit else (title, DESCRIPTION)
        spec, _ = base("invite", player, *args)
        stop = next(i for i, step in enumerate(spec["steps"])
                    if "and CalendarEventGetNumInvites() == 1 and not QAGuestIndex()" in step.get("condition", ""))
        spec["steps"] = spec["steps"][:stop]
        spec["qaPacketFrames"] = spec["qaPacketFrames"][:4]
        if after_edit:
            details = spec["steps"][-1]
            details["condition"] = details["condition"].replace(
                "eventType == CALENDAR_EVENTTYPE_OTHER", "eventType == CALENDAR_EVENTTYPE_MEETING")
        return spec

    def enabled(name):
        return f"({name}:IsEnabled() == 1 or {name}:IsEnabled() == true)"

    def invite_name(name):
        return [lua(f"CalendarCreateEventInviteEdit:SetText('{name}')"), click("CalendarCreateEventInviteButton")]

    def error_popup():
        return [
            wait("StaticPopup_FindVisible('CALENDAR_ERROR') and not CalendarIsActionPending()"),
            lua("QAErrorButton = assert(StaticPopup_FindVisible('CALENDAR_ERROR')):GetName()..'Button1'"),
        ]

    invite = open_event(OWNER)
    invite["steps"].extend([
        wait("CalendarCreateEventFrame:IsVisible() and CalendarCreateEventFrame.mode == 'edit' "
             "and CalendarEventGetNumInvites() == 1 and CalendarCanSendInvite()"),
        *invite_name(MISSING_GUEST),
        *error_popup(),
        capture("02-server-rejected-invitation"),
        click("QAErrorButton", dynamic=True),
        wait("CalendarEventGetNumInvites() == 1 and CalendarCanSendInvite()"),
        *invite_name(GUEST),
        wait("CalendarEventGetNumInvites() == 2 and QAGuestIndex(CALENDAR_INVITESTATUS_INVITED) "
             "and not CalendarIsActionPending()"),
        capture("03-invitation-retry-confirmed"),
    ])
    invite["qaPacketFrames"].extend([
        {**frame("invitationRequests", "tx", 0x431, 21, max_count=2), "minCount": 2},
        frame("serverRefusedMissingPlayer", "rx", 0x43D, 10, 10),
        frame("retryInvitationNotice", "rx", 0x43A, 21),
    ])

    edit = open_event(OWNER)
    edit["steps"].extend([
        wait("CalendarCreateEventFrame:IsVisible() and CalendarCreateEventFrame.mode == 'edit' "
             "and QAGuestIndex(CALENDAR_INVITESTATUS_INVITED) and not CalendarEventHaveSettingsChanged()"),
        lua(f"CalendarCreateEventTitleEdit:SetText('Unsaved selection'); assert(CalendarGetEventInfo() == '{title}')"),
        wait(enabled("CalendarCreateEventCreateButton")),
        click("CalendarCreateEventCloseButton"),
        lua("assert(not CalendarGetEventIndex() and not CalendarEventHaveSettingsChanged()); CalendarUpdateEvent()"),
        *error_popup(),
        capture("04-stale-selection-rejected"),
        click("QAErrorButton", dynamic=True),
        click("QAEvent", dynamic=True),
        wait(f"CalendarCreateEventFrame:IsVisible() and CalendarCreateEventTitleEdit:GetText() == '{title}' "
             "and not CalendarEventHaveSettingsChanged()"),
        lua(f"""
local _, _, _, _, _, _, _, _, _, _, _, hour, minute = CalendarGetEventInfo()
assert(minute == 0)
QAOldHour = hour
CalendarCreateEventTitleEdit:SetText('{edited}')
CalendarCreateEventDescriptionEdit:SetText('{EDITED_DESCRIPTION}')
CalendarCreateEventMinuteDropDown_OnClick({{value = 5}})
CalendarCreateEventTypeDropDown_OnClick({{GetID = function() return CALENDAR_EVENTTYPE_MEETING end}})
assert(CalendarGetEventInfo() == '{title}' and QAHasEvent())
"""),
        wait(enabled("CalendarCreateEventCreateButton")),
        click("CalendarCreateEventCreateButton"),
        wait(f"""(function()
local title, description, _, eventType, _, _, _, _, _, _, _, hour, minute = CalendarGetEventInfo()
return title == '{edited}' and description == '{EDITED_DESCRIPTION}' and eventType == CALENDAR_EVENTTYPE_MEETING
   and hour == QAOldHour and minute == 5 and not CalendarIsActionPending() and not CalendarEventHaveSettingsChanged()
   and CalendarGetNumDayEvents(0, {target.day}) == 1 and CalendarGetDayEvent(0, {target.day}, 1) == title
   and CalendarCreateEventTitleEdit:GetText() == title and QAGuestIndex(CALENDAR_INVITESTATUS_INVITED)
end)()"""),
        capture("05-owner-saved-edit"),
    ])
    body_text_bytes = len(edited.encode("utf-8")) + len(EDITED_DESCRIPTION.encode("utf-8"))
    edit["qaPacketFrames"].extend([
        frame("ownerUpdateRequest", "tx", 0x42E, 40 + body_text_bytes, 40 + body_text_bytes),
        frame("ownerUpdateAlert", "rx", 0x444, 37 + body_text_bytes, 37 + body_text_bytes),
    ])

    def respond(button, before, after, image):
        spec = open_event(GUEST, after_edit=True)
        spec["steps"].extend([
            wait(f"CalendarViewEventFrame:IsVisible() and QAGuestIndex(CALENDAR_INVITESTATUS_{before}) "
                 f"and {enabled(button)}"),
            lua("local _, _, _, _, _, _, _, _, _, _, _, _, minute = CalendarGetEventInfo(); "
                "assert(minute == 5 and not CalendarEventCanEdit())"),
            click(button),
            wait(f"QAGuestIndex(CALENDAR_INVITESTATUS_{after}) and not CalendarIsActionPending()"),
            capture(image),
        ])
        spec["qaPacketFrames"].extend([
            frame("guestResponse", "tx", 0x432, 20, 20),
            frame("publishedAttendance", "rx", 0x43C, 24),
            frame("clearPending", "rx", 0x4BB, 0, 0),
        ])
        return spec

    owner_delete = open_event(OWNER, after_edit=True)
    owner_delete["steps"].extend([
        wait("CalendarCreateEventFrame:IsVisible() and QAGuestIndex(CALENDAR_INVITESTATUS_DECLINED)"),
        capture("08-owner-reopened-with-declined-guest"),
        lua("""
local index = assert(QAGuestIndex(CALENDAR_INVITESTATUS_DECLINED))
QAInviteButton = nil
for _, button in ipairs(CalendarCreateEventInviteListScrollFrame.buttons) do
    if button.inviteIndex == index and button:IsVisible() then
        QAInviteButton = button:GetName()
        break
    end
end
assert(QAInviteButton and _G[QAInviteButton..'Status']:GetText() == CALENDAR_STATUS_DECLINED)
"""),
        click("QAInviteButton", dynamic=True, button="RightButton"),
        lua("assert(CalendarContextMenu.inviteButton == _G[QAInviteButton]); "
            "QAAction = QAMenu(REMOVE, CalendarInviteContextMenu_RemoveInvite)"),
        click("QAAction", dynamic=True),
        wait("CalendarEventGetNumInvites() == 1 and not QAGuestIndex() and not CalendarIsActionPending()"),
        click("CalendarCreateEventCloseButton"),
        click("QAEvent", dynamic=True, button="RightButton"),
        lua("assert(CalendarContextMenu.eventButton == _G[QAEvent] and QAHasEvent()); "
            "QAAction = QAMenu(CALENDAR_DELETE_EVENT, CalendarDayContextMenu_DeleteEvent)"),
        click("QAAction", dynamic=True),
        lua("QAConfirm = assert(StaticPopup_FindVisible('CALENDAR_DELETE_EVENT')):GetName()..'Button1'"),
        capture("09-owner-delete-confirmation"),
        click("QAConfirm", dynamic=True),
        wait(f"CalendarGetNumDayEvents(0, {target.day}) == 0 and not CalendarIsActionPending()"),
    ])
    owner_delete["qaPacketFrames"].extend([
        frame("removeGuestInvite", "tx", 0x433, 25),
        frame("removedInviteNotice", "rx", 0x43B, 15),
        frame("deleteEvent", "tx", 0x42F, 20, 20),
        frame("removedEventNotice", "rx", 0x443, 13, 13),
    ])

    return target, (
        ("create", 1, *base("create", OWNER)),
        ("invite", 1, invite, (0x431, 0x431)),
        ("owner-edit", 1, edit, (0x42E,)),
        ("guest-tentative", 0, respond("CalendarViewEventTentativeButton", "INVITED", "TENTATIVE", "06-guest-tentative"), (0x432,)),
        ("guest-decline", 0, respond("CalendarViewEventDeclineButton", "TENTATIVE", "DECLINED", "07-guest-declined"), (0x432,)),
        ("owner-delete", 1, owner_delete, (0x433, 0x42F)),
        ("guest-absent", 0, *base("absent", GUEST)),
    )


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--today", required=True, type=date.fromisoformat)
    parser.add_argument("--title", default="QA Calendar " + secrets.token_hex(8))
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    target_date, route = make_route(args.today, args.title)
    output = args.output
    output.mkdir(parents=True, exist_ok=True)
    manifest = []
    for phase, role, spec, writes in route:
        filename = f"{phase}.json"
        (output / filename).write_text(json.dumps(spec, indent=2) + "\n", encoding="utf-8")
        manifest.append({"phase": phase, "role": role, "file": filename, "writes": [f"{op:04X}" for op in writes]})
    print(json.dumps({"title": args.title, "updatedTitle": updated_title(args.title),
                      "date": target_date.isoformat(), "phases": manifest}, indent=2))
