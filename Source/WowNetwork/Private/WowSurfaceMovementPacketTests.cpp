#include "WowConnectionManager.h"
#include "WowPacketHandler.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowSurfaceMovementPacketTest, "WowUnreal.Network.SurfaceMovementEffects",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowSurfaceMovementPacketTest::RunTest(const FString&)
{
    constexpr uint64 LocalGuid = 0x120034;
    constexpr uint64 RemoteGuid = 0x120035;
    FWowPacketHandler Handler;
    Handler.EntityManager.LocalPlayerGuid = LocalGuid;
    auto& Local = Handler.EntityManager.PromoteToTyped(LocalGuid, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    auto& Remote = Handler.EntityManager.PromoteToTyped(RemoteGuid, WowTypeMask::OBJECT | WowTypeMask::UNIT);
    Local.Movement.Position = FVector(2, 4, 6);
    int32 Sent = 0;
    uint32 ReplyOpcode = 0;
    TArray<uint8> Reply;
    Handler.OnSendPacket.BindLambda([&](uint32 Opcode, const TArray<uint8>& Bytes)
    {
        ++Sent;
        ReplyOpcode = Opcode;
        Reply = Bytes;
    });
    Handler.OnLocalSurfaceEffectsChanged.AddLambda([&](uint32 Flags, FWowMovementInfo& Move)
    {
        TestEqual(TEXT("Physics receives the resulting combined effect flags"), Move.MoveFlags, Flags);
        Move.Position.Z = 7.0;
    });
    const auto CheckReply = [&](uint32 Ack, uint32 Counter, uint32 Flags, uint32 ApplyBits)
    {
        TestEqual(TEXT("The apply and remove share the Wrath ACK opcode"), ReplyOpcode, Ack);
        FPacketReader Reader(Reply);
        TestEqual(TEXT("Effect ACK echoes the mover's packed GUID"), Reader.ReadPackedGuid(), LocalGuid);
        TestEqual(TEXT("Effect ACK echoes the order counter"), Reader.ReadU32(), Counter);
        TestEqual(TEXT("Effect ACK includes the updated capability bits"), Reader.ReadU32(), Flags);
        Reader.Skip(14);
        TestEqual(TEXT("Effect ACK samples feet after notifying physics"), Reader.ReadFloat(), 7.0f);
        Reader.Skip(8);
        TestEqual(TEXT("Effect ACK has exactly one trailing float32"), Reader.Remaining(), 4);
        TestEqual(TEXT("The trailing bytes are the original float on/off value"), Reader.ReadU32(), ApplyBits);
        TestEqual(TEXT("Local mover retains the applied effect flags"), Local.Movement.MoveFlags, Flags);
    };

    const TArray<uint8> LocalOrder = {0x05, 0x34, 0x12, 0x21, 0x43, 0x65, 0x87};
    const TArray<uint8> RemoteOrder = {0x05, 0x35, 0x12, 0x21, 0x43, 0x65, 0x87};
    for (int32 Length = 0; Length < LocalOrder.Num(); ++Length)
        Handler.HandlePacket(0x00DE, TArray<uint8>(LocalOrder.GetData(), Length));
    Handler.HandlePacket(0x00F2, RemoteOrder);
    TestEqual(TEXT("Only valid forced orders for the local mover may send ACKs"), Sent, 0);

    // Two framed login effects exercise the real compound dispatcher in wire order.
    TArray<uint8> Compound = {20, 0, 0, 0, 9, 0xDE, 0};
    Compound.Append(LocalOrder);
    Compound.Add(9);
    Compound.Add(0xF2);
    Compound.Add(0);
    TArray<uint8> SecondOrder = LocalOrder;
    ++SecondOrder[3];
    Compound.Append(SecondOrder);
    Handler.HandlePacket(0x051E, Compound);
    if (!TestEqual(TEXT("The login compound order emits both effect ACKs"), Sent, 2)) return false;
    CheckReply(0x02CF, 0x87654322, 0x30000000, 0x3F800000);

    Handler.HandlePacket(0x00F4, LocalOrder);
    CheckReply(0x00F6, 0x87654321, 0x70000000, 0x3F800000);
    Handler.HandlePacket(0x00DF, LocalOrder);
    CheckReply(0x02D0, 0x87654321, 0x60000000, 0u);
    Handler.HandlePacket(0x00F3, LocalOrder);
    CheckReply(0x02CF, 0x87654321, 0x40000000, 0u);
    Handler.HandlePacket(0x00F5, LocalOrder);
    CheckReply(0x00F6, 0x87654321, 0u, 0u);
    Handler.HandlePacket(0x00DE, LocalOrder);
    CheckReply(0x02D0, 0x87654321, 0x10000000, 0x3F800000);

    Remote.Movement.bHasActiveSpline = true;
    Remote.Movement.SplineDuration = 1000;
    const TArray<uint8> RemoteSpline = {5, 0x35, 0x12};
    for (const uint16 Opcode : {0x0309, 0x0305, 0x0307}) Handler.HandlePacket(Opcode, RemoteSpline);
    TestEqual(TEXT("Remote spline effects are combined"), Remote.Movement.MoveFlags, 0x70000000u);
    for (const uint16 Opcode : {0x030A, 0x0306, 0x0308}) Handler.HandlePacket(Opcode, RemoteSpline);
    TestEqual(TEXT("Remote spline effects clear independently"), Remote.Movement.MoveFlags, 0u);
    TestTrue(TEXT("Spline effect toggles preserve the server route"), Remote.Movement.bHasActiveSpline);

    FWowMovementInfo ObserverMove;
    ObserverMove.Position.Z = 14.5;
    ObserverMove.MoveFlags = 0x70000000u;
    for (const uint16 Opcode : {0x02B1, 0x02B0, 0x00F7})
    {
        Handler.HandlePacket(Opcode, UWowConnectionManager::BuildMovementPacket(RemoteGuid, ObserverMove, 5));
        TestEqual(TEXT("Full observer forms update the mover's position"), Remote.Movement.Position.Z, 14.5);
        TestEqual(TEXT("Full observer forms update the mover's flags"), Remote.Movement.MoveFlags, ObserverMove.MoveFlags);
        Remote.Movement.Position.Z = 0.0;
    }
    TestEqual(TEXT("Observer and spline forms never echo a local ACK"), Sent, 7);
    return true;
}

#endif
