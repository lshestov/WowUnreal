#include "Misc/AutomationTest.h"
#include "WowPacketHandler.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowInventoryFailurePacketTest, "WowUnreal.Network.InventoryFailure",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FWowInventoryFailurePacketTest::RunTest(const FString&)
{
    FWowPacketHandler Handler;
    TArray<FWowInventoryFailure> Events;
    Handler.OnInventoryFailure.AddLambda([&](const FWowInventoryFailure& Failure) { Events.Add(Failure); });
    constexpr uint64 First = 0x4000000000001256ull;
    constexpr uint64 Second = 0x4000000000003478ull;
    const TArray<uint8> Common{3, 0x56, 0x12, 0, 0, 0, 0, 0, 0x40, 0x78, 0x34, 0, 0, 0, 0, 0, 0x40, 22};
    const auto Verify = [&](const TArray<uint8>& Packet)
    {
        const int32 Before = Events.Num();
        for (int32 Cut = 0; Cut < Packet.Num(); ++Cut)
            Handler.HandlePacket(WowOpcode::SMSG_INVENTORY_CHANGE_FAILURE, TArray<uint8>(Packet.GetData(), Cut));
        TArray<uint8> Trailing = Packet;
        Trailing.Add(0);
        Handler.HandlePacket(WowOpcode::SMSG_INVENTORY_CHANGE_FAILURE, Trailing);
        TestEqual(TEXT("Missing or trailing data has no inventory failure effect"), Events.Num(), Before);
        Handler.HandlePacket(WowOpcode::SMSG_INVENTORY_CHANGE_FAILURE, Packet);
        return TestEqual(TEXT("A valid error emits one event"), Events.Num(), Before + 1);
    };

    Handler.HandlePacket(WowOpcode::SMSG_INVENTORY_CHANGE_FAILURE, {0});
    TestTrue(TEXT("Success is silent"), Events.IsEmpty());
    if (!Verify(Common)) return false;
    const auto& Error = Events.Last();
    TestTrue(TEXT("The common reply keeps exact result, uncompressed GUIDs and bag slot"),
        Error.Result == 3 && Error.Item == First && Error.OtherItem == Second && Error.Bag == 22);

    for (uint8 Result : {FWowInventoryFailure::RequiredLevel, FWowInventoryFailure::PurchaseLevel,
        FWowInventoryFailure::LimitCarried, FWowInventoryFailure::LimitSocketed, FWowInventoryFailure::LimitEquipped})
    {
        TArray<uint8> Parameter = Common;
        Parameter[0] = Result;
        Parameter.Append({0xc4, 0xb3, 0xa2, 0x01});
        if (!Verify(Parameter)) return false;
        TestTrue(TEXT("A parameterized result retains its full little-endian value"),
            Events.Last().Result == Result && Events.Last().RequiredLevelOrCategory == 0x01a2b3c4u);
    }

    TArray<uint8> Bind = Common;
    Bind[0] = FWowInventoryFailure::BindConfirm;
    Bind.Append({0x21, 0, 0, 0, 0, 0, 0, 0x40, 23, 0, 0, 0, 0x88, 0, 0, 0, 0, 0, 0, 0x40});
    if (!Verify(Bind)) return false;
    const auto& Confirm = Events.Last();
    TestTrue(TEXT("Bind confirmation retains source container, source slot and destination container"),
        Confirm.SourceContainer == 0x4000000000000021ull && Confirm.SourceSlot == 23
        && Confirm.DestinationContainer == 0x4000000000000088ull);
    return true;
}
#endif
