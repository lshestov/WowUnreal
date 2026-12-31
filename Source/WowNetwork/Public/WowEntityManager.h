#pragma once
#include "CoreMinimal.h"
#include "WowEntity.h"

DECLARE_MULTICAST_DELEGATE_OneParam(FOnEntityCreated, const FWowEntity&);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnEntityUpdated, const FWowEntity&);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnEntityDestroyed, uint64 /*Guid*/);

class WOWNETWORK_API FWowEntityManager
{
public:
    /** Actual player slots and bag contents; cached buyback/mail items are excluded. */
    TArray<const FWowItemEntity*> GetInventoryItems(bool IncludeBank=false, bool IncludeSpecialSlots=true) const;
    bool HasInventoryItemEntry(uint32 Entry, bool bIncludeBank = false) const;
    uint32 GetQuestDialogRewardXP(const FWowQuestDetails& Quest) const;
    bool CanCompleteQuestRequest(const FWowQuestDetails& Quest) const;
    /** Get or create an entity by GUID */
    FWowEntity& GetOrCreate(uint64 Guid);

    /** Promote an existing generic entity to the concrete subclass implied by its type mask. */
    FWowEntity& PromoteToTyped(uint64 Guid, uint32 TypeMask);

    /** Find an entity, returns nullptr if not found */
    FWowEntity* Find(uint64 Guid);
    const FWowEntity* Find(uint64 Guid) const { const auto* Entry=Entities.Find(Guid); return Entry?Entry->Get():nullptr; }

    /** Typed find helpers */
    FWowItemEntity* FindItem(uint64 Guid);
    FWowContainerEntity* FindContainer(uint64 Guid);
    const FWowItemEntity* FindItem(uint64 Guid) const
    {
        const auto* E=Find(Guid); return E && (E->GetEntityKind()==EWowEntityKind::Item || E->GetEntityKind()==EWowEntityKind::Container)?static_cast<const FWowItemEntity*>(E):nullptr;
    }
    const FWowContainerEntity* FindContainer(uint64 Guid) const
    {
        const auto* E=Find(Guid); return E && E->GetEntityKind()==EWowEntityKind::Container?static_cast<const FWowContainerEntity*>(E):nullptr;
    }
    FWowUnitEntity* FindUnit(uint64 Guid);
    FWowPlayerEntity* FindPlayer(uint64 Guid);
    FWowGameObjectEntity* FindGameObject(uint64 Guid);
    FWowDynamicObjectEntity* FindDynamicObject(uint64 Guid);
    FWowCorpseEntity* FindCorpse(uint64 Guid);

    void UpdateItemEnchantTime(uint64 Guid, int32 Slot, uint32 Seconds);
    int64 GetItemEnchantMillisecondsLeft(uint64 Guid, int32 Slot) const;
    void UpdateItemLifetime(uint64 Guid, uint32 Seconds);
    uint32 GetItemLifetimeSecondsLeft(uint64 Guid) const;

    /** Remove an entity */
    void Remove(uint64 Guid);

    /** Remove all entities */
    void Clear();

    /** Get all entities */
    const TMap<uint64, TSharedPtr<FWowEntity>>& GetAll() const { return Entities; }

    /** Get entity count */
    int32 Num() const { return Entities.Num(); }

    /** The local player's GUID (set when LOGIN_VERIFY_WORLD is received) */
    uint64 LocalPlayerGuid = 0;

    /** Find the local player entity */
    FWowPlayerEntity* GetLocalPlayer() { return FindPlayer(LocalPlayerGuid); }
    const FWowPlayerEntity* GetLocalPlayer() const
    {
        const auto* Found=Entities.Find(LocalPlayerGuid);
        return Found && Found->IsValid() && (*Found)->GetEntityKind()==EWowEntityKind::Player
            ? static_cast<const FWowPlayerEntity*>(Found->Get()) : nullptr;
    }

    /** Owner reference for the pet unit token. The unit may arrive later or already be gone. */
    uint64 GetLocalPetGuid() const
    {
        const auto* Player = GetLocalPlayer();
        if (!Player) return 0;
        const uint64 Charm = Player->GetField64(UnitField::CHARM);
        return Charm ? Charm : Player->GetField64(UnitField::SUMMON);
    }

    // Events
    FOnEntityCreated OnEntityCreated;
    FOnEntityUpdated OnEntityUpdated;
    FOnEntityDestroyed OnEntityDestroyed;

private:
    TMap<uint64, TSharedPtr<FWowEntity>> Entities;
    // A login can deliver timers before it creates the item objects.
    TMap<uint64, TMap<int32, double>> ItemEnchantDeadlines;
    TMap<uint64, double> ItemLifetimeDeadlines;
};
