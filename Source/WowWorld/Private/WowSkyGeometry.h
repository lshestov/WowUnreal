#pragma once

#include "CoreMinimal.h"

#if !UE_BUILD_SHIPPING
#include "Math/Box.h"
#include "UObject/WeakObjectPtrTemplates.h"

class AActor;
class AWowTerrainTile;
class AWowWorldManager;
class UWorld;
class UProceduralMeshComponent;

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

        struct FPendingDoodad
        {
            FBox EyeBounds;
            int32 JobIndex;
        };

        struct FPendingDoodadJob
        {
            FBox EyeBounds{ForceInit};
            TArray<FBox, TInlineAllocator<1>> Instances;
        };

        struct FCollisionCook
        {
            TWeakObjectPtr<UProceduralMeshComponent> Component;
            FBox EyeBounds;
        };

        struct FTileWork
        {
            FBox DoodadRegion{ForceInit};
            TArray<FPendingDoodadJob> DoodadJobs;
            TArray<FPendingDoodad, TInlineAllocator<4>> Doodads;
            TArray<FCollisionCook, TInlineAllocator<4>> Cooks;
            uint32 BuildRevision = 0;
            int32 DoodadJobCount = INDEX_NONE;
            int32 CollisionScanCount = INDEX_NONE;
            int32 FirstUnknownJob = INDEX_NONE;
            FString UnknownModel;
            double NextUnknownCheck = 0.;
        };

        EStatus EvaluateTile(AWowTerrainTile& Tile, const FVector& Eye);
        static void BuildDoodadCandidates(const AWowTerrainTile& Tile, FTileWork& Work, const FVector& Eye);
        FTiles WorkTiles;
        TMap<TWeakObjectPtr<AWowTerrainTile>, FTileWork> TileWork;

        void UpdatePlacements(AWowWorldManager& World, const FVector& AdtEye, FTiles&& Tiles);
        TWeakObjectPtr<AWowWorldManager> PreviousWorld;
        uint32 PreviousGeneration = 0;
        FBox PreviousEyeRegion{ForceInit};
        FTiles PreviousTiles;
        TArray<FPlacement, TInlineAllocator<4>> Placements;
    };
}
#endif
