#include "Misc/AutomationTest.h"
#include "WowPacketHandler.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowEquipmentSetPacketsTest, "WowUnreal.Network.EquipmentSets",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FWowEquipmentSetPacketsTest::RunTest(const FString&)
{
    const TArray<uint8> List = {
        1, 0, 0, 0, 0x21, 0x23, 0x01, 3,0,0,0, 'P','v','P',0, 'I','C','O','N',0,
        0,0,0, 1,1, 0,0,0,0,0,0,0,0,0,0,0, 0x81,0x57,0x40, 1,0x56, 0,0
    };
    constexpr uint64 SetGuid = 0x010000000023ULL;
    constexpr uint64 StoredWeapon = 0x4000000000000057ULL;
    constexpr uint64 EquippedWeapon = 0x4000000000000066ULL;
    FWowPacketHandler Handler;
    Handler.HandlePacket(WowOpcode::SMSG_EQUIPMENT_SET_LIST, List);
    if (!TestEqual(TEXT("One saved row"), Handler.GetEquipmentSets().Num(), 1)) return false;
    const auto& Set = Handler.GetEquipmentSets()[0];
    TestTrue(TEXT("Wire index, full GUID, strings, ignored and empty slots survive"), Set.Index == 3
        && Set.Guid == SetGuid && Set.Name == TEXT("PvP") && Set.Icon == TEXT("ICON")
        && Set.Items[3] == 1 && Set.Items[4] == 0 && Set.Items[15] == StoredWeapon && Set.Items[16] == 0x56);

    const uint32 Revision = Handler.GetEquipmentSetRevision();
    for (int32 Cut = 0; Cut < List.Num(); ++Cut)
        Handler.HandlePacket(WowOpcode::SMSG_EQUIPMENT_SET_LIST, TArray<uint8>(List.GetData(), Cut));
    TArray<uint8> Trailing = List;
    Trailing.Add(0);
    Handler.HandlePacket(WowOpcode::SMSG_EQUIPMENT_SET_LIST, Trailing);
    TestEqual(TEXT("Partial or trailing data never replaces the list"), Handler.GetEquipmentSetRevision(), Revision);

    auto& Entity = Handler.EntityManager.PromoteToTyped(42, WowTypeMask::PLAYER);
    Handler.EntityManager.LocalPlayerGuid = 42;
    Entity.SetField(PlayerField::INV_SLOT_HEAD + 15 * 2, uint32(EquippedWeapon & 0xffffffffu));
    Entity.SetField(PlayerField::INV_SLOT_HEAD + 15 * 2 + 1, uint32(EquippedWeapon >> 32));
    Entity.SetField(PlayerField::INV_SLOT_HEAD + 24 * 2, uint32(StoredWeapon & 0xffffffffu));
    Entity.SetField(PlayerField::INV_SLOT_HEAD + 24 * 2 + 1, uint32(StoredWeapon >> 32));
    TArray<uint8> Out;
    uint32 Opcode = 0;
    Handler.OnSendPacket.BindLambda([&](uint32 Code, const TArray<uint8>& Payload) { Opcode = Code; Out = Payload; });

    FWowEquipmentSetWarnings Warnings;
    TestTrue(TEXT("Request a saved set with a missing off hand"), Handler.UseEquipmentSet(Set.Index, Warnings));
    TestEqual(TEXT("Equipment use opcode"), Opcode, uint32(WowOpcode::CMSG_EQUIPMENT_SET_USE));
    TestTrue(TEXT("Missing item is reported"), Warnings.bMissingItem);
    FPacketReader Use(Out);
    for (int32 Slot = 0; Slot < FWowEquipmentSet::SlotCount; ++Slot)
    {
        const uint64 Expected = Slot == 15 ? StoredWeapon : Slot == 3 || Slot == 16 ? 1 : 0;
        TestEqual(FString::Printf(TEXT("Requested slot %d GUID"), Slot), Use.ReadPackedGuid(), Expected);
        TestEqual(FString::Printf(TEXT("Requested slot %d source bag"), Slot), Use.ReadU8(), uint8(Slot == 15 ? 255 : 0));
        TestEqual(FString::Printf(TEXT("Requested slot %d source slot"), Slot), Use.ReadU8(), uint8(Slot == 15 ? 24 : 0));
    }
    TestEqual(TEXT("Use packet ends after the nineteenth slot"), Use.Remaining(), 0);
    TestFalse(TEXT("No second use while the reply is outstanding"), Handler.UseEquipmentSet(Set.Index, Warnings));
    Handler.HandlePacket(WowOpcode::SMSG_EQUIPMENT_SET_USE_RESULT, {4,0});
    TestTrue(TEXT("Malformed reply preserves pending swap"), Handler.HasPendingEquipmentSetSwap());
    Handler.HandlePacket(WowOpcode::SMSG_EQUIPMENT_SET_USE_RESULT, {4});
    TestTrue(TEXT("Full-bags failure is associated with the requested set"),
        !Handler.HasPendingEquipmentSetSwap() && Handler.GetEquipmentSetSwap().Result == 4 && Handler.GetEquipmentSetSwap().Name == TEXT("PvP"));

    TestTrue(TEXT("Save captures equipped and ignored slots"), Handler.SaveEquipmentSet(TEXT("Travel"), TEXT("NewIcon"), 1u << 3));
    TestEqual(TEXT("Save opcode"), Opcode, uint32(WowOpcode::CMSG_EQUIPMENT_SET_SAVE));
    FPacketReader Save(Out);
    TestTrue(TEXT("New preset uses GUID zero, lowest free index and C strings"),
        Save.ReadPackedGuid() == 0 && Save.ReadU32() == 0 && Save.ReadCString() == TEXT("Travel") && Save.ReadCString() == TEXT("NewIcon"));
    for (int32 Slot = 0; Slot < FWowEquipmentSet::SlotCount; ++Slot)
        TestEqual(FString::Printf(TEXT("Saved slot %d GUID"), Slot), Save.ReadPackedGuid(), Slot == 3 ? uint64(1) : Slot == 15 ? EquippedWeapon : 0);
    TestEqual(TEXT("Save packet has no position bytes"), Save.Remaining(), 0);
    TestFalse(TEXT("Pending create cannot overwrite itself"), Handler.SaveEquipmentSet(TEXT("Travel"), TEXT("Other"), 0, Handler.FindEquipmentSet(0)));
    Handler.HandlePacket(WowOpcode::SMSG_EQUIPMENT_SET_SAVED, {0,0,0,0, 0x81,0x34,0x12});
    constexpr uint64 AcknowledgedGuid = 0x1200000000000034ULL;
    TestTrue(TEXT("Acknowledgement fills the real GUID of the pending index"), Handler.FindEquipmentSet(0)
        && Handler.FindEquipmentSet(0)->Guid == AcknowledgedGuid);
    TestTrue(TEXT("An overwrite keeps the acknowledged GUID"), Handler.SaveEquipmentSet(TEXT("Travel"), TEXT("Other"), 0, Handler.FindEquipmentSet(0)));
    FPacketReader Overwrite(Out);
    TestEqual(TEXT("Overwrite encodes assigned GUID"), Overwrite.ReadPackedGuid(), AcknowledgedGuid);
    TestTrue(TEXT("Delete removes the requested row without disturbing other rows"), Handler.DeleteEquipmentSet(0)
        && !Handler.FindEquipmentSet(0) && Handler.GetEquipmentSets().Num() == 1);
    TestEqual(TEXT("Delete is just a packed GUID"), Out, TArray<uint8>({0x81,0x34,0x12}));
    TestEqual(TEXT("Delete opcode"), Opcode, uint32(WowOpcode::CMSG_DELETEEQUIPMENT_SET));
    Handler.ResetEquipmentSets();
    TestTrue(TEXT("Fresh character session requires a fresh authoritative list"), Handler.GetEquipmentSets().IsEmpty()
        && !Handler.HasEquipmentSetList() && Handler.GetEquipmentSetSwap().Name.IsEmpty());
    return true;
}
#endif
