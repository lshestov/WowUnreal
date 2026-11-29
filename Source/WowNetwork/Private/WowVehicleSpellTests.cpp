#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Formats/Dbc/DbcStore.h"
#include "Mpq/MpqManager.h"
#include "WowPacketHandler.h"
#include "WowVehicleSpell.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowVehicleSpellPacketTest, "WowUnreal.Network.ControlledVehicleSpells",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FWowVehicleSpellPacketTest::RunTest(const FString&)
{
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsDeferredLoaded())
    {
        FString Path;
        FMpqManager Mpq;
        if (!TestTrue(TEXT("Original Spell, SpellMissile and VehicleSeat data are available"),
            FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Path) && Mpq.Initialize(Path))) return false;
        if (!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
        Dbc.LoadDeferred(Mpq);
    }
    const auto* Missile = Dbc.Spells().GetMissile(2042);
    if (!TestTrue(TEXT("The original Demolisher has a fixed-speed trajectory spell"),
        Missile && Missile->Flags == 1u && Missile->MinSpeed == 60.f && Missile->MaxSpeed == 60.f && Missile->Gravity == 30.f)) return false;

    constexpr uint64 Vehicle = 0xF130000000000069ull;
    constexpr uint64 Selection = 0xF130000000000088ull;
    constexpr uint32 Ram = 67442;
    constexpr uint32 Boulder = 68068;
    FWowPacketHandler Handler;
    auto& Entities = Handler.EntityManager;
    Entities.LocalPlayerGuid = 1;
    auto& Player = Entities.PromoteToTyped(1, WowTypeMask::PLAYER);
    auto& Base = Entities.PromoteToTyped(Vehicle, WowTypeMask::UNIT);
    Entities.PromoteToTyped(Selection, WowTypeMask::UNIT);
    Base.VehicleId = 509;
    Base.SetField(UnitField::HEALTH, 4000);
    Player.Movement.TransportGuid = Vehicle;
    Player.Movement.TransportSeat = 0;
    Player.SetField(UnitField::CHARM, uint32(Vehicle & 0xffffffffull));
    Player.SetField(UnitField::CHARM + 1, uint32(Vehicle >> 32));
    const auto Append = [](TArray<uint8>& Packet, auto Field) { Packet.Append(reinterpret_cast<const uint8*>(&Field), sizeof(Field)); };
    TArray<uint8> Bar;
    Append(Bar, Vehicle);
    Append(Bar, uint16(0)); // Pet family.
    Append(Bar, uint32(0)); // Lifetime.
    Bar.Append({0, 0, 0, 8}); // React, command and vehicle flag 0x0800.
    Append(Bar, Boulder | uint32(8 << 24));
    Append(Bar, Ram | uint32(9 << 24));
    for (int32 Index = 2; Index < 10; ++Index) Append(Bar, uint32(Index < 8 ? (Index + 8) << 24 : 0));
    Bar.Append({0, 0}); // Additional spells and cooldown count.
    Handler.HandlePacket(WowOpcode::SMSG_PET_SPELLS, Bar);
    TestFalse(TEXT("Seated passenger has no usable controlled vehicle bar"), Handler.HasControlledVehicleActionBar());

    TArray<uint8> Wire;
    uint32 Opcode = 0;
    int32 Sends = 0;
    Handler.OnSendPacket.BindLambda([&](uint32 Code, const TArray<uint8>& Packet) { Opcode = Code; Wire = Packet; ++Sends; });
    TestFalse(TEXT("The vehicle action does not send until the realm grants mover control"), Handler.RequestControlledVehicleCast(1, 1, Selection));
    Handler.ActiveMoverOverride = Vehicle;
    const auto* Row = Handler.GetControlledVehicleActionSlot(1);
    if (!TestTrue(TEXT("The authoritative vehicle spell is attached to the controlled slot"), Row && Row->ActionId == Ram)) return false;
    TestFalse(TEXT("Empty vehicle slots stay empty"), Handler.RequestControlledVehicleCast(2, 2, Selection));
    TestFalse(TEXT("A projectile does not send without valid launch and destination"), Handler.RequestControlledVehicleCast(0, 3, Selection));
    TestEqual(TEXT("Rejected local actions emit no packet"), Sends, 0);

    if (!TestTrue(TEXT("Ram uses the direct spell request"), Handler.RequestControlledVehicleCast(1, 41, Selection))) return false;
    FPacketReader RamPacket(Wire);
    TestTrue(TEXT("01F0 preserves the full controlled caster GUID and leaves the cone spell without a selected unit"),
        Opcode == 0x01f0u && Wire.Num() == 18 && RamPacket.ReadU64() == Vehicle && RamPacket.ReadU8() == 41
        && RamPacket.ReadU32() == Ram && !RamPacket.ReadU8() && !RamPacket.ReadU32() && !RamPacket.Remaining());

    const FWowVehicleSpellTrajectory Trajectory{FVector(-9460, 73, 61), FVector(-9430, 75, 55), 0.25f, 60.f};
    Base.Movement.Position = FVector(-9458, 73, 59);
    Base.Movement.Orientation = 0.75f;
    Base.Movement.Pitch = 0.25f;
    Base.Movement.MoveFlags2 = 0x0020; // AlwaysAllowPitching on the stationary vehicle.
    const uint32 Before = uint32(uint64(FPlatformTime::Seconds() * 1000.));
    if (!TestTrue(TEXT("Hurl Boulder sends two supported locations and a trajectory"),
        Handler.RequestControlledVehicleCast(0, 42, Selection, nullptr, &Trajectory))) return false;
    const uint32 After = uint32(uint64(FPlatformTime::Seconds() * 1000.));
    FPacketReader BoulderPacket(Wire);
    TestTrue(TEXT("The trajectory retains original flag and source/destination masks"),
        Opcode == 0x01f0u && Wire.Num() == 95 && BoulderPacket.ReadU64() == Vehicle && BoulderPacket.ReadU8() == 42
        && BoulderPacket.ReadU32() == Boulder && BoulderPacket.ReadU8() == 2 && BoulderPacket.ReadU32() == 0x60u);
    for (const FVector& Point : {Trajectory.Source, Trajectory.Destination})
    {
        TestEqual(TEXT("World locations use the empty packed transport GUID"), BoulderPacket.ReadU8(), uint8(0));
        TestEqual(TEXT("Exact position X"), BoulderPacket.ReadFloat(), float(Point.X));
        TestEqual(TEXT("Exact position Y"), BoulderPacket.ReadFloat(), float(Point.Y));
        TestEqual(TEXT("Exact position Z"), BoulderPacket.ReadFloat(), float(Point.Z));
    }
    TestTrue(TEXT("A stationary driver adds the 32-bit movement opcode and packed vehicle GUID after elevation and speed"),
        BoulderPacket.ReadFloat() == 0.25f && BoulderPacket.ReadFloat() == 60.f && BoulderPacket.ReadU8() == 1
        && BoulderPacket.ReadU32() == 0x00b7 && BoulderPacket.ReadPackedGuid() == Vehicle);
    TestTrue(TEXT("Embedded status preserves stationary flags and the pitch flag"),
        BoulderPacket.ReadU32() == 0 && BoulderPacket.ReadU16() == 0x0020);
    TestTrue(TEXT("Nested movement uses this cast's millisecond clock"), BoulderPacket.ReadU32() - Before <= After - Before);
    TestTrue(TEXT("The nested movement status has the vehicle position, orientation, pitch and fall time"),
        BoulderPacket.ReadFloat() == -9458.f && BoulderPacket.ReadFloat() == 73.f && BoulderPacket.ReadFloat() == 59.f
        && BoulderPacket.ReadFloat() == 0.75f && BoulderPacket.ReadFloat() == 0.25f && !BoulderPacket.ReadU32() && !BoulderPacket.Remaining());

    Base.Movement.bHasActiveSpline = true;
    Base.Movement.MoveFlags = 0x08000001; // Spline enabled, forward.
    if (!TestTrue(TEXT("The projectile still casts on an active server spline"),
        Handler.RequestControlledVehicleCast(0, 43, Selection, nullptr, &Trajectory))) return false;
    FPacketReader SplinePacket(Wire);
    SplinePacket.Skip(52); // All trajectory fields precede the has-movement byte.
    TestTrue(TEXT("The active spline excludes MSG_MOVE_STOP without removing trajectory data"),
        Opcode == 0x01f0u && Wire.Num() == 53 && !SplinePacket.ReadU8() && !SplinePacket.Remaining());
    Base.Movement.bHasActiveSpline = false;
    Base.Movement.MoveFlags = 0;

    TArray<uint8> Failure{42};
    Append(Failure, Boulder);
    Failure.Add(98); // SPELL_FAILED_OUT_OF_RANGE.
    auto Wrong = Failure;
    Wrong[0] = 40;
    Handler.HandlePacket(0x0138, Wrong);
    TestTrue(TEXT("A private failure can only resolve the matching sequence"), Handler.IsControlledVehicleCastPending(42, Boulder));
    Handler.HandlePacket(0x0138, Failure);
    const auto* CastFailure = Handler.CastFailures.Find(Vehicle);
    TestTrue(TEXT("The real vehicle remains the caster when its private result is refused"),
        !Handler.IsControlledVehicleCastPending(42, Boulder) && CastFailure && CastFailure->Spell == Boulder && CastFailure->Counter == 42);
    Player.Movement.TransportSeat = 1;
    TestFalse(TEXT("A passenger seat cannot use the stale driver spell"), Handler.RequestControlledVehicleCast(1, 44, Selection));
    Handler.HandlePacket(WowOpcode::SMSG_PET_SPELLS, TArray<uint8>{0, 0, 0, 0, 0, 0, 0, 0});
    TestFalse(TEXT("Cleared server bar stops exposing earlier pending casts"), Handler.IsControlledVehicleCastPending(41, Ram));
    return true;
}
#endif
