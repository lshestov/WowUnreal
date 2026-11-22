#include "WowPacketHandler.h"
#include "WowOpcodes.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowWorldSessionPackets, "WowUnreal.Network.WorldSessionPackets",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowWorldSessionPackets::RunTest(const FString&)
{
    FWowPacketHandler Handler;
    Handler.HandlePacket(WowOpcode::SMSG_ACCOUNT_DATA_TIMES,
        {99,0,0,0, 1, 0x15,0,0,0, 1,0,0,0, 2,0,0,0, 3,0,0,0});
    Handler.HandlePacket(WowOpcode::SMSG_ACCOUNT_DATA_TIMES,
        {100,0,0,0, 1, 0xea,0,0,0, 4,0,0,0, 5,0,0,0, 6,0,0,0, 7,0,0,0, 8,0,0,0});
    Handler.HandlePacket(WowOpcode::SMSG_ACCOUNT_DATA_TIMES,{0,0,0,0, 1, 5,0,0,0, 9,0,0,0});
    TestEqual(TEXT("Masks merge across character selection and login"), Handler.AccountDataTimes.KnownMask, 0xffu);
    TestEqual(TEXT("Short packet preserves clock"), Handler.AccountDataTimes.ServerTime, 100u);
    TestEqual(TEXT("Sparse global slot retained"), Handler.AccountDataTimes.Timestamps[4], 3u);
    TestEqual(TEXT("Last character slot decoded"), Handler.AccountDataTimes.Timestamps[7], 8u);
    Handler.ClearCharacterAccountTimes();
    TestEqual(TEXT("Global timestamps survive logout"), Handler.AccountDataTimes.KnownMask, 0x15u);
    TestEqual(TEXT("Character timestamps are cleared"), Handler.AccountDataTimes.Timestamps[7], 0u);

    Handler.HandlePacket(WowOpcode::SMSG_INSTANCE_DIFFICULTY,{3,0,0,0, 1,0,0,0});
    Handler.HandlePacket(WowOpcode::SMSG_INSTANCE_DIFFICULTY,{2,0,0,0});
    TestEqual(TEXT("Map difficulty is independent of preference"), Handler.InstanceDifficulty, 3u);
    TestEqual(TEXT("Dynamic heroic state retained"), Handler.DynamicDifficulty, 1u);

    Handler.EntityManager.LocalPlayerGuid = 42;
    auto& Player = Handler.EntityManager.PromoteToTyped(42, WowTypeMask::PLAYER);
    Player.SetField(UnitField::BYTES_1, 0x35241300);
    int32 PoseChanges = 0;
    Handler.EntityManager.OnEntityUpdated.AddLambda([&](const FWowEntity&){ ++PoseChanges; });
    Handler.HandlePacket(WowOpcode::SMSG_STANDSTATE_UPDATE, {1});
    Handler.HandlePacket(WowOpcode::SMSG_STANDSTATE_UPDATE, {1});
    Handler.HandlePacket(WowOpcode::SMSG_STANDSTATE_UPDATE, {0,0});
    TestEqual(TEXT("Pose update preserves adjacent bytes"), Player.GetField(UnitField::BYTES_1), 0x35241301u);
    TestEqual(TEXT("Renderer receives one changed pose"), PoseChanges, 1);
    int32 Sounds = 0;
    Handler.OnObjectSound.AddLambda([&](uint32 Sound, uint64 Object){
        TestEqual(TEXT("Sound kit"), Sound, 513u);
        TestEqual(TEXT("Full source GUID"), Object, uint64(42));
        ++Sounds;
    });
    Handler.HandlePacket(WowOpcode::SMSG_PLAY_OBJECT_SOUND, {1,2,0,0, 42,0,0,0,0,0,0,0});
    Handler.HandlePacket(WowOpcode::SMSG_PLAY_OBJECT_SOUND, {1,2,0,0, 77,0,0,0,0,0,0,0});
    TestEqual(TEXT("Only visible source plays"), Sounds, 1);

    Handler.LocalMeleeAttacking = true;
    Handler.HasPendingAttackCast = true;
    int32 AttackStops = 0;
    Handler.OnSendPacket.BindLambda([&](uint32 Opcode, const TArray<uint8>& Data){
        if (Opcode==WowOpcode::CMSG_ATTACKSTOP && Data.IsEmpty()) ++AttackStops;
    });
    Handler.HandlePacket(WowOpcode::SMSG_CANCEL_COMBAT, {0});
    TestTrue(TEXT("Malformed cancel leaves auto-attack active"),Handler.LocalMeleeAttacking);
    Handler.HandlePacket(WowOpcode::SMSG_CANCEL_COMBAT, {});
    Handler.HandlePacket(WowOpcode::SMSG_CANCEL_COMBAT, {});
    TestFalse(TEXT("Server cancels melee"), Handler.LocalMeleeAttacking);
    TestFalse(TEXT("Server resolves pending attack"), Handler.HasPendingAttackCast);
    TestEqual(TEXT("One empty attack-stop reply"), AttackStops, 1);

    int32 Failures = 0;
    Handler.OnSpellFailure.AddLambda([&](uint64, uint32, uint8){ ++Failures; });
    const TArray<uint8> Failure = {1,42, 5, 42,0,0,0, 27};
    Handler.HandlePacket(WowOpcode::SMSG_CAST_FAILED,{5,42,0,0,0,27});
    Handler.HandlePacket(WowOpcode::SMSG_SPELL_FAILURE, Failure);
    Handler.HandlePacket(WowOpcode::SMSG_SPELL_FAILED_OTHER, Failure);
    TestEqual(TEXT("Three notifications resolve one cast"), Failures, 1);
    Handler.HandlePacket(WowOpcode::SMSG_SPELL_FAILED_OTHER, {1,71, 6, 42,0,0,0, 27});
    TestEqual(TEXT("Other observer can resolve a failure independently"), Failures, 2);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowCastFailureWords, "WowUnreal.Network.CastFailureWords",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowCastFailureWords::RunTest(const FString&)
{
    FWowPacketHandler Handler;
    Handler.EntityManager.LocalPlayerGuid = 42;
    int32 Failures = 0;
    Handler.OnSpellFailure.AddLambda([&](uint64, uint32, uint8) { ++Failures; });
    // The nearby-caster variant has no reagent field. The private result supplies it.
    Handler.HandlePacket(WowOpcode::SMSG_SPELL_FAILURE, {1,42, 1, 133,0,0,0, 100});
    Handler.HandlePacket(WowOpcode::SMSG_CAST_FAILED, {1, 133,0,0,0, 100, 0x7c,0x42,0,0});
    Handler.HandlePacket(WowOpcode::SMSG_SPELL_FAILED_OTHER, {1,42, 1, 133,0,0,0, 100});
    TestEqual(TEXT("One failed cast for all three messages"), Failures, 1);
    TestEqual(TEXT("One combat event including private details"), Handler.CombatHistory.Num(), 1);
    if (const auto* Entry = Handler.CombatHistory.Find(Handler.CombatHistory.First()))
        TestEqual(TEXT("Exact reagent supplied by server"), Entry->CastFailureArgs.First, 17020u);
    Handler.HandlePacket(WowOpcode::SMSG_CAST_FAILED, {2, 133,0,0,0, 100});
    Handler.HandlePacket(WowOpcode::SMSG_CAST_FAILED, {2, 133,0,0,0, 150, 43,0,0,0});
    Handler.HandlePacket(WowOpcode::SMSG_CAST_FAILED, {2, 133,0,0,0, 27, 1,0,0,0});
    TestEqual(TEXT("Malformed reason-specific suffixes leave the cast state alone"), Failures, 1);
    Handler.HandlePacket(WowOpcode::SMSG_CAST_FAILED, {2, 133,0,0,0, 150, 43,0,0,0, 75,0,0,0});
    if (const auto* Entry = Handler.CombatHistory.Find(Handler.CombatHistory.End() - 1))
    {
        TestEqual(TEXT("Skill ID"), Entry->CastFailureArgs.First, 43u);
        TestEqual(TEXT("Required skill rank"), Entry->CastFailureArgs.Second, 75u);
    }
    for (int Count = 0; Count <= 2; ++Count)
    {
        TArray<uint8> Totems = {uint8(3 + Count), 133,0,0,0, 131};
        Totems.AddZeroed(Count * 4);
        Handler.HandlePacket(WowOpcode::SMSG_CAST_FAILED, Totems);
    }
    TestEqual(TEXT("Totem orders support zero, one or two items"), Failures, 5);
    return true;
}
#endif
