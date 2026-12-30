#include "WowPacketHandler.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Formats/Dbc/DbcStore.h"
#include "Mpq/MpqManager.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowBarberPacketTest, "WowUnreal.Network.BarberShop",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowBarberPacketTest::RunTest(const FString&)
{
    FString DataPath;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Existing 12340 MPQs"), FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath)
        && Mpq.Initialize(DataPath))) return false;
    auto& Dbc = FDbcStore::Get();
    Dbc.LoadAll(Mpq);
    Dbc.LoadDeferred(Mpq);

    FWowPacketHandler H;
    H.EntityManager.LocalPlayerGuid = 42;
    auto& Player = H.EntityManager.PromoteToTyped(42, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Player.SetField(UnitField::HEALTH, 42);
    Player.SetField(UnitField::BYTES_0, 0x101);
    Player.SetField(UnitField::DISPLAYID, 49);
    Player.SetField(UnitField::LEVEL, 1);
    auto& Chair = H.EntityManager.PromoteToTyped(55, WowTypeMask::OBJECT | WowTypeMask::GAMEOBJECT);
    Chair.SetField(GameObjectField::BYTES_1, 32u << 8);
    TArray<uint32> Ops;
    TArray<uint8> Last;
    H.OnSendPacket.BindLambda([&](uint32 Op, const TArray<uint8>& Bytes) { Ops.Add(Op); Last = Bytes; });
    auto& B = H.Barber;
    H.HandlePacket(0x427, {});
    TestFalse(TEXT("Unsolicited enable ignored"), B.Enabled);
    H.BeginBarberInteraction(55);
    H.HandlePacket(0x427, {1});
    TestFalse(TEXT("Trailing byte rejected"), B.Enabled);
    H.HandlePacket(0x427, {});
    TestTrue(TEXT("Await actual pose"), B.Enabled && !B.Open);
    H.HandlePacket(0x29D, {4});
    if (!TestTrue(TEXT("Chair enabled and seated"), B.Open)) return false;
    H.HandlePacket(0x427, {});
    TestTrue(TEXT("Exactly one open"), B.Events == TArray<EWowBarberEvent>{EWowBarberEvent::Open});
    TestFalse(TEXT("Unchanged order ignored"), H.ApplyBarberStyle());
    TestTrue(TEXT("Try then restore"), H.NextBarberStyle(1, false) && H.ResetBarberShop() && B.Selection.IsCurrent(1));
    TestTrue(TEXT("Cancel once"), H.NextBarberStyle(1, false) && H.CancelBarberShop() && !H.CancelBarberShop());
    TestTrue(TEXT("Only stand request"), Ops == TArray<uint32>{0x101} && Last == TArray<uint8>{0,0,0,0});
    TestEqual(TEXT("No local commit"), Player.GetField(PlayerField::BYTES), 0u);
    H.HandlePacket(0x29D, {0});
    const auto Reopen = [&]()
    {
        H.BeginBarberInteraction(55);
        H.HandlePacket(0x29D, {5});
        H.HandlePacket(0x427, {});
        return B.Open && H.NextBarberStyle(1, false);
    };
    if (!TestTrue(TEXT("Reverse pose order, free service"), Reopen() && H.ApplyBarberStyle())) return false;
    TestTrue(TEXT("Wire IDs, not appearance indices"), Last == TArray<uint8>{64,0,0,0,0,0,0,0,85,0,0,0,0,0,0,0});
    H.HandlePacket(0x428, {0,0,0});
    H.HandlePacket(0x428, {4,0,0,0});
    TestTrue(TEXT("Wait through malformed results without duplicate send"), B.Pending && !H.ApplyBarberStyle() &&
        !H.ResetBarberShop() && !H.NextBarberStyle(2, false) && Ops.Num() == 2 && Ops.Last() == 0x426);
    B.Events.Reset();
    H.HandlePacket(0x428, {0,0,0,0});
    H.HandlePacket(0x428, {0,0,0,0});
    TestTrue(TEXT("Do not invent an appearance on success"), B.Events == TArray<EWowBarberEvent>{EWowBarberEvent::Success}
        && Player.GetField(PlayerField::BYTES) == 0 && !H.ApplyBarberStyle());
    H.HandlePacket(0x29D, {0});
    Player.SetField(PlayerField::BYTES, 1u << 16);
    H.UpdateBarberShop();
    H.UpdateBarberShop();
    TestTrue(TEXT("Appearance delivered once even after stand"), !B.Open && !B.Submitted.IsSet() &&
        B.Events == TArray<EWowBarberEvent>{EWowBarberEvent::Success, EWowBarberEvent::Close, EWowBarberEvent::Applied});

    Player.SetField(UnitField::LEVEL, 80);
    Player.SetField(PlayerField::COINAGE, 111172);
    TestTrue(TEXT("One copper short"), Reopen() && !H.ApplyBarberStyle() && B.Events.Last() == EWowBarberEvent::NoMoney && Ops.Num() == 2);
    Player.SetField(PlayerField::COINAGE, 111173);
    for (uint8 Result : {1, 3, 2})
    {
        TestTrue(TEXT("Exact balance or retry"), H.ApplyBarberStyle());
        H.HandlePacket(0x428, {Result,0,0,0});
        TestTrue(TEXT("No purchase on server refusal"), !B.Pending && !B.Submitted.IsSet() && (B.Open == (Result != 2)) &&
            Player.GetField(PlayerField::COINAGE) == 111173 && Player.GetField(PlayerField::BYTES) == (1u << 16));
    }
    TestTrue(TEXT("Lost seat"), B.Events.Contains(EWowBarberEvent::NotSeated));
    if (!TestTrue(TEXT("Retry after new interaction"), Reopen() && H.ApplyBarberStyle())) return false;
    B.Events.Reset();
    Player.SetField(PlayerField::BYTES, uint32(B.Selection.Current.Hair) << 16);
    H.UpdateBarberShop();
    TestTrue(TEXT("Fields alone cannot confirm purchase"), B.Events.IsEmpty());
    H.HandlePacket(0x428, {0,0,0,0});
    TestTrue(TEXT("Fields before result"), B.Events.Contains(EWowBarberEvent::Applied) && !B.Open);
    TestTrue(TEXT("Open again"), Reopen());
    Chair.Movement.Position.X += 6;
    TestTrue(TEXT("Walked out of range"), !H.ApplyBarberStyle() && !B.Open);
    Chair.Movement.Position.X -= 6;
    TestTrue(TEXT("Submit before timeout"), Reopen() && H.ApplyBarberStyle());
    B.Deadline = FPlatformTime::Seconds() - 0.1;
    H.UpdateBarberShop();
    TestTrue(TEXT("No retries after timeout"), !B.Open && !B.Pending && !B.Submitted.IsSet());

    H.HandlePacket(0x29D, {0});
    B.Events.Reset();
    Ops.Reset();
    H.BeginBarberInteraction(55);
    H.CancelBarberShop();
    H.HandlePacket(0x427, {});
    H.HandlePacket(0x29D, {6});
    H.HandlePacket(0x29D, {0});
    TestTrue(TEXT("Movement before a late chair reply stands once without showing the shop"),
        !B.Open && !B.ChairGuid && !B.Deadline && B.Events.IsEmpty() && Ops == TArray<uint32>{0x101});
    TestTrue(TEXT("Order before transfer"), Reopen() && H.ApplyBarberStyle());
    TArray<uint8> Transfer;
    Transfer.SetNumZeroed(20);
    H.HandlePacket(WowOpcode::SMSG_NEW_WORLD, Transfer);
    TestTrue(TEXT("Transfer clears waiting timers and any queued purchase"), !B.Open && !B.Pending &&
        !B.Deadline && !B.Submitted.IsSet());
    return true;
}
#endif
