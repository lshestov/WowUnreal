"""Generate standard GameplayProbe steps for the stock calendar."""

from datetime import date
import json


ALL_WRITES = frozenset((*range(0x42B, 0x436), 0x446, 0x45F, 0x4BA))
PHASE_WRITES = {
    "create": (0x42D,),
    "invite": (0x431,),
    "received": (0x432,),
    "remove": (0x433, 0x42F),
    "absent": (),
}


def lua(code):
    return {"op": "lua", "code": code}


def wait(condition, timeout=20):
    return {"op": "lua_wait", "condition": condition, "timeout": timeout}


def click(name, *, dynamic=False, button="LeftButton"):
    return {"op": "click_frame", "nameFromGlobal" if dynamic else "name": name, "button": button, "timeout": 12}


def capture(name):
    return {"op": "capture", "name": name}


def frame(name, direction, opcode, minimum=0, maximum=0xFFFFFF, max_count=1):
    return {"name": name, "direction": direction, "opcode": f"{opcode:04X}",
            "minBytes": minimum, "maxBytes": maximum, "minCount": 1, "maxCount": max_count}


def make_probe(phase: str, player: str, owner: str, guest: str, title: str, description: str,
               today: date, target: date) -> tuple[dict, tuple[int, ...]]:
    player, owner, guest, title, description = (json.dumps(value) for value in (player, owner, guest, title, description))
    steps = [
        {"op": "wait_world", "timeout": 140},
        {"op": "wait_floor", "timeout": 50},
        lua(f"""
assert(UnitName('player') == {player})
local observer = CreateFrame('Frame')
observer:RegisterEvent('CALENDAR_UPDATE_EVENT_LIST')
observer:SetScript('OnEvent', function() QAList = true end)
function QAFindDayButton()
  for i = 1, 42 do
    local day = _G['CalendarDayButton'..i]
    if day.monthOffset == 0 and day.day == {target.day} and day:IsVisible() then
      return day
    end
  end
end
function QAHasEvent()
  return CalendarGetNumDayEvents(0, {target.day}) == 1
      and CalendarGetDayEvent(0, {target.day}, 1) == {title}
end
function QAGuestIndex(expectedStatus)
  for i = 1, CalendarEventGetNumInvites() do
    local name, _, _, _, status, role = CalendarEventGetInvite(i)
    if name == {guest} and (not expectedStatus or status == expectedStatus) and role ~= 'CREATOR' then
      return i
    end
  end
end
function QAMenu(label, callback)
  assert(CalendarContextMenu:IsVisible(), 'Expected the stock context menu')
  local result
  for i = 1, UIMenu_GetNumButtons(CalendarContextMenu) do
    local button = _G['CalendarContextMenuButton'..i]
    if button:IsVisible() and button.func == callback and button:GetText() == label then
      assert(not result, 'Ambiguous calendar action')
      result = button:GetName()
    end
  end
  return assert(result, 'Expected the exact calendar action')
end
ToggleCalendar()
"""),
        wait("QAList and CalendarFrame and CalendarFrame:IsVisible()"),
        lua(f"local _, m, _, y = CalendarGetDate(); assert(m == {today.month} and y == {today.year})"),
        click("CalendarNextMonthButton"),
        wait(f"CalendarFrame.viewedMonth == {target.month} and CalendarFrame.viewedYear == {target.year} and QAFindDayButton()"),
        lua("QADay = assert(QAFindDayButton()):GetName()"),
    ]
    frames = [
        frame("openCalendar", "tx", 0x429, 0, 0, max_count=4),
        frame("calendarList", "rx", 0x436, 32, max_count=4),
    ]
    if phase in ("create", "absent"):
        steps.append(lua(f"assert(CalendarGetNumDayEvents(0, {target.day}) == 0)"))
    if phase == "create":
        steps.extend([
            lua("assert(type(CalendarNewEvent) == 'function' and type(CalendarAddEvent) == 'function', "
                "'Calendar create requires a mutation-capable client')"),
            click("QADay", dynamic=True, button="RightButton"),
            lua("assert(CalendarContextMenu.dayButton == QAFindDayButton()); "
                "QAAction = QAMenu(CALENDAR_CREATE_EVENT, CalendarDayContextMenu_CreateEvent)"),
            click("QAAction", dynamic=True),
            wait("CalendarCreateEventFrame:IsVisible() and CalendarCreateEventFrame.mode == 'create'"),
            lua(f"assert(CalendarEventGetCalendarType() == 'PLAYER'); CalendarCreateEventTitleEdit:SetText({title}); "
                f"CalendarCreateEventDescriptionEdit:SetText({description})"),
            wait("CalendarCreateEventCreateButton:IsEnabled() == 1 or CalendarCreateEventCreateButton:IsEnabled() == true"),
            click("CalendarCreateEventCreateButton"),
            wait("QAHasEvent()"),
            capture("01-personal-event-created"),
        ])
        frames.extend([frame("createEvent", "tx", 0x42D, 26), frame("createdEvent", "rx", 0x437, 35, max_count=3)])
    elif phase in ("invite", "received", "remove"):
        steps.extend([
            wait("QAHasEvent() and QAFindDayButton().firstEventButton and QAFindDayButton().firstEventButton:IsVisible()"),
            lua("QAEvent = assert(QAFindDayButton().firstEventButton):GetName()"),
            click("QAEvent", dynamic=True),
            # The stock CALENDAR_CREATEEVENTFRAME_DEFAULT_REPEAT_OPTION is index 1.
            wait(f"(function() local title, description, creator, eventType, repeatOption, _, _, _, m, d, y = CalendarGetEventInfo(); "
                 f"return title == {title} and description == {description} and creator == {owner} and "
                 f"eventType == CALENDAR_EVENTTYPE_OTHER and repeatOption == 1 and "
                 f"m == {target.month} and d == {target.day} and y == {target.year} and CalendarEventGetCalendarType() == 'PLAYER' end)()"),
        ])
        frames.extend([frame("getEvent", "tx", 0x42A, 8, 8, max_count=4), frame("eventDetails", "rx", 0x437, 35, max_count=4)])
    if phase == "invite":
        steps.extend([
            wait("CalendarCreateEventFrame:IsVisible() and CalendarCreateEventFrame.mode == 'edit' "
                 "and CalendarEventGetNumInvites() == 1 and not QAGuestIndex() and CalendarCanSendInvite()"),
            lua(f"CalendarCreateEventInviteEdit:SetText({guest})"),
            click("CalendarCreateEventInviteButton"),
            wait("CalendarEventGetNumInvites() == 2 and QAGuestIndex(CALENDAR_INVITESTATUS_INVITED)"),
            capture("02-owner-invite-list"),
        ])
        frames.extend([frame("invitePlayer", "tx", 0x431, 21), frame("ownerInviteNotice", "rx", 0x43A, 21)])
    elif phase == "received":
        steps.extend([
            wait("CalendarViewEventFrame:IsVisible() and CalendarEventGetNumInvites() == 2 and QAGuestIndex(CALENDAR_INVITESTATUS_INVITED) "
                 f"and CalendarGetNumPendingInvites() == 1 and CalendarGetFirstPendingInvite(0, {target.day}) == 1"),
            capture("03-guest-pending-invitation"),
            lua("assert(CalendarViewEventFrame.inviteType == CALENDAR_INVITETYPE_NORMAL)"),
            click("CalendarViewEventAcceptButton"),
            wait("QAGuestIndex(CALENDAR_INVITESTATUS_ACCEPTED) and CalendarGetNumPendingInvites() == 0"),
            capture("04-guest-available"),
        ])
        frames.extend([frame("respondAvailable", "tx", 0x432, 20, 20),
                       frame("guestAttendance", "rx", 0x43C, 24), frame("clearPending", "rx", 0x4BB, 0, 0)])
    elif phase == "remove":
        steps.extend([
            wait("CalendarCreateEventFrame:IsVisible() and CalendarCreateEventFrame.mode == 'edit' "
                 "and CalendarEventGetNumInvites() == 2 and QAGuestIndex(CALENDAR_INVITESTATUS_ACCEPTED)"),
            lua("""
local index = assert(QAGuestIndex(CALENDAR_INVITESTATUS_ACCEPTED))
for _, button in ipairs(CalendarCreateEventInviteListScrollFrame.buttons) do
  if button.inviteIndex == index and button:IsVisible() then QAInviteButton = button:GetName(); break end
end
assert(QAInviteButton and _G[QAInviteButton..'Status']:GetText() == CALENDAR_STATUS_ACCEPTED)
"""),
            capture("05-owner-sees-guest-available"),
            click("QAInviteButton", dynamic=True, button="RightButton"),
            lua("assert(CalendarContextMenu.inviteButton == _G[QAInviteButton] "
                "and CalendarContextMenu.inviteButton.inviteIndex == QAGuestIndex()); "
                "QAAction = QAMenu(REMOVE, CalendarInviteContextMenu_RemoveInvite)"),
            click("QAAction", dynamic=True),
            wait("CalendarEventGetNumInvites() == 1 and not QAGuestIndex()"),
            click("CalendarCreateEventCloseButton"),
            wait("QAHasEvent() and QAFindDayButton().firstEventButton and QAFindDayButton().firstEventButton:IsVisible()"),
            lua("QAEvent = assert(QAFindDayButton().firstEventButton):GetName()"),
            click("QAEvent", dynamic=True, button="RightButton"),
            lua("assert(CalendarContextMenu.eventButton == _G[QAEvent] and QAHasEvent()); "
                "QAAction = QAMenu(CALENDAR_DELETE_EVENT, CalendarDayContextMenu_DeleteEvent)"),
            click("QAAction", dynamic=True),
            lua("assert(CalendarContextMenu.eventButton == _G[QAEvent] and QAHasEvent()); "
                "QAConfirm = assert(StaticPopup_FindVisible('CALENDAR_DELETE_EVENT')):GetName()..'Button1'"),
            click("QAConfirm", dynamic=True),
            wait(f"CalendarGetNumDayEvents(0, {target.day}) == 0"),
            capture("06-owner-event-removed"),
        ])
        frames.extend([
            frame("removeGuestInvite", "tx", 0x433, 25),
            frame("removedInviteNotice", "rx", 0x43B, 15),
            frame("removeEvent", "tx", 0x42F, 20, 20),
            frame("removedEventNotice", "rx", 0x443, 13, 13),
        ])
    elif phase == "absent":
        steps.extend([
            wait(f"CalendarGetNumPendingInvites() == 0 and CalendarGetFirstPendingInvite(0, {target.day}) == 0"),
            capture("07-guest-calendar-restored"),
        ])
    return {"character": json.loads(player), "qaGm": False, "width": 1280, "height": 900,
            "qaPacketFrames": frames, "steps": steps}, PHASE_WRITES[phase]
