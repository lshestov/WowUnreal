#include "WowEntityManager.h"

namespace
{
bool VisitInventoryItems(const FWowEntityManager& Entities, bool bIncludeBank, bool bIncludeSpecialSlots,
    TFunctionRef<bool(const FWowItemEntity&)> Visit)
{
    const auto* Player = Entities.GetLocalPlayer();
    if (!Player) return false;

    const auto VisitGuid = [&](uint64 Guid)
    {
        const auto* Item = Entities.FindItem(Guid);
        return Item && Visit(*Item);
    };
    const int32 SlotLimit = bIncludeSpecialSlots ? 150 : 74;
    for (int32 Slot = 0; Slot < SlotLimit; ++Slot)
    {
        if ((Slot >= 39 && Slot < 74 && !bIncludeBank) || (Slot >= 74 && Slot < 86)) continue;
        const uint64 Guid = Player->GetField64(PlayerField::INV_SLOT_HEAD + Slot * 2);
        if (VisitGuid(Guid)) return true;

        if ((Slot >= 19 && Slot <= 22) || (bIncludeBank && Slot >= 67 && Slot <= 73))
            if (const auto* Bag = Entities.FindContainer(Guid))
                for (int32 Index = 0; Index < Bag->GetNumSlots(); ++Index)
                    if (VisitGuid(Bag->GetItemGuidAtSlot(Index))) return true;
    }
    return false;
}
}

TArray<const FWowItemEntity*> FWowEntityManager::GetInventoryItems(bool IncludeBank, bool IncludeSpecialSlots) const
{
    TArray<const FWowItemEntity*> Items;
    VisitInventoryItems(*this, IncludeBank, IncludeSpecialSlots, [&](const FWowItemEntity& Item)
    {
        Items.AddUnique(&Item);
        return false;
    });
    return Items;
}

bool FWowEntityManager::HasInventoryItemEntry(uint32 Entry, bool bIncludeBank) const
{
    return Entry && VisitInventoryItems(*this, bIncludeBank, true,
        [Entry](const FWowItemEntity& Item) { return Item.GetField(ObjectField::ENTRY) == Entry; });
}

uint32 FWowEntityManager::GetQuestDialogRewardXP(const FWowQuestDetails& Quest) const
{
    const auto* Player = GetLocalPlayer();
    const uint32 MaxLevel = Player ? Player->GetField(PlayerField::MAX_LEVEL) : 0;
    // Until the private cap field is known, the packet is the only XP preview.
    return Player && MaxLevel && Player->GetField(UnitField::LEVEL) >= MaxLevel ? 0 : Quest.RewardXP;
}

bool FWowEntityManager::CanCompleteQuestRequest(const FWowQuestDetails& Quest) const
{
    if (!Quest.RequestedItems.IsSet() || !Quest.RequestedItems->bCanComplete || !GetLocalPlayer()) return false;
    const auto& RequiredItems = Quest.RequestedItems->Items;
    if (RequiredItems.IsEmpty()) return true;

    // 12340 adds its normal inventory locations to the bank search, counting only observed items.
    const auto OwnedItems = GetInventoryItems(/*IncludeBank=*/true);
    for (const auto& Required : RequiredItems)
    {
        uint64 Count = 0;
        for (const auto* Item : OwnedItems)
        {
            if (Item->GetField(ObjectField::ENTRY) != Required.ItemId) continue;
            const bool bBroken = !Item->IsWrapped() && Item->GetField(ItemField::MAX_DURABILITY) &&
                !Item->GetField(ItemField::DURABILITY);
            if (bBroken || (Item->GetItemFlags() & 0x10u)) continue;
            Count += FMath::Max(0, Item->GetStackCount());
        }
        if (Count < Required.Count) return false;
    }
    return true;
}

namespace
{
EWowEntityKind ResolveEntityKind(uint32 TypeMask)
{
    if (TypeMask & WowTypeMask::PLAYER)
    {
        return EWowEntityKind::Player;
    }
    if (TypeMask & WowTypeMask::CONTAINER)
    {
        return EWowEntityKind::Container;
    }
    if (TypeMask & WowTypeMask::ITEM)
    {
        return EWowEntityKind::Item;
    }
    if (TypeMask & WowTypeMask::GAMEOBJECT)
    {
        return EWowEntityKind::GameObject;
    }
    if (TypeMask & WowTypeMask::DYNAMICOBJECT)
    {
        return EWowEntityKind::DynamicObject;
    }
    if (TypeMask & WowTypeMask::CORPSE)
    {
        return EWowEntityKind::Corpse;
    }
    if (TypeMask & WowTypeMask::UNIT)
    {
        return EWowEntityKind::Unit;
    }
    return EWowEntityKind::Object;
}

TSharedPtr<FWowEntity> MakeTypedEntity(const FWowEntity& Source, EWowEntityKind Kind)
{
    switch (Kind)
    {
    case EWowEntityKind::Item:
        return MakeShared<FWowItemEntity>(Source);
    case EWowEntityKind::Container:
        return MakeShared<FWowContainerEntity>(Source);
    case EWowEntityKind::Unit:
        return MakeShared<FWowUnitEntity>(Source);
    case EWowEntityKind::Player:
        return MakeShared<FWowPlayerEntity>(Source);
    case EWowEntityKind::GameObject:
        return MakeShared<FWowGameObjectEntity>(Source);
    case EWowEntityKind::DynamicObject:
        return MakeShared<FWowDynamicObjectEntity>(Source);
    case EWowEntityKind::Corpse:
        return MakeShared<FWowCorpseEntity>(Source);
    case EWowEntityKind::Object:
    default:
        return MakeShared<FWowEntity>(Source);
    }
}
}

FWowEntity& FWowEntityManager::GetOrCreate(uint64 Guid)
{
    TSharedPtr<FWowEntity>& EntityPtr = Entities.FindOrAdd(Guid);
    if (!EntityPtr)
    {
        EntityPtr = MakeShared<FWowEntity>();
        EntityPtr->Guid = Guid;
    }
    return *EntityPtr;
}

FWowEntity& FWowEntityManager::PromoteToTyped(uint64 Guid, uint32 TypeMask)
{
    FWowEntity& CurrentEntity = GetOrCreate(Guid);
    if (TypeMask == 0)
    {
        return CurrentEntity;
    }

    TSharedPtr<FWowEntity>* EntityPtr = Entities.Find(Guid);
    if (!EntityPtr || !EntityPtr->IsValid())
    {
        return CurrentEntity;
    }

    (*EntityPtr)->Guid = Guid;
    (*EntityPtr)->TypeMask = TypeMask;

    const EWowEntityKind DesiredKind = ResolveEntityKind(TypeMask);
    if ((*EntityPtr)->GetEntityKind() == DesiredKind)
    {
        return **EntityPtr;
    }

    *EntityPtr = MakeTypedEntity(**EntityPtr, DesiredKind);
    (*EntityPtr)->Guid = Guid;
    (*EntityPtr)->TypeMask = TypeMask;
    return **EntityPtr;
}

FWowEntity* FWowEntityManager::Find(uint64 Guid)
{
    TSharedPtr<FWowEntity>* Ptr = Entities.Find(Guid);
    return Ptr ? Ptr->Get() : nullptr;
}

FWowItemEntity* FWowEntityManager::FindItem(uint64 Guid)
{
    FWowEntity* Entity = Find(Guid);
    if (!Entity)
    {
        return nullptr;
    }

    const EWowEntityKind Kind = Entity->GetEntityKind();
    return (Kind == EWowEntityKind::Item || Kind == EWowEntityKind::Container)
        ? static_cast<FWowItemEntity*>(Entity)
        : nullptr;
}

FWowContainerEntity* FWowEntityManager::FindContainer(uint64 Guid)
{
    FWowEntity* Entity = Find(Guid);
    return (Entity && Entity->GetEntityKind() == EWowEntityKind::Container)
        ? static_cast<FWowContainerEntity*>(Entity)
        : nullptr;
}

FWowUnitEntity* FWowEntityManager::FindUnit(uint64 Guid)
{
    FWowEntity* Entity = Find(Guid);
    if (!Entity)
    {
        return nullptr;
    }

    const EWowEntityKind Kind = Entity->GetEntityKind();
    return (Kind == EWowEntityKind::Unit || Kind == EWowEntityKind::Player)
        ? static_cast<FWowUnitEntity*>(Entity)
        : nullptr;
}

FWowPlayerEntity* FWowEntityManager::FindPlayer(uint64 Guid)
{
    FWowEntity* Entity = Find(Guid);
    return (Entity && Entity->GetEntityKind() == EWowEntityKind::Player)
        ? static_cast<FWowPlayerEntity*>(Entity)
        : nullptr;
}

FWowGameObjectEntity* FWowEntityManager::FindGameObject(uint64 Guid)
{
    FWowEntity* Entity = Find(Guid);
    return (Entity && Entity->GetEntityKind() == EWowEntityKind::GameObject)
        ? static_cast<FWowGameObjectEntity*>(Entity)
        : nullptr;
}

FWowDynamicObjectEntity* FWowEntityManager::FindDynamicObject(uint64 Guid)
{
    FWowEntity* Entity = Find(Guid);
    return (Entity && Entity->GetEntityKind() == EWowEntityKind::DynamicObject)
        ? static_cast<FWowDynamicObjectEntity*>(Entity)
        : nullptr;
}

FWowCorpseEntity* FWowEntityManager::FindCorpse(uint64 Guid)
{
    FWowEntity* Entity = Find(Guid);
    return (Entity && Entity->GetEntityKind() == EWowEntityKind::Corpse)
        ? static_cast<FWowCorpseEntity*>(Entity)
        : nullptr;
}

void FWowEntityManager::UpdateItemEnchantTime(uint64 Guid, int32 Slot, uint32 Seconds)
{
    if (Seconds)
    {
        ItemEnchantDeadlines.FindOrAdd(Guid).Add(Slot, FPlatformTime::Seconds() + Seconds);
    }
    else if (auto* Slots = ItemEnchantDeadlines.Find(Guid))
    {
        Slots->Remove(Slot);
        if (Slots->IsEmpty()) ItemEnchantDeadlines.Remove(Guid);
    }
}

int64 FWowEntityManager::GetItemEnchantMillisecondsLeft(uint64 Guid, int32 Slot) const
{
    const auto* Slots = ItemEnchantDeadlines.Find(Guid);
    const double* Deadline = Slots ? Slots->Find(Slot) : nullptr;
    return Deadline ? FMath::Max<int64>(0, FMath::FloorToInt64((*Deadline - FPlatformTime::Seconds()) * 1000.0)) : 0;
}

void FWowEntityManager::UpdateItemLifetime(uint64 Guid, uint32 Seconds)
{
    if (Seconds) ItemLifetimeDeadlines.Add(Guid, FPlatformTime::Seconds() + Seconds);
    else ItemLifetimeDeadlines.Remove(Guid);
}

uint32 FWowEntityManager::GetItemLifetimeSecondsLeft(uint64 Guid) const
{
    const double* Deadline = ItemLifetimeDeadlines.Find(Guid);
    if (!Deadline) return 0;
    const double Remaining = *Deadline - FPlatformTime::Seconds();
    return Remaining > 0.0 ? static_cast<uint32>(FMath::CeilToInt64(Remaining)) : 0;
}

void FWowEntityManager::Remove(uint64 Guid)
{
    ItemEnchantDeadlines.Remove(Guid);
    ItemLifetimeDeadlines.Remove(Guid);
    Entities.Remove(Guid);
    OnEntityDestroyed.Broadcast(Guid);
}

void FWowEntityManager::Clear()
{
    ItemEnchantDeadlines.Reset();
    ItemLifetimeDeadlines.Reset();
    Entities.Empty();
}
