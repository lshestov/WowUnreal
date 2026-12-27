#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
#include "../LuaApi/LuaApiRegistry.h"
#include "Components/CanvasPanel.h"
#include "Formats/Dbc/DbcStore.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/ScopeExit.h"
#include "Mpq/MpqManager.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"
#include "WowFrameManager.h"
#include "WowLuaVM.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowRaidPulloutVehicleTest, "WowUnreal.Hud.RaidPulloutVehicle",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowRaidPulloutVehicleTest::RunTest(const FString&)
{
    constexpr uint16 PartyMemberStatsFull = 0x02F2;
    FString Path;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open original build-12340 vehicle tables"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Path) && Mpq.Initialize(Path))) return false;
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
    if (!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);

    TStrongObjectPtr<UWowConnectionManager> Connection{NewObject<UWowConnectionManager>()};
    TStrongObjectPtr<UCanvasPanel> Canvas{NewObject<UCanvasPanel>()};
    FWowFrameManager Frames;
    FWowEventSystem Events;
    FWowLuaContext Context;
    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Initialize Lua"), Lua.Initialize(false))) return false;
    WowLuaApi::RegisterAll(Lua.GetState());
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); };

    auto& Handler = Connection->PacketHandler;
    auto& Entities = Handler.EntityManager;
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Entities;
    Context.EventSystem = &Events;
    Context.FrameManager = &Frames;
    Events.SetLuaVM(&Lua);
    Events.SetFrameManager(&Frames);
    Frames.SetEventSystem(&Events);
    Frames.Initialize(Canvas.Get());
    Events.CreateFrameObject(Frames.FindFrame(TEXT("UIParent")), TEXT("UIParent"));

    constexpr uint64 BaseGuid = 0xF150000042000004;
    constexpr uint64 PetGuid = 0xF140000043000005;
    Entities.LocalPlayerGuid = 1;
    auto& Owner = Entities.PromoteToTyped(1, WowTypeMask::UNIT | WowTypeMask::PLAYER);
    auto& Peer = Entities.PromoteToTyped(2, WowTypeMask::UNIT | WowTypeMask::PLAYER);
    auto& Base = Entities.PromoteToTyped(BaseGuid, WowTypeMask::UNIT);
    Entities.PromoteToTyped(PetGuid, WowTypeMask::UNIT);
    auto& Group = Handler.GroupInfo;
    Group.MemberCount = 2;
    Group.LeaderGuid = 1;
    Group.GroupType = 1;
    auto& Member = Group.Members.AddDefaulted_GetRef();
    Member.Guid = 2;
    Member.Status = 1;
    auto& Remote = Handler.RemoteGroupMembers.Add(2);
    Remote.Player.Guid = 2;
    Remote.Player.TypeMask = WowTypeMask::UNIT | WowTypeMask::PLAYER;
    Remote.Status = 1;

    const auto SetGuid = [](FWowEntity& Entity, uint16 Field, uint64 Guid) {
        Entity.SetField(Field, static_cast<uint32>(Guid));
        Entity.SetField(Field + 1, static_cast<uint32>(Guid >> 32));
    };
    SetGuid(Peer, UnitField::SUMMON, PetGuid);
    Context.FocusGuid = BaseGuid;
    TestTrue(TEXT("Ordinary raid members have a boolean false and preserve their pet"),
        Lua.ExecuteString(TEXT(R"LUA(
            events = {}
            bars = { UNIT_HEALTH = {}, UNIT_MANA = {} }
            local f = CreateFrame('Frame', nil, UIParent)
            f:RegisterEvent('UNIT_HEALTH')
            f:RegisterEvent('UNIT_MANA')
            f:RegisterEvent('UNIT_ENTERED_VEHICLE')
            f:RegisterEvent('UNIT_EXITED_VEHICLE')
            f:SetScript('OnEvent', function(_, event, unit, hasVehicleUI, skin)
                if bars[event] then
                    bars[event][unit] = true
                    return
                end
                events[#events + 1] = {event, unit, hasVehicleUI, skin, UnitTargetsVehicleInRaidUI(unit)}
            end)
            assert(UnitTargetsVehicleInRaidUI('raid2') == false and UnitTargetsVehicleInRaidUI(nil) == false)
            normalPet = assert(UnitGUID('raidpet2'))
            assert(UnitGUID('partypet1') == normalPet)
        )LUA")));
    WowLuaApi::UpdateGroupState(Lua.GetState());

    SetGuid(Peer, UnitField::CHARM, BaseGuid);
    Peer.Movement.TransportGuid = BaseGuid;
    Peer.Movement.TransportSeat = 0;
    Base.VehicleId = 509; // Isle of Conquest Demolisher, VehicleSeat row 5766.
    WowLuaApi::UpdateGroupState(Lua.GetState());
    TestTrue(TEXT("A real vehicle with a UI and no FlagsB 0x8 cannot replace a raid row"),
        Lua.ExecuteString(TEXT(R"LUA(
            assert(UnitHasVehicleUI('raid2') == true and UnitTargetsVehicleInRaidUI('raid2') == false)
            assert(UnitGUID('raidpet2') == UnitGUID('focus') and UnitGUID('partypet1') == UnitGUID('focus'))
            assert(#events == 2 and events[1][1] == 'UNIT_ENTERED_VEHICLE' and events[1][2] == 'party1')
            assert(events[1][3] == true and type(events[1][4]) == 'string' and events[2][2] == 'raid2')
        )LUA")));

    Base.VehicleId = 335; // Salvaged Chopper, VehicleSeat row 3005 has FlagsB 0x8.
    SetGuid(Owner, UnitField::CHARM, BaseGuid);
    Owner.Movement.TransportGuid = BaseGuid;
    Owner.Movement.TransportSeat = 0;
    WowLuaApi::UpdateGroupState(Lua.GetState());
    TestTrue(TEXT("Seat bit applies to the actual rider and feeds raid row aliases"),
        Lua.ExecuteString(TEXT(R"LUA(
            assert(UnitTargetsVehicleInRaidUI('player') == true and UnitTargetsVehicleInRaidUI(nil) == false)
            assert(UnitTargetsVehicleInRaidUI('raid2') == true and UnitTargetsVehicleInRaidUI('party1') == true)
            assert(UnitGUID('raidpet1') == UnitGUID('focus'))
            assert(events[3][2] == 'party1' and events[3][5] == true and events[4][2] == 'raid2')
            assert(events[5][2] == 'raid1')
            assert(bars.UNIT_HEALTH.raid2 and bars.UNIT_MANA.raid2)
        )LUA")));

    Entities.Remove(2);
    // SMSG_PARTY_MEMBER_STATS_FULL, packed GUID 2, STATUS | VEHICLE_SEAT, online, DBC row 3005.
    Handler.HandlePacket(PartyMemberStatsFull, {0, 1, 2, 1, 0, 8, 0, 1, 0, 0xBD, 0x0B, 0, 0});
    WowLuaApi::UpdateGroupState(Lua.GetState());
    TestTrue(TEXT("An unstreamed roster member uses the transmitted seat ID"),
        Lua.ExecuteString(TEXT("assert(UnitTargetsVehicleInRaidUI('raid2') == true and #events == 5)")));
    Handler.HandlePacket(PartyMemberStatsFull, {0, 1, 2, 1, 0, 0, 0, 1, 0});
    WowLuaApi::UpdateGroupState(Lua.GetState());
    TestTrue(TEXT("A new full snapshot without a seat drops stale vehicle state and raises exit once"),
        Lua.ExecuteString(TEXT(R"LUA(
            assert(UnitTargetsVehicleInRaidUI('raid2') == false and UnitHasVehicleUI('raid2') == false)
            assert(UnitGUID('raidpet2') == nil and #events == 7)
            assert(events[6][1] == 'UNIT_EXITED_VEHICLE' and events[6][2] == 'party1')
            assert(events[7][1] == 'UNIT_EXITED_VEHICLE' and events[7][2] == 'raid2')
        )LUA")));
    WowLuaApi::UpdateGroupState(Lua.GetState());
    TestTrue(TEXT("Repeated updates do not repeat alias vehicle events"),
        Lua.ExecuteString(TEXT("assert(#events == 7)")));
    return true;
}
#endif
