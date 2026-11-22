#include "WowOpcodes.h"
#include "WowPacketHandler.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowTutorialPacketsTest, "WowUnreal.Network.TutorialPackets",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FWowTutorialPacketsTest::RunTest(const FString& Parameters)
{
    FWowPacketHandler Handler;
    int32 FlagsChanged = 0;
    Handler.OnTutorialFlagsChanged.AddLambda([&] { ++FlagsChanged; });

    TArray<uint8> Snapshot;
    Snapshot.Init(0, 32);
    Snapshot[4] = 0x04;   // Tutorial index 34, byte 0 of word 1.
    Snapshot[31] = 0x80; // Tutorial index 255, byte 3 of word 7.

    for (int32 Length = 0; Length < Snapshot.Num(); ++Length)
    {
        TArray<uint8> Truncated;
        Truncated.Append(Snapshot.GetData(), Length);
        Handler.HandlePacket(WowOpcode::SMSG_TUTORIAL_FLAGS, Truncated);
    }
    TestFalse(TEXT("Every incomplete realm snapshot leaves state unavailable"), Handler.HasTutorialFlags());
    TestEqual(TEXT("Incomplete snapshots do not notify the UI"), FlagsChanged, 0);

    Handler.HandlePacket(WowOpcode::SMSG_TUTORIAL_FLAGS, Snapshot);
    TestTrue(TEXT("Realm login hydrates tutorial flags without a player entity"), Handler.HasTutorialFlags());
    TestTrue(TEXT("Snapshot decodes the correct low and high words"),
        Handler.IsTutorialFlagged(34) && Handler.IsTutorialFlagged(255) && !Handler.IsTutorialFlagged(33));
    TestTrue(TEXT("Can reset when some tutorial progress exists"), Handler.HasAnyTutorialFlag());
    TestEqual(TEXT("Ready state notifies the UI"), FlagsChanged, 1);

    TArray<uint8> Oversized = Snapshot;
    Oversized.Add(0);
    Handler.HandlePacket(WowOpcode::SMSG_TUTORIAL_FLAGS, Oversized);
    TestEqual(TEXT("Oversized snapshots leave state unchanged"), FlagsChanged, 1);

    uint32 Opcode = 0;
    TArray<uint8> Payload;
    int32 Sent = 0;
    Handler.OnSendPacket.BindLambda([&](uint32 SentOpcode, const TArray<uint8>& SentPayload)
    {
        Opcode = SentOpcode;
        Payload = SentPayload;
        ++Sent;
    });
    TestFalse(TEXT("A duplicate flag is never sent"), Handler.SetTutorialFlag(34));
    TestFalse(TEXT("Negative tutorial indices are rejected"), Handler.SetTutorialFlag(-1));
    TestFalse(TEXT("Indices beyond the account flags are rejected"), Handler.SetTutorialFlag(256));
    TestEqual(TEXT("No invalid or duplicate command reaches the transport"), Sent, 0);

    TestTrue(TEXT("A valid flag is queued"), Handler.SetTutorialFlag(254));
    TestEqual(TEXT("Flag opcode"), Opcode, uint32(0x00FE));
    const TArray<uint8> ExpectedFlagPayload = {0xFE, 0, 0, 0};
    TestTrue(TEXT("Flag uses a four-byte little-endian index"), Payload == ExpectedFlagPayload);
    TestTrue(TEXT("No server acknowledgement is needed to read the newly flagged bit"),
        Handler.IsTutorialFlagged(254));

    TestTrue(TEXT("Clear queues the account-wide completion command"), Handler.SetAllTutorialFlags(true));
    TestEqual(TEXT("Clear opcode"), Opcode, uint32(0x00FF));
    TestTrue(TEXT("Clear has no payload"), Payload.IsEmpty());
    TestTrue(TEXT("Clear sets even the first and last bits of the account snapshot"),
        Handler.IsTutorialFlagged(0) && Handler.IsTutorialFlagged(255));

    TestTrue(TEXT("Reset queues the account-wide unset command"), Handler.SetAllTutorialFlags(false));
    TestEqual(TEXT("Reset opcode"), Opcode, uint32(0x0100));
    TestTrue(TEXT("Reset has no payload"), Payload.IsEmpty());
    TestFalse(TEXT("Reset clears all progress"), Handler.HasAnyTutorialFlag());
    TestTrue(TEXT("Reset retains known account state"), Handler.HasTutorialFlags());
    TestEqual(TEXT("Each effective mutating command notifies the UI"), FlagsChanged, 4);

    Handler.ResetTutorialFlags();
    TestFalse(TEXT("Realm disconnect makes the old account snapshot unavailable"), Handler.HasTutorialFlags());
    Handler.HandlePacket(WowOpcode::SMSG_TUTORIAL_FLAGS, Snapshot);
    TestTrue(TEXT("Realm reconnect uses the new authoritative snapshot"), Handler.IsTutorialFlagged(255));

    return true;
}
#endif
