#include "WowPacketHandler.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Formats/Dbc/DbcStore.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Mpq/MpqManager.h"

namespace
{
template <typename T>
void AppendField(TArray<uint8>& Body, T Value)
{
    Body.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value));
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowVehiclePassengerEjectTest, "WowUnreal.Network.VehiclePassengerEject",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowVehiclePassengerEjectTest::RunTest(const FString&)
{
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsDeferredLoaded())
    {
        FString Path;
        FMpqManager Mpq;
        if (!TestTrue(TEXT("Use the original 12340 vehicle tables via -wowdata=<Data directory>"),
            FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Path) && Mpq.Initialize(Path))) return false;
        if (!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
        Dbc.LoadDeferred(Mpq);
    }
    const auto& Vehicles = Dbc.MapUi();
    if (!TestTrue(TEXT("Original Chopper and Mammoth layouts are available"),
        Vehicles.Vehicle(318) && Vehicles.Seat(318, 1) && Vehicles.Vehicle(312) && Vehicles.Seat(312, 2))) return false;

    FWowPacketHandler Handler;
    auto& Entities = Handler.EntityManager;
    constexpr uint64 OwnerGuid = 1;
    constexpr uint64 PlayerGuid = 0x42000134;
    constexpr uint64 CreatureGuid = 0xF130000015001234ull;
    constexpr uint64 ShipGuid = 0x1FC00000800000A1ull;
    constexpr uint32 Chopper = 318;
    Entities.LocalPlayerGuid = OwnerGuid;
    auto& Owner = Entities.PromoteToTyped(OwnerGuid, WowTypeMask::PLAYER | WowTypeMask::UNIT);
    Owner.SetField(UnitField::HEALTH, 100);
    auto& Player = Entities.PromoteToTyped(PlayerGuid, WowTypeMask::PLAYER | WowTypeMask::UNIT);
    auto& Creature = Entities.PromoteToTyped(CreatureGuid, WowTypeMask::UNIT);
    auto& Ship = Entities.PromoteToTyped(ShipGuid, WowTypeMask::GAMEOBJECT);
    TArray<uint32> Sent;
    TArray<uint8> Body;
    Handler.OnSendPacket.BindLambda([&](uint32 Op, const TArray<uint8>& Data) { Sent.Add(Op); Body = Data; });
    const auto HasEject = [&](uint64 Guid)
    {
        FPacketReader Wire(Body);
        return !Sent.IsEmpty() && Sent.Last() == WowOpcode::CMSG_CONTROLLER_EJECT_PASSENGER && Body.Num() == 8 &&
            Wire.ReadU64() == Guid && Wire.Remaining() == 0;
    };
    const auto SendOwnerKit = [&](uint32 Kit)
    {
        TArray<uint8> Data{1, 1};
        AppendField(Data, Kit);
        Handler.HandlePacket(WowOpcode::SMSG_PLAYER_VEHICLE_DATA, Data);
    };
    const auto Sit = [](FWowEntity& Rider, uint64 Vehicle, int8 Seat)
    {
        Rider.Movement.TransportGuid = Vehicle;
        Rider.Movement.TransportSeat = Seat;
    };

    Sit(Player, OwnerGuid, 1);
    TestTrue(TEXT("A stale attachment alone does not grant ownership"), !Handler.GetEjectableVehiclePassenger(0) &&
        !Handler.RequestVehiclePassengerEject(0, PlayerGuid) && Sent.IsEmpty());
    SendOwnerKit(Chopper);
    TestTrue(TEXT("The player kit's sparse physical slot 1 is virtual index 0"),
        Handler.GetEjectableVehiclePassenger(0) == PlayerGuid && !Handler.GetEjectableVehiclePassenger(1) &&
        !Handler.GetEjectableVehiclePassenger(-1));
    TestFalse(TEXT("An action cannot act on a different GUID than the one the user selected"),
        Handler.RequestVehiclePassengerEject(0, CreatureGuid));
    Sit(Creature, OwnerGuid, 1);
    TestFalse(TEXT("Ambiguous movement claims for a seat cannot eject either occupant"),
        Handler.RequestVehiclePassengerEject(0, PlayerGuid) || Handler.GetEjectableVehiclePassenger(0));
    Sit(Creature, 0, -1);

    Owner.Movement.Position = FVector(100, 200, 30);
    Owner.Movement.Orientation = 1.5;
    Owner.Movement.MoveFlags = WowMovementFlags::ON_TRANSPORT | 1u;
    Sit(Owner, Ship.Guid, -1);
    TestTrue(TEXT("A moving owner on a ship sends exactly the full passenger GUID, without movement or seat bytes"),
        Handler.RequestVehiclePassengerEject(0, PlayerGuid) && Sent.Num() == 1 && HasEject(PlayerGuid));
    TestTrue(TEXT("The request does not detach the passenger before authority arrives"),
        Player.Movement.TransportGuid == OwnerGuid && Player.Movement.TransportSeat == 1);
    Player.Movement.Position += FVector(2, 1, 0);
    Entities.OnEntityUpdated.Broadcast(Player);
    TestFalse(TEXT("Movement and repeated clicks cannot duplicate a pending ejection"),
        Handler.RequestVehiclePassengerEject(0, PlayerGuid) || Handler.GetEjectableVehiclePassenger(0));

    // SMSG_MONSTER_MOVE uses a packed rider GUID; a TransportExit spline carries world coordinates.
    TArray<uint8> Exit{0x0B, 0x34, 0x01, 0x42, 0};
    for (float Axis : {100.f, 201.f, 30.f}) AppendField(Exit, Axis);
    AppendField(Exit, uint32(321));
    Exit.Add(0);
    AppendField(Exit, WowSplineFlags::TransportExit);
    AppendField(Exit, uint32(90));
    AppendField(Exit, uint32(1));
    for (float Axis : {100.f, 202.f, 30.f}) AppendField(Exit, Axis);
    Handler.HandlePacket(WowOpcode::SMSG_MONSTER_MOVE, Exit);
    TestTrue(TEXT("The authoritative exit detaches the old passenger"),
        Player.Movement.TransportGuid == 0 && Player.Movement.TransportSeat < 0 && !Handler.GetEjectableVehiclePassenger(0));
    constexpr uint64 PetGuid = 0xF140000015001236ull;
    auto& Pet = Entities.PromoteToTyped(PetGuid, WowTypeMask::UNIT);
    Sit(Pet, OwnerGuid, 1);
    TestTrue(TEXT("A seated unit whose GUID the realm cannot eject cannot become a target"),
        !Handler.GetEjectableVehiclePassenger(0) && !Handler.RequestVehiclePassengerEject(0, PetGuid));
    Sit(Pet, 0, -1);
    Sit(Creature, OwnerGuid, 1);
    TestTrue(TEXT("A replacement creature is allowed, but the prior passenger's confirmation cannot affect it"),
        Handler.GetEjectableVehiclePassenger(0) == CreatureGuid && !Handler.RequestVehiclePassengerEject(0, PlayerGuid) &&
        Handler.RequestVehiclePassengerEject(0, CreatureGuid) && Sent.Num() == 2 && HasEject(CreatureGuid));
    Sit(Creature, 0, -1);
    Entities.OnEntityUpdated.Broadcast(Creature);
    Sit(Player, OwnerGuid, 1);
    TestTrue(TEXT("The same passenger can be ejected again after leaving and boarding again"),
        Handler.RequestVehiclePassengerEject(0, PlayerGuid) && Sent.Num() == 3 && HasEject(PlayerGuid));
    SendOwnerKit(0);
    TestFalse(TEXT("Dismount invalidates the capability and pending request"), Handler.RequestVehiclePassengerEject(0, PlayerGuid));
    SendOwnerKit(Chopper);
    TestEqual(TEXT("A new occurrence of the same kit does not inherit the previous lock"),
        Handler.GetEjectableVehiclePassenger(0), PlayerGuid);

    SendOwnerKit(335); // Both Salvaged Chopper seats lack FlagsB & 0x20.
    Sit(Player, OwnerGuid, 0);
    TestFalse(TEXT("A non-ejectable DBC seat never sends 04A9"), Handler.RequestVehiclePassengerEject(0, PlayerGuid));
    SendOwnerKit(312);
    Creature.VehicleId = Chopper;
    Sit(Creature, OwnerGuid, 1);
    Sit(Player, CreatureGuid, 1);
    int8 PhysicalSlot = -1;
    TestTrue(TEXT("Existing virtual layout can traverse a child kit, while 04A9 cannot eject from it"),
        Handler.ResolveVehicleVirtualSeat(&Owner, 0, PhysicalSlot) == &Creature && PhysicalSlot == 1 &&
        !Handler.RequestVehiclePassengerEject(0, PlayerGuid));
    Sit(Player, OwnerGuid, 2);
    TestEqual(TEXT("The next virtual index resolves the Mammoth's direct passenger"),
        Handler.GetEjectableVehiclePassenger(1), PlayerGuid);
    Sit(Owner, CreatureGuid, 0);
    TestTrue(TEXT("Riding another kit cannot supply an owner passenger request"),
        !Handler.RequestVehiclePassengerEject(1, PlayerGuid) && Sent.Num() == 3);
    Sit(Owner, 0, -1);
    Owner.Movement.MoveFlags = 0;
    Owner.SetField(PlayerField::FARSIGHT, uint32(CreatureGuid & 0xFFFFFFFFull));
    Owner.SetField(PlayerField::FARSIGHT + 1, uint32(CreatureGuid >> 32));
    Handler.HandlePacket(WowOpcode::SMSG_CLIENT_CONTROL_UPDATE, {0xCB, 0x34, 0x12, 0x15, 0x30, 0xF1, 1});
    const int32 BeforeControlledAttempt = Sent.Num();
    TestTrue(TEXT("A controlled NPC mover never inherits the authority of the local player's kit"),
        Handler.GetActiveMover() == CreatureGuid && !Handler.GetEjectableVehiclePassenger(1) &&
        !Handler.RequestVehiclePassengerEject(1, PlayerGuid) && Sent.Num() == BeforeControlledAttempt);
    return true;
}
#endif
