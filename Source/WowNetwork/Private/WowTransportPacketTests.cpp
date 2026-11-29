#include "WowConnectionManager.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowTransportChangePackets, "WowUnreal.Network.TransportChangePackets",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowTransportChangePackets::RunTest(const FString&)
{
    constexpr uint64 Mover = 0x37;
    constexpr uint64 Ferry = 0x1FC000000002B463ULL;
    constexpr uint32 Forward = 0x00000001;
    FWowMovementInfo Walking;
    Walking.Position = FVector(-4352.25, 2441.25, 8);
    Walking.Orientation = 1.5f;
    Walking.MoveFlags = Forward;

    const auto Read = [this](const TArray<uint8>& Packet, FWowMovementInfo& Out)
    {
        FPacketReader Reader(Packet);
        uint32 Time = 0;
        return TestTrue(TEXT("The packed active mover precedes an exact 12340 MovementInfo"),
            Reader.ReadPackedGuid() == Mover && FWowPacketHandler::ParseMovementPayload(Reader, Out, Time) && Time == 50000u);
    };

    FWowMovementInfo Aboard = Walking;
    Aboard.MoveFlags |= WowMovementFlags::ON_TRANSPORT;
    Aboard.TransportGuid = Ferry;
    Aboard.TransportOffset = FVector(2, -4, 8);
    Aboard.TransportOrientation = .5f;
    Aboard.TransportTime = 12400;
    const auto Boarding = UWowConnectionManager::BuildTransportChangeMovementPacket(Mover, Aboard, 50000, 12000);
    FWowMovementInfo Move;
    if (Read(Boarding, Move))
        TestTrue(TEXT("Boarding carries world and local poses, phase, previous phase and unseated FF"),
            Boarding.Num() == 63 && Move.MoveFlags == Aboard.MoveFlags && Move.Position == Aboard.Position
            && Move.TransportGuid == Ferry && Move.TransportSeat == -1 && Move.TransportTime == 12400 && Move.TransportTime2 == 12000
            && Move.TransportOffset == Aboard.TransportOffset && Move.TransportOrientation == Aboard.TransportOrientation);

    const auto Disembarking = UWowConnectionManager::BuildTransportChangeMovementPacket(Mover, Walking, 50000, 12400);
    if (Read(Disembarking, Move))
        TestTrue(TEXT("Disembark 038D includes a zero packed transport GUID and repeats the world pose"),
            Disembarking.Num() == 54 && (Move.MoveFlags & WowMovementFlags::ON_TRANSPORT) && !Move.TransportGuid
            && Move.TransportOffset == Walking.Position && Move.TransportOrientation == Walking.Orientation
            && Move.TransportSeat == -1 && Move.TransportTime == 12400 && !Move.TransportTime2);

    const auto OnFoot = UWowConnectionManager::BuildMovementPacket(Mover, Walking, 50000);
    if (Read(OnFoot, Move))
        TestTrue(TEXT("Subsequent ordinary movement carries no transport data"),
            OnFoot.Num() == 32 && Move.MoveFlags == Forward && !Move.TransportGuid && !Move.TransportTime);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowTransportObjectUpdate, "WowUnreal.Network.TransportObjectUpdate",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowTransportObjectUpdate::RunTest(const FString&)
{
    // AzerothCore creates a stationary GameObject frame with the low GUID,
    // route clock and packed rotation in that order, followed by value masks.
    FWowPacketHandler Handler;
    constexpr uint64 Guid = 0x1FC000000002B463ULL;
    const TArray<uint8> Create{
        1, 0, 0, 0, UpdateType::CREATE_OBJECT, 0xC7, 0x63, 0xB4, 0x02, 0xC0, 0x1F, 5,
        0x52, 0x02, 0, 0, 0x80, 0x3F, 0, 0, 0x00, 0x40, 0, 0, 0x40, 0x40, 0, 0, 0, 0,
        0x63, 0xB4, 0x02, 0x00, 0xD2, 0x04, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        1, 0x0C, 0, 0x02, 0, 0x21, 0, 0, 0, 0x63, 0xB4, 0x02, 0, 1, 15, 0, 0
    };
    auto Truncated = Create;
    Truncated.SetNum(34);
    Handler.HandlePacket(WowOpcode::SMSG_UPDATE_OBJECT, Truncated);
    TestNull(TEXT("A truncated transport clock does not create a game object"), Handler.EntityManager.Find(Guid));
    Handler.HandlePacket(WowOpcode::SMSG_UPDATE_OBJECT, Create);
    const auto* Object = Handler.EntityManager.FindGameObject(Guid);
    if (!TestNotNull(TEXT("Transport create consumes the trailers and reads the following fields"), Object)) return false;
    TestTrue(TEXT("Retain the exact transport route clock alongside its world origin"),
        Object->IsTransportSurface() && Object->Entry == 177251u && Object->Movement.Position == FVector(1, 2, 3)
        && Object->GameObjectTransportProgress.IsSet() && *Object->GameObjectTransportProgress == 1234u
        && Object->GameObjectTransportReceivedAt > 0);
    const TArray<uint8> Update{1, 0, 0, 0, UpdateType::MOVEMENT, 0xC7, 0x63, 0xB4, 0x02, 0xC0, 0x1F,
        0x02, 0x00, 0, 0, 0, 0};
    Handler.HandlePacket(WowOpcode::SMSG_UPDATE_OBJECT, Update);
    TestTrue(TEXT("A movement update can give an exact zero phase without changing the origin"),
        Object->GameObjectTransportProgress.IsSet() && *Object->GameObjectTransportProgress == 0u
        && Object->Movement.Position == FVector(1, 2, 3));
    return true;
}

#endif
