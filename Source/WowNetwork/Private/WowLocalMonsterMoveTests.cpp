#include "WowPacketHandler.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
#include <limits>

namespace
{
template <typename T>
void AppendMonsterMoveValue(TArray<uint8>& Bytes, T Value)
{
    Bytes.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value));
}

TArray<uint8> MonsterMoveHeader(uint8 Guid, uint8 Type, float X)
{
    TArray<uint8> Bytes = {1, Guid, 0}; // packed GUID, movement extension
    AppendMonsterMoveValue(Bytes, X);
    AppendMonsterMoveValue(Bytes, 200.f);
    AppendMonsterMoveValue(Bytes, 10.f);
    AppendMonsterMoveValue(Bytes, uint32(7));
    AppendMonsterMoveValue(Bytes, Type);
    return Bytes;
}

TArray<uint8> MonsterMoveRoute(uint8 Guid, float StartX, float DestinationX, uint32 Flags = 0)
{
    TArray<uint8> Bytes = MonsterMoveHeader(Guid, 0, StartX);
    AppendMonsterMoveValue(Bytes, Flags);
    AppendMonsterMoveValue(Bytes, uint32(1000));
    AppendMonsterMoveValue(Bytes, uint32(1));
    AppendMonsterMoveValue(Bytes, DestinationX);
    AppendMonsterMoveValue(Bytes, 200.f);
    AppendMonsterMoveValue(Bytes, 10.f);
    return Bytes;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowLocalMonsterMoveTest, "WowUnreal.Network.LocalMonsterMove",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FWowLocalMonsterMoveTest::RunTest(const FString&)
{
    constexpr uint8 LocalGuid = 1;
    constexpr uint8 RemoteGuid = 2;
    FWowPacketHandler Handler;
    auto& Entities = Handler.EntityManager;
    Entities.LocalPlayerGuid = LocalGuid;
    auto& Local = Entities.PromoteToTyped(LocalGuid, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Entities.GetOrCreate(RemoteGuid);

    FWowMovementInfo Previous;
    Previous.Position = FVector(50, 200, 10);
    Handler.RememberLocalMovement(LocalGuid, Previous);

    int32 EntityUpdates = 0;
    TArray<FWowMovementInfo> LocalMoves;
    Entities.OnEntityUpdated.AddLambda([&](const FWowEntity&) { ++EntityUpdates; });
    Handler.OnLocalMonsterMove.AddLambda([&](const FWowMovementInfo& Move)
    {
        TestTrue(TEXT("The entity pose was assigned before notifying the local mover"),
            Local.Movement.Position == Move.Position && Local.Movement.bHasActiveSpline == Move.bHasActiveSpline);
        LocalMoves.Add(Move);
        Handler.RememberLocalMovement(LocalGuid, Move);
    });

    const auto Receive = [&](const TArray<uint8>& Packet)
    {
        Handler.HandlePacket(WowOpcode::SMSG_MONSTER_MOVE, Packet);
    };
    Receive(MonsterMoveRoute(RemoteGuid, 60.f, 70.f));
    TestEqual(TEXT("Remote motion updates the remote entity"), EntityUpdates, 1);
    TestEqual(TEXT("Remote motion does not notify the local mover"), LocalMoves.Num(), 0);

    Local.Movement.MoveFlags = 1;
    const auto Route = MonsterMoveRoute(LocalGuid, 100.f, 120.f);
    Receive(Route);
    if (!TestEqual(TEXT("The local start is reported immediately"), LocalMoves.Num(), 1)) return false;
    TestTrue(TEXT("The local notification contains the active spline"), LocalMoves[0].bHasActiveSpline);
    TestEqual(TEXT("The local notification contains the destination"), LocalMoves[0].SplineWaypoints.Last().Position.X, 120.0);

    const auto Stop = MonsterMoveHeader(LocalGuid, 1, 110.f);
    for (const TArray<uint8>* Packet : {&Route, &Stop})
    {
        for (int32 Length = 0; Length < Packet->Num(); ++Length)
        {
            Receive(TArray<uint8>(Packet->GetData(), Length));
        }
    }
    const float Invalid = std::numeric_limits<float>::infinity();
    Receive(MonsterMoveHeader(LocalGuid, 1, Invalid));
    Receive(MonsterMoveRoute(LocalGuid, 100.f, Invalid));
    Receive(MonsterMoveRoute(LocalGuid, 100.f, Invalid, 0x00040000));
    auto InvalidFacing = MonsterMoveHeader(LocalGuid, 4, 100.f);
    AppendMonsterMoveValue(InvalidFacing, Invalid);
    InvalidFacing.Append(Route.GetData() + Stop.Num(), Route.Num() - Stop.Num());
    Receive(InvalidFacing);
    TestEqual(TEXT("Malformed packets never notify the local mover"), LocalMoves.Num(), 1);
    TestEqual(TEXT("Malformed packets never publish an entity update"), EntityUpdates, 2);
    TestTrue(TEXT("Malformed packets preserve the active route"),
        Local.Movement.bHasActiveSpline && Local.Movement.Position.X == 100.0);

    Receive(Stop);
    if (!TestEqual(TEXT("A stop in the same frame reports a second pose"), LocalMoves.Num(), 2)) return false;
    TestFalse(TEXT("The stop pose clears active spline playback"), LocalMoves.Last().bHasActiveSpline);
    TestEqual(TEXT("The stop pose clears movement flags"), LocalMoves.Last().MoveFlags, 0u);

    TArray<uint8> Ack;
    Handler.OnSendPacket.BindLambda([&](uint32 Opcode, const TArray<uint8>& Bytes)
    {
        TestEqual(TEXT("The server run speed order receives a run speed ACK"), Opcode, 0xE3u);
        Ack = Bytes;
    });
    TArray<uint8> SpeedOrder = {1, LocalGuid};
    AppendMonsterMoveValue(SpeedOrder, uint32(9));
    SpeedOrder.Add(0); // reserved run speed byte
    AppendMonsterMoveValue(SpeedOrder, 7.f);
    Handler.HandlePacket(0xE2, SpeedOrder);
    if (!TestFalse(TEXT("The speed ACK was sent"), Ack.IsEmpty())) return false;
    FPacketReader Reader(Ack);
    Reader.ReadPackedGuid();
    TestEqual(TEXT("The ACK echoes the order counter"), Reader.ReadU32(), 9u);
    TestEqual(TEXT("The ACK uses stopped movement flags"), Reader.ReadU32(), 0u);
    Reader.Skip(6); // secondary flags and time
    TestEqual(TEXT("The ACK uses the server's stop position"), Reader.ReadFloat(), 110.f);
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowTaxiSplineDoneTest, "WowUnreal.Network.TaxiSplineDone",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FWowTaxiSplineDoneTest::RunTest(const FString&)
{
    constexpr uint8 LocalGuid = 0x37;
    FWowPacketHandler Handler;
    auto& Entities = Handler.EntityManager;
    Entities.LocalPlayerGuid = LocalGuid;
    auto& Player = Entities.PromoteToTyped(LocalGuid, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    TArray<TArray<uint8>> Replies;
    Handler.OnSendPacket.BindLambda([&](uint32 Opcode, const TArray<uint8>& Bytes)
    {
        TestEqual(TEXT("Use the Wrath spline completion opcode"), Opcode, 0x02C9u);
        Replies.Add(Bytes);
    });
    const auto Flight = MonsterMoveRoute(LocalGuid, 100.f, 120.f, 0x00002000u);
    Handler.HandlePacket(0x00DD, Flight);
    Player.Movement.AdvanceSpline(2.f);
    Handler.AcknowledgeLocalSplineDone(Player.Movement, 65);
    TestTrue(TEXT("A local flying spline without the taxi flag requires no acknowledgement"), Replies.IsEmpty());

    Player.SetField(UnitField::FLAGS, 0x00100000u);
    Handler.HandlePacket(0x00DD, Flight);
    Handler.AcknowledgeLocalSplineDone(Player.Movement, 66);
    TestTrue(TEXT("An active taxi spline has not ended"), Replies.IsEmpty());
    Player.SetField(UnitField::FLAGS, 0u);
    Player.Movement.AdvanceSpline(2.f);
    Handler.AcknowledgeLocalSplineDone(Player.Movement, 67);
    if (!TestEqual(TEXT("The remembered taxi spline is acknowledged at its endpoint"), Replies.Num(), 1)) return false;

    const TArray<uint8> Expected = {
        0x01, LocalGuid,                         // Packed GUID
        0, 0, 0, 0, 0, 0, 67, 0, 0, 0,          // Flags, extra flags, time
        0, 0, 0xf0, 0x42, 0, 0, 0x48, 0x43,      // x=120, y=200
        0, 0, 0x20, 0x41, 0, 0, 0, 0,            // z=10, orientation=0
        0, 0, 0, 0, 7, 0, 0, 0                   // fall time and server spline ID
    };
    TestTrue(TEXT("The wire body matches packed GUID, MovementInfo and trailing ID"), Replies[0] == Expected);
    return true;
}
#endif
