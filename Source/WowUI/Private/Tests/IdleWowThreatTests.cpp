#include "Misc/AutomationTest.h"
#include "Components/CanvasPanel.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"
#include "WowFrameManager.h"
#include "WowLuaVM.h"
#include "../LuaApi/LuaApiRegistry.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowThreatTest, "WowUnreal.Hud.ThreatSituation",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowThreatTest::RunTest(const FString&)
{
    FWowLuaVM Lua;
    Lua.Initialize();
    FWowFrameManager Frames;
    FWowEventSystem Events;
    FWowLuaContext Context;
    const TStrongObjectPtr<UCanvasPanel> Canvas(NewObject<UCanvasPanel>());
    const TStrongObjectPtr<UWowConnectionManager> Net(NewObject<UWowConnectionManager>());
    auto& Handler = Net->PacketHandler;
    Context.ConnectionManager = Net.Get();
    Context.EntityManager = &Handler.EntityManager;
    Context.FrameManager = &Frames;
    Context.EventSystem = &Events;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    Events.SetLuaVM(&Lua);
    Events.SetFrameManager(&Frames);
    Frames.SetEventSystem(&Events);
    Frames.Initialize(Canvas.Get());
    Handler.EntityManager.LocalPlayerGuid = 1;
    Handler.EntityManager.PromoteToTyped(1, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Handler.EntityManager.PromoteToTyped(2, WowTypeMask::OBJECT | WowTypeMask::UNIT);
    Net->SendSetSelection(2);
    Context.FocusGuid = 2;

    TestTrue(TEXT("Stock threat functions initially return no values"), Lua.ExecuteString(TEXT(R"LUA(
        assert(select('#',UnitThreatSituation('player'))==0)
        assert(select('#',UnitDetailedThreatSituation('player','target'))==0)
        assert(IsThreatWarningEnabled()==1)
        ThreatList,ThreatSituation={},{}
        local probe=CreateFrame('Frame')
        probe:RegisterEvent('UNIT_THREAT_LIST_UPDATE')
        probe:RegisterEvent('UNIT_THREAT_SITUATION_UPDATE')
        probe:SetScript('OnEvent',function(_,event,unit)
            local seen=event=='UNIT_THREAT_LIST_UPDATE' and ThreatList or ThreatSituation
            local token=unit or 'settings'
            seen[token]=(seen[token] or 0)+1
        end)
    )LUA")));

    Handler.HandlePacket(WowOpcode::SMSG_HIGHEST_THREAT_UPDATE, {1, 2, 1, 1, 1, 0, 0, 0, 1, 1, 0xC4, 9, 0, 0});
    WowLuaApi::UpdateThreatEvents(Lua.GetState());
    WowLuaApi::UpdateThreatEvents(Lua.GetState());
    TestTrue(TEXT("Normal Lua reports the selected tank, raw wire amount and stock token events"), Lua.ExecuteString(TEXT(R"LUA(
        local tank,status,scaled,raw,value=UnitDetailedThreatSituation('player','target')
        assert(tank==1 and status==3 and scaled==100 and raw==255 and value==2500)
        assert(UnitThreatSituation('player')==3 and UnitThreatSituation('player','focus')==3)
        assert(ThreatList.target==1 and ThreatList.focus==1 and ThreatList.player==nil)
        assert(ThreatSituation.player==1 and ThreatSituation.target==nil)
        assert(ThreatList.settings==1 and ThreatSituation.settings==1)
        local r,g,b=GetThreatStatusColor(3)
        assert(r==1 and g==0 and b==0)
    )LUA")));
    TestTrue(TEXT("Threat display preference follows the stock dropdown mode"), Lua.ExecuteString(TEXT(R"LUA(
        SetCVar('threatWarning','2')
        assert(IsThreatWarningEnabled()==nil)
        assert(UnitThreatSituation('player')==3)
    )LUA")));
    WowLuaApi::UpdateThreatEvents(Lua.GetState());
    TestTrue(TEXT("A display preference change refreshes stock frames"), Lua.ExecuteString(TEXT(
        "assert(ThreatList.settings==2 and ThreatSituation.settings==2); SetCVar('threatWarning','3')")));

    Handler.HandlePacket(WowOpcode::SMSG_THREAT_CLEAR, {1, 2});
    WowLuaApi::UpdateThreatEvents(Lua.GetState());
    TestTrue(TEXT("Clearing the list invalidates all queries and sends one more signal per unit token"), Lua.ExecuteString(TEXT(R"LUA(
        assert(select('#',UnitThreatSituation('player'))==0)
        assert(select('#',UnitDetailedThreatSituation('player','target'))==0)
        assert(ThreatList.target==2 and ThreatList.focus==2 and ThreatSituation.player==2)
    )LUA")));
    WowLuaApi::ClearContext(Lua.GetState());
    return true;
}

#endif
