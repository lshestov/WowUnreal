#include "Misc/AutomationTest.h"
#include "WowOpcodes.h"
#include "WowPacketHandler.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowWeaponEnchantPacketsTest, "WowUnreal.Network.WeaponEnchants",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FWowWeaponEnchantPacketsTest::RunTest(const FString&)
{
    constexpr uint64 MainHandGuid = 0x4000000000000011ull;
    constexpr uint64 OffHandGuid = 0x4000000000000022ull;
    constexpr int32 TempSlot = ItemField::TEMP_ENCHANTMENT_SLOT;
    FWowPacketHandler Handler;
    auto& Entities = Handler.EntityManager;
    Entities.LocalPlayerGuid = 1;
    const TArray<uint8> MainTimer{0x11, 0, 0, 0, 0, 0, 0, 0x40, 1, 0, 0, 0, 30, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0};
    const auto Remaining = [&](uint64 Guid) { return Entities.GetItemEnchantMillisecondsLeft(Guid, TempSlot); };

    for (int32 Size = 0; Size < MainTimer.Num(); ++Size)
        Handler.HandlePacket(WowOpcode::SMSG_ITEM_ENCHANT_TIME_UPDATE, TArray<uint8>(MainTimer.GetData(), Size));
    auto Invalid = MainTimer;
    Invalid.Add(0);
    Handler.HandlePacket(WowOpcode::SMSG_ITEM_ENCHANT_TIME_UPDATE, Invalid);
    Invalid = MainTimer;
    Invalid[16] = 2;
    Handler.HandlePacket(WowOpcode::SMSG_ITEM_ENCHANT_TIME_UPDATE, Invalid);
    Invalid = MainTimer;
    Invalid[8] = 12;
    Handler.HandlePacket(WowOpcode::SMSG_ITEM_ENCHANT_TIME_UPDATE, Invalid);
    TestEqual(TEXT("Incomplete, extended, foreign and out-of-range packets leave the timer unset"), Remaining(MainHandGuid), int64(0));
    TestEqual(TEXT("Out-of-range slots do not allocate timers"), Entities.GetItemEnchantMillisecondsLeft(MainHandGuid, 12), int64(0));

    Handler.HandlePacket(WowOpcode::SMSG_ITEM_ENCHANT_TIME_UPDATE, MainTimer);
    TestNull(TEXT("A timer can arrive before the item object"), Entities.FindItem(MainHandGuid));
    auto& Player = Entities.PromoteToTyped(1, WowTypeMask::PLAYER);
    auto& Main = Entities.PromoteToTyped(MainHandGuid, WowTypeMask::ITEM);
    auto& Off = Entities.PromoteToTyped(OffHandGuid, WowTypeMask::ITEM);
    Main.SetField(ItemField::ENCHANTMENT_1_1, 3833);
    Main.SetField(ItemField::ENCHANTMENT_2_1, 1643);
    Off.SetField(ItemField::ENCHANTMENT_2_1, 1643);
    constexpr uint16 MainEquipmentField = PlayerField::INV_SLOT_HEAD + 2 * PlayerField::EQUIPMENT_SLOT_MAINHAND;
    constexpr uint16 OffEquipmentField = PlayerField::INV_SLOT_HEAD + 2 * PlayerField::EQUIPMENT_SLOT_OFFHAND;
    Player.SetField(MainEquipmentField, uint32(MainHandGuid & MAX_uint32));
    Player.SetField(MainEquipmentField + 1, uint32(MainHandGuid >> 32));
    Player.SetField(OffEquipmentField, uint32(OffHandGuid & MAX_uint32));
    Player.SetField(OffEquipmentField + 1, uint32(OffHandGuid >> 32));

    auto OffTimer = MainTimer;
    OffTimer[0] = 0x22;
    OffTimer[12] = 60;
    Handler.HandlePacket(WowOpcode::SMSG_ITEM_ENCHANT_TIME_UPDATE, OffTimer);
    TestTrue(TEXT("Wire seconds are exposed in milliseconds and associated with the item GUID"),
        Remaining(MainHandGuid) > 29000 && Remaining(MainHandGuid) <= 30000 &&
        Remaining(OffHandGuid) > 59000 && Remaining(OffHandGuid) <= 60000);

    TArray<TArray<uint8>> Requests;
    Handler.OnSendPacket.BindLambda([&](uint32 Opcode, const TArray<uint8>& Payload)
    {
        TestEqual(TEXT("Cancellation uses opcode 0379"), Opcode, 0x0379u);
        Requests.Add(Payload);
    });
    TestFalse(TEXT("A different equipment slot cannot be cancelled"), Handler.CancelTempEnchantment(17));
    TestTrue(TEXT("Both hands have a temporary enchant that can be cancelled"),
        Handler.CancelTempEnchantment(15) && Handler.CancelTempEnchantment(16));
    TestTrue(TEXT("The two requests use zero-based equipment slots in a uint32 body"),
        Requests.Num() == 2 && Requests[0] == TArray<uint8>{15, 0, 0, 0} && Requests[1] == TArray<uint8>{16, 0, 0, 0});
    TestTrue(TEXT("Sending a cancel request leaves the enchant and its timer active"), Main.GetField(ItemField::ENCHANTMENT_2_1) && Remaining(MainHandGuid) > 0);

    // UpdateObject VALUES, packed item GUID, field mask with bit 25 (temporary enchant ID), zero value.
    Handler.HandlePacket(WowOpcode::SMSG_UPDATE_OBJECT, {1, 0, 0, 0, 0, 0x81, 0x11, 0x40, 1, 0, 0, 0, 2, 0, 0, 0, 0});
    TestTrue(TEXT("Server removal clears only the affected hand's temporary enchant and rejects repeated cancellation"),
        !Main.GetField(ItemField::ENCHANTMENT_2_1) && Main.GetField(ItemField::ENCHANTMENT_1_1) == 3833 &&
        !Remaining(MainHandGuid) && !Handler.CancelTempEnchantment(15) && Remaining(OffHandGuid) > 0 && Requests.Num() == 2);

    OffTimer[12] = 0;
    Handler.HandlePacket(WowOpcode::SMSG_ITEM_ENCHANT_TIME_UPDATE, OffTimer);
    TestTrue(TEXT("A zero timer clears the deadline without changing the authoritative enchant ID"),
        !Remaining(OffHandGuid) && Off.GetField(ItemField::ENCHANTMENT_2_1) == 1643);
    Handler.HandlePacket(WowOpcode::SMSG_ITEM_ENCHANT_TIME_UPDATE, MainTimer);
    Entities.Remove(MainHandGuid);
    TestEqual(TEXT("Destroying an item removes its cached deadline"), Remaining(MainHandGuid), int64(0));
    Handler.HandlePacket(WowOpcode::SMSG_ITEM_ENCHANT_TIME_UPDATE, MainTimer);
    Entities.Clear();
    TestEqual(TEXT("Clearing character state discards pending item deadlines"), Remaining(MainHandGuid), int64(0));
    return true;
}
#endif
