#pragma once
#include "CoreMinimal.h"
#include "UObject/StrongObjectPtr.h"
class FWowFrameManager;
struct FWowLuaContext;
class UImage;
class UTexture2D;
class UTextureRenderTarget2D;
class UMaterialInstanceDynamic;
class UWorld;
class UCanvas;

/** Original MPQ map art, streamed one texture per tick with a bounded tile cache. */
class FWowUiMapRenderer
{
public:
    FWowUiMapRenderer(FWowFrameManager& Frames,FWowLuaContext& Context);
    void Tick(UWorld* World);
private:
    friend class FHudMinimapWorldEntry;
    struct FTile
    {
        TStrongObjectPtr<UTexture2D> Art;
        uint64 LastUse=0;
    };

    static constexpr int32 TileCapacity=48;
    FWowFrameManager& Frames;
    FWowLuaContext& Context;
    TMap<FString,FString> TileNames;
    TMap<FString,FTile> Tiles;
    uint64 TileUse=0;
    TArray<FString> Pending;
    TStrongObjectPtr<UTextureRenderTarget2D> MiniTarget;
    TMap<int64,TStrongObjectPtr<UTextureRenderTarget2D>> BlobTargets;
    TMap<int64,TWeakObjectPtr<UImage>> BlobImages;
    TStrongObjectPtr<UMaterialInstanceDynamic> MiniMaterial;
    TWeakObjectPtr<UImage> MiniImage;
    double NextDraw=0;
    uint32 DrawnIndoorRoom=0;
    int32 DrawnZoom=INDEX_NONE;
    TOptional<FIntPoint> DrawnOutdoorTile;
    TOptional<uint32> DrawnMap;
    uint64 DrawnPlayer=0;
    bool bMinimapDrawn=false;
    bool bLoadedIndex=false;
    UTexture2D* Texture(const FString& Path);
    UTexture2D* LoadTexture(const FString& Path);
    void DrawQuestBlobs(UWorld* World);
    void DrawIndoor(UCanvas* Canvas,const FVector& Position,float Radius,float Facing,bool bPrimeCurrentRoom);
    void DrawOutdoor(UCanvas* Canvas,const FString& MapName,const FVector2D& Center,float Radius,float Angle,bool bPrimeCurrentTile);
};
