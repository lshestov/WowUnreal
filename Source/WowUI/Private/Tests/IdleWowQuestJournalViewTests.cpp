#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
#include "Formats/Dbc/DbcStore.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/ScopeExit.h"
#include "Mpq/MpqManager.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowLuaVM.h"
#include "../LuaApi/LuaApiRegistry.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowQuestJournalViewTest, "WowUnreal.Hud.QuestJournalView",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowQuestJournalViewTest::RunTest(const FString&)
{
    FString DataPath;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open the 12340 game data"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath) && Mpq.Initialize(DataPath))) return false;
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
    if (!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);
    if (!TestTrue(TEXT("Read both zone and quest sort DBC titles"),
        Dbc.AreaTable().GetById(12) && Dbc.AreaTable().GetById(40) && Dbc.MapUi().QuestSortName(141))) return false;

    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Initialize Lua"), Lua.Initialize())) return false;
    FWowLuaContext Context;
    const TStrongObjectPtr<UWowConnectionManager> Net(NewObject<UWowConnectionManager>());
    auto& Packets = Net->PacketHandler;
    Context.ConnectionManager = Net.Get();
    Context.EntityManager = &Packets.EntityManager;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); };
    Packets.CurrentMapId = 0;
    Packets.EntityManager.LocalPlayerGuid = 1;
    auto& Player = Packets.EntityManager.PromoteToTyped(1, WowTypeMask::PLAYER);
    Player.SetField(UnitField::LEVEL, 20);

    const auto Quest = [&Packets](uint32 Id, int32 Zone, int32 Level, const TCHAR* Title)
    {
        Packets.QuestLog.AddDefaulted_GetRef().QuestId = Id;
        auto& Template = Packets.QuestTemplates.Add(Id);
        Template.Id = Id;
        Template.Zone = Zone;
        Template.Level = Level;
        Template.Title = Title;
        Template.CreatureId[0] = 6;
        Template.CreatureCount[0] = 1;
    };
    Quest(151, 40, 14, TEXT("Poor Old Blanchy"));
    Quest(62, 12, 7, TEXT("The Fargodeep Mine"));
    Quest(54, 12, 5, TEXT("Report to Goldshire"));
    Quest(1788, -141, -1, TEXT("The Tome of Divinity"));
    const auto Poi = [&Packets](uint32 Id, uint32 Map, uint32 Floor, int32 X)
    {
        auto& Row = Packets.QuestPois.FindOrAdd(Id).AddDefaulted_GetRef();
        Row.MapId = Map;
        Row.Floor = Floor;
        Row.Objective = 0;
        Row.Points.Add({X, 0});
    };
    Poi(62, 0, 0, 50);
    Poi(62, 0, 1, 200);
    Poi(54, 0, 0, 200);
    Poi(151, 1, 0, 0); // Quest without a usable POI on the current map.
    Player.Movement.Position = FVector(0, 0, 0);

    TestTrue(TEXT("Group headers and tracker indexes share the same journal rows"),
        Lua.ExecuteString(TEXT(R"LUA(
            function Row(id)
                for i=1,50 do if select(9,GetQuestLogTitle(i))==id then return i end end
            end
            function Watch(slot) return select(9,GetQuestLogTitle(GetQuestIndexForWatch(slot))) end
            function Header(name)
                for i=1,GetNumQuestLogEntries() do
                    local title,_,_,_,header=GetQuestLogTitle(i)
                    if header and title==name then return i end
                end
            end
            local visible,total=GetNumQuestLogEntries()
            assert(visible==7 and total==4 and Header('Elwynn Forest') and Header('Westfall') and Header('Paladin'))
            assert(Row(54)<Row(62) and GetQuestSortIndex(Row(151))==Header('Westfall'))
            SelectQuestLogEntry(Row(151))
            local old=GetQuestLogSelection()
            CollapseQuestHeader(Header('Westfall'))
            assert(GetNumQuestLogEntries()==6 and select(2,GetNumQuestLogEntries())==4)
            assert(Row(151)>GetNumQuestLogEntries() and select(6,GetQuestLogTitle(Header('Westfall'))))
            assert(GetQuestLogSelection()==Row(151) and GetQuestIndexForWatch(GetQuestWatchIndex(Row(151)))==Row(151))
            assert(not GetQuestLink(Header('Westfall')) and GetQuestLogSpecialItemInfo(Header('Westfall'))==nil)
            ExpandQuestHeader(GetQuestSortIndex(GetQuestIndexForWatch(GetQuestWatchIndex(Row(151)))))
            assert(GetNumQuestLogEntries()==7 and GetQuestLogSelection()==old)
            CollapseQuestHeader(0); assert(GetNumQuestLogEntries()==3)
            ExpandQuestHeader(0); assert(GetNumQuestLogEntries()==7)
        )LUA")));

    TestTrue(TEXT("Tracker manual moves survive journal reordering and sort by effective quest difficulty"),
        Lua.ExecuteString(TEXT(R"LUA(
            OldSort=GetCVar('trackerSorting')
            SetCVar('trackerSorting','0')
            assert(Watch(1)==151 and Watch(2)==62 and Watch(3)==54 and Watch(4)==1788)
            assert(SortQuestWatches()==false)
            ShiftQuestWatches(4,1); assert(Watch(1)==1788 and Watch(2)==151 and Watch(4)==54)
            ShiftQuestWatches(1,3); assert(Watch(1)==151 and Watch(2)==62 and Watch(3)==1788)
            ShiftQuestWatches(0,4); ShiftQuestWatches(1,5); assert(Watch(1)==151)
            CollapseQuestHeader(Header('Westfall'))
            assert(Watch(1)==151 and Watch(2)==62)
            RemoveQuestWatch(Row(62)); assert(GetNumQuestWatches()==3 and not IsQuestWatched(Row(62)))
            AddQuestWatch(Row(62)); assert(GetNumQuestWatches()==4 and Watch(4)==62)
            SetCVar('trackerSorting','2'); assert(SortQuestWatches() and Watch(1)==1788 and Watch(4)==54)
            SetCVar('trackerSorting','3'); assert(SortQuestWatches() and Watch(1)==54 and Watch(4)==1788)
            SetCVar('trackerSorting','1')
            assert(SortQuestWatches() and Watch(1)==62 and Watch(2)==54 and not SortQuestWatches())
        )LUA")));
    Player.Movement.Position = FVector(198, 0, 0);
    TestTrue(TEXT("Nearby sorting uses the live map, player location and closest floor"),
        Lua.ExecuteString(TEXT("assert(SortQuestWatches() and Watch(1)==54 and Watch(2)==62)")));
    TestTrue(TEXT("Restore the prior tracker sorting value"),
        Lua.ExecuteString(TEXT("SetCVar('trackerSorting', OldSort)")));
    return true;
}
#endif
