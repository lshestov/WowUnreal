#include "WowSocketGems.h"

#include "Formats/Dbc/DbcStore.h"
#include "WowConnectionManager.h"
#include "WowOpcodes.h"

bool UWowConnectionManager::SubmitSocketGems(uint64 ItemGuid, const uint64 (&Gems)[3])
{
    if (GetState() != EWowSessionState::WorldInGame || IsItemInTrade(ItemGuid) || IsItemInOutgoingMail(ItemGuid)) return false;
    for (uint64 Gem : Gems)
        if (Gem && (IsItemInTrade(Gem) || IsItemInOutgoingMail(Gem))) return false;
    return PacketHandler.RequestSocketGems(ItemGuid, Gems);
}

bool FWowPacketHandler::IsSocketRequestPending(uint64 ItemGuid) const
{
    return ItemGuid && ItemGuid == PendingSocketItem && PendingSocketUntil > FPlatformTime::Seconds();
}

void FWowPacketHandler::ResetSocketGems()
{
    PendingSocketItem = 0;
    SocketResultItem = 0;
    ++SocketResultRevision;
}

bool FWowPacketHandler::RequestSocketGems(uint64 ItemGuid, const uint64 (&Gems)[3])
{
    if (!OnSendPacket.IsBound() || GetActiveMover() != EntityManager.LocalPlayerGuid || IsSocketRequestPending(PendingSocketItem)) return false;
    const auto* Item = EntityManager.FindItem(ItemGuid);
    const auto* Template = Item ? ItemTemplates.Find(Item->Entry) : nullptr;
    if (!Template || Item->IsWrapped() || !FindEquipmentSetItem(ItemGuid)) return false;

    bool bHasGem = false;
    for (int32 Index = 0; Index < WowSockets::GemSlots; ++Index)
    {
        const uint64 GemGuid = Gems[Index];
        if (!GemGuid) continue;
        for (int32 Earlier = 0; Earlier < Index; ++Earlier)
            if (Gems[Earlier] == GemGuid) return false;
        const auto* Gem = EntityManager.FindItem(GemGuid);
        const auto* GemTemplate = Gem ? ItemTemplates.Find(Gem->Entry) : nullptr;
        const auto* Properties = GemTemplate ? FDbcStore::Get().ItemUi().Gem(GemTemplate->GemProperties) : nullptr;
        if (GemGuid == ItemGuid || !Properties || !Properties->Enchant || Gem->IsWrapped() || Gem->GetStackCount() < 1 ||
            !FindEquipmentSetItem(GemGuid) || !WowSockets::CanPlace(WowSockets::Color(*Template, *Item, Index), Properties->Color)) return false;
        bHasGem = true;
    }
    if (!bHasGem) return false;

    TArray<uint8> Body;
    Body.Reserve(32);
    for (const uint64 Guid : {ItemGuid, Gems[0], Gems[1], Gems[2]})
        for (int32 Byte = 0; Byte < 8; ++Byte) Body.Add(uint8(Guid >> (8 * Byte)));
    PendingSocketItem = ItemGuid;
    PendingSocketUntil = FPlatformTime::Seconds() + 8.;
    OnSendPacket.Execute(WowOpcode::CMSG_SOCKET_GEMS, Body);
    return true;
}

void FWowPacketHandler::HandleSocketGemsResult(FPacketReader& R)
{
    if (R.Remaining() != 24) return;
    const uint64 ItemGuid = R.ReadU64();
    auto* Item = EntityManager.FindItem(ItemGuid);
    if (!Item || !EntityManager.LocalPlayerGuid ||
        (Item->GetOwnerGuid() != EntityManager.LocalPlayerGuid && !FindEquipmentSetItem(ItemGuid))) return;

    for (int32 Slot = WowSockets::FirstGemEnchant; Slot <= WowSockets::BonusEnchant; ++Slot)
    {
        const uint16 Field = ItemField::ENCHANTMENT_1_1 + Slot * 3;
        const uint32 Enchant = R.ReadU32();
        if (Enchant == Item->GetEnchantmentId(Slot)) continue;
        Item->SetField(Field, Enchant);
        Item->SetField(Field + 1, 0);
        Item->SetField(Field + 2, 0);
    }
    if (PendingSocketItem == ItemGuid) PendingSocketItem = 0;
    SocketResultItem = ItemGuid;
    ++SocketResultRevision;
    OnPlayerInventoryUpdate.Broadcast();
}
