#include "WowGameplayController.h"
#include "Components/BoxComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Coord/WowCoordinate.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Formats/DbcParser.h"
#include "Formats/M2Types.h"
#include "Mpq/MpqManager.h"
#include "WowDoodadManager.h"
#include "WowEntity.h"
#include "WowM2LightSubsystem.h"

DEFINE_LOG_CATEGORY_STATIC(LogWowGameObjectVisuals,Log,All);

void AWowGameplayController::InteractWithGameObject(const FWowEntity& Entity)
{
    if(Entity.GetFieldByte(GameObjectField::BYTES_1,1)!=WowGameObjectType::MAILBOX) return;
    const auto* Mailbox=SpawnedEntityActors.FindRef(Entity.Guid).Get();
    const auto* PlayerPawn=GetPawn().Get();
    constexpr double InteractionRange=5.0*FWowCoordinate::SCALE;
    if(!IsValid(Mailbox) || !PlayerPawn || FVector::DistSquared(PlayerPawn->GetActorLocation(),Mailbox->GetActorLocation())>FMath::Square(InteractionRange))
        return;
    UE_LOG(LogWowGameObjectVisuals,Log,TEXT("Opening mailbox guid=%llu entry=%u"),Entity.Guid,Entity.Entry);
    ShowMailbox(static_cast<int64>(Entity.Guid));
}

void AWowGameplayController::SyncGameObjectVisual(const FWowGameObjectEntity& Entity)
{
    constexpr uint8 SpellFocusType=8;
    static const FName VisualTag(TEXT("WowGameObjectVisual"));
    auto* ExistingActor=SpawnedEntityActors.FindRef(Entity.Guid).Get();
    const uint32 DisplayId=Entity.GetGameObjectDisplayId();
    const uint8 Type=Entity.GetGameObjectType();
    const bool IsMailbox=Type==WowGameObjectType::MAILBOX;
    const bool HasVisual=DisplayId!=0 && (IsMailbox || Type==SpellFocusType);
    const FName DisplayTag=HasVisual ? FName(*FString::Printf(TEXT("WowGameObjectDisplay_%u_%u"),uint32(Type),DisplayId)) : NAME_None;
    const FVector Position=FWowCoordinate::WowToUE(Entity.Movement.Position);
    const float Scale=FMath::IsFinite(Entity.Scale) && Entity.Scale>0 ? Entity.Scale : 1.f;
    const bool HasTransform=!Position.ContainsNaN() && FMath::IsFinite(Entity.Movement.Orientation);
    const FTransform Transform(FRotator(0,HasTransform ? -FMath::RadiansToDegrees(Entity.Movement.Orientation) : 0,0),
        HasTransform ? Position : FVector::ZeroVector,FVector(Scale));
    if(IsValid(ExistingActor))
    {
        if(!ExistingActor->ActorHasTag(VisualTag)) return;
        if(HasVisual && ExistingActor->ActorHasTag(DisplayTag))
        {
            if(HasTransform && !ExistingActor->GetActorTransform().Equals(Transform))
                ExistingActor->SetActorTransform(Transform);
            return;
        }
        ExistingActor->Destroy();
        SpawnedEntityActors.Remove(Entity.Guid);
    }
    if(!HasVisual || !HasTransform) return;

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

    const auto Model=FWowDoodadManager::GetOrParseM2(*Path,CachedMpq);
    if(!Model || (!IsMailbox && Model->ParticleEmitters.IsEmpty())) return;
    auto* StaticMesh=FWowDoodadManager::GetOrCreateStaticMesh(*Path,CachedMpq,CachedAssetCache);
    if(IsMailbox && !StaticMesh) return;
    auto* Lights=World->GetSubsystem<UWowM2LightSubsystem>();
    if(!IsMailbox && !Lights) return;
    auto* Actor=World->SpawnActor<AActor>();
    if(!Actor) return;

    auto* Mesh=NewObject<UStaticMeshComponent>(Actor);
    Actor->AddInstanceComponent(Mesh);
    Actor->SetRootComponent(Mesh);
    Actor->SetActorEnableCollision(IsMailbox);
    Mesh->SetMobility(EComponentMobility::Movable);
    Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Mesh->SetCanEverAffectNavigation(false);
    Mesh->SetStaticMesh(StaticMesh);
    Mesh->RegisterComponent();
    Actor->SetActorTransform(Transform);
    Actor->Tags.Add(VisualTag);
    Actor->Tags.Add(DisplayTag);
    if(Lights) Lights->RegisterWorldEmitters(Mesh,Model,*Path,CachedMpq,CachedAssetCache);
    if(IsMailbox)
    {
        const FBox Bounds=StaticMesh->GetBoundingBox();
        auto* Selection=NewObject<UBoxComponent>(Actor,TEXT("GameObjectSelection"));
        Actor->AddInstanceComponent(Selection);
        Selection->SetupAttachment(Mesh);
        Selection->SetRelativeLocation(Bounds.GetCenter());
        Selection->SetBoxExtent(Bounds.GetExtent());
        Selection->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
        Selection->SetCollisionObjectType(ECC_Pawn);
        Selection->SetCollisionResponseToAllChannels(ECR_Ignore);
        Selection->SetCollisionResponseToChannel(ECC_Visibility,ECR_Block);
        Selection->SetGenerateOverlapEvents(false);
        Selection->SetCanEverAffectNavigation(false);
        Selection->RegisterComponent();
    }
    SpawnedEntityActors.Add(Entity.Guid,Actor);
    UE_LOG(LogWowGameObjectVisuals,Log,TEXT("%s visual guid=%llu entry=%u display=%u model=%s"),
        IsMailbox?TEXT("Mailbox"):TEXT("Spell focus"),Entity.Guid,Entity.Entry,DisplayId,**Path);
}
