#include "LuaApiRegistry.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"
#include "WowFrameManager.h"
#include "WowLuaVM.h"
#include "Formats/Dbc/DbcStore.h"
#include "Formats/Dbc/WowHolidayDbc.h"

#if __has_include("lua.h")
extern "C" {
#include "lua.h"
#include "lauxlib.h"
}

// DBC occurrences and selections live with this Lua UI. The network owns only server overrides.
struct FWowCalendarHolidayUi
{
    struct FSelection
    {
        uint32 Id;
        int32 Stage;
        FDateTime Start;
        FDateTime Date;
    };

    const FWowPacketHandler* Source = nullptr;
    uint64 Revision = 0;
    FDateTime Today;
    uint8 Faction = 0;
    TMap<FDateTime, TArray<FWowHolidayOccurrence>> Months;
    TOptional<FDateTime> OfflineMonth;
    TOptional<FSelection> Selected;
    TOptional<FSelection> Context;
};

namespace
{
FWowCalendarHolidayUi* CalendarHolidayUi(lua_State* L)
{
    auto* Context = WowLuaApi::GetContext(L);
    if (!Context) return nullptr;
    if (!Context->CalendarHolidays) Context->CalendarHolidays = MakeShared<FWowCalendarHolidayUi>();
    return Context->CalendarHolidays.Get();
}

FWowPacketHandler* CalendarPackets(lua_State* L)
{
    const auto* Context = WowLuaApi::GetContext(L);
    return Context && Context->ConnectionManager ? &Context->ConnectionManager->PacketHandler : nullptr;
}

FWowPacketHandler* LiveCalendarPackets(lua_State* L)
{
    const auto* Context = WowLuaApi::GetContext(L);
    auto* Connection = Context ? Context->ConnectionManager : nullptr;
    return Connection && Connection->GetState() == EWowSessionState::WorldInGame ? &Connection->PacketHandler : nullptr;
}

void ShowCalendarError(lua_State* L, const FString& Message)
{
    if (const auto* Context = WowLuaApi::GetContext(L); Context && Context->EventSystem)
    {
        const auto* Frames = Context->FrameManager;
        const bool bCalendarShown = Frames && Frames->IsFrameDrawn(Frames->FindFrame(TEXT("CalendarFrame")));
        Context->EventSystem->FireEvent(bCalendarShown ? TEXT("CALENDAR_UPDATE_ERROR") : TEXT("UI_ERROR_MESSAGE"), {Message});
    }
}

int RejectCalendarMutation(lua_State* L)
{
    ShowCalendarError(L, TEXT("Calendar changes are unavailable."));
    return 0;
}

FWowLuaContext::FCalendarDraft* GetCalendarDraft(lua_State* L)
{
    auto* Context = WowLuaApi::GetContext(L);
    return Context && Context->CalendarDraft ? &*Context->CalendarDraft : nullptr;
}

bool IsNewCalendarDraft(lua_State* L)
{
    const auto* Draft = GetCalendarDraft(L);
    return Draft && !Draft->EditEvent;
}

FWowLuaContext::FCalendarDraft* EditCalendarDraft(lua_State* L)
{
    if (IsNewCalendarDraft(L)) return GetCalendarDraft(L);
    const auto* P = LiveCalendarPackets(L);
    if (!P || !P->CanManageCalendarEvent()) return nullptr;
    const auto& Event = *P->Calendar.Details;
    auto& Draft = WowLuaApi::GetContext(L)->CalendarDraft;
    if (!Draft || Draft->EditEvent != Event.Id || Draft->DetailRevision != P->Calendar.DetailRevision)
    {
        Draft.Emplace();
        Draft->EditEvent = Event.Id;
        Draft->DetailRevision = P->Calendar.DetailRevision;
        Draft->Title = Event.Title;
        Draft->Description = Event.Description;
        Draft->Date = Event.Start.GetDate();
        Draft->Hour = Event.Start.GetHour();
        Draft->Minute = Event.Start.GetMinute();
        Draft->Type = uint8(Event.Type);
        Draft->bLocked = (Event.Flags & 0x10) != 0;
        Draft->bRepeating = Event.Repeat != 0;
    }
    return &*Draft;
}

FDateTime CalendarDraftStart(const FWowLuaContext::FCalendarDraft& Draft)
{
    return *Draft.Date + FTimespan(0, Draft.Hour, Draft.Minute, 0);
}

bool CalendarSettingsChanged(lua_State* L)
{
    const auto* P = LiveCalendarPackets(L);
    const auto* Draft = GetCalendarDraft(L);
    if (!P || !Draft || !Draft->EditEvent || Draft->EditEvent != P->Calendar.Selected ||
        Draft->DetailRevision != P->Calendar.DetailRevision || !P->CanManageCalendarEvent() ||
        !Draft->Date || Draft->Title.IsEmpty()) return false;
    const auto& Event = *P->Calendar.Details;
    return Draft->Title != Event.Title || Draft->Description != Event.Description ||
        CalendarDraftStart(*Draft) != Event.Start || Draft->Type != Event.Type ||
        Draft->bLocked != ((Event.Flags & 0x10) != 0);
}

uint64 ContextEventId(lua_State* L)
{
    const auto* Context = WowLuaApi::GetContext(L);
    return Context ? Context->CalendarContextEvent : 0;
}

int CalendarWeekday(FDateTime Day)
{
    // Lua starts with Sunday at one. UE starts with Monday at zero.
    return (int32(Day.GetDayOfWeek()) + 1) % 7 + 1;
}

int PushCalendarDate(lua_State* L, FDateTime Day)
{
    lua_pushinteger(L, CalendarWeekday(Day));
    lua_pushinteger(L, Day.GetMonth());
    lua_pushinteger(L, Day.GetDay());
    lua_pushinteger(L, Day.GetYear());
    return 4;
}

int CalendarPending(lua_State* L)
{
    const auto* P = CalendarPackets(L);
    lua_pushinteger(L, P ? P->Calendar.Pending : 0);
    return 1;
}

FDateTime CalendarMonth(lua_State* L, int32 Offset)
{
    if (const auto* P = CalendarPackets(L)) return P->Calendar.Month(P->CalendarToday(), Offset);
    FWowCalendar Local;
    if (const auto* Ui = CalendarHolidayUi(L)) Local.DisplayMonth = Ui->OfflineMonth;
    return Local.Month(FDateTime::Today(), Offset);
}

FDateTime CalendarMonth(lua_State* L)
{
    return CalendarMonth(L, int32(lua_tointeger(L, 1)));
}

void SetCalendarMonth(lua_State* L, FDateTime Month)
{
    if (auto* P = CalendarPackets(L)) P->Calendar.DisplayMonth = Month;
    else if (auto* Ui = CalendarHolidayUi(L)) Ui->OfflineMonth = Month;
}

struct FCalendarDayRow
{
    const FWowCalendarEvent* Event = nullptr;
    const FWowCalendarLockout* Lockout = nullptr;
    const FWowHolidayOccurrence* Holiday = nullptr;
    int32 SequenceIndex = 0;
    int32 SequenceLength = 1;

    int32 SequenceKind() const
    {
        if (SequenceLength <= 1) return 4;
        if (!SequenceIndex) return 1;
        return SequenceIndex + 1 == SequenceLength ? 2 : 3;
    }

    FDateTime HolidayTime() const
    {
        const auto Start = Holiday->Start;
        const auto End = Holiday->End;
        if (SequenceKind() == 2)
            return End == End.GetDate() ? End - FTimespan::FromMinutes(1) : End;
        return Start == Start.GetDate() ? Start + FTimespan::FromMinutes(1) : Start;
    }
};

using FCalendarDayRows = TArray<FCalendarDayRow, TInlineAllocator<16>>;

bool CalendarFilter(lua_State* L, const char* Name)
{
    lua_getglobal(L, "GetCVarBool");
    lua_pushstring(L, Name);
    lua_call(L, 1, 1);
    const bool bShow = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    return bShow;
}

uint8 CalendarFaction(lua_State* L, const FWowPacketHandler* P)
{
    const auto* Context = WowLuaApi::GetContext(L);
    const auto* Entities = P ? &P->EntityManager : Context ? Context->EntityManager : nullptr;
    const auto* Player = Entities ? Entities->GetLocalPlayer() : nullptr;
    const uint8 Race = Player ? Player->GetRaceId() : 0;
    switch (Race)
    {
    case 1: case 3: case 4: case 7: case 11: return 1;
    case 2: case 5: case 6: case 8: case 10: return 2;
    default: return 3;
    }
}

const TArray<FWowHolidayOccurrence>& HolidaysInMonth(lua_State* L, FWowCalendarHolidayUi& Ui,
    const FWowPacketHandler* P, FDateTime Month)
{
    const uint64 Revision = P ? P->Calendar.HolidayRevision : 0;
    const FDateTime Today = P ? P->CalendarToday() : FDateTime::Today();
    const uint8 Faction = CalendarFaction(L, P);
    if (Ui.Source != P || Ui.Revision != Revision || Ui.Today != Today || Ui.Faction != Faction)
    {
        Ui.Source = P;
        Ui.Revision = Revision;
        Ui.Today = Today;
        Ui.Faction = Faction;
        Ui.Months.Reset();
    }
    if (const auto* Cached = Ui.Months.Find(Month)) return *Cached;
    if (Ui.Months.Num() >= 3) Ui.Months.Reset();

    const FDateTime End = FWowCalendar().Month(Month, 1);
    static const TMap<uint32, FWowHolidayOverride> NoOverrides;
    // The local client data uses enUS. The calendar packet provides no region or UTC offset.
    constexpr uint8 Region = 1;
    constexpr int32 TimezoneMinutes = 0;
    return Ui.Months.Add(Month, FDbcStore::Get().Holidays().GetOccurrences(
        Month, End, Today, Region, Faction, TimezoneMinutes, P ? P->Calendar.HolidayOverrides : NoOverrides));
}

FCalendarDayRows CalendarRowsOn(lua_State* L, FDateTime Date)
{
    FCalendarDayRows Rows;
    const auto* P = CalendarPackets(L);
    auto* Ui = CalendarHolidayUi(L);
    if (P)
        for (const auto& Event : P->Calendar.Events)
            if (Event.Start.GetDate() == Date) Rows.Add({&Event});

    // 12340 sorts player/guild events first, then holidays, then raid rows.
    const bool Filters[] = {
        CalendarFilter(L, "calendarShowWeeklyHolidays"),
        CalendarFilter(L, "calendarShowDarkmoon"),
        CalendarFilter(L, "calendarShowBattlegrounds"),
    };
    const bool bShowLockouts = P && !P->Calendar.Lockouts.IsEmpty() && CalendarFilter(L, "calendarShowLockouts");
    const int32 FirstHoliday = Rows.Num();
    if (Ui)
    {
        const auto Month = FDateTime(Date.GetYear(), Date.GetMonth(), 1);
        for (const auto& Holiday : HolidaysInMonth(L, *Ui, P, Month))
        {
            if (Holiday.FilterType >= 0 && Holiday.FilterType < int32(UE_ARRAY_COUNT(Filters)) && !Filters[Holiday.FilterType]) continue;
            const auto First = Holiday.Start.GetDate();
            if (Holiday.End <= Holiday.Start || Date < First) continue;
            const auto Last = (Holiday.End - FTimespan(1)).GetDate();
            if (Date > Last) continue;
            Rows.Add({nullptr, nullptr, &Holiday, (Date - First).GetDays(), (Last - First).GetDays() + 1});
        }
    }

    if (Rows.Num() - FirstHoliday > 1)
    {
        MakeArrayView(Rows.GetData() + FirstHoliday, Rows.Num() - FirstHoliday).StableSort(
            [](const FCalendarDayRow& A, const FCalendarDayRow& B)
            {
                if (A.Holiday->Priority != B.Holiday->Priority) return A.Holiday->Priority > B.Holiday->Priority;
                if (A.SequenceKind() != B.SequenceKind()) return A.SequenceKind() < B.SequenceKind();
                if (A.HolidayTime() != B.HolidayTime()) return A.HolidayTime() < B.HolidayTime();
                const int32 NameOrder = A.Holiday->Name.Compare(B.Holiday->Name, ESearchCase::IgnoreCase);
                if (NameOrder) return NameOrder < 0;
                if (A.Holiday->Id != B.Holiday->Id) return A.Holiday->Id < B.Holiday->Id;
                return A.Holiday->Stage < B.Holiday->Stage;
            });
    }
    if (bShowLockouts)
        for (const auto& Lockout : P->Calendar.Lockouts)
            if (Lockout.Reset.GetDate() == Date) Rows.Add({nullptr, &Lockout});
    return Rows;
}

TOptional<FDateTime> CalendarDay(lua_State* L)
{
    const auto First = CalendarMonth(L);
    const auto Day = lua_tointeger(L, 2);
    if (Day < 1 || Day > FDateTime::DaysInMonth(First.GetYear(), First.GetMonth())) return {};
    return First + FTimespan::FromDays(Day - 1);
}

FCalendarDayRow CalendarRowAt(lua_State* L)
{
    const auto Day = CalendarDay(L);
    const auto Index = lua_tointeger(L, 3);
    if (!Day || Index < 1) return {};
    const auto Rows = CalendarRowsOn(L, *Day);
    return Index <= Rows.Num() ? Rows[int32(Index - 1)] : FCalendarDayRow{};
}

int PushCalendarRowIndex(lua_State* L, FDateTime Date, int32 Index)
{
    const auto First = CalendarMonth(L, 0);
    lua_pushinteger(L, (Date.GetYear() - First.GetYear()) * 12 + Date.GetMonth() - First.GetMonth());
    lua_pushinteger(L, Date.GetDay());
    lua_pushinteger(L, Index + 1);
    return 3;
}

int PushCalendarEventIndex(lua_State* L, uint64 EventId)
{
    const auto* P = CalendarPackets(L);
    if (!P || !EventId) return 0;
    const auto* Event = P->Calendar.Events.FindByPredicate([EventId](const auto& Row) { return Row.Id == EventId; });
    if (!Event) return 0;
    const auto Date = Event->Start.GetDate();
    const auto Rows = CalendarRowsOn(L, Date);
    const int32 Index = Rows.IndexOfByPredicate([Event](const auto& Row) { return Row.Event == Event; });
    return Index != INDEX_NONE ? PushCalendarRowIndex(L, Date, Index) : 0;
}

FWowCalendarHolidayUi::FSelection HolidaySelection(const FWowHolidayOccurrence& Holiday, FDateTime Date)
{
    return {Holiday.Id, int32(Holiday.Stage), Holiday.Start, Date};
}

int PushCalendarHolidayIndex(lua_State* L, FWowCalendarHolidayUi::FSelection Selection)
{
    const auto Rows = CalendarRowsOn(L, Selection.Date);
    const int32 Index = Rows.IndexOfByPredicate([&Selection](const auto& Row)
    {
        return Row.Holiday && Row.Holiday->Id == Selection.Id && int32(Row.Holiday->Stage) == Selection.Stage &&
            Row.Holiday->Start == Selection.Start;
    });
    return Index != INDEX_NONE ? PushCalendarRowIndex(L, Selection.Date, Index) : 0;
}

const FWowCalendarEvent* CalendarEventAt(lua_State* L)
{
    return CalendarRowAt(L).Event;
}

void ClearCalendarHolidaySelection(lua_State* L)
{
    if (auto* Ui = CalendarHolidayUi(L))
    {
        Ui->Selected.Reset();
        Ui->Context.Reset();
    }
}

void PushLockoutName(lua_State* L, const FWowCalendarLockout& Lockout)
{
    const auto* Map = FDbcStore::Get().Maps().GetById(Lockout.Map);
    lua_pushstring(L, Map ? TCHAR_TO_UTF8(*Map->Name) : "");
}

void PushLockoutDifficulty(lua_State* L, const FWowCalendarLockout& Lockout)
{
    const auto* Difficulty = FDbcStore::Get().Maps().GetDifficulty(Lockout.Map, Lockout.Difficulty);
    const auto* Context = WowLuaApi::GetContext(L);
    const FString Name = Difficulty && Context && Context->EventSystem
        ? Context->EventSystem->ResolveText(Difficulty->Label) : FString();
    lua_pushstring(L, TCHAR_TO_UTF8(*Name));
}

FString CalendarName(const FWowPacketHandler& P, uint64 Guid)
{
    return P.PlayerNameCache.FindRef(Guid);
}

uint8 CalendarGuestClass(FWowPacketHandler& P, uint64 Guid)
{
    const auto* Character = P.EntityManager.FindPlayer(Guid);
    const auto* Identity = P.PlayerIdentities.Find(Guid);
    return Character && Character->GetClassId() ? Character->GetClassId() : (Identity ? Identity->Class : 0);
}

void PushCalendarBool(lua_State* L, bool Value)
{
    if (Value) lua_pushinteger(L, 1);
    else lua_pushnil(L);
}

int CalendarDayEvent(lua_State* L)
{
    const auto* P = CalendarPackets(L);
    const auto Row = CalendarRowAt(L);
    if (Row.Holiday)
    {
        const auto Time = Row.HolidayTime();
        const char* Sequence = Row.SequenceKind() == 1 ? "START" : Row.SequenceKind() == 2 ? "END" :
            Row.SequenceKind() == 3 ? "ONGOING" : "";
        lua_pushstring(L, TCHAR_TO_UTF8(*Row.Holiday->Name));
        lua_pushinteger(L, Time.GetHour());
        lua_pushinteger(L, Time.GetMinute());
        lua_pushliteral(L, "HOLIDAY");
        lua_pushstring(L, Sequence);
        lua_pushinteger(L, 0);
        lua_pushstring(L, TCHAR_TO_UTF8(*Row.Holiday->Texture));
        lua_pushliteral(L, "");
        lua_pushinteger(L, 1);
        lua_pushliteral(L, "");
        lua_pushinteger(L, 0);
        lua_pushinteger(L, 1);
        lua_pushinteger(L, Row.SequenceIndex + 1);
        lua_pushinteger(L, Row.SequenceLength);
        lua_pushliteral(L, "");
        return 15;
    }
    if (const auto* Lockout = Row.Lockout)
    {
        PushLockoutName(L, *Lockout);
        lua_pushinteger(L, Lockout->Reset.GetHour());
        lua_pushinteger(L, Lockout->Reset.GetMinute());
        lua_pushliteral(L, "RAID_LOCKOUT");
        lua_pushliteral(L, "");
        lua_pushinteger(L, 1);
        lua_pushnil(L);
        lua_pushliteral(L, "");
        lua_pushinteger(L, 1);
        lua_pushliteral(L, "");
        lua_pushinteger(L, Lockout->Difficulty + 1);
        lua_pushinteger(L, 1);
        lua_pushinteger(L, 1);
        lua_pushinteger(L, 1);
        PushLockoutDifficulty(L, *Lockout);
        return 15;
    }
    const auto* E = Row.Event;
    if (!E || !P)
    {
        lua_pushnil(L);
        for (int32 Slot = 2; Slot <= 15; ++Slot)
        {
            if (Slot == 4 || Slot == 5 || Slot == 7 || Slot == 8 || Slot == 10 || Slot == 15)
                lua_pushliteral(L, "");
            else lua_pushinteger(L, 0);
        }
        return 15;
    }
    lua_pushstring(L, TCHAR_TO_UTF8(*E->Title));
    lua_pushinteger(L, E->Start.GetHour());
    lua_pushinteger(L, E->Start.GetMinute());
    lua_pushstring(L, TCHAR_TO_UTF8(E->CalendarType()));
    lua_pushliteral(L, "");
    lua_pushinteger(L, E->Type + 1);
    lua_pushnil(L);
    const uint8 Rank = E->Invitation ? E->Invitation->Rank : 0;
    lua_pushstring(L, Rank == 2 ? "CREATOR" : Rank == 1 ? "MODERATOR" : "");
    lua_pushinteger(L, E->Invitation ? E->Invitation->Status + 1 : 0);
    lua_pushstring(L, TCHAR_TO_UTF8(*CalendarName(*P, E->Creator)));
    lua_pushinteger(L, 0);
    lua_pushinteger(L, E->Invitation ? E->Invitation->Type + 1 : 1);
    lua_pushinteger(L, 1);
    lua_pushinteger(L, 1);
    lua_pushliteral(L, "");
    return 15;
}

bool CanSubmitCalendarDraft(lua_State* L)
{
    const auto* P = LiveCalendarPackets(L);
    const auto* Draft = GetCalendarDraft(L);
    return P && P->CanCreateCalendarEvent() && Draft && !Draft->EditEvent && Draft->Date.IsSet() && !Draft->Title.IsEmpty();
}

bool CanRemoveCalendarGuest(const FWowPacketHandler& P, const FWowCalendarInvite& Guest)
{
    return P.Calendar.Details && P.CanManageCalendarEvent() && Guest.Guid && Guest.Id &&
        Guest.Guid != P.EntityManager.LocalPlayerGuid && Guest.Rank == 0;
}

const FWowCalendarInvite* CalendarGuestAt(lua_State* L, const FWowPacketHandler& P)
{
    const auto Index = lua_tointeger(L, 1);
    return P.Calendar.Details && Index >= 1 && Index <= P.Calendar.Details->Guests.Num()
        ? &P.Calendar.Details->Guests[int32(Index - 1)] : nullptr;
}

int CalendarRsvp(lua_State* L, uint8 Status, bool bContext)
{
    auto* P = LiveCalendarPackets(L);
    const uint64 EventId = bContext ? ContextEventId(L) : 0;
    return P && (!bContext || EventId) && P->RsvpCalendarEvent(Status, EventId) ? 0 : RejectCalendarMutation(L);
}

bool CanLeaveCalendarInvite(const FWowPacketHandler& P, const FWowCalendarEvent* Event)
{
    const uint64 Player = P.EntityManager.LocalPlayerGuid;
    return Event && P.CanCreateCalendarEvent() && Event->Creator && Event->Creator != Player &&
        FCString::Strcmp(Event->CalendarType(), TEXT("PLAYER")) == 0 &&
        !Event->bAmbiguousMembership && Event->Invitation && Event->Invitation->Guid == Player &&
        Event->Invitation->Id && Event->Invitation->Rank == 0 && Event->Invitation->Type == 0 &&
        Event->Invitation->Status < 9;
}

int CalendarRemove(lua_State* L, bool bContext)
{
    auto* P = LiveCalendarPackets(L);
    const uint64 EventId = bContext ? ContextEventId(L) : 0;
    return P && (!bContext || EventId) && P->CanManageCalendarEvent(EventId) &&
        P->RemoveCalendarEvent(EventId) ? 0 : RejectCalendarMutation(L);
}

int CalendarDetails(lua_State* L)
{
    const auto* P = CalendarPackets(L);
    if (!P || !P->Calendar.Details) return 0;
    const auto& E = *P->Calendar.Details;
    lua_pushstring(L, TCHAR_TO_UTF8(*E.Title));
    lua_pushstring(L, TCHAR_TO_UTF8(*E.Description));
    lua_pushstring(L, TCHAR_TO_UTF8(*CalendarName(*P, E.Creator)));
    lua_pushinteger(L, E.Type + 1);
    lua_pushinteger(L, E.Repeat + 1);
    lua_pushinteger(L, E.MaxInvites);
    lua_pushinteger(L, 0);
    PushCalendarDate(L, E.Start);
    lua_pushinteger(L, E.Start.GetHour());
    lua_pushinteger(L, E.Start.GetMinute());
    const FDateTime Secondary = E.TimeZoneTime.Get(E.Start);
    PushCalendarDate(L, Secondary);
    lua_pushinteger(L, Secondary.GetHour());
    lua_pushinteger(L, Secondary.GetMinute());
    PushCalendarBool(L, E.Flags & 0x10);
    PushCalendarBool(L, E.Flags & 0x20);
    PushCalendarBool(L, E.Invitation && E.Invitation->IsPending());
    lua_pushinteger(L, E.Invitation ? E.Invitation->Status + 1 : (E.Flags & 0x400) ? 8 : 0);
    lua_pushinteger(L, E.Invitation ? E.Invitation->Type + 1 : (E.Flags & 0x400) ? 2 : 0);
    lua_pushstring(L, TCHAR_TO_UTF8(E.CalendarType()));
    return 25;
}
}

void WowLuaApi::RegisterCalendarApi(lua_State* L)
{
    lua_register(L, "CalendarGetNumPendingInvites", CalendarPending);
    lua_register(L, "GetNumPendingCalendarInvites", CalendarPending);
    lua_register(L, "OpenCalendar", [](lua_State* S) -> int
    {
        if (auto* P = CalendarPackets(S)) P->QueryCalendar();
        return 0;
    });
    lua_register(L, "CalendarGetDate", [](lua_State* S) -> int
    {
        const auto* P = CalendarPackets(S);
        return PushCalendarDate(S, P ? P->CalendarToday() : FDateTime::Today());
    });
    lua_register(L, "CalendarGetMinDate", [](lua_State* S) -> int { return PushCalendarDate(S, FDateTime(2004,11,23)); });
    lua_register(L, "CalendarGetMaxCreateDate", [](lua_State* S) -> int
    {
        const auto* P = CalendarPackets(S);
        const auto Today = P ? P->CalendarToday() : FDateTime::Today();
        const int32 Year = FMath::Min(2031, Today.GetYear() + 1);
        return PushCalendarDate(S, FDateTime(Year, Today.GetMonth(), FDateTime::DaysInMonth(Year, Today.GetMonth())));
    });
    lua_register(L, "CalendarSetAbsMonth", [](lua_State* S) -> int
    {
        const auto* P = CalendarPackets(S);
        const int32 Month = lua_tointeger(S, 1);
        const int32 Year = luaL_optinteger(S, 2, (P ? P->CalendarToday() : FDateTime::Today()).GetYear());
        if (Year >= 2000 && Year <= 2031 && Month >= 1 && Month <= 12)
            SetCalendarMonth(S, FDateTime(Year, Month, 1));
        return 0;
    });
    lua_register(L, "CalendarSetMonth", [](lua_State* S) -> int
    {
        SetCalendarMonth(S, CalendarMonth(S));
        return 0;
    });
    lua_register(L, "CalendarGetMonth", [](lua_State* S) -> int
    {
        const auto First = CalendarMonth(S);
        lua_pushinteger(S, First.GetMonth());
        lua_pushinteger(S, First.GetYear());
        lua_pushinteger(S, FDateTime::DaysInMonth(First.GetYear(), First.GetMonth()));
        lua_pushinteger(S, CalendarWeekday(First));
        return 4;
    });
    lua_register(L, "CalendarGetNumDayEvents", [](lua_State* S) -> int
    {
        const auto Date = CalendarDay(S);
        lua_pushinteger(S, Date ? CalendarRowsOn(S, *Date).Num() : 0);
        return 1;
    });
    lua_register(L, "CalendarGetFirstPendingInvite", [](lua_State* S) -> int
    {
        const auto Date = CalendarDay(S);
        if (Date)
        {
            const auto Rows = CalendarRowsOn(S, *Date);
            const int32 Index = Rows.IndexOfByPredicate([](const auto& Row)
            {
                return Row.Event && Row.Event->Invitation && Row.Event->Invitation->IsPending();
            });
            lua_pushinteger(S, Index + 1);
            return 1;
        }
        lua_pushinteger(S, 0);
        return 1;
    });
    lua_register(L, "CalendarGetDayEvent", CalendarDayEvent);
    lua_register(L, "CalendarGetHolidayInfo", [](lua_State* S) -> int
    {
        const auto Row = CalendarRowAt(S);
        if (Row.Holiday)
        {
            lua_pushstring(S, TCHAR_TO_UTF8(*Row.Holiday->Name));
            lua_pushstring(S, TCHAR_TO_UTF8(*Row.Holiday->Description));
            lua_pushstring(S, TCHAR_TO_UTF8(*Row.Holiday->Texture));
        }
        else
        {
            lua_pushnil(S);
            lua_pushnil(S);
            lua_pushnil(S);
        }
        return 3;
    });
    lua_register(L, "CalendarOpenEvent", [](lua_State* S) -> int
    {
        const auto Row = CalendarRowAt(S);
        auto* P = CalendarPackets(S);
        if (Row.Holiday)
        {
            if (P && (P->Calendar.HasPendingAction() || P->Calendar.DetailRequest)) return 0;
            auto* Ui = CalendarHolidayUi(S);
            auto* Context = WowLuaApi::GetContext(S);
            if (!Ui || !Context) return 0;
            const auto Date = CalendarDay(S);
            if (!Date) return 0;
            if (P)
            {
                P->Calendar.Selected = 0;
                P->Calendar.Details.Reset();
                P->Calendar.SelectedLockout = 0;
            }
            Ui->Selected = HolidaySelection(*Row.Holiday, *Date);
            Ui->Context.Reset();
            Context->CalendarDraft.Reset();
            Context->CalendarContextEvent = 0;
            Context->CalendarSelectedGuest = 0;
            if (Context->EventSystem) Context->EventSystem->FireEvent(TEXT("CALENDAR_OPEN_EVENT"), {TEXT("HOLIDAY")});
            return 0;
        }
        if (P)
        {
            if (const auto* E = Row.Event)
            {
                const bool bWasViewingLockout = P->Calendar.SelectedLockout != 0;
                if (P->QueryCalendarEvent(E->Id))
                {
                    ClearCalendarHolidaySelection(S);
                    if (auto* Context = WowLuaApi::GetContext(S))
                    {
                        Context->CalendarSelectedGuest = 0;
                        Context->CalendarDraft.Reset();
                    }
                    if (bWasViewingLockout)
                    {
                        lua_getglobal(S, "CalendarFrame_HideEventFrame");
                        if (lua_isfunction(S, -1))
                        {
                            lua_getglobal(S, "CalendarViewRaidFrame");
                            lua_call(S, 1, 0);
                        }
                        else lua_pop(S, 1);
                    }
                }
            }
            else if (const auto* Lockout = Row.Lockout)
            {
                if (P->Calendar.HasPendingAction() || P->Calendar.DetailRequest) return 0;
                ClearCalendarHolidaySelection(S);
                P->Calendar.Selected = 0;
                P->Calendar.Details.Reset();
                P->Calendar.SelectedLockout = Lockout->Id;
                if (auto* Context = WowLuaApi::GetContext(S))
                {
                    Context->CalendarDraft.Reset();
                    Context->CalendarContextEvent = 0;
                    Context->CalendarSelectedGuest = 0;
                    if (Context->EventSystem) Context->EventSystem->FireEvent(TEXT("CALENDAR_OPEN_EVENT"), {TEXT("RAID_LOCKOUT")});
                }
            }
        }
        return 0;
    });
    lua_register(L, "CalendarGetEventIndex", [](lua_State* S) -> int
    {
        if (const auto* Ui = CalendarHolidayUi(S); Ui && Ui->Selected)
            return PushCalendarHolidayIndex(S, *Ui->Selected);
        const auto* P = CalendarPackets(S);
        if (P && P->Calendar.SelectedLockout)
        {
            const uint64 Id = P->Calendar.SelectedLockout;
            for (const auto& Lockout : P->Calendar.Lockouts)
            {
                if (Lockout.Id != Id) continue;
                const auto Date = Lockout.Reset.GetDate();
                const auto Rows = CalendarRowsOn(S, Date);
                const int32 Index = Rows.IndexOfByPredicate([Id](const auto& Row) { return Row.Lockout && Row.Lockout->Id == Id; });
                return Index != INDEX_NONE ? PushCalendarRowIndex(S, Date, Index) : 0;
            }
        }
        return PushCalendarEventIndex(S, P ? P->Calendar.Selected : 0);
    });
    lua_register(L, "CalendarGetRaidInfo", [](lua_State* S) -> int
    {
        const auto* Lockout = CalendarRowAt(S).Lockout;
        if (!Lockout) { lua_pushnil(S); return 1; }
        PushLockoutName(S, *Lockout);
        lua_pushliteral(S, "RAID_LOCKOUT");
        lua_pushinteger(S, uint32(Lockout->Id));
        lua_pushinteger(S, Lockout->Reset.GetHour());
        lua_pushinteger(S, Lockout->Reset.GetMinute());
        lua_pushinteger(S, Lockout->Difficulty + 1);
        PushLockoutDifficulty(S, *Lockout);
        return 7;
    });
    lua_register(L, "CalendarCloseEvent", [](lua_State* S) -> int
    {
        ClearCalendarHolidaySelection(S);
        if (auto* P = CalendarPackets(S)) { P->Calendar.Selected = 0; P->Calendar.SelectedLockout = 0; P->Calendar.Details.Reset(); }
        if (auto* Context = WowLuaApi::GetContext(S))
        {
            Context->CalendarDraft.Reset();
            Context->CalendarContextEvent = 0;
            Context->CalendarSelectedGuest = 0;
        }
        return 0;
    });
    lua_register(L, "CalendarGetEventInfo", CalendarDetails);
    // The stock day and invite menus also query this on unguilded characters.
    // Guild-wide creation and mass invitations are not supported.
    lua_register(L, "CanEditGuildEvent", [](lua_State* S) -> int { PushCalendarBool(S, false); return 1; });
    lua_register(L, "CalendarEventHasPendingInvite", [](lua_State* S) -> int
    {
        const auto* P = CalendarPackets(S);
        const auto* Event = P && P->Calendar.Details ? &*P->Calendar.Details : nullptr;
        PushCalendarBool(S, Event && Event->Invitation && Event->Invitation->IsPending());
        return 1;
    });
    lua_register(L, "CalendarEventCanEdit", [](lua_State* S) -> int
    {
        const auto* P = LiveCalendarPackets(S);
        PushCalendarBool(S, P && (IsNewCalendarDraft(S) || P->CanManageCalendarEvent()));
        return 1;
    });
    lua_register(L, "CalendarCanAddEvent", [](lua_State* S) -> int { PushCalendarBool(S, CanSubmitCalendarDraft(S)); return 1; });
    lua_register(L, "CalendarIsActionPending", [](lua_State* S) -> int
    {
        const auto* P = LiveCalendarPackets(S);
        PushCalendarBool(S, P && P->Calendar.HasPendingAction());
        return 1;
    });
    lua_register(L, "CalendarNewEvent", [](lua_State* S) -> int
    {
        const auto* P = LiveCalendarPackets(S);
        if (!P || !P->CanCreateCalendarEvent()) return RejectCalendarMutation(S);
        ClearCalendarHolidaySelection(S);
        WowLuaApi::GetContext(S)->CalendarDraft.Emplace();
        return 0;
    });
    lua_register(L, "CalendarEventSetTitle", [](lua_State* S) -> int
    {
        if (auto* Draft = EditCalendarDraft(S))
        {
            Draft->Title = UTF8_TO_TCHAR(luaL_checkstring(S, 1));
            Draft->Title.TrimStartAndEndInline();
        }
        return 0;
    });
    lua_register(L, "CalendarEventSetDescription", [](lua_State* S) -> int
    {
        if (auto* Draft = EditCalendarDraft(S)) Draft->Description = UTF8_TO_TCHAR(luaL_checkstring(S, 1));
        return 0;
    });
    lua_register(L, "CalendarEventSetDate", [](lua_State* S) -> int
    {
        if (auto* Draft = EditCalendarDraft(S))
        {
            const auto Month = luaL_checkinteger(S, 1);
            const auto Day = luaL_checkinteger(S, 2);
            const auto Year = luaL_checkinteger(S, 3);
            if (Year < 2000 || Year > 2031 || Month < 1 || Month > 12 || Day < 1 || Day > 31 ||
                !FDateTime::Validate(int32(Year), int32(Month), int32(Day), 0, 0, 0, 0))
            {
                Draft->Date.Reset();
                return RejectCalendarMutation(S);
            }
            Draft->Date = FDateTime(int32(Year), int32(Month), int32(Day));
        }
        return 0;
    });
    lua_register(L, "CalendarEventSetTime", [](lua_State* S) -> int
    {
        if (auto* Draft = EditCalendarDraft(S))
        {
            const auto Hour = luaL_checkinteger(S, 1);
            const auto Minute = luaL_checkinteger(S, 2);
            if (Hour < 0 || Hour > 23 || Minute < 0 || Minute > 59) return RejectCalendarMutation(S);
            Draft->Hour = int32(Hour);
            Draft->Minute = int32(Minute);
        }
        return 0;
    });
    lua_register(L, "CalendarEventSetType", [](lua_State* S) -> int
    {
        if (auto* Draft = EditCalendarDraft(S))
        {
            const auto Type = luaL_checkinteger(S, 1);
            if (Type < 1 || Type > 5) return RejectCalendarMutation(S);
            if (Draft->Type != Type - 1) Draft->bUsesDungeon = false;
            Draft->Type = uint8(Type - 1);
        }
        return 0;
    });
    lua_register(L, "CalendarEventSetRepeatOption", [](lua_State* S) -> int
    {
        if (auto* Draft = EditCalendarDraft(S)) Draft->bRepeating = luaL_checkinteger(S, 1) != 1;
        return 0;
    });
    lua_register(L, "CalendarEventSetTextureID", [](lua_State* S) -> int
    {
        if (auto* Draft = EditCalendarDraft(S)) Draft->bUsesDungeon = luaL_optinteger(S, 1, 0) > 0;
        return 0;
    });
    lua_register(L, "CalendarEventSetAutoApprove", [](lua_State* S) -> int { if (auto* D = EditCalendarDraft(S)) D->bAutoApprove = true; return 0; });
    lua_register(L, "CalendarEventClearAutoApprove", [](lua_State* S) -> int { if (auto* D = EditCalendarDraft(S)) D->bAutoApprove = false; return 0; });
    lua_register(L, "CalendarEventSetLocked", [](lua_State* S) -> int { if (auto* D = EditCalendarDraft(S)) D->bLocked = true; return 0; });
    lua_register(L, "CalendarEventClearLocked", [](lua_State* S) -> int { if (auto* D = EditCalendarDraft(S)) D->bLocked = false; return 0; });
    lua_register(L, "CalendarAddEvent", [](lua_State* S) -> int
    {
        if (!CanSubmitCalendarDraft(S)) return RejectCalendarMutation(S);
        const auto& Draft = *GetCalendarDraft(S);
        if (Draft.bRepeating || Draft.bUsesDungeon || Draft.bAutoApprove || Draft.bLocked)
        {
            ShowCalendarError(S, TEXT("Only one-time personal events without special invite settings can be created."));
            return 0;
        }
        auto* P = LiveCalendarPackets(S);
        if (!P->CreateCalendarEvent(Draft.Title, Draft.Description, CalendarDraftStart(Draft), Draft.Type))
            return RejectCalendarMutation(S);
        return 0;
    });
    lua_register(L, "CalendarEventHaveSettingsChanged", [](lua_State* S) -> int
    {
        lua_pushboolean(S, CalendarSettingsChanged(S));
        return 1;
    });
    lua_register(L, "CalendarUpdateEvent", [](lua_State* S) -> int
    {
        if (!CalendarSettingsChanged(S)) return RejectCalendarMutation(S);
        const auto Draft = *GetCalendarDraft(S);
        if (Draft.bRepeating || Draft.bUsesDungeon || Draft.bAutoApprove)
        {
            ShowCalendarError(S, TEXT("Repeat, dungeon selection, and automatic approval are unavailable for personal events."));
            return 0;
        }
        auto* P = LiveCalendarPackets(S);
        return P->UpdateCalendarEvent(Draft.EditEvent, Draft.DetailRevision, Draft.Title,
            Draft.Description, CalendarDraftStart(Draft), Draft.Type, Draft.bLocked) ? 0 : RejectCalendarMutation(S);
    });
    for (const char* Name : {"CalendarEventSignUp", "CalendarNewGuildEvent", "CalendarNewGuildAnnouncement",
        "CalendarNewArenaTeamEvent", "CalendarEventSetModerator", "CalendarEventClearModerator", "CalendarEventSetStatus",
        "CalendarMassInviteGuild", "CalendarMassInviteArenaTeam", "CalendarContextEventPaste", "CalendarContextEventCopy",
        "CalendarContextEventComplain", "CalendarContextEventSignUp"})
        lua_register(L, Name, RejectCalendarMutation);
    lua_register(L, "CalendarEventAvailable", [](lua_State* S) -> int { return CalendarRsvp(S, 1, false); });
    lua_register(L, "CalendarEventTentative", [](lua_State* S) -> int { return CalendarRsvp(S, 8, false); });
    lua_register(L, "CalendarEventDecline", [](lua_State* S) -> int { return CalendarRsvp(S, 2, false); });
    lua_register(L, "CalendarRemoveEvent", [](lua_State* S) -> int { return CalendarRemove(S, false); });
    lua_register(L, "CalendarCanSendInvite", [](lua_State* S) -> int
    {
        const auto* P = LiveCalendarPackets(S);
        lua_pushboolean(S, P && !IsNewCalendarDraft(S) && P->CanManageCalendarEvent() && !P->Calendar.HasPendingAction());
        return 1;
    });
    lua_register(L, "CalendarEventInvite", [](lua_State* S) -> int
    {
        auto* P = LiveCalendarPackets(S);
        const FString Name = UTF8_TO_TCHAR(luaL_checkstring(S, 1));
        return P && !IsNewCalendarDraft(S) && P->InviteToCalendarEvent(Name.TrimStartAndEnd()) ? 0 : RejectCalendarMutation(S);
    });
    lua_register(L, "CalendarEventRemoveInvite", [](lua_State* S) -> int
    {
        auto* P = LiveCalendarPackets(S);
        const auto* Guest = P ? CalendarGuestAt(S, *P) : nullptr;
        return Guest && CanRemoveCalendarGuest(*P, *Guest) && P->RemoveCalendarInvite(Guest->Guid) ? 0 : RejectCalendarMutation(S);
    });
    lua_register(L, "CalendarEventGetStatusOptions", [](lua_State*) -> int { return 0; });
    lua_register(L, "CalendarContextEventClipboard", [](lua_State*) -> int { return 0; });
    lua_register(L, "CalendarContextEventCanComplain", [](lua_State*) -> int { return 0; });
    lua_register(L, "CalendarContextSelectEvent", [](lua_State* S) -> int
    {
        if (auto* Context = WowLuaApi::GetContext(S))
        {
            auto* Ui = CalendarHolidayUi(S);
            const auto Row = CalendarRowAt(S);
            const auto Date = CalendarDay(S);
            if (Row.Holiday && Date) Ui->Context = HolidaySelection(*Row.Holiday, *Date);
            else Ui->Context.Reset();
            Context->CalendarContextEvent = Row.Event && LiveCalendarPackets(S) ? Row.Event->Id : 0;
        }
        return 0;
    });
    lua_register(L, "CalendarContextGetEventIndex", [](lua_State* S) -> int
    {
        if (const auto* Ui = CalendarHolidayUi(S); Ui && Ui->Context)
            return PushCalendarHolidayIndex(S, *Ui->Context);
        return PushCalendarEventIndex(S, ContextEventId(S));
    });
    lua_register(L, "CalendarContextEventGetCalendarType", [](lua_State* S) -> int
    {
        if (const auto* Ui = CalendarHolidayUi(S); Ui && Ui->Context) { lua_pushliteral(S, "HOLIDAY"); return 1; }
        const auto* P = LiveCalendarPackets(S);
        const uint64 Id = ContextEventId(S);
        const auto* Event = P ? P->Calendar.Events.FindByPredicate([Id](const auto& Value) { return Value.Id == Id; }) : nullptr;
        if (!Event) return 0;
        lua_pushstring(S, TCHAR_TO_UTF8(Event->CalendarType()));
        return 1;
    });
    lua_register(L, "CalendarContextEventCanEdit", [](lua_State* S) -> int
    {
        const auto* P = LiveCalendarPackets(S);
        const auto* Event = P ? CalendarEventAt(S) : nullptr;
        PushCalendarBool(S, Event && P->CanManageCalendarEvent(Event->Id) && !P->Calendar.HasPendingAction());
        return 1;
    });
    lua_register(L, "CalendarContextEventRemove", [](lua_State* S) -> int { return CalendarRemove(S, true); });
    lua_register(L, "CalendarContextInviteAvailable", [](lua_State* S) -> int { return CalendarRsvp(S, 1, true); });
    lua_register(L, "CalendarContextInviteTentative", [](lua_State* S) -> int { return CalendarRsvp(S, 8, true); });
    lua_register(L, "CalendarContextInviteDecline", [](lua_State* S) -> int { return CalendarRsvp(S, 2, true); });
    lua_register(L, "CalendarContextInviteRemove", [](lua_State* S) -> int
    {
        auto* P = LiveCalendarPackets(S);
        if (!P) return RejectCalendarMutation(S);
        const uint64 Id = ContextEventId(S);
        const auto* Event = lua_gettop(S) == 0
            ? P->Calendar.Events.FindByPredicate([Id](const auto& Row) { return Row.Id == Id; })
            : CalendarEventAt(S);
        return CanLeaveCalendarInvite(*P, Event) && P->RemoveCalendarEvent(Event->Id) ? 0 : RejectCalendarMutation(S);
    });
    lua_register(L, "IdleWowCalendarCanLeave", [](lua_State* S) -> int
    {
        const auto* P = LiveCalendarPackets(S);
        lua_pushboolean(S, P && CanLeaveCalendarInvite(*P, CalendarEventAt(S)));
        return 1;
    });
    lua_register(L, "IdleWowCalendarCanCreate", [](lua_State* S) -> int
    {
        const auto* P = LiveCalendarPackets(S);
        lua_pushboolean(S, P && P->CanCreateCalendarEvent());
        return 1;
    });
    lua_register(L, "IdleWowCalendarCanRsvp", [](lua_State* S) -> int
    {
        const auto* P = LiveCalendarPackets(S);
        const auto* Event = P ? CalendarEventAt(S) : nullptr;
        lua_pushboolean(S, Event && P->CanRsvpCalendarEvent(Event->Id) && !P->Calendar.HasPendingAction());
        return 1;
    });
    lua_register(L, "IdleWowCalendarCanRemoveGuest", [](lua_State* S) -> int
    {
        const auto* P = LiveCalendarPackets(S);
        const auto* Guest = P ? CalendarGuestAt(S, *P) : nullptr;
        lua_pushboolean(S, Guest && CanRemoveCalendarGuest(*P, *Guest) && !P->Calendar.HasPendingAction());
        return 1;
    });
    lua_register(L, "CalendarEventGetCalendarType", [](lua_State* S) -> int
    {
        if (IsNewCalendarDraft(S)) { lua_pushliteral(S, "PLAYER"); return 1; }
        if (const auto* Ui = CalendarHolidayUi(S); Ui && Ui->Selected) { lua_pushliteral(S, "HOLIDAY"); return 1; }
        const auto* P = CalendarPackets(S);
        if (!P || !P->Calendar.Details) return 0;
        lua_pushstring(S, TCHAR_TO_UTF8(P->Calendar.Details->CalendarType()));
        return 1;
    });
    lua_register(L, "CalendarEventGetInvite", [](lua_State* S) -> int
    {
        auto* P = CalendarPackets(S);
        const int32 Index = lua_tointeger(S, 1);
        if (!P || !P->Calendar.Details || Index < 1 || Index > P->Calendar.Details->Guests.Num())
        {
            lua_pushnil(S);
            lua_pushinteger(S, 0);
            lua_pushnil(S);
            lua_pushnil(S);
            lua_pushnil(S);
            lua_pushnil(S);
            lua_pushboolean(S, false);
            lua_pushinteger(S, 0);
            lua_pushnil(S);
            return 9;
        }
        const auto& Guest = P->Calendar.Details->Guests[Index-1];
        lua_pushstring(S, TCHAR_TO_UTF8(*CalendarName(*P, Guest.Guid)));
        lua_pushinteger(S, Guest.Level);
        if (!WowLuaApi::PushClassInfo(S, CalendarGuestClass(*P, Guest.Guid)))
        {
            lua_pushliteral(S, "");
            lua_pushliteral(S, "");
        }
        lua_pushinteger(S, Guest.Status + 1);
        lua_pushstring(S, Guest.Rank == 2 ? "CREATOR" : Guest.Rank == 1 ? "MODERATOR" : "");
        lua_pushboolean(S, Guest.Guid == P->EntityManager.LocalPlayerGuid);
        lua_pushinteger(S, Guest.Type + 1);
        lua_pushstring(S, TCHAR_TO_UTF8(*Guest.Note));
        return 9;
    });
    lua_register(L, "CalendarEventGetInviteResponseTime", [](lua_State* S) -> int
    {
        const auto* P = CalendarPackets(S);
        const int32 Index = int32(luaL_checkinteger(S, 1));
        if (P && P->Calendar.Details && Index > 0 && P->Calendar.Details->Guests.IsValidIndex(Index - 1))
        {
            const auto& Time = P->Calendar.Details->Guests[Index - 1].ResponseTime;
            if (Time)
            {
                PushCalendarDate(S, *Time);
                lua_pushinteger(S, Time->GetHour());
                lua_pushinteger(S, Time->GetMinute());
                return 6;
            }
        }
        for (int32 I = 0; I < 6; ++I) lua_pushinteger(S, 0);
        return 6;
    });
    lua_register(L, "CalendarEventGetTextures", [](lua_State*) -> int { return 0; });
    lua_register(L, "CalendarEventSelectInvite", [](lua_State* S) -> int
    {
        const auto* P = CalendarPackets(S);
        const auto* Guest = P ? CalendarGuestAt(S, *P) : nullptr;
        if (auto* Context = WowLuaApi::GetContext(S)) Context->CalendarSelectedGuest = Guest ? Guest->Guid : 0;
        return 0;
    });
    lua_register(L, "CalendarEventGetSelectedInvite", [](lua_State* S) -> int
    {
        const auto* P = CalendarPackets(S);
        const auto* Context = WowLuaApi::GetContext(S);
        const uint64 Selected = Context ? Context->CalendarSelectedGuest : 0;
        const int32 Index = Selected && P && P->Calendar.Details
            ? P->Calendar.Details->Guests.IndexOfByPredicate([Selected](const auto& Guest) { return Guest.Guid == Selected; })
            : INDEX_NONE;
        lua_pushinteger(S, Index + 1);
        return 1;
    });
    lua_register(L, "CalendarEventGetInviteSortCriterion", [](lua_State* S) -> int
    {
        const auto* P = CalendarPackets(S);
        const auto* Event = P && P->Calendar.Details ? &*P->Calendar.Details : nullptr;
        lua_pushstring(S, Event ? TCHAR_TO_UTF8(*Event->InviteSort) : "");
        lua_pushboolean(S, Event && Event->bReverseInviteSort);
        return 2;
    });
    const auto SortInvites = [](lua_State* S) -> int
    {
        auto* P = CalendarPackets(S);
        if (!P || !P->Calendar.Details) return 0;
        const FString Criterion = UTF8_TO_TCHAR(luaL_checkstring(S, 1));
        const bool bByName = Criterion.Equals(TEXT("name"), ESearchCase::IgnoreCase);
        const bool bByClass = Criterion.Equals(TEXT("class"), ESearchCase::IgnoreCase);
        const bool bByStatus = Criterion.Equals(TEXT("status"), ESearchCase::IgnoreCase);
        if (!bByName && !bByClass && !bByStatus) return 0;

        auto& Event = *P->Calendar.Details;
        Event.bReverseInviteSort = lua_toboolean(S, 2) != 0 &&
            (!Event.InviteSort.Equals(Criterion, ESearchCase::IgnoreCase) || !Event.bReverseInviteSort);
        Event.InviteSort = Criterion.ToLower();
        TMap<uint64, FString> ClassNames;
        if (bByClass)
        {
            for (const auto& Guest : Event.Guests)
            {
                auto& ClassName = ClassNames.FindOrAdd(Guest.Guid);
                if (!WowLuaApi::PushClassInfo(S, CalendarGuestClass(*P, Guest.Guid))) continue;
                ClassName = UTF8_TO_TCHAR(lua_tostring(S, -2));
                lua_pop(S, 2);
            }
        }

        Event.Guests.StableSort([&](const auto& Left, const auto& Right)
        {
            const int32 NameOrder = CalendarName(*P, Left.Guid).Compare(CalendarName(*P, Right.Guid), ESearchCase::IgnoreCase);
            int32 Order = NameOrder;
            if (bByClass) Order = ClassNames.FindChecked(Left.Guid).Compare(ClassNames.FindChecked(Right.Guid), ESearchCase::IgnoreCase);
            // Original rank order for INVITED through TENTATIVE, with REMOVED last.
            constexpr int32 StatusOrder[] = {9, 3, 6, 1, 7, 4, 2, 8, 5};
            if (bByStatus)
            {
                const auto Rank = [&](uint8 Status) { return Status < UE_ARRAY_COUNT(StatusOrder) ? StatusOrder[Status] : 10; };
                Order = Rank(Left.Status) - Rank(Right.Status);
            }
            return Order == 0 ? NameOrder < 0 : (Event.bReverseInviteSort ? Order > 0 : Order < 0);
        });
        const auto* Context = WowLuaApi::GetContext(S);
        if (Context && Context->EventSystem) Context->EventSystem->FireEvent(TEXT("CALENDAR_UPDATE_INVITE_LIST"));
        return 0;
    };
    lua_register(L, "CalendarEventSortInvites", SortInvites);
    lua_register(L, "CalendarEventGetRepeatOptions", [](lua_State* S) -> int
    {
        lua_getglobal(S, "CALENDAR_REPEAT_NEVER");
        return 1;
    });
    lua_register(L, "CalendarDefaultGuildFilter", [](lua_State* S) -> int
    {
        const auto* P = CalendarPackets(S);
        const bool bInWorld = P && P->EntityManager.LocalPlayerGuid;
        // The addon initializes both bounds at the account's expansion cap.
        lua_getglobal(S, "MAX_PLAYER_LEVEL_TABLE");
        if (bInWorld && lua_istable(S, -1))
        {
            lua_getglobal(S, "GetAccountExpansionLevel");
            lua_call(S, 0, 1);
            lua_gettable(S, -2);
        }
        const int32 Cap = bInWorld ? (lua_isnumber(S, -1) ? int32(lua_tointeger(S, -1)) : 80) : 0;
        lua_pushinteger(S, Cap);
        lua_pushinteger(S, Cap);
        if (bInWorld)
        {
            lua_getglobal(S, "GuildControlGetNumRanks");
            lua_call(S, 0, 1);
        }
        else lua_pushinteger(S, 0);
        return 3;
    });
    lua_register(L, "CalendarEventGetTypes", [](lua_State* S) -> int
    {
        lua_getglobal(S, "CALENDAR_TYPE_RAID");
        lua_getglobal(S, "CALENDAR_TYPE_DUNGEON");
        lua_getglobal(S, "CALENDAR_TYPE_PVP");
        lua_getglobal(S, "CALENDAR_TYPE_MEETING");
        lua_getglobal(S, "CALENDAR_TYPE_OTHER");
        return 5;
    });
    lua_register(L, "CalendarEventGetNumInvites", [](lua_State* S) -> int
    {
        const auto* P = CalendarPackets(S);
        lua_pushinteger(S, P && P->Calendar.Details ? P->Calendar.Details->Guests.Num() : 0);
        return 1;
    });
}

void WowLuaApi::InstallCalendarMenus(FWowLuaVM& Lua)
{
    Lua.ExecuteString(TEXT(R"LUA(
        if CalendarCreateEventFrame then
            CalendarCreateEventAutoApproveCheck:Disable()
            local update = CalendarCreateEventFrame_Update
            CalendarCreateEventFrame_Update = function()
                update()
                if CalendarCreateEventFrame.mode == "edit" then
                    CalendarCreateEventLockEventCheck:Enable()
                else
                    CalendarCreateEventLockEventCheck:Disable()
                end
            end
            CalendarCreateEventFrame.update = CalendarCreateEventFrame_Update
        end

        local function FilterButtons(menu, initialize, allow, ...)
            local addButton = UIMenu_AddButton
            UIMenu_AddButton = function(target, label, shortcut, action, ...)
                if target ~= menu or allow(action) then addButton(target, label, shortcut, action, ...) end
            end
            local ok, shown = pcall(initialize, menu, ...)
            UIMenu_AddButton = addButton
            if not ok then error(shown, 0) end
            return shown
        end

        local dayMenu = CalendarDayContextMenu_Initialize
        if dayMenu then
            CalendarDayContextMenu_Initialize = function(menu, flags, day, event)
                local canCreate = IdleWowCalendarCanCreate()
                local canRsvp = event and IdleWowCalendarCanRsvp(day.monthOffset, day.day, event.eventIndex)
                local canLeave = event and IdleWowCalendarCanLeave(day.monthOffset, day.day, event.eventIndex)
                return FilterButtons(menu, dayMenu, function(action)
                    if action == CalendarDayContextMenu_CreateEvent then return canCreate end
                    if action == CalendarDayContextMenu_DeleteEvent then return true end
                    if action == CalendarDayContextMenu_RemoveInvite then return canLeave end
                    if action == CalendarDayContextMenu_AcceptInvite or action == CalendarDayContextMenu_TentativeInvite
                        or action == CalendarDayContextMenu_DeclineInvite then return canRsvp end
                    return false
                end, flags, day, event)
            end
        end

        local guestMenu = CalendarCreateEventInviteContextMenu_Initialize
        if guestMenu then
            CalendarCreateEventInviteContextMenu_Initialize = function(menu, guest)
                local canRemove = IdleWowCalendarCanRemoveGuest(guest.inviteIndex)
                return FilterButtons(menu, guestMenu, function(action)
                    return canRemove and action == CalendarInviteContextMenu_RemoveInvite
                end, guest)
            end
        end
    )LUA"), TEXT("=calendar_personal_menus"));
}

void WowLuaApi::ShowCalendarCommandError(lua_State* L, uint8 Code, const FString& Name)
{
    const char* Global = nullptr;
    switch (Code)
    {
    case 5: Global = "CALENDAR_ERROR_PERMISSIONS"; break;
    case 6: Global = "CALENDAR_ERROR_EVENT_INVALID"; break;
    case 7: Global = "CALENDAR_ERROR_NOT_INVITED"; break;
    case 10: Global = "CALENDAR_ERROR_ALREADY_INVITED_TO_EVENT_S"; break;
    case 12: Global = "CALENDAR_ERROR_NOT_ALLIED"; break;
    case 16: Global = "CALENDAR_ERROR_INVALID_DATE"; break;
    case 17: Global = "CALENDAR_ERROR_INVALID_TIME"; break;
    case 19: Global = "CALENDAR_ERROR_NEEDS_TITLE"; break;
    case 20: Global = "CALENDAR_ERROR_EVENT_PASSED"; break;
    case 21: Global = "CALENDAR_ERROR_EVENT_LOCKED"; break;
    case 29: Global = "CALENDAR_ERROR_NO_INVITE"; break;
    }
    FString Message;
    if (Global)
    {
        lua_getglobal(L, Global);
        if (const char* Localized = lua_tostring(L, -1)) Message = UTF8_TO_TCHAR(Localized);
        lua_pop(L, 1);
        Message.ReplaceInline(TEXT("%s"), *Name);
    }
    else if (Code == 11) Message = TEXT("No character with that name was found.");
    if (Message.IsEmpty()) Message = FString::Printf(TEXT("The calendar request did not complete (error %u)."), uint32(Code));
    ShowCalendarError(L, Message);
}
#else
void WowLuaApi::RegisterCalendarApi(lua_State*) {}
void WowLuaApi::InstallCalendarMenus(FWowLuaVM&) {}
void WowLuaApi::ShowCalendarCommandError(lua_State*, uint8, const FString&) {}
#endif
