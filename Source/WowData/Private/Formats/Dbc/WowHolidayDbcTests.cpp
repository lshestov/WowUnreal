#include "Formats/Dbc/DbcStore.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Mpq/MpqManager.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowHolidayDbcTest, "WowUnreal.Data.Calendar.Holidays",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowHolidayDbcTest::RunTest(const FString&)
{
    FString Path;
    FMpqManager Mpq;
    if (!FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Path) || !Mpq.Initialize(Path))
    {
        AddError(TEXT("Pass -wowdata=<12340 Data directory> to use the original holiday DBC tables"));
        return false;
    }

    auto& Store = FDbcStore::Get();
    if (!Store.IsLoaded()) Store.LoadAll(Mpq);
    const auto& Holidays = Store.Holidays();
    const FDateTime CalendarTime(2026, 12, 30);
    TMap<uint32, FWowHolidayOverride> Overrides;
    const auto Query = [&](FDateTime Start, FDateTime End, uint8 Region = 1, uint8 FactionMask = 1, int32 TimezoneMinutes = 0)
    {
        return Holidays.GetOccurrences(Start, End, CalendarTime, Region, FactionMask, TimezoneMinutes, Overrides);
    };
    const auto Find = [](const TArray<FWowHolidayOccurrence>& Events, uint32 Id)
    {
        return Events.FindByPredicate([Id](const FWowHolidayOccurrence& Event) { return Event.Id == Id; });
    };

    auto Events = Query(FDateTime(2026, 12, 30), FDateTime(2027, 1, 2));
    const auto* Winter = Find(Events, 141);
    if (!TestNotNull(TEXT("Winter Veil is loaded from the original three DBC tables"), Winter)) return false;
    TestTrue(TEXT("The annual wildcard Holiday starts and ends at 06:00 and crosses New Year"),
        Winter->Start == FDateTime(2026, 12, 15, 6) && Winter->End == FDateTime(2027, 1, 2, 6));
    TestTrue(TEXT("Winter Veil has its own English name, story, and base texture"),
        Winter->Name == TEXT("Feast of Winter Veil") && !Winter->Description.IsEmpty() &&
        Winter->Texture == TEXT("Calendar_WinterVeil") && Winter->FilterType == -1);
    const FString WinterDescription = Winter->Description;

    auto& WinterOverride = Overrides.Add(141);
    WinterOverride.Id = 141;
    WinterOverride.Dates[0] = 0x1AB39000; // AC 2026-12-15 00:00
    WinterOverride.Dates[1] = WinterOverride.Dates[0];
    WinterOverride.Duration[0] = 432;
    WinterOverride.Flags[0] = 3;
    WinterOverride.Texture = TEXT("Calendar_OverrideWinter");
    Events = Query(FDateTime(2027, 1, 1), FDateTime(2027, 1, 2));
    Winter = Find(Events, 141);
    TestTrue(TEXT("An override replaces schedule and texture, keeps the DBC story and deduplicates dates"),
        Winter && Winter->Start == FDateTime(2026, 12, 15) && Winter->End == FDateTime(2027, 1, 2) &&
        Winter->Description == WinterDescription && Winter->Texture == TEXT("Calendar_OverrideWinter") &&
        Events.FilterByPredicate([](const auto& Event) { return Event.Id == 141; }).Num() == 1);
    Events = Query(FDateTime(2027, 1, 2), FDateTime(2027, 1, 4));
    TestNull(TEXT("A finish at midnight does not occupy the following day"), Find(Events, 141));
    const auto* Derby = Find(Events, 424);
    const auto* Extravaganza = Find(Events, 301);
    TestTrue(TEXT("Weekly wildcards are evaluated without any override and keep their distinct local metadata"),
        Derby && Extravaganza && Derby->Start == FDateTime(2027, 1, 2, 14) && Derby->End == FDateTime(2027, 1, 2, 15) &&
        Extravaganza->Start == FDateTime(2027, 1, 3, 14) && Extravaganza->End == FDateTime(2027, 1, 3, 16) &&
        Derby->Name == TEXT("Kalu'ak Fishing Derby") && Extravaganza->Name == TEXT("Stranglethorn Fishing Extravaganza") &&
        Derby->FilterType == 0 && Extravaganza->FilterType == 0 && !Derby->Description.IsEmpty() &&
        !Extravaganza->Description.IsEmpty() && Derby->Description != Extravaganza->Description &&
        Derby->Texture == TEXT("Calendar_FishingExtravaganza") && Derby->Texture == Extravaganza->Texture);

    auto& Faire = Overrides.Add(375);
    Faire.Id = 375;
    Faire.FilterType = 1;
    Faire.Dates[0] = 0x1B002800; // AC 2027-01-01 preparation, before the first Sunday in Mulgore
    Faire.Duration[0] = 48;
    Faire.Duration[1] = 168;
    Faire.Flags[1] = 3;
    Faire.Texture = TEXT("Calendar_DarkmoonFaireMulgore");
    Events = Query(FDateTime(2027, 1, 1), FDateTime(2027, 1, 3));
    TestNull(TEXT("The prep phase is invisible"), Find(Events, 375));
    Events = Query(FDateTime(2027, 1, 3), FDateTime(2027, 1, 10), 1, 2);
    const auto* VisibleFaire = Find(Events, 375);
    TestTrue(TEXT("Hidden preparation offsets the visible 7-day stage for both factions"),
        VisibleFaire && VisibleFaire->Stage == 1 && VisibleFaire->FilterType == 1 &&
        VisibleFaire->Start == FDateTime(2027, 1, 3) && VisibleFaire->End == FDateTime(2027, 1, 10) &&
        VisibleFaire->Texture == TEXT("Calendar_DarkmoonFaireMulgore") && !VisibleFaire->Description.IsEmpty());
    Events = Query(FDateTime(2027, 1, 10), FDateTime(2027, 1, 11));
    TestNull(TEXT("The Faire stops occupying days at its exclusive end"), Find(Events, 375));

    Events = Query(FDateTime(2027, 2, 8), FDateTime(2027, 2, 9));
    TestTrue(TEXT("The legacy annual February rows provide no 2027 Love is in the Air date"),
        !Find(Events, 335) && !Find(Events, 423));
    auto& Love = Overrides.Add(423);
    Love.Id = 423;
    Love.Region = 1;
    Love.Dates[0] = 0x1B11C800; // AC 2027-02-08 00:00
    Love.Duration[0] = 336;
    Love.Flags[0] = 1;
    Love.Texture = TEXT("Calendar_LoveInTheAir");
    const FDateTime February(2027, 2, 8);
    Events = Query(February, FDateTime(2027, 2, 9), 1, 1, 90);
    const auto* LocalLove = Find(Events, 423);
    TestTrue(TEXT("A server date gets DBC timezone conversion and does not create its duplicate holiday"),
        LocalLove && LocalLove->Start == FDateTime(2027, 2, 8, 1, 30) && LocalLove->Name == TEXT("Love is in the Air") &&
        !LocalLove->Description.IsEmpty() && !Find(Events, 335));
    TestNull(TEXT("A different region rejects the override"), Find(Query(February, FDateTime(2027, 2, 9), 2), 423));
    TestNull(TEXT("A different faction rejects the override phase"), Find(Query(February, FDateTime(2027, 2, 9), 1, 2), 423));
    Love.Dates[0] = 0x1BE1C800; // Invalid packed month (14, which is not the wildcard).
    TestNull(TEXT("A malformed date has no occurrence"), Find(Query(February, FDateTime(2027, 2, 9)), 423));
    Love.Dates[0] = 0x1B11C800;
    Love.Duration[0] = MAX_uint32;
    TestNull(TEXT("An overflowing stage is ignored"), Find(Query(February, FDateTime(2027, 2, 9)), 423));

    Events = Query(FDateTime(2027, 1, 8), FDateTime(2027, 1, 9));
    const auto* Av = Find(Events, 283);
    TestTrue(TEXT("Old battleground seeds repeat on their 42-day period and allow empty art"),
        Av && Av->Start == FDateTime(2027, 1, 8) && Av->End == FDateTime(2027, 1, 12) &&
        Av->FilterType == 2 && Av->Texture.IsEmpty());

    auto& Midsummer = Overrides.Add(341);
    Midsummer.Id = 341;
    Midsummer.Dates[0] = 0x1B550800;
    Midsummer.Duration[0] = 336;
    Midsummer.Flags[0] = 3;
    Midsummer.Texture = TEXT("Calendar_Midsummer");
    Events = Query(FDateTime(2027, 6, 21), FDateTime(2027, 6, 22));
    TestTrue(TEXT("A matching dynamic start replaces the annual local row instead of duplicating it"),
        Events.FilterByPredicate([](const auto& Event) { return Event.Id == 341; }).Num() == 1);
    return true;
}
#endif
