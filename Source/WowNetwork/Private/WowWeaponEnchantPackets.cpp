#include "WowPacketHandler.h"
#include "WowOpcodes.h"

void FWowPacketHandler::HandleItemEnchantTimeUpdate(FPacketReader& Reader)
{
    if (Reader.Remaining() != 24) return;
    const uint64 ItemGuid = Reader.ReadU64();
    const uint32 Slot = Reader.ReadU32();
    const uint32 Seconds = Reader.ReadU32();
    const uint64 PlayerGuid = Reader.ReadU64();
    if (!ItemGuid || !PlayerGuid || PlayerGuid != EntityManager.LocalPlayerGuid
        || Slot >= ItemField::ENCHANTMENT_SLOT_COUNT) return;

    EntityManager.UpdateItemEnchantTime(ItemGuid, static_cast<int32>(Slot), Seconds);
}

bool FWowPacketHandler::CancelTempEnchantment(uint32 EquipmentSlot)
{
    if (EquipmentSlot != PlayerField::EQUIPMENT_SLOT_MAINHAND && EquipmentSlot != PlayerField::EQUIPMENT_SLOT_OFFHAND)
        return false;
    const auto* Player = EntityManager.GetLocalPlayer();
    const auto* Item = Player ? EntityManager.FindItem(Player->GetEquipmentItemGuid(static_cast<uint8>(EquipmentSlot))) : nullptr;
    if (!Item || !Item->GetEnchantmentId(ItemField::TEMP_ENCHANTMENT_SLOT)) return false;

    const TArray<uint8> Payload{static_cast<uint8>(EquipmentSlot), 0, 0, 0};
    return OnSendPacket.ExecuteIfBound(WowOpcode::CMSG_CANCEL_TEMP_ENCHANTMENT, Payload);
}
