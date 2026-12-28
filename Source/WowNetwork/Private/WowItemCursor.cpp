#include "WowConnectionManager.h"
#include "Net/WowWorldSocket.h"

uint32 UWowConnectionManager::GetCursorItemCount() const
{
    const auto* Item=GetCursorItem(); return Item?(CursorPayload.SplitCount?CursorPayload.SplitCount:uint32(FMath::Max(1,Item->GetStackCount()))):0;
}
#include "WowUpdateFields.h"

uint64 UWowConnectionManager::ResolveInventorySlotGuid(uint8 Bag, uint8 Slot) const
{
    if(((Bag==255 && Slot>=39 && Slot<74) || (Bag>=67 && Bag<=73)) && !PacketHandler.CurrentBankerGuid) return 0;
    const auto& Entities=PacketHandler.EntityManager; const auto* Player=Entities.GetLocalPlayer(); if(!Player) return 0;
    uint64 Guid=0;
    if(Bag==255 && Slot<74) Guid=Player->GetField64(PlayerField::INV_SLOT_HEAD+uint16(Slot)*2);
    else if (Bag == 255 && Slot >= PlayerField::KEYRING_FIRST_SLOT
        && Slot < PlayerField::KEYRING_FIRST_SLOT + PlayerField::KEYRING_SLOT_COUNT)
        Guid = Player->GetKeyringItemGuid(Slot - PlayerField::KEYRING_FIRST_SLOT);
    else
    {
        const uint64 ContainerGuid=Bag>=19 && Bag<=22?Player->GetBagGuid(Bag-18):Bag>=67 && Bag<=73?Player->GetBankBagGuid(Bag-67):0;
        if(const auto* Container=Entities.FindContainer(ContainerGuid); Container && Slot<Container->GetNumSlots()) Guid=Container->GetItemGuidAtSlot(Slot);
    }
    return Guid;
}

const FWowItemEntity* UWowConnectionManager::ResolveCursorSource(uint8 Bag, uint8 Slot) const
{
    return PacketHandler.EntityManager.FindItem(ResolveInventorySlotGuid(Bag, Slot));
}

const FWowItemEntity* UWowConnectionManager::GetCursorItem() const
{
    if(CursorPayload.Type!=ECursorPayloadType::Item || !CursorPayload.SourceItemGuid) return nullptr;
    const auto* Item=ResolveCursorSource(CursorPayload.SourceBag,CursorPayload.SourceSlot);
    return Item && Item->Guid==CursorPayload.SourceItemGuid && Item->Entry==uint32(CursorPayload.PrimaryId)
        && Item->GetStackCount()>0 && (!CursorPayload.SplitCount || CursorPayload.SplitCount<uint32(Item->GetStackCount()))?Item:nullptr;
}

bool UWowConnectionManager::IsCursorItemDestroyProtected() const
{
    const auto* Item = GetCursorItem();
    const auto* Template = Item ? PacketHandler.ItemTemplates.Find(Item->Entry) : nullptr;
    return Template && (Template->Flags & FWowItemTemplate::NoUserDestroyFlag);
}

void UWowConnectionManager::RefreshItemCursor()
{
    if(CursorPayload.Type==ECursorPayloadType::Item && !GetCursorItem()) ClearCursorPayload();
    if(CursorPayload.Type==ECursorPayloadType::Merchant && !HasCursorMerchantPayload()) ClearCursorPayload();
    if (PendingItemSpell.bWorldObject && !HasPendingWorldItemSpell()) CancelItemSpell();
}

void UWowConnectionManager::SendOpenItem(uint8 Bag, uint8 Slot, uint64 ItemGuid)
{
    const auto* Item = ResolveCursorSource(Bag, Slot);
    if (!WorldSocket.IsValid() || State != EWowSessionState::WorldInGame || !Item || Item->Guid != ItemGuid ||
        Item->IsContainer() || Item->GetStackCount() <= 0 || IsItemInOutgoingMail(ItemGuid) || IsItemInTrade(ItemGuid) ||
        PacketHandler.GetActiveMover() != PacketHandler.EntityManager.LocalPlayerGuid) return;

    const bool bGift = Item->IsWrapped();
    const auto* Template = PacketHandler.ItemTemplates.Find(Item->Entry);
    if (!bGift)
    {
        if (!Template || !(Template->Flags & FWowItemTemplate::HasLootFlag) || PacketHandler.PendingLootGuid == ItemGuid) return;
        const uint64 Previous = PacketHandler.PendingLootGuid ? PacketHandler.PendingLootGuid :
            PacketHandler.Loot.Open ? PacketHandler.Loot.Guid : 0;
        if (Previous) SendLootRelease(Previous);
        PacketHandler.PendingLootGuid = ItemGuid;
        PacketHandler.MasterLootGuid = 0;
        PacketHandler.MasterLootCandidates.Reset();
        ++PacketHandler.MasterLootRevision;
    }

    if (HasCursorPayload()) ClearCursorPayload();
    WorldSocket->SendPacket(WowOpcode::CMSG_OPEN_ITEM, {Bag, Slot});
}
