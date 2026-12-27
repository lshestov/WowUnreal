#pragma once
#include "CoreMinimal.h"
#include "WowWmoLighting.h"
#include "WowWmoGroundLink.h"

class FMpqManager;
class FWowAssetCache;
class UStaticMesh;
class USceneComponent;
struct FAdtWmoPlacement;
struct FWmoGroupData;
struct FWmoRootData;
class FStaticMeshRenderData;
struct WOWWORLD_API FWowPreparedWmoGroup
{
    int32 Index=INDEX_NONE;
    TSharedPtr<FWmoGroupData> Data;
    FWowWmoVertexLighting Lighting;
    FWowWmoGroundLink GroundLink;
    TUniquePtr<FStaticMeshRenderData> RenderData;
    ~FWowPreparedWmoGroup();
};

/**
 * Renders WMO (World Map Object) buildings.
 * Uses UStaticMesh with Nanite when supported.
 */
class WOWWORLD_API FWowWmoRenderer
{
public:
    /** Spawn a WMO instance at the given placement. Returns the parent actor. */
    static AActor* SpawnWmo(UWorld* World, const FString& WmoPath, const FAdtWmoPlacement& Placement,
                            FMpqManager* Mpq, FWowAssetCache* Cache,AActor* Existing=nullptr,
                            const FWmoRootData* ParsedRoot=nullptr,int32 FirstGroup=0,int32 GroupLimit=MAX_int32,TSharedPtr<FWowPreparedWmoGroup> PreparedGroup=nullptr,
                            const FTransform* WorldTransform=nullptr, bool bGameObject=false);
    static TSharedPtr<FWowPreparedWmoGroup> PrepareGroup(FMpqManager* Mpq,const FString& Path,const FWmoRootData& Root,int32 Index);
    static void SetGameObjectCollision(AActor& Actor, bool bSelectable, bool bSolid);

    /** Query the number of groups in a WMO root file without spawning anything. Returns 0 on failure. */
    static uint32 GetWmoGroupCount(const FString& WmoPath, FMpqManager* Mpq);
    static TArray<int32> GroupLoadOrder(const FWmoRootData& Root,const FVector& ModelPosition);

private:
    /** Construct group filename from root WMO path and group index */
    static FString GetGroupPath(const FString& RootPath, int32 GroupIndex);

    /** Create a UStaticMesh from WMO group geometry with Nanite support */
    static UStaticMesh* CreateStaticMeshFromWmoGroup(const FWmoGroupData& GroupData,
        const FWmoRootData& RootData, const FWowWmoVertexLighting& Lighting, const FString& WmoPath, int32 GroupIdx,
        FMpqManager* Mpq, FWowAssetCache* Cache,FWowPreparedWmoGroup* Prepared=nullptr);
};
