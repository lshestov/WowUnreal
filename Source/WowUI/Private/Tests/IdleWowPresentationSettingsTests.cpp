#include "Misc/AutomationTest.h"
#include "WowLuaVM.h"
#include "../LuaApi/LuaApiRegistry.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowPresentationSettings, "WowUnreal.Graphics.PresentationSettings",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowPresentationSettings::RunTest(const FString&)
{
    FWowLuaVM Lua;
    Lua.Initialize(false);
    WowLuaApi::RegisterAll(Lua.GetState());

    TestTrue(TEXT("FrameXML receives the presentation defaults when a profile has no overrides"),
        Lua.ExecuteString(TEXT(R"LUA(
            IdleWowUIState = {}
            assert(GetCVar('gxFixLag') == '1' and GetCVarDefault('gxFixLag') == '1')
            assert(GetCVar('gxVSync') == '1' and GetCVarDefault('gxVSync') == '1')
            assert(GetCVar('gxTripleBuffer') == '0' and GetCVarDefault('gxTripleBuffer') == '0')
        )LUA")));

    TestTrue(TEXT("Legacy and new profile values normalize to independent boolean requests"),
        Lua.ExecuteString(TEXT(R"LUA(
            IdleWowUIState = {cvar_gxfixlag='0', cvar_gxvsync='0', cvar_gxtriplebuffer='2'}
            assert(not GetCVarBool('gxFixLag') and not GetCVarBool('gxVSync') and GetCVarBool('gxTripleBuffer'))
            SetCVar('GXFIXLAG', true)
            SetCVar('gxTripleBuffer', false)
            SetCVar('gxVSync', 1)
            assert(IdleWowUIState.cvar_gxfixlag == '1')
            assert(IdleWowUIState.cvar_gxtriplebuffer == '0')
            assert(IdleWowUIState.cvar_gxvsync == '1')
            assert(GetCVarBool('gxFixLag') and GetCVarBool('gxVSync') and not GetCVarBool('gxTripleBuffer'))
        )LUA")));

    TestTrue(TEXT("Reset restores the presentation defaults through the settings API"),
        Lua.ExecuteString(TEXT(R"LUA(
            SetCVar('gxFixLag', false)
            SetCVar('gxVSync', false)
            SetCVar('gxTripleBuffer', true)
            RestoreVideoResolutionDefaults()
            assert(GetCVarBool('gxFixLag') and GetCVarBool('gxVSync') and not GetCVarBool('gxTripleBuffer'))
        )LUA")));

    Lua.Shutdown();
    return true;
}
#endif
