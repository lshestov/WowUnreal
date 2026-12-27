#include "Misc/AutomationTest.h"
#include "WowEventSystem.h"
#include "WowLuaVM.h"
#include "../LuaApi/LuaApiRegistry.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowFrameSubscriptionTest, "WowUnreal.Hud.FrameEventSubscriptions",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowFrameSubscriptionTest::RunTest(const FString&)
{
    FWowLuaVM Lua;
    Lua.Initialize();
    FWowEventSystem Events;
    FWowLuaContext Context;
    Context.EventSystem = &Events;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    Events.SetLuaVM(&Lua);
    Events.CreateFrameObject(1, TEXT("TraceFrame"));
    Events.CreateFrameObject(2, TEXT("ChatProbe"));
    if (!TestTrue(TEXT("Register for all events and retain an independent named subscriber"), Lua.ExecuteString(TEXT(R"LUA(
        local eventName = "CHAT_MSG_BN_CONVERSATION"
        assert(not TraceFrame:IsEventRegistered(eventName))
        ChatProbe:RegisterEvent(eventName)
        TraceFrame:RegisterEvent(eventName)
        TraceFrame:RegisterAllEvents()
        TraceFrame:RegisterEvent(eventName)
        assert(TraceFrame:IsEventRegistered(eventName))
        assert(TraceFrame:IsEventRegistered("PLAYER_MONEY"))
        assert(not ChatProbe:IsEventRegistered("PLAYER_MONEY"))
        traceCount, chatCount = 0, 0
        ChatProbe:SetScript("OnEvent", function(self, name)
            assert(self == ChatProbe and name == eventName)
            chatCount = chatCount + 1
        end)
        TraceFrame:SetScript("OnEvent", function(self, name, value)
            assert(self == TraceFrame and name == event)
            traceCount = traceCount + 1
            if name == eventName then
                self:UnregisterEvent(name)
            else
                assert(name == "PLAYER_MONEY" and value == 12 and arg1 == value)
                self:UnregisterAllEvents()
            end
        end)
    )LUA")))) return false;

    const FString Chat = TEXT("CHAT_MSG_BN_CONVERSATION");
    Events.FireEvent(Chat);
    Events.FireEvent(Chat);
    if (!TestTrue(TEXT("No duplicate delivery and no cross-frame unsubscribe"), Lua.ExecuteString(TEXT(R"LUA(
        assert(traceCount == 1 and chatCount == 2)
        assert(not TraceFrame:IsEventRegistered("CHAT_MSG_BN_CONVERSATION"))
        assert(TraceFrame:IsEventRegistered("PLAYER_MONEY"))
        TraceFrame:RegisterEvent("CHAT_MSG_BN_CONVERSATION")
        assert(TraceFrame:IsEventRegistered("CHAT_MSG_BN_CONVERSATION"))
    )LUA")))) return false;
    Events.FireEvent(Chat);
    Events.FireEventNumbers(TEXT("PLAYER_MONEY"), {12.0});
    Events.FireEventNumbers(TEXT("PLAYER_MONEY"), {12.0});
    Events.FireEvent(Chat);
    return TestTrue(TEXT("Typed payload, in-callback stop and fresh registration"), Lua.ExecuteString(TEXT(R"LUA(
        assert(traceCount == 3 and chatCount == 4)
        assert(not TraceFrame:IsEventRegistered("PLAYER_MONEY"))
        TraceFrame:RegisterAllEvents()
        TraceFrame:UnregisterEvent("PLAYER_MONEY")
        assert(not TraceFrame:IsEventRegistered("PLAYER_MONEY"))
        TraceFrame:RegisterAllEvents()
        assert(TraceFrame:IsEventRegistered("PLAYER_MONEY"))
        TraceFrame:UnregisterAllEvents()
        TraceFrame:RegisterEvent("PLAYER_MONEY")
        assert(TraceFrame:IsEventRegistered("PLAYER_MONEY"))
        assert(not TraceFrame:IsEventRegistered("CHAT_MSG_BN_CONVERSATION"))
        assert(ChatProbe:IsEventRegistered("CHAT_MSG_BN_CONVERSATION"))
    )LUA")));
}
#endif
