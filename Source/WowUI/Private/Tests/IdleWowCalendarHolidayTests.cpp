#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
#include "../LuaApi/LuaApiRegistry.h"
#include "Components/CanvasPanel.h"
#include "Formats/Dbc/DbcStore.h"
#include "Formats/Dbc/WowHolidayDbc.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/ScopeExit.h"
#include "Mpq/MpqManager.h"
#include "UObject/StrongObjectPtr.h"
#include "WowAssetCache.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"
#include "WowFrameManager.h"
#include "WowLuaVM.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowCalendarHolidayUiTest, "WowUnreal.Hud.CalendarHolidays",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowCalendarHolidayUiTest::RunTest(const FString&)
{
    FString Path;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open 12340 UI data"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Path) && Mpq.Initialize(Path))) return false;
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
    if (!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);

    FWowLuaVM Lua;
    if (!Lua.Initialize()) return false;
    FWowFrameManager Frames;
    FWowEventSystem Events;
    FWowAssetCache Assets;
    FWowLuaContext Context;
    const TStrongObjectPtr<UCanvasPanel> Canvas(NewObject<UCanvasPanel>());
    const TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& Packets = Connection->PacketHandler;
    Packets.RealmClock.Emplace(FWowRealmClock{0, 0.f, FPlatformTime::Seconds(), FDateTime(2026, 12, 30)});
    int32 Requests = 0;
    Packets.OnSendPacket.BindLambda([&](uint32, const TArray<uint8>&) { ++Requests; });
    auto& Personal = Packets.Calendar.Events.AddDefaulted_GetRef();
    Personal.Id = 12;
    Personal.Title = TEXT("QA ordinary event");
    Personal.Start = FDateTime(2027, 1, 3, 10);
    Personal.Invitation.Emplace();
    Packets.Calendar.Lockouts.Add({533, 0, 42, FDateTime(2027, 1, 3, 18)});

    Context.ConnectionManager = Connection.Get();
    Context.FrameManager = &Frames;
    Context.EventSystem = &Events;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT
    {
        Lua.ExecuteString(TEXT("if QAOldCalendarFilters then for name,value in pairs(QAOldCalendarFilters) do SetCVar(name,value) end end"));
        WowLuaApi::ClearContext(Lua.GetState());
        Lua.Shutdown();
    };
    Events.SetLuaVM(&Lua);
    Events.SetFrameManager(&Frames);
    Frames.SetEventSystem(&Events);
    Frames.SetMpqManager(&Mpq);
    Frames.SetAssetCache(&Assets);
    Frames.Initialize(Canvas.Get());
    Events.CreateFrameObject(Frames.FindFrame(TEXT("UIParent")), TEXT("UIParent"));

    if (!Lua.ExecuteString(TEXT("StaticPopupDialogs, UIMenus, UIPanelWindows = {}, {}, {}"))) return false;
    for (const TCHAR* File : {TEXT("Interface\\FrameXML\\GlobalStrings.lua"), TEXT("Interface\\FrameXML\\Constants.lua"),
        TEXT("Interface\\AddOns\\Blizzard_Calendar\\Blizzard_Calendar.lua")})
    {
        TArray<uint8> Bytes;
        if (!TestTrue(File, Mpq.ReadFile(File, Bytes) && Lua.ExecuteBuffer(Bytes, File))) return false;
    }

    if (!TestTrue(TEXT("Stock filters and shared day indices with personal events and lockouts"), Lua.ExecuteString(TEXT(R"LUA(
        assert(GetCVarDefault("calendarShowWeeklyHolidays") == "1")
        assert(GetCVarDefault("calendarShowDarkmoon") == "1")
        assert(GetCVarDefault("calendarShowBattlegrounds") == "0")
        QAOldCalendarFilters = {}
        for _, name in ipairs({"calendarShowWeeklyHolidays", "calendarShowDarkmoon", "calendarShowLockouts"}) do
            QAOldCalendarFilters[name] = GetCVar(name)
            SetCVar(name, "1")
        end
        CalendarSetAbsMonth(1, 2027)
        function QAHolidayIndex(month, day, name)
            for i = 1, CalendarGetNumDayEvents(month, day) do
                local title, _, _, kind = CalendarGetDayEvent(month, day, i)
                if title == name and kind == "HOLIDAY" then return i end
            end
        end
        local weekly = assert(QAHolidayIndex(0, 3, "Stranglethorn Fishing Extravaganza"))
        assert(weekly > 1 and CalendarGetDayEvent(0, 3, 1) == "QA ordinary event")
        assert(CalendarGetFirstPendingInvite(0, 3) == 1)
        local _, hour, minute, kind, sequence, _, texture, _, _, _, _, _, first, days =
            CalendarGetDayEvent(0, 3, weekly)
        assert(hour == 14 and minute == 0 and kind == "HOLIDAY" and sequence == "" and first == 1 and days == 1)
        assert(texture == "Calendar_FishingExtravaganza" and select("#", CalendarGetDayEvent(0, 3, weekly)) == 15)
        local raids = CalendarGetNumDayEvents(0, 3)
        assert(raids > weekly and select(2, CalendarGetRaidInfo(0, 3, raids)) == "RAID_LOCKOUT")
        assert(CalendarGetHolidayInfo(0, 3, 1) == nil and select("#", CalendarGetHolidayInfo(0, 3, 1)) == 3)
        assert(QAHolidayIndex(0, 2, "Kalu'ak Fishing Derby"))
        SetCVar("calendarShowWeeklyHolidays", "0")
        assert(not QAHolidayIndex(0, 3, "Stranglethorn Fishing Extravaganza"))
        assert(not QAHolidayIndex(0, 2, "Kalu'ak Fishing Derby"))
        assert(CalendarGetNumDayEvents(0, 3) == raids - 1)
        assert(select(2, CalendarGetRaidInfo(0, 3, raids - 1)) == "RAID_LOCKOUT")
        SetCVar("calendarShowWeeklyHolidays", "1")

        CalendarFrame = CreateFrame("Frame", "CalendarFrame", UIParent)
        CalendarContextMenu = CreateFrame("Frame", "CalendarContextMenu", CalendarFrame)
        CalendarEventFrameBlocker = CreateFrame("Frame", "CalendarEventFrameBlocker", CalendarFrame)
        CalendarViewHolidayFrame = CreateFrame("Frame", "CalendarViewHolidayFrame", CalendarFrame)
        CalendarViewHolidayTitleFrame = CreateFrame("Frame", "CalendarViewHolidayTitleFrame", CalendarViewHolidayFrame)
        CalendarViewHolidayTitleFrameBackgroundMiddle =
            CalendarViewHolidayTitleFrame:CreateTexture("CalendarViewHolidayTitleFrameBackgroundMiddle", "ARTWORK")
        CalendarViewHolidayTitleFrameText =
            CalendarViewHolidayTitleFrame:CreateFontString("CalendarViewHolidayTitleFrameText", "ARTWORK")
        CalendarViewHolidayDescription = CalendarViewHolidayFrame:CreateFontString("CalendarViewHolidayDescription", "ARTWORK")
        CalendarViewHolidayInfoTexture = CalendarViewHolidayFrame:CreateTexture("CalendarViewHolidayInfoTexture", "ARTWORK")
        CalendarViewHolidayTitleFrameText:SetFont("Fonts\\FRIZQT__.TTF", 12)
        CalendarViewHolidayDescription:SetFont("Fonts\\FRIZQT__.TTF", 12)
        CalendarViewHolidayFrame:Hide()
        CalendarViewHolidayFrame:SetScript("OnShow", CalendarViewHolidayFrame_OnShow)
        CalendarFrame:SetScript("OnEvent", CalendarFrame_OnEvent)
        CalendarFrame:RegisterEvent("CALENDAR_OPEN_EVENT")

        CalendarOpenEvent(0, 3, weekly)
        local month, day, index = CalendarGetEventIndex()
        assert(month == 0 and day == 3 and index == weekly and CalendarEventGetCalendarType() == "HOLIDAY")
        assert(CalendarViewHolidayFrame:IsShown() and CalendarFrame.eventFrame == CalendarViewHolidayFrame)
        local name, description = CalendarGetHolidayInfo(month, day, index)
        assert(CalendarViewHolidayTitleFrameText:GetText() == name)
        assert(#description > 0 and CalendarViewHolidayDescription:GetText() == description)
        CalendarContextSelectEvent(month, day, index)
        assert(select(3, CalendarContextGetEventIndex()) == index and not CalendarContextEventCanEdit(month, day, index))
        SetCVar("calendarShowWeeklyHolidays", "0")
        assert(CalendarGetEventIndex() == nil and CalendarContextGetEventIndex() == nil)
        CalendarCloseEvent()
        assert(CalendarEventGetCalendarType() == nil)
        -- Warm the DBC cache before delivering the server snapshot.
        CalendarGetNumDayEvents(0, 1)
    )LUA")))) return false;

    FWowHolidayOverride Winter;
    Winter.Id = 141;
    Winter.Region = 1;
    Winter.FilterType = -1;
    Winter.Dates[0] = 0x1AB39000;
    Winter.Duration[0] = 432;
    Winter.Flags[0] = 3;
    Winter.Texture = TEXT("Calendar_QAWinterVeil");
    Packets.Calendar.HolidayOverrides.Add(Winter.Id, Winter);
    FWowHolidayOverride Faire;
    Faire.Id = 375;
    Faire.Region = 1;
    Faire.FilterType = 1;
    Faire.Dates[0] = 0x1B002800;
    Faire.Duration[0] = 48;
    Faire.Duration[1] = 168;
    Faire.Flags[1] = 3;
    Faire.Texture = TEXT("Calendar_DarkmoonFaireMulgore");
    Packets.Calendar.HolidayOverrides.Add(Faire.Id, Faire);
    ++Packets.Calendar.HolidayRevision;

    const bool bUpdated = TestTrue(TEXT("Server revision refreshes both months and preserves exclusive midnight and distinct filters"),
        Lua.ExecuteString(TEXT(R"LUA(
            local first = assert(QAHolidayIndex(-1, 15, "Feast of Winter Veil"))
            local last = assert(QAHolidayIndex(0, 1, "Feast of Winter Veil"))
            local _, hour, minute, _, sequence, _, texture, _, _, _, _, _, pos, days = CalendarGetDayEvent(-1, 15, first)
            assert(hour == 0 and minute == 1 and sequence == "START" and pos == 1 and days == 18)
            assert(texture == "Calendar_QAWinterVeil")
            local _, endHour, endMinute, _, endSequence, _, _, _, _, _, _, _, endPos, endDays = CalendarGetDayEvent(0, 1, last)
            assert(endHour == 23 and endMinute == 59 and endSequence == "END" and endPos == endDays and endDays == 18)
            assert(not QAHolidayIndex(0, 2, "Feast of Winter Veil"))
            assert(not QAHolidayIndex(0, 2, "Darkmoon Faire") and QAHolidayIndex(0, 3, "Darkmoon Faire"))
            SetCVar("calendarShowDarkmoon", "0")
            SetCVar("calendarShowWeeklyHolidays", "1")
            assert(not QAHolidayIndex(0, 3, "Darkmoon Faire") and QAHolidayIndex(0, 3, "Stranglethorn Fishing Extravaganza"))
        )LUA")));
    return bUpdated && TestEqual(TEXT("Showing a holiday does not send calendar details or mutations"), Requests, 0);
}
#endif
