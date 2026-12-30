#pragma once
#include "CoreMinimal.h"
#include "Formats/Dbc/WowHolidayDbc.h"

struct FWowCalendarInvite
{
    uint64 Guid = 0, Id = 0;
    uint8 Status = 0, Rank = 0, Level = 0, Type = 0;
    FString Note;
    TOptional<FDateTime> ResponseTime;
    bool IsPending() const { return Status == 0 || Status == 7 || Status == 8; }
};

struct FWowCalendarEvent
{
    uint64 Id = 0, Creator = 0;
    FString Title, Description;
    FDateTime Start;
    TOptional<FDateTime> TimeZoneTime;
    uint32 Flags = 0, Type = 0, MaxInvites = 0;
    int32 Dungeon = -1;
    uint8 Repeat = 0;
    TOptional<FWowCalendarInvite> Invitation;
    TArray<FWowCalendarInvite> Guests;
    FString InviteSort;
    bool bReverseInviteSort = false;
    bool bAmbiguousMembership = false;

    const TCHAR* CalendarType() const
    {
        if (Flags & 0x40) return TEXT("GUILD_ANNOUNCEMENT");
        if (Flags & 0x400) return TEXT("GUILD_EVENT");
        return TEXT("PLAYER");
    }
};

struct FWowCalendarLockout
{
    uint32 Map = 0, Difficulty = 0;
    uint64 Id = 0;
    FDateTime Reset;
};

enum class EWowCalendarAction : uint8
{
    Create, Update, Invite, Rsvp, RemoveInvite, RemoveEvent
};

struct FWowCalendarAction
{
    EWowCalendarAction Kind;
    uint64 Player = 0;
    uint64 Event = 0;
    uint64 Guest = 0;
    uint64 Invite = 0;
    uint8 Status = 0;
    FDateTime Start;
    FDateTime PreviousStart;
    uint8 EventType = 0;
    uint32 Flags = 0;
    int32 Dungeon = -1;
    FString Title;
    FString Description;
    FString TargetName;
    double Deadline = 0;
};

struct WOWNETWORK_API FWowCalendar
{
    uint32 Pending = 0;
    TArray<FWowCalendarEvent> Events;
    TArray<FWowCalendarLockout> Lockouts;
    TMap<uint32, FWowHolidayOverride> HolidayOverrides;
    uint64 HolidayRevision = 0;
    uint64 SelectedLockout = 0;
    TOptional<FDateTime> DisplayMonth;
    TOptional<FWowCalendarEvent> Details;
    uint64 Selected = 0;
    uint64 DetailRevision = 0;
    TMap<uint64, double> NameQueryAfter;
    uint64 SnapshotPlayer = 0;
    uint64 DetailRequest = 0;
    double DetailDeadline = 0;
    bool bRefreshingDetails = false;
    uint32 OutstandingLists = 0;
    uint32 RecoveryRepliesToSkip = 0;
    TOptional<FWowCalendarAction> Action;
    bool bAwaitingRecoveryList = false;
    bool HasPendingAction() const { return Action.IsSet(); }
    FDateTime Month(const FDateTime& Today, int32 Offset = 0) const;
    const FWowCalendarEvent* Find(const FDateTime& MonthStart, int32 Day, int32 Index) const;
    const FWowCalendarLockout* FindLockout(const FDateTime& MonthStart, int32 Day, int32 Index) const;
    int32 CountEventsOn(const FDateTime& Date) const;
};
