#include "WowConnectionManager.h"
#include "WowOpcodes.h"
#include "WowPacketHandler.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowCinematicPacketsTest, "WowUnreal.Network.CinematicPackets",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowCinematicPacketsTest::RunTest(const FString&)
{
    FWowPacketHandler Handler;
    Handler.HandlePacket(0x00FA, {0x56, 0x34, 0x12, 0x00});
    const uint64 Revision = Handler.GetCinematicRevision();
    TestEqual(TEXT("00FA decodes a little-endian uint32"), Handler.GetCinematicSequence(), 0x00123456u);
    TestTrue(TEXT("A trigger has a nonzero revision"), Revision != 0);

    for (const TArray<uint8>& Body : TArray<TArray<uint8>>{{}, {81, 0, 0}, {81, 0, 0, 0, 0}, {0, 0, 0, 0}})
        Handler.HandlePacket(0x00FA, Body);
    TestEqual(TEXT("Malformed bodies preserve the cinematic"), Handler.GetCinematicSequence(), 0x00123456u);
    TestEqual(TEXT("Malformed bodies preserve the revision"), Handler.GetCinematicRevision(), Revision);
    TestFalse(TEXT("An unbound transport cannot start a camera"), Handler.NotifyCinematicCamera(Revision, 0));
    TestFalse(TEXT("An unbound transport cannot acknowledge completion"), Handler.FinishCinematic(Revision));

    TArray<uint32> Sent;
    Handler.OnSendPacket.BindLambda([&](uint32 Opcode, const TArray<uint8>& Body)
    {
        Sent.Add(Opcode);
        TestTrue(TEXT("Camera acknowledgements have no body"), Body.IsEmpty());
    });
    TestFalse(TEXT("A negative segment is rejected"), Handler.NotifyCinematicCamera(Revision, -1));
    TestFalse(TEXT("A segment cannot be skipped"), Handler.NotifyCinematicCamera(Revision, 1));
    TestFalse(TEXT("A stale revision cannot start a camera"), Handler.NotifyCinematicCamera(Revision - 1, 0));
    TestTrue(TEXT("No acknowledgements for rejected actions"), Sent.IsEmpty());

    for (int32 Segment = 0; Segment < 8; ++Segment)
    {
        TestTrue(TEXT("Each new segment sends 00FB"), Handler.NotifyCinematicCamera(Revision, Segment));
        TestFalse(TEXT("A camera segment cannot be acknowledged twice"), Handler.NotifyCinematicCamera(Revision, Segment));
    }
    TestFalse(TEXT("The sequence has at most eight camera slots"), Handler.NotifyCinematicCamera(Revision, 8));
    TestTrue(TEXT("Finish sends 00FC"), Handler.FinishCinematic(Revision));
    TestFalse(TEXT("A cinematic can finish only once"), Handler.FinishCinematic(Revision));
    TestEqual(TEXT("The finished sequence is cleared"), Handler.GetCinematicSequence(), 0u);
    const TArray<uint32> Expected = {0x00FB, 0x00FB, 0x00FB, 0x00FB, 0x00FB, 0x00FB, 0x00FB, 0x00FB, 0x00FC};
    TestTrue(TEXT("Exactly one empty 00FB per camera and one empty 00FC"), Sent == Expected);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowCinematicLifecycleTest, "WowUnreal.Network.CinematicLifecycle",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowCinematicLifecycleTest::RunTest(const FString&)
{
    auto* Connection = NewObject<UWowConnectionManager>();
    auto& Handler = Connection->PacketHandler;
    TArray<uint32> Sent;
    Handler.OnSendPacket.BindLambda([&](uint32 Opcode, const TArray<uint8>& Body)
    {
        Sent.Add(Opcode);
        TestTrue(TEXT("Camera acknowledgements have no body"), Body.IsEmpty());
    });

    Handler.HandlePacket(0x00FA, {81, 0, 0, 0});
    const uint64 LoginRevision = Handler.GetCinematicRevision();
    TArray<uint8> Location;
    Location.SetNumZeroed(20);
    Handler.HandlePacket(WowOpcode::SMSG_LOGIN_VERIFY_WORLD, Location);
    TestEqual(TEXT("Map verification keeps an early trigger"), Handler.GetCinematicSequence(), 81u);
    TestEqual(TEXT("Map verification keeps the trigger revision"), Handler.GetCinematicRevision(), LoginRevision);
    TestTrue(TEXT("No camera ACK until playback actually starts"), Sent.IsEmpty());
    TestTrue(TEXT("The early trigger can start after login"), Handler.NotifyCinematicCamera(LoginRevision, 0));

    Handler.HandlePacket(0x00FA, {81, 0, 0, 0});
    const uint64 ReplayRevision = Handler.GetCinematicRevision();
    TestTrue(TEXT("A new trigger replaces even the same sequence"), ReplayRevision != LoginRevision);
    TestFalse(TEXT("The replaced camera cannot continue"), Handler.NotifyCinematicCamera(LoginRevision, 1));
    TestFalse(TEXT("The replaced camera cannot acknowledge completion"), Handler.FinishCinematic(LoginRevision));
    TestEqual(TEXT("Replacement never sends an ACK for the previous camera"), Sent.Num(), 1);
    TestTrue(TEXT("A sequence without usable camera data still sends 00FC"), Handler.FinishCinematic(ReplayRevision));
    const TArray<uint32> Expected = {0x00FB, 0x00FC};
    TestTrue(TEXT("Missing camera data does not synthesize a segment start"), Sent == Expected);

    Handler.HandlePacket(0x00FA, {21, 0, 0, 0});
    const uint64 MapRevision = Handler.GetCinematicRevision();
    Handler.HandlePacket(WowOpcode::SMSG_TRANSFER_PENDING, {1, 0, 0, 0});
    Handler.HandlePacket(WowOpcode::SMSG_NEW_WORLD, {1, 0, 0, 0});
    TestEqual(TEXT("A pending or malformed transfer keeps the request"), Handler.GetCinematicRevision(), MapRevision);
    Location[0] = 1;
    Handler.HandlePacket(WowOpcode::SMSG_NEW_WORLD, Location);
    TestEqual(TEXT("A confirmed world transfer clears the request"), Handler.GetCinematicSequence(), 0u);
    TestFalse(TEXT("A camera from the previous world cannot acknowledge completion"), Handler.FinishCinematic(MapRevision));
    TestTrue(TEXT("A world transfer sends no cinematic acknowledgements"), Sent == Expected);

    Handler.HandlePacket(0x00FA, {21, 0, 0, 0});
    const uint64 DestinationRevision = Handler.GetCinematicRevision();
    TestTrue(TEXT("A new world can receive its own request"), Handler.NotifyCinematicCamera(DestinationRevision, 0));
    Connection->Disconnect();
    TestEqual(TEXT("Disconnect clears the outstanding sequence"), Handler.GetCinematicSequence(), 0u);
    TestTrue(TEXT("Disconnect invalidates pending camera callbacks"), Handler.GetCinematicRevision() != DestinationRevision);
    TestFalse(TEXT("A disconnected camera cannot acknowledge completion"), Handler.FinishCinematic(DestinationRevision));
    TestEqual(TEXT("Disconnect did not send 00FC"), Sent.Num(), 3);
    return true;
}

#endif
