#include "WowConnectionManager.h"
#include "WowPetDismiss.h"
#include "Formats/Dbc/DbcStore.h"

DEFINE_LOG_CATEGORY_STATIC(LogWowPetCommands, Log, All);

namespace
{
constexpr uint32 PetSpellIdMask = 0x00FFFFFFu;
constexpr uint32 SpellAllowsClientTargeting = 0x20;
constexpr uint32 DestinationTarget = 0x40;
constexpr uint32 PetActionIdentityMask = 0x3FFFFFFFu;
constexpr uint32 UnitFlagPossessed = 0x01000000u;
constexpr uint32 UnitFlagStunned = 0x00040000u;
constexpr uint32 UnitFlagConfused = 0x00400000u;
constexpr uint32 UnitFlagFleeing = 0x00800000u;
constexpr uint32 PetControlLossFlags = UnitFlagStunned | UnitFlagConfused | UnitFlagFleeing;
constexpr uint32 SpellAllowWhileStunned = 0x00000008u;
constexpr uint32 SpellAllowWhileFleeing = 0x00020000u;
constexpr uint32 SpellAllowWhileConfused = 0x00040000u;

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

uint64 WowPetDismiss::GetDismissiblePetGuid(const FWowPacketHandler& Packets)
{
    const auto* Player = Packets.EntityManager.GetLocalPlayer();
    if (!Player) return 0;

    const uint64 Charm = Player->GetField64(UnitField::CHARM);
    const uint64 Summon = Player->GetField64(UnitField::SUMMON);
    const auto* Unit = Packets.EntityManager.Find(Charm ? Charm : Summon);
    if (!Unit || !Unit->IsUnit() || Packets.PetActionBar.PetGuid != Unit->Guid) return 0;

    constexpr uint8 HunterClass = 3;
    constexpr uint8 CanBeAbandoned = 0x02;
    const bool bOwned = Unit->GetField64(UnitField::SUMMONEDBY) == Player->Guid;
    if (Charm)
    {
        // A possessed Hunter pet is also the owner's summon. A late abandon packet
        // for its GUID could delete it after the server ends possession.
        return !bOwned && Charm != Summon && Unit->GetField64(UnitField::CHARMEDBY) == Player->Guid ? Charm : 0;
    }
    return bOwned && !Unit->GetField64(UnitField::CHARMEDBY) && Player->GetClassId() != HunterClass &&
        !(Unit->GetFieldByte(UnitField::BYTES_2, 2) & CanBeAbandoned) ? Summon : 0;
}

void WowPetDismiss::DismissPet(UWowConnectionManager& Connection)
{
    if (Connection.GetState() != EWowSessionState::WorldInGame) return;
    auto& Packets = Connection.PacketHandler;
    const uint64 Guid = GetDismissiblePetGuid(Packets);
    if (!Guid) return;

    TArray<uint8> Payload;
    Payload.Reserve(20);
    AppendValue(Payload, Guid);
    AppendValue(Payload, (uint32(WowPetActionType::COMMAND) << 24) | WowPetCommand::ABANDON);
    AppendValue(Payload, uint64(0));
    Packets.OnSendPacket.ExecuteIfBound(WowOpcode::CMSG_PET_ACTION, Payload);
}

bool UWowConnectionManager::CanEditPetActionBar() const
{
    const auto& Bar = PacketHandler.PetActionBar;
    const auto* Pet = PacketHandler.EntityManager.Find(Bar.PetGuid);
    return State == EWowSessionState::WorldInGame && PacketHandler.OnSendPacket.IsBound()
        && Bar.HasActionBar() && Pet && Pet->IsUnit() && !(Pet->GetField(UnitField::FLAGS) & UnitFlagPossessed);
}

bool UWowConnectionManager::CanUsePetActions() const
{
    const auto& Bar = PacketHandler.PetActionBar;
    const auto* Player = PacketHandler.EntityManager.GetLocalPlayer();
    const auto* Pet = PacketHandler.EntityManager.Find(Bar.PetGuid);
    if (!Bar.HasActionBar() || !Player || !Pet || !Pet->IsUnit() || Player->GetField64(UnitField::CHARMEDBY) ||
        (Pet->GetField(UnitField::FLAGS) & PetControlLossFlags)) return false;
    if (!PacketHandler.HasOrdinaryPetActionBar() && !PacketHandler.HasControlledVehicleActionBar()) return false;

    const uint64 FarSight = Player->GetField64(PlayerField::FARSIGHT);
    const uint64 Charmer = Pet->GetField64(UnitField::CHARMEDBY);
    const uint64 Owner = Charmer ? Charmer : Pet->GetField64(UnitField::SUMMONEDBY);
    return Owner == Player->Guid && (!FarSight || FarSight == Pet->Guid);
}

bool UWowConnectionManager::CanCommandPet() const
{
    return CanEditPetActionBar() && PacketHandler.HasOrdinaryPetActionBar() && CanUsePetActions();
}

bool UWowConnectionManager::CanUsePetAction(const FWowPetActionSlot& Action) const
{
    if (!Action.IsUsable()) return false;
    if (IsFixedPetAction(Action)) return CanUsePetActions();
    if (!PacketHandler.HasOrdinaryPetActionBar()) return true;

    const auto* Pet = PacketHandler.EntityManager.Find(PacketHandler.PetActionBar.PetGuid);
    if (!Pet || !Pet->IsUnit()) return false;
    const uint32 Flags = Pet->GetField(UnitField::FLAGS);
    if (!(Flags & PetControlLossFlags)) return true;

    // 12340 checks each disabling state against the spell's own exemptions.
    const auto* Spell = FDbcStore::Get().Spells().GetById(Action.ActionId);
    return Spell && (!(Flags & UnitFlagStunned) || (Spell->AttributesEx5 & SpellAllowWhileStunned))
        && (!(Flags & UnitFlagFleeing) || (Spell->AttributesEx5 & SpellAllowWhileFleeing))
        && (!(Flags & UnitFlagConfused) || (Spell->AttributesEx5 & SpellAllowWhileConfused));
}

bool UWowConnectionManager::CanUsePetActionBarSlot(int32 SlotIndex) const
{
    const auto* Slot = PacketHandler.PetActionBar.GetSlot(SlotIndex);
    return Slot && CanUsePetAction(*Slot);
}

void UWowConnectionManager::SendPetActionBarSlot(int32 SlotIndex, int64 InTargetGuid)
{
    const auto* Slot = PacketHandler.PetActionBar.GetSlot(SlotIndex);
    if (Slot) SendPetAction(*Slot, InTargetGuid ? InTargetGuid : TargetGuid, SlotIndex);
}

void UWowConnectionManager::CastPetBookSpell(uint32 SpellId, uint64 Target)
{
    if (!PacketHandler.HasOrdinaryPetActionBar() || !PacketHandler.PetActionBar.KnownSpellActions.Contains(SpellId)) return;
    const auto* Spell = FDbcStore::Get().Spells().GetById(SpellId);
    if (!Spell || (Spell->Attributes & 0x40)) return;

    FWowPetActionSlot ManualCast;
    ManualCast.SetPackedData((uint32(WowPetActionType::PASSIVE) << 24) | SpellId);
    SendPetAction(ManualCast, Target ? Target : TargetGuid, INDEX_NONE);
}

void UWowConnectionManager::SendPetCommand(uint8 ActionType, uint32 ActionId, uint64 Target)
{
    const bool bOrder = ActionType == WowPetActionType::COMMAND && ActionId <= WowPetCommand::ATTACK;
    const bool bReaction = ActionType == WowPetActionType::REACTION && ActionId <= WowPetReactState::AGGRESSIVE;
    if ((!bOrder && !bReaction) || !CanCommandPet()) return;

    const auto* Pet = PacketHandler.EntityManager.FindUnit(PacketHandler.PetActionBar.PetGuid);
    if (!Pet || Pet->IsDead() || (bOrder && ActionId == WowPetCommand::ATTACK && !Target)) return;

    FWowPetActionSlot Action;
    Action.SetPackedData((uint32(ActionType) << 24) | ActionId);
    SendPetAction(Action, Target, INDEX_NONE);
}

void UWowConnectionManager::SendPetAction(const FWowPetActionSlot& Action, uint64 Target, int32 SlotIndex)
{
    auto& Bar = PacketHandler.PetActionBar;
    if (State != EWowSessionState::WorldInGame || !PacketHandler.OnSendPacket.IsBound() ||
        !Bar.PetGuid || !CanUsePetAction(Action)) return;

    if (Action.IsSpell() && PacketHandler.HasOrdinaryPetActionBar())
    {
        const auto* Spell = FDbcStore::Get().Spells().GetById(Action.ActionId);
        if (Spell && (Spell->AttributesEx4 & SpellAllowsClientTargeting) && (Spell->Targets & DestinationTarget))
        {
            if (!PacketHandler.CanTargetPetGroundSpell(Bar.PetGuid, Action.ActionId)) return;
            CancelFriendlySpell();
            PendingVehicleGroundSlot = INDEX_NONE;
            PendingVehicleGroundCaster = 0;
            PendingGroundSpell = Action.ActionId;
            PendingPetGroundSpell.Emplace(FPendingPetGroundSpell{Bar.PetGuid, Target});
            OnCursorChanged.Broadcast();
            return;
        }
    }

    if (!Action.IsSpell() && (!Action.IsCommand() || Action.ActionId != WowPetCommand::ATTACK)) Target = 0;
    TArray<uint8> Payload;
    Payload.Reserve(20);
    AppendValue(Payload, Bar.PetGuid);
    AppendValue(Payload, Action.PackedData);
    AppendValue(Payload, Target);
    PacketHandler.OnSendPacket.Execute(WowOpcode::CMSG_PET_ACTION, Payload);
    UE_LOG(LogWowPetCommands, Log, TEXT("Sent CMSG_PET_ACTION slot=%d pet=%llu packed=0x%08X target=%llu"),
        SlotIndex, Bar.PetGuid, Action.PackedData, Target);

    if (Action.IsReaction())
    {
        Bar.ReactState = uint8(Action.ActionId);
        PacketHandler.OnPetBarUpdated.Broadcast(Bar);
    }
    else if (Action.IsCommand() && (Action.ActionId == WowPetCommand::FOLLOW || Action.ActionId == WowPetCommand::STAY))
    {
        Bar.CommandState = uint8(Action.ActionId);
        PacketHandler.OnPetBarUpdated.Broadcast(Bar);
    }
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
    if (PendingPetGroundSpell && !PacketHandler.CanTargetPetGroundSpell(PendingPetGroundSpell->Caster, PendingGroundSpell))
        CancelGroundSpell();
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
    if (!CanEditPetActionBar() || !CanUsePetActions() || !Slot || !Slot->ActionId || !Slot->IsAutocastCapable()) return;
    const uint32 Packed = WithAutocast(*Slot, !Slot->IsAutocastEnabled());
    SetPetActionSlots(SlotIndex, Packed);
    if (auto* Spell = Bar.KnownSpellActions.Find(Slot->ActionId)) Spell->SetPackedData(Packed);
    PacketHandler.OnPetBarUpdated.Broadcast(Bar);
}

void UWowConnectionManager::SetPetSpellAutocast(uint32 SpellId, TOptional<bool> Enabled)
{
    auto& Bar = PacketHandler.PetActionBar;
    auto* Action = Bar.KnownSpellActions.Find(SpellId);
    if (!CanCommandPet() || !Action || !Action->IsAutocastCapable()) return;
    const bool bNewEnabled = Enabled.Get(!Action->IsAutocastEnabled());
    const uint32 Packed = WithAutocast(*Action, bNewEnabled);
    TArray<uint8> Payload;
    Payload.Reserve(13);
    AppendValue(Payload, Bar.PetGuid);
    AppendValue(Payload, SpellId);
    Payload.Add(uint8(bNewEnabled));
    PacketHandler.OnSendPacket.Execute(WowOpcode::CMSG_PET_SPELL_AUTOCAST, Payload);
    UE_LOG(LogWowPetCommands, Log, TEXT("Sent CMSG_PET_SPELL_AUTOCAST pet=%llu spell=%u enabled=%d"),
        Bar.PetGuid, SpellId, int32(bNewEnabled));
    Action->SetPackedData(Packed);
    for (auto& Slot : Bar.ActionSlots)
    {
        if (Slot.IsSpell() && Slot.ActionId == SpellId) Slot.SetPackedData(Packed);
    }
    PacketHandler.OnPetBarUpdated.Broadcast(Bar);
}
