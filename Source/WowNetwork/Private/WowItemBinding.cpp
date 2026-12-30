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

UWowConnectionManager::UWowConnectionManager()
{
    OnCursorChanged.AddWeakLambda(this, [this]
    {
        CancelDeferredEquipment();
        if (PendingItemBinding && PendingItemBinding->bDeferredEquipment)
        {
            const auto* Held = GetCursorItem();
            const auto& Request = PendingItemBinding.GetValue();
            if (!Held || Held->Guid != Request.SourceGuid || CursorPayload.SourceBag != Request.SourceBag ||
                CursorPayload.SourceSlot != Request.SourceSlot || CursorPayload.SplitCount)
                PendingItemBinding.Reset();
        }
    });
    PacketHandler.OnPlayerInventoryUpdate.AddUObject(this, &UWowConnectionManager::ResumeEquipmentAfterInventoryUpdate);
    PacketHandler.OnItemTemplateReceived.AddWeakLambda(this, [this](uint32 Entry)
    {
        if (DeferredEquipment && DeferredEquipment->Entry == Entry && PacketHandler.MissingItemTemplates.Contains(Entry))
            CancelDeferredEquipment();
    });
    PacketHandler.OnMapTransfer.AddWeakLambda(this, [this](uint32, float, float, float, float, uint32)
    {
        ClearPendingItemBinding();
        LastResumedEquipment.Reset();
    });
}

bool UWowConnectionManager::CancelDeferredEquipment()
{
    const bool bCanceled = DeferredEquipment && FPlatformTime::Seconds() <= DeferredEquipment->Deadline;
    DeferredEquipment.Reset();
    return bCanceled;
}

uint64 UWowConnectionManager::EquipmentSlotContainer(uint8 Bag, uint8 Slot) const
{
    const auto* Player = PacketHandler.EntityManager.GetLocalPlayer();
    if (!Player) return 0;
    const bool bBank = (Bag == 255 && Slot >= 39 && Slot < 74) || (Bag >= 67 && Bag <= 73);
    if (bBank && !PacketHandler.CurrentBankerGuid) return 0;
    if (Bag == 255 && Slot < 74) return Player->Guid;
    const uint64 Guid = Bag >= 19 && Bag <= 22 ? Player->GetBagGuid(Bag - 18) :
        Bag >= 67 && Bag <= 73 ? Player->GetBankBagGuid(Bag - 67) : 0;
    const auto* Container = PacketHandler.EntityManager.FindContainer(Guid);
    return Container && Slot < Container->GetNumSlots() ? Guid : 0;
}

bool UWowConnectionManager::EquipmentSlotsMatch(const FPendingItemBinding& Request) const
{
    if (PacketHandler.CurrentBankerGuid != Request.EquipmentBanker || !Request.EquipmentSourceContainer ||
        Request.EquipmentSourceContainer != EquipmentSlotContainer(Request.SourceBag, Request.SourceSlot) ||
        Request.SourceGuid != ResolveInventorySlotGuid(Request.SourceBag, Request.SourceSlot)) return false;
    return Request.Operation == EItemBindingOperation::AutoEquip ||
        (Request.EquipmentDestinationContainer &&
        Request.EquipmentDestinationContainer == EquipmentSlotContainer(Request.DestinationBag, Request.DestinationSlot) &&
        Request.DestinationGuid == ResolveInventorySlotGuid(Request.DestinationBag, Request.DestinationSlot));
}

bool UWowConnectionManager::CanResumeEquipment(const FEquipmentTemplateWait& Wait) const
{
    const auto& Request = Wait.Request;
    const auto& H = PacketHandler;
    if (!WorldSocket || State != EWowSessionState::WorldInGame || PendingItemBinding ||
        FPlatformTime::Seconds() > Wait.Deadline || Request.PlayerGuid != H.EntityManager.LocalPlayerGuid ||
        H.GetActiveMover() != Request.PlayerGuid ||
        IsRepairMode() || HasPendingItemSpell() || HasPendingWorldItemSpell() || HasPendingGlyph() ||
        HasPendingGroundSpell() || HasPendingFriendlySpell()) return false;
    if (Wait.bFromBagClick && (H.CurrentTrade.bTradeOpen || H.Merchant.Open || H.GuildBankOpen ||
        (H.CurrentMailboxGuid && H.MailComposer.Showing))) return false;
    if (!EquipmentSlotsMatch(Request)) return false;
    const auto* Source = H.EntityManager.FindItem(Request.SourceGuid);
    const auto* BindingItem = H.EntityManager.FindItem(Wait.BindingGuid);
    if (!Source || !BindingItem || Source->GetStackCount() <= 0 || BindingItem->GetStackCount() <= 0 ||
        BindingItem->Entry != Wait.Entry ||
        (Source->GetOwnerGuid() && Source->GetOwnerGuid() != Request.PlayerGuid) ||
        (BindingItem->GetOwnerGuid() && BindingItem->GetOwnerGuid() != Request.PlayerGuid)) return false;
    for (const uint64 Guid : {Request.SourceGuid, Request.DestinationGuid})
        if (Guid && (IsItemInTrade(Guid) || IsItemInOutgoingMail(Guid) || H.IsSocketRequestPending(Guid))) return false;

    if (!Wait.bHadCursor) return CursorPayload.Type == ECursorPayloadType::None;
    const auto* Held = GetCursorItem();
    return Held && Held->Guid == Request.SourceGuid && CursorPayload.SourceBag == Request.SourceBag &&
        CursorPayload.SourceSlot == Request.SourceSlot && !CursorPayload.SplitCount;
}

void UWowConnectionManager::ResumeEquipmentAfterInventoryUpdate()
{
    if (PendingItemBinding && PendingItemBinding->bDeferredEquipment && !EquipmentSlotsMatch(PendingItemBinding.GetValue()))
        PendingItemBinding.Reset();
    if (LastResumedEquipment && !EquipmentSlotsMatch(LastResumedEquipment.GetValue()))
        LastResumedEquipment.Reset();

    if (!DeferredEquipment) return;
    const FEquipmentTemplateWait Wait = DeferredEquipment.GetValue();
    if (!CanResumeEquipment(Wait))
    {
        CancelDeferredEquipment();
        return;
    }
    if (!PacketHandler.ItemTemplates.Contains(Wait.Entry)) return;
    CancelDeferredEquipment();
    if (TryEquipmentAction(Wait.Request, Wait.BindingGuid, Wait.bFromBagClick) && Wait.bHadCursor)
        ClearCursorPayload();
}

bool UWowConnectionManager::TryEquipmentAction(FPendingItemBinding Request, uint64 BindingGuid, bool bFromBagClick)
{
    if (bFinishingDeferredEquipment) return false;

    const double Now = FPlatformTime::Seconds();
    if (LastResumedEquipment && Now < LastResumedEquipmentUntil &&
        LastResumedEquipment->PlayerGuid == PacketHandler.EntityManager.LocalPlayerGuid &&
        LastResumedEquipment->IsSameEquipmentAction(Request)) return false;

    if (DeferredEquipment)
    {
        if (DeferredEquipment->Request.IsSameEquipmentAction(Request) && CanResumeEquipment(*DeferredEquipment))
            return false;
        CancelDeferredEquipment();
    }

    const auto* Item = PacketHandler.EntityManager.FindItem(BindingGuid);
    const auto* Template = Item ? PacketHandler.ItemTemplates.Find(Item->Entry) : nullptr;
    if (Item && !Template && (bFromBagClick || !(Item->GetItemFlags() & SoulboundItem)))
    {
        if (PacketHandler.MissingItemTemplates.Contains(Item->Entry)) return false;

        FEquipmentTemplateWait Wait;
        Request.PlayerGuid = PacketHandler.EntityManager.LocalPlayerGuid;
        Request.bDeferredEquipment = true;
        Request.EquipmentSourceContainer = EquipmentSlotContainer(Request.SourceBag, Request.SourceSlot);
        Request.EquipmentDestinationContainer = EquipmentSlotContainer(Request.DestinationBag, Request.DestinationSlot);
        Request.EquipmentBanker = PacketHandler.CurrentBankerGuid;
        Wait.Request = Request;
        Wait.BindingGuid = BindingGuid;
        Wait.Entry = Item->Entry;
        Wait.Deadline = Now + 10.0;
        Wait.bFromBagClick = bFromBagClick;
        Wait.bHadCursor = CursorPayload.Type != ECursorPayloadType::None;
        if (CanResumeEquipment(Wait)) DeferredEquipment = Wait;
        RequestItemTemplate(Item->Entry);
        return false;
    }
    if (bFromBagClick)
    {
        // A right click without metadata may have been for a consumable, quest item or book.
        // Only resume the stock inventory branch that equips an actual gear item.
        constexpr uint32 PetitionFlag = 0x00002000u;
        if (!Template || !Template->InventoryType || Template->StartQuest || Template->PageText ||
            Template->Class == 6 || (Template->Flags & PetitionFlag) || Item->IsWrapped() || Item->HasLetterText())
            return false;
    }
    if (AwaitItemBinding(Request, BindingGuid, BindWhenEquipped)) return false;
    WriteEquipmentAction(Request);
    return true;
}

void UWowConnectionManager::WriteEquipmentAction(const FPendingItemBinding& Request)
{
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
        return;
    }
    if (Request.bDeferredEquipment)
    {
        LastResumedEquipment = Request;
        // Suppress extra clicks against the same snapshot while the world applies the move.
        LastResumedEquipmentUntil = FPlatformTime::Seconds() + 2.0;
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
    return TryEquipmentAction(Request, Request.SourceGuid);
}

void UWowConnectionManager::AwaitBagEquipTemplate(uint8 SourceBag, uint8 SourceSlot, uint64 ItemGuid)
{
    if (!WorldSocket || State != EWowSessionState::WorldInGame ||
        !ItemGuid || ItemGuid != ResolveInventorySlotGuid(SourceBag, SourceSlot)) return;
    FPendingItemBinding Request;
    Request.Operation = EItemBindingOperation::AutoEquip;
    Request.SourceBag = SourceBag;
    Request.SourceSlot = SourceSlot;
    Request.SourceGuid = ItemGuid;
    TryEquipmentAction(Request, ItemGuid, true);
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
        return TryEquipmentAction(Request, BindingGuid);
    }
    CancelDeferredEquipment();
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
    TryEquipmentAction(Request, ItemGuid);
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
    CancelDeferredEquipment();
    if (PendingItemBinding) FinishItemBinding(PendingItemBinding.GetValue(), false);
}

void UWowConnectionManager::FinishItemBinding(FPendingItemBinding Request, bool bAccept)
{
    // Clearing the cursor publishes a synchronous event before an accepted action is sent.
    const TGuardValue<bool> Guard(bFinishingDeferredEquipment, bFinishingDeferredEquipment || Request.bDeferredEquipment);
    PendingItemBinding.Reset();
    if (Request.Operation != EItemBindingOperation::Use)
    {
        const auto* Held = GetCursorItem();
        if (!Held || Held->Guid != Request.SourceGuid) return;
        if (Request.bDeferredEquipment &&
            (CursorPayload.SourceBag != Request.SourceBag || CursorPayload.SourceSlot != Request.SourceSlot ||
            CursorPayload.SplitCount)) return;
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
    if (Request.Operation != EItemBindingOperation::Use)
    {
        if (Request.bDeferredEquipment &&
            (PacketHandler.GetActiveMover() != Request.PlayerGuid || !EquipmentSlotsMatch(Request) ||
            PacketHandler.IsSocketRequestPending(Request.SourceGuid) ||
            (Request.DestinationGuid && PacketHandler.IsSocketRequestPending(Request.DestinationGuid)))) return;
        WriteEquipmentAction(Request);
        return;
    }
    if (const auto* Item = PacketHandler.EntityManager.FindItem(Request.SourceGuid); Item &&
        PacketHandler.GetActiveItemEquipCooldown(Item->Entry, Request.SpellId))
    {
        PacketHandler.OnItemUseNotReady.Broadcast();
        return;
    }
    WriteItemUse(Request.SourceBag, Request.SourceSlot, Request.SourceGuid, Request.SpellId,
        Request.TargetGuid, Request.TargetMask, Request.GlyphSocket);
}
