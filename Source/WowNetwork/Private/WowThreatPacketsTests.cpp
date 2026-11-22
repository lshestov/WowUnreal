#include "WowPacketHandler.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowThreatPacketsTest, "WowUnreal.Network.ThreatPackets",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowThreatPacketsTest::RunTest(const FString&)
{
    constexpr uint64 MobGuid = 0x1300A0;
    constexpr uint64 SecondMobGuid = 0x1300A1;
    constexpr uint64 TankGuid = 1;
    constexpr uint64 PlayerGuid = 2;
    FWowPacketHandler Handler;
    Handler.EntityManager.PromoteToTyped(MobGuid, WowTypeMask::OBJECT | WowTypeMask::UNIT);
    Handler.EntityManager.PromoteToTyped(SecondMobGuid, WowTypeMask::OBJECT | WowTypeMask::UNIT);
    Handler.EntityManager.PromoteToTyped(TankGuid, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    auto& Player = Handler.EntityManager.PromoteToTyped(PlayerGuid, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Player.Movement.Position = FVector(4, 0, 0);

    // Same list entry shape in both variants. Only the highest variant carries the tank GUID.
    const TArray<uint8> Highest = {5, 0xA0, 0x13, 1, 1, 2, 0, 0, 0,
        1, 1, 0xE8, 3, 0, 0, 1, 2, 0x7C, 4, 0, 0};
    const TArray<uint8> Update = {5, 0xA0, 0x13, 1, 0, 0, 0, 1, 2, 0x84, 3, 0, 0};
    Handler.HandlePacket(WowOpcode::SMSG_THREAT_UPDATE, Update);
    auto Ready = Handler.FindThreatSituation(PlayerGuid, MobGuid);
    if (!TestTrue(TEXT("A listed player exists before the first tank selection"), Ready.IsSet())) return false;
    TestTrue(TEXT("Before tank selection the stock result has zero status, percentages and threat"),
        Ready.GetValue().Status == 0 && Ready.GetValue().RawPercent == 0 && Ready.GetValue().Threat == 0);
    Handler.TakeThreatEvents();

    Handler.HandlePacket(WowOpcode::SMSG_HIGHEST_THREAT_UPDATE, Highest);
    auto Tank = Handler.FindThreatSituation(TankGuid, MobGuid);
    auto Challenger = Handler.FindThreatSituation(PlayerGuid, MobGuid);
    if (!TestTrue(TEXT("Both sparse-GUID rows decode"), Tank.IsSet() && Challenger.IsSet())) return false;
    TestTrue(TEXT("A higher row does not replace the server-selected tank"),
        Tank.GetValue().bTanking && Tank.GetValue().Status == 2 && Tank.GetValue().Threat == 1000
        && Tank.GetValue().RawPercent == 255 && Tank.GetValue().ScaledPercent == 100.f);
    TestTrue(TEXT("The challenger uses the melee threshold in yards"),
        !Challenger.GetValue().bTanking && Challenger.GetValue().Status == 1 && Challenger.GetValue().RawPercent == 114
        && Challenger.GetValue().Threat == 1148 && FMath::IsNearlyEqual(Challenger.GetValue().ScaledPercent, 11400.f / 110.f, .001f));
    Player.Movement.Position = FVector(7, 0, 0);
    TestTrue(TEXT("The same threat uses the ranged threshold after movement"), FMath::IsNearlyEqual(
        Handler.FindThreatSituation(PlayerGuid, MobGuid).GetValue().ScaledPercent, 11400.f / 130.f, .001f));
    auto Events = Handler.TakeThreatEvents();
    TestTrue(TEXT("The list event is for the mob and situation events are for both affected participants"),
        Events.Lists.Num() == 1 && Events.Lists.Contains(MobGuid) && Events.Situations.Num() == 2
        && Events.Situations.Contains(TankGuid) && Events.Situations.Contains(PlayerGuid));

    TArray<uint8> Partial = Highest;
    Partial.Pop();
    Handler.HandlePacket(WowOpcode::SMSG_HIGHEST_THREAT_UPDATE, Partial);
    Events = Handler.TakeThreatEvents();
    TestTrue(TEXT("An incomplete final row leaves the previous list and emits no events"),
        Events.Lists.IsEmpty() && Events.Situations.IsEmpty()
        && Handler.FindThreatSituation(PlayerGuid, MobGuid).GetValue().Threat == 1148);

    TArray<uint8> OtherCombat = {5, 0xA1, 0x13, 1, 1, 1, 0, 0, 0, 1, 1, 0xE8, 3, 0, 0};
    Handler.HandlePacket(WowOpcode::SMSG_HIGHEST_THREAT_UPDATE, OtherCombat);
    TestTrue(TEXT("Across mobs a contested tank takes precedence over an uncontested tank"),
        Handler.FindThreatStatus(TankGuid).Get(0) == 2);
    Handler.TakeThreatEvents();

    Handler.HandlePacket(WowOpcode::SMSG_THREAT_UPDATE, Update);
    Handler.HandlePacket(WowOpcode::SMSG_THREAT_UPDATE, Update);
    TestTrue(TEXT("An update upserts rows and preserves the omitted tank"),
        Handler.FindThreatSituation(TankGuid, MobGuid).GetValue().Status == 3
        && Handler.FindThreatSituation(PlayerGuid, MobGuid).GetValue().RawPercent == 90);
    Events = Handler.TakeThreatEvents();
    TestTrue(TEXT("Repeated updates in one frame coalesce their list and status signals"),
        Events.Lists.Num() == 1 && Events.Situations.Num() == 2);

    Handler.HandlePacket(WowOpcode::SMSG_THREAT_REMOVE, {5, 0xA0, 0x13, 1, 2});
    TestFalse(TEXT("Removal deletes only the specified participant"), Handler.FindThreatStatus(PlayerGuid).IsSet());
    TestTrue(TEXT("The remaining tank is still tracked for this mob"), Handler.FindThreatSituation(TankGuid, MobGuid).IsSet());
    Events = Handler.TakeThreatEvents();
    TestTrue(TEXT("Removal signals both the mob and the removed participant"),
        Events.Lists.Contains(MobGuid) && Events.Situations.Contains(PlayerGuid));

    Handler.HandlePacket(WowOpcode::SMSG_THREAT_CLEAR, {5, 0xA0, 0x13});
    TestFalse(TEXT("Clear removes the current mob"), Handler.FindThreatSituation(TankGuid, MobGuid).IsSet());
    TestTrue(TEXT("Clear preserves combat with another mob"), Handler.FindThreatSituation(TankGuid, SecondMobGuid).IsSet());
    Events = Handler.TakeThreatEvents();
    TestTrue(TEXT("Clear signals the mob and the former tank"), Events.Lists.Contains(MobGuid) && Events.Situations.Contains(TankGuid));
    Handler.EntityManager.Remove(SecondMobGuid);
    TestFalse(TEXT("Despawning a mob drops its threat state"), Handler.FindThreatStatus(TankGuid).IsSet());
    Handler.ResetThreatState();
    TestTrue(TEXT("A world reset discards queued signals"), Handler.TakeThreatEvents().Situations.IsEmpty());
    return true;
}

#endif
