#include "Misc/AutomationTest.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Misc/SecureHash.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowLuaVM.h"
#include "../LuaApi/LuaApiRegistry.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
bool LoadLooseAddonForAutomation(const FString& AddonName, const FString& Root, FWowLuaVM& Lua);

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowRealmAddonTest, "WowUnreal.Hud.RealmAddonLoading",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowRealmAddonTest::RunTest(const FString&)
{
    const FString FixtureId = FGuid::NewGuid().ToString(EGuidFormats::Digits);
    const FString AddonName = TEXT("RealmOwnedFixture") + FixtureId;
    const FString Root = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Automation"), TEXT("RealmAddon-") + FixtureId);
    const FString Folder = FPaths::Combine(Root, TEXT("Interface"), TEXT("AddOns"), AddonName);
    auto& Files = IFileManager::Get();
    ON_SCOPE_EXIT { Files.DeleteDirectory(*Root, false, true); };
    if (!TestTrue(TEXT("Create an isolated addon fixture"), Files.MakeDirectory(*Folder, true))) return false;
    const FString Toc = FPaths::Combine(Folder, AddonName + TEXT(".toc"));
    const FString Script = FPaths::Combine(Folder, TEXT("Fixture.lua"));
    const auto SetVersion = [&](const TCHAR* Version)
    {
        return FFileHelper::SaveStringToFile(FString::Printf(TEXT("## Interface: 30300\n## Version: %s\nFixture.lua\n"), Version), *Toc);
    };
    if (!TestTrue(TEXT("Write the local addon fixture"), SetVersion(TEXT("1.0"))
        && FFileHelper::SaveStringToFile(TEXT("RealmAddonExecuted=(RealmAddonExecuted or 0)+1"), *Script))) return false;

    FWowLuaVM Lua;
    Lua.Initialize();
    const TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    FWowLuaContext Context;
    Context.ConnectionManager = Connection.Get();
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); };
    const auto Load = [&](const FString& Name)
    {
        return LoadLooseAddonForAutomation(Name, Root, Lua);
    };
    auto& Handler = Connection->PacketHandler;
    Handler.RealmAddonRules.StartRealm();
    TestFalse(TEXT("Addon startup waits for the connected realm's reply"), Load(AddonName));

    TArray<uint8> Rule{1, 0, 0, 0, 22, 0, 0, 0};
    const FTCHARToUTF8 EncodedName(*AddonName);
    const ANSICHAR* Labels[] = {EncodedName.Get(), "1.0"};
    for (const ANSICHAR* Label : Labels)
    {
        FMD5 Md5;
        Md5.Update(reinterpret_cast<const uint8*>(Label), FCStringAnsi::Strlen(Label));
        uint8 Hash[16];
        Md5.Final(Hash);
        Rule.Append(Hash, UE_ARRAY_COUNT(Hash));
    }
    Rule.Append({1, 0, 0, 0, 1, 0, 0, 0});
    Handler.HandlePacket(WowOpcode::SMSG_ADDON_INFO, Rule);
    TestFalse(TEXT("A banned module does not execute"), Load(AddonName));
    TestFalse(TEXT("A differently capitalized request still identifies the same installed module"), Load(AddonName.ToLower()));
    TestTrue(TEXT("No denied entry executed Lua"), Lua.ExecuteString(TEXT("assert(not RealmAddonExecuted)")));

    if (!SetVersion(TEXT("2.0"))) return false;
    TestTrue(TEXT("A version-specific rule allows a different installed version"), Load(AddonName));
    TestTrue(TEXT("Reloading the same allowed addon reuses the existing module"), Load(AddonName.ToLower()));
    TestTrue(TEXT("The allowed addon executes once"), Lua.ExecuteString(TEXT("assert(RealmAddonExecuted==1)")));
    return true;
}
#endif
