#include "WowConnectionManager.h"
#include "Net/WowWorldSocket.h"
#include "WowInventoryFailure.h"

namespace
{
constexpr uint32 BindWhenEquipped = 2;
constexpr uint32 BindWhenUsed = 3;
constexpr uint32 SoulboundItem = 1u;

bool IsEquipmentPosition(uint8 Bag, uint8 Slot)
{
    // Bank bag sockets bind just like worn bag slots. Their contents do not.
    return Bag == 255 && (Slot < 23 || (Slot >= 67 && Slot <= 73));
}

TArray<uint8> EquipSlotPacket(uint64 Guid, uint8 Slot)
{
    TArray<uint8> Data;
    Data.Append(reinterpret_cast<const uint8*>(&Guid), sizeof(Guid));
    Data.Add(Slot);
    return Data;
}
}

bool UWowConnectionManager::AwaitItemBinding(FPendingItemBinding Request, uint64 BindingGuid, uint32 Bonding)
{
    if (!BindingGuid) return false;
    const auto* Item = PacketHandler.EntityManager.FindItem(BindingGuid);
    if (!Item) return true;
    if (Item->GetItemFlags() & SoulboundItem) return false;
    const auto* Template = PacketHandler.ItemTemplates.Find(Item->Entry);
    if (!Template)
    {
        RequestItemTemplate(Item->Entry);
        return true;
    }
    if (Template->Bonding != Bonding) return false;
    const auto* Player = PacketHandler.EntityManager.GetLocalPlayer();
    if (Player && Player->GetLevel() > 0 && uint32(Player->GetLevel()) < Template->RequiredLevel)
    {
        FWowInventoryFailure Failure;
        Failure.Result = FWowInventoryFailure::RequiredLevel;
        Failure.RequiredLevelOrCategory = Template->RequiredLevel;
        Failure.Item = BindingGuid;
        PacketHandler.OnInventoryFailure.Broadcast(Failure);
        return true;
    }
    if (PendingItemBinding || !OnItemBindPrompt.IsBound() || !Request.SourceGuid ||
        Request.SourceGuid != ResolveInventorySlotGuid(Request.SourceBag, Request.SourceSlot) ||
        IsItemInTrade(BindingGuid) || IsItemInOutgoingMail(BindingGuid)) return true;

    Request.PlayerGuid = PacketHandler.EntityManager.LocalPlayerGuid;
    Request.Index = NextItemBindingIndex++;
    PendingItemBinding = Request;
    const auto Prompt = Request.Operation == EItemBindingOperation::Use ? EWowItemBindPrompt::Use :
        Request.Operation == EItemBindingOperation::AutoEquip ? EWowItemBindPrompt::AutoEquip : EWowItemBindPrompt::Equip;
    if (Prompt != EWowItemBindPrompt::Use && !HasCursorPayload())
    {
        // Stock UIParent dismisses equip prompts on a cursor update without an item.
        if (const auto* Source = PacketHandler.EntityManager.FindItem(Request.SourceGuid))
            PickupBagItemCursor(Request.SourceBag, Request.SourceSlot, Source->Entry);
    }
    const auto* Held = GetCursorItem();
    const bool bCursorReady = Prompt == EWowItemBindPrompt::Use || (Held && Held->Guid == Request.SourceGuid);
    const bool bShown = bCursorReady && PendingItemBinding && PendingItemBinding->Index == Request.Index &&
        OnItemBindPrompt.IsBound() && OnItemBindPrompt.Execute(Prompt, Request.Index);
    if (!bShown && PendingItemBinding && PendingItemBinding->Index == Request.Index)
        FinishItemBinding(Request, false);
    return true;
}

bool UWowConnectionManager::SendAutoEquipItem(uint8 SourceBag, uint8 SourceSlot)
{
    if (!WorldSocket || State != EWowSessionState::WorldInGame) return false;
    FPendingItemBinding Request;
    Request.Operation = EItemBindingOperation::AutoEquip;
    Request.SourceBag = SourceBag;
    Request.SourceSlot = SourceSlot;
    Request.SourceGuid = ResolveInventorySlotGuid(SourceBag, SourceSlot);
    if (AwaitItemBinding(Request, Request.SourceGuid, BindWhenEquipped)) return false;
    SendRawPacket(WowOpcode::CMSG_AUTOEQUIP_ITEM, {SourceBag, SourceSlot});
    return true;
}

bool UWowConnectionManager::SendSwapItem(uint8 SourceBag, uint8 SourceSlot, uint8 DestinationBag, uint8 DestinationSlot)
{
    if (!WorldSocket || State != EWowSessionState::WorldInGame) return false;
    const bool bEquippingAtSource = IsEquipmentPosition(SourceBag, SourceSlot);
    const bool bEquippingAtDestination = IsEquipmentPosition(DestinationBag, DestinationSlot);
    if (bEquippingAtSource != bEquippingAtDestination)
    {
        FPendingItemBinding Request;
        Request.Operation = EItemBindingOperation::Swap;
        Request.SourceBag = SourceBag;
        Request.SourceSlot = SourceSlot;
        Request.DestinationBag = DestinationBag;
        Request.DestinationSlot = DestinationSlot;
        Request.SourceGuid = ResolveInventorySlotGuid(SourceBag, SourceSlot);
        Request.DestinationGuid = ResolveInventorySlotGuid(DestinationBag, DestinationSlot);
        const uint64 BindingGuid = bEquippingAtDestination ? Request.SourceGuid : Request.DestinationGuid;
        if (AwaitItemBinding(Request, BindingGuid, BindWhenEquipped)) return false;
    }
    SendRawPacket(WowOpcode::CMSG_SWAP_ITEM, {DestinationBag, DestinationSlot, SourceBag, SourceSlot});
    return true;
}

void UWowConnectionManager::SendAutoEquipItemToSlot(uint8 SourceBag, uint8 SourceSlot, uint64 ItemGuid, uint8 DestinationSlot)
{
    if (!WorldSocket || State != EWowSessionState::WorldInGame || !ItemGuid || DestinationSlot >= 19 ||
        ItemGuid != ResolveInventorySlotGuid(SourceBag, SourceSlot)) return;
    FPendingItemBinding Request;
    Request.Operation = EItemBindingOperation::EquipSlot;
    Request.SourceBag = SourceBag;
    Request.SourceSlot = SourceSlot;
    Request.SourceGuid = ItemGuid;
    Request.DestinationSlot = DestinationSlot;
    Request.DestinationGuid = ResolveInventorySlotGuid(255, DestinationSlot);
    if (AwaitItemBinding(Request, ItemGuid, BindWhenEquipped)) return;
    SendRawPacket(WowOpcode::CMSG_AUTOEQUIP_ITEM_SLOT, EquipSlotPacket(ItemGuid, DestinationSlot));
}

void UWowConnectionManager::SendResolvedItemUse(uint8 Bag, uint8 Slot, uint64 ItemGuid, uint32 SpellId,
    uint64 ExplicitTargetGuid, uint32 TargetMask, uint32 GlyphSocket)
{
    FPendingItemBinding Request;
    Request.SourceBag = Bag;
    Request.SourceSlot = Slot;
    Request.SourceGuid = ItemGuid;
    Request.SpellId = SpellId;
    Request.TargetGuid = ExplicitTargetGuid;
    Request.TargetMask = TargetMask;
    Request.GlyphSocket = GlyphSocket;
    if (PacketHandler.EntityManager.FindItem(ItemGuid) && AwaitItemBinding(Request, ItemGuid, BindWhenUsed)) return;
    WriteItemUse(Bag, Slot, ItemGuid, SpellId, ExplicitTargetGuid, TargetMask, GlyphSocket);
}

bool UWowConnectionManager::FinishItemEquipBinding(uint32 Index, bool bAccept)
{
    if (!PendingItemBinding || PendingItemBinding->Operation == EItemBindingOperation::Use || PendingItemBinding->Index != Index) return false;
    FinishItemBinding(PendingItemBinding.GetValue(), bAccept);
    return true;
}

void UWowConnectionManager::FinishItemUseBinding(bool bAccept, uint32 Index)
{
    if (PendingItemBinding && PendingItemBinding->Operation == EItemBindingOperation::Use &&
        (!Index || PendingItemBinding->Index == Index))
        FinishItemBinding(PendingItemBinding.GetValue(), bAccept);
}

void UWowConnectionManager::ClearPendingItemBinding()
{
    if (PendingItemBinding) FinishItemBinding(PendingItemBinding.GetValue(), false);
}

void UWowConnectionManager::FinishItemBinding(FPendingItemBinding Request, bool bAccept)
{
    PendingItemBinding.Reset();
    if (Request.Operation != EItemBindingOperation::Use)
    {
        const auto* Held = GetCursorItem();
        if (!Held || Held->Guid != Request.SourceGuid) return;
        ClearCursorPayload();
    }
    if (!bAccept || !WorldSocket || State != EWowSessionState::WorldInGame || !Request.PlayerGuid ||
        Request.PlayerGuid != PacketHandler.EntityManager.LocalPlayerGuid ||
        Request.SourceGuid != ResolveInventorySlotGuid(Request.SourceBag, Request.SourceSlot) ||
        IsItemInTrade(Request.SourceGuid) || IsItemInOutgoingMail(Request.SourceGuid)) return;
    if (Request.Operation == EItemBindingOperation::Swap || Request.Operation == EItemBindingOperation::EquipSlot)
    {
        if (Request.DestinationGuid != ResolveInventorySlotGuid(Request.DestinationBag, Request.DestinationSlot) ||
            IsItemInTrade(Request.DestinationGuid) || IsItemInOutgoingMail(Request.DestinationGuid)) return;
    }
    switch (Request.Operation)
    {
    case EItemBindingOperation::AutoEquip:
        SendRawPacket(WowOpcode::CMSG_AUTOEQUIP_ITEM, {Request.SourceBag, Request.SourceSlot});
        break;
    case EItemBindingOperation::Swap:
        SendRawPacket(WowOpcode::CMSG_SWAP_ITEM, {Request.DestinationBag, Request.DestinationSlot, Request.SourceBag, Request.SourceSlot});
        break;
    case EItemBindingOperation::EquipSlot:
        SendRawPacket(WowOpcode::CMSG_AUTOEQUIP_ITEM_SLOT, EquipSlotPacket(Request.SourceGuid, Request.DestinationSlot));
        break;
    case EItemBindingOperation::Use:
        if (const auto* Item = PacketHandler.EntityManager.FindItem(Request.SourceGuid); Item &&
            PacketHandler.GetActiveItemEquipCooldown(Item->Entry, Request.SpellId))
        {
            PacketHandler.OnItemUseNotReady.Broadcast();
            return;
        }
        WriteItemUse(Request.SourceBag, Request.SourceSlot, Request.SourceGuid, Request.SpellId,
            Request.TargetGuid, Request.TargetMask, Request.GlyphSocket);
        break;
    }
}
