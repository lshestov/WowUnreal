#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Coord/WowCoordinate.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Misc/ScopeExit.h"
#include "WowConnectionManager.h"
#include "WowGameplayController.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowGameplayReentryTest, "WowUnreal.Login.GameplayReentryAfterDisconnect",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowGameplayReentryTest::RunTest(const FString&)
{
    UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Test world"), World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    ON_SCOPE_EXIT { World->DestroyWorld(false); GEngine->DestroyWorldContext(World); };

    auto* Controller = World->SpawnActor<AWowGameplayController>();
    if (!TestNotNull(TEXT("Gameplay controller"), Controller)) return false;
    Controller->ConnectionManager = NewObject<UWowConnectionManager>(Controller);
    Controller->BindEntityEvents();
    Controller->bDeferSpawnTeleport = true;
    auto& Client = *Controller->ConnectionManager;
    auto& Packets = Client.PacketHandler;

    // The connection's own callbacks are tested by WorldEntryRecovery. Use
    // real world position packets to check the persistent gameplay observer.
    Packets.HandlePacket(WowOpcode::SMSG_LOGIN_VERIFY_WORLD, {
        0,0,0,0, 0,0,0x80,0x3F, 0,0,0,0x40, 0,0,0x40,0x40, 0,0,0,0x3F});
    TestTrue(TEXT("The first entry reaches gameplay with its deferred spawn"),
        Controller->bHasDeferredSpawn &&
        Controller->DeferredSpawnPos.Equals(FWowCoordinate::WowToUE(1.f, 2.f, 3.f)) &&
        Controller->DeferredSpawnOrientation == .5f);
    Controller->bHasDeferredSpawn = false;
    Client.Disconnect();
    Packets.HandlePacket(WowOpcode::SMSG_LOGIN_VERIFY_WORLD, {
        1,0,0,0, 0,0,0x80,0x40, 0,0,0xA0,0x40, 0,0,0xC0,0x40, 0,0,0x80,0x3F});
    TestTrue(TEXT("The same controller receives the next spawn without rebinding"),
        Controller->bHasDeferredSpawn &&
        Controller->DeferredSpawnPos.Equals(FWowCoordinate::WowToUE(4.f, 5.f, 6.f)) &&
        Controller->DeferredSpawnOrientation == 1.f);
    return true;
}
#endif
