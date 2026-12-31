#pragma once
#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "Formats/AdtTypes.h"
#include "WowLiquidSurface.h"
#include "WowTerrainTile.generated.h"

struct FAdtData;
class FMpqManager;
class FWowAssetCache;
class UInstancedStaticMeshComponent;
class URuntimeVirtualTexture;
class UStaticMeshComponent;
struct FWowTerrainGeometry;
namespace WowSkyGeometry { struct FSample; }

UCLASS()
class WOWWORLD_API AWowTerrainTile : public AActor
{
    GENERATED_BODY()
public:
    AWowTerrainTile();
    void BuildFromAdtData(const FAdtData& Data, int32 TX, int32 TY, FMpqManager* Mpq, FWowAssetCache* Cache, TSet<uint32>* SpawnedWmoIds = nullptr,TSharedPtr<FWowTerrainGeometry> Prepared=nullptr,const FString& CacheKey=FString());
    bool WasMeshReused() const {return MeshReused;}
    bool HasPendingDoodads() const {return !PendingDoodads.IsEmpty();}
    bool StreamNextDoodad();
    void ApplyRuntimeVirtualTexture(URuntimeVirtualTexture* RVT);
    FIntPoint GetTileCoord() const { return TileCoord; }
    TOptional<FWowLiquidSurface> FindLiquidSurface(const FVector& Position, bool bSubmerged = false) const;
    TOptional<double> GetOutdoorLiquidSurfaceZ(const FVector& Position) const;

    // ---- Distance-based streaming data ----
    // Parsed placement data stored for deferred spawning
    TArray<FAdtDoodadPlacement> DoodadPlacements;
    TArray<FString> DoodadPaths;
    TArray<FAdtWmoPlacement> WmoPlacements;
    TArray<FString> WmoPaths;

    // Track which placements are currently spawned (legacy per-instance mode)
    UPROPERTY()
    TMap<uint32, TObjectPtr<UStaticMeshComponent>> SpawnedDoodads; // UniqueId -> component

    UPROPERTY()
    TMap<uint32, TObjectPtr<AActor>> SpawnedWmos; // UniqueId -> actor

    /** HISMC components for instanced doodads (one per unique M2 model) */
    UPROPERTY()
    TArray<TObjectPtr<UInstancedStaticMeshComponent>> InstancedDoodads;

    /** Whether this tile's doodads are using HISMC instancing */
    bool bUsesInstancedDoodads = false;

    // Cached pointers for deferred spawning
    FMpqManager* CachedMpq = nullptr;
    FWowAssetCache* CachedCache = nullptr;

    /** Area IDs per chunk (16x16 = 256 entries, row-major: [chunkY * 16 + chunkX]) */
    TArray<uint32> ChunkAreaIds;

private:
    friend class AWowWorldManager;
    friend class FIdleWowSkyLocalGeometry;
    friend class FIdleWowSkyDoodadColumns;
    friend class FIdleWowSkyWmoFailedStartBudget;
    friend struct WowSkyGeometry::FSample;
    friend class FIdleWowOutdoorSwimmingTest;
    friend class FIdleWowSurfaceEffectPhysicsTest;

    UPROPERTY()
    TObjectPtr<USceneComponent> RootScene;

    UPROPERTY()
    TArray<TObjectPtr<UStaticMeshComponent>> ChunkMeshes;

    UPROPERTY()
    TArray<TObjectPtr<UStaticMeshComponent>> WaterMeshes;

    FIntPoint TileCoord;
    TMap<int32, FMH2OChunkData> LiquidChunks;
    bool MeshReused=false;
    TArray<TArray<FAdtDoodadPlacement>> PendingDoodads;
#if !UE_BUILD_SHIPPING
    bool bSkyObjectScanComplete = false;
    uint32 SkyGeometryBuildRevision = 0;
#endif

    UMaterialInterface* GetDefaultTerrainMaterial() const;
};
