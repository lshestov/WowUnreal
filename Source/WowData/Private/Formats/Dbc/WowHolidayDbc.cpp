#include "Formats/Dbc/WowHolidayDbc.h"
#include "Formats/DbcParser.h"

namespace
{
constexpr uint32 HolidayFields = 55;
constexpr uint32 StringFields = 18;
constexpr int64 DefaultDurationHours = 24;
constexpr int64 HoursPerWeek = 7 * 24;
// Longer than the calendar's entire packed-date range, including the wildcard year.
constexpr int64 MaxStageHours = 24 * 366 * 32;

TMap<uint32, FString> ReadLocalizedStrings(const FDbcParser& Table)
{
    TMap<uint32, FString> Strings;
    for (uint32 Row = 0; Row < Table.GetRecordCount(); ++Row)
    {
        FString Text;
        for (uint32 Locale = 0; Locale < 16 && Text.IsEmpty(); ++Locale)
            Text = Table.GetString(Row, 1 + Locale);
        if (!Text.IsEmpty()) Strings.Add(Table.GetUInt(Row, 0), MoveTemp(Text));
    }
    return Strings;
}

struct FPackedHolidayDate
{
    explicit FPackedHolidayDate(uint32 Packed)
        : Year((Packed >> 24) & 31), Month((Packed >> 20) & 15), Day((Packed >> 14) & 63),
          Weekday((Packed >> 11) & 7), Hour((Packed >> 6) & 31), Minute(Packed & 63) {}

    bool IsWeekly() const { return Weekday < 7 && Year == 31 && Month == 15 && Day == 63; }
    bool IsValid() const
    {
        return (Month < 12 || Month == 15) && (Day < 31 || Day == 63) &&
            (Hour < 24 || Hour == 31) && (Minute < 60 || Minute == 63);
    }

    int32 Year;
    int32 Month;
    int32 Day;
    int32 Weekday;
    int32 Hour;
    int32 Minute;
};

// Move to the first start whose interval overlaps the range without walking from the old DBC epoch.
void AppendSeries(TArray<FWowHolidayOccurrence>& Out, TSet<int64>& Starts, const FWowHolidayOccurrence& Event,
    FDateTime Start, FTimespan Duration, int64 RepeatHours, FDateTime RangeStart, FDateTime RangeEnd)
{
    const FTimespan Period = FTimespan::FromHours(RepeatHours);
    if (RepeatHours && Start + Duration <= RangeStart)
    {
        const int64 Missed = (RangeStart - Start - Duration).GetTicks() / Period.GetTicks() + 1;
        Start += FTimespan(Missed * Period.GetTicks());
    }
    for (; Start < RangeEnd; Start += Period)
    {
        const FDateTime End = Start + Duration;
        if (End > RangeStart && !Starts.Contains(Start.GetTicks()))
        {
            Starts.Add(Start.GetTicks());
            auto& Slot = Out.Add_GetRef(Event);
            Slot.Start = Start;
            Slot.End = End;
        }
        if (!RepeatHours) break;
    }
}

void AppendDate(TArray<FWowHolidayOccurrence>& Out, TSet<int64>& Starts, const FWowHolidayOccurrence& Event,
    const FPackedHolidayDate& Date, FTimespan Offset, FTimespan Duration, int64 RepeatHours,
    FDateTime RangeStart, FDateTime RangeEnd, FDateTime CalendarTime)
{
    if (!Date.IsValid()) return;
    if (Date.IsWeekly())
    {
        const FDateTime FirstPossible = (RangeStart - Offset - Duration).GetDate();
        const int32 Weekday = (static_cast<int32>(FirstPossible.GetDayOfWeek()) + 1) % 7;
        const int32 Delta = (Date.Weekday - Weekday + 7) % 7;
        const int32 Hour = Date.Hour == 31 ? RangeStart.GetHour() : Date.Hour;
        const int32 Minute = Date.Minute == 63 ? RangeStart.GetMinute() : Date.Minute;
        const FDateTime Seed = FirstPossible + FTimespan(Delta, Hour, Minute, 0);
        AppendSeries(Out, Starts, Event, Seed + Offset, Duration, HoursPerWeek, RangeStart, RangeEnd);
        return;
    }

    const int32 Month = Date.Month == 15 ? CalendarTime.GetMonth() : Date.Month + 1;
    const int32 Day = Date.Day == 63 ? CalendarTime.GetDay() : Date.Day + 1;
    const int32 Hour = Date.Hour == 31 ? CalendarTime.GetHour() : Date.Hour;
    const int32 Minute = Date.Minute == 63 ? CalendarTime.GetMinute() : Date.Minute;
    const bool bAnnual = Date.Year == 31;
    const int32 FirstYear = bAnnual ? (RangeStart - Offset - Duration).GetYear() : 2000 + Date.Year;
    const int32 LastYear = bAnnual ? (RangeEnd - Offset).GetYear() : FirstYear;
    for (int32 Year = FirstYear; Year <= LastYear; ++Year)
    {
        if (FDateTime::Validate(Year, Month, Day, Hour, Minute, 0, 0))
        {
            const FDateTime Seed(Year, Month, Day, Hour, Minute);
            AppendSeries(Out, Starts, Event, Seed + Offset, Duration, RepeatHours, RangeStart, RangeEnd);
        }
    }
}
}

bool FWowHolidayDbc::Load(const FDbcParser& Holidays, const FDbcParser& Names, const FDbcParser& Descriptions)
{
    Entries.Reset();
    if (!Holidays.IsValid() || Holidays.GetFieldCount() != HolidayFields || Holidays.GetRecordSize() != HolidayFields * 4 ||
        !Names.IsValid() || Names.GetFieldCount() != StringFields || Names.GetRecordSize() != StringFields * 4 ||
        !Descriptions.IsValid() || Descriptions.GetFieldCount() != StringFields || Descriptions.GetRecordSize() != StringFields * 4)
        return false;

    const auto NameText = ReadLocalizedStrings(Names);
    const auto DescriptionText = ReadLocalizedStrings(Descriptions);
    Entries.Reserve(Holidays.GetRecordCount());
    for (uint32 Row = 0; Row < Holidays.GetRecordCount(); ++Row)
    {
        const uint32 Id = Holidays.GetUInt(Row, 0);
        const FString* Name = NameText.Find(Holidays.GetUInt(Row, 49));
        if (!Id || !Name) continue;
        auto& Entry = Entries.AddDefaulted_GetRef();
        auto& Schedule = Entry.Schedule;
        Schedule.Id = Id;
        Schedule.Region = Holidays.GetUInt(Row, 37);
        Schedule.Looping = Holidays.GetUInt(Row, 38);
        Schedule.Priority = static_cast<int32>(Holidays.GetUInt(Row, 52));
        Schedule.FilterType = static_cast<int32>(Holidays.GetUInt(Row, 53));
        Schedule.Texture = Holidays.GetString(Row, 51);
        for (int32 I = 0; I < FWowHolidayOverride::DateCount; ++I)
            Schedule.Dates[I] = Holidays.GetUInt(Row, 11 + I);
        for (int32 I = 0; I < FWowHolidayOverride::StageCount; ++I)
        {
            Schedule.Duration[I] = Holidays.GetUInt(Row, 1 + I);
            Schedule.Flags[I] = Holidays.GetUInt(Row, 39 + I);
        }
        Entry.bConvertTime = (Holidays.GetUInt(Row, 54) & 1u) != 0;
        Entry.Name = *Name;
        Entry.Description = DescriptionText.FindRef(Holidays.GetUInt(Row, 50));
    }
    return !Entries.IsEmpty();
}

TArray<FWowHolidayOccurrence> FWowHolidayDbc::GetOccurrences(const FDateTime& RangeStart, const FDateTime& RangeEnd,
    const FDateTime& CalendarTime, uint8 Region, uint8 FactionMask, int32 TimezoneMinutes,
    const TMap<uint32, FWowHolidayOverride>& Overrides) const
{
    TArray<FWowHolidayOccurrence> Result;
    if (RangeEnd <= RangeStart || RangeStart.GetYear() < 1999 || RangeEnd.GetYear() > 2032 ||
        Region == 0 || Region > 32 || !(FactionMask & 3) || TimezoneMinutes < -1440 || TimezoneMinutes > 1440) return Result;

    for (const auto& Entry : Entries)
    {
        const auto* Override = Overrides.Find(Entry.Schedule.Id);
        const auto& Schedule = Override && Override->Id == Entry.Schedule.Id ? *Override : Entry.Schedule;
        if (Schedule.Region && !(Schedule.Region & (1u << (Region - 1)))) continue;
        int64 TotalHours = 0;
        bool bValidDurations = true;
        for (const uint32 Duration : Schedule.Duration)
        {
            if (Duration > MaxStageHours) bValidDurations = false;
            TotalHours += Duration;
        }
        if (!bValidDurations) continue;
        FTimespan Offset = FTimespan::FromMinutes(Entry.bConvertTime ? TimezoneMinutes : 0);
        for (int32 Stage = 0; Stage < FWowHolidayOverride::StageCount; ++Stage)
        {
            const uint32 Hours = Schedule.Duration[Stage];
            const FTimespan Duration = FTimespan::FromHours(Hours ? Hours : DefaultDurationHours);
            if ((Stage == 0 || Hours) && (Schedule.Flags[Stage] & FactionMask & 3))
            {
                int64 RepeatHours = Schedule.Looping ? TotalHours : 0;
                if (Schedule.Looping && !Schedule.Duration[0]) RepeatHours += Stage == 0 ? DefaultDurationHours : 3;
                const FWowHolidayOccurrence Event{Schedule.Id, Stage, Schedule.Priority, Schedule.FilterType, {}, {},
                    Entry.Name, Entry.Description, Schedule.Texture};
                TSet<int64> Starts;
                for (const uint32 Packed : Schedule.Dates)
                    if (Packed) AppendDate(Result, Starts, Event, FPackedHolidayDate(Packed), Offset, Duration, RepeatHours,
                        RangeStart, RangeEnd, CalendarTime);
            }
            // Every earlier phase contributes to the start, even if it is hidden for this faction.
            Offset += Duration;
        }
    }
    Result.Sort([](const FWowHolidayOccurrence& A, const FWowHolidayOccurrence& B)
    {
        if (A.Start != B.Start) return A.Start < B.Start;
        if (A.Priority != B.Priority) return A.Priority > B.Priority;
        if (A.Id != B.Id) return A.Id < B.Id;
        return A.Stage < B.Stage;
    });
    return Result;
}
