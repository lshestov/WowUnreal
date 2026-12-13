"""Generate private-event guest-leave GameplayProbe phases from the stock QA route."""

import argparse
from datetime import date
from importlib.util import module_from_spec, spec_from_file_location
import json
from pathlib import Path
import re
import secrets


STOCK_ROUTE = Path(__file__).resolve().parent.parent / "Calendar" / "calendar_route.py"
DESCRIPTION = "Disposable calendar leave check"


def _stock_route(path):
    if not path.is_file():
        raise FileNotFoundError(f"Calendar route helper was not found at {path}")
    spec = spec_from_file_location("_wowunreal_calendar_route", path)
    if spec is None or spec.loader is None:
        raise ImportError(f"Unable to load the calendar route helper at {path}")
    module = module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def make_route(today: date, title: str, owner: str, guest: str, guest_guid: int,
               calendar_route_path: Path = STOCK_ROUTE):
    """Return the date and ordered (phase, character, spec, mutation opcodes) rows."""
    if (not all(re.fullmatch(r"[A-Za-z]{2,12}", name) for name in (owner, guest))
            or owner.casefold() == guest.casefold()):
        raise ValueError("Provide two distinct character names of 2 to 12 Latin letters")
    if not re.fullmatch(r"QA Calendar [a-f0-9]{16}", title) or not 1 <= guest_guid <= 0xFFFFFFFF:
        raise ValueError("Invalid fixture title or guest character GUID")
    target = date(today.year + (today.month == 12), today.month % 12 + 1, 15)
    if target.year > 2031 or target.year < 2000:
        raise ValueError("The target month exceeds Wrath packed dates")
    packed_guest = 1 + sum(bool(guest_guid & (0xFF << (8 * byte))) for byte in range(4))

    stock = _stock_route(calendar_route_path)
    capture, click, frame, lua, wait = stock.capture, stock.click, stock.frame, stock.lua, stock.wait

    def base(phase, player):
        return stock.make_probe(phase, player, owner, guest, title, DESCRIPTION, today, target)

    def open_event(player):
        # The invitation route has a shared prefix that opens and validates the
        # exact event before its first owner-only action. Keep that prefix.
        spec, _ = base("invite", player)
        owner_steps = next(i for i, step in enumerate(spec["steps"])
                           if "and CalendarEventGetNumInvites() == 1 and not QAGuestIndex()" in step.get("condition", ""))
        spec["steps"] = spec["steps"][:owner_steps]
        spec["qaPacketFrames"] = [item for item in spec["qaPacketFrames"] if item["opcode"] != "0431"
                                  and item["opcode"] != "043A"]
        return spec

    leave = open_event(guest)
    leave["steps"].extend([
        wait("CalendarViewEventFrame:IsVisible() and CalendarEventGetNumInvites() == 2 "
             "and QAGuestIndex(CALENDAR_INVITESTATUS_ACCEPTED) and not CalendarIsActionPending()"),
        lua("QAClosed = 0; local observer = CreateFrame('Frame'); observer:RegisterEvent('CALENDAR_CLOSE_EVENT'); "
            "observer:SetScript('OnEvent', function() QAClosed = QAClosed + 1 end)"),
        click("QAEvent", dynamic=True, button="RightButton"),
        lua("assert(CalendarContextMenu.eventButton == _G[QAEvent] and QAHasEvent()); "
            "QAAction = QAMenu(CALENDAR_REMOVE_INVITATION, CalendarDayContextMenu_RemoveInvite)"),
        capture("05-guest-remove-invitation-menu"),
        lua("print('QA_MOVE guest-removes-invitation')"),
        click("QAAction", dynamic=True),
        wait(f"CalendarGetNumDayEvents(0, {target.day}) == 0 and not CalendarIsActionPending() "
             f"and not CalendarViewEventFrame:IsVisible() and QAClosed == 1 "
             f"and CalendarGetNumPendingInvites() == 0 and CalendarGetFirstPendingInvite(0, {target.day}) == 0"),
        capture("06-guest-confirmed-removed"),
    ])
    leave["qaPacketFrames"].extend([
        frame("leaveRequest", "tx", 0x433, 24 + packed_guest, 24 + packed_guest),
        frame("guestRemovalAlert", "rx", 0x441, 17, 17),
        frame("eventInviteRemoved", "rx", 0x43B, 13 + packed_guest, 13 + packed_guest),
        {"name": "guestCannotDeleteEvent", "direction": "tx", "opcode": "042F", "minCount": 0, "maxCount": 0},
    ])

    owner_delete = open_event(owner)
    owner_delete["steps"].extend([
        wait("CalendarCreateEventFrame:IsVisible() and CalendarCreateEventFrame.mode == 'edit' "
             "and CalendarEventGetNumInvites() == 1 and not QAGuestIndex()"),
        lua(f"local name, _, _, _, _, rank, selfInvite = CalendarEventGetInvite(1); "
            f"assert(name == '{owner}' and rank == 'CREATOR' and selfInvite)"),
        capture("07-owner-event-retained-guest-removed"),
        click("CalendarCreateEventCloseButton"),
        wait("QAHasEvent() and QAFindDayButton().firstEventButton and QAFindDayButton().firstEventButton:IsVisible()"),
        lua("QAEvent = assert(QAFindDayButton().firstEventButton):GetName()"),
        click("QAEvent", dynamic=True, button="RightButton"),
        lua("assert(CalendarContextMenu.eventButton == _G[QAEvent] and QAHasEvent()); "
            "QAAction = QAMenu(CALENDAR_DELETE_EVENT, CalendarDayContextMenu_DeleteEvent)"),
        click("QAAction", dynamic=True),
        lua("QAConfirm = assert(StaticPopup_FindVisible('CALENDAR_DELETE_EVENT')):GetName()..'Button1'"),
        capture("08-owner-delete-confirmation"),
        click("QAConfirm", dynamic=True),
        wait(f"CalendarGetNumDayEvents(0, {target.day}) == 0 and not CalendarIsActionPending()"),
        capture("09-owner-event-removed"),
    ])
    owner_delete["qaPacketFrames"].extend([
        frame("deleteEvent", "tx", 0x42F, 20, 20),
        frame("removedEventNotice", "rx", 0x443, 13, 13),
        {"name": "ownerDidNotRemoveGuest", "direction": "tx", "opcode": "0433", "minCount": 0, "maxCount": 0},
    ])

    return target, (
        ("create", owner, *base("create", owner)),
        ("invite", owner, *base("invite", owner)),
        ("received", guest, *base("received", guest)),
        ("guest-leave", guest, leave, (0x433,)),
        ("owner-delete", owner, owner_delete, (0x42F,)),
        ("guest-absent", guest, *base("absent", guest)),
    )


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--today", required=True, type=date.fromisoformat, help="Local date shown by the realm calendar")
    parser.add_argument("--owner", required=True)
    parser.add_argument("--guest", required=True)
    parser.add_argument("--guest-guid", required=True, type=lambda value: int(value, 0))
    parser.add_argument("--title", default="QA Calendar " + secrets.token_hex(8))
    parser.add_argument("--output-dir", required=True, type=Path)
    parser.add_argument("--calendar-route", type=Path, default=STOCK_ROUTE)
    args = parser.parse_args()
    target_date, route = make_route(args.today, args.title, args.owner, args.guest, args.guest_guid, args.calendar_route)
    args.output_dir.mkdir(parents=True, exist_ok=True)
    manifest = []
    for phase, character, spec, writes in route:
        filename = f"calendar-{phase}.json"
        (args.output_dir / filename).write_text(json.dumps(spec, indent=2) + "\n", encoding="utf-8")
        manifest.append({"phase": phase, "character": character, "file": filename,
                         "writes": [f"{op:04X}" for op in writes]})
    summary = {"title": args.title, "date": target_date.isoformat(), "phases": manifest}
    (args.output_dir / "calendar-manifest.json").write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")
