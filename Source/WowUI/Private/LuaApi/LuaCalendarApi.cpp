#include "LuaApiRegistry.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"
#include "WowFrameManager.h"

#if __has_include("lua.h")
extern "C" {
#include "lua.h"
#include "lauxlib.h"
}

namespace
{
FWowPacketHandler* CalendarPackets(lua_State* L)
{
    const auto* Context = WowLuaApi::GetContext(L);
    return Context && Context->ConnectionManager ? &Context->ConnectionManager->PacketHandler : nullptr;
}

int RejectCalendarMutation(lua_State* L)
{
    if (const auto* Context = WowLuaApi::GetContext(L); Context && Context->EventSystem)
    {
        // The stock calendar handles this event with its dialog above the calendar window.
        const auto* Frames = Context->FrameManager;
        const bool bCalendarShown = Frames && Frames->IsFrameDrawn(Frames->FindFrame(TEXT("CalendarFrame")));
        Context->EventSystem->FireEvent(bCalendarShown ? TEXT("CALENDAR_UPDATE_ERROR") : TEXT("UI_ERROR_MESSAGE"),
            {TEXT("Calendar changes are unavailable.")});
    }
    return 0;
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

FDateTime CalendarMonth(lua_State* L)
{
    const auto* P = CalendarPackets(L);
    const int32 Offset = int32(lua_tointeger(L, 1));
    return P ? P->Calendar.Month(P->CalendarToday(), Offset) : FWowCalendar().Month(FDateTime::Today(), Offset);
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
    const auto* E = P ? P->Calendar.Find(CalendarMonth(L), lua_tointeger(L, 2), lua_tointeger(L, 3)) : nullptr;
    if (!E) { lua_pushnil(L); return 1; }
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
        if (auto* P = CalendarPackets(S))
        {
            const int32 Month = lua_tointeger(S, 1);
            const int32 Year = luaL_optinteger(S, 2, P->CalendarToday().GetYear());
            if (Year >= 2000 && Year <= 2031 && Month >= 1 && Month <= 12)
                P->Calendar.DisplayMonth = FDateTime(Year, Month, 1);
        }
        return 0;
    });
    lua_register(L, "CalendarSetMonth", [](lua_State* S) -> int
    {
        if (auto* P = CalendarPackets(S)) P->Calendar.DisplayMonth = CalendarMonth(S);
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
        const auto* P = CalendarPackets(S);
        const auto First = CalendarMonth(S);
        const int32 Day = lua_tointeger(S, 2);
        int32 Count = 0;
        if (P && Day > 0 && Day <= FDateTime::DaysInMonth(First.GetYear(), First.GetMonth()))
        {
            const auto Date = First + FTimespan::FromDays(Day-1);
            for (const auto& E : P->Calendar.Events) if (E.Start.GetDate() == Date) ++Count;
        }
        lua_pushinteger(S, Count);
        return 1;
    });
    lua_register(L, "CalendarGetFirstPendingInvite", [](lua_State* S) -> int
    {
        const auto* P = CalendarPackets(S);
        const auto First = CalendarMonth(S);
        if (P) for (int32 Index = 1; ; ++Index)
        {
            const auto* E = P->Calendar.Find(First, lua_tointeger(S, 2), Index);
            if (!E) break;
            if (E->Invitation && E->Invitation->IsPending()) { lua_pushinteger(S, Index); return 1; }
        }
        lua_pushinteger(S, 0);
        return 1;
    });
    lua_register(L, "CalendarGetDayEvent", CalendarDayEvent);
    lua_register(L, "CalendarOpenEvent", [](lua_State* S) -> int
    {
        if (auto* P = CalendarPackets(S))
            if (const auto* E = P->Calendar.Find(CalendarMonth(S), lua_tointeger(S, 2), lua_tointeger(S, 3)))
                P->QueryCalendarEvent(E->Id);
        return 0;
    });
    lua_register(L, "CalendarGetEventIndex", [](lua_State* S) -> int
    {
        const auto* P = CalendarPackets(S);
        if (!P || !P->Calendar.Selected) return 0;
        const auto First = P->Calendar.Month(P->CalendarToday());
        FDateTime Last;
        int32 Index = 0;
        for (const auto& E : P->Calendar.Events)
        {
            if (Last != E.Start.GetDate()) { Last = E.Start.GetDate(); Index = 0; }
            ++Index;
            if (E.Id != P->Calendar.Selected) continue;
            lua_pushinteger(S, (Last.GetYear()-First.GetYear())*12 + Last.GetMonth()-First.GetMonth());
            lua_pushinteger(S, Last.GetDay());
            lua_pushinteger(S, Index);
            return 3;
        }
        return 0;
    });
    lua_register(L, "CalendarCloseEvent", [](lua_State* S) -> int
    {
        if (auto* P = CalendarPackets(S)) { P->Calendar.Selected = 0; P->Calendar.Details.Reset(); }
        return 0;
    });
    lua_register(L, "CalendarGetEventInfo", CalendarDetails);
    // Keep read-only event views out of the addon's editor and invite context menu.
    lua_register(L, "CalendarContextGetEventIndex", [](lua_State*) -> int { return 0; });
    lua_register(L, "CalendarEventCanEdit", [](lua_State* S) -> int { lua_pushnil(S); return 1; });
    lua_register(L, "CalendarCanAddEvent", [](lua_State* S) -> int { lua_pushnil(S); return 1; });
    lua_register(L, "CalendarEventAvailable", RejectCalendarMutation);
    lua_register(L, "CalendarEventTentative", RejectCalendarMutation);
    lua_register(L, "CalendarEventDecline", RejectCalendarMutation);
    lua_register(L, "CalendarEventSignUp", RejectCalendarMutation);
    lua_register(L, "CalendarRemoveEvent", RejectCalendarMutation);
    // The mass-invite panel checks availability while the addon loads.
    // No calendar write path is enabled for this read-only client.
    lua_register(L, "CalendarCanSendInvite", [](lua_State* S) -> int { lua_pushboolean(S, 0); return 1; });
    lua_register(L, "CalendarEventGetCalendarType", [](lua_State* S) -> int
    {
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
    lua_register(L, "CalendarEventGetSelectedInvite", [](lua_State* S) -> int { lua_pushinteger(S, 0); return 1; });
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
        lua_getglobal(S, "CALENDAR_REPEAT_WEEKLY");
        lua_getglobal(S, "CALENDAR_REPEAT_BIWEEKLY");
        lua_getglobal(S, "CALENDAR_REPEAT_MONTHLY");
        return 4;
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
#else
void WowLuaApi::RegisterCalendarApi(lua_State*) {}
#endif
