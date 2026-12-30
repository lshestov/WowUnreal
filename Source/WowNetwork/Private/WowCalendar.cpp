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

bool ReadHolidayOverrides(FPacketReader& R, TMap<uint32, FWowHolidayOverride>& Overrides)
{
    if (!R.CanRead(4)) return false;
    const uint32 Count = R.ReadU32();
    constexpr int32 FixedBytes = (5 + FWowHolidayOverride::DateCount + 2 * FWowHolidayOverride::StageCount) * 4;
    constexpr int32 TextureBytes = 64;
    if (Count > uint32(R.Remaining() / (FixedBytes + 1))) return false;

    for (uint32 Index = 0; Index < Count; ++Index)
    {
        if (!R.CanRead(FixedBytes + 1)) return false;
        const uint32 Id = R.ReadU32();
        if (!Id || Overrides.Contains(Id)) return false;

        FWowHolidayOverride Holiday;
        Holiday.Id = Id;
        Holiday.Region = R.ReadU32();
        Holiday.Looping = R.ReadU32();
        Holiday.Priority = int32(R.ReadU32());
        Holiday.FilterType = int32(R.ReadU32());
        for (uint32& Date : Holiday.Dates) Date = R.ReadU32();
        for (uint32& Duration : Holiday.Duration) Duration = R.ReadU32();
        for (uint32& Flags : Holiday.Flags) Flags = R.ReadU32();

        if (!std::memchr(R.Data + R.Pos, 0, FMath::Min(R.Remaining(), TextureBytes))) return false;
        Holiday.Texture = R.ReadCString();
        Overrides.Add(Id, MoveTemp(Holiday));
    }
    return true;
}

constexpr uint8 InviteAccepted = 1;
constexpr uint8 InviteDeclined = 2;
constexpr uint8 InviteTentative = 8;
constexpr uint8 InviteRemoved = 9;
constexpr uint8 MemberRank = 0;
constexpr uint8 OwnerRank = 2;
constexpr uint32 InvitesLocked = 0x10;
constexpr uint32 GuildCalendarFlags = 0x440;
constexpr uint32 MaxCalendarInvites = 100;

uint32 CalendarPackedTime(FDateTime Time)
{
    const uint32 Weekday = (static_cast<uint32>(Time.GetDayOfWeek()) + 1) % 7;
    return (uint32(Time.GetYear() - 2000) << 24) | (uint32(Time.GetMonth() - 1) << 20) |
        (uint32(Time.GetDay() - 1) << 14) | (Weekday << 11) |
        (uint32(Time.GetHour()) << 6) | uint32(Time.GetMinute());
}

bool CalendarText(TArray<uint8>& Data, const FString& Text, int32 MaxBytes)
{
    for (TCHAR Character : Text)
        if (Character == 0) return false;
    const FTCHARToUTF8 Utf8(*Text, Text.Len());
    if (Utf8.Length() > MaxBytes) return false;
    Data.Append(reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length());
    Data.Add(0);
    return true;
}

template <typename T>
void CalendarWrite(TArray<uint8>& Data, T Value)
{
    for (uint32 Byte = 0; Byte < sizeof(T); ++Byte)
        Data.Add(uint8(uint64(Value) >> (Byte * 8)));
}

void CalendarWriteGuid(TArray<uint8>& Data, uint64 Guid)
{
    const int32 MaskIndex = Data.Add(0);
    for (int32 Byte = 0; Byte < 8; ++Byte)
    {
        if (const uint8 Part = uint8(Guid >> (Byte * 8)))
        {
            Data[MaskIndex] |= 1u << Byte;
            Data.Add(Part);
        }
    }
}

TArray<uint8> CalendarInviteRemoval(uint64 Player, uint64 Invite, uint64 ActorInvite, uint64 Event)
{
    TArray<uint8> Data;
    CalendarWriteGuid(Data, Player);
    CalendarWrite(Data, Invite);
    CalendarWrite(Data, ActorInvite);
    CalendarWrite(Data, Event);
    return Data;
}

FWowCalendarEvent* FindCalendarEvent(FWowCalendar& Calendar, uint64 Id)
{
    return Calendar.Events.FindByPredicate([Id](const FWowCalendarEvent& Event) { return Event.Id == Id; });
}

FWowCalendarEvent* FindCalendarDetail(FWowCalendar& Calendar, uint64 Id)
{
    return Calendar.Selected == Id && Calendar.Details && Calendar.Details->Id == Id
        ? &*Calendar.Details : nullptr;
}

bool HasSelfInvite(const FWowCalendarEvent& Event, uint64 Player)
{
    return !Event.bAmbiguousMembership && Event.Invitation && Event.Invitation->Guid == Player && Event.Invitation->Id &&
        Event.Invitation->Status < InviteRemoved;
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

int32 FWowCalendar::CountEventsOn(const FDateTime& Date) const
{
    int32 Count = 0;
    for (const auto& Event : Events)
        if (Event.Start.GetDate() == Date) ++Count;
    return Count;
}

const FWowCalendarLockout* FWowCalendar::FindLockout(const FDateTime& MonthStart, int32 Day, int32 Index) const
{
    if (Day < 1 || Day > FDateTime::DaysInMonth(MonthStart.GetYear(), MonthStart.GetMonth())) return nullptr;
    const FDateTime Date = MonthStart + FTimespan::FromDays(Day - 1);
    Index -= CountEventsOn(Date);
    if (Index < 1) return nullptr;
    for (const auto& Lockout : Lockouts)
        if (Lockout.Reset.GetDate() == Date && --Index == 0) return &Lockout;
    return nullptr;
}

void FWowPacketHandler::HandleCalendarLockoutUpdated(FPacketReader& R)
{
    if (R.Remaining() != 20) return;
    const auto Current = CalendarStamp(R.ReadU32());
    const uint32 Map = R.ReadU32();
    const uint32 Difficulty = R.ReadU32();
    const uint32 OldReset = R.ReadU32();
    const uint32 NewReset = R.ReadU32();
    if (!Current || Difficulty > 3 || OldReset == NewReset) return;

    const auto IsSameMode = [Map, Difficulty](const auto& Row) { return Row.Map == Map && Row.Difficulty == Difficulty; };
    auto* Save = SavedInstances.FindByPredicate(IsSameMode);
    auto* Lockout = Calendar.Lockouts.FindByPredicate(IsSameMode);
    const bool bExtended = NewReset > OldReset;
    // AzerothCore emits this packet only in response to our extension request.
    if (!Save || !PendingRaidExtension || Save->Id != PendingRaidExtension->Id ||
        !IsSameMode(*PendingRaidExtension) || PendingRaidExtension->bExtend != bExtended) return;

    PendingRaidExtension.Reset();
    Save->Extended = bExtended;
    Save->Reset = NewReset;
    const uint64 Id = Save->Id;

    if (NewReset == 0)
    {
        Calendar.Lockouts.RemoveAll(IsSameMode);
        if (Calendar.SelectedLockout == Id)
        {
            Calendar.SelectedLockout = 0;
            OnCalendarEventClosed.Broadcast();
        }
        OnCalendarList.Broadcast();
    }
    else
    {
        const FDateTime EarliestOldReset = *Current + FTimespan::FromSeconds(OldReset);
        const FDateTime EarliestNewReset = *Current + FTimespan::FromSeconds(NewReset);
        const FTimespan MissingSeconds = FTimespan::FromSeconds(59);
        const bool bSameSave = Lockout && Lockout->Id == Id;
        const bool bAlreadyCurrent = bSameSave && Lockout->Reset >= EarliestNewReset &&
            Lockout->Reset <= EarliestNewReset + MissingSeconds;

        // The minute-only update can preserve exact seconds from a calendar snapshot.
        // An expired old deadline is serialized as an epoch and cannot match this window.
        if (!bAlreadyCurrent)
        {
            if (bSameSave && Lockout->Reset >= EarliestOldReset && Lockout->Reset <= EarliestOldReset + MissingSeconds)
            {
                Lockout->Reset += FTimespan::FromSeconds(int64(NewReset) - int64(OldReset));
                OnCalendarList.Broadcast();
            }
            else QueryCalendar();
        }
    }
    OnSavedInstancesChanged.Broadcast();
    OnRaidLockExtended.Broadcast(Map, Difficulty, bExtended);
}

void FWowPacketHandler::QueryCalendarPending()
{
    OnSendPacket.ExecuteIfBound(WowOpcode::CMSG_CALENDAR_GET_NUM_PENDING, {});
}

void FWowPacketHandler::QueryCalendar()
{
    if (!OnSendPacket.IsBound()) return;
    ++Calendar.OutstandingLists;
    OnSendPacket.Execute(WowOpcode::CMSG_CALENDAR_GET_CALENDAR, {});
}

bool FWowPacketHandler::QueryCalendarEvent(uint64 Event)
{
    TickCalendarAction();
    if (!OnSendPacket.IsBound() || !Event || Calendar.DetailRequest || Calendar.HasPendingAction() ||
        !Calendar.Events.ContainsByPredicate([Event](const auto& Row) { return Row.Id == Event; })) return false;
    Calendar.SelectedLockout = 0;
    Calendar.Details.Reset();
    Calendar.Selected = Event;
    RequestCalendarDetails(Event, false);
    return true;
}

void FWowPacketHandler::RequestCalendarDetails(uint64 Event, bool bRefresh)
{
    if (!OnSendPacket.IsBound() || Calendar.DetailRequest) return;
    Calendar.DetailRequest = Event;
    Calendar.DetailDeadline = FPlatformTime::Seconds() + 15.0;
    Calendar.bRefreshingDetails = bRefresh;
    TArray<uint8> Data;
    Data.Append(reinterpret_cast<const uint8*>(&Event), sizeof(Event));
    OnSendPacket.Execute(WowOpcode::CMSG_CALENDAR_GET_EVENT, Data);
}

bool FWowPacketHandler::CanCreateCalendarEvent() const
{
    const uint64 Player = EntityManager.LocalPlayerGuid;
    return Player && Calendar.SnapshotPlayer == Player && OnSendPacket.IsBound() &&
        !Calendar.HasPendingAction() && !Calendar.DetailRequest && !Calendar.bAwaitingRecoveryList;
}

const FWowCalendarEvent* FWowPacketHandler::CalendarActionEvent(uint64 EventId) const
{
    const uint64 Player = EntityManager.LocalPlayerGuid;
    if (!Player || Calendar.SnapshotPlayer != Player || Calendar.bAwaitingRecoveryList) return nullptr;
    const bool bUseSelection = EventId == 0;
    if (bUseSelection) EventId = Calendar.Selected;
    if (!EventId) return nullptr;
    const auto* Event = Calendar.Events.FindByPredicate([EventId](const auto& Row) { return Row.Id == EventId; });
    if (!Event || (Event->Flags & GuildCalendarFlags) || !HasSelfInvite(*Event, Player)) return nullptr;
    if (!bUseSelection) return Event;
    const auto* Detail = Calendar.Details ? &*Calendar.Details : nullptr;
    if (!Detail || Detail->Id != EventId || Detail->Creator != Event->Creator ||
        Detail->Start != Event->Start || Detail->Flags != Event->Flags || Detail->Title != Event->Title ||
        Detail->Type != Event->Type || Detail->Dungeon != Event->Dungeon || !HasSelfInvite(*Detail, Player) ||
        Detail->Invitation->Id != Event->Invitation->Id ||
        Detail->Invitation->Rank != Event->Invitation->Rank ||
        Detail->Invitation->Status != Event->Invitation->Status) return nullptr;
    return Detail;
}

bool FWowPacketHandler::CanManageCalendarEvent(uint64 EventId) const
{
    const auto* Event = CalendarActionEvent(EventId);
    return Event && Event->Creator == EntityManager.LocalPlayerGuid && Event->Invitation->Rank == OwnerRank;
}

bool FWowPacketHandler::CanRsvpCalendarEvent(uint64 EventId) const
{
    const auto* Event = CalendarActionEvent(EventId);
    return Event && Event->Creator != EntityManager.LocalPlayerGuid && Event->Invitation->Rank == MemberRank &&
        !(Event->Flags & InvitesLocked);
}

bool FWowPacketHandler::SendCalendarAction(uint32 Opcode, FWowCalendarAction Action, const TArray<uint8>& Data)
{
    if (!CanCreateCalendarEvent()) return false;
    Action.Player = EntityManager.LocalPlayerGuid;
    Action.Deadline = FPlatformTime::Seconds() + 15.0;
    Calendar.Action = MoveTemp(Action);
    OnSendPacket.Execute(Opcode, Data);
    OnCalendarActionPending.Broadcast();
    return true;
}

bool FWowPacketHandler::IsCalendarAction(EWowCalendarAction Kind, uint64 Event) const
{
    return Calendar.Action && Calendar.Action->Kind == Kind && Calendar.Action->Event == Event &&
        Calendar.Action->Player == EntityManager.LocalPlayerGuid && FPlatformTime::Seconds() < Calendar.Action->Deadline;
}

void FWowPacketHandler::CompleteCalendarAction()
{
    Calendar.Action.Reset();
    OnCalendarActionPending.Broadcast();
}

void FWowPacketHandler::TickCalendarAction()
{
    if (Calendar.DetailRequest && FPlatformTime::Seconds() >= Calendar.DetailDeadline)
        Calendar.DetailRequest = 0;
    if (!Calendar.Action) return;
    if (Calendar.Action->Player != EntityManager.LocalPlayerGuid)
    {
        Calendar = {};
        OnCalendarActionPending.Broadcast();
    }
    else if (FPlatformTime::Seconds() >= Calendar.Action->Deadline)
    {
        const bool bCloseEdit = Calendar.Action->Kind == EWowCalendarAction::Update &&
            Calendar.Selected == Calendar.Action->Event;
        if (bCloseEdit)
        {
            Calendar.Selected = 0;
            Calendar.Details.Reset();
        }
        Calendar.bAwaitingRecoveryList = true;
        Calendar.RecoveryRepliesToSkip = Calendar.OutstandingLists;
        CompleteCalendarAction();
        if (bCloseEdit) OnCalendarEventClosed.Broadcast();
        QueryCalendar();
        OnCalendarCommandError.Broadcast(8, FString());
    }
}

bool FWowPacketHandler::CreateCalendarEvent(const FString& Title, const FString& Description, FDateTime Start, uint8 Type)
{
    TickCalendarAction();
    if (!CanCreateCalendarEvent() || Title.TrimStartAndEnd().IsEmpty() || Type > 4 ||
        Start.GetYear() < 2000 || Start.GetYear() > 2031 || Start.GetDate() < CalendarToday()) return false;
    const FDateTime Minute(Start.GetYear(), Start.GetMonth(), Start.GetDay(), Start.GetHour(), Start.GetMinute());
    const uint32 Packed = CalendarPackedTime(Minute);
    TArray<uint8> Data;
    if (!CalendarText(Data, Title, 31) || !CalendarText(Data, Description, 255)) return false;
    Data.Add(Type);
    Data.Add(0); // Non-repeating personal event.
    CalendarWrite(Data, MaxCalendarInvites);
    CalendarWrite(Data, int32(-1));
    CalendarWrite(Data, Packed);
    CalendarWrite(Data, Packed);
    CalendarWrite(Data, uint32(0)); // Personal event flags.
    CalendarWrite(Data, uint32(1));
    CalendarWriteGuid(Data, EntityManager.LocalPlayerGuid);
    Data.Add(InviteAccepted);
    Data.Add(OwnerRank);
    FWowCalendarAction Action{EWowCalendarAction::Create};
    Action.Title = Title;
    Action.Description = Description;
    Action.Start = Minute;
    Action.EventType = Type;
    return SendCalendarAction(WowOpcode::CMSG_CALENDAR_ADD_EVENT, MoveTemp(Action), Data);
}

bool FWowPacketHandler::UpdateCalendarEvent(uint64 EventId, uint64 DetailRevision, const FString& Title,
    const FString& Description, FDateTime Start, uint8 Type, bool bLocked)
{
    TickCalendarAction();
    if (!EventId || Calendar.Selected != EventId || Calendar.DetailRevision != DetailRevision ||
        !CanCreateCalendarEvent() || !CanManageCalendarEvent() || Title.TrimStartAndEnd().IsEmpty() ||
        Type > 4 || Start.GetYear() < 2000 || Start.GetYear() > 2031 || Start.GetDate() < CalendarToday()) return false;
    const auto& Event = *Calendar.Details;
    if (Event.Repeat != 0) return false;
    const FDateTime Minute(Start.GetYear(), Start.GetMonth(), Start.GetDay(), Start.GetHour(), Start.GetMinute());
    const uint32 Flags = bLocked ? Event.Flags | InvitesLocked : Event.Flags & ~InvitesLocked;
    if (Event.Title == Title && Event.Description == Description && Event.Start == Minute &&
        Event.Type == Type && Event.Flags == Flags) return false;
    const uint32 Packed = CalendarPackedTime(Minute);
    const uint32 Secondary = Event.TimeZoneTime && *Event.TimeZoneTime != Event.Start
        ? CalendarPackedTime(*Event.TimeZoneTime) : Packed;
    const int32 Dungeon = Type == Event.Type ? Event.Dungeon : -1;
    TArray<uint8> Data;
    CalendarWrite(Data, Event.Id);
    CalendarWrite(Data, Event.Invitation->Id);
    if (!CalendarText(Data, Title, 31) || !CalendarText(Data, Description, 255)) return false;
    Data.Add(Type);
    Data.Add(0);
    CalendarWrite(Data, MaxCalendarInvites);
    CalendarWrite(Data, Dungeon);
    CalendarWrite(Data, Packed);
    CalendarWrite(Data, Secondary);
    CalendarWrite(Data, Flags);
    FWowCalendarAction Action{EWowCalendarAction::Update};
    Action.Event = Event.Id;
    Action.Invite = Event.Invitation->Id;
    Action.Start = Minute;
    Action.PreviousStart = Event.Start;
    Action.EventType = Type;
    Action.Flags = Flags;
    Action.Dungeon = Dungeon;
    Action.Title = Title;
    Action.Description = Description;
    return SendCalendarAction(WowOpcode::CMSG_CALENDAR_UPDATE_EVENT, MoveTemp(Action), Data);
}

bool FWowPacketHandler::InviteToCalendarEvent(const FString& Name)
{
    TickCalendarAction();
    if (!CanManageCalendarEvent()) return false;
    const auto& Event = *Calendar.Details;
    if ((Event.Flags & InvitesLocked) || Event.Guests.Num() >= int32(MaxCalendarInvites)) return false;
    const FString Target = Name.TrimStartAndEnd();
    if (Target.IsEmpty() || Target.Len() > 12) return false;
    for (TCHAR Character : Target)
        if (FChar::IsWhitespace(Character) || Character < 0x20 || Character == 0x7f) return false;
    for (const auto& Guest : Event.Guests)
    {
        // Waiting for the existing names avoids sending a duplicate, including the owner.
        const auto* ExistingName = PlayerNameCache.Find(Guest.Guid);
        if (!ExistingName || ExistingName->Equals(Target, ESearchCase::IgnoreCase)) return false;
    }
    TArray<uint8> Data;
    CalendarWrite(Data, Event.Id);
    CalendarWrite(Data, Event.Invitation->Id);
    if (!CalendarText(Data, Target, 48)) return false;
    Data.Add(0); // Invite an existing event.
    Data.Add(0); // Personal event.
    FWowCalendarAction Action{EWowCalendarAction::Invite};
    Action.Event = Event.Id;
    Action.TargetName = Target;
    return SendCalendarAction(WowOpcode::CMSG_CALENDAR_EVENT_INVITE, MoveTemp(Action), Data);
}

bool FWowPacketHandler::RsvpCalendarEvent(uint8 Status, uint64 EventId)
{
    TickCalendarAction();
    if (!(Status == InviteAccepted || Status == InviteTentative || Status == InviteDeclined) ||
        !CanRsvpCalendarEvent(EventId)) return false;
    const auto& Event = *CalendarActionEvent(EventId);
    if (Event.Invitation->Status == Status) return false;
    TArray<uint8> Data;
    CalendarWrite(Data, Event.Id);
    CalendarWrite(Data, Event.Invitation->Id);
    CalendarWrite(Data, uint32(Status));
    FWowCalendarAction Action{EWowCalendarAction::Rsvp};
    Action.Event = Event.Id;
    Action.Invite = Event.Invitation->Id;
    Action.Status = Status;
    return SendCalendarAction(WowOpcode::CMSG_CALENDAR_EVENT_RSVP, MoveTemp(Action), Data);
}

bool FWowPacketHandler::RemoveCalendarInvite(uint64 GuestGuid)
{
    TickCalendarAction();
    if (!CanManageCalendarEvent() || !GuestGuid || GuestGuid == EntityManager.LocalPlayerGuid) return false;
    const auto& Event = *Calendar.Details;
    const auto* Guest = Event.Guests.FindByPredicate([GuestGuid](const auto& Row) { return Row.Guid == GuestGuid; });
    if (!Guest || !Guest->Id || Guest->Id == Event.Invitation->Id || Guest->Rank == OwnerRank) return false;
    const auto Data = CalendarInviteRemoval(GuestGuid, Guest->Id, Event.Invitation->Id, Event.Id);
    FWowCalendarAction Action{EWowCalendarAction::RemoveInvite};
    Action.Event = Event.Id;
    Action.Guest = GuestGuid;
    Action.Invite = Guest->Id;
    return SendCalendarAction(WowOpcode::CMSG_CALENDAR_EVENT_REMOVE_INVITE, MoveTemp(Action), Data);
}

bool FWowPacketHandler::RemoveCalendarEvent(uint64 EventId)
{
    TickCalendarAction();
    const auto* Event = CalendarActionEvent(EventId);
    if (!Event) return false;
    const auto& Invite = *Event->Invitation;
    const uint64 Player = EntityManager.LocalPlayerGuid;
    if (Event->Creator != Player)
    {
        if (!EventId || !Event->Creator || Invite.Rank != MemberRank || Invite.Type != 0) return false;
        // The stock month-menu action clears the actor-invite field for self-removal.
        const auto Data = CalendarInviteRemoval(Player, Invite.Id, 0, Event->Id);
        FWowCalendarAction Action{EWowCalendarAction::RemoveInvite};
        Action.Event = Event->Id;
        Action.Guest = Player;
        Action.Invite = Invite.Id;
        return SendCalendarAction(WowOpcode::CMSG_CALENDAR_EVENT_REMOVE_INVITE, MoveTemp(Action), Data);
    }
    if (Invite.Rank != OwnerRank) return false;
    TArray<uint8> Data;
    CalendarWrite(Data, Event->Id);
    CalendarWrite(Data, Invite.Id);
    CalendarWrite(Data, Event->Flags);
    FWowCalendarAction Action{EWowCalendarAction::RemoveEvent};
    Action.Event = Event->Id;
    Action.Start = Event->Start;
    return SendCalendarAction(WowOpcode::CMSG_CALENDAR_REMOVE_EVENT, MoveTemp(Action), Data);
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
    if (Calendar.OutstandingLists) --Calendar.OutstandingLists;
    if (Calendar.RecoveryRepliesToSkip)
    {
        --Calendar.RecoveryRepliesToSkip;
        // An older request may have produced no packet. Replenish the
        // discarded slot with a request issued after the mutation timeout.
        QueryCalendar();
        return;
    }

    // Parse into temporary data. A partial response must not erase the last good month.
    if (!R.CanRead(4)) return;
    const uint32 NumInvites = R.ReadU32();
    if (NumInvites > uint32(R.Remaining() / 20)) return;
    TMap<uint64, FWowCalendarInvite> Invitations;
    TSet<uint64> AmbiguousMemberships;
    uint32 Pending = 0;
    for (uint32 I = 0; I < NumInvites; ++I)
    {
        if (!R.CanRead(19)) return;
        const uint64 EventId = R.ReadU64();
        if (!EventId) return;
        if (Invitations.Contains(EventId)) AmbiguousMemberships.Add(EventId);
        auto& Invite = Invitations.FindOrAdd(EventId);
        Invite.Id = R.ReadU64();
        Invite.Status = R.ReadU8();
        Invite.Rank = R.ReadU8();
        Invite.Type = R.ReadU8();
        uint64 Creator;
        if (!CalendarGuid(R, Creator)) return;
        // GetCalendar lists only invitations belonging to this session's character.
        Invite.Guid = EntityManager.LocalPlayerGuid;
        if (Invite.IsPending()) ++Pending;
    }
    if (!R.CanRead(4)) return;
    const uint32 NumEvents = R.ReadU32();
    if (NumEvents > uint32(R.Remaining() / 26)) return;
    TArray<FWowCalendarEvent> Events;
    TSet<uint64> EventIds;
    for (uint32 I = 0; I < NumEvents; ++I)
    {
        if (!R.CanRead(8)) return;
        auto& Event = Events.Emplace_GetRef();
        Event.Id = R.ReadU64();
        if (!Event.Id || EventIds.Contains(Event.Id) || !CalendarString(R, Event.Title) || !R.CanRead(16)) return;
        EventIds.Add(Event.Id);
        Event.Type = R.ReadU32();
        const auto Start = CalendarStamp(R.ReadU32());
        if (!Start) return;
        Event.Start = *Start;
        Event.Flags = R.ReadU32();
        Event.Dungeon = int32(R.ReadU32());
        if (!CalendarGuid(R, Event.Creator)) return;
        if (const auto* Invite = Invitations.Find(Event.Id)) Event.Invitation = *Invite;
        Event.bAmbiguousMembership = AmbiguousMemberships.Contains(Event.Id);
    }
    // The list includes this character's instance locks. Weekly reset dates
    // are a separate section of the packet.
    if (!R.CanRead(8)) return;
    const uint32 UnixTime = R.ReadU32();
    const auto RealmTime = CalendarStamp(R.ReadU32());
    if (!R.CanRead(4)) return;
    const uint32 NumLocks = R.ReadU32();
    if (NumLocks > uint32(R.Remaining() / 20) || (NumLocks && !RealmTime)) return;
    TArray<FWowCalendarLockout> Lockouts;
    for (uint32 Index = 0; Index < NumLocks; ++Index)
    {
        const uint32 Map = R.ReadU32();
        const uint32 Difficulty = R.ReadU32();
        const uint32 Reset = R.ReadU32();
        const uint64 Id = R.ReadU64();
        if (Difficulty > 3 || !Id) return;
        if (Reset)
            Lockouts.Add({Map, Difficulty, Id, *RealmTime + FTimespan::FromSeconds(double(Reset) + UnixTime % 60)});
    }
    if (!R.CanRead(4)) return;
    R.Skip(4);
    TMap<uint32, FWowHolidayOverride> HolidayOverrides;
    if (!SkipRecords(R, 12) || !ReadHolidayOverrides(R, HolidayOverrides) || R.Remaining()) return;

    // In 12340 only a nonempty holiday section replaces the overrides.
    if (!HolidayOverrides.IsEmpty())
    {
        Calendar.HolidayOverrides = MoveTemp(HolidayOverrides);
        Calendar.HolidayRevision = ++CalendarHolidaySerial;
    }
    else if (Calendar.SnapshotPlayer != EntityManager.LocalPlayerGuid)
    {
        Calendar.HolidayOverrides.Reset();
        Calendar.HolidayRevision = 0;
    }
    Events.StableSort([](const auto& A, const auto& B) { return A.Start < B.Start; });
    Calendar.Events = MoveTemp(Events);
    Calendar.Lockouts = MoveTemp(Lockouts);
    Calendar.SnapshotPlayer = EntityManager.LocalPlayerGuid;
    Calendar.bAwaitingRecoveryList = false;
    const bool bEventClosed = Calendar.Selected && !FindCalendarEvent(Calendar, Calendar.Selected);
    const bool bLockoutClosed = Calendar.SelectedLockout && !Calendar.Lockouts.ContainsByPredicate([this](const auto& Lockout)
        { return Lockout.Id == Calendar.SelectedLockout; });
    if (bEventClosed)
    {
        Calendar.Selected = 0;
        Calendar.Details.Reset();
    }
    if (bLockoutClosed) Calendar.SelectedLockout = 0;
    const bool bPendingChanged = Calendar.Pending != Pending;
    Calendar.Pending = Pending;
    for (const auto& Event : Calendar.Events) QueryCalendarName(Event.Creator, false);
    OnCalendarList.Broadcast();
    if (bPendingChanged) OnCalendarPending.Broadcast();
    if (bEventClosed || bLockoutClosed) OnCalendarEventClosed.Broadcast();
}

void FWowPacketHandler::HandleCalendarEvent(FPacketReader& R)
{
    FWowCalendarEvent Event;
    if (!R.CanRead(1)) return;
    const uint8 SendType = R.ReadU8();
    const bool bCreated = SendType == 1;
    if ((bCreated ? !IsCalendarAction(EWowCalendarAction::Create) : SendType != 0) ||
        !CalendarGuid(R, Event.Creator) || !R.CanRead(8)) return;
    Event.Id = R.ReadU64();
    const bool bRefresh = !bCreated && Calendar.bRefreshingDetails && Event.Id == Calendar.DetailRequest;
    if (!bCreated && !bRefresh && Event.Id != Calendar.Selected && Event.Id == Calendar.DetailRequest)
        Calendar.DetailRequest = 0;
    if (!Event.Id || (!bCreated && !bRefresh && Event.Id != Calendar.Selected) ||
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
    TSet<uint64> GuestIds;
    TSet<uint64> InviteIds;
    for (uint32 I = 0; I < Count; ++I)
    {
        auto& Invite = Event.Guests.Emplace_GetRef();
        if (!CalendarGuid(R, Invite.Guid) || !R.CanRead(16)) return;
        Invite.Level = R.ReadU8();
        Invite.Status = R.ReadU8();
        Invite.Rank = R.ReadU8();
        Invite.Type = R.ReadU8();
        Invite.Id = R.ReadU64();
        if (Invite.Status > InviteRemoved || Invite.Rank > OwnerRank) return;
        if ((Invite.Guid && GuestIds.Contains(Invite.Guid)) || (Invite.Id && InviteIds.Contains(Invite.Id)))
            Event.bAmbiguousMembership = true;
        if (Invite.Guid) GuestIds.Add(Invite.Guid);
        if (Invite.Id) InviteIds.Add(Invite.Id);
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
    if (!bCreated && Calendar.DetailRequest == Event.Id) Calendar.DetailRequest = 0;
    if (bRefresh)
    {
        const auto* Summary = FindCalendarEvent(Calendar, Event.Id);
        if (!Summary || Summary->Creator != Event.Creator || Summary->Start != Event.Start ||
            Summary->Flags != Event.Flags) return;
        const bool bMatches = IsCalendarAction(EWowCalendarAction::Invite, Event.Id) &&
            HasSelfInvite(Event, EntityManager.LocalPlayerGuid) &&
            HasSelfInvite(*Summary, EntityManager.LocalPlayerGuid) &&
            Event.Invitation->Id == Summary->Invitation->Id &&
            Event.Guests.ContainsByPredicate([this](const auto& Guest)
                { return Guest.Guid == Calendar.Action->Guest && Guest.Id == Calendar.Action->Invite; });
        const bool bVisible = Calendar.Selected == Event.Id && Calendar.Details.IsSet();
        if (bVisible)
        {
            Event.InviteSort = Calendar.Details->InviteSort;
            Event.bReverseInviteSort = Calendar.Details->bReverseInviteSort;
            Calendar.Details = MoveTemp(Event);
            for (const auto& Guest : Calendar.Details->Guests) QueryCalendarName(Guest.Guid, true);
        }
        if (bMatches) CompleteCalendarAction();
        if (bVisible) OnCalendarInvitesChanged.Broadcast();
        return;
    }
    if (bCreated)
    {
        const uint64 Player = EntityManager.LocalPlayerGuid;
        const auto& Action = *Calendar.Action;
        if (Event.Creator != Player || !HasSelfInvite(Event, Player) || Event.Invitation->Rank != OwnerRank ||
            Event.Invitation->Status != InviteAccepted || Event.Flags != 0 || Event.Start != Action.Start ||
            Event.Title != Action.Title || Event.Description != Action.Description || Event.Type != Action.EventType)
            return;
        Calendar.Selected = Event.Id;
        if (auto* Summary = FindCalendarEvent(Calendar, Event.Id)) *Summary = Event;
        else Calendar.Events.Add(Event);
        Calendar.Events.StableSort([](const auto& A, const auto& B) { return A.Start < B.Start; });
    }
    Calendar.Details = MoveTemp(Event);
    ++Calendar.DetailRevision;
    QueryCalendarName(Calendar.Details->Creator, false);
    for (const auto& Guest : Calendar.Details->Guests) QueryCalendarName(Guest.Guid, true);
    if (!bCreated)
    {
        OnCalendarEvent.Broadcast();
        return;
    }
    CompleteCalendarAction();
    OnCalendarList.Broadcast();
    OnCalendarEventCreated.Broadcast();
    QueryCalendar();
}

void FWowPacketHandler::HandleCalendarEventUpdated(FPacketReader& R)
{
    FWowCalendarEvent Update;
    if (Calendar.SnapshotPlayer != EntityManager.LocalPlayerGuid || !R.CanRead(26)) return;
    const uint8 PendingMarker = R.ReadU8();
    if (PendingMarker > 1) return;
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
    const uint64 Player = EntityManager.LocalPlayerGuid;
    const bool bMatches = IsCalendarAction(EWowCalendarAction::Update, Update.Id) &&
        Event->Creator == Player && HasSelfInvite(*Event, Player) && Event->Invitation->Rank == OwnerRank &&
        Event->Invitation->Id == Calendar.Action->Invite && *OldStart == Calendar.Action->PreviousStart &&
        Update.Start == Calendar.Action->Start && Update.Title == Calendar.Action->Title &&
        Update.Description == Calendar.Action->Description && Update.Type == Calendar.Action->EventType &&
        Update.Flags == Calendar.Action->Flags && Update.Dungeon == Calendar.Action->Dungeon &&
        Update.Repeat == 0 && Update.MaxInvites == MaxCalendarInvites;
    const auto Apply = [&Update](FWowCalendarEvent& Row)
    {
        if (Update.TimeZoneTime) Row.TimeZoneTime = Update.TimeZoneTime;
        else if (!(Row.Flags & GuildCalendarFlags) && Row.TimeZoneTime && *Row.TimeZoneTime == Row.Start)
            Row.TimeZoneTime = Update.Start;
        Row.Start = Update.Start;
        Row.Flags = Update.Flags;
        Row.Type = Update.Type;
        Row.Dungeon = Update.Dungeon;
        Row.Title = Update.Title;
        Row.Description = Update.Description;
        Row.Repeat = Update.Repeat;
        Row.MaxInvites = Update.MaxInvites;
    };
    Apply(*Event);
    Calendar.Events.StableSort([](const auto& A, const auto& B) { return A.Start < B.Start; });
    const bool bDetailUpdated = Calendar.Selected == Update.Id && Calendar.Details &&
        Calendar.Details->Id == Update.Id && Calendar.Details->Start == *OldStart;
    if (bDetailUpdated)
    {
        Apply(*Calendar.Details);
        ++Calendar.DetailRevision;
    }
    if (bMatches) CompleteCalendarAction();
    OnCalendarList.Broadcast();
    if (bDetailUpdated) OnCalendarEventUpdated.Broadcast();
}

void FWowPacketHandler::HandleCalendarInvite(FPacketReader& R)
{
    FWowCalendarInvite Guest;
    if (!CalendarGuid(R, Guest.Guid) || !Guest.Guid || !R.CanRead(20)) return;
    const uint64 EventId = R.ReadU64();
    Guest.Id = R.ReadU64();
    Guest.Level = R.ReadU8();
    Guest.Status = R.ReadU8();
    const uint8 HasResponse = R.ReadU8();
    if (!EventId || !Guest.Id || Guest.Status >= InviteRemoved || HasResponse > 1 ||
        R.Remaining() != (HasResponse ? 5 : 1)) return;
    if (HasResponse)
    {
        Guest.ResponseTime = CalendarStamp(R.ReadU32());
        if (!Guest.ResponseTime) return;
    }
    const uint8 IsInvitation = R.ReadU8();
    if (IsInvitation > 1 || Calendar.SnapshotPlayer != EntityManager.LocalPlayerGuid) return;
    auto* Event = FindCalendarEvent(Calendar, EventId);
    if (!Event || (Event->Flags & GuildCalendarFlags)) return;
    const auto* Detail = FindCalendarDetail(Calendar, EventId);
    if (Detail && Detail->Guests.ContainsByPredicate([&Guest](const auto& Row)
        { return Row.Guid == Guest.Guid || Row.Id == Guest.Id; })) return;
    if (IsCalendarAction(EWowCalendarAction::Invite, EventId))
    {
        const auto* ActualName = PlayerNameCache.Find(Guest.Guid);
        if (Calendar.DetailRequest || !IsInvitation || Guest.Guid == EntityManager.LocalPlayerGuid || Guest.Status != 0 ||
            (ActualName && !ActualName->Equals(Calendar.Action->TargetName, ESearchCase::IgnoreCase))) return;
        Calendar.Action->Guest = Guest.Guid;
        Calendar.Action->Invite = Guest.Id;
        RequestCalendarDetails(EventId, true);
    }
    else if (!Calendar.HasPendingAction() && Detail)
        RequestCalendarDetails(EventId, true);
}

void FWowPacketHandler::HandleCalendarInviteRemoved(FPacketReader& R)
{
    uint64 Guest;
    if (!CalendarGuid(R, Guest) || !Guest || R.Remaining() != 13) return;
    const uint64 EventId = R.ReadU64();
    const uint32 Flags = R.ReadU32();
    if (R.ReadU8() > 1 || Calendar.SnapshotPlayer != EntityManager.LocalPlayerGuid) return;
    const auto* Event = FindCalendarEvent(Calendar, EventId);
    if (!Event || Event->Flags != Flags) return;
    if (Guest == EntityManager.LocalPlayerGuid)
    {
        if (Event->Creator != Guest && HasSelfInvite(*Event, Guest)) RemoveCalendarFromSnapshot(EventId);
        return;
    }
    auto* Detail = FindCalendarDetail(Calendar, EventId);
    const bool bMatches = IsCalendarAction(EWowCalendarAction::RemoveInvite, EventId) &&
        Calendar.Action->Guest == Guest;
    if (Detail)
    {
        const auto* Existing = Detail->Guests.FindByPredicate([Guest](const auto& Row) { return Row.Guid == Guest; });
        if (!Existing || (bMatches && Calendar.Action->Invite != Existing->Id)) return;
        Detail->Guests.RemoveAll([Guest](const auto& Row) { return Row.Guid == Guest; });
    }
    if (bMatches) CompleteCalendarAction();
    if (Detail) OnCalendarInvitesChanged.Broadcast();
}

void FWowPacketHandler::HandleCalendarStatus(FPacketReader& R)
{
    uint64 Guest;
    if (!CalendarGuid(R, Guest) || !Guest || R.Remaining() != 22) return;
    const uint64 EventId = R.ReadU64();
    const auto Start = CalendarStamp(R.ReadU32());
    const uint32 Flags = R.ReadU32();
    const uint8 Status = R.ReadU8();
    const uint8 Rank = R.ReadU8();
    const auto Response = CalendarStamp(R.ReadU32());
    if (!Start || !Response || Status > InviteRemoved || Rank > OwnerRank ||
        Calendar.SnapshotPlayer != EntityManager.LocalPlayerGuid) return;
    auto* Event = FindCalendarEvent(Calendar, EventId);
    if (!Event || Event->Start != *Start || Event->Flags != Flags) return;
    auto* Detail = FindCalendarDetail(Calendar, EventId);
    const bool bSelf = Guest == EntityManager.LocalPlayerGuid;
    if (bSelf && !HasSelfInvite(*Event, Guest)) return;
    auto Apply = [Status, Rank, &Response](FWowCalendarInvite& Invite)
    {
        if (Invite.ResponseTime && *Invite.ResponseTime > *Response) return false;
        Invite.Status = Status;
        Invite.Rank = Rank;
        Invite.ResponseTime = Response;
        return true;
    };
    bool bDetailChanged = false;
    if (Detail)
    {
        if (auto* Row = Detail->Guests.FindByPredicate([Guest](const auto& Invite) { return Invite.Guid == Guest; }))
        {
            if (bSelf && Row->Id != Event->Invitation->Id) return;
            bDetailChanged = Apply(*Row);
            if (bSelf && bDetailChanged) Detail->Invitation = *Row;
        }
    }
    if (bSelf && Apply(*Event->Invitation))
    {
        const bool bMatches = IsCalendarAction(EWowCalendarAction::Rsvp, EventId) && Calendar.Action->Status == Status &&
            Calendar.Action->Invite == Event->Invitation->Id;
        if (bMatches) CompleteCalendarAction();
        OnCalendarList.Broadcast();
        if (!bMatches) QueryCalendarPending();
    }
    if (bDetailChanged) OnCalendarInvitesChanged.Broadcast();
}

void FWowPacketHandler::HandleCalendarCommandResult(FPacketReader& R)
{
    if (!R.CanRead(10)) return;
    R.ReadU32(); // The server does not include an event or command correlation ID.
    R.ReadU8();
    FString Param;
    if (!CalendarString(R, Param) || R.Remaining() != 4) return;
    const uint32 Result = R.ReadU32();
    if (!Result || Result > MAX_uint8) return;
    if (Calendar.DetailRequest)
    {
        Calendar.DetailRequest = 0;
        if (Calendar.Action && Calendar.Action->Kind == EWowCalendarAction::Invite &&
            Calendar.Action->Player == EntityManager.LocalPlayerGuid) CompleteCalendarAction();
        OnCalendarCommandError.Broadcast(uint8(Result), Param);
        return;
    }
    if (!Calendar.Action ||
        Calendar.Action->Player != EntityManager.LocalPlayerGuid ||
        FPlatformTime::Seconds() >= Calendar.Action->Deadline) return;
    if (Calendar.Action->Kind == EWowCalendarAction::Update && Result == 6) // CALENDAR_ERROR_EVENT_INVALID
    {
        const uint64 Event = Calendar.Action->Event;
        Calendar.bAwaitingRecoveryList = true;
        Calendar.RecoveryRepliesToSkip = Calendar.OutstandingLists;
        RemoveCalendarFromSnapshot(Event, true);
    }
    else CompleteCalendarAction();
    OnCalendarCommandError.Broadcast(uint8(Result), Param);
}

void FWowPacketHandler::HandleCalendarInviteAlert(FPacketReader& R)
{
    if (!R.CanRead(8)) return;
    const uint64 Event = R.ReadU64();
    FString Title;
    if (!Event || !CalendarString(R, Title) || !R.CanRead(28)) return;
    const auto Start = CalendarStamp(R.ReadU32());
    R.ReadU32(); // Flags.
    const uint32 Type = R.ReadU32();
    R.ReadU32(); // Dungeon.
    const uint64 Invite = R.ReadU64();
    const uint8 Status = R.ReadU8();
    const uint8 Rank = R.ReadU8();
    uint64 Creator, Sender;
    if (!Start || Type > 4 || Status > InviteRemoved || Rank > OwnerRank ||
        !CalendarGuid(R, Creator) || !Creator || !CalendarGuid(R, Sender) || R.Remaining()) return;
    // The full calendar response identifies the recipient and confirms persisted membership.
    if (Invite && EntityManager.LocalPlayerGuid) QueryCalendar();
}

void FWowPacketHandler::RemoveCalendarFromSnapshot(uint64 EventId, bool bCompleteAction)
{
    const uint64 Player = EntityManager.LocalPlayerGuid;
    const auto* Event = FindCalendarEvent(Calendar, EventId);
    const bool bSelfRemoval = Event && Event->Creator != Player && HasSelfInvite(*Event, Player) &&
        IsCalendarAction(EWowCalendarAction::RemoveInvite, EventId) &&
        Calendar.Action->Guest == Player && Calendar.Action->Invite == Event->Invitation->Id;
    Calendar.Events.RemoveAll([EventId](const auto& Event) { return Event.Id == EventId; });
    const bool bClosed = Calendar.Selected == EventId;
    if (bClosed)
    {
        Calendar.Selected = 0;
        Calendar.Details.Reset();
    }
    if (bCompleteAction || bSelfRemoval) CompleteCalendarAction();
    OnCalendarList.Broadcast();
    if (bClosed) OnCalendarEventClosed.Broadcast();
    QueryCalendar();
}

void FWowPacketHandler::HandleCalendarInviteRemovedAlert(FPacketReader& R)
{
    if (R.Remaining() != 17) return;
    const uint64 EventId = R.ReadU64();
    const auto Start = CalendarStamp(R.ReadU32());
    const uint32 Flags = R.ReadU32();
    if (R.ReadU8() != InviteRemoved || !Start || Calendar.SnapshotPlayer != EntityManager.LocalPlayerGuid) return;
    const auto* Event = FindCalendarEvent(Calendar, EventId);
    if (Event && Event->Start == *Start && Event->Flags == Flags &&
        Event->Creator != EntityManager.LocalPlayerGuid && HasSelfInvite(*Event, EntityManager.LocalPlayerGuid))
        RemoveCalendarFromSnapshot(EventId);
}

void FWowPacketHandler::HandleCalendarRemovedAlert(FPacketReader& R)
{
    if (R.Remaining() != 13 || R.ReadU8() > 1) return;
    const uint64 EventId = R.ReadU64();
    const auto Start = CalendarStamp(R.ReadU32());
    if (!Start || Calendar.SnapshotPlayer != EntityManager.LocalPlayerGuid) return;
    const auto* Event = FindCalendarEvent(Calendar, EventId);
    if (!Event || Event->Start != *Start) return;
    const bool bMatches = IsCalendarAction(EWowCalendarAction::RemoveEvent, EventId) && Calendar.Action->Start == *Start;
    RemoveCalendarFromSnapshot(EventId, bMatches);
}

void FWowPacketHandler::HandleCalendarClearPending(FPacketReader& R)
{
    if (!R.Remaining() && EntityManager.LocalPlayerGuid) QueryCalendarPending();
}
