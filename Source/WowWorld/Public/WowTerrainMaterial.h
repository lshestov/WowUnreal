#pragma once
#include "CoreMinimal.h"

class FMpqManager;
class FWowAssetCache;
struct FAdtChunkData;
struct FAdtData;

/**
 * Creates terrain materials with multi-layer texture splatting.
 * Each chunk gets a UMaterialInstanceDynamic with up to 4 ground textures
 * and 3 alpha blend maps.
 */
class WOWWORLD_API FWowTerrainMaterial
{
public:
    /**
     * Create a material instance for a terrain chunk.
     * Loads BLP textures from MPQ, creates alpha map textures,
     * and sets them as material parameters.
     */
    static UMaterialInstanceDynamic* CreateChunkMaterial(
        const FAdtChunkData& ChunkData,
        const FAdtData& AdtData,
        FMpqManager* Mpq,
        FWowAssetCache* Cache,
        UObject* Outer);

    /** Get or create the base terrain material (4-layer splat, uses UV0=alpha, UV1=texture) */
    static UMaterial* GetBaseMaterial();
    static UMaterial* GetBatchedMaterial();
    static UTexture2D* CreateAlphaAtlas(const FAdtData& Data,const TArray<FColor>* Prepared=nullptr);
    static UMaterialInstanceDynamic* CreateBatchMaterial(const FAdtChunkData& Chunk,const FAdtData& Data,
        UTexture2D* AlphaAtlas,FMpqManager* Mpq,FWowAssetCache* Cache,UObject* Outer);

    /** Get or create a simple single-texture material for WMOs/doodads (uses UV0 for texture) */
    static UMaterial* GetSimpleObjectMaterial();

    /** Load a BLP texture from MPQ, with caching. Wrap bits 0 and 1 address U and V. */
    static UTexture2D* LoadBlpTexture(const FString& Path, FMpqManager* Mpq, FWowAssetCache* Cache,
        bool bUseAuthoredMips = false, int32 Wrap = 3);

private:
    /** Create a UTexture2D from alpha map data (64x64 grayscale) */
    static UTexture2D* CreateAlphaTexture(const TArray<uint8>& AlphaData, const FString& Name);
};
