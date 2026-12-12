#include "WowPacketHandler.h"
#include "Misc/AutomationTest.h"
#include "Misc/Compression.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
struct FObjectUpdateTestWriter
{
    TArray<uint8> Data;

    template <typename T>
    void Write(T Value)
    {
        Data.Append(reinterpret_cast<const uint8*>(&Value), sizeof(T));
    }

    void Vector(const FVector& Position)
    {
        Write(float(Position.X));
        Write(float(Position.Y));
        Write(float(Position.Z));
    }

    void Guid(uint8 Id)
    {
        Write(uint8(1));
        Write(Id);
    }

    void Create(uint8 Id, uint32 Flags, FVector Position, uint32 Elapsed, uint32 Duration, float Modifier,
        std::initializer_list<FVector> Nodes, uint8 Mode, FVector End, bool bOnTransport = false)
    {
        Write(uint8(Id % 2 ? UpdateType::CREATE_OBJECT : UpdateType::CREATE_OBJECT2));
        Guid(Id);
        Write(uint8(3)); // TYPEID_UNIT.
        Write(uint16(UpdateFlag::LIVING | UpdateFlag::LOWGUID | UpdateFlag::HAS_TARGET));
        Write(uint32(0x08000000 | (bOnTransport ? 0x00000200 : 0)));
        Write(uint16(0));
        Write(uint32(12345));
        Vector(Position);
        Write(0.f);
        if (bOnTransport)
        {
            Guid(9);
            Vector(FVector(5, 0, 3));
            Write(0.f);
            Write(uint32(12345));
            Write(uint8(0));
        }
        Write(uint32(0)); // Fall time.
        for (int32 Index = 0; Index < 9; ++Index) Write(float(Index + 1));
        Write(Flags);
        if (Flags & 0x00020000) Write(1.25f);
        else if (Flags & 0x00010000) Write(uint64(9));
        else if (Flags & 0x00008000) Vector(FVector(10, 7, 3));
        Write(Elapsed);
        Write(Duration);
        Write(uint32(100 + Id));
        Write(Modifier);
        Write(1.f);
        Write(0.f);
        Write(uint32(0));
        Write(uint32(Nodes.size()));
        for (const FVector& Node : Nodes) Vector(Node);
        Write(Mode);
        Vector(End);
        Write(uint32(11)); // Low GUID trailer.
        Guid(9);
        Write(uint8(1)); // One value mask.
        Write(uint32((1u << ObjectField::TYPE) | (1u << ObjectField::ENTRY)));
        Write(uint32(WowTypeMask::OBJECT | WowTypeMask::UNIT));
        Write(uint32(900 + Id));
    }
};

TArray<uint8> CompressObjectUpdate(const TArray<uint8>& Body)
{
    int64 Capacity = 0;
    if (!FCompression::CompressMemoryBound(NAME_Zlib, Capacity, Body.Num())) return {};
    FObjectUpdateTestWriter Out;
    Out.Write(uint32(Body.Num()));
    Out.Data.AddUninitialized(static_cast<int32>(Capacity));
    if (!FCompression::CompressMemory(NAME_Zlib, Out.Data.GetData() + 4, Capacity, Body.GetData(), Body.Num())) return {};
    Out.Data.SetNum(static_cast<int32>(Capacity + 4));
    return MoveTemp(Out.Data);
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowGameObjectRotationTest, "WowUnreal.Network.GameObjectRotation",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowGameObjectRotationTest::RunTest(const FString&)
{
    FObjectUpdateTestWriter Create;
    Create.Write(uint32(1));
    Create.Write(uint8(UpdateType::CREATE_OBJECT));
    Create.Guid(7);
    Create.Write(uint8(5));
    Create.Write(uint16(UpdateFlag::STATIONARY_POSITION | UpdateFlag::ROTATION));
    Create.Vector(FVector(1,2,3));
    Create.Write(1.5f);
    // Signed X/Y/Z = -1/2, 1/4, -1/4 in AzerothCore's 22/21/21 bit fields.
    Create.Write(uint64(0xc0000080001c0000ULL));
    Create.Write(uint8(1));
    Create.Write(uint32((1u << ObjectField::TYPE) | (1u << ObjectField::ENTRY)));
    Create.Write(uint32(WowTypeMask::OBJECT | WowTypeMask::GAMEOBJECT));
    Create.Write(uint32(150137));
    FWowPacketHandler Handler;
    Handler.HandlePacket(WowOpcode::SMSG_COMPRESSED_UPDATE_OBJECT, CompressObjectUpdate(Create.Data));
    const auto* Object = Handler.EntityManager.FindGameObject(7);
    const FQuat Expected(-.5, .25, -.25, FMath::Sqrt(.625));
    if (!TestTrue(TEXT("Packed axes, positive W and fields following the rotation survive creation"),
        Object && Object->Entry == 150137 && Object->WorldRotation.IsSet() &&
        Object->WorldRotation.GetValue().Equals(Expected, 1.e-6))) return false;

    FObjectUpdateTestWriter Move;
    Move.Write(uint32(1));
    Move.Write(uint8(UpdateType::MOVEMENT));
    Move.Guid(7);
    Move.Write(uint16(UpdateFlag::ROTATION));
    Move.Write(uint64(0));
    auto Truncated = Move.Data;
    Truncated.Pop();
    Handler.HandlePacket(WowOpcode::SMSG_UPDATE_OBJECT, Truncated);
    TestTrue(TEXT("Truncated rotation leaves the entity untouched"),
        Object->WorldRotation.IsSet() && Object->WorldRotation.GetValue().Equals(Expected, 1.e-6));
    Handler.HandlePacket(WowOpcode::SMSG_UPDATE_OBJECT, Move.Data);
    TestTrue(TEXT("A supplied zero rotation is identity, independent of the yaw fallback"),
        Object->WorldRotation.IsSet() && Object->WorldRotation.GetValue().IsIdentity() && Object->Movement.Orientation == 1.5f);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowCreateSplineTest, "WowUnreal.Network.CreateSplineObjectUpdates",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowCreateSplineTest::RunTest(const FString&)
{
    FObjectUpdateTestWriter Packet;
    Packet.Write(uint32(5));
    const std::initializer_list<FVector> Line = {{-10, 0, 3}, {0, 0, 3}, {10, 0, 3}, {10, 0, 3}};
    Packet.Create(1, 0x00008000, FVector(5, 0, 3), 500, 1000, 1, Line, 0, FVector(10, 0, 3));
    Packet.Create(2, 0x000C0000, FVector(5, -1.25, 2), 500, 4000, 1,
        {{0, 10, 2}, {0, 0, 2}, {10, 0, 2}, {10, 10, 2}, {0, 10, 2}, {0, 0, 2}, {10, 0, 2}}, 1, FVector::ZeroVector);
    Packet.Create(3, 0x00050000, FVector(5, 0, 3), 1000, 1000, 2, Line, 1, FVector(10, 0, 3));
    Packet.Create(4, 0x00020000, FVector(5, 0, 3), 500, 1000, 1, Line, 0, FVector(10, 0, 3));
    Packet.Create(5, 0, FVector(100, 205, 13), 500, 1000, 1, Line, 0, FVector(10, 0, 3), true);
    const TArray<uint8> Compressed = CompressObjectUpdate(Packet.Data);
    if (!TestFalse(TEXT("The fixture uses the production zlib envelope"), Compressed.IsEmpty())) return false;

    for (bool bCompressed : {false, true})
    {
        FWowPacketHandler Handler;
        int32 Created = 0;
        Handler.EntityManager.OnEntityCreated.AddLambda([&Created](const FWowEntity&) { ++Created; });
        const uint16 Opcode = bCompressed ? WowOpcode::SMSG_COMPRESSED_UPDATE_OBJECT : WowOpcode::SMSG_UPDATE_OBJECT;
        Handler.HandlePacket(Opcode, bCompressed ? Compressed : Packet.Data);
        if (!TestEqual(TEXT("All blocks publish after the complete packet decodes"), Created, 5)) return false;
        for (uint8 Id = 1; Id <= 5; ++Id)
        {
            const FWowEntity* Entity = Handler.EntityManager.Find(Id);
            if (!TestTrue(TEXT("Every route leaves its update fields correctly aligned"),
                Entity && Entity->IsUnit() && Entity->Entry == uint32(900 + Id) && Entity->Movement.bHasActiveSpline
                && Entity->Movement.SplineId == uint32(100 + Id) && Entity->Movement.PitchRate == 9.f)) return false;
        }

        auto& Linear = Handler.EntityManager.Find(1)->Movement;
        TestTrue(TEXT("First visibility seeds the route at the authoritative midpoint"),
            Linear.SplineStartPosition.Equals(FVector(0, 0, 3)) && Linear.SplineWaypoints.Num() == 1
            && Linear.SplineElapsed == 500 && Linear.Position.Equals(FVector(5, 0, 3)));
        Linear.AdvanceSpline(.25f);
        TestTrue(TEXT("An entering creature continues forward without restarting the route"), Linear.Position.Equals(FVector(7.5, 0, 3)));
        Linear.AdvanceSpline(.25f);
        TestTrue(TEXT("Linear route ends at its endpoint and faces the separate world point"),
            !Linear.bHasActiveSpline && Linear.Position.Equals(FVector(10, 0, 3)) && FMath::IsNearlyEqual(Linear.Orientation, float(PI / 2)));

        auto& Cycle = Handler.EntityManager.Find(2)->Movement;
        Cycle.AdvanceSpline(0.f);
        TestTrue(TEXT("The midpoint bends through the authored Catmull-Rom controls"),
            Cycle.SplineWaypoints.Num() == 4 && Cycle.Position.Equals(FVector(5, -1.25, 2), .001));
        Cycle.AdvanceSpline(4.f);
        TestTrue(TEXT("A cyclic route wraps without jumping to the wire's zero endpoint"), Cycle.bHasActiveSpline
            && Cycle.Position.Equals(FVector(5, -1.25, 2), .001));

        auto& Targeted = Handler.EntityManager.Find(3)->Movement;
        const FVector Target(10, -10, 3);
        Targeted.AdvanceSpline(.5f, &Target);
        TestTrue(TEXT("A duration modifier is applied to the seeded spline clock"),
            Targeted.bHasActiveSpline && Targeted.SplineElapsed == 1500 && Targeted.Position.X > 5 && Targeted.Position.X < 10);
        Targeted.AdvanceSpline(.5f, &Target);
        TestTrue(TEXT("A full GUID preserves final target facing"), Targeted.SplineFacingTarget == 9
            && !Targeted.bHasActiveSpline && FMath::IsNearlyEqual(Targeted.Orientation, float(3 * PI / 2)));

        auto& Angled = Handler.EntityManager.Find(4)->Movement;
        Angled.AdvanceSpline(.5f);
        TestTrue(TEXT("The final float facing branch is independent"), !Angled.bHasActiveSpline && Angled.Orientation == 1.25f);

        FWowMovementInfo Transport;
        Transport.Position = FVector(110, 200, 10);
        Transport.Orientation = float(PI / 2);
        auto& Passenger = Handler.EntityManager.Find(5)->Movement;
        Passenger.AdvanceSpline(.25f, nullptr, &Transport);
        TestTrue(TEXT("A transport-relative current route follows its moving parent"),
            Passenger.TransportOffset.Equals(FVector(7.5, 0, 3)) && Passenger.Position.Equals(FVector(110, 207.5, 13), .001));

        TArray<uint8> Truncated = Packet.Data;
        Truncated.Pop();
        FWowPacketHandler Incomplete;
        Incomplete.HandlePacket(Opcode, bCompressed ? CompressObjectUpdate(Truncated) : Truncated);
        TestEqual(TEXT("A partial final block publishes none of the packet's earlier entities"), Incomplete.EntityManager.Num(), 0);
        Handler.HandlePacket(Opcode, bCompressed ? CompressObjectUpdate(Truncated) : Truncated);
        TestTrue(TEXT("A partial replacement leaves the existing position, route and notifications intact"),
            Created == 5 && Passenger.Position.Equals(FVector(110, 207.5, 13), .001) && Passenger.SplineElapsed == 750.f);
    }
    return true;
}

#endif
