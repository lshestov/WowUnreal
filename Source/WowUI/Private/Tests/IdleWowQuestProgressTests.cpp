#include "Misc/AutomationTest.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowLuaVM.h"
#include "../LuaApi/LuaApiRegistry.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowQuestProgressTest, "WowUnreal.Hud.QuestProgress",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowQuestProgressTest::RunTest(const FString&)
{
    FWowLuaVM Lua;
    Lua.Initialize();
    FWowLuaContext Context;
    const TStrongObjectPtr<UWowConnectionManager> Net(NewObject<UWowConnectionManager>());
    auto& Packets = Net->PacketHandler;
    Context.ConnectionManager = Net.Get();
    Context.EntityManager = &Packets.EntityManager;
    WowLuaApi::SetContext(Lua.GetState(), &Context);

    TestTrue(TEXT("No completed quests before the first response"), Lua.ExecuteString(TEXT(R"LUA(
        assert(next(GetQuestsCompleted()) == nil)
        assert(select('#', QueryQuestsCompleted()) == 0)
    )LUA")));
    Packets.HandlePacket(0x0501, {2,0,0,0, 62,0,0,0, 0xfc,0x30,0,0});
    TestTrue(TEXT("Quest IDs are numeric keys and existing fields are retained"), Lua.ExecuteString(TEXT(R"LUA(
        local owned = {marker = 'retained', [62] = false}
        assert(GetQuestsCompleted(owned) == owned and owned.marker == 'retained')
        assert(owned[62] == true and owned[12540] == true and owned['62'] == nil)
        assert(GetQuestsCompleted(false)[62] == true)
    )LUA")));
    Packets.HandlePacket(0x0501, {0,0,0,0});
    TestTrue(TEXT("Server can clear a previously populated quest history"),
        Lua.ExecuteString(TEXT("assert(next(GetQuestsCompleted()) == nil)")));

    Packets.EntityManager.LocalPlayerGuid = 1;
    auto& Player = Packets.EntityManager.PromoteToTyped(1, WowTypeMask::PLAYER);
    constexpr uint16 FirstQuest = PlayerField::BASE + 0x000A;
    Player.SetField(FirstQuest, 62);
    Player.SetField(FirstQuest + 4, uint32(FDateTime::UtcNow().ToUnixTimestamp() + 120));
    Packets.RefreshQuestLog();
    TestTrue(TEXT("A running timer returns remaining seconds and a live quest state"), Lua.ExecuteString(TEXT(R"LUA(
        SelectQuestLogEntry(1)
        local left = GetQuestLogTimeLeft()
        assert(left > 100 and left < 120)
        assert(select('#', GetQuestTimers()) == 1 and math.abs(GetQuestTimers() - left) <= 1)
        assert(not IsCurrentQuestFailed())
    )LUA")));
    Packets.HandlePacket(0x0197, {62,0,0,0});
    Packets.RefreshQuestLog();
    TestTrue(TEXT("An expired timer is removed while the quest remains failed"), Lua.ExecuteString(TEXT(R"LUA(
        assert(IsCurrentQuestFailed() and select(7, GetQuestLogTitle(1)) == -1)
        assert(GetQuestLogTimeLeft() == nil and select('#', GetQuestTimers()) == 0)
    )LUA")));

    WowLuaApi::ClearContext(Lua.GetState());
    return true;
}
#endif
