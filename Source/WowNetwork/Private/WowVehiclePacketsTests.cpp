#include "Misc/AutomationTest.h"
#include "WowPacketHandler.h"

#if WITH_DEV_AUTOMATION_TESTS
namespace
{
constexpr uint64 VehicleGuid = 0xF130000000000069ull;
constexpr uint64 RiderGuid = 0x120034;

template <typename T>
void AppendVehicleField(TArray<uint8>& Body, T Value)
{
    Body.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value));
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowVehicleBoardingCoordinatesTest, "WowUnreal.Network.VehicleBoardingCoordinates",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FWowVehicleBoardingCoordinatesTest::RunTest(const FString&)
{
    FWowPacketHandler Handler;
    auto& Entities = Handler.EntityManager;
    Entities.LocalPlayerGuid = 1; // The test observes a different rider.
    auto& Rider = Entities.PromoteToTyped(RiderGuid, WowTypeMask::PLAYER);
    auto& Vehicle = Entities.PromoteToTyped(VehicleGuid, WowTypeMask::UNIT);
    Vehicle.VehicleId = 244;
    Vehicle.Movement.Position = FVector(100, 200, 40);
    Vehicle.Movement.Orientation = PI * 0.5f;
    Rider.Movement.Position = FVector(97, 199, 40);

    // SMSG_MONSTER_MOVE_TRANSPORT: packed rider, packed parent, seat, spline route.
    TArray<uint8> Boarding{0x05, 0x34, 0x12, 0xc1, 0x69, 0x30, 0xf1, 2, 0};
    for (float Part : {1.25f, -2.f, 3.f}) AppendVehicleField(Boarding, Part);
    AppendVehicleField(Boarding, uint32(0x12345678));
    Boarding.Add(0);
    AppendVehicleField(Boarding, uint32(0x00800000)); // TransportEnter.
    AppendVehicleField(Boarding, uint32(1000));
    AppendVehicleField(Boarding, uint32(1));
    for (float Part : {2.25f, -1.f, 3.5f}) AppendVehicleField(Boarding, Part);

    int32 Updates = 0;
    int32 LocalRoutes = 0;
    Entities.OnEntityUpdated.AddLambda([&](const FWowEntity& Entity) { if (Entity.Guid == RiderGuid) ++Updates; });
    Handler.OnLocalMonsterMove.AddLambda([&](const FWowMovementInfo&) { ++LocalRoutes; });
    Handler.OnSendPacket.BindLambda([&](uint32, const TArray<uint8>&) { AddError(TEXT("An observer must never send movement")); });
    for (int32 Length = 0; Length < Boarding.Num(); ++Length)
        Handler.HandlePacket(0x02AE, TArray<uint8>(Boarding.GetData(), Length));
    auto Trailing = Boarding;
    Trailing.Add(0);
    Handler.HandlePacket(0x02AE, Trailing);
    TestTrue(TEXT("Every malformed length preserves the original observation"),
        Updates == 0 && !Rider.Movement.TransportGuid && Rider.Movement.Position == FVector(97, 199, 40));

    Handler.HandlePacket(0x02AE, Boarding);
    auto& Move = Rider.Movement;
    TestTrue(TEXT("Rider retains the sparse parent GUID, seat and local start without taking control"),
        Updates == 1 && LocalRoutes == 0 && Move.TransportGuid == VehicleGuid && Move.TransportSeat == 2
        && Handler.GetActiveMover() == 1 && Handler.GetRiddenVehicle(&Rider) == &Vehicle
        && Move.SplineStartPosition == FVector(1.25, -2, 3) && Move.SplineId == 0x12345678u);
    TestTrue(TEXT("A quarter-turn parent rotates the local start before translating it"),
        Move.Position.Equals(FVector(102, 201.25, 43), 0.001));
    Move.AdvanceSpline(0.5f, nullptr, &Vehicle.Movement);
    TestTrue(TEXT("Halfway through the approach the relative and world coordinates are both retained"),
        Move.TransportOffset.Equals(FVector(1.75, -1.5, 3.25), 0.001)
        && Move.Position.Equals(FVector(101.5, 201.75, 43.25), 0.001));
    Vehicle.Movement.Position = FVector(110, 192, 42);
    Vehicle.Movement.Orientation = PI;
    Move.AdvanceSpline(0.5f, nullptr, &Vehicle.Movement);
    TestTrue(TEXT("The final seat follows the translated and rotated parent during boarding"),
        !Move.bHasActiveSpline && Move.TransportOffset == FVector(2.25, -1, 3.5)
        && Move.Position.Equals(FVector(107.75, 193, 45.5), 0.001) && Move.TransportSeat == 2);
    Vehicle.Movement.Position = FVector(140, 180, 43);
    Vehicle.Movement.Orientation = -PI * 0.5f;
    Move.FollowTransport(Vehicle.Movement);
    TestTrue(TEXT("A seated observer follows the moving and turning parent after the spline ends"),
        !Move.bHasActiveSpline && Move.Position.Equals(FVector(139, 177.75, 46.5), 0.001)
        && FMath::IsNearlyEqual(Move.Orientation, -PI * 0.25f, 0.001f)
        && Move.TransportOffset == FVector(2.25, -1, 3.5) && Move.TransportSeat == 2);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowVehicleStationaryMoverTest, "WowUnreal.Network.VehicleStationaryMover",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FWowVehicleStationaryMoverTest::RunTest(const FString&)
{
    FWowPacketHandler Handler;
    auto& Entities = Handler.EntityManager;
    Entities.LocalPlayerGuid = RiderGuid;
    auto& Rider = Entities.PromoteToTyped(RiderGuid, WowTypeMask::PLAYER);
    auto& Vehicle = Entities.PromoteToTyped(VehicleGuid, WowTypeMask::UNIT);
    Vehicle.VehicleId = 244;
    Vehicle.Movement.Position = FVector(100, 200, 40);
    Vehicle.Movement.Orientation = 1.25f;
    Vehicle.Movement.MoveFlags = 0x5; // Forward and strafe left.
    Rider.Movement.TransportGuid = VehicleGuid;
    Rider.Movement.TransportSeat = 2;

    TArray<uint32> Opcodes;
    TArray<TArray<uint8>> Replies;
    Handler.OnSendPacket.BindLambda([&](uint32 Opcode, const TArray<uint8>& Body) { Opcodes.Add(Opcode); Replies.Add(Body); });
    int32 RiderRootChanges = 0;
    Handler.OnLocalRootChanged.AddLambda([&](bool, FWowMovementInfo&) { ++RiderRootChanges; });
    const TArray<uint8> Root{0xc1, 0x69, 0x30, 0xf1, 0x78, 0x56, 0x34, 0x12};
    Handler.HandlePacket(0x00E8, Root);
    TestTrue(TEXT("Riding as a passenger alone does not authorize an ACK for the parent"),
        Replies.IsEmpty() && Handler.GetActiveMover() == RiderGuid && Vehicle.Movement.MoveFlags == 5u);

    Rider.SetField(PlayerField::FARSIGHT, uint32(VehicleGuid & 0xffffffffull));
    Rider.SetField(PlayerField::FARSIGHT + 1, uint32(VehicleGuid >> 32));
    Handler.HandlePacket(0x0159, {0xc1, 0x69, 0x30, 0xf1, 1});
    if (!TestTrue(TEXT("Server control selects the seated vehicle GUID with the normal mover packet"),
        Handler.GetActiveMover() == VehicleGuid && Opcodes.Num() == 2 && Opcodes[0] == 0x02D1 && Opcodes[1] == 0x026A)) return false;
    FPacketReader ChangeMover(Replies.Last());
    TestTrue(TEXT("Mover selection contains exactly the full vehicle GUID"), ChangeMover.ReadU64() == VehicleGuid && !ChangeMover.Remaining());

    Handler.HandlePacket(0x00E8, Root);
    if (!TestTrue(TEXT("Root acknowledges the active vehicle alone"),
        Replies.Num() == 3 && Opcodes.Last() == 0x00E9 && RiderRootChanges == 0 && Rider.Movement.MoveFlags == 0u)) return false;
    FPacketReader Ack(Replies.Last());
    TestEqual(TEXT("ACK is addressed to the vehicle, not its rider"), Ack.ReadPackedGuid(), VehicleGuid);
    TestEqual(TEXT("ACK echoes the original order counter"), Ack.ReadU32(), 0x12345678u);
    TestEqual(TEXT("An ordered stationary vehicle drops both translation flags"), Ack.ReadU32(), WowMovementFlags::ROOT);
    Ack.ReadU16();
    Ack.ReadU32();
    TestEqual(TEXT("Stationary ACK keeps the world vehicle origin X"), Ack.ReadFloat(), 100.f);
    TestEqual(TEXT("Stationary ACK keeps the world vehicle origin Y"), Ack.ReadFloat(), 200.f);
    TestEqual(TEXT("Stationary ACK keeps the world vehicle origin Z"), Ack.ReadFloat(), 40.f);
    TestEqual(TEXT("Stationary ACK keeps vehicle facing"), Ack.ReadFloat(), 1.25f);
    TestTrue(TEXT("The root state is authoritative without translating the vehicle"),
        Vehicle.Movement.MoveFlags == WowMovementFlags::ROOT && Vehicle.Movement.Position == FVector(100, 200, 40));

    Handler.HandlePacket(0x00EA, Root);
    TestTrue(TEXT("Unroot acknowledges the same active mover and does not restore old key flags"),
        Replies.Num() == 4 && Opcodes.Last() == 0x00EB && Vehicle.Movement.MoveFlags == 0u && RiderRootChanges == 0);
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowVehicleSeatRootAckTest, "WowUnreal.Network.VehicleSeatRootAcknowledgements",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FWowVehicleSeatRootAckTest::RunTest(const FString&)
{
    FWowPacketHandler Handler;
    Handler.EntityManager.LocalPlayerGuid = RiderGuid;
    auto& Rider = Handler.EntityManager.PromoteToTyped(RiderGuid, WowTypeMask::PLAYER);
    auto& Base = Handler.EntityManager.PromoteToTyped(VehicleGuid, WowTypeMask::UNIT);
    Base.Movement.Position = FVector(100, 200, 40);
    Rider.Movement.TransportGuid = VehicleGuid;
    Rider.Movement.TransportSeat = 0;
    Rider.Movement.MoveFlags = WowMovementFlags::ON_TRANSPORT | WowMovementFlags::ROOT;
    TArray<uint32> Replies;
    TArray<uint32> Counters;
    TArray<FWowMovementInfo> Poses;
    Handler.OnSendPacket.BindLambda([&](uint32 Opcode, const TArray<uint8>& Body)
    {
        FPacketReader Reader(Body);
        TestEqual(TEXT("The root order identifies the rider"), Reader.ReadPackedGuid(), RiderGuid);
        Counters.Add(Reader.ReadU32());
        uint32 Time = 0;
        FWowMovementInfo Pose;
        TestTrue(TEXT("The normal movement reader consumes the complete payload"), Handler.ParseMovementPayload(Reader, Pose, Time));
        Poses.Add(Pose);
        Replies.Add(Opcode);
    });
    Handler.BeginVehicleSeatChange(RiderGuid);
    Handler.HandlePacket(0x00EA, {0x05, 0x34, 0x12, 1, 0, 0, 0});
    // The realm sends a ground exit before it sends the new attachment.
    Rider.Movement.TransportGuid = 0;
    Rider.Movement.TransportSeat = -1;
    Rider.Movement.MoveFlags = 0;
    Handler.RememberLocalMovement(RiderGuid, Rider.Movement);
    Handler.HandlePacket(0x00E8, {0x05, 0x34, 0x12, 2, 0, 0, 0});
    TestTrue(TEXT("A temporary exit cannot overwrite the realm's new seat"), Replies.IsEmpty());
    TArray<uint8> Boarding{0x05, 0x34, 0x12, 0xc1, 0x69, 0x30, 0xf1, 2, 0};
    for (float Part : {1.f, 2.f, 3.f}) AppendVehicleField(Boarding, Part);
    AppendVehicleField(Boarding, uint32(123));
    Boarding.Add(0);
    AppendVehicleField(Boarding, uint32(0x00800000));
    AppendVehicleField(Boarding, uint32(100));
    AppendVehicleField(Boarding, uint32(1));
    for (float Part : {2.f, 2.f, 3.f}) AppendVehicleField(Boarding, Part);
    Handler.HandlePacket(0x02AE, Boarding);
    if (!TestTrue(TEXT("Unroot and root are acknowledged once in realm order"),
        Replies == TArray<uint32>{0x00EB, 0x00E9} && Counters == TArray<uint32>{1, 2})) return false;
    for (const auto& Pose : Poses)
        TestTrue(TEXT("Both final ACKs have the server's actual vehicle, physical seat and relative offset"),
            Pose.TransportGuid == VehicleGuid && Pose.TransportSeat == 2 && Pose.TransportOffset == FVector(1, 2, 3));
    TestTrue(TEXT("The two confirmations retain their own root states"),
        !(Poses[0].MoveFlags & WowMovementFlags::ROOT) && (Poses[1].MoveFlags & WowMovementFlags::ROOT));
    Handler.BeginVehicleSeatChange(RiderGuid);
    Handler.HandlePacket(0x00EA, {0x05, 0x34, 0x12, 3, 0, 0, 0});
    Handler.ExpireVehicleSeatChange(FPlatformTime::Seconds() + 5.0);
    Handler.ExpireVehicleSeatChange(FPlatformTime::Seconds() + 6.0);
    TestEqual(TEXT("A rejected change flushes its outstanding order once"), Replies.Num(), 3);
    TestEqual(TEXT("The timed-out acknowledgement retains its counter"), Counters.Last(), 3u);
    TestEqual(TEXT("The timed-out acknowledgement still includes the authority's vehicle"), Poses.Last().TransportGuid, VehicleGuid);
    TestEqual(TEXT("The timed-out acknowledgement retains the physical seat"), int32(Poses.Last().TransportSeat), 2);
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowVehicleRideMessagesTest, "WowUnreal.Network.VehicleRideMessages",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FWowVehicleRideMessagesTest::RunTest(const FString&)
{
    FWowPacketHandler Handler;
    Handler.EntityManager.LocalPlayerGuid = RiderGuid;
    auto& Player = Handler.EntityManager.PromoteToTyped(RiderGuid, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    auto& Vehicle = Handler.EntityManager.PromoteToTyped(VehicleGuid, WowTypeMask::OBJECT | WowTypeMask::UNIT);
    Player.SetField(UnitField::HEALTH, 100);
    Vehicle.SetField(UnitField::HEALTH, 100);
    Vehicle.SetField(UnitField::NPC_FLAGS, WowNpcFlags::SPELLCLICK);
    Vehicle.VehicleId = 318;
    int32 Requests = 0;
    Handler.OnSendPacket.BindLambda([&](uint32 Opcode, const TArray<uint8>&)
    {
        TestEqual(TEXT("Use the ordinary creature spell-click opcode"), Opcode, 0x03F8u);
        ++Requests;
    });
    TestTrue(TEXT("Request the first boarding"), Handler.RequestSpellClick(VehicleGuid));
    Handler.HandlePacket(0x049D, {0});
    TestFalse(TEXT("A malformed cancel body cannot clear the pending ride"), Handler.RequestSpellClick(VehicleGuid));
    Handler.HandlePacket(0x049D, {});
    TestTrue(TEXT("An empty realm cancellation allows the rider to try again immediately"), Handler.RequestSpellClick(VehicleGuid));
    TestEqual(TEXT("Only the two allowed requests reach the wire"), Requests, 2);

    TArray<uint64> BrokenTargets;
    Handler.OnBreakTarget.AddLambda([&](uint64 Guid) { BrokenTargets.Add(Guid); });
    Handler.HandlePacket(0x0152, {0x05, 0x34});
    Handler.HandlePacket(0x0152, {0x05, 0x34, 0x12, 0x01});
    Handler.HandlePacket(0x0152, {0x00});
    TestTrue(TEXT("Malformed or zero packed GUIDs never notify selection"), BrokenTargets.IsEmpty());
    Handler.HandlePacket(0x0152, {0x05, 0x34, 0x12});
    TestTrue(TEXT("The packed GUID identifies the unit whose targeting must break"), BrokenTargets == TArray<uint64>{RiderGuid});
    return true;
}
#endif
