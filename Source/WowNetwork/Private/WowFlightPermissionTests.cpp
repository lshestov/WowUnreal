#include "WowPacketHandler.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowLocalFlightPermissionTest, "WowUnreal.Network.LocalFlightPermission",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowLocalFlightPermissionTest::RunTest(const FString&)
{
    constexpr uint64 LocalGuid = 0x120034;
    constexpr uint64 OtherGuid = 0x120035;
    constexpr uint32 Counter = 0x12345678;
    const TArray<uint8> Order = {0x05, 0x34, 0x12, 0x78, 0x56, 0x34, 0x12};
    FWowPacketHandler Handler;
    Handler.EntityManager.LocalPlayerGuid = LocalGuid;
    auto& Local = Handler.EntityManager.PromoteToTyped(LocalGuid, WowTypeMask::PLAYER);
    auto& Other = Handler.EntityManager.PromoteToTyped(OtherGuid, WowTypeMask::PLAYER);
    Local.Movement.Position = FVector(100.0, 250.0, 56.0);
    Local.Movement.Orientation = 1.25f;
    TArray<TArray<uint8>> SentAcks;
    Handler.OnSendPacket.BindLambda([&](uint32 Opcode, const TArray<uint8>& Packet)
    {
        TestEqual(TEXT("Either flight order uses client opcode 0x0345"), Opcode, 0x0345u);
        SentAcks.Add(Packet);
    });

    for (int32 Length = 0; Length < Order.Num(); ++Length)
        Handler.HandlePacket(0x0343, TArray<uint8>(Order.GetData(), Length));
    TArray<uint8> Oversize = Order;
    Oversize.Add(0);
    Handler.HandlePacket(0x0344, Oversize);
    TArray<uint8> OtherOrder = Order;
    OtherOrder[1] = 0x35;
    Handler.HandlePacket(0x0343, OtherOrder);
    TestEqual(TEXT("Truncated, oversized and foreign orders produce no ACK"), SentAcks.Num(), 0);
    TestEqual(TEXT("Foreign orders cannot change another mover"), Other.Movement.MoveFlags, 0u);

    const auto CheckAck = [&](int32 ExpectedCount, uint32 Flags, float Z, float Apply)
    {
        if (!TestEqual(TEXT("A valid local order produces exactly one ACK"), SentAcks.Num(), ExpectedCount)) return;
        FPacketReader Reader(SentAcks.Last());
        TestEqual(TEXT("ACK begins with the original packed GUID"), Reader.ReadPackedGuid(), LocalGuid);
        TestEqual(TEXT("ACK echoes the full little-endian order counter"), Reader.ReadU32(), Counter);
        TestEqual(TEXT("Movement snapshot has the expected flight/fall flags"), Reader.ReadU32(), Flags);
        TestEqual(TEXT("Secondary flags appear before the movement clock"), Reader.ReadU16(), uint16(0));
        Reader.ReadU32(); // Movement clock.
        TestEqual(TEXT("Movement position X"), Reader.ReadFloat(), 100.0f);
        TestEqual(TEXT("Movement position Y"), Reader.ReadFloat(), 250.0f);
        TestEqual(TEXT("Movement position Z"), Reader.ReadFloat(), Z);
        TestEqual(TEXT("Movement orientation"), Reader.ReadFloat(), 1.25f);
        TestEqual(TEXT("New fall starts at time zero"), Reader.ReadU32(), 0u);
        if (Flags & 0x00001000)
        {
            TestEqual(TEXT("Removing flight starts with no upward momentum"), Reader.ReadFloat(), 0.0f);
            TestEqual(TEXT("Fall direction sine"), Reader.ReadFloat(), 0.0f);
            TestEqual(TEXT("Fall direction cosine"), Reader.ReadFloat(), 1.0f);
            TestEqual(TEXT("The stationary mover has no horizontal falling speed"), Reader.ReadFloat(), 0.0f);
        }
        TestEqual(TEXT("The exact float apply field follows movement data"), Reader.ReadFloat(), Apply);
        TestEqual(TEXT("ACK has no extra fields"), Reader.Remaining(), 0);
    };

    Handler.HandlePacket(0x0343, Order);
    CheckAck(1, 0x01000000, 56.0f, 1.0f);
    TestEqual(TEXT("A grant permits takeoff while keeping the mover grounded"), Local.Movement.MoveFlags, 0x01000000u);
    Handler.HandlePacket(0x0344, Order);
    CheckAck(2, 0, 56.0f, 0.0f);
    TestEqual(TEXT("Removing permission on the ground does not start falling"), Local.Movement.MoveFlags, 0u);

    FWowMovementInfo Flying = Local.Movement;
    Flying.Position.Z = 72.0;
    Flying.MoveFlags = 0x03400080; // CAN_FLY, FLYING, ASCENDING and PITCH_DOWN.
    Flying.Pitch = 0.4f;
    Flying.JumpZSpeed = 6.0f;
    Handler.RememberLocalMovement(LocalGuid, Flying);
    Handler.OnLocalFlightPermissionChanged.AddLambda([&](bool bCanFly, FWowMovementInfo& Report)
    {
        TestFalse(TEXT("The local mover receives the revoke before the ACK"), bCanFly);
        TestEqual(TEXT("The transition uses the most recent movement"), Report.Position.Z, 72.0);
        Report.Position.Z = 73.0;
    });
    Handler.HandlePacket(0x0344, Order);
    CheckAck(3, 0x00001000, 73.0f, 0.0f);
    TestEqual(TEXT("The local player state keeps the fall and clears flight bits"), Local.Movement.MoveFlags, 0x00001000u);

    return true;
}

#endif
