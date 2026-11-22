#include "Misc/AutomationTest.h"
#include "WowPacketHandler.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowDirectPlayerFeedbackTest, "WowUnreal.Network.DirectPlayerFeedback",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FWowDirectPlayerFeedbackTest::RunTest(const FString&)
{
    FWowPacketHandler Handler;
    Handler.BindAreaId = 9;
    TArray<uint32> SoundKits;
    int32 Notifications = 0;
    Handler.OnDirectSound.AddLambda([&](uint32 Kit) { SoundKits.Add(Kit); });
    Handler.OnPlayerBound.AddLambda([&](uint64 Binder, uint32 Area)
    {
        TestEqual(TEXT("Uncompressed innkeeper GUID"), Binder, 0xF130012700000018ull);
        TestEqual(TEXT("Reported area"), Area, 87u);
        ++Notifications;
    });
    const TArray<uint8> Bound{0x18, 0, 0, 0, 0x27, 1, 0x30, 0xf1, 87, 0, 0, 0};
    const auto CheckInvalid = [&](uint16 Opcode, const TArray<uint8>& Packet)
    {
        for (int32 Cut = 0; Cut < Packet.Num(); ++Cut)
            Handler.HandlePacket(Opcode, TArray<uint8>(Packet.GetData(), Cut));
        TArray<uint8> Trailing = Packet;
        Trailing.Add(0);
        Handler.HandlePacket(Opcode, Trailing);
    };
    const TArray<uint8> Sound{9, 12, 0, 0}; // SoundEntries 3081.
    CheckInvalid(WowOpcode::SMSG_PLAYERBOUND, Bound);
    CheckInvalid(WowOpcode::SMSG_PLAY_SOUND, Sound);
    Handler.HandlePacket(WowOpcode::SMSG_PLAY_SOUND, {0, 0, 0, 0});
    TestTrue(TEXT("Invalid notices produce neither speech nor sound"), Notifications == 0 && SoundKits.IsEmpty());
    Handler.HandlePacket(WowOpcode::SMSG_PLAYERBOUND, Bound);
    TestTrue(TEXT("The bind notice emits only its chat and sound and never changes the bind point"),
        Notifications == 1 && SoundKits.Num() == 1 && SoundKits[0] == 1141 && Handler.BindAreaId == 9);

    Handler.HandlePacket(WowOpcode::SMSG_BINDPOINTUPDATE, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 87, 0, 0, 0});
    Handler.HandlePacket(WowOpcode::SMSG_PLAY_SOUND, Sound);
    TestTrue(TEXT("Only server bind coordinates set the home area and direct sound remains independent"),
        Handler.BindAreaId == 87 && Notifications == 1 && SoundKits.Num() == 2 && SoundKits[1] == 3081);
    return true;
}
#endif
