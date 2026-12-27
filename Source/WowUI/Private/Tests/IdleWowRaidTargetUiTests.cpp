#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
#include "../LuaApi/LuaApiRegistry.h"
#include "Components/CanvasPanel.h"
#include "Misc/ScopeExit.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"
#include "WowFrameManager.h"
#include "WowLuaVM.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowRaidTargetUiTest, "WowUnreal.Hud.RaidTargetSymbols",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowRaidTargetUiTest::RunTest(const FString&)
{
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
    constexpr uint64 Creature = 0xF130000039000004;
    Entities.LocalPlayerGuid = 1;
    Entities.PromoteToTyped(1, WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Entities.PromoteToTyped(Creature, WowTypeMask::UNIT);
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Entities;
    Context.EventSystem = &Events;
    Context.FrameManager = &Frames;
    Context.FocusGuid = Creature;
    Events.SetLuaVM(&Lua);
    Events.SetFrameManager(&Frames);
    Frames.SetEventSystem(&Events);
    Frames.Initialize(Canvas.Get());
    Events.CreateFrameObject(Frames.FindFrame(TEXT("UIParent")), TEXT("UIParent"));

    TestTrue(TEXT("Local symbols are visible inside the stock raid-target event"),
        Lua.ExecuteString(TEXT(R"LUA(
            marks = 0
            local f = CreateFrame('Frame', nil, UIParent)
            f:RegisterEvent('RAID_TARGET_UPDATE')
            f:SetScript('OnEvent', function()
                marks = marks + 1
                last = GetRaidTargetIndex('focus')
            end)
            assert(GetRaidTargetIndex(nil) == nil)
            SetRaidTarget('focus', 8)
            assert(marks == 1 and last == 8 and GetRaidTargetIndex('focus') == 8)
            SetRaidTarget('focus', 1)
            assert(marks == 2 and last == 1 and GetRaidTargetIndex('focus') == 1)
            SetRaidTarget('player', 1)
            assert(marks == 3 and last == nil and GetRaidTargetIndex('player') == 1)
            SetRaidTarget('player', 0)
            assert(marks == 4 and GetRaidTargetIndex('player') == nil)
            SetRaidTarget('focus', 1)
            SetRaidTarget('focus', 1)
            assert(marks == 6 and last == nil and GetRaidTargetIndex('focus') == nil)
            SetRaidTarget('focus', 0)
            SetRaidTarget('focus', 1.5)
            assert(marks == 7 and last == 1)
            SetRaidTarget('focus', 9)
            assert(marks == 8 and last == nil and not pcall(SetRaidTarget, 'focus'))
        )LUA")));

    Handler.GroupInfo.MemberCount = 2;
    Handler.GroupInfo.LeaderGuid = 1;
    const FDelegateHandle Routed = Handler.OnOpcodeReceived.AddLambda([&Events](uint16 Opcode) {
        const FString Event = FWowEventSystem::OpcodeToEvent(Opcode);
        if (!Event.IsEmpty()) Events.FireEvent(Event);
    });
    ON_SCOPE_EXIT { Handler.OnOpcodeReceived.Remove(Routed); };
    TestTrue(TEXT("Group requests leave the local state unchanged until there is a server packet"),
        Lua.ExecuteString(TEXT("SetRaidTarget('focus', 4); assert(marks == 8 and GetRaidTargetIndex('focus') == nil)")));

    auto Update = [&Handler](uint8 Icon, uint64 Guid) {
        TArray<uint8> Packet{0, 1, 0, 0, 0, 0, 0, 0, 0, Icon};
        for (int32 Byte = 0; Byte < 8; ++Byte) Packet.Add(static_cast<uint8>(Guid >> (8 * Byte)));
        Handler.HandlePacket(WowOpcode::MSG_RAID_TARGET_UPDATE, Packet);
    };
    Update(3, Creature);
    TestTrue(TEXT("The stock event sees the acknowledged one-based symbol"),
        Lua.ExecuteString(TEXT("assert(marks == 9 and last == 4); SetRaidTarget('focus', 0); assert(marks == 9 and last == 4)")));
    Update(3, 0);
    TestTrue(TEXT("The server clears the symbol and notifies the stock frame"),
        Lua.ExecuteString(TEXT("assert(marks == 10 and last == nil and GetRaidTargetIndex('focus') == nil)")));
    return true;
}
#endif
