#include "WowConnectionManager.h"
#include "Formats/Dbc/DbcStore.h"

namespace
{
constexpr uint32 PetSpellIdMask = 0x00FFFFFFu;
constexpr uint32 PetActionIdentityMask = 0x3FFFFFFFu;
constexpr uint32 UnitFlagPossessed = 0x01000000u;

bool IsPassiveSpell(const FWowPetActionSlot& Action)
{
    const auto* Spell = Action.IsSpell() ? FDbcStore::Get().Spells().GetById(Action.ActionId) : nullptr;
    return Spell && (Spell->Attributes & 0x40u);
}

bool IsFixedPetAction(const FWowPetActionSlot& Action)
{
    return Action.IsCommand() || Action.IsReaction();
}

uint32 WithAutocast(const FWowPetActionSlot& Action, bool bEnabled)
{
    const uint8 Type = bEnabled ? WowPetActionType::ENABLED : WowPetActionType::DISABLED;
    return (uint32(Type) << 24) | Action.ActionId;
}

template<typename T>
void AppendValue(TArray<uint8>& Payload, T Value)
{
    Payload.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value));
}
}

bool UWowConnectionManager::CanEditPetActionBar() const
{
    const auto& Bar = PacketHandler.PetActionBar;
    const auto* Pet = PacketHandler.EntityManager.Find(Bar.PetGuid);
    return State == EWowSessionState::WorldInGame && PacketHandler.OnSendPacket.IsBound()
        && Bar.HasActionBar() && Pet && Pet->IsUnit() && !(Pet->GetField(UnitField::FLAGS) & UnitFlagPossessed);
}

bool UWowConnectionManager::HasCursorPetActionPayload() const
{
    return CursorPayload.Type == ECursorPayloadType::PetAction
        && CursorPayload.SourcePetGuid == PacketHandler.PetActionBar.PetGuid;
}

TOptional<FWowPetActionSlot> UWowConnectionManager::GetCursorPetAction() const
{
    if (!HasCursorPetActionPayload()) return {};
    FWowPetActionSlot Action;
    Action.SetPackedData((uint32(CursorPayload.ActionType) << 24) | uint32(CursorPayload.PrimaryId));
    return Action;
}

void UWowConnectionManager::RefreshPetActionCursor()
{
    if (CursorPayload.Type == ECursorPayloadType::PetAction && !HasCursorPetActionPayload()) ClearCursorPayload();
}

void UWowConnectionManager::HoldPetAction(const FWowPetActionSlot& Action)
{
    if (!Action.IsUsable())
    {
        ClearCursorPayload();
        return;
    }

    RepairCursor = false;
    CursorPayload = FCursorPayloadState{};
    CursorPayload.Type = ECursorPayloadType::PetAction;
    CursorPayload.PrimaryId = int32(Action.ActionId);
    CursorPayload.ActionType = Action.ActionType;
    CursorPayload.SourcePetGuid = PacketHandler.PetActionBar.PetGuid;
    OnCursorChanged.Broadcast();
}

void UWowConnectionManager::SetPetActionSlots(int32 SlotIndex, uint32 PackedAction, int32 SwapSlot, uint32 SwapAction)
{
    auto& Bar = PacketHandler.PetActionBar;
    TArray<uint8> Payload;
    Payload.Reserve(SwapSlot == INDEX_NONE ? 16 : 24);
    AppendValue(Payload, Bar.PetGuid);
    if (SwapSlot != INDEX_NONE)
    {
        AppendValue(Payload, uint32(SwapSlot));
        AppendValue(Payload, SwapAction);
        Bar.ActionSlots[SwapSlot].SetPackedData(SwapAction);
    }
    AppendValue(Payload, uint32(SlotIndex));
    AppendValue(Payload, PackedAction);
    Bar.ActionSlots[SlotIndex].SetPackedData(PackedAction);
    PacketHandler.OnSendPacket.Execute(WowOpcode::CMSG_PET_SET_ACTION, Payload);
}

void UWowConnectionManager::PickupPetActionCursor(int32 SlotIndex)
{
    auto& Bar = PacketHandler.PetActionBar;
    const auto* Slot = Bar.GetSlot(SlotIndex);
    if (!CanEditPetActionBar() || !Slot) return;
    if (HasCursorPetActionPayload())
    {
        PlacePetActionCursor(SlotIndex);
        return;
    }

    if (!Slot->IsUsable() || IsPassiveSpell(*Slot))
    {
        if (HasCursorPayload()) ClearCursorPayload();
        return;
    }

    const auto Picked = *Slot;
    // Spell removal is a single update. Commands and reactions stay in their slot until swapped.
    if (Picked.IsSpell()) SetPetActionSlots(SlotIndex, Picked.PackedData & ~PetSpellIdMask);
    HoldPetAction(Picked);
    if (Picked.IsSpell()) PacketHandler.OnPetBarUpdated.Broadcast(Bar);
}

void UWowConnectionManager::PickupPetSpellCursor(uint32 SpellId)
{
    const auto* Action = PacketHandler.PetActionBar.KnownSpellActions.Find(SpellId);
    if (CanEditPetActionBar() && Action && Action->IsSpell() && !IsPassiveSpell(*Action)) HoldPetAction(*Action);
}

void UWowConnectionManager::PlacePetActionCursor(int32 SlotIndex)
{
    auto& Bar = PacketHandler.PetActionBar;
    const auto* Slot = Bar.GetSlot(SlotIndex);
    const auto Held = GetCursorPetAction();
    if (!CanEditPetActionBar() || !Slot || !Held) return;
    if (Held->PackedData == Slot->PackedData)
    {
        ClearCursorPayload();
        return;
    }

    int32 SwapSlot = INDEX_NONE;
    for (int32 Index = 0; Index < Bar.ActionSlots.Num(); ++Index)
    {
        if (Index != SlotIndex && (Bar.ActionSlots[Index].PackedData & PetActionIdentityMask)
            == (Held->PackedData & PetActionIdentityMask))
        {
            SwapSlot = Index;
            break;
        }
    }
    if (SwapSlot == INDEX_NONE && IsFixedPetAction(*Slot))
    {
        // Preserve the displaced command or reaction in the first empty slot.
        SwapSlot = Bar.ActionSlots.IndexOfByPredicate([](const FWowPetActionSlot& Candidate)
        {
            return Candidate.PackedData == 0 || Candidate.IsEmpty();
        });
        if (SwapSlot == INDEX_NONE)
        {
            ClearCursorPayload();
            return;
        }
    }
    const auto Previous = *Slot;
    SetPetActionSlots(SlotIndex, Held->PackedData, SwapSlot, Previous.PackedData);
    if (SwapSlot == INDEX_NONE) HoldPetAction(Previous);
    else ClearCursorPayload();
    PacketHandler.OnPetBarUpdated.Broadcast(Bar);
}

void UWowConnectionManager::SetPetActionAutocast(int32 SlotIndex)
{
    if (HasCursorPetActionPayload())
    {
        PlacePetActionCursor(SlotIndex);
        return;
    }
    auto& Bar = PacketHandler.PetActionBar;
    const auto* Slot = Bar.GetSlot(SlotIndex);
    if (!CanEditPetActionBar() || !Slot || !Slot->ActionId || !Slot->IsAutocastCapable()) return;
    const uint32 Packed = WithAutocast(*Slot, !Slot->IsAutocastEnabled());
    SetPetActionSlots(SlotIndex, Packed);
    if (auto* Spell = Bar.KnownSpellActions.Find(Slot->ActionId)) Spell->SetPackedData(Packed);
    PacketHandler.OnPetBarUpdated.Broadcast(Bar);
}

void UWowConnectionManager::SetPetSpellAutocast(uint32 SpellId)
{
    auto& Bar = PacketHandler.PetActionBar;
    auto* Action = Bar.KnownSpellActions.Find(SpellId);
    if (!CanEditPetActionBar() || !Action || !Action->IsAutocastCapable()) return;
    const bool bNewEnabled = !Action->IsAutocastEnabled();
    const uint32 Packed = WithAutocast(*Action, bNewEnabled);
    TArray<uint8> Payload;
    Payload.Reserve(13);
    AppendValue(Payload, Bar.PetGuid);
    AppendValue(Payload, SpellId);
    Payload.Add(uint8(bNewEnabled));
    PacketHandler.OnSendPacket.Execute(WowOpcode::CMSG_PET_SPELL_AUTOCAST, Payload);
    Action->SetPackedData(Packed);
    for (auto& Slot : Bar.ActionSlots)
    {
        if (Slot.IsSpell() && Slot.ActionId == SpellId) Slot.SetPackedData(Packed);
    }
    PacketHandler.OnPetBarUpdated.Broadcast(Bar);
}
