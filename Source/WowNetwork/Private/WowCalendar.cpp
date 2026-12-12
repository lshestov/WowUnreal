#include "WowCalendar.h"
#include "WowPacketHandler.h"
#include "WowOpcodes.h"
#include <cstring>

namespace
{
TOptional<FDateTime> CalendarStamp(uint32 Value)
{
    const int32 Year = 2000 + ((Value >> 24) & 31);
    const int32 Month = 1 + ((Value >> 20) & 15);
    const int32 Day = 1 + ((Value >> 14) & 63);
    const int32 Hour = (Value >> 6) & 31;
    const int32 Minute = Value & 63;
    if (!FDateTime::Validate(Year, Month, Day, Hour, Minute, 0, 0)) return {};
    return FDateTime(Year, Month, Day, Hour, Minute);
}

bool CalendarString(FPacketReader& R, FString& Value)
{
    if (!R.CanRead(1) || !std::memchr(R.Data + R.Pos, 0, R.Remaining())) return false;
    Value = R.ReadCString();
    return true;
}

bool CalendarGuid(FPacketReader& R, uint64& Value)
{
    if (!R.CanRead(1) || !R.CanRead(1 + int32(FMath::CountBits(uint64(R.Data[R.Pos]))))) return false;
    Value = R.ReadPackedGuid();
    return true;
}

bool SkipRecords(FPacketReader& R, int32 Width)
{
    if (!R.CanRead(4)) return false;
    const uint32 Count = R.ReadU32();
    if (Count > uint32(R.Remaining() / Width)) return false;
    R.Skip(int32(Count) * Width);
    return true;
}
}

FDateTime FWowPacketHandler::CalendarToday() const
{
    if (!RealmClock || !RealmClock->CalendarDate) return FDateTime::Today();
    const double Minutes = RealmClock->MinuteOfDay +
        FMath::Max(0., FPlatformTime::Seconds() - RealmClock->ReceivedAt) * RealmClock->MinutesPerSecond;
    return *RealmClock->CalendarDate + FTimespan::FromDays(FMath::FloorToInt(Minutes / 1440.));
}

FDateTime FWowCalendar::Month(const FDateTime& Today, int32 Offset) const
{
    const FDateTime Base = DisplayMonth.Get(Today);
    const int32 Number = FMath::Clamp(Base.GetYear() * 12 + Base.GetMonth() - 1 + FMath::Clamp(Offset, -1200, 1200),
                                      12, 9999 * 12 + 11);
    return FDateTime(Number / 12, Number % 12 + 1, 1);
}

const FWowCalendarEvent* FWowCalendar::Find(const FDateTime& MonthStart, int32 Day, int32 Index) const
{
    if (Index < 1 || Day < 1 || Day > FDateTime::DaysInMonth(MonthStart.GetYear(), MonthStart.GetMonth())) return nullptr;
    const auto Date = MonthStart + FTimespan::FromDays(Day - 1);
    for (const auto& Event : Events)
        if (Event.Start.GetDate() == Date && --Index == 0) return &Event;
    return nullptr;
}

void FWowPacketHandler::QueryCalendarPending()
{
    OnSendPacket.ExecuteIfBound(WowOpcode::CMSG_CALENDAR_GET_NUM_PENDING, {});
}

void FWowPacketHandler::QueryCalendar()
{
    OnSendPacket.ExecuteIfBound(WowOpcode::CMSG_CALENDAR_GET_CALENDAR, {});
}

void FWowPacketHandler::QueryCalendarEvent(uint64 Event)
{
    if (!OnSendPacket.IsBound() || !Event ||
        !Calendar.Events.ContainsByPredicate([Event](const auto& Row) { return Row.Id == Event; })) return;
    Calendar.Details.Reset();
    Calendar.Selected = Event;
    TArray<uint8> Data;
    Data.Append(reinterpret_cast<const uint8*>(&Event), sizeof(Event));
    OnSendPacket.Execute(WowOpcode::CMSG_CALENDAR_GET_EVENT, Data);
}

void FWowPacketHandler::QueryCalendarName(uint64 Guid, bool bNeedsClass)
{
    if (!OnSendPacket.IsBound() || !Guid || Guid == EntityManager.LocalPlayerGuid) return;
    if (PlayerNameCache.Contains(Guid))
    {
        const auto* Player = EntityManager.FindPlayer(Guid);
        const auto* Identity = PlayerIdentities.Find(Guid);
        if (!bNeedsClass || (Player && Player->GetClassId()) || (Identity && Identity->Class)) return;
    }
    const double Now = FPlatformTime::Seconds();
    double& Next = Calendar.NameQueryAfter.FindOrAdd(Guid);
    if (Now < Next) return;
    Next = Now + 10.0;
    TArray<uint8> Data;
    Data.Append(reinterpret_cast<const uint8*>(&Guid), sizeof(Guid));
    OnSendPacket.Execute(WowOpcode::CMSG_NAME_QUERY, Data);
}

void FWowPacketHandler::HandleCalendarPending(FPacketReader& R)
{
    if (R.Remaining() != 4) return;
    Calendar.Pending = R.ReadU32();
    OnCalendarPending.Broadcast();
}

void FWowPacketHandler::HandleCalendarList(FPacketReader& R)
{
    // Parse into temporary data. A partial response must not erase the last good month.
    if (!R.CanRead(4)) return;
    const uint32 NumInvites = R.ReadU32();
    if (NumInvites > uint32(R.Remaining() / 20)) return;
    TMap<uint64, FWowCalendarInvite> Invitations;
    uint32 Pending = 0;
    for (uint32 I = 0; I < NumInvites; ++I)
    {
        if (!R.CanRead(19)) return;
        const uint64 EventId = R.ReadU64();
        auto& Invite = Invitations.FindOrAdd(EventId);
        Invite.Id = R.ReadU64();
        Invite.Status = R.ReadU8();
        Invite.Rank = R.ReadU8();
        Invite.Type = R.ReadU8();
        if (!CalendarGuid(R, Invite.Guid)) return;
        if (Invite.IsPending()) ++Pending;
    }
    if (!R.CanRead(4)) return;
    const uint32 NumEvents = R.ReadU32();
    if (NumEvents > uint32(R.Remaining() / 26)) return;
    TArray<FWowCalendarEvent> Events;
    for (uint32 I = 0; I < NumEvents; ++I)
    {
        if (!R.CanRead(8)) return;
        auto& Event = Events.Emplace_GetRef();
        Event.Id = R.ReadU64();
        if (!Event.Id || !CalendarString(R, Event.Title) || !R.CanRead(16)) return;
        Event.Type = R.ReadU32();
        const auto Start = CalendarStamp(R.ReadU32());
        if (!Start) return;
        Event.Start = *Start;
        Event.Flags = R.ReadU32();
        Event.Dungeon = int32(R.ReadU32());
        if (!CalendarGuid(R, Event.Creator)) return;
        if (const auto* Invite = Invitations.Find(Event.Id)) Event.Invitation = *Invite;
    }
    // CalendarHandler writes realm time, bindings, reset anchor, raid resets,
    // then modified holiday records with a variable-length texture filename.
    if (!R.CanRead(8)) return;
    R.Skip(8);
    if (!SkipRecords(R, 20) || !R.CanRead(4)) return;
    R.Skip(4);
    if (!SkipRecords(R, 12) || !R.CanRead(4)) return;
    const uint32 Holidays = R.ReadU32();
    for (uint32 I = 0; I < Holidays; ++I)
    {
        constexpr int32 Fixed = (5 + 26 + 10 + 10) * 4;
        if (!R.CanRead(Fixed)) return;
        R.Skip(Fixed);
        FString Texture;
        if (!CalendarString(R, Texture)) return;
    }
    if (R.Remaining()) return;
    Events.StableSort([](const auto& A, const auto& B) { return A.Start < B.Start; });
    Calendar.Events = MoveTemp(Events);
    if (!Calendar.Events.ContainsByPredicate([this](const auto& E) { return E.Id == Calendar.Selected; }))
    {
        Calendar.Selected = 0;
        Calendar.Details.Reset();
    }
    const bool bPendingChanged = Calendar.Pending != Pending;
    Calendar.Pending = Pending;
    for (const auto& Event : Calendar.Events) QueryCalendarName(Event.Creator, false);
    OnCalendarList.Broadcast();
    if (bPendingChanged) OnCalendarPending.Broadcast();
}

void FWowPacketHandler::HandleCalendarEvent(FPacketReader& R)
{
    FWowCalendarEvent Event;
    if (!R.CanRead(1) || R.ReadU8() != 0 || !CalendarGuid(R, Event.Creator) || !R.CanRead(8)) return;
    Event.Id = R.ReadU64();
    if (!Event.Id || Event.Id != Calendar.Selected ||
        !CalendarString(R, Event.Title) || !CalendarString(R, Event.Description) || !R.CanRead(30)) return;
    Event.Type = R.ReadU8();
    Event.Repeat = R.ReadU8();
    if (Event.Type > 4 || Event.Repeat > 3) return;
    Event.MaxInvites = R.ReadU32();
    Event.Dungeon = int32(R.ReadU32());
    Event.Flags = R.ReadU32();
    const auto Start = CalendarStamp(R.ReadU32());
    if (!Start) return;
    Event.Start = *Start;
    Event.TimeZoneTime = CalendarStamp(R.ReadU32());
    R.Skip(4); // guild id
    const uint32 Count = R.ReadU32();
    if (Count > uint32(R.Remaining() / 18)) return;
    for (uint32 I = 0; I < Count; ++I)
    {
        auto& Invite = Event.Guests.Emplace_GetRef();
        if (!CalendarGuid(R, Invite.Guid) || !R.CanRead(16)) return;
        Invite.Level = R.ReadU8();
        Invite.Status = R.ReadU8();
        Invite.Rank = R.ReadU8();
        Invite.Type = R.ReadU8();
        Invite.Id = R.ReadU64();
        if (const uint32 Response = R.ReadU32(); Response && (Response >> 24) != 0xff)
        {
            // AzerothCore uses 2000-01-01 UTC for "no response". Its packet
            // packs local time, so western offsets produce the 0xff year above.
            if (const auto Stamp = CalendarStamp(Response); Stamp && Stamp->GetDate() != FDateTime(2000, 1, 1))
                Invite.ResponseTime = Stamp;
        }
        if (!CalendarString(R, Invite.Note)) return;
        if (Invite.Guid == EntityManager.LocalPlayerGuid) Event.Invitation = Invite;
    }
    if (R.Remaining()) return;
    Calendar.Details = MoveTemp(Event);
    QueryCalendarName(Calendar.Details->Creator, false);
    for (const auto& Guest : Calendar.Details->Guests) QueryCalendarName(Guest.Guid, true);
    OnCalendarEvent.Broadcast();
}

void FWowPacketHandler::HandleCalendarEventUpdated(FPacketReader& R)
{
    FWowCalendarEvent Update;
    if (!R.CanRead(26)) return;
    R.Skip(1); // The original client uses this byte to clear its pending edit request.
    Update.Id = R.ReadU64();
    const auto OldStart = CalendarStamp(R.ReadU32());
    Update.Flags = R.ReadU32();
    const auto Start = CalendarStamp(R.ReadU32());
    Update.Type = R.ReadU8();
    Update.Dungeon = int32(R.ReadU32());
    if (!Update.Id || !OldStart || !Start || Update.Type > 4 ||
        !CalendarString(R, Update.Title) || !CalendarString(R, Update.Description) || R.Remaining() != 9) return;
    Update.Start = *Start;
    Update.Repeat = R.ReadU8();
    Update.MaxInvites = R.ReadU32();
    if (Update.Repeat > 3) return;
    if (const uint32 Lockout = R.ReadU32())
    {
        Update.TimeZoneTime = CalendarStamp(Lockout);
        if (!Update.TimeZoneTime) return;
    }

    auto* Event = Calendar.Events.FindByPredicate([&Update](const auto& Row) { return Row.Id == Update.Id; });
    if (!Event || Event->Start != *OldStart) return;
    const auto Apply = [&Update](FWowCalendarEvent& Row)
    {
        Row.Start = Update.Start;
        Row.Flags = Update.Flags;
        Row.Type = Update.Type;
        Row.Dungeon = Update.Dungeon;
        Row.Title = Update.Title;
        Row.Description = Update.Description;
        Row.Repeat = Update.Repeat;
        Row.MaxInvites = Update.MaxInvites;
        if (Update.TimeZoneTime) Row.TimeZoneTime = Update.TimeZoneTime;
    };
    Apply(*Event);
    Calendar.Events.StableSort([](const auto& A, const auto& B) { return A.Start < B.Start; });
    const bool bDetailUpdated = Calendar.Selected == Update.Id && Calendar.Details &&
        Calendar.Details->Id == Update.Id && Calendar.Details->Start == *OldStart;
    if (bDetailUpdated) Apply(*Calendar.Details);
    OnCalendarList.Broadcast();
    if (bDetailUpdated) OnCalendarEventUpdated.Broadcast();
}
