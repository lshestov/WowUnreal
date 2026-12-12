#pragma once
#include "CoreMinimal.h"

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

    const TCHAR* CalendarType() const
    {
        if (Flags & 0x40) return TEXT("GUILD_ANNOUNCEMENT");
        if (Flags & 0x400) return TEXT("GUILD_EVENT");
        return TEXT("PLAYER");
    }
};

struct WOWNETWORK_API FWowCalendar
{
    uint32 Pending = 0;
    TArray<FWowCalendarEvent> Events;
    TOptional<FDateTime> DisplayMonth;
    TOptional<FWowCalendarEvent> Details;
    uint64 Selected = 0;
    TMap<uint64, double> NameQueryAfter;
    FDateTime Month(const FDateTime& Today, int32 Offset = 0) const;
    const FWowCalendarEvent* Find(const FDateTime& MonthStart, int32 Day, int32 Index) const;
};
