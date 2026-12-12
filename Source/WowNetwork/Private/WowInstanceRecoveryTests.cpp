#include "WowConnectionManager.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowWorldEntryRecoveryTest, "WowUnreal.Network.WorldEntryRecovery",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowWorldEntryRecoveryTest::RunTest(const FString&)
{
    auto* Client = NewObject<UWowConnectionManager>();
    auto& Handler = Client->PacketHandler;
    Client->CachedCharacters.AddDefaulted_GetRef().Guid = 65;
    Handler.EntityManager.LocalPlayerGuid = 65;
    Client->AwaitWorldEntry();
    Handler.HandlePacket(0x0041, {});
    TestTrue(TEXT("Incomplete refusal does not transition"), Client->GetState() == EWowSessionState::WorldEnteringWorld);
    Handler.HandlePacket(0x0041, {6});
    TestTrue(TEXT("Return to the existing roster"), Client->GetState() == EWowSessionState::WorldHaveCharList
        && Client->GetCachedCharacters().Num() == 1 && Handler.EntityManager.LocalPlayerGuid == 0);
    TestTrue(TEXT("Keep the transfer lock explanation"), Client->GetLoginRejection().Get(255) == 6);

    Handler.EntityManager.LocalPlayerGuid = 65;
    Client->AwaitWorldEntry();
    Handler.HandlePacket(0x0236, {1,0,0,0});
    TestTrue(TEXT("Wait for a complete position"), Client->GetState() == EWowSessionState::WorldEnteringWorld);
    Handler.HandlePacket(0x0236, {1,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0});
    Handler.HandlePacket(0x0041, {4});
    TestTrue(TEXT("A later successful login is not undone by a stale refusal"),
        Client->GetState() == EWowSessionState::WorldInGame && !Client->GetLoginRejection().IsSet()
        && Handler.EntityManager.LocalPlayerGuid == 65 && Handler.CurrentMapId == 1);
    int32 Entries = 0, Refusals = 0;
    const auto Entry = Handler.OnLoginVerifyWorld.AddLambda([&Entries](uint32,float,float,float,float) { ++Entries; });
    const auto Refusal = Handler.OnLoginRejected.AddLambda([&Refusals](uint8) { ++Refusals; });
    Client->AwaitWorldEntry();
    Client->Disconnect();
    TestTrue(TEXT("Disconnect releases both pending login callbacks"),
        !Client->EnterWorldHandle.IsValid() && !Client->LoginRejectedHandle.IsValid());
    Client->AwaitWorldEntry();
    Handler.HandlePacket(0x0041, {6});
    Client->AwaitWorldEntry();
    Handler.HandlePacket(0x0236, {1,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0});
    Handler.OnLoginVerifyWorld.Remove(Entry);
    Handler.OnLoginRejected.Remove(Refusal);
    TestTrue(TEXT("Independent listeners survive cancellation, rejection and retry"),
        Entries == 1 && Refusals == 1 && Client->GetState() == EWowSessionState::WorldInGame);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowInstanceRecoveryTest, "WowUnreal.Network.InstanceRecovery",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowInstanceRecoveryTest::RunTest(const FString&)
{
    FWowPacketHandler Handler;
    Handler.CurrentMapId = 1;
    TArray<FString> Errors, Notices;
    TArray<bool> Boot;
    TArray<uint32> Vehicles;
    Handler.OnInstanceError.AddLambda([&](uint32, const FString& Key) { Errors.Add(Key); });
    Handler.OnAreaMessage.AddLambda([&](const FString& Text) { Notices.Add(Text); });
    Handler.OnInstanceBoot.AddLambda([&](bool Active) { Boot.Add(Active); });
    Handler.OnMapTransfer.AddLambda([&](uint32, float, float, float, float, uint32 Entry) { Vehicles.Add(Entry); });
    const TArray<uint8> Pending{36,0,0,0, 81,0,0,0, 1,0,0,0};
    const TArray<uint8> Transfer{36,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0};
    Handler.HandlePacket(0x003F, Pending);
    Handler.HandlePacket(0x0040, {36,0,0,0,8});
    Handler.HandlePacket(0x0040, {36,0,0,0,2,1});
    TestTrue(TEXT("Reject a missing or unexpected argument"), Errors.IsEmpty());
    Handler.HandlePacket(0x0040, {36,0,0,0,8,1});
    Handler.HandlePacket(0x0040, {36,0,0,0,7,2});
    Handler.HandlePacket(0x0040, {36,0,0,0,9,1});
    Handler.HandlePacket(0x0040, {36,0,0,0,2});
    TestTrue(TEXT("All three argument variants and a normal refusal"), Errors == TArray<FString>{
        TEXT("TRANSFER_ABORT_DIFFICULTY2"), TEXT("TRANSFER_ABORT_INSUF_EXPAN_LVL2"),
        TEXT("TRANSFER_ABORT_UNIQUE_MESSAGE1"), TEXT("TRANSFER_ABORT_MAX_PLAYERS")});
    TestTrue(TEXT("Denial leaves the old world active"), Handler.CurrentMapId == 1 && Vehicles.IsEmpty());
    Handler.HandlePacket(0x02B8, {3,0,0,0,'n','o',0});
    Handler.HandlePacket(0x02B8, {4,0,0,0,'n','o',0});
    Handler.HandlePacket(0x02B8, {3,0,0,0,'n','o','!'});
    TestTrue(TEXT("Only the complete area message reaches the UI"), Notices == TArray<FString>{TEXT("no")});
    Handler.HandlePacket(0x0286, {0,0,0,0,2,0,0,0});
    TestTrue(TEXT("Zero duration with reason is a restriction"), Errors.Num() == 5 && Errors.Last() == TEXT("ERR_RAID_GROUP_ONLY"));
    Handler.HandlePacket(0x0286, {0x60,0xea,0,0,1,0,0,0});
    const double Now = FPlatformTime::Seconds();
    TestTrue(TEXT("Boot timer in seconds"), Handler.InstanceBootSeconds(Now) >= 59
        && Handler.InstanceBootSeconds(Now + 61.0) == 0 && Errors.Num() == 5);
    Handler.HandlePacket(0x0286, {0,0,0,0,0,0,0,0});
    TestTrue(TEXT("Rejoining the group cancels the timer"), Handler.InstanceBootSeconds(Now) == 0);
    Handler.HandlePacket(0x0286, {0x60,0xea,0,0,1,0,0,0});
    Handler.HandlePacket(0x003E, Transfer);
    TestTrue(TEXT("Next transfer succeeds on foot"), Handler.CurrentMapId == 36 && Vehicles == TArray<uint32>{0});
    TestTrue(TEXT("Leaving the instance removes the popup"), Boot == TArray<bool>{false,true,false,true,false});
    return true;
}
#endif
