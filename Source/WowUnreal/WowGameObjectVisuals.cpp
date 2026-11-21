#include "WowGameplayController.h"
#include "Components/StaticMeshComponent.h"
#include "Coord/WowCoordinate.h"
#include "Engine/World.h"
#include "Formats/DbcParser.h"
#include "Formats/M2Types.h"
#include "Mpq/MpqManager.h"
#include "WowDoodadManager.h"
#include "WowEntity.h"
#include "WowM2LightSubsystem.h"

DEFINE_LOG_CATEGORY_STATIC(LogWowGameObjectVisuals,Log,All);

void AWowGameplayController::SyncSpellFocusVisual(const FWowGameObjectEntity& Entity)
{
    constexpr uint8 SpellFocusType=8;
    static const FName VisualTag(TEXT("WowSpellFocusVisual"));
    auto* ExistingActor=SpawnedEntityActors.FindRef(Entity.Guid).Get();
    const uint32 DisplayId=Entity.GetGameObjectDisplayId();
    const bool IsSpellFocus=Entity.GetGameObjectType()==SpellFocusType && DisplayId!=0;
    const FName DisplayTag=IsSpellFocus ? FName(*FString::Printf(TEXT("WowSpellFocusDisplay_%u"),DisplayId)) : NAME_None;
    const FVector Position=FWowCoordinate::WowToUE(Entity.Movement.Position);
    const float Scale=FMath::IsFinite(Entity.Scale) && Entity.Scale>0 ? Entity.Scale : 1.f;
    const bool HasTransform=!Position.ContainsNaN() && FMath::IsFinite(Entity.Movement.Orientation);
    const FTransform Transform(FRotator(0,HasTransform ? -FMath::RadiansToDegrees(Entity.Movement.Orientation) : 0,0),
        HasTransform ? Position : FVector::ZeroVector,FVector(Scale));
    if(IsValid(ExistingActor))
    {
        if(!ExistingActor->ActorHasTag(VisualTag)) return;
        if(IsSpellFocus && ExistingActor->ActorHasTag(DisplayTag))
        {
            if(HasTransform && !ExistingActor->GetActorTransform().Equals(Transform))
                ExistingActor->SetActorTransform(Transform);
            return;
        }
        ExistingActor->Destroy();
        SpawnedEntityActors.Remove(Entity.Guid);
    }
    if(!IsSpellFocus || !HasTransform) return;

    CacheWorldResources();
    auto* World=GetWorld();
    if(!World || !CachedMpq || !CachedAssetCache) return;
    if(!bReadGameObjectDisplayModels)
    {
        TArray<uint8> Bytes;
        FDbcParser DisplayTable;
        if(CachedMpq->ReadFile(TEXT("DBFilesClient\\GameObjectDisplayInfo.dbc"),Bytes) &&
            DisplayTable.Parse(Bytes) && DisplayTable.GetFieldCount()>=2)
        {
            bReadGameObjectDisplayModels=true;
            for(uint32 Row=0;Row<DisplayTable.GetRecordCount();++Row)
            {
                FString Path=DisplayTable.GetString(Row,1);
                if(Path.EndsWith(TEXT(".mdx")) || Path.EndsWith(TEXT(".mdl")))
                {
                    Path.LeftChopInline(4);
                    Path+=TEXT(".m2");
                }
                if(Path.EndsWith(TEXT(".m2"))) GameObjectDisplayModels.Add(DisplayTable.GetUInt(Row,0),MoveTemp(Path));
            }
        }
    }
    const FString* Path=GameObjectDisplayModels.Find(DisplayId);
    if(!Path) return;

    // Only spell focuses with an authored visual effect are handled here.
    // Their network lifecycle is unchanged and their meshes do not affect interaction or movement.
    const auto Model=FWowDoodadManager::GetOrParseM2(*Path,CachedMpq);
    if(!Model || Model->ParticleEmitters.IsEmpty()) return;
    auto* Lights=World->GetSubsystem<UWowM2LightSubsystem>();
    if(!Lights) return;
    auto* Actor=World->SpawnActor<AActor>();
    if(!Actor) return;

    auto* Mesh=NewObject<UStaticMeshComponent>(Actor);
    Actor->AddInstanceComponent(Mesh);
    Actor->SetRootComponent(Mesh);
    Actor->SetActorEnableCollision(false);
    Mesh->SetMobility(EComponentMobility::Movable);
    Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Mesh->SetCanEverAffectNavigation(false);
    Mesh->SetStaticMesh(FWowDoodadManager::GetOrCreateStaticMesh(*Path,CachedMpq,CachedAssetCache));
    Mesh->RegisterComponent();
    Actor->SetActorTransform(Transform);
    Actor->Tags.Add(VisualTag);
    Actor->Tags.Add(DisplayTag);
    Lights->RegisterWorldEmitters(Mesh,Model,*Path,CachedMpq,CachedAssetCache);
    SpawnedEntityActors.Add(Entity.Guid,Actor);
    UE_LOG(LogWowGameObjectVisuals,Log,TEXT("Spell focus visual guid=%llu entry=%u display=%u model=%s"),
        Entity.Guid,Entity.Entry,DisplayId,**Path);
}
