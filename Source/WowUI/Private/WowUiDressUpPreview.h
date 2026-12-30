#pragma once
#include "CoreMinimal.h"
#include "WowGuildEmblem.h"

class AActor;
class UWorld;
class FMpqManager;
class FWowAssetCache;
struct FWowLuaContext;
struct FWowPlayerEntity;

/** Owns an isolated UI actor. Changes never touch live meshes or inventory. */
class FWowUiDressUpPreview
{
public:
    ~FWowUiDressUpPreview();
    void SetUnit(uint64 UnitGuid);
    void SetCreatureDisplay(uint32 Display);
    void TryOn(uint32 ItemId,uint32 InventoryType);
    void Dress(bool Dressed);
    void Tabard(const FWowGuildEmblem& Value,uint32 Display) {Emblem=Value; TabardDisplay=Display; HasTabardPreview=true; Dirty=true;}
    void ReleaseActor();
    bool Rebuild(UWorld* World,FWowLuaContext& Context,FMpqManager* Mpq,FWowAssetCache* Cache,bool Portrait=false);
    AActor* GetActor() const { return Actor.Get(); }
    static int32 SlotForType(uint32 InventoryType);
    uint64 Guid=0;
    bool Dirty=true;
private:
    friend class FHudDressUpWeaponPreview;

    struct FItemOverride
    {
        uint32 Entry = 0;
        uint32 InventoryType = 0;
    };

    TMap<int32, uint32> PreviewItems(const FWowPlayerEntity& Player) const;

    bool Undressed=false;
    TMap<int32, FItemOverride> Overrides;
    TWeakObjectPtr<AActor> Actor;
    uint32 SourceHash=0;
    uint32 CreatureDisplay=0;
    bool HasTabardPreview=false;
    FWowGuildEmblem Emblem;
    uint32 TabardDisplay=0;
};
