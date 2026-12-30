#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
#include "HAL/PlatformTime.h"
#include "Misc/ScopeExit.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowLuaVM.h"
#include "../LuaApi/LuaApiRegistry.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowQuestResetTimeLuaTest, "WowUnreal.Hud.QuestResetTime",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowQuestResetTimeLuaTest::RunTest(const FString&)
{
    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Initialize Lua"), Lua.Initialize())) return false;

    FWowLuaContext Context;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); };
    TestTrue(TEXT("The stock hover function can read a number offline"), Lua.ExecuteString(TEXT(
        "assert(select('#', GetQuestResetTime()) == 1 and GetQuestResetTime() == 0)")));

    const TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    Context.ConnectionManager = Connection.Get();
    auto& Handler = Connection->PacketHandler;
    Handler.StartQuestResetTimer(FPlatformTime::Seconds());
    TestTrue(TEXT("Before the first answer the Lua value is zero"),
        Lua.ExecuteString(TEXT("assert(GetQuestResetTime() == 0)")));

    Handler.HandlePacket(0x01CF, {0x00,0xF1,0x53,0x65, 0x10,0x0E,0,0});
    TestTrue(TEXT("Lua sees the same server-backed seconds used by the stock tooltip"),
        Lua.ExecuteString(TEXT("local value = GetQuestResetTime(); assert(value > 3590 and value <= 3600)")));
    Handler.ResetQuestResetTimer();
    TestTrue(TEXT("The old timer is discarded at session reset"),
        Lua.ExecuteString(TEXT("assert(GetQuestResetTime() == 0)")));
    return true;
}

#endif
