#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Formats/Dbc/MapDbc.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowPacketHandler.h"

namespace
{
// Wrath 12340, from AzerothCore CalendarHandler.cpp, CalendarMgr.cpp and Opcodes.h.
constexpr uint16 CalendarList = 0x0436, CalendarDetail = 0x0437, CalendarPending = 0x0448;
constexpr uint16 CalendarEventUpdated = 0x0444;
constexpr uint64 EventId = 0x0100000000002501ull, InviteId = 0x0200000000001301ull;
constexpr uint64 Creator = 0x0000000000040031ull, Player = 0x0000000000090062ull;
constexpr uint32 NewYear = (27u << 24) | (5u << 11) | (19u << 6) | 45u;
constexpr uint32 NewYearsEve = (26u << 24) | (11u << 20) | (30u << 14) | (4u << 11) | (23u << 6) | 59u;
constexpr uint32 InvalidMonth = NewYear | (15u << 20);

struct FCalendarWire
{
    TArray<uint8> Bytes;

    template <typename T> FCalendarWire& Add(T Value)
    {
        for (uint32 Byte = 0; Byte < sizeof(T); ++Byte) Bytes.Add(uint8(uint64(Value) >> (Byte * 8)));
        return *this;
    }

    FCalendarWire& Text(const char* Value)
    {
        Bytes.Append(reinterpret_cast<const uint8*>(Value), FCStringAnsi::Strlen(Value) + 1);
        return *this;
    }

    FCalendarWire& Guid(uint64 Value)
    {
        const int32 MaskIndex = Bytes.Add(0);
        for (int32 Byte = 0; Byte < 8; ++Byte)
        {
            if (const uint8 Part = uint8(Value >> (Byte * 8)))
            {
                Bytes[MaskIndex] |= 1u << Byte;
                Bytes.Add(Part);
            }
        }
        return *this;
    }
};

FCalendarWire CalendarSnapshot(bool bInvited, uint8 Status = 0, uint32 Stamp = NewYear,
    const char* Title = "January raid", bool bWithTail = false)
{
    FCalendarWire Wire;
    Wire.Add<uint32>(bInvited);
    if (bInvited)
        Wire.Add(EventId).Add(InviteId).Add(Status).Add<uint8>(1).Add<uint8>(1).Guid(Creator);
    Wire.Add<uint32>(bInvited);
    if (bInvited)
        Wire.Add(EventId).Text(Title).Add<uint32>(0).Add(Stamp).Add<uint32>(0x400).Add<uint32>(571).Guid(Creator);

    Wire.Add<uint32>(1798761600).Add(NewYearsEve).Add<uint32>(bWithTail);
    if (bWithTail)
        Wire.Add<uint32>(631).Add<uint32>(1).Add<uint32>(7200).Add<uint64>(0x1f40000000000041ull);
    Wire.Add<uint32>(1135814400).Add<uint32>(bWithTail);
    if (bWithTail)
        Wire.Add<uint32>(631).Add<uint32>(604800).Add<uint32>(0);
    Wire.Add<uint32>(bWithTail ? 2 : 0);
    if (bWithTail)
    {
        for (uint32 Holiday : {141u, 181u})
        {
            Wire.Add(Holiday).Add<uint32>(3).Add<uint32>(1).Add<uint32>(2).Add<uint32>(0);
            for (int32 Slot = 0; Slot < 26; ++Slot) Wire.Add(Slot ? 0u : NewYear);
            for (int32 Slot = 0; Slot < 10; ++Slot) Wire.Add(Slot ? 0u : 24u);
            for (int32 Slot = 0; Slot < 10; ++Slot) Wire.Add(Slot ? 0u : 1u);
            Wire.Text(Holiday == 141u ? "Calendar_WinterVeil" : "");
        }
    }
    return Wire;
}

FCalendarWire EventDetail(uint64 Id = EventId, uint32 Stamp = NewYear, uint8 Type = 0, uint32 GuestResponse = 0x30c0)
{
    FCalendarWire Wire;
    Wire.Add<uint8>(0).Guid(Creator).Add(Id).Text("January raid").Text("Meet at the entrance");
    Wire.Add(Type).Add<uint8>(0).Add<uint32>(100).Add<uint32>(571).Add<uint32>(0x400);
    Wire.Add(Stamp).Add(NewYearsEve).Add<uint32>(37).Add<uint32>(2);
    Wire.Guid(Creator).Add<uint8>(80).Add<uint8>(3).Add<uint8>(2).Add<uint8>(1);
    Wire.Add(InviteId + 1).Add(NewYearsEve).Text("");
    Wire.Guid(Player).Add<uint8>(73).Add<uint8>(8).Add<uint8>(1).Add<uint8>(1);
    Wire.Add(InviteId).Add(GuestResponse).Text("Arriving late");
    return Wire;
}

FCalendarWire EventUpdate(uint64 Id = EventId, uint32 Old = NewYearsEve, uint32 New = NewYear, uint32 Lockout = 0)
{
    FCalendarWire Wire;
    Wire.Add<uint8>(1).Add(Id).Add(Old).Add<uint32>(0x410).Add(New).Add<uint8>(3).Add<uint32>(0xffffffffu);
    Wire.Text("Moved meeting").Text("Meet at the bridge").Add<uint8>(1).Add<uint32>(25).Add(Lockout);
    return Wire;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowRaidLockExtensionTest, "WowUnreal.Network.RaidLockExtension",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowRaidLockExtensionTest::RunTest(const FString&)
{
    constexpr uint32 Onyxia = 249, AzjolNerub = 601;
    constexpr uint64 RaidId = 0x1f40000000000041ull, DungeonId = RaidId + 1, OtherModeId = RaidId + 2;
    constexpr uint32 Before = 1, After = Before + 604800;
    constexpr uint32 NowUnix = 1798761599; // 2026-12-31 23:59:59 UTC
    const FDateTime NextMonth(2027, 1, 1);

    FCalendarWire MapDbc;
    MapDbc.Add<uint32>(0x43424457).Add<uint32>(2).Add<uint32>(66).Add<uint32>(66 * 4).Add<uint32>(1);
    for (const auto& Row : {TPair<uint32,uint32>{Onyxia, 2}, TPair<uint32,uint32>{AzjolNerub, 1}})
    {
        MapDbc.Add(Row.Key).Add<uint32>(0).Add(Row.Value);
        MapDbc.Bytes.AddZeroed((66 - 3) * 4);
    }
    MapDbc.Add<uint8>(0);
    FDbcParser Parser;
    FMapDbc Maps;
    if (!TestTrue(TEXT("Install raid and dungeon map types"), Parser.Parse(MapDbc.Bytes) && Maps.Load(Parser))) return false;

    const auto Saved = [&](bool bExtended, uint32 Reset)
    {
        FCalendarWire Wire;
        Wire.Add<uint32>(3).Add(Onyxia).Add<uint32>(0).Add(RaidId).Add<uint8>(1).Add<uint8>(bExtended).Add(Reset);
        Wire.Add(Onyxia).Add<uint32>(1).Add(OtherModeId).Add<uint8>(1).Add<uint8>(0).Add(Before);
        Wire.Add(AzjolNerub).Add<uint32>(1).Add(DungeonId).Add<uint8>(1).Add<uint8>(0).Add(Before);
        return Wire.Bytes;
    };
    const auto Updated = [&](uint32 Mode, uint32 Old, uint32 New)
    {
        FCalendarWire Wire;
        Wire.Add(NewYearsEve).Add(Onyxia).Add(Mode).Add(Old).Add(New);
        return Wire.Bytes;
    };

    FWowPacketHandler Client;
    Client.EntityManager.LocalPlayerGuid = Player;
    TArray<TPair<uint32, TArray<uint8>>> Requests;
    Client.OnSendPacket.BindLambda([&](uint32 Op, const TArray<uint8>& Body) { Requests.Emplace(Op, Body); });
    TArray<bool> Confirmed;
    int32 Lists = 0;
    Client.OnRaidLockExtended.AddLambda([&](uint32 Map, uint32 Mode, bool bExtended)
    {
        TestTrue(TEXT("Notice belongs to the selected normal raid"), Map == Onyxia && Mode == 0);
        Confirmed.Add(bExtended);
    });
    Client.OnSavedInstancesChanged.AddLambda([&] { ++Lists; });

    Client.QuerySavedInstances();
    TestTrue(TEXT("Initial raid-list request has an empty body"), Requests.Num() == 1 &&
        Requests[0].Key == 0x02CD && Requests[0].Value.IsEmpty());
    Client.HandlePacket(0x02CC, Saved(false, Before));
    if (!TestTrue(TEXT("Server establishes three permanent saves"), Client.SavedInstances.Num() == 3 && Lists == 1)) return false;

    const auto Snapshot = [&](uint32 Reset)
    {
        FCalendarWire Wire;
        Wire.Add<uint32>(0).Add<uint32>(0).Add(NowUnix).Add(NewYearsEve).Add<uint32>(1);
        Wire.Add(Onyxia).Add<uint32>(0).Add(Reset).Add(RaidId).Add<uint32>(1135814400).Add<uint32>(0).Add<uint32>(0);
        return Wire.Bytes;
    };
    Client.HandlePacket(CalendarList, Snapshot(Before));
    const auto* Initial = Client.Calendar.FindLockout(NextMonth, 1, 1);
    TestTrue(TEXT("Calendar crosses midnight using the snapshot's seconds"), Initial && Initial->Id == RaidId &&
        Initial->Reset == NextMonth);
    Client.Calendar.SelectedLockout = RaidId;
    const FDateTime ExtendedDate = NextMonth + FTimespan::FromDays(7);
    auto& SameDayEvent = Client.Calendar.Events.Emplace_GetRef();
    SameDayEvent.Id = EventId;
    SameDayEvent.Start = ExtendedDate;
    Client.Calendar.DetailRequest = EventId;
    Client.Calendar.DetailDeadline = FPlatformTime::Seconds() + 15.0;
    TestTrue(TEXT("A blocked personal request preserves the raid selection"),
        !Client.QueryCalendarEvent(EventId) && Client.Calendar.SelectedLockout == RaidId);
    Client.Calendar.DetailRequest = 0;
    Client.Calendar.DetailDeadline = 0;

    TestFalse(TEXT("A normal-mode cancel is a no-op"), Client.SetSavedInstanceExtend(0, false, Maps));
    TestFalse(TEXT("A heroic dungeon cannot be extended"), Client.SetSavedInstanceExtend(2, true, Maps));
    TestTrue(TEXT("An existing raid can be extended"), Client.SetSavedInstanceExtend(0, true, Maps));
    TestFalse(TEXT("A duplicate click is suppressed"), Client.SetSavedInstanceExtend(0, true, Maps));
    TestTrue(TEXT("Extension contains the map, zero-based mode and boolean flag"), Requests.Num() == 2 &&
        Requests.Last().Key == 0x0292 && Requests.Last().Value == TArray<uint8>{249,0,0,0, 0,0,0,0, 1});
    TestTrue(TEXT("No change appears before the server replies"), !Client.SavedInstances[0].Extended && Confirmed.IsEmpty());

    auto Truncated = Updated(0, Before, After);
    Truncated.Pop();
    Client.HandlePacket(0x0471, Truncated);
    Client.HandlePacket(0x0471, Updated(1, Before, After));
    TestTrue(TEXT("Malformed replies and another mode cannot confirm the write"), !Client.SavedInstances[0].Extended && Confirmed.IsEmpty());
    Client.HandlePacket(0x0471, Updated(0, Before, After));
    const auto* Extended = Client.Calendar.FindLockout(NextMonth, 8, 2);
    TestTrue(TEXT("The marker moves to exactly midnight after the personal event"),
        Extended && Extended->Id == RaidId && Extended->Reset == ExtendedDate &&
        Client.Calendar.SelectedLockout == RaidId && !Client.Calendar.FindLockout(NextMonth, 1, 1));
    TestTrue(TEXT("The same raid is extended with the server duration"), Client.SavedInstances[0].Id == RaidId &&
        Client.SavedInstances[0].Extended && Client.SavedInstances[0].Reset == After && !Client.SavedInstances[1].Extended);
    Client.HandlePacket(0x0471, Updated(0, Before, After));
    const auto* AfterDuplicate = Client.Calendar.FindLockout(NextMonth, 8, 2);
    TestTrue(TEXT("A duplicate preserves midnight and produces no extra notice"),
        AfterDuplicate && AfterDuplicate->Reset == ExtendedDate && Confirmed == TArray<bool>{true});
    TestTrue(TEXT("An allowed personal request replaces the raid selection"),
        Client.QueryCalendarEvent(EventId) && !Client.Calendar.SelectedLockout && Client.Calendar.Selected == EventId);

    Client.ResetMapState();
    Client.Calendar = {};
    TestTrue(TEXT("A fresh character session has no pending saved raid"), Client.SavedInstances.IsEmpty());
    Client.HandlePacket(0x02CC, Saved(true, After));
    TestTrue(TEXT("Relog restores the extended state from the server list"), Client.SavedInstances.Num() == 3 &&
        Client.SavedInstances[0].Id == RaidId && Client.SavedInstances[0].Extended && Client.SavedInstances[0].Reset == After);
    if (Client.SavedInstances.IsEmpty()) return false;
    TestTrue(TEXT("Cancel the same raid's extension after relog"), Client.SetSavedInstanceExtend(0, false, Maps));
    TestTrue(TEXT("Cancel uses the same packet with flag zero"), Requests.Last().Key == 0x0292 &&
        Requests.Last().Value == TArray<uint8>{249,0,0,0, 0,0,0,0, 0});
    Client.HandlePacket(0x0471, Updated(0, Before, After));
    TestTrue(TEXT("An old extension reply cannot confirm a pending cancellation"),
        Client.SavedInstances[0].Extended && Confirmed == TArray<bool>{true});
    const int32 BeforeRefresh = Requests.Num();
    // With no calendar snapshot, 0471 lacks the second needed to place midnight.
    Client.HandlePacket(0x0471, Updated(0, After, Before));
    TestTrue(TEXT("A missing calendar snapshot triggers a read without inventing a marker"),
        Requests.Num() == BeforeRefresh + 1 && Requests.Last().Key == 0x0429 &&
        Client.Calendar.Lockouts.IsEmpty());
    Client.HandlePacket(CalendarList, Snapshot(Before));
    Client.HandlePacket(0x0471, Updated(0, Before, After));
    const auto* Canceled = Client.Calendar.FindLockout(NextMonth, 1, 1);
    TestTrue(TEXT("Cancel keeps the permanent raid and the late duplicate cannot change it"),
        Canceled && Canceled->Reset == NextMonth && !Client.SavedInstances[0].Extended &&
        Client.SavedInstances[0].Locked && Client.SavedInstances[0].Reset == Before && Confirmed == TArray<bool>{true, false});
    TestTrue(TEXT("Request an extension of the last known normal lock"), Client.SetSavedInstanceExtend(0, true, Maps));
    Client.HandlePacket(0x0471, Updated(0, NowUnix - 1, After));
    const auto* AtRollover = Client.Calendar.FindLockout(NextMonth, 1, 1);
    TestTrue(TEXT("An expired epoch field cannot be applied as a relative delta"),
        AtRollover && AtRollover->Reset == NextMonth && !Client.SavedInstances[0].Extended);

    const int32 ValidLists = Lists;
    auto InvalidList = Saved(false, Before);
    InvalidList.Pop();
    Client.HandlePacket(0x02CC, InvalidList);
    TestTrue(TEXT("A partial raid snapshot preserves the last good state"), Lists == ValidLists && Client.SavedInstances.Num() == 3);
    Client.HandlePacket(0x02CC, {0,0,0,0});
    TestTrue(TEXT("A valid empty raid snapshot clears the list"), Client.SavedInstances.IsEmpty() && Lists == ValidLists + 1);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowCalendarReadTest, "WowUnreal.Network.CalendarRead",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowCalendarReadTest::RunTest(const FString&)
{
    FWowPacketHandler Client;
    auto& Calendar = Client.Calendar;
    Client.EntityManager.LocalPlayerGuid = Player;
    Client.PlayerNameCache.Add(Creator, TEXT("Cached"));
    Client.PlayerIdentities.FindOrAdd(Creator).Class = 8;
    int32 Lists = 0, Pending = 0, Details = 0;
    Client.OnCalendarList.AddLambda([&Lists] { ++Lists; });
    Client.OnCalendarPending.AddLambda([&Pending] { ++Pending; });
    Client.OnCalendarEvent.AddLambda([&Details] { ++Details; });
    TArray<TPair<uint32, TArray<uint8>>> Requests;
    Client.OnSendPacket.BindLambda([&Requests](uint32 Op, const TArray<uint8>& Body) { Requests.Emplace(Op, Body); });
    Client.QueryCalendarPending();
    Client.QueryCalendar();
    Client.QueryCalendarEvent(EventId);
    TestTrue(TEXT("Send only empty pending and calendar requests before seeing an event"), Requests.Num() == 2 &&
        Requests[0].Key == 0x0447 && Requests[0].Value.IsEmpty() && Requests[1].Key == 0x0429 && Requests[1].Value.IsEmpty());

    Client.HandlePacket(CalendarPending, {0, 0, 0, 0});
    Client.HandlePacket(CalendarList, CalendarSnapshot(false).Bytes);
    TestTrue(TEXT("Read empty server state"), Calendar.Pending == 0 && Calendar.Events.IsEmpty() && Lists == 1 && Pending == 1);
    Client.HandlePacket(CalendarPending, {1, 0, 0, 0});
    Client.HandlePacket(CalendarPending, {2, 0, 0});
    Client.HandlePacket(CalendarPending, {2, 0, 0, 0, 0});
    TestTrue(TEXT("Only a complete uint32 updates the pending count"), Calendar.Pending == 1 && Pending == 2);

    Client.HandlePacket(CalendarList, CalendarSnapshot(true, 0, NewYear, "January raid", true).Bytes);
    if (!TestTrue(TEXT("Read an invitation and event before a complete binding, reset and holiday tail"),
        Calendar.Pending == 1 && Calendar.Events.Num() == 1 && Lists == 2 && Pending == 2)) return false;
    const auto& Event = Calendar.Events[0];
    TestTrue(TEXT("Read the event time, creator and invitation"), Event.Id == EventId && Event.Creator == Creator &&
        Event.Invitation && Event.Invitation->Id == InviteId && Event.Invitation->Status == 0 &&
        Event.Start == FDateTime(2027, 1, 1, 19, 45) && Event.Title == TEXT("January raid"));

    const FDateTime December(2026, 12, 31);
    const FDateTime January = Calendar.Month(December, 1);
    TestTrue(TEXT("Move forward and backward across the year boundary"), January == FDateTime(2027, 1, 1) &&
        Calendar.Month(January, -1) == FDateTime(2026, 12, 1) && Calendar.Find(January, 1, 1) == &Event &&
        !Calendar.Find(January, 1, 2) && !Calendar.Find(January, 32, 1));
    Client.RealmClock = FWowRealmClock{1439, 1.0f, FPlatformTime::Seconds() - 3.0, December};
    TestTrue(TEXT("Realm clock advances the date across midnight"), Client.CalendarToday() == January);

    Client.QueryCalendarEvent(EventId);
    TestTrue(TEXT("Send an eight-byte little-endian detail request for the known event"), Requests.Num() == 3 &&
        Requests[2].Key == 0x042a && Requests[2].Value == TArray<uint8>{1, 0x25, 0, 0, 0, 0, 0, 1});
    Client.HandlePacket(CalendarDetail, EventDetail().Bytes);
    if (!TestTrue(TEXT("Receive the matching detail, including both packed guest rows"),
        Calendar.Details && Calendar.Details->Guests.Num() == 2 && Details == 1)) return false;
    const auto& Detail = Calendar.Details.GetValue();
    TestTrue(TEXT("Read the description, local invite and rank"), Detail.Creator == Creator && Detail.Dungeon == 571 &&
        Detail.Flags == 0x400 && Detail.MaxInvites == 100 && Detail.Description == TEXT("Meet at the entrance") &&
        Detail.Invitation && Detail.Invitation->Guid == Player && Detail.Invitation->Id == InviteId &&
        Detail.Invitation->Level == 73 && Detail.Invitation->Status == 8 && Detail.Invitation->Rank == 1 &&
        Detail.Invitation->Type == 1 && Detail.Invitation->Note == TEXT("Arriving late"));
    TestTrue(TEXT("Keep the reply timestamp and discard the server placeholder packed at UTC+3"),
        Detail.Guests[0].ResponseTime.Get(FDateTime()) == FDateTime(2026, 12, 31, 23, 59) &&
        !Detail.Guests[1].ResponseTime && !Detail.Invitation->ResponseTime);
    Client.HandlePacket(CalendarDetail, EventDetail(EventId, NewYear, 5).Bytes);

    auto TruncatedDetail = EventDetail().Bytes;
    TruncatedDetail.Pop();
    Client.HandlePacket(CalendarDetail, TruncatedDetail);
    Client.HandlePacket(CalendarDetail, EventDetail(EventId + 1).Bytes);
    Client.HandlePacket(CalendarDetail, EventDetail(EventId, InvalidMonth).Bytes);
    TestTrue(TEXT("Partial, stale and invalid detail responses leave the selected detail intact"),
        Calendar.Details && Calendar.Details->Id == EventId && Details == 1);

    auto TruncatedList = CalendarSnapshot(false, 0, NewYear, "", true).Bytes;
    TruncatedList.Pop();
    Client.HandlePacket(CalendarList, TruncatedList);
    auto TrailingList = CalendarSnapshot(false).Bytes;
    TrailingList.Add(0);
    Client.HandlePacket(CalendarList, TrailingList);
    Client.HandlePacket(CalendarList, FCalendarWire().Add<uint32>(MAX_uint32).Bytes);
    Client.HandlePacket(CalendarList, CalendarSnapshot(true, 0, InvalidMonth).Bytes);
    TestTrue(TEXT("Invalid list responses preserve the month, pending count and open detail"),
        Calendar.Events.Num() == 1 && Calendar.Events[0].Title == TEXT("January raid") &&
        Calendar.Pending == 1 && Calendar.Details && Lists == 2);

    Client.QueryCalendar();
    Client.HandlePacket(CalendarList, CalendarSnapshot(true, 1, NewYear, "Updated raid").Bytes);
    TestTrue(TEXT("Refresh the same event with the accepted invitation and new title"),
        Requests.Num() == 4 && Requests.Last().Key == 0x0429 && Requests.Last().Value.IsEmpty() &&
        Calendar.Pending == 0 && Calendar.Events.Num() == 1 && Calendar.Events[0].Title == TEXT("Updated raid") &&
        Calendar.Events[0].Invitation && Calendar.Events[0].Invitation->Status == 1 && Lists == 3 && Pending == 3);
    Client.HandlePacket(CalendarList, CalendarSnapshot(false).Bytes);
    TestTrue(TEXT("Removal clears the selected event and details"), Calendar.Events.IsEmpty() &&
        Calendar.Selected == 0 && !Calendar.Details && Lists == 4 && Pending == 3);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowCalendarHolidaySnapshotTest, "WowUnreal.Network.CalendarHolidaySnapshot",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowCalendarHolidaySnapshotTest::RunTest(const FString&)
{
    constexpr uint32 WinterVeil = 141, Darkmoon = 375;
    constexpr uint32 Dec15 = 0x1AB39000, WeeklySunday = 0x1FFFC380;
    TStrongObjectPtr<UWowConnectionManager> Connection{NewObject<UWowConnectionManager>()};
    auto& Client = Connection->PacketHandler;
    auto& Calendar = Client.Calendar;
    Client.EntityManager.LocalPlayerGuid = Player;
    int32 Lists = 0;
    uint64 NotifiedRevision = 0;
    const auto Listener = Client.OnCalendarList.AddLambda([&]
    {
        ++Lists;
        NotifiedRevision = Calendar.HolidayRevision;
    });

    const auto BuildSnapshot = [](uint32 Count)
    {
        auto Wire = CalendarSnapshot(false);
        Wire.Bytes.SetNum(Wire.Bytes.Num() - int32(sizeof(uint32)));
        Wire.Add(Count);
        return Wire;
    };
    const auto AddHoliday = [](FCalendarWire& Wire, uint32 Id, const char* Texture)
    {
        Wire.Add(Id).Add<uint32>(3).Add<uint32>(1).Add<int32>(-2).Add<int32>(-1);
        for (int32 Slot = 0; Slot < 26; ++Slot) Wire.Add(Slot == 0 ? Dec15 : Slot == 25 ? WeeklySunday : 0u);
        for (int32 Slot = 0; Slot < 10; ++Slot) Wire.Add(Slot == 0 ? 432u : Slot == 9 ? 24u : 0u);
        for (int32 Slot = 0; Slot < 10; ++Slot) Wire.Add(Slot == 0 ? 3u : Slot == 9 ? 1u : 0u);
        Wire.Text(Texture);
    };

    Client.HandlePacket(CalendarList, CalendarSnapshot(false).Bytes);
    TestTrue(TEXT("A fresh empty holiday section leaves the DBC fallback available"),
        Calendar.HolidayOverrides.IsEmpty() && Calendar.HolidayRevision == 0 && Lists == 1);

    Client.HandlePacket(CalendarList, CalendarSnapshot(true, 0, NewYear, "January raid", true).Bytes);
    const uint64 FirstRevision = Calendar.HolidayRevision;
    TestTrue(TEXT("A two-entry holiday section commits with the preceding events, locks and resets"),
        Calendar.HolidayOverrides.Num() == 2 && Calendar.HolidayOverrides.Contains(WinterVeil) &&
        Calendar.HolidayOverrides.Contains(181u) && Calendar.Events.Num() == 1 && Calendar.Lockouts.Num() == 1 &&
        FirstRevision != 0 && Lists == 2 && NotifiedRevision == FirstRevision);

    auto Candidate = BuildSnapshot(1);
    AddHoliday(Candidate, Darkmoon, "");
    auto Truncated = Candidate.Bytes;
    Truncated.Pop();
    Client.HandlePacket(CalendarList, Truncated);
    auto Unterminated = Candidate.Bytes;
    Unterminated.Last() = 'x';
    Client.HandlePacket(CalendarList, Unterminated);
    auto Trailing = Candidate.Bytes;
    Trailing.Add(0);
    Client.HandlePacket(CalendarList, Trailing);
    Client.HandlePacket(CalendarList, BuildSnapshot(MAX_uint32).Bytes);
    auto Duplicate = BuildSnapshot(2);
    AddHoliday(Duplicate, Darkmoon, "Calendar_DarkmoonFaire");
    AddHoliday(Duplicate, Darkmoon, "Calendar_WinterVeil");
    Client.HandlePacket(CalendarList, Duplicate.Bytes);
    auto ZeroId = BuildSnapshot(1);
    AddHoliday(ZeroId, 0, "");
    Client.HandlePacket(CalendarList, ZeroId.Bytes);
    auto Oversize = BuildSnapshot(1);
    AddHoliday(Oversize, Darkmoon, "1234567890123456789012345678901234567890123456789012345678901234");
    Client.HandlePacket(CalendarList, Oversize.Bytes);
    TestTrue(TEXT("Invalid holiday tails preserve the entire previous snapshot and emit no list event"),
        Calendar.HolidayOverrides.Num() == 2 && Calendar.HolidayOverrides.Contains(WinterVeil) &&
        !Calendar.HolidayOverrides.Contains(Darkmoon) && Calendar.HolidayRevision == FirstRevision &&
        Calendar.Events.Num() == 1 && Calendar.Lockouts.Num() == 1 && Lists == 2);

    Client.HandlePacket(CalendarList, Candidate.Bytes);
    const auto* Holiday = Calendar.HolidayOverrides.Find(Darkmoon);
    const uint64 SecondRevision = Calendar.HolidayRevision;
    TestTrue(TEXT("The complete section replaces old IDs and preserves all holiday fields"),
        Calendar.HolidayOverrides.Num() == 1 && Holiday && Holiday->Id == Darkmoon &&
        Holiday->Region == 3 && Holiday->Looping == 1 && Holiday->Priority == -2 && Holiday->FilterType == -1 &&
        Holiday->Dates[0] == Dec15 && Holiday->Dates[25] == WeeklySunday &&
        Holiday->Duration[0] == 432 && Holiday->Duration[9] == 24 &&
        Holiday->Flags[0] == 3 && Holiday->Flags[9] == 1 && Holiday->Texture.IsEmpty() &&
        SecondRevision > FirstRevision && Lists == 3 && NotifiedRevision == SecondRevision);

    Client.HandlePacket(CalendarList, CalendarSnapshot(false).Bytes);
    TestTrue(TEXT("An empty refresh of the same session preserves its overrides"),
        Calendar.HolidayOverrides.Contains(Darkmoon) && Calendar.HolidayRevision == SecondRevision && Lists == 4);

    Client.HandlePacket(0x003E, FCalendarWire().Add<uint32>(1).Add<uint64>(0).Add<uint64>(0).Bytes);
    TestTrue(TEXT("A map transfer within the same realm preserves its calendar overrides"),
        Client.CurrentMapId == 1 && Calendar.HolidayOverrides.Contains(Darkmoon) &&
        Calendar.HolidayRevision == SecondRevision && Lists == 4);

    Connection->Disconnect();
    TestTrue(TEXT("World disconnect discards server holiday data"),
        Calendar.HolidayOverrides.IsEmpty() && Calendar.HolidayRevision == 0);
    Client.EntityManager.LocalPlayerGuid = Player;
    Client.HandlePacket(CalendarList, CalendarSnapshot(false).Bytes);
    TestTrue(TEXT("The same character's new session starts with the DBC fallback"),
        Calendar.HolidayOverrides.IsEmpty() && Calendar.HolidayRevision == 0 && Lists == 5);
    auto Reconnect = BuildSnapshot(1);
    AddHoliday(Reconnect, WinterVeil, "Calendar_WinterVeil");
    Client.HandlePacket(CalendarList, Reconnect.Bytes);
    const auto* AfterReconnect = Calendar.HolidayOverrides.Find(WinterVeil);
    TestTrue(TEXT("A fresh server snapshot after relog has a unique revision and full texture name"),
        AfterReconnect && AfterReconnect->Texture == TEXT("Calendar_WinterVeil") &&
        Calendar.HolidayRevision > SecondRevision && Lists == 6 && NotifiedRevision == Calendar.HolidayRevision);

    Client.OnCalendarList.Remove(Listener);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowCalendarNamesTest, "WowUnreal.Network.CalendarColdNames",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowCalendarNamesTest::RunTest(const FString&)
{
    FWowPacketHandler Client;
    Client.EntityManager.LocalPlayerGuid = 1;
    TArray<TArray<uint8>> Names;
    Client.OnSendPacket.BindLambda([&Names](uint32 Op, const TArray<uint8>& Body)
    {
        if (Op == 0x0050) Names.Add(Body);
    });
    Client.HandlePacket(CalendarList, CalendarSnapshot(true).Bytes);
    TestTrue(TEXT("A cold month requests the creator's full GUID"),
        Names.Num() == 1 && Names[0] == FCalendarWire().Add(Creator).Bytes);
    Client.HandlePacket(CalendarList, CalendarSnapshot(true).Bytes);
    TestEqual(TEXT("Refreshing the month does not duplicate an in-flight lookup"), Names.Num(), 1);
    Client.QueryCalendarEvent(EventId);
    Client.HandlePacket(CalendarDetail, EventDetail().Bytes);
    TestTrue(TEXT("An open detail requests its uncached guest once"),
        Names.Num() == 2 && Names[1] == FCalendarWire().Add(Player).Bytes);
    const auto Reply = FCalendarWire().Guid(Creator).Add<uint8>(0).Text("Mira").Text("")
        .Add<uint8>(1).Add<uint8>(1).Add<uint8>(8).Add<uint8>(0).Bytes;
    Client.HandlePacket(0x0051, Reply);
    const auto* Identity = Client.PlayerIdentities.Find(Creator);
    TestTrue(TEXT("The real name response stores the creator and class for the calendar"),
        Client.PlayerNameCache.FindRef(Creator) == TEXT("Mira") && Identity && Identity->Class == 8);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowCalendarEventUpdatedTest, "WowUnreal.Network.CalendarEventUpdatedAlert",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowCalendarEventUpdatedTest::RunTest(const FString&)
{
    FWowPacketHandler Client;
    auto& Calendar = Client.Calendar;
    Client.EntityManager.LocalPlayerGuid = Player;
    Client.OnSendPacket.BindLambda([](uint32, const TArray<uint8>&) {});
    int32 Lists = 0, Opened = 0, Updated = 0;
    Client.OnCalendarList.AddLambda([&Lists] { ++Lists; });
    Client.OnCalendarEvent.AddLambda([&Opened] { ++Opened; });
    Client.OnCalendarEventUpdated.AddLambda([&Updated] { ++Updated; });
    const auto Wire = EventUpdate().Bytes;
    Client.HandlePacket(CalendarEventUpdated, Wire);
    TestTrue(TEXT("An alert without a known ID cannot insert an event"), Calendar.Events.IsEmpty() && Lists == 0);

    Client.HandlePacket(CalendarList, CalendarSnapshot(true, 8, NewYearsEve).Bytes);
    Client.QueryCalendarEvent(EventId);
    Client.HandlePacket(CalendarDetail, EventDetail(EventId, NewYearsEve).Bytes);
    if (!TestTrue(TEXT("Open a known event before receiving an alert"), Calendar.Details && Opened == 1)) return false;
    for (int32 Length = 0; Length < Wire.Num(); ++Length)
    {
        TArray<uint8> Prefix;
        Prefix.Append(Wire.GetData(), Length);
        Client.HandlePacket(CalendarEventUpdated, Prefix);
    }
    auto Trailing = Wire;
    Trailing.Add(0);
    Client.HandlePacket(CalendarEventUpdated, Trailing);
    Client.HandlePacket(CalendarEventUpdated, EventUpdate(0).Bytes);
    Client.HandlePacket(CalendarEventUpdated, EventUpdate(EventId + 1).Bytes);
    Client.HandlePacket(CalendarEventUpdated, EventUpdate(EventId, NewYear).Bytes);
    Client.HandlePacket(CalendarEventUpdated, EventUpdate(EventId, NewYearsEve, InvalidMonth).Bytes);
    Client.HandlePacket(CalendarEventUpdated, EventUpdate(EventId, NewYearsEve, NewYear, InvalidMonth).Bytes);
    TestTrue(TEXT("Malformed, stale and unrelated alerts cannot replace an open event"),
        Lists == 1 && Opened == 1 && Updated == 0 && Calendar.Details && Calendar.Details->Title == TEXT("January raid"));

    Client.HandlePacket(CalendarEventUpdated, Wire);
    const auto* Moved = Calendar.Find(FDateTime(2027, 1, 1), 1, 1);
    TestTrue(TEXT("Move the known event from December to January and update the open details"),
        Moved && Moved->Id == EventId && Moved->Title == TEXT("Moved meeting") &&
        !Calendar.Find(FDateTime(2026, 12, 1), 31, 1) && Calendar.Details && Calendar.Details->Start == FDateTime(2027, 1, 1, 19, 45) &&
        Calendar.Details->Description == TEXT("Meet at the bridge") && Calendar.Details->Dungeon == -1 &&
        Calendar.Details->Flags == 0x410 && Calendar.Details->Type == 3 && Calendar.Details->Repeat == 1 &&
        Calendar.Details->MaxInvites == 25 && Calendar.Details->TimeZoneTime.Get(FDateTime()) == FDateTime(2026, 12, 31, 23, 59) &&
        Lists == 2 && Opened == 1 && Updated == 1);
    TestTrue(TEXT("An edit preserves the invitation, guests and pending count"),
        Moved && Moved->Invitation && Moved->Invitation->Status == 8 && Calendar.Pending == 1 && Calendar.Details &&
        Calendar.Details->Guests.Num() == 2 && Calendar.Details->Invitation && Calendar.Details->Invitation->Note == TEXT("Arriving late"));
    Client.HandlePacket(CalendarEventUpdated, Wire);
    TestTrue(TEXT("Replayed move with an obsolete old time emits no events"), Lists == 2 && Updated == 1);
    Calendar.Selected = 0;
    Calendar.Details.Reset();
    Client.HandlePacket(CalendarEventUpdated, EventUpdate(EventId, NewYear, NewYear + 1, NewYear).Bytes);
    TestTrue(TEXT("An alert for a known unselected event only updates the grid"),
        Calendar.Events.Num() == 1 && Calendar.Events[0].Start == FDateTime(2027, 1, 1, 19, 46) &&
        Calendar.Events[0].TimeZoneTime.Get(FDateTime()) == FDateTime(2027, 1, 1, 19, 45) &&
        !Calendar.Details && Lists == 3 && Updated == 1);
    Client.HandlePacket(CalendarList, CalendarSnapshot(false).Bytes);
    Client.HandlePacket(CalendarEventUpdated, Wire);
    TestTrue(TEXT("An alert for a removed event cannot reopen it"), Calendar.Events.IsEmpty() && !Calendar.Details && Lists == 4 && Updated == 1);
    return true;
}

namespace
{
constexpr uint64 OwnerInviteId = InviteId + 1;
constexpr uint8 Meeting = 3;

FCalendarWire PersonalCalendar(uint64 Invite, uint8 Status, uint8 Rank)
{
    return FCalendarWire().Add<uint32>(1).Add(EventId).Add(Invite).Add(Status).Add(Rank).Add<uint8>(0).Guid(Creator)
        .Add<uint32>(1).Add(EventId).Text("Planning").Add<uint32>(Meeting).Add(NewYear).Add<uint32>(0)
        .Add<int32>(-1).Guid(Creator).Add<uint32>(1798761600).Add(NewYearsEve)
        .Add<uint32>(0).Add<uint32>(1135814400).Add<uint32>(0).Add<uint32>(0);
}

FCalendarWire PersonalDetails(uint8 SendType, uint64 Owner = Creator, uint32 Stamp = NewYear, bool bWithGuest = false)
{
    FCalendarWire Result;
    Result.Add(SendType).Guid(Owner).Add(EventId).Text("Planning").Text("One meeting")
        .Add(Meeting).Add<uint8>(0).Add<uint32>(100).Add<int32>(-1).Add<uint32>(0)
        .Add(Stamp).Add(Stamp).Add<uint32>(0).Add<uint32>(bWithGuest ? 2 : 1)
        .Guid(Owner).Add<uint8>(80).Add<uint8>(1).Add<uint8>(2).Add<uint8>(0)
        .Add(OwnerInviteId).Add<uint32>(0).Text("");
    if (bWithGuest)
        Result.Guid(Player).Add<uint8>(70).Add<uint8>(0).Add<uint8>(0).Add<uint8>(0)
            .Add(InviteId).Add<uint32>(0).Text("");
    return Result;
}

FCalendarWire GuestStatus(uint8 Status, uint32 Time = NewYearsEve)
{
    return FCalendarWire().Guid(Player).Add(EventId).Add(NewYear).Add<uint32>(0).Add(Status).Add<uint8>(0).Add(Time);
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowCalendarPersonalEventTest, "WowUnreal.Network.CalendarPersonalEvent",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowCalendarPersonalEventTest::RunTest(const FString&)
{
    FWowPacketHandler Client;
    auto& Calendar = Client.Calendar;
    Client.EntityManager.LocalPlayerGuid = Creator;
    Client.PlayerNameCache.Add(Creator, TEXT("Owner"));
    Client.PlayerNameCache.Add(Player, TEXT("Guest"));
    Client.PlayerIdentities.FindOrAdd(Player).Class = 8;
    Client.RealmClock = FWowRealmClock{900, 1.0f, FPlatformTime::Seconds(), FDateTime(2026, 12, 31)};
    TArray<TPair<uint32, TArray<uint8>>> Requests;
    Client.OnSendPacket.BindLambda([&Requests](uint32 Op, const TArray<uint8>& Body) { Requests.Emplace(Op, Body); });
    int32 Created = 0, Closed = 0, InviteChanges = 0, Error = 0;
    Client.OnCalendarEventCreated.AddLambda([&Created] { ++Created; });
    Client.OnCalendarEventClosed.AddLambda([&Closed] { ++Closed; });
    Client.OnCalendarInvitesChanged.AddLambda([&InviteChanges] { ++InviteChanges; });
    Client.OnCalendarCommandError.AddLambda([&Error](uint8 Code, const FString&) { Error = Code; });

    const FDateTime Start(2027, 1, 1, 19, 45);
    TestFalse(TEXT("Creation requires a calendar snapshot for the current character"),
        Client.CreateCalendarEvent(TEXT("Planning"), TEXT("One meeting"), Start, Meeting));
    Client.HandlePacket(CalendarList, CalendarSnapshot(false).Bytes);
    TestFalse(TEXT("Reject a title that exceeds the server's UTF-8 byte limit"),
        Client.CreateCalendarEvent(FString::ChrN(32, TEXT('A')), TEXT("One meeting"), Start, Meeting));
    if (!TestTrue(TEXT("Create one personal event"), Client.CreateCalendarEvent(TEXT("Planning"), TEXT("One meeting"), Start, Meeting)))
        return false;
    const auto Create = FCalendarWire().Text("Planning").Text("One meeting").Add(Meeting).Add<uint8>(0)
        .Add<uint32>(100).Add<int32>(-1).Add(NewYear).Add(NewYear).Add<uint32>(0).Add<uint32>(1)
        .Guid(Creator).Add<uint8>(1).Add<uint8>(2).Bytes;
    TestTrue(TEXT("Create request contains the current character as the only invite and leaves the calendar unchanged"),
        Requests.Num() == 1 && Requests[0].Key == 0x042D && Requests[0].Value == Create &&
        Calendar.HasPendingAction() && Calendar.Events.IsEmpty());
    Client.HandlePacket(CalendarDetail, PersonalDetails(1, Player).Bytes);
    Client.HandlePacket(CalendarDetail, PersonalDetails(1, Creator, NewYear + 1).Bytes);
    TestTrue(TEXT("Unrelated creation replies cannot complete the pending operation"),
        Calendar.HasPendingAction() && Calendar.Events.IsEmpty() && Created == 0);
    Client.HandlePacket(CalendarDetail, PersonalDetails(1).Bytes);
    if (!TestTrue(TEXT("A matching creation reply publishes the owner event and own invite ID"),
        !Calendar.HasPendingAction() && Calendar.Events.Num() == 1 && Calendar.Details &&
        Calendar.Details->Invitation && Calendar.Details->Invitation->Id == OwnerInviteId && Created == 1)) return false;
    TestFalse(TEXT("Do not invite the owner twice"), Client.InviteToCalendarEvent(TEXT("Owner")));
    TestFalse(TEXT("An owner cannot send attendee RSVP"), Client.RsvpCalendarEvent(1, EventId));

    if (!TestTrue(TEXT("Invite a guest by name"), Client.InviteToCalendarEvent(TEXT("Guest")))) return false;
    const auto Invite = FCalendarWire().Add(EventId).Add(OwnerInviteId).Text("Guest").Add<uint8>(0).Add<uint8>(0).Bytes;
    TestTrue(TEXT("Invite uses the selected event and owner invite ID without a local guest"),
        Requests.Last().Key == 0x0431 && Requests.Last().Value == Invite && Calendar.Details->Guests.Num() == 1);
    Client.HandlePacket(0x043D, FCalendarWire().Add<uint32>(0).Add<uint8>(0).Text("").Add<uint32>(0).Bytes);
    TestTrue(TEXT("An uncorrelated success result does not complete the invite"), Calendar.HasPendingAction());
    Client.HandlePacket(0x043D, FCalendarWire().Add<uint32>(0).Add<uint8>(0).Text("").Add<uint32>(11).Bytes);
    TestTrue(TEXT("A command error clears the action and preserves the guest list"),
        !Calendar.HasPendingAction() && Calendar.Details->Guests.Num() == 1 && Error == 11);
    if (!TestTrue(TEXT("Invite can be attempted again after an error"), Client.InviteToCalendarEvent(TEXT("Guest"))))
        return false;
    const auto Invitation = FCalendarWire().Guid(Player).Add(EventId).Add(InviteId).Add<uint8>(70)
        .Add<uint8>(0).Add<uint8>(0).Add<uint8>(1).Bytes;
    Client.HandlePacket(0x043A, Invitation);
    TestTrue(TEXT("An invite notice requests details and waits for the recorded guest"),
        Calendar.HasPendingAction() && Calendar.Details->Guests.Num() == 1 && Requests.Last().Key == 0x042A);
    Client.HandlePacket(CalendarDetail, PersonalDetails(0, Creator, NewYear, true).Bytes);
    TestTrue(TEXT("A refreshed event with the reported guest completes the action and updates the guest list"),
        !Calendar.HasPendingAction() && Calendar.Details->Guests.Num() == 2 && InviteChanges == 1);
    Client.HandlePacket(0x043C, GuestStatus(8).Bytes);
    Client.HandlePacket(0x043C, GuestStatus(1, NewYearsEve - 1).Bytes);
    Client.HandlePacket(0x043A, Invitation);
    TestTrue(TEXT("An older or repeated notification cannot undo a guest's response"),
        Calendar.Details->Guests.Last().Status == 8 && InviteChanges == 2);

    TestFalse(TEXT("Owner cannot remove own invitation"), Client.RemoveCalendarInvite(Creator));
    if (!TestTrue(TEXT("Remove an existing guest"), Client.RemoveCalendarInvite(Player))) return false;
    const auto RemoveGuest = FCalendarWire().Guid(Player).Add(InviteId).Add(OwnerInviteId).Add(EventId).Bytes;
    TestTrue(TEXT("Removal request uses the actual guest invitation, owner invitation and event"),
        Requests.Last().Key == 0x0433 && Requests.Last().Value == RemoveGuest && Calendar.Details->Guests.Num() == 2);
    Client.HandlePacket(0x043B, FCalendarWire().Guid(Player).Add(EventId).Add<uint32>(0).Add<uint8>(1).Bytes);
    TestTrue(TEXT("An authoritative removal clears only the guest"),
        !Calendar.HasPendingAction() && Calendar.Details->Guests.Num() == 1 && InviteChanges == 3);

    Calendar.Selected = 0;
    Calendar.Details.Reset();
    if (!TestTrue(TEXT("The owner can delete a personal event from the month menu"),
        Client.RemoveCalendarEvent(EventId))) return false;
    const auto RemoveEvent = FCalendarWire().Add(EventId).Add(OwnerInviteId).Add<uint32>(0).Bytes;
    TestTrue(TEXT("Month-menu deletion preserves selection and waits for confirmation"),
        Requests.Last().Key == 0x042F && Requests.Last().Value == RemoveEvent &&
        Calendar.Selected == 0 && Calendar.Events.Num() == 1);
    Client.HandlePacket(0x0443, FCalendarWire().Add<uint8>(1).Add(EventId).Add(NewYearsEve).Bytes);
    TestTrue(TEXT("An old event deletion cannot clear a different occurrence"), Calendar.HasPendingAction() &&
        Calendar.Events.Num() == 1);
    Client.HandlePacket(0x0443, FCalendarWire().Add<uint8>(1).Add(EventId).Add(NewYear).Bytes);
    TestTrue(TEXT("The matching event deletion removes it from the month"), !Calendar.HasPendingAction() &&
        Calendar.Events.IsEmpty() && Closed == 0);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowCalendarEditTest, "WowUnreal.Network.CalendarEditPersonalEvent",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowCalendarEditTest::RunTest(const FString&)
{
    FWowPacketHandler Client;
    auto& Calendar = Client.Calendar;
    Client.EntityManager.LocalPlayerGuid = Creator;
    Client.PlayerNameCache.Add(Creator, TEXT("Owner"));
    Client.PlayerNameCache.Add(Player, TEXT("Guest"));
    Client.PlayerIdentities.FindOrAdd(Player).Class = 8;
    Client.RealmClock = FWowRealmClock{900, 1.0f, FPlatformTime::Seconds(), FDateTime(2026, 12, 31)};
    TArray<TPair<uint32, TArray<uint8>>> Requests;
    Client.OnSendPacket.BindLambda([&Requests](uint32 Op, const TArray<uint8>& Body) { Requests.Emplace(Op, Body); });
    int32 Updated = 0, Closed = 0, Error = 0;
    Client.OnCalendarEventUpdated.AddLambda([&Updated] { ++Updated; });
    Client.OnCalendarEventClosed.AddLambda([&Closed] { ++Closed; });
    Client.OnCalendarCommandError.AddLambda([&Error](uint8 Code, const FString&) { Error = Code; });
    const FDateTime Start(2027, 1, 1, 19, 46);
    const auto LoadOwnerEvent = [&]
    {
        Client.HandlePacket(CalendarList, PersonalCalendar(OwnerInviteId, 1, 2).Bytes);
        Client.QueryCalendarEvent(EventId);
        Client.HandlePacket(CalendarDetail, PersonalDetails(0, Creator, NewYear, true).Bytes);
        Requests.Reset();
    };
    const auto Edit = [&](uint64 Id, uint64 Revision)
    {
        return Client.UpdateCalendarEvent(Id, Revision, TEXT("Moved meeting"), TEXT("At the bridge"), Start, 4, true);
    };
    const auto ErrorReply = [](uint32 Code)
    {
        return FCalendarWire().Add<uint32>(0).Add<uint8>(0).Text("").Add(Code).Bytes;
    };
    const auto Alert = [](uint32 New, const char* Description)
    {
        return FCalendarWire().Add<uint8>(1).Add(EventId).Add(NewYear).Add<uint32>(0x10).Add(New)
            .Add<uint8>(4).Add<int32>(-1).Text("Moved meeting").Text(Description)
            .Add<uint8>(0).Add<uint32>(100).Add<uint32>(0).Bytes;
    };

    LoadOwnerEvent();
    const uint64 Revision = Calendar.DetailRevision;
    TestFalse(TEXT("A stale selected ID cannot send an update"), Edit(EventId + 1, Revision));
    TestFalse(TEXT("A draft from an earlier detail revision cannot send an update"), Edit(EventId, Revision - 1));
    TestFalse(TEXT("An unchanged draft cannot send an update"),
        Client.UpdateCalendarEvent(EventId, Revision, TEXT("Planning"), TEXT("One meeting"), FDateTime(2027, 1, 1, 19, 45), Meeting, false));
    TestTrue(TEXT("Stale and unchanged drafts produce no requests"), Requests.IsEmpty());
    if (!TestTrue(TEXT("An owner can update the selected event"), Edit(EventId, Revision))) return false;
    const auto Wire = FCalendarWire().Add(EventId).Add(OwnerInviteId).Text("Moved meeting").Text("At the bridge")
        .Add<uint8>(4).Add<uint8>(0).Add<uint32>(100).Add<int32>(-1).Add(NewYear + 1).Add(NewYear + 1).Add<uint32>(0x10).Bytes;
    TestTrue(TEXT("Update serializes the selected event and own invite in AzerothCore order while leaving old data visible"),
        Requests.Num() == 1 && Requests[0].Key == 0x042E && Requests[0].Value == Wire &&
        Calendar.Details && Calendar.Details->Title == TEXT("Planning") && Calendar.HasPendingAction());
    TestFalse(TEXT("Only one edit can be pending"), Edit(EventId, Revision));

    Client.HandlePacket(0x043D, ErrorReply(5));
    TestTrue(TEXT("A permission error leaves the saved event intact and ends the pending edit"),
        Error == 5 && !Calendar.HasPendingAction() && Calendar.Details && Calendar.Details->Title == TEXT("Planning"));
    if (!TestTrue(TEXT("The owner can retry after an error"), Edit(EventId, Revision))) return false;
    Client.HandlePacket(CalendarEventUpdated, Alert(NewYear, "Another edit"));
    TestTrue(TEXT("An authoritative broadcast for different settings does not complete the pending edit"),
        Calendar.HasPendingAction() && Updated == 1);
    Client.HandlePacket(CalendarEventUpdated, Alert(NewYear + 1, "At the bridge"));
    TestTrue(TEXT("A matching alert publishes fields and retains guests in the selected details"),
        !Calendar.HasPendingAction() && Updated == 2 && Calendar.Details && Calendar.Details->Start == Start &&
        Calendar.Details->TimeZoneTime.Get(FDateTime()) == Start && Calendar.Details->Description == TEXT("At the bridge") &&
        Calendar.Details->Guests.Num() == 2 && Calendar.Events[0].Flags == 0x10 && Calendar.Events[0].Type == 4);
    TestFalse(TEXT("The acknowledged revision cannot be replayed as a new draft"), Edit(EventId, Revision));

    LoadOwnerEvent();
    if (!TestTrue(TEXT("Send an edit before the server reports a missing event"), Edit(EventId, Calendar.DetailRevision))) return false;
    Client.HandlePacket(0x043D, ErrorReply(6));
    TestTrue(TEXT("A missing event closes stale details and requests a fresh calendar"),
        Error == 6 && Closed == 1 && !Calendar.HasPendingAction() && !Calendar.Selected &&
        !Calendar.Details && Calendar.Events.IsEmpty() && Calendar.bAwaitingRecoveryList && Requests.Last().Key == 0x0429);
    Client.HandlePacket(CalendarList, CalendarSnapshot(false).Bytes);
    TestTrue(TEXT("The fresh snapshot re-enables actions"), Client.CanCreateCalendarEvent());

    Client.EntityManager.LocalPlayerGuid = Player;
    Client.HandlePacket(CalendarList, PersonalCalendar(InviteId, 0, 0).Bytes);
    Client.QueryCalendarEvent(EventId);
    Client.HandlePacket(CalendarDetail, PersonalDetails(0, Creator, NewYear, true).Bytes);
    Requests.Reset();
    TestFalse(TEXT("A guest cannot edit an event even with matching selected details"), Edit(EventId, Calendar.DetailRevision));
    TestTrue(TEXT("A rejected guest update produces no requests"), Requests.IsEmpty());
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowCalendarRsvpTest, "WowUnreal.Network.CalendarPersonalRsvp",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowCalendarRsvpTest::RunTest(const FString&)
{
    FWowPacketHandler Client;
    auto& Calendar = Client.Calendar;
    Client.EntityManager.LocalPlayerGuid = Player;
    Client.PlayerNameCache.Add(Creator, TEXT("Owner"));
    TArray<TPair<uint32, TArray<uint8>>> Requests;
    Client.OnSendPacket.BindLambda([&Requests](uint32 Op, const TArray<uint8>& Body) { Requests.Emplace(Op, Body); });
    Client.HandlePacket(CalendarList, PersonalCalendar(InviteId, 0, 0).Bytes);
    TestFalse(TEXT("An invitee cannot delete a selected event as its owner"), Client.RemoveCalendarEvent());
    TestFalse(TEXT("An unsupported response cannot emit a packet"), Client.RsvpCalendarEvent(6, EventId));
    if (!TestTrue(TEXT("A personal invite belongs to the current character"), Client.CanRsvpCalendarEvent(EventId)))
        return false;
    if (!TestTrue(TEXT("Invitee can RSVP from the month menu"), Client.RsvpCalendarEvent(1, EventId))) return false;
    const auto Rsvp = FCalendarWire().Add(EventId).Add(InviteId).Add<uint32>(1).Bytes;
    TestTrue(TEXT("The RSVP uses the invitee record and leaves the UI unchanged while pending"),
        Requests.Num() == 1 && Requests[0].Key == 0x0432 && Requests[0].Value == Rsvp &&
        Calendar.Events[0].Invitation->Status == 0 && Calendar.Selected == 0);
    Client.HandlePacket(0x04BB, {});
    TestTrue(TEXT("Clear-pending notice requests a count but cannot by itself confirm RSVP"),
        Requests.Last().Key == 0x0447 && Calendar.HasPendingAction());
    Client.HandlePacket(0x043C, GuestStatus(1).Bytes);
    TestTrue(TEXT("Matching RSVP confirmation publishes the accepted status"), !Calendar.HasPendingAction() &&
        Calendar.Events[0].Invitation->Status == 1);
    if (!TestTrue(TEXT("The invitee can change their answer"), Client.RsvpCalendarEvent(8, EventId))) return false;
    Client.HandlePacket(0x043C, GuestStatus(8, NewYear).Bytes);
    TestTrue(TEXT("Matching status accepts tentative"), !Calendar.HasPendingAction() &&
        Calendar.Events[0].Invitation->Status == 8);
    if (!TestTrue(TEXT("The invitee can decline"), Client.RsvpCalendarEvent(2, EventId))) return false;
    Client.HandlePacket(0x043C, GuestStatus(2, NewYear + 1).Bytes);
    TestTrue(TEXT("Confirmed decline updates the self invitation"), !Calendar.HasPendingAction() &&
        Calendar.Events[0].Invitation->Status == 2);
    Client.EntityManager.LocalPlayerGuid = Creator;
    TestFalse(TEXT("A snapshot from a different character cannot be used to RSVP"),
        Client.RsvpCalendarEvent(1, EventId));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowCalendarLeavePersonalEventTest, "WowUnreal.Network.CalendarLeavePersonalEvent",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowCalendarLeavePersonalEventTest::RunTest(const FString&)
{
    for (const bool bDirectAlert : {false, true})
    {
        FWowPacketHandler Client;
        auto& Calendar = Client.Calendar;
        Client.EntityManager.LocalPlayerGuid = Player;
        Client.PlayerNameCache.Add(Creator, TEXT("Owner"));
        Client.PlayerNameCache.Add(Player, TEXT("Guest"));
        TArray<TPair<uint32, TArray<uint8>>> Requests;
        Client.OnSendPacket.BindLambda([&Requests](uint32 Op, const TArray<uint8>& Body) { Requests.Emplace(Op, Body); });
        int32 Closed = 0;
        Client.OnCalendarEventClosed.AddLambda([&Closed] { ++Closed; });
        Client.HandlePacket(CalendarList, PersonalCalendar(InviteId, 0, 0).Bytes);
        Client.QueryCalendarEvent(EventId);
        Client.HandlePacket(CalendarDetail, PersonalDetails(0, Creator, NewYear, true).Bytes);
        TestFalse(TEXT("A guest cannot remove the creator's invitation"), Client.RemoveCalendarInvite(Creator));
        TestFalse(TEXT("A guest cannot delete or leave through the owner-only selection path"), Client.RemoveCalendarEvent());
        TestFalse(TEXT("An unknown event has no invitation to remove"), Client.RemoveCalendarEvent(EventId + 1));
        if (!TestTrue(TEXT("A guest can leave an explicitly selected personal event"), Client.RemoveCalendarEvent(EventId)))
            return false;
        const auto Leave = FCalendarWire().Guid(Player).Add(InviteId).Add<uint64>(0).Add(EventId).Bytes;
        TestTrue(TEXT("Leaving uses the guest's own invitation and the stock month-menu wire format"),
            Requests.Last().Key == 0x0433 && Requests.Last().Value == Leave &&
            Calendar.HasPendingAction() && Calendar.Events.Num() == 1 && Calendar.Details && Closed == 0);
        TestFalse(TEXT("A pending leave cannot be sent twice"), Client.RemoveCalendarEvent(EventId));
        Client.HandlePacket(0x0441, FCalendarWire().Add(EventId).Add(NewYearsEve).Add<uint32>(0).Add<uint8>(9).Bytes);
        Client.HandlePacket(0x043B, FCalendarWire().Guid(Player + 1).Add(EventId).Add<uint32>(0).Add<uint8>(1).Bytes);
        TestTrue(TEXT("A different occurrence or guest cannot confirm leaving"),
            Calendar.HasPendingAction() && Calendar.Events.Num() == 1 && Calendar.Details && Closed == 0);
        const auto Alert = FCalendarWire().Add(EventId).Add(NewYear).Add<uint32>(0).Add<uint8>(9).Bytes;
        const auto Notice = FCalendarWire().Guid(Player).Add(EventId).Add<uint32>(0).Add<uint8>(1).Bytes;
        Client.HandlePacket(bDirectAlert ? 0x0441 : 0x043B, bDirectAlert ? Alert : Notice);
        Client.HandlePacket(bDirectAlert ? 0x043B : 0x0441, bDirectAlert ? Notice : Alert);
        TestTrue(TEXT("Either matching notification closes the event once and refreshes the month"),
            !Calendar.HasPendingAction() && Calendar.Events.IsEmpty() && !Calendar.Details &&
            Calendar.Selected == 0 && Closed == 1 && Requests.Last().Key == 0x0429);
        Client.HandlePacket(CalendarList, CalendarSnapshot(false).Bytes);
        TestEqual(TEXT("An authoritative list clears the invitation badge"), Calendar.Pending, 0u);
    }
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowCalendarTimeoutRecoveryTest, "WowUnreal.Network.CalendarTimeoutRecovery",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowCalendarTimeoutRecoveryTest::RunTest(const FString&)
{
    const TArray<uint8> Stale = CalendarSnapshot(true).Bytes;
    const TArray<uint8> Fresh = PersonalCalendar(OwnerInviteId, 1, 2).Bytes;
    const TArray<uint8> Malformed = {0};
    // The first reply can be stale and valid, stale and malformed, or already
    // fresh if the pre-timeout request was never answered.
    for (const TArray<uint8>* FirstReply : {&Stale, &Malformed, &Fresh})
    {
        FWowPacketHandler Client;
        Client.EntityManager.LocalPlayerGuid = Creator;
        Client.RealmClock = FWowRealmClock{900, 1.0f, FPlatformTime::Seconds(), FDateTime(2026, 12, 31)};
        int32 ListRequests = 0;
        Client.OnSendPacket.BindLambda([&ListRequests](uint32 Op, const TArray<uint8>&)
        {
            if (Op == 0x0429) ++ListRequests;
        });
        Client.HandlePacket(CalendarList, CalendarSnapshot(false).Bytes);
        Client.QueryCalendar();
        if (!TestTrue(TEXT("Start a mutation with an older list request still in flight"),
            Client.CreateCalendarEvent(TEXT("Planning"), TEXT("One meeting"), FDateTime(2027, 1, 1, 19, 45), Meeting)))
            return false;
        Client.Calendar.Action->Deadline = FPlatformTime::Seconds() - 1.0;
        Client.TickCalendarAction();
        TestTrue(TEXT("A timed-out mutation waits for a new snapshot"),
            !Client.Calendar.HasPendingAction() && !Client.CanCreateCalendarEvent() && ListRequests == 2);

        Client.HandlePacket(CalendarList, *FirstReply);
        TestTrue(TEXT("Discard the older slot without publishing it and replenish the recovery request"),
            Client.Calendar.Events.IsEmpty() && !Client.CanCreateCalendarEvent() && ListRequests == 3);
        Client.HandlePacket(CalendarList, Fresh);
        TestTrue(TEXT("A valid post-timeout snapshot re-enables actions and updates the calendar"),
            Client.CanCreateCalendarEvent() && Client.Calendar.Events.Num() == 1 &&
            Client.Calendar.Events[0].Title == TEXT("Planning"));
    }
    return true;
}
#endif
