#pragma once

#include "CoreMinimal.h"

class FDbcParser;

// A realm's complete override for one local Holidays.dbc row (SMSG_CALENDAR_SEND_CALENDAR).
struct FWowHolidayOverride
{
    static constexpr int32 DateCount = 26;
    static constexpr int32 StageCount = 10;

    uint32 Id = 0;
    uint32 Region = 0;
    uint32 Looping = 0;
    int32 Priority = 0;
    int32 FilterType = -1;
    uint32 Dates[DateCount] = {};
    uint32 Duration[StageCount] = {};
    uint32 Flags[StageCount] = {};
    FString Texture;
};

struct FWowHolidayOccurrence
{
    uint32 Id = 0;
    int32 Stage = 0;
    int32 Priority = 0;
    int32 FilterType = -1;
    FDateTime Start;
    FDateTime End;
    FString Name;
    FString Description;
    FString Texture;
};

class WOWDATA_API FWowHolidayDbc
{
public:
    bool Load(const FDbcParser& Holidays, const FDbcParser& Names, const FDbcParser& Descriptions);

    // Both the query and returned intervals have exclusive ends. Returned intervals are unclipped.
    // Region is one-based (1 = US), and FactionMask uses 1 for Alliance and 2 for Horde.
    // TimezoneMinutes is the signed time adjustment for holidays flagged for conversion.
    TArray<FWowHolidayOccurrence> GetOccurrences(const FDateTime& RangeStart, const FDateTime& RangeEnd,
        const FDateTime& CalendarTime, uint8 Region, uint8 FactionMask, int32 TimezoneMinutes,
        const TMap<uint32, FWowHolidayOverride>& Overrides) const;

private:
    struct FHoliday
    {
        FWowHolidayOverride Schedule;
        bool bConvertTime = false;
        FString Name;
        FString Description;
    };

    TArray<FHoliday> Entries;
};
