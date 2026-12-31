#pragma once

#include "CoreMinimal.h"

#if !UE_BUILD_SHIPPING
#include "Math/Box.h"
#include "UObject/WeakObjectPtrTemplates.h"

class AActor;
class AWowTerrainTile;
class AWowWorldManager;
class UWorld;

namespace WowSkyGeometry
{
    inline constexpr double RoofTraceCm = 50000.0;
    enum class EStatus : uint8 { Ready, WorldUnavailable, Terrain, Doodads, TileCollision, Wmo };
    bool IsCoveredEye(UWorld& World, const FVector& Eye, uint32 MapId);

    struct FSample
    {
        EStatus Evaluate(AWowWorldManager& World, const FVector& Eye);

    private:
        using FTiles = TArray<TWeakObjectPtr<AWowTerrainTile>, TInlineAllocator<9>>;
        struct FPlacement
        {
            TWeakObjectPtr<AWowTerrainTile> Tile;
            uint32 Id = 0;
            FVector Origin;
            FBox EyeBounds{ForceInit};
            FString PathKey;
            TWeakObjectPtr<AActor> Actor;
            bool bCollisionReady = false;
        };

        void UpdatePlacements(AWowWorldManager& World, const FVector& AdtEye, FTiles&& Tiles);
        TWeakObjectPtr<AWowWorldManager> PreviousWorld;
        uint32 PreviousGeneration = 0;
        FBox PreviousEyeRegion{ForceInit};
        FTiles PreviousTiles;
        TArray<FPlacement, TInlineAllocator<4>> Placements;
    };
}
#endif
