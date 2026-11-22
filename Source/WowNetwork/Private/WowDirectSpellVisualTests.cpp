#include "WowPacketHandler.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowDirectSpellVisualTest, "WowUnreal.Network.DirectSpellVisualKits",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowDirectSpellVisualTest::RunTest(const FString&)
{
    constexpr uint64 Trainer = 0xF130000002B00001;
    constexpr uint64 Player = 0x1234;
    FWowPacketHandler Handler;
    Handler.EntityManager.PromoteToTyped(Trainer, WowTypeMask::OBJECT | WowTypeMask::UNIT);
    Handler.EntityManager.PromoteToTyped(Player, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    struct FPlayed { uint64 Owner; uint32 Kit; bool bImpact; };
    TArray<FPlayed> Played;
    Handler.OnDirectSpellVisual.AddLambda([&Played](uint64 Owner, uint32 Kit, bool bImpact)
    {
        Played.Add({Owner, Kit, bImpact});
    });

    const TArray<uint8> TrainerVisual = {1, 0, 0xB0, 2, 0, 0, 0x30, 0xF1, 179, 0, 0, 0};
    Handler.HandlePacket(WowOpcode::SMSG_PLAY_SPELL_VISUAL, TrainerVisual);
    Handler.HandlePacket(WowOpcode::SMSG_PLAY_SPELL_IMPACT, {0x34, 0x12, 0, 0, 0, 0, 0, 0, 0x6A, 1, 0, 0});
    if (TestEqual(TEXT("Both direct kit forms reach the presentation delegate"), Played.Num(), 2))
    {
        TestTrue(TEXT("The trainer plays the direct cast kit on their own model"),
            Played[0].Owner == Trainer && Played[0].Kit == 179 && !Played[0].bImpact);
        TestTrue(TEXT("The player receives the authored impact kit independently of a spell cast"),
            Played[1].Owner == Player && Played[1].Kit == 362 && Played[1].bImpact);
    }
    TArray<uint8> Incomplete = TrainerVisual;
    Incomplete.Pop();
    Handler.HandlePacket(WowOpcode::SMSG_PLAY_SPELL_VISUAL, Incomplete);
    TestEqual(TEXT("An incomplete kit does not publish a presentation event"), Played.Num(), 2);
    return true;
}

#endif
