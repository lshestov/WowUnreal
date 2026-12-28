#pragma once
#include "CoreMinimal.h"

class FWowFrameManager;
struct FWowLuaContext;
class UWorld;
struct FWowGuildEmblem;
struct FReferenceSkeleton;

/** Independent full-body model views and cached still unit portraits. */
class FWowUiModelRenderer
{
public:
    FWowUiModelRenderer(FWowFrameManager& Frames,FWowLuaContext& Context);
    ~FWowUiModelRenderer();
    void Portrait(const FString& Name,class UImage* Image,uint64 Guid);
    void Model(int64 Handle,uint64 Guid);
    void CreatureModel(int64 Handle, uint32 Display);
    void CreatureModelEntry(int64 Handle, uint32 Entry);
    void Facing(int64 Handle,float Radians);
    void Scale(int64 Handle,float Value);
    void Position(int64 Handle,const FVector& Value);
    void TryOn(int64 Handle,uint32 ItemId,uint32 Type);
    void Dress(int64 Handle,bool Dressed);
    void SetItemModelIcon(int64 Handle,const FString& Icon);
    void PlayItemModelSequence(int64 Handle,uint32 Sequence,int32 Time);
    void Tabard(int64 Handle,const FWowGuildEmblem& Value,uint32 Display);
    void SetAssets(class FMpqManager* InMpq,class FWowAssetCache* InCache) { Mpq=InMpq; Cache=InCache; }
    void Tick(UWorld* World);
    /** Move an authored model-space portrait view with its animated head. */
    static bool TrackPortraitHead(const FReferenceSkeleton& Skeleton,FName Bone,const FTransform& AnimatedHead,FVector& Position,FVector& Target,
        TConstArrayView<FTransform> StandPose={});
private:
    struct FSlot;
    struct FItemModel;
    FItemModel* GetItemModel(int64 Handle);
    void TickItemModels(double Now);
    bool SetPortraitArt(FSlot& Slot,const FString& Art);
    void ShowTemporaryPortrait(FSlot& Slot);
    void SetCreatureDisplay(FSlot& Slot, uint32 Display);
    FWowFrameManager& Frames;
    FWowLuaContext& Context;
    TMap<FString,TUniquePtr<FSlot>> Slots;
    TMap<int64,TUniquePtr<FItemModel>> ItemModels;
    struct FView { float Facing=0,Scale=0; FVector Position=FVector::ZeroVector; };
    TMap<int64,FView> Views;
    class FMpqManager* Mpq=nullptr;
    class FWowAssetCache* Cache=nullptr;
    void Configure(const FString& Key,class UImage* Image,uint64 Guid,int64 Handle,bool Portrait);
};
