#pragma once
#include "CoreMinimal.h"
#include "WowM2Cache.h"

class FMpqManager;
class FWowAssetCache;
class UStaticMesh;
class USkeletalMesh;
class USkeleton;
class UAnimSequence;
class UStaticMeshComponent;
class USkeletalMeshComponent;
class UInstancedStaticMeshComponent;
struct FAdtDoodadPlacement;
struct FM2Data;
namespace WowSkyGeometry { struct FSample; }

/**
 * Manages M2 doodad placement.
 * Supports both UStaticMeshComponent (per-instance) and HISMC (instanced) modes.
 */
class WOWWORLD_API FWowDoodadManager
{
public:
    /** Parse M2 data from MPQ (cached). Returns shared pointer to parsed data. */
    static TSharedPtr<FM2Data> GetOrParseM2(const FString& M2Path, FMpqManager* Mpq);
    static FWowM2CacheStats GetParsedCacheStats();
#if UE_BUILD_DEVELOPMENT
    static UInstancedStaticMeshComponent* CreateWmoAdditiveAuditGrid(AActor& Owner,
        const FVector& Origin, const FVector& Forward, int32 Count, FMpqManager* Mpq, FWowAssetCache* Cache);
#endif

    /** Spawn doodad instances for a tile as UStaticMeshComponents on the parent actor */
    static void SpawnDoodads(AActor* ParentActor, const TArray<FAdtDoodadPlacement>& Placements,
                             const TArray<FString>& DoodadPaths, FMpqManager* Mpq, FWowAssetCache* Cache);

    /** Spawn a single doodad and return the UStaticMeshComponent (for distance-based streaming) */
    static UStaticMeshComponent* SpawnSingleDoodad(AActor* ParentActor, const FAdtDoodadPlacement& Placement,
                                                    const FString& M2Path, FMpqManager* Mpq, FWowAssetCache* Cache);

    /**
     * Spawn all doodads for a tile using HISMC instancing.
     * Groups placements by M2 model and creates one HISMC per unique model.
     * Returns the created HISMC components (caller owns them).
     */
    static TArray<UInstancedStaticMeshComponent*> SpawnDoodadsInstanced(
        AActor* ParentActor, const TArray<FAdtDoodadPlacement>& Placements,
        const TArray<FString>& DoodadPaths, FMpqManager* Mpq, FWowAssetCache* Cache);

    /** Get or create a UStaticMesh from M2 data (cached in asset cache) */
    static UStaticMesh* GetOrCreateStaticMesh(const FString& M2Path, FMpqManager* Mpq, FWowAssetCache* Cache,
                                           bool bWmoProp = false);

    /** Check if an M2 model should use skeletal mesh (has bones + animation data) */
    static bool ShouldUseSkeletalMesh(const FM2Data& Data);

    /** Get or create a USkeletalMesh from animated M2 data (cached in asset cache) */
    static USkeletalMesh* GetOrCreateSkeletalMesh(const FString& M2Path, FMpqManager* Mpq, FWowAssetCache* Cache);

private:
#if !UE_BUILD_SHIPPING
    friend struct WowSkyGeometry::FSample;
    static TSharedPtr<const FM2Data> FindParsedM2ForSky(const FString& M2Path);
#endif

    /** Cache of parsed M2 data (not UObjects, just geometry) */
    static FWowM2Cache ParsedM2Cache;
    static FCriticalSection CacheLock;

    /** Cache of skeletons per M2 model (shared between mesh and animations) */
    static TMap<FString, TWeakObjectPtr<USkeleton>> SkeletonCache;

    /** Cache of animation sequences per M2 model */
    static TMap<FString, TArray<TWeakObjectPtr<UAnimSequence>>> AnimCache;

    /** Build skin file path from M2 path */
    static FString GetSkinPath(const FString& M2Path);

    /** Load a BLP texture from MPQ, with caching */
    static UTexture2D* LoadBlpTexture(const FString& Path, FMpqManager* Mpq, FWowAssetCache* Cache);

    /** Create a UStaticMesh from M2 geometry data */
    static UStaticMesh* CreateStaticMeshFromM2(const FM2Data& Data, const FString& M2Path,
                                                FMpqManager* Mpq, FWowAssetCache* Cache, bool bUseAlphaKeyMips,
                                                bool bUseBillboardBounds);
};
