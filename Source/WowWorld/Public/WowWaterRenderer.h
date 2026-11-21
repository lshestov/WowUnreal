#pragma once
#include "CoreMinimal.h"

class UStaticMeshComponent;
struct FAdtData;
struct FMH2OInstance;

class WOWWORLD_API FWowWaterRenderer
{
public:
    /** Height in WoW units at a fractional cell coordinate within an eight-by-eight chunk. */
    static TOptional<float> SampleLayer(const FMH2OInstance& Layer, double CellX, double CellY);
	/** Create liquid meshes from authored cells under the terrain tile's root. */
	static TArray<UStaticMeshComponent*> CreateWaterMeshes(
		AActor* Owner, const FAdtData& AdtData, int32 TileX, int32 TileY);
};
