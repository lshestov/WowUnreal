#include "WowConnectionManager.h"
#include "WowOpcodes.h"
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
    Handler.HandlePacket(0x030B, RemoteSpline);
    Handler.HandlePacket(0x030E, RemoteSpline);
    Handler.HandlePacket(0x030C, {5, 0x35, 0x12, 0});
    TestEqual(TEXT("Swim and walk coexist; a trailing byte invalidates the order"), Remote.Movement.MoveFlags, 0x00200100u);
    Handler.HandlePacket(0x030C, RemoteSpline);
    Handler.HandlePacket(0x030D, RemoteSpline);
    TestEqual(TEXT("Leaving water and switching to run clears both independent flags"), Remote.Movement.MoveFlags, 0u);
    TestTrue(TEXT("Changing creature locomotion keeps its active route"), Remote.Movement.bHasActiveSpline);
    Remote.Movement.MoveFlags = 0x00200011u;
    Handler.HandlePacket(0x031A, RemoteSpline);
    TestTrue(TEXT("Rooting the creature stops its route while preserving swim and turning"),
        !Remote.Movement.bHasActiveSpline && Remote.Movement.MoveFlags == 0x00200810u);
    Handler.HandlePacket(0x0304, RemoteSpline);
    TestEqual(TEXT("Spline unroot clears just the root flag"), Remote.Movement.MoveFlags, 0x00200010u);
    Remote.Movement.MoveFlags |= WowMovementFlags::FALLING;
    Handler.HandlePacket(0x04D3, RemoteSpline);
    TestEqual(TEXT("Disabling gravity stops free fall and preserves swim mode"), Remote.Movement.MoveFlags, 0x00200410u);
    Handler.HandlePacket(0x04D4, RemoteSpline);
    TestEqual(TEXT("Enabling gravity restores terrain grounding for this mover"), Remote.Movement.MoveFlags, 0x00200010u);

    using namespace WowMovementFlags;
    auto& Flight = Remote.Movement;
    Handler.HandlePacket(0x0422, RemoteSpline);
    TestEqual(TEXT("An ordinary spline flight message cannot grant the missing flight permission"), Flight.MoveFlags, 0x00200010u);
    Flight.MoveFlags = CAN_FLY | FALLING | SWIMMING | SPLINE_ELEVATION | PENDING_BACKWARD;
    Flight.bHasActiveSpline = true;
    Flight.SplineFlags = WowSplineFlags::Flying;
    Handler.HandlePacket(0x0422, RemoteSpline);
    TestEqual(TEXT("A permitted creature starts flight and resolves the queued backward action"), Flight.MoveFlags, CAN_FLY | FLYING | 2u);
    TestTrue(TEXT("Starting flight preserves the existing route"), Flight.bHasActiveSpline);
    Flight.MoveFlags |= ASCENDING | PITCH_UP;
    Flight.Pitch = 0.6f;
    Handler.HandlePacket(0x0423, RemoteSpline);
    TestTrue(TEXT("Ending flight on an airborne spline resets pitch and defers height to the path"),
        Flight.MoveFlags == (CAN_FLY | 2u) && Flight.Pitch == 0 && Flight.SplineFlightFallStartedAt == 0);
    Flight.bHasActiveSpline = false;
    Flight.MoveFlags |= PENDING_ROOT;
    Handler.HandlePacket(0x0422, RemoteSpline);
    TestFalse(TEXT("A pending root prevents takeoff"), (Flight.MoveFlags & FLYING) != 0);
    Flight.MoveFlags = CAN_FLY | FLYING;
    TArray<uint8> InvalidSplineFlight = RemoteSpline;
    InvalidSplineFlight.Add(0);
    Handler.HandlePacket(0x0423, InvalidSplineFlight);
    TestEqual(TEXT("Only an exact packed GUID can change flight"), Flight.MoveFlags, CAN_FLY | FLYING);
    Handler.HandlePacket(0x0423, RemoteSpline);
    TestTrue(TEXT("Free flight ends in a gravity-driven descent while keeping the flight permission"),
        Flight.MoveFlags == (CAN_FLY | FALLING) && Flight.SplineFlightFallStartedAt > 0 &&
        FMath::IsNearlyEqual(Flight.GetSplineFlightFallDistance(Flight.SplineFlightFallStartedAt + 0.5), 2.411388, .001));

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

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowObserverFlightMovementTest, "WowUnreal.Network.ObserverFlightMovement",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowObserverFlightMovementTest::RunTest(const FString&)
{
    using namespace WowMovementFlags;
    constexpr uint64 LocalGuid = 0x8801;
    constexpr uint64 RemoteGuid = 0x8802;
    constexpr uint32 ForwardMovement = 0x00000001;
    constexpr uint32 SplineEnabled = 0x08000000;
    constexpr uint32 Types = WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER;
    FWowPacketHandler Handler;
    Handler.EntityManager.LocalPlayerGuid = LocalGuid;
    const auto& Local = Handler.EntityManager.PromoteToTyped(LocalGuid, Types);
    auto& Remote = Handler.EntityManager.PromoteToTyped(RemoteGuid, Types);
    Remote.Movement.RunSpeed = 7.5f;
    Remote.Movement.bHasActiveSpline = true;
    Remote.Movement.SplineWaypoints = {FVector(1.0, 2.0, 3.0), FVector(3.0, 4.0, 5.0)};
    int32 RemoteUpdates = 0;
    int32 Replies = 0;
    Handler.EntityManager.OnEntityUpdated.AddLambda([&](const FWowEntity& Entity)
    {
        if (Entity.Guid == RemoteGuid) ++RemoteUpdates;
    });
    Handler.OnSendPacket.BindLambda([&](uint32, const TArray<uint8>&) { ++Replies; });

    FWowMovementInfo Pose;
    Pose.Position = FVector(4.0, 5.0, 6.0);
    Pose.Orientation = -.4f;
    Pose.MoveFlags = CAN_FLY | SplineEnabled;
    Handler.HandlePacket(WowOpcode::MSG_MOVE_UPDATE_CAN_FLY, UWowConnectionManager::BuildMovementPacket(RemoteGuid, Pose, 1));
    TestTrue(TEXT("A stock grant changes permission, keeps the active route and does not take off"),
        Remote.Movement.MoveFlags == Pose.MoveFlags && Remote.Movement.Position == Pose.Position
        && Remote.Movement.bHasActiveSpline && Remote.Movement.SplineWaypoints.Num() == 2 && Remote.Movement.RunSpeed == 7.5f);

    Pose.MoveFlags = CAN_FLY | FLYING | ForwardMovement;
    Pose.MoveFlags2 = WowMovementFlag2::AlwaysAllowPitching;
    Pose.Position.Z = 16.0;
    Pose.Pitch = .45f;
    Handler.HandlePacket(WowOpcode::CMSG_MOVE_SET_FLY, UWowConnectionManager::BuildMovementPacket(RemoteGuid, Pose, 2));
    TestTrue(TEXT("AzerothCore forwards its 0346 takeoff to observers with position, orientation, second flags and pitch"),
        Remote.Movement.MoveFlags == Pose.MoveFlags && Remote.Movement.MoveFlags2 == Pose.MoveFlags2
        && Remote.Movement.Position == Pose.Position && Remote.Movement.Orientation == Pose.Orientation
        && Remote.Movement.Pitch == Pose.Pitch && !Remote.Movement.bHasActiveSpline);

    Pose.MoveFlags = FALLING | ForwardMovement;
    Pose.FallTime = 42;
    Pose.JumpXYSpeed = 6.0f;
    const auto Revoke = UWowConnectionManager::BuildMovementPacket(RemoteGuid, Pose, 3);
    Handler.HandlePacket(WowOpcode::MSG_MOVE_UPDATE_CAN_FLY, Revoke);
    TestTrue(TEXT("A stock revoke clears permission and pitch and preserves the realm's fall data"),
        Remote.Movement.MoveFlags == Pose.MoveFlags && Remote.Movement.Pitch == 0.0f
        && Remote.Movement.FallTime == 42 && Remote.Movement.JumpXYSpeed == 6.0f && RemoteUpdates == 3);

    auto Truncated = Revoke;
    Truncated.Pop();
    Handler.HandlePacket(WowOpcode::MSG_MOVE_UPDATE_CAN_FLY, Truncated);
    Handler.HandlePacket(WowOpcode::CMSG_MOVE_SET_FLY, UWowConnectionManager::BuildMovementPacket(LocalGuid, Pose, 4));
    Handler.ActiveMoverOverride = RemoteGuid;
    Handler.HandlePacket(WowOpcode::MSG_MOVE_UPDATE_CAN_FLY, Revoke);
    TestTrue(TEXT("Incomplete forms and this session's movers are ignored without an observer ACK"),
        RemoteUpdates == 3 && Local.Movement.MoveFlags == 0 && Replies == 0);
    return true;
}

#endif
