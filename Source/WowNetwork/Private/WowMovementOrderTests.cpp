#include "WowConnectionManager.h"
#include "WowPacketHandler.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
#include <limits>

namespace
{
template <typename T>
void AppendMovementOrderValue(TArray<uint8>& Bytes, T Value)
{
    Bytes.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value));
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowLocalMovementOrderTest, "WowUnreal.Network.LocalMovementOrders",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowLocalMovementOrderTest::RunTest(const FString&)
{
    constexpr uint64 LocalGuid = 0x120034;
    constexpr uint64 RemoteGuid = 0x120035;
    const TArray<uint8> Root = {0x05, 0x34, 0x12, 0x78, 0x56, 0x34, 0x12};
    TArray<uint8> Height = Root;
    Height[3] = 0x79;
    AppendMovementOrderValue(Height, 2.75f);

    FWowPacketHandler Handler;
    auto& Entities = Handler.EntityManager;
    Entities.LocalPlayerGuid = LocalGuid;
    auto& Local = Entities.PromoteToTyped(LocalGuid, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    auto& Remote = Entities.PromoteToTyped(RemoteGuid, WowTypeMask::OBJECT | WowTypeMask::UNIT);
    Local.Movement.Position = FVector(1, 2, 3);
    Local.Movement.MoveFlags = 0x00400001; // Forward and ascend.

    TArray<uint32> ReplyOpcodes;
    TArray<TArray<uint8>> Replies;
    Handler.OnSendPacket.BindLambda([&](uint32 Opcode, const TArray<uint8>& Data)
    {
        ReplyOpcodes.Add(Opcode);
        Replies.Add(Data);
    });
    int32 RootNotifications = 0;
    Handler.OnLocalRootChanged.AddLambda([&](bool, FWowMovementInfo& Report)
    {
        ++RootNotifications;
        Report.Position.Z = 4.0;
    });
    int32 HeightNotifications = 0;
    Handler.OnLocalCollisionHeightChanged.AddLambda([&](float NewHeight, FWowMovementInfo&)
    {
        ++HeightNotifications;
        TestEqual(TEXT("Collision delegate receives the original server height"), NewHeight, 2.75f);
    });

    for (int32 Length = 0; Length < Root.Num(); ++Length)
        Handler.HandlePacket(0x00E8, TArray<uint8>(Root.GetData(), Length));
    TArray<uint8> WrongGuid = Root;
    WrongGuid[1] = 0x35;
    Handler.HandlePacket(0x00E8, WrongGuid);
    TArray<uint8> InvalidHeight = Root;
    AppendMovementOrderValue(InvalidHeight, std::numeric_limits<float>::infinity());
    Handler.HandlePacket(0x0516, InvalidHeight);
    TestEqual(TEXT("Malformed and foreign orders produce no ACK"), Replies.Num(), 0);
    TestEqual(TEXT("Malformed and foreign root does not notify the mover"), RootNotifications, 0);
    TestEqual(TEXT("Invalid collision height does not notify the mover"), HeightNotifications, 0);

    TArray<uint8> Compound = {24, 0, 0, 0, 9, 0xE8, 0x00};
    Compound.Append(Root);
    Compound.Add(13);
    Compound.Add(0x16);
    Compound.Add(0x05);
    Compound.Append(Height);
    TArray<uint8> TruncatedCompound = Compound;
    TruncatedCompound.Pop();
    --TruncatedCompound[0]; // Correct wrapper size with an incomplete second child.
    Handler.HandlePacket(0x051E, TruncatedCompound);
    TestEqual(TEXT("A bad last child boundary prevents dispatch of the first child"), Replies.Num(), 0);

    Handler.HandlePacket(0x051E, Compound);
    if (!TestEqual(TEXT("Well-formed child orders dispatch in wire order"), Replies.Num(), 2)) return false;
    TestEqual(TEXT("Ground root updates the local movement state"), Local.Movement.MoveFlags, 0x800u);
    TestEqual(TEXT("Collision height becomes authoritative"), Local.Movement.CollisionHeight, 2.75f);

    const auto CheckReply = [&](int32 Index, uint32 Opcode, uint32 Counter, uint32 Flags, int32 TailBytes)
    {
        TestEqual(TEXT("ACK selects the matching opcode"), ReplyOpcodes[Index], Opcode);
        FPacketReader Reader(Replies[Index]);
        TestEqual(TEXT("ACK echoes the sparse packed mover GUID"), Reader.ReadPackedGuid(), LocalGuid);
        TestEqual(TEXT("ACK echoes the counter"), Reader.ReadU32(), Counter);
        TestEqual(TEXT("ACK moves in the correct root or pending root state"), Reader.ReadU32(), Flags);
        Reader.Skip(14);
        TestEqual(TEXT("ACK samples the latest mover feet before sending"), Reader.ReadFloat(), 4.0f);
        Reader.Skip(8); // Orientation and fall time.
        if (Flags & 0x00001000) Reader.Skip(16);
        TestEqual(TEXT("Only the collision ACK has a trailing value"), Reader.Remaining(), TailBytes);
        if (TailBytes) TestEqual(TEXT("ACK echoes collision height verbatim"), Reader.ReadFloat(), 2.75f);
    };
    CheckReply(0, 0x00E9, 0x12345678, 0x00000800, 0);
    CheckReply(1, 0x0517, 0x12345679, 0x00000800, 4);

    Handler.HandlePacket(0x00EA, Root);
    if (!TestEqual(TEXT("Ground unroot sends one ACK"), Replies.Num(), 3)) return false;
    CheckReply(2, 0x00EB, 0x12345678, 0, 0);

    FWowMovementInfo Airborne = Local.Movement;
    Airborne.MoveFlags = 0x00001001; // Falling forward already.
    Handler.RememberLocalMovement(LocalGuid, Airborne);
    Handler.HandlePacket(0x00E8, Root);
    Handler.HandlePacket(0x00EA, Root);
    if (!TestEqual(TEXT("Airborne root and unroot each send an immediate ACK"), Replies.Num(), 5)) return false;
    CheckReply(3, 0x00E9, 0x12345678, 0x00101001, 0);
    CheckReply(4, 0x00EB, 0x12345678, 0x00001001, 0);

    FWowMovementInfo RemoteMovement;
    RemoteMovement.Position.Z = 7.0;
    TArray<uint8> Observe = UWowConnectionManager::BuildMovementPacket(RemoteGuid, RemoteMovement, 5);
    AppendMovementOrderValue(Observe, 2.25f);
    Handler.HandlePacket(0x0518, Observe);
    TestEqual(TEXT("Observer height is stored on the remote mover"), Remote.Movement.CollisionHeight, 2.25f);
    TestEqual(TEXT("Observer movement position is consumed before height"), Remote.Movement.Position.Z, 7.0);
    TestEqual(TEXT("Observers never echo an ACK"), Replies.Num(), 5);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowSplineMovementRateTest, "WowUnreal.Network.SplineMovementRates",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowSplineMovementRateTest::RunTest(const FString&)
{
    FWowPacketHandler Handler;
    auto& Unit = Handler.EntityManager.PromoteToTyped(0x100022, WowTypeMask::OBJECT | WowTypeMask::UNIT);
    Unit.Movement.bHasActiveSpline = true;
    Unit.Movement.SplineDuration = 1000;
    int32 Updates = 0;
    Handler.EntityManager.OnEntityUpdated.AddLambda([&](const FWowEntity&) { ++Updates; });
    Handler.OnSendPacket.BindLambda([&](uint32, const TArray<uint8>&) { AddError(TEXT("A spline speed must never emit an ACK")); });
    struct FPacketCase { uint16 Opcode; float FWowMovementInfo::*Field; };
    const FPacketCase Orders[] = {
        {0x02FE, &FWowMovementInfo::RunSpeed}, {0x02FF, &FWowMovementInfo::RunBackSpeed},
        {0x0300, &FWowMovementInfo::SwimSpeed}, {0x0301, &FWowMovementInfo::WalkSpeed},
        {0x0302, &FWowMovementInfo::SwimBackSpeed}, {0x0303, &FWowMovementInfo::TurnRate},
        {0x0385, &FWowMovementInfo::FlightSpeed}, {0x0386, &FWowMovementInfo::FlightBackSpeed},
        {0x045E, &FWowMovementInfo::PitchRate}
    };
    float Value = 0.0f;
    for (const FPacketCase& Order : Orders)
    {
        TArray<uint8> Data = {5, 0x22, 0x10};
        AppendMovementOrderValue(Data, Value);
        Handler.HandlePacket(Order.Opcode, Data);
        TestEqual(TEXT("The server rate updates exactly its movement field"), Unit.Movement.*(Order.Field), Value);
        Value += 0.5f;
    }
    const TArray<uint8> Short = {5, 0x22, 0x10, 0, 0, 0};
    Handler.HandlePacket(0x02FE, Short);
    TArray<uint8> Invalid = {5, 0x22, 0x10};
    AppendMovementOrderValue(Invalid, -1.0f);
    Handler.HandlePacket(0x02FE, Invalid);
    TestEqual(TEXT("Malformed rates never trigger an update"), Updates, int32(UE_ARRAY_COUNT(Orders)));
    TestTrue(TEXT("Speed updates preserve the active server route"), Unit.Movement.bHasActiveSpline);
    TestEqual(TEXT("Speed updates preserve the route's wire duration"), Unit.Movement.SplineDuration, 1000u);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowObserverMovementRates, "WowUnreal.Network.ObserverMovementRates",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowObserverMovementRates::RunTest(const FString&)
{
    FWowPacketHandler Handler;
    constexpr uint64 RemoteGuid = 0x100022;
    auto& Unit = Handler.EntityManager.PromoteToTyped(RemoteGuid, WowTypeMask::OBJECT | WowTypeMask::UNIT);
    Handler.OnSendPacket.BindLambda([&](uint32, const TArray<uint8>&) { AddError(TEXT("Remote speed sent an acknowledgement")); });
    int32 Updates = 0;
    Handler.EntityManager.OnEntityUpdated.AddLambda([&](const FWowEntity&) { ++Updates; });
    struct FCase { uint16 Opcode; float FWowMovementInfo::*Field; };
    const FCase Cases[] = {
        {0xCD, &FWowMovementInfo::RunSpeed}, {0xCF, &FWowMovementInfo::RunBackSpeed},
        {0xD1, &FWowMovementInfo::WalkSpeed}, {0xD3, &FWowMovementInfo::SwimSpeed},
        {0xD5, &FWowMovementInfo::SwimBackSpeed}, {0xD8, &FWowMovementInfo::TurnRate},
        {0x37E, &FWowMovementInfo::FlightSpeed}, {0x380, &FWowMovementInfo::FlightBackSpeed},
        {0x45B, &FWowMovementInfo::PitchRate}
    };
    FWowMovementInfo Movement;
    for (const FCase& Packet : Cases)
    {
        Movement.Position.X += 1;
        const float Rate = float(Movement.Position.X) * 0.5f;
        TArray<uint8> Body = UWowConnectionManager::BuildMovementPacket(RemoteGuid, Movement, 43);
        AppendMovementOrderValue(Body, Rate);
        Handler.HandlePacket(Packet.Opcode, Body);
        TestEqual(TEXT("Observer adopts trailing rate"), Unit.Movement.*(Packet.Field), Rate);
        TestTrue(TEXT("Observer adopts the same frame's position"), Unit.Movement.Position.Equals(Movement.Position));
        Body.Pop();
        Handler.HandlePacket(Packet.Opcode, Body);
    }
    TestEqual(TEXT("Only complete observer updates publish"), Updates, int32(UE_ARRAY_COUNT(Cases)));
    Movement.MoveFlags=0x04000200u;
    Movement.MoveFlags2=WowMovementFlag2::InterpolatedMovement;
    Movement.TransportGuid=0xA004;
    Movement.TransportTime=0x12345678;
    Movement.TransportTime2=0x87654321;
    Movement.TransportSeat=-1;
    Movement.SplineElevation=2.25f;
    const auto Passenger=UWowConnectionManager::BuildMovementPacket(RemoteGuid, Movement, 6789);
    Handler.HandlePacket(WowOpcode::MSG_MOVE_HEARTBEAT, Passenger);
    TestTrue(TEXT("Transport seat, both clocks and elevation round-trip in the ordinary movement path"),
        Unit.Movement.TransportTime==0x12345678 && Unit.Movement.TransportTime2==0x87654321
        && Unit.Movement.TransportSeat==-1 && Unit.Movement.SplineElevation==2.25f &&
        UWowConnectionManager::BuildMovementPacket(RemoteGuid, Unit.Movement, 6789)==Passenger);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowKnockbackControlTest, "WowUnreal.Network.KnockbackAndControl",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowKnockbackControlTest::RunTest(const FString&)
{
    FWowPacketHandler Handler;
    Handler.EntityManager.LocalPlayerGuid=1;
    auto& Self=Handler.EntityManager.PromoteToTyped(1,WowTypeMask::OBJECT|WowTypeMask::UNIT|WowTypeMask::PLAYER);
    auto& Peer=Handler.EntityManager.PromoteToTyped(2,WowTypeMask::OBJECT|WowTypeMask::UNIT|WowTypeMask::PLAYER);
    TArray<uint32> Sent;
    TArray<uint8> Body;
    Handler.OnSendPacket.BindLambda([&](uint32 Op,const TArray<uint8>& Data){ Sent.Add(Op); Body=Data; });
    TArray<uint8> Order={1,1,0x21,0x43,0x65,0x87};
    for (const float V : {0.6f,0.8f,12.f,-7.f}) AppendMovementOrderValue(Order,V);
    Handler.HandlePacket(WowOpcode::SMSG_MOVE_KNOCK_BACK,TArray<uint8>(Order.GetData(),Order.Num()-1));
    TestEqual(TEXT("Incomplete launch does not acknowledge or move"),Sent.Num(),0);
    Handler.HandlePacket(WowOpcode::SMSG_MOVE_KNOCK_BACK,Order);
    FPacketReader Ack(Body);
    TestTrue(TEXT("Knockback ACK echoes mover, counter and post-launch fall flags"),
        Sent.Num()==1 && Sent[0]==0xF0 && Ack.ReadPackedGuid()==1 && Ack.ReadU32()==0x87654321 && (Ack.ReadU32()&0x5001u)==0x5001u);
    TestTrue(TEXT("All four signed knockback quantities survive on the character"),Self.Movement.JumpCosAngle==.6f
        && Self.Movement.JumpSinAngle==.8f && Self.Movement.JumpXYSpeed==12 && Self.Movement.JumpZSpeed==-7);
    auto Observer=UWowConnectionManager::BuildMovementPacket(2,Self.Movement,17);
    for (const float V : {.8f,.6f,12.f,-7.f}) AppendMovementOrderValue(Observer,V);
    Handler.HandlePacket(WowOpcode::MSG_MOVE_KNOCK_BACK,Observer);
    TestTrue(TEXT("Observer consumes a movement snapshot and the separate trajectory trailer"),
        Peer.Movement.KnockbackReceivedAt>0 && Peer.Movement.JumpCosAngle==.6f && Peer.Movement.JumpZSpeed==-7 && Sent.Num()==1);
    Handler.HandlePacket(WowOpcode::SMSG_CLIENT_CONTROL_UPDATE,{1,1,0});
    Handler.HandlePacket(WowOpcode::SMSG_CLIENT_CONTROL_UPDATE,{1,1,0});
    TestTrue(TEXT("Control loss relinquishes the old mover exactly once"),Handler.GetActiveMover()==0 && Sent.Num()==2 && Sent.Last()==0x2D1);
    Handler.HandlePacket(WowOpcode::SMSG_MOVE_KNOCK_BACK,Order);
    TestEqual(TEXT("The disabled mover cannot acknowledge a new impulse"),Sent.Num(),2);
    Handler.HandlePacket(WowOpcode::SMSG_CLIENT_CONTROL_UPDATE,{1,1,1});
    FPacketReader Active(Body);
    TestTrue(TEXT("Regaining local control sends the full eight-byte mover identity"),Handler.GetActiveMover()==1
        && Sent.Num()==3 && Sent.Last()==0x26A && Active.Remaining()==8 && Active.ReadU64()==1);
    int32 Clears=0, Durability=0;
    Handler.OnClearMissilesForTarget.AddLambda([&](uint64 Guid){ if (Guid==2) ++Clears; });
    Handler.OnDurabilityDeath.AddLambda([&](){ ++Durability; });
    Handler.HandlePacket(WowOpcode::SMSG_PRE_RESURRECT,{1,2});
    Handler.HandlePacket(WowOpcode::SMSG_PRE_RESURRECT,{1,2,0});
    Handler.HandlePacket(WowOpcode::SMSG_DURABILITY_DAMAGE_DEATH,{});
    Handler.HandlePacket(WowOpcode::SMSG_DURABILITY_DAMAGE_DEATH,{0});
    TestTrue(TEXT("Missile cleanup and death repair chat each fire for the correctly shaped packet only"),Clears==1 && Durability==1);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowPetControlTransferTest, "WowUnreal.Network.PetControlTransfer",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowPetControlTransferTest::RunTest(const FString&)
{
    FWowPacketHandler Handler;
    constexpr uint64 Hunter = 1, Pet = 2, AnotherPet = 3;
    Handler.EntityManager.LocalPlayerGuid = Hunter;
    auto& Player = Handler.EntityManager.PromoteToTyped(Hunter, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Handler.EntityManager.PromoteToTyped(Pet, WowTypeMask::OBJECT | WowTypeMask::UNIT);
    TArray<uint64> ActiveRequests;
    Handler.OnSendPacket.BindLambda([&](uint32 Op, const TArray<uint8>& Data)
    {
        if (Op != WowOpcode::CMSG_SET_ACTIVE_MOVER || Data.Num() != 8) return;
        FPacketReader Reader(Data);
        ActiveRequests.Add(Reader.ReadU64());
    });
    const auto SetControl = [&](uint8 Guid, bool bAllowed)
    {
        Handler.HandlePacket(WowOpcode::SMSG_CLIENT_CONTROL_UPDATE, {1, Guid, uint8(bAllowed)});
    };
    const auto SetCamera = [&](uint32 Guid)
    {
        Player.SetField(PlayerField::FARSIGHT, Guid);
        Handler.ReconcileClientControl();
    };
    SetControl(Pet, true);
    TestTrue(TEXT("A grant that precedes farsight waits for the matching viewpoint"),
        Handler.GetActiveMover() == Hunter && ActiveRequests.IsEmpty());
    SetCamera(Pet);
    TestTrue(TEXT("Farsight activates the granted pet exactly once"), Handler.GetActiveMover() == Pet && ActiveRequests == TArray<uint64>{Pet});
    SetControl(Pet, true);
    TestEqual(TEXT("A duplicate grant sends no new mover request"), ActiveRequests.Num(), 1);
    SetControl(Pet, false);
    SetControl(Hunter, true);
    TestEqual(TEXT("While the revoked pet still owns the viewpoint, movement waits"), Handler.GetActiveMover(), 0ull);
    SetCamera(0);
    SetControl(Pet, true);
    TestTrue(TEXT("With no pet viewpoint, a late pet grant cannot replace the restored hunter"),
        Handler.GetActiveMover() == Hunter && ActiveRequests == TArray<uint64>{Pet, Hunter});

    SetControl(AnotherPet, true);
    SetCamera(AnotherPet);
    TestEqual(TEXT("A granted replacement may arrive after its viewpoint"), Handler.GetActiveMover(), 0ull);
    Handler.EntityManager.PromoteToTyped(AnotherPet, WowTypeMask::OBJECT | WowTypeMask::UNIT);
    Handler.ReconcileClientControl();
    SetControl(Pet, false);
    TestTrue(TEXT("Creation activates the replacement, independent of the old pet's revocation"),
        Handler.GetActiveMover() == AnotherPet && ActiveRequests == TArray<uint64>{Pet, Hunter, AnotherPet});
    Handler.HandlePacket(WowOpcode::SMSG_DESTROY_OBJECT, {AnotherPet,0,0,0,0,0,0,0,0});
    TestEqual(TEXT("Removal of the active pet immediately blocks pending movement"), Handler.GetActiveMover(), 0ull);
    SetCamera(0);
    TestTrue(TEXT("Clearing the remaining viewpoint makes the hunter active again"),
        Handler.GetActiveMover() == Hunter && ActiveRequests == TArray<uint64>{Pet, Hunter, AnotherPet, Hunter});
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowVehicleControlReplacementTest, "WowUnreal.Network.VehicleControlReplacement",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowVehicleControlReplacementTest::RunTest(const FString&)
{
    constexpr uint8 RiderGuid = 0x31;
    constexpr uint64 EngineGuid = 0xf150000000000022ull, TurretGuid = 0xf150000000000033ull;
    FWowPacketHandler Handler;
    auto& Entities = Handler.EntityManager;
    Entities.LocalPlayerGuid = RiderGuid;
    const auto& Rider = Entities.PromoteToTyped(RiderGuid, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Entities.PromoteToTyped(EngineGuid, WowTypeMask::OBJECT | WowTypeMask::UNIT).VehicleId = 336;
    Entities.PromoteToTyped(TurretGuid, WowTypeMask::OBJECT | WowTypeMask::UNIT).VehicleId = 337;

    TArray<uint32> Replies;
    TArray<uint64> Acknowledged;
    TArray<bool> LocalControl;
    Handler.OnLocalMovementControl.AddLambda([&](bool bAllowed) { LocalControl.Add(bAllowed); });
    Handler.OnSendPacket.BindLambda([&](uint32 Op, const TArray<uint8>& Body)
    {
        Replies.Add(Op);
        if (Op != WowOpcode::CMSG_SET_ACTIVE_MOVER) return;
        if (!TestEqual(TEXT("Mover acknowledgment is the unpacked eight-byte GUID"), Body.Num(), 8)) return;
        FPacketReader Reader(Body);
        Acknowledged.Add(Reader.ReadU64());
    });
    const TArray<uint8> GrantEngine{0xc1, 0x22, 0x50, 0xf1, 1};
    const TArray<uint8> RevokeEngine{0xc1, 0x22, 0x50, 0xf1, 0};
    const TArray<uint8> GrantTurret{0xc1, 0x33, 0x50, 0xf1, 1};
    const TArray<uint8> GrantRider{1, RiderGuid, 1};
    const auto PublishFarsight = [&](uint64 Mover)
    {
        // Object::BuildValuesUpdate emits the final values of both marked GUID words.
        constexpr uint8 MaskWords = PlayerField::FARSIGHT / 32 + 1;
        static_assert((PlayerField::FARSIGHT + 1) / 32 + 1 == MaskWords);
        constexpr uint32 Mask = 3u << (PlayerField::FARSIGHT % 32);
        TArray<uint8> Body{1, 0, 0, 0, 0, 1, RiderGuid, MaskWords};
        Body.AddZeroed((MaskWords - 1) * sizeof(uint32));
        AppendMovementOrderValue(Body, Mask);
        AppendMovementOrderValue(Body, uint32(Mover));
        AppendMovementOrderValue(Body, uint32(Mover >> 32));
        Handler.HandlePacket(WowOpcode::SMSG_UPDATE_OBJECT, Body);
    };

    Handler.HandlePacket(WowOpcode::SMSG_CLIENT_CONTROL_UPDATE, GrantEngine);
    PublishFarsight(EngineGuid);
    if (!TestTrue(TEXT("The starting vehicle is already the active mover"), Handler.GetActiveMover() == EngineGuid &&
        Acknowledged == TArray<uint64>{EngineGuid})) return false;
    Replies.Reset();
    Acknowledged.Reset();
    LocalControl.Reset();

    // Exiting the old controllable seat restores the rider before boarding the other vehicle.
    Handler.HandlePacket(WowOpcode::SMSG_CLIENT_CONTROL_UPDATE, RevokeEngine);
    Handler.HandlePacket(WowOpcode::SMSG_CLIENT_CONTROL_UPDATE, GrantRider);
    Handler.HandlePacket(WowOpcode::SMSG_CLIENT_CONTROL_UPDATE, GrantTurret);
    TestTrue(TEXT("Control stays blocked while farsight still names the revoked engine"),
        Rider.GetField64(PlayerField::FARSIGHT) == EngineGuid && Handler.GetActiveMover() == 0 && Replies.IsEmpty());

    // The dirty FARSIGHT words need not expose the intermediate zero to the client.
    PublishFarsight(TurretGuid);
    TestTrue(TEXT("The coalesced update acknowledges the turret without an intermediate rider acknowledgment"),
        Rider.GetField64(PlayerField::FARSIGHT) == TurretGuid && Handler.GetActiveMover() == TurretGuid &&
        Acknowledged == TArray<uint64>{TurretGuid} && Replies == TArray<uint32>{WowOpcode::CMSG_SET_ACTIVE_MOVER} &&
        !LocalControl.Contains(true));

    Handler.HandlePacket(WowOpcode::SMSG_CLIENT_CONTROL_UPDATE, RevokeEngine);
    Handler.HandlePacket(WowOpcode::SMSG_CLIENT_CONTROL_UPDATE, GrantTurret);
    PublishFarsight(TurretGuid);
    TestTrue(TEXT("Repeated orders leave the still-live new mover and its acknowledgment unchanged"),
        Entities.FindUnit(EngineGuid) && Entities.FindUnit(TurretGuid) && Handler.GetActiveMover() == TurretGuid && Replies.Num() == 1);
    return true;
}
#endif
