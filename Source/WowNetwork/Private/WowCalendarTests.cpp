#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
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
#endif
