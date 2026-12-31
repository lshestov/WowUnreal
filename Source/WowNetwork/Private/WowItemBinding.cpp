#include "WowConnectionManager.h"
#include "Net/WowWorldSocket.h"
#include "WowInventoryFailure.h"
#include "Formats/Dbc/DbcStore.h"

namespace
{
constexpr uint32 BindWhenEquipped = 2;
constexpr uint32 BindWhenUsed = 3;
constexpr uint32 SoulboundItem = 1u;
constexpr uint32 UnitInCombat = 0x00080000u;
constexpr uint32 PotionSubclass = 1;
constexpr uint32 FoodSubclass = 5;
constexpr uint32 CasterTarget = 1;

bool IsOrdinarySelfConsumable(const FWowItemTemplate& Item)
{
    if (Item.Class != 0 || (Item.Subclass != PotionSubclass && Item.Subclass != FoodSubclass) ||
        Item.InventoryType || (Item.Flags & FWowItemTemplate::HasLootFlag) || !Item.UseSpellId) return false;
    const auto* Spell = FDbcStore::Get().Spells().GetById(Item.UseSpellId);
    if (!Spell || Spell->Targets) return false;
    bool bHasEffect = false;
    for (int32 Index = 0; Index < UE_ARRAY_COUNT(Spell->Effect); ++Index)
    {
        if (!Spell->Effect[Index]) continue;
        if (Spell->EffectImplicitTargetA[Index] != CasterTarget || Spell->EffectImplicitTargetB[Index] ||
            Spell->Effect[Index] == 74) return false; // Glyphs require a new, interactive target.
        bHasEffect = true;
    }
    return bHasEffect;
}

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
        CancelDeferredItemAction();
        if (PendingItemBinding && PendingItemBinding->bDeferredItemAction)
        {
            const auto* Held = GetCursorItem();
            const auto& Request = PendingItemBinding.GetValue();
            if (!Held || Held->Guid != Request.SourceGuid || CursorPayload.SourceBag != Request.SourceBag ||
                CursorPayload.SourceSlot != Request.SourceSlot || CursorPayload.SplitCount)
                PendingItemBinding.Reset();
        }
    });
    PacketHandler.OnPlayerInventoryUpdate.AddUObject(this, &UWowConnectionManager::ResumeItemActionAfterInventoryUpdate);
    PacketHandler.OnActionButtonsUpdated.AddUObject(this, &UWowConnectionManager::InvalidateDeferredItemContext);
    PacketHandler.OnKnownSpellRemoved.AddWeakLambda(this, [this](uint32 SpellId)
    {
        if (PendingItemSpell.Spell == SpellId) InvalidateUnknownItemSpell();
    });
    PacketHandler.OnInitialSpells.AddWeakLambda(this, [this](const TArray<uint32>&)
    {
        InvalidateUnknownItemSpell();
    });
    PacketHandler.EntityManager.OnEntityUpdated.AddWeakLambda(this, [this](const FWowEntity& Entity)
    {
        if ((DeferredItemAction || PendingItemBinding) && Entity.Guid == PacketHandler.EntityManager.LocalPlayerGuid)
            InvalidateDeferredItemContext();
    });
    PacketHandler.OnItemTemplateReceived.AddWeakLambda(this, [this](uint32 Entry)
    {
        if (DeferredItemAction && DeferredItemAction->Entry == Entry && PacketHandler.MissingItemTemplates.Contains(Entry))
            CancelDeferredItemAction();
    });
    PacketHandler.OnMapTransfer.AddWeakLambda(this, [this](uint32, float, float, float, float, uint32)
    {
        ClearPendingItemBinding();
        LastResumedItemAction.Reset();
    });
}

bool UWowConnectionManager::CancelDeferredItemAction()
{
    const bool bCanceled = DeferredItemAction && FPlatformTime::Seconds() <= DeferredItemAction->Deadline;
    DeferredItemAction.Reset();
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

bool UWowConnectionManager::ItemSlotsMatch(const FPendingItemBinding& Request) const
{
    if (PacketHandler.CurrentBankerGuid != Request.EquipmentBanker || !Request.EquipmentSourceContainer ||
        Request.EquipmentSourceContainer != EquipmentSlotContainer(Request.SourceBag, Request.SourceSlot) ||
        Request.SourceGuid != ResolveInventorySlotGuid(Request.SourceBag, Request.SourceSlot)) return false;
    return Request.Operation == EItemBindingOperation::AutoEquip || Request.Operation == EItemBindingOperation::Use ||
        (Request.EquipmentDestinationContainer &&
        Request.EquipmentDestinationContainer == EquipmentSlotContainer(Request.DestinationBag, Request.DestinationSlot) &&
        Request.DestinationGuid == ResolveInventorySlotGuid(Request.DestinationBag, Request.DestinationSlot));
}

bool UWowConnectionManager::ItemActionContextMatches(const FPendingItemBinding& Request) const
{
    if (Request.TemplateAction != EItemTemplateAction::Equipment)
    {
        const auto* Player = PacketHandler.EntityManager.GetLocalPlayer();
        const bool bInCombat = Player && (Player->GetField(UnitField::FLAGS) & UnitInCombat);
        if (!Player || Request.SelectedTarget != uint64(GetTargetGuid()) || Request.bInCombat != bInCombat ||
            PacketHandler.CurrentTrade.bTradeOpen || PacketHandler.Merchant.Open || PacketHandler.GuildBankOpen ||
            (PacketHandler.CurrentMailboxGuid && PacketHandler.MailComposer.Showing)) return false;
    }
    const auto& Button = Request.ActionButton;
    return Button.Slot == INDEX_NONE || (!PacketHandler.bActionButtonsPending &&
        !PacketHandler.HasControlledVehicleActionBar() && GetActionSlotData(Button.Slot) == Button.Packed &&
        GetVisibleActionSlot(0) == Button.VisibleBase);
}

void UWowConnectionManager::InvalidateDeferredItemContext()
{
    if (DeferredItemAction && !ItemActionContextMatches(DeferredItemAction->Request))
        CancelDeferredItemAction();
    if (PendingItemBinding && PendingItemBinding->bDeferredItemAction &&
        !ItemActionContextMatches(PendingItemBinding.GetValue()))
        ClearPendingItemBinding();
}

void UWowConnectionManager::InvalidateDeferredMacroItem()
{
    constexpr uint32 MacroActionType = 0x40;
    if (DeferredItemAction && (DeferredItemAction->Request.ActionButton.Packed >> 24) == MacroActionType)
        CancelDeferredItemAction();
    if (PendingItemBinding && PendingItemBinding->bDeferredItemAction &&
        (PendingItemBinding->ActionButton.Packed >> 24) == MacroActionType)
        ClearPendingItemBinding();
}

bool UWowConnectionManager::CanResumeItemAction(const FItemTemplateWait& Wait) const
{
    const auto& Request = Wait.Request;
    const auto& H = PacketHandler;
    if (!WorldSocket || State != EWowSessionState::WorldInGame || PendingItemBinding ||
        FPlatformTime::Seconds() > Wait.Deadline || Request.PlayerGuid != H.EntityManager.LocalPlayerGuid ||
        H.GetActiveMover() != Request.PlayerGuid ||
        IsRepairMode() || HasPendingItemSpell() || HasPendingWorldItemSpell() || HasPendingGlyph() ||
        HasPendingGroundSpell() || HasPendingFriendlySpell()) return false;
    if (!ItemSlotsMatch(Request) || !ItemActionContextMatches(Request)) return false;
    const auto* Source = H.EntityManager.FindItem(Request.SourceGuid);
    const auto* BindingItem = H.EntityManager.FindItem(Wait.BindingGuid);
    if (!Source || !BindingItem || Source->GetStackCount() <= 0 || Source->GetStackCount() != Request.SourceCount ||
        BindingItem->GetStackCount() <= 0 ||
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

void UWowConnectionManager::ResumeItemActionAfterInventoryUpdate()
{
    InvalidateDeferredItemContext();
    if (PendingItemBinding && PendingItemBinding->bDeferredItemAction)
    {
        const auto& Request = PendingItemBinding.GetValue();
        const auto* Source = PacketHandler.EntityManager.FindItem(Request.SourceGuid);
        if (!Source || Source->GetStackCount() != Request.SourceCount || !ItemSlotsMatch(Request))
            PendingItemBinding.Reset();
    }
    if (LastResumedItemAction)
    {
        const auto& Request = LastResumedItemAction.GetValue();
        const auto* Source = PacketHandler.EntityManager.FindItem(Request.SourceGuid);
        if (!Source || Source->GetStackCount() != Request.SourceCount || !ItemSlotsMatch(Request))
            LastResumedItemAction.Reset();
    }

    if (!DeferredItemAction) return;
    const FItemTemplateWait Wait = DeferredItemAction.GetValue();
    if (!CanResumeItemAction(Wait))
    {
        CancelDeferredItemAction();
        return;
    }
    if (!PacketHandler.ItemTemplates.Contains(Wait.Entry)) return;
    CancelDeferredItemAction();
    if (TryItemAction(Wait.Request, Wait.BindingGuid) && Wait.bHadCursor)
        ClearCursorPayload();
}

bool UWowConnectionManager::TryItemAction(FPendingItemBinding Request, uint64 BindingGuid)
{
    if (bFinishingDeferredItemAction || IsRepeatedDeferredItemAction(Request)) return false;
    if (DeferredItemAction)
    {
        const auto& Previous = DeferredItemAction->Request;
        if (Previous.IsSameItemAction(Request) && Previous.TemplateAction == Request.TemplateAction &&
            Previous.ActionButton.Slot == Request.ActionButton.Slot && Previous.TargetGuid == Request.TargetGuid &&
            CanResumeItemAction(*DeferredItemAction)) return false;
        CancelDeferredItemAction();
    }

    const auto* Item = PacketHandler.EntityManager.FindItem(BindingGuid);
    const auto* Template = Item ? PacketHandler.ItemTemplates.Find(Item->Entry) : nullptr;
    if (Item && !Template && (Request.TemplateAction != EItemTemplateAction::Equipment || !(Item->GetItemFlags() & SoulboundItem)))
    {
        if (PacketHandler.MissingItemTemplates.Contains(Item->Entry)) return false;
        FItemTemplateWait Wait;
        Request.PlayerGuid = PacketHandler.EntityManager.LocalPlayerGuid;
        Request.bDeferredItemAction = true;
        Request.EquipmentSourceContainer = EquipmentSlotContainer(Request.SourceBag, Request.SourceSlot);
        Request.EquipmentDestinationContainer = EquipmentSlotContainer(Request.DestinationBag, Request.DestinationSlot);
        Request.EquipmentBanker = PacketHandler.CurrentBankerGuid;
        Request.SelectedTarget = uint64(GetTargetGuid());
        const auto* Player = PacketHandler.EntityManager.GetLocalPlayer();
        Request.bInCombat = Player && (Player->GetField(UnitField::FLAGS) & UnitInCombat);
        const auto* Source = PacketHandler.EntityManager.FindItem(Request.SourceGuid);
        Request.SourceCount = Source ? Source->GetStackCount() : 0;
        Wait.Request = Request;
        Wait.BindingGuid = BindingGuid;
        Wait.Entry = Item->Entry;
        Wait.Deadline = FPlatformTime::Seconds() + 10.0;
        Wait.bHadCursor = CursorPayload.Type != ECursorPayloadType::None;
        if (CanResumeItemAction(Wait)) DeferredItemAction = Wait;
        RequestItemTemplate(Item->Entry);
        return false;
    }

    if (Request.TemplateAction != EItemTemplateAction::Equipment)
    {
        if (!Template) return false;
        if (Request.bDeferredItemAction && Request.Operation == EItemBindingOperation::AutoEquip &&
            IsEquipmentPosition(Request.SourceBag, Request.SourceSlot)) return false;
        constexpr uint32 PetitionFlag = 0x00002000u;
        const bool bEquipCommand = Request.TemplateAction == EItemTemplateAction::EquipCommand;
        if (bEquipCommand)
        {
            if (!Template->InventoryType) return false;
        }
        else
        {
            if (Template->StartQuest || Template->PageText || Template->Class == 6 ||
                (Template->Flags & PetitionFlag) || Item->IsWrapped() || Item->HasLetterText()) return false;
            const bool bEquipment = Template->InventoryType &&
                (Request.TemplateAction == EItemTemplateAction::BagClick || !Template->UseSpellId);
            if (!bEquipment)
            {
                if (!Request.bDeferredItemAction || CursorPayload.Type != ECursorPayloadType::None ||
                    (Request.TargetGuid && Request.TargetGuid != Request.PlayerGuid) ||
                    !IsOrdinarySelfConsumable(*Template) ||
                    (Template->Subclass == FoodSubclass && Request.bInCombat)) return false;
                if (PacketHandler.GetActiveItemCooldown(Item->Entry))
                {
                    PacketHandler.OnItemUseNotReady.Broadcast();
                    return false;
                }
                Request.Operation = EItemBindingOperation::Use;
                if (IsRepeatedDeferredItemAction(Request)) return false;
                Request.SpellId = Template->UseSpellId;
                Request.TargetMask = Request.TargetGuid ? 2 : 0;
                return TryResolvedItemUse(Request);
            }
        }
    }
    if (AwaitItemBinding(Request, BindingGuid, BindWhenEquipped)) return false;
    WriteEquipmentAction(Request);
    return true;
}

bool UWowConnectionManager::IsRepeatedDeferredItemAction(const FPendingItemBinding& Request) const
{
    if (!LastResumedItemAction || FPlatformTime::Seconds() >= LastResumedItemActionUntil ||
        LastResumedItemAction->PlayerGuid != PacketHandler.EntityManager.LocalPlayerGuid ||
        !LastResumedItemAction->IsSameItemAction(Request)) return false;
    const auto* Source = PacketHandler.EntityManager.FindItem(Request.SourceGuid);
    return Source && Source->GetStackCount() == LastResumedItemAction->SourceCount;
}

void UWowConnectionManager::RememberResumedItemAction(const FPendingItemBinding& Request)
{
    if (!Request.bDeferredItemAction) return;
    LastResumedItemAction = Request;
    // Suppress repeated input against the same source while the world applies the action.
    LastResumedItemActionUntil = FPlatformTime::Seconds() + 2.0;
}

void UWowConnectionManager::WriteEquipmentAction(const FPendingItemBinding& Request)
{
    RememberResumedItemAction(Request);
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
    return TryItemAction(Request, Request.SourceGuid);
}

void UWowConnectionManager::AwaitBagItemTemplate(uint8 SourceBag, uint8 SourceSlot, uint64 ItemGuid, uint64 InTargetGuid)
{
    AwaitItemTemplate(SourceBag, SourceSlot, ItemGuid, InTargetGuid, EItemTemplateAction::BagClick);
}

void UWowConnectionManager::AwaitNamedItemTemplate(uint8 SourceBag, uint8 SourceSlot, uint64 ItemGuid, uint64 InTargetGuid)
{
    AwaitItemTemplate(SourceBag, SourceSlot, ItemGuid, InTargetGuid, EItemTemplateAction::NamedUse);
}

void UWowConnectionManager::AwaitItemTemplate(uint8 SourceBag, uint8 SourceSlot, uint64 ItemGuid, uint64 InTargetGuid, EItemTemplateAction Action)
{
    if (!WorldSocket || State != EWowSessionState::WorldInGame ||
        !ItemGuid || ItemGuid != ResolveInventorySlotGuid(SourceBag, SourceSlot)) return;
    FPendingItemBinding Request;
    Request.Operation = EItemBindingOperation::AutoEquip;
    Request.SourceBag = SourceBag;
    Request.SourceSlot = SourceSlot;
    Request.SourceGuid = ItemGuid;
    Request.TargetGuid = InTargetGuid;
    Request.TemplateAction = Action;
    Request.ActionButton = ItemActionMacroButton;
    TryItemAction(Request, ItemGuid);
}

void UWowConnectionManager::EquipFromCommand(uint8 SourceBag, uint8 SourceSlot, uint64 ItemGuid, uint8 DestinationSlot)
{
    if (!WorldSocket || State != EWowSessionState::WorldInGame || !ItemGuid ||
        ItemGuid != ResolveInventorySlotGuid(SourceBag, SourceSlot)) return;
    FPendingItemBinding Request;
    Request.Operation = DestinationSlot == 255 ? EItemBindingOperation::AutoEquip : EItemBindingOperation::EquipSlot;
    Request.SourceBag = SourceBag;
    Request.SourceSlot = SourceSlot;
    Request.SourceGuid = ItemGuid;
    Request.TemplateAction = EItemTemplateAction::EquipCommand;
    Request.ActionButton = ItemActionMacroButton;
    if (Request.Operation == EItemBindingOperation::EquipSlot)
    {
        if (DestinationSlot >= 19 || (SourceBag == 255 && SourceSlot == DestinationSlot)) return;
        Request.DestinationSlot = DestinationSlot;
        Request.DestinationGuid = ResolveInventorySlotGuid(255, DestinationSlot);
    }
    TryItemAction(Request, ItemGuid);
}

bool UWowConnectionManager::UseActionItem(uint32 ItemId, uint64 Target, FItemActionButton ActionButton)
{
    const auto& H = PacketHandler;
    const auto* Player = H.EntityManager.GetLocalPlayer();
    if (!Player) return false;
    const auto TryAtSlot = [&](uint8 Bag, uint8 Slot)
    {
        const auto* Item = ResolveCursorSource(Bag, Slot);
        if (!Item || Item->Entry != ItemId) return false;
        const auto* Template = H.ItemTemplates.Find(ItemId);
        if (!Template)
        {
            if (!WorldSocket || State != EWowSessionState::WorldInGame) return false;
            FPendingItemBinding Request;
            Request.Operation = EItemBindingOperation::AutoEquip;
            Request.SourceBag = Bag;
            Request.SourceSlot = Slot;
            Request.SourceGuid = Item->Guid;
            Request.TargetGuid = Target;
            Request.TemplateAction = EItemTemplateAction::ActionBar;
            Request.ActionButton = ActionButton;
            TryItemAction(Request, Item->Guid);
            return true;
        }
        if (Template->StartQuest)
        {
            CancelDeferredItemAction();
            SendItemQuestQuery(Item->Guid, Template->StartQuest);
        }
        else if (Template->PageText || Item->HasLetterText())
        {
            CancelDeferredItemAction();
            SendReadItem(Bag, Slot, Item->Guid);
        }
        else if (Template->UseSpellId) SendUseItem(Bag, Slot, Item->Guid, Template->UseSpellId, Target);
        else if (Template->InventoryType) SendAutoEquipItem(Bag, Slot);
        else return false;
        return true;
    };
    for (uint8 Slot = 0; Slot < 19; ++Slot) if (TryAtSlot(255, Slot)) return true;
    for (uint8 Slot = 23; Slot < 39; ++Slot) if (TryAtSlot(255, Slot)) return true;
    for (uint8 Bag = 1; Bag <= 4; ++Bag)
        if (const auto* Container = H.EntityManager.FindContainer(Player->GetBagGuid(Bag)))
            for (int32 Slot = 0; Slot < Container->GetNumSlots(); ++Slot)
                if (TryAtSlot(Bag + 18, uint8(Slot))) return true;
    return false;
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
        return TryItemAction(Request, BindingGuid);
    }
    CancelDeferredItemAction();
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
    TryItemAction(Request, ItemGuid);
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
    if (IsRepeatedDeferredItemAction(Request) || bFinishingDeferredItemAction) return;
    CancelDeferredItemAction();
    TryResolvedItemUse(Request);
}

bool UWowConnectionManager::TryResolvedItemUse(FPendingItemBinding Request)
{
    if (PacketHandler.EntityManager.FindItem(Request.SourceGuid) && AwaitItemBinding(Request, Request.SourceGuid, BindWhenUsed))
        return false;
    RememberResumedItemAction(Request);
    WriteItemUse(Request.SourceBag, Request.SourceSlot, Request.SourceGuid, Request.SpellId,
        Request.TargetGuid, Request.TargetMask, Request.GlyphSocket);
    return true;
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
    CancelDeferredItemAction();
    if (PendingItemBinding) FinishItemBinding(PendingItemBinding.GetValue(), false);
}

void UWowConnectionManager::FinishItemBinding(FPendingItemBinding Request, bool bAccept)
{
    // Clearing the cursor publishes a synchronous event before an accepted action is sent.
    const TGuardValue<bool> Guard(bFinishingDeferredItemAction, bFinishingDeferredItemAction || Request.bDeferredItemAction);
    PendingItemBinding.Reset();
    if (Request.Operation != EItemBindingOperation::Use)
    {
        const auto* Held = GetCursorItem();
        if (!Held || Held->Guid != Request.SourceGuid) return;
        if (Request.bDeferredItemAction &&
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
    const auto* Source = PacketHandler.EntityManager.FindItem(Request.SourceGuid);
    if (Request.bDeferredItemAction &&
        (!Source || Source->GetStackCount() != Request.SourceCount ||
        PacketHandler.GetActiveMover() != Request.PlayerGuid || !ItemSlotsMatch(Request) ||
        !ItemActionContextMatches(Request) || PacketHandler.IsSocketRequestPending(Request.SourceGuid) ||
        (Request.DestinationGuid && PacketHandler.IsSocketRequestPending(Request.DestinationGuid)))) return;
    if (Request.Operation != EItemBindingOperation::Use)
    {
        WriteEquipmentAction(Request);
        return;
    }
    if (Request.bDeferredItemAction && PacketHandler.GetActiveItemCooldown(Source->Entry)) return;
    if (const auto* Item = Source; Item &&
        PacketHandler.GetActiveItemEquipCooldown(Item->Entry, Request.SpellId))
    {
        PacketHandler.OnItemUseNotReady.Broadcast();
        return;
    }
    RememberResumedItemAction(Request);
    WriteItemUse(Request.SourceBag, Request.SourceSlot, Request.SourceGuid, Request.SpellId,
        Request.TargetGuid, Request.TargetMask, Request.GlyphSocket);
}
