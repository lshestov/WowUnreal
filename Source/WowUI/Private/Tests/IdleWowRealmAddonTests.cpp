#include "Misc/AutomationTest.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Misc/SecureHash.h"
#include "Mpq/MpqManager.h"
#include "UObject/StrongObjectPtr.h"
#include "WowAddonLoader.h"
#include "WowConnectionManager.h"
#include "WowLuaVM.h"
#include "../LuaApi/LuaApiRegistry.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowRealmAddonTest, "WowUnreal.Hud.RealmAddonLoading",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowRealmAddonTest::RunTest(const FString&)
{
    const FString Root = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Automation"),
        TEXT("RealmAddon-") + FGuid::NewGuid().ToString(EGuidFormats::Digits));
    const FString Folder = FPaths::Combine(Root, TEXT("Interface"), TEXT("AddOns"), TEXT("RealmOwnedFixture"));
    auto& Files = IFileManager::Get();
    ON_SCOPE_EXIT { Files.DeleteDirectory(*Root, false, true); };
    if (!TestTrue(TEXT("Create an isolated addon fixture"), Files.MakeDirectory(*Folder, true))) return false;
    const FString Toc = FPaths::Combine(Folder, TEXT("RealmOwnedFixture.toc"));
    const FString Script = FPaths::Combine(Folder, TEXT("Fixture.lua"));
    const auto SetVersion = [&](const TCHAR* Version)
    {
        return FFileHelper::SaveStringToFile(FString::Printf(TEXT("## Interface: 30300\n## Version: %s\nFixture.lua\n"), Version), *Toc);
    };
    if (!TestTrue(TEXT("Write the local addon fixture"), SetVersion(TEXT("1.0"))
        && FFileHelper::SaveStringToFile(TEXT("RealmAddonExecuted=(RealmAddonExecuted or 0)+1"), *Script))) return false;
    FMpqManager Mpq;
    // The loader's normal loose-file fallback reads the fixture without touching game data.
    Mpq.Initialize(Root);

    FWowLuaVM Lua;
    Lua.Initialize();
    const TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    FWowLuaContext Context;
    Context.ConnectionManager = Connection.Get();
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); };
    const auto Load = [&](const TCHAR* Name)
    {
        return FWowAddonLoader::LoadAddon(Name, &Mpq, &Lua);
    };
    auto& Handler = Connection->PacketHandler;
    Handler.RealmAddonRules.StartRealm();
    TestFalse(TEXT("Addon startup waits for the connected realm's reply"), Load(TEXT("RealmOwnedFixture")));

    TArray<uint8> Rule{1, 0, 0, 0, 22, 0, 0, 0};
    for (const ANSICHAR* Label : {"RealmOwnedFixture", "1.0"})
    {
        FMD5 Md5;
        Md5.Update(reinterpret_cast<const uint8*>(Label), FCStringAnsi::Strlen(Label));
        uint8 Hash[16];
        Md5.Final(Hash);
        Rule.Append(Hash, UE_ARRAY_COUNT(Hash));
    }
    Rule.Append({1, 0, 0, 0, 1, 0, 0, 0});
    Handler.HandlePacket(WowOpcode::SMSG_ADDON_INFO, Rule);
    TestFalse(TEXT("A banned module does not execute"), Load(TEXT("RealmOwnedFixture")));
    TestFalse(TEXT("A differently capitalized request still identifies the same installed module"), Load(TEXT("realmownedfixture")));
    TestTrue(TEXT("No denied entry executed Lua"), Lua.ExecuteString(TEXT("assert(not RealmAddonExecuted)")));

    if (!SetVersion(TEXT("2.0"))) return false;
    TestTrue(TEXT("A version-specific rule allows a different installed version"), Load(TEXT("RealmOwnedFixture")));
    TestTrue(TEXT("The allowed addon executes once"), Lua.ExecuteString(TEXT("assert(RealmAddonExecuted==1)")));
    return true;
}
#endif
