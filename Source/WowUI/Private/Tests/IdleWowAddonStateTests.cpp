#include "Misc/AutomationTest.h"
#include "HAL/FileManager.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Mpq/MpqManager.h"
#include "WowAddonLoader.h"
#include "WowLuaVM.h"
#include "WowSavedVariables.h"
#include "../LuaApi/LuaApiRegistry.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
extern "C" {
#include "lua.h"
}
bool LoadLooseAddonForAutomation(const FString& Name, const FString& Root, FWowLuaVM& Lua);

namespace
{
bool WriteFixtureAddon(const FString& Root, const FString& Name, const FString& Metadata, const FString& Code)
{
    const FString Directory = FPaths::Combine(Root, TEXT("Interface"), TEXT("AddOns"), Name);
    return IFileManager::Get().MakeDirectory(*Directory, true)
        && FFileHelper::SaveStringToFile(TEXT("## Interface: 30300\n") + Metadata + TEXT("Test.lua\n"),
            *FPaths::Combine(Directory, Name + TEXT(".toc")))
        && FFileHelper::SaveStringToFile(Code, *FPaths::Combine(Directory, TEXT("Test.lua")));
}

struct FAddonTestUi
{
    FWowLuaVM Lua;
    FWowLuaContext Context;

    explicit FAddonTestUi(FMpqManager* Mpq = nullptr, const FWowTocData* Preferences = nullptr)
    {
        Lua.Initialize();
        WowLuaApi::SetContext(Lua.GetState(), &Context);
        if (Preferences) FWowSavedVariables::LoadForAddon(Lua.GetState(), TEXT("IdleWowUI"), *Preferences);
        if (Mpq) WowLuaApi::SetAddonLoaderContext(Mpq, Lua);
    }

    ~FAddonTestUi()
    {
        Lua.ExecuteString(TEXT("IdleWowUIState=nil"));
        WowLuaApi::ClearContext(Lua.GetState());
        Lua.Shutdown();
    }
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudAddonState, "WowUnreal.Hud.AddonState",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FHudAddonState::RunTest(const FString&)
{
    FString Data;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open native 12340 UI archives"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Data) && Mpq.Initialize(Data))) return false;
    FWowTocData MacroToc;
    if (!TestTrue(TEXT("The real Blizzard Macro UI is bundled and load-on-demand"),
        FWowAddonLoader::IsBundledAddon(&Mpq, TEXT("Blizzard_MacroUI"))
        && FWowAddonLoader::ReadAddonToc(&Mpq, TEXT("Blizzard_MacroUI"), MacroToc)
        && MacroToc.bLoadOnDemand && !MacroToc.bDisabled)) return false;

    const FString OriginalCharacter = FWowSavedVariables::GetCharacterDirectory();
    const FString OriginalRealm = FPaths::GetPath(OriginalCharacter);
    const FString Account = TEXT("AddonStateAutomation") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
    const FString Sandbox = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("WTF"), TEXT("Account"), Account);
    ON_SCOPE_EXIT
    {
        FWowSavedVariables::SetIdentity(FPaths::GetCleanFilename(FPaths::GetPath(OriginalRealm)),
            FPaths::GetCleanFilename(OriginalRealm), FPaths::GetCleanFilename(OriginalCharacter));
        IFileManager::Get().DeleteDirectory(*Sandbox, false, true);
    };
    FWowTocData Preferences;
    Preferences.SavedVariablesPerCharacter.Add(TEXT("IdleWowUIState"));

    FWowSavedVariables::SetIdentity(Account, TEXT("Offline"), TEXT("First"));
    {
        FAddonTestUi First(&Mpq, &Preferences);
        TestTrue(TEXT("Bulk commands exclude Blizzard modules, but the module accepts single-name changes"),
            First.Lua.ExecuteString(TEXT(R"LUA(
            local name='Blizzard_MacroUI'
            local n,_,_,enabled,loadable,reason,security=GetAddOnInfo(name)
            assert(n==name and enabled==1 and loadable==1 and reason==nil and security=='SECURE')
            for i=1,GetNumAddOns() do assert(GetAddOnInfo(i)~=name) end
            assert(not pcall(DisableAddOn,0) and not pcall(EnableAddOn,{}))
            DisableAllAddOns()
            assert(select(4,GetAddOnInfo(name))==1)
            DisableAddOn('blizzard_macroui')
            local _,_,_,enabled,loadable,reason=GetAddOnInfo(name)
            assert(not enabled and not loadable and reason=='DISABLED')
            local loaded,why=LoadAddOn(name)
            assert(not loaded and why=='DISABLED' and not MacroFrame and not IsAddOnLoaded(name))
            EnableAllAddOns()
            assert(select(4,GetAddOnInfo(name))==nil)
            DisableAddOn('QaNonexistentAddon')
            assert(IdleWowUIState.addonEnabled.qanonexistentaddon==nil)
        )LUA")));
        FWowSavedVariables::SaveForAddon(First.Lua.GetState(), TEXT("IdleWowUI"), Preferences);
    }
    {
        FAddonTestUi Rebuilt(&Mpq, &Preferences);
        TestTrue(TEXT("A rebuilt VM reads the persisted per-character disable"),
            Rebuilt.Lua.ExecuteString(TEXT(R"LUA(
            local name='Blizzard_MacroUI'
            assert(select(4,GetAddOnInfo(name))==nil and select(6,GetAddOnInfo(name))=='DISABLED')
            EnableAddOn(name)
            assert(select(4,GetAddOnInfo(name))==1 and not IsAddOnLoaded(name) and not MacroFrame)
        )LUA")));
        // Leave the first identity disabled so the second test distinguishes its own default.
    }

    FWowSavedVariables::SetIdentity(Account, TEXT("Offline"), TEXT("Second"));
    FAddonTestUi OtherCharacter(&Mpq, &Preferences);
    return TestTrue(TEXT("A second character inherits the TOC default"),
        OtherCharacter.Lua.ExecuteString(TEXT("assert(select(4,GetAddOnInfo('Blizzard_MacroUI'))==1 and not IsAddOnLoaded('Blizzard_MacroUI'))")));
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudAddonStateDependencies, "WowUnreal.Hud.AddonStateDependencies",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FHudAddonStateDependencies::RunTest(const FString&)
{
    const FString Root = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Automation"),
        TEXT("AddonDeps-") + FGuid::NewGuid().ToString(EGuidFormats::Digits));
    auto& Files = IFileManager::Get();
    ON_SCOPE_EXIT { Files.DeleteDirectory(*Root, false, true); };
    if (!TestTrue(TEXT("Prepare only owned fixture files"),
        WriteFixtureAddon(Root, TEXT("QaAddonBase"), TEXT("## DefaultState: disabled\n"), TEXT(R"LUA(
            BaseRuns=(BaseRuns or 0)+1
            local began,done=IsAddOnLoaded('qaaddonbase')
            BaseBegan=began
            BaseFinished=done
            BaseReopened,BaseReopenReason=LoadAddOn('QaAddonBase')
        )LUA"))
        && WriteFixtureAddon(Root, TEXT("QaAddonDependent"), TEXT("## RequiredDeps: QaAddonBase\n## LoadOnDemand: 1\n"),
            TEXT("DependentRuns=(DependentRuns or 0)+1")))) return false;

    FAddonTestUi Ui;
    const auto LoadDependent = [&]() { return LoadLooseAddonForAutomation(TEXT("QaAddonDependent"), Root, Ui.Lua); };
    TestFalse(TEXT("An explicit load respects the dependency's disabled TOC default"), LoadDependent());
    if (!Ui.Lua.ExecuteString(TEXT("IdleWowUIState={addonEnabled={qaaddonbase=false}}"))) return false;
    TestFalse(TEXT("An explicit load respects a saved disabled required dependency"), LoadDependent());
    TestTrue(TEXT("Refusal leaves the Lua code untouched"),
        Ui.Lua.ExecuteString(TEXT("assert(not BaseRuns and not DependentRuns)")));

    if (!Ui.Lua.ExecuteString(TEXT("IdleWowUIState.addonEnabled.qaaddonbase=true"))) return false;
    TestTrue(TEXT("Deliberately enabled dependency loads before its requester"), LoadDependent());
    TestTrue(TEXT("A second request reuses the loaded modules in this UI"), LoadDependent());
    TestTrue(TEXT("Both modules ran once and expose the original loading and loaded results"),
        Ui.Lua.ExecuteString(TEXT(R"LUA(
            assert(BaseRuns==1 and DependentRuns==1)
            assert(BaseBegan==1 and not BaseFinished and BaseReopened==1 and not BaseReopenReason)
            local began,done=IsAddOnLoaded('QaAddonBase')
            assert(began==1 and done==1)
        )LUA")));

    FAddonTestUi Rebuilt;
    return TestTrue(TEXT("A fresh VM starts with no modules marked loaded"),
        Rebuilt.Lua.ExecuteString(TEXT("assert(not BaseRuns and not DependentRuns and not IsAddOnLoaded('QaAddonBase'))")));
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudAddonSavedVariables, "WowUnreal.Hud.AddonSavedVariables",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FHudAddonSavedVariables::RunTest(const FString&)
{
    const FString Account = TEXT("AddonSavedVariables-") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
    const FString OriginalCharacter = FWowSavedVariables::GetCharacterDirectory();
    const FString OriginalRealm = FPaths::GetPath(OriginalCharacter);
    const FString Sandbox = FPaths::Combine(FPaths::GetPath(FPaths::GetPath(OriginalRealm)), Account);
    ON_SCOPE_EXIT
    {
        FWowSavedVariables::SetIdentity(FPaths::GetCleanFilename(FPaths::GetPath(OriginalRealm)),
            FPaths::GetCleanFilename(OriginalRealm), FPaths::GetCleanFilename(OriginalCharacter));
        IFileManager::Get().DeleteDirectory(*Sandbox, false, true);
    };

    FWowSavedVariables::SetIdentity(Account, TEXT("Offline"), TEXT("First"));
    const FString Name = TEXT("QaSavedAddon");
    if (!WriteFixtureAddon(Sandbox, Name,
        TEXT("## SavedVariables: QaAddonAccountValue\n## SavedVariablesPerCharacter: QaAddonCharacterValue\n"),
        TEXT("QaAddonAccountValue=4; QaAddonCharacterValue=5"))) return false;
    const auto Load = [&](FAddonTestUi& Ui) { return LoadLooseAddonForAutomation(Name, Sandbox, Ui.Lua); };
    {
        FAddonTestUi Active;
        if (!Load(Active) || !Active.Lua.ExecuteString(TEXT("assert(QaAddonAccountValue==4 and QaAddonCharacterValue==5)")))
            return false;
        if (!Active.Lua.ExecuteString(TEXT("QaAddonAccountValue=42; QaAddonCharacterValue=19"))) return false;
        FWowSavedVariables::SaveAll(Active.Lua.GetState());

        // A disabled module never registers in the rebuilt gameplay VM. Another module
        // can still define the same global names and must not overwrite those files.
        FAddonTestUi Disabled;
        if (!Disabled.Lua.ExecuteString(TEXT("QaAddonAccountValue=7; QaAddonCharacterValue=9"))) return false;
        FWowSavedVariables::SaveAll(Disabled.Lua.GetState());
        if (!Load(Disabled)) return false;
        TestTrue(TEXT("Reloading without the addon preserves both stored scopes"),
            Disabled.Lua.ExecuteString(TEXT("assert(QaAddonAccountValue==42 and QaAddonCharacterValue==19)")));

        if (!Active.Lua.ExecuteString(TEXT("QaAddonAccountValue=nil; QaAddonCharacterValue=nil"))) return false;
        FWowSavedVariables::SaveAll(Active.Lua.GetState());
    }

    FAddonTestUi Restored;
    if (!Load(Restored)) return false;
    return TestTrue(TEXT("Explicit nil overrides addon initialization after another reload"),
        Restored.Lua.ExecuteString(TEXT("assert(QaAddonAccountValue==nil and QaAddonCharacterValue==nil)")));
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudAddonMemoryUsage, "WowUnreal.Hud.AddonMemoryUsage",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FHudAddonMemoryUsage::RunTest(const FString&)
{
    const FString Root = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Automation"),
        TEXT("AddonMemory-") + FGuid::NewGuid().ToString(EGuidFormats::Digits));
    ON_SCOPE_EXIT { IFileManager::Get().DeleteDirectory(*Root, false, true); };
    if (!TestTrue(TEXT("Prepare addon scripts with different retained lengths"),
        WriteFixtureAddon(Root, TEXT("QaAddonMemoryA"), FString(), TEXT(R"LUA(
            QaMemoryA=('a'):rep(64000)
            function QaAllocateAgain(fail)
                QaMemoryExtra=('c'):rep(48000)
                if fail then error('qa memory callback') end
            end
        )LUA")) &&
        WriteFixtureAddon(Root, TEXT("QaAddonMemoryB"), FString(), TEXT("QaMemoryB=('b'):rep(12000)"))))
        return false;

    FAddonTestUi Ui;
    Ui.Lua.SetMemoryLimit(4 * 1024 * 1024);
    if (!TestTrue(TEXT("Load both fixtures through the real addon loader"),
        LoadLooseAddonForAutomation(TEXT("QaAddonMemoryA"), Root, Ui.Lua) &&
        LoadLooseAddonForAutomation(TEXT("QaAddonMemoryB"), Root, Ui.Lua))) return false;

    // Lua 5.1 halves the VM concatenation buffer on each full collection
    // (lgc.c, checkSizes). Wait for it to settle before comparing retained payloads.
    const auto CollectUntilStable = [&Ui]()
    {
        for (int32 Cycle = 0; Cycle < 16; ++Cycle)
        {
            const SIZE_T Before = Ui.Lua.GetMemoryUsage();
            Ui.Lua.CollectGarbage();
            if (Before == Ui.Lua.GetMemoryUsage()) return true;
        }
        return false;
    };
    if (!TestTrue(TEXT("Temporary loader allocations settle"), CollectUntilStable())) return false;
    if (!TestTrue(TEXT("Sampled memory is per addon in KiB and unknown names are safe"),
        Ui.Lua.ExecuteString(TEXT(R"LUA(
            assert(select('#', UpdateAddOnMemoryUsage())==0)
            QaSizeA=GetAddOnMemoryUsage('qaaddonmemorya')
            QaSizeB=GetAddOnMemoryUsage('QaAddonMemoryB')
            assert(QaSizeA>=62.5 and QaSizeB>=11.7 and QaSizeB<QaSizeA)
            assert(GetAddOnMemoryUsage('QaAddonMissing')==0)
            assert(not pcall(GetAddOnMemoryUsage,0) and not pcall(GetAddOnMemoryUsage,{}))
        )LUA")))) return false;

    lua_State* State = Ui.Lua.GetState();
    lua_getglobal(State, "QaAllocateAgain");
    lua_Debug Debug{};
    lua_pushvalue(State, -1);
    lua_getinfo(State, ">S", &Debug);
    TestTrue(TEXT("The test callback belongs to the loaded addon file"),
        Debug.source && FString(UTF8_TO_TCHAR(Debug.source)).Contains(TEXT("Interface\\AddOns\\QaAddonMemoryA\\")));
    lua_pushboolean(State, true);
    TestTrue(TEXT("An addon callback allocates memory before a protected Lua error"),
        FWowLuaVM::CallWithAddonMemory(State, 1, 0) == LUA_ERRRUN);
    lua_pop(State, 1);
    if (!Ui.Lua.ExecuteString(TEXT("QaNonAddon=('x'):rep(24000)"))) return false;
    if (!TestTrue(TEXT("Temporary callback allocations settle"), CollectUntilStable())) return false;
    TestTrue(TEXT("A callback is charged to its addon and a following unowned allocation is not"),
        Ui.Lua.ExecuteString(TEXT(R"LUA(
            assert(GetAddOnMemoryUsage('QaAddonMemoryA')==QaSizeA)
            UpdateAddOnMemoryUsage()
            QaWithCallback=GetAddOnMemoryUsage('QaAddonMemoryA')
            assert(QaWithCallback>QaSizeA and GetAddOnMemoryUsage('QaAddonMemoryB')==QaSizeB)
            assert(#QaMemoryExtra==48000 and #QaNonAddon==24000)
            QaNonAddon=nil
        )LUA")));
    // Initial collection can release temporary loader strings. Isolate the two
    // retained payloads by dropping their references in separate collections.
    Ui.Lua.CollectGarbage();
    TestTrue(TEXT("Freeing the unowned string leaves both addon counters unchanged"),
        Ui.Lua.ExecuteString(TEXT(R"LUA(
            UpdateAddOnMemoryUsage()
            assert(GetAddOnMemoryUsage('QaAddonMemoryA')==QaWithCallback)
            assert(GetAddOnMemoryUsage('QaAddonMemoryB')==QaSizeB)
            QaMemoryExtra=nil
        )LUA")));
    Ui.Lua.CollectGarbage();
    TestTrue(TEXT("The callback retained its 48000-byte string under the original addon"),
        Ui.Lua.ExecuteString(TEXT(R"LUA(
            UpdateAddOnMemoryUsage()
            local released=(QaWithCallback-GetAddOnMemoryUsage('QaAddonMemoryA'))*1024
            assert(released>=48000 and released<48128,('Callback released %.0f bytes'):format(released))
            assert(GetAddOnMemoryUsage('QaAddonMemoryB')==QaSizeB)
            -- A callback can grow the VM's shared tables. Compare each owner
            -- immediately before releasing its payload, after the callback.
            QaBeforeFreeA=GetAddOnMemoryUsage('QaAddonMemoryA')
            QaBeforeFreeB=GetAddOnMemoryUsage('QaAddonMemoryB')
            QaMemoryA,QaMemoryB=nil,nil
        )LUA")));
    if (!TestTrue(TEXT("Both released payloads settle"), CollectUntilStable())) return false;
    TestTrue(TEXT("GC removes retained memory from both owners"),
        Ui.Lua.ExecuteString(TEXT(R"LUA(
            UpdateAddOnMemoryUsage()
            local a=(QaBeforeFreeA-GetAddOnMemoryUsage('QaAddonMemoryA'))*1024
            local b=(QaBeforeFreeB-GetAddOnMemoryUsage('QaAddonMemoryB'))*1024
            assert(a>=64000 and b>=12000,('Freed %.0f and %.0f bytes'):format(a,b))
        )LUA")));
    TestTrue(TEXT("The total memory sandbox stays active"),
        Ui.Lua.GetMemoryUsage() > 0 && Ui.Lua.GetMemoryUsage() <= Ui.Lua.GetMemoryLimit());

    FAddonTestUi Rebuilt;
    return TestTrue(TEXT("A new UI VM has no samples from the old UI"),
        Rebuilt.Lua.ExecuteString(TEXT("UpdateAddOnMemoryUsage(); assert(GetAddOnMemoryUsage('QaAddonMemoryA')==0)")));
}

#endif
