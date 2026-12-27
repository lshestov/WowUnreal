#include "Misc/AutomationTest.h"
#include "WowEventSystem.h"
#include "WowLuaVM.h"
#include "../LuaApi/LuaApiRegistry.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
extern "C" {
#include "lua.h"
}

namespace
{
struct FScriptErrorFixture
{
    FWowLuaVM Lua;
    FWowEventSystem Events;
    FWowLuaContext Context;

    bool Initialize()
    {
        if (!Lua.Initialize())
        {
            return false;
        }
        Context.EventSystem = &Events;
        WowLuaApi::SetContext(Lua.GetState(), &Context);
        Events.SetLuaVM(&Lua);
        Events.CreateFrameObject(1, TEXT("ErrorProbe"));
        return true;
    }

    ~FScriptErrorFixture()
    {
        if (Lua.GetState())
        {
            WowLuaApi::ClearContext(Lua.GetState());
            Lua.Shutdown();
        }
    }
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowFrameScriptErrorDispatchTest, "WowUnreal.Hud.FrameScriptErrors.Dispatch",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowFrameScriptErrorDispatchTest::RunTest(const FString&)
{
    FScriptErrorFixture F;
    if (!TestTrue(TEXT("Initialize Lua"), F.Initialize()) ||
        !TestTrue(TEXT("Install erroring frame scripts and a handler"), F.Lua.ExecuteString(TEXT(R"LUA(
        assert(debug == nil and debuginfo() == nil and debuglocals(1) == '')
        local savedThis = {}
        this, event, arg1, arg2 = savedThis, 'outside event', 'outside arg', false
        notifications, updates, converted = {}, 0, false
        seterrorhandler(function(message, ...)
            assert(type(message) == 'string' and select('#', ...) == 0)
            assert(this == savedThis and event == 'outside event' and arg1 == 'outside arg' and arg2 == false)
            notifications[#notifications + 1] = message
            return 'ignored'
        end)
        ErrorProbe:RegisterEvent('PLAYER_MONEY')
        ErrorProbe:SetScript('OnEvent', function(self, name, value)
            assert(self == this and name == event and value == arg1)
            error('script-error-event\0suffix', 0)
        end)
        ErrorProbe:SetScript('OnShow', function()
            error(setmetatable({}, {__tostring=function() converted = true; return 'value' end}), 0)
        end)
        ErrorProbe:SetScript('OnClick', function(self, button, down)
            assert(self == this and button == 'RightButton' and down == true)
            error('script-error-click', 0)
        end)
        ErrorProbe:SetScript('OnUpdate', function(self, elapsed)
            assert(self == this and type(elapsed) == 'number')
            updates = updates + 1
            error('script-error-update: not enough memory is just text', 0)
        end)
    )LUA"))))
    {
        return false;
    }

    AddExpectedErrorPlain(TEXT("PLAYER_MONEY: script-error-event"));
    AddExpectedErrorPlain(TEXT("OnShow: non-string Lua error"));
    AddExpectedErrorPlain(TEXT("OnClick: script-error-click"));
    AddExpectedMessagePlain(TEXT("script-error-update: not enough memory is just text"), ELogVerbosity::Warning);
    const int32 SavedStackTop = lua_gettop(F.Lua.GetState());
    F.Events.FireEvent(TEXT("PLAYER_MONEY"), {TEXT("event payload")});
    TestFalse(TEXT("A failed frame callback still reports failure"), F.Events.RunFrameScript(1, TEXT("OnShow")));
    TestFalse(TEXT("A failed click still reports failure"), F.Events.RunFrameClickScript(1, TEXT("OnClick"), TEXT("RightButton"), true));
    F.Events.TickOnUpdate(0.1f);
    F.Events.TickOnUpdate(0.1f);
    TestEqual(TEXT("Native dispatch restores the Lua stack"), lua_gettop(F.Lua.GetState()), SavedStackTop);
    return TestTrue(TEXT("Each failed callback sends one string to the current handler"), F.Lua.ExecuteString(TEXT(R"LUA(
        assert(#notifications == 4 and updates == 1 and not converted)
        assert(notifications[1] == 'script-error-event\0suffix')
        assert(notifications[2] == 'non-string Lua error')
        assert(notifications[3] == 'script-error-click')
        assert(notifications[4] == 'script-error-update: not enough memory is just text')
    )LUA")));
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowFrameScriptErrorRecursionTest, "WowUnreal.Hud.FrameScriptErrors.Recursion",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowFrameScriptErrorRecursionTest::RunTest(const FString&)
{
    FScriptErrorFixture F;
    if (!TestTrue(TEXT("Initialize Lua"), F.Initialize()))
    {
        return false;
    }
    lua_State* L = F.Lua.GetState();
    lua_pushlightuserdata(L, &F.Events);
    lua_pushcclosure(L, [](lua_State* State) -> int
    {
        auto* Events = static_cast<FWowEventSystem*>(lua_touserdata(State, lua_upvalueindex(1)));
        Events->RunFrameScript(1, TEXT("OnHide"));
        return 0;
    }, 1);
    lua_setglobal(L, "DispatchNestedError");
    if (!TestTrue(TEXT("Install a handler that calls a failing frame script and then fails"), F.Lua.ExecuteString(TEXT(R"LUA(
        reports = {}
        seterrorhandler(function(message)
            reports[#reports + 1] = message
            DispatchNestedError()
            error('secondary handler error', 0)
        end)
        ErrorProbe:SetScript('OnShow', function() error('script-error-outer', 0) end)
        ErrorProbe:SetScript('OnHide', function() error('script-error-nested', 0) end)
    )LUA"))))
    {
        return false;
    }

    AddExpectedErrorPlain(TEXT("OnShow: script-error-outer"), EAutomationExpectedErrorFlags::Contains, 2);
    AddExpectedErrorPlain(TEXT("OnHide: script-error-nested"));
    AddExpectedMessagePlain(TEXT("Lua error handler failed"), ELogVerbosity::Warning);
    const int32 SavedStackTop = lua_gettop(L);
    TestFalse(TEXT("A broken handler leaves the original failure intact"), F.Events.RunFrameScript(1, TEXT("OnShow")));
    if (!TestTrue(TEXT("A nested failure logs and skips handler reentry"), F.Lua.ExecuteString(TEXT(R"LUA(
        assert(#reports == 1 and reports[1] == 'script-error-outer')
        seterrorhandler(function(message) reports[#reports + 1] = message end)
    )LUA"))))
    {
        return false;
    }
    TestFalse(TEXT("The replacement handler gets the next failure"), F.Events.RunFrameScript(1, TEXT("OnShow")));
    TestEqual(TEXT("A failed error handler still leaves the Lua stack balanced"), lua_gettop(L), SavedStackTop);
    return TestTrue(TEXT("The recursion guard resets after the error handler fails"), F.Lua.ExecuteString(TEXT(R"LUA(
        assert(#reports == 2 and reports[2] == 'script-error-outer')
    )LUA")));
}
#endif
