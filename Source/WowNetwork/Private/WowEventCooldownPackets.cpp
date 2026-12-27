#include "WowPacketHandler.h"
#include "Formats/Dbc/DbcStore.h"

namespace
{
const FWowItemTemplate::FSpell* FindItemSpell(const FWowItemTemplate* Item, uint32 Spell)
{
    if (!Item) return nullptr;
    for (const auto& Entry : Item->Spells)
        if (Entry.Id == Spell) return &Entry;
    return nullptr;
}

bool HasItemRecovery(const FWowItemTemplate::FSpell* Entry)
{
    return Entry && (Entry->Cooldown >= 0 || Entry->CategoryCooldown >= 0);
}
}

bool FWowPacketHandler::StoreEventCooldown(uint32 SpellId, uint32 ItemId, double Start, bool bHold, bool bAuthoritative)
{
    if (!SpellId) return false;
    const auto* ItemSpell = FindItemSpell(ItemTemplates.Find(ItemId), SpellId);
    const auto* Spell = FDbcStore::Get().Spells().GetById(SpellId);
    uint32 Category = 0;
    double SpellMilliseconds = 0;
    double CategoryMilliseconds = 0;
    if (HasItemRecovery(ItemSpell))
    {
        Category = ItemSpell->Category;
        SpellMilliseconds = ItemSpell->Cooldown;
        CategoryMilliseconds = ItemSpell->CategoryCooldown;
    }
    else if (Spell)
    {
        Category = Spell->Category;
        SpellMilliseconds = Spell->RecoveryTime ? ApplySpellModifier(*Spell, ESpellModifierOp::Cooldown, Spell->RecoveryTime) : 0;
        CategoryMilliseconds = Spell->CategoryRecoveryTime
            ? ApplySpellModifier(*Spell, ESpellModifierOp::Cooldown, Spell->CategoryRecoveryTime) : 0;
    }
    const auto Store = [&](TMap<uint32, FCooldownInfo>& Timers, double Milliseconds)
    {
        if (Milliseconds <= 0) return false;
        const auto* Current = Timers.Find(SpellId);
        if (!bAuthoritative && Current && Current->bServerAuthoritative && Current->End() > Start) return false;
        Timers.Add(SpellId, {Start, Milliseconds / 1000.0, bAuthoritative, bHold});
        return true;
    };
    bool bChanged = Store(SpellCooldowns, Category ? SpellMilliseconds : FMath::Max(SpellMilliseconds, CategoryMilliseconds));
    if (Category && CategoryMilliseconds > 0) bChanged |= Store(CategoryCooldowns.FindOrAdd(Category), CategoryMilliseconds);
    return bChanged;
}

void FWowPacketHandler::HandleCooldownEvent(FPacketReader& R)
{
    if (R.Remaining() != 12) return;
    const uint32 SpellId = R.ReadU32();
    const uint64 Owner = R.ReadU64();
    if (!SpellId || !Owner) return;
    if (Owner == PetActionBar.PetGuid && Owner != EntityManager.LocalPlayerGuid)
    {
        if (PetActionBar.HeldSpellCooldowns.Remove(SpellId))
        {
            if (const auto* Spell = FDbcStore::Get().Spells().GetById(SpellId))
            {
                const uint32 Milliseconds = FMath::Max(Spell->RecoveryTime, Spell->CategoryRecoveryTime);
                if (Milliseconds) PetActionBar.SpellCooldowns.Add(SpellId, {FPlatformTime::Seconds(), Milliseconds / 1000.0});
            }
        }
        OnPetCooldownEvent.Broadcast();
        return;
    }
    if (Owner != EntityManager.LocalPlayerGuid) return;
    const double Now = FPlatformTime::Seconds();
    const auto Release = [SpellId, Now](TMap<uint32, FCooldownInfo>& Timers)
    {
        if (auto* Timer = Timers.Find(SpellId); Timer && Timer->bOnHold)
        {
            Timer->Start = Now;
            Timer->bOnHold = false;
            Timer->bServerAuthoritative = true;
        }
    };
    Release(SpellCooldowns);
    for (auto& Category : CategoryCooldowns) Release(Category.Value);
    NotifySpellCooldownChanged(SpellId);
}

void FWowPacketHandler::HandleModifyCooldown(FPacketReader& R)
{
    if (R.Remaining() != 16) return;
    const uint32 SpellId = R.ReadU32();
    const uint64 Owner = R.ReadU64();
    const int32 DeltaMs = static_cast<int32>(R.ReadU32());
    if (!SpellId || !Owner || !DeltaMs) return;

    // SpellHistory::DelayCooldown shifts both starts in this spell's history.
    // The total duration, shared global recovery and unrelated casts stay intact.
    const double Now = FPlatformTime::Seconds();
    const double Shift = DeltaMs / 1000.0;
    if (Owner == PetActionBar.PetGuid && (HasOrdinaryPetActionBar() || HasControlledVehicleActionBar()))
    {
        auto* Timer = PetActionBar.SpellCooldowns.Find(SpellId);
        if (!Timer || Timer->Remaining(Now) <= 0.0) return;
        Timer->Start += Shift;
        if (HasOrdinaryPetActionBar()) OnPetCooldownEvent.Broadcast();
        else NotifySpellCooldownChanged(SpellId);
        return;
    }
    if (Owner != EntityManager.LocalPlayerGuid) return;

    bool bChanged = false;
    const auto Adjust = [&](FCooldownInfo* Timer)
    {
        if (!Timer || Timer->bOnHold || Timer->Duration <= 0.0 || Timer->End() <= Now) return;
        Timer->Start += Shift;
        Timer->bServerAuthoritative = true;
        bChanged = true;
    };
    Adjust(SpellCooldowns.Find(SpellId));
    for (auto& Category : CategoryCooldowns) Adjust(Category.Value.Find(SpellId));
    if (auto* Equip = ItemEquipCooldowns.Find(SpellId))
        for (auto& Pair : *Equip) Adjust(&Pair.Value);
    if (bChanged) NotifySpellCooldownChanged(SpellId);
}

void FWowPacketHandler::HandleItemCooldown(FPacketReader& R)
{
    if (R.Remaining() != 12 || !EntityManager.LocalPlayerGuid) return;
    const uint64 ItemGuid = R.ReadU64();
    const uint32 SpellId = R.ReadU32();
    const auto* Item = ItemGuid ? EntityManager.FindItem(ItemGuid) : nullptr;
    if (!SpellId || !Item || !Item->Entry || Item->GetOwnerGuid() != EntityManager.LocalPlayerGuid) return;

    // The client spell history keys this timer by the item's entry and spell, without a shared category.
    constexpr double EquipCooldownSeconds = 30.0;
    ItemEquipCooldowns.FindOrAdd(SpellId).Add(Item->Entry, {FPlatformTime::Seconds(), EquipCooldownSeconds, true});
    OnItemCooldownChanged.Broadcast();
}

const FWowPacketHandler::FCooldownInfo* FWowPacketHandler::GetActiveItemEquipCooldown(uint32 ItemId, uint32 SpellId) const
{
    const auto* Items = ItemEquipCooldowns.Find(SpellId);
    const auto* Timer = Items ? Items->Find(ItemId) : nullptr;
    return Timer && Timer->End() > FPlatformTime::Seconds() ? Timer : nullptr;
}

const FWowPacketHandler::FCooldownInfo* FWowPacketHandler::GetActiveItemCooldown(uint32 ItemId) const
{
    const auto* Item = ItemTemplates.Find(ItemId);
    if (!Item || !Item->UseSpellId) return nullptr;
    const auto* Active = GetActiveSpellCooldown(Item->UseSpellId, false);
    const auto* ItemSpell = FindItemSpell(Item, Item->UseSpellId);
    const auto* Spell = FDbcStore::Get().Spells().GetById(Item->UseSpellId);
    const uint32 Category = HasItemRecovery(ItemSpell) ? ItemSpell->Category : Spell ? Spell->Category : 0;
    if (const auto* Shared = CategoryCooldowns.Find(Category))
    {
        double End = Active ? Active->End() : FPlatformTime::Seconds();
        for (const auto& Entry : *Shared)
        {
            const auto& Timer = Entry.Value;
            if (Timer.End() > End || (Active && Timer.bOnHold && Active->bOnHold && Timer.Duration > Active->Duration))
            {
                Active = &Timer;
                End = Active->End();
            }
        }
    }
    if (const auto* Equip = GetActiveItemEquipCooldown(ItemId, Item->UseSpellId); Equip && (!Active || Equip->End() > Active->End()))
        Active = Equip;
    return Active;
}
