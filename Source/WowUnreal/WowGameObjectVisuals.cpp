#include "WowGameplayController.h"
#include "Components/BoxComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Coord/WowCoordinate.h"
#include "Engine/StaticMesh.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"
#include "Formats/DbcParser.h"
#include "Formats/M2Types.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Mpq/MpqManager.h"
#include "WowAssetCache.h"
#include "WowDoodadManager.h"
#include "WowCharacterBuilder.h"
#include "WowConnectionManager.h"
#include "WowEntity.h"
#include "WowM2LightSubsystem.h"
#include "WowM2AnimInstance.h"
#include "WowSkeletalMeshBuilder.h"

DEFINE_LOG_CATEGORY_STATIC(LogWowGameObjectVisuals,Log,All);

namespace
{
const FName VisualTag(TEXT("WowGameObjectVisual"));
constexpr uint32 DespawnSequence = 157; // Original CGGameObject_C_TypeAnimated ANIMSTATE_DESPAWN.

bool MayHavePageText(uint8 Type)
{
    return Type == WowGameObjectType::TEXT_OBJECT || Type == WowGameObjectType::GOOBER;
}

USkeletalMesh* GameObjectAnimatedMesh(const FString& Path, const FM2Data& Model, FMpqManager* Mpq, FWowAssetCache* Cache)
{
    FString Key=Path.ToLower();
    Key.ReplaceInline(TEXT("/"),TEXT("\\"));
    if (auto* Cached=Cache->FindSkelMesh(Key)) return Cached;
    const FString Name=FPaths::GetBaseFilename(Path);
    auto* Skeleton=FWowSkeletalMeshBuilder::CreateSkeleton(Model,Name);
    if (!Skeleton) return nullptr;
    auto* Mesh=FWowSkeletalMeshBuilder::CreateSkeletalMesh(Model,Skeleton,Name,Mpq,Cache);
    if (Mesh) Cache->CacheSkelMesh(Key,Mesh);
    return Mesh;
}
}

void AWowGameplayController::InteractWithGameObject(const FWowEntity& Entity)
{
    const uint8 Type = Entity.GetFieldByte(GameObjectField::BYTES_1, 1);
    const bool bMailbox = Type == WowGameObjectType::MAILBOX;
    if (!ConnectionManager || (!bMailbox && !MayHavePageText(Type))) return;
    const auto* Actor = SpawnedEntityActors.FindRef(Entity.Guid).Get();
    const auto* PlayerPawn = GetPawn().Get();
    const double InteractionRange = (Type == WowGameObjectType::TEXT_OBJECT ? 5.5555553 : 5.) * FWowCoordinate::SCALE;
    if (!IsValid(Actor) || !PlayerPawn || FVector::DistSquared(PlayerPawn->GetActorLocation(), Actor->GetActorLocation()) > FMath::Square(InteractionRange)) return;
    if (bMailbox)
    {
        UE_LOG(LogWowGameObjectVisuals, Log, TEXT("Opening mailbox guid=%llu entry=%u"), Entity.Guid, Entity.Entry);
        ShowMailbox(static_cast<int64>(Entity.Guid));
        return;
    }
    auto& Packets = ConnectionManager->PacketHandler;
    const auto* Template = Packets.GameObjectTemplates.Find(Entity.Entry);
    if (!Template || !Template->PageText()) return;
    if (Type == WowGameObjectType::TEXT_OBJECT) Packets.ReadWorldItemText(Entity.Guid);
    else ConnectionManager->SendGameObjectUse(static_cast<int64>(Entity.Guid));
}

void AWowGameplayController::SyncGameObjectVisual(const FWowGameObjectEntity& Entity)
{
    constexpr uint8 SpellFocusType=8;
    constexpr uint8 DuelArbiterType=16;
    auto* ExistingActor=SpawnedEntityActors.FindRef(Entity.Guid).Get();
    const uint32 DisplayId=Entity.GetGameObjectDisplayId();
    const uint8 Type=Entity.GetGameObjectType();
    if (Entity.IsTransportSurface())
    {
        SyncTransportRoute(Entity);
        return;
    }
    const bool IsMailbox=Type==WowGameObjectType::MAILBOX;
    const bool IsDuelArbiter=Type==DuelArbiterType;
    const auto* Template = ConnectionManager && MayHavePageText(Type)
        ? ConnectionManager->PacketHandler.GameObjectTemplates.Find(Entity.Entry) : nullptr;
    if (ConnectionManager && MayHavePageText(Type) && !Template)
        ConnectionManager->RequestGameObjectTemplate(Entity.Entry, Entity.Guid);
    const bool IsReadable = Template && Template->PageText();
    const bool IsSelectable = IsMailbox || IsReadable;
    const bool HasVisual=DisplayId!=0 && (IsSelectable || Type==SpellFocusType || IsDuelArbiter);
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
            StartGameObjectDespawn(Entity, *ExistingActor);
            return;
        }
        ExistingActor->Destroy();
        SpawnedEntityActors.Remove(Entity.Guid);
        AppliedGameObjectDespawnRevisions.Remove(Entity.Guid);
    }
    if(!HasVisual || !HasTransform) return;

    CacheWorldResources();
    auto* World=GetWorld();
    if(!World || !CachedMpq || !CachedAssetCache) return;
    ReadGameObjectDisplayModels();
    const FString* Path=GameObjectDisplayModels.Find(DisplayId);
    if(!Path || !Path->EndsWith(TEXT(".m2"))) return;

    const auto Model=FWowDoodadManager::GetOrParseM2(*Path,CachedMpq);
    if(!Model || (Type==SpellFocusType && Model->ParticleEmitters.IsEmpty())) return;
    const bool bHasDespawn = Model->AnimationTracks.ContainsByPredicate([](const FM2AnimationData& Clip)
    {
        return Clip.AnimationId == DespawnSequence && Clip.Duration && !Clip.BoneTracks.IsEmpty();
    });
    auto* SkeletalMesh=bHasDespawn ? GameObjectAnimatedMesh(*Path,*Model,CachedMpq,CachedAssetCache) : nullptr;
    auto* StaticMesh=SkeletalMesh ? nullptr : FWowDoodadManager::GetOrCreateStaticMesh(*Path,CachedMpq,CachedAssetCache);
    if((IsSelectable || IsDuelArbiter) && !SkeletalMesh && !StaticMesh) return;
    auto* Lights=World->GetSubsystem<UWowM2LightSubsystem>();
    if(Type==SpellFocusType && !Lights) return;
    auto* Actor=World->SpawnActor<AActor>();
    if(!Actor) return;

    UMeshComponent* Mesh=nullptr;
    if (SkeletalMesh)
    {
        auto* AnimatedMesh=NewObject<USkeletalMeshComponent>(Actor);
        AnimatedMesh->SetSkeletalMesh(SkeletalMesh);
        Mesh=AnimatedMesh;
    }
    else
    {
        auto* StaticDisplay=NewObject<UStaticMeshComponent>(Actor);
        StaticDisplay->SetStaticMesh(StaticMesh);
        Mesh=StaticDisplay;
    }
    Actor->AddInstanceComponent(Mesh);
    Actor->SetRootComponent(Mesh);
    Actor->SetActorEnableCollision(IsSelectable);
    Mesh->SetMobility(EComponentMobility::Movable);
    Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Mesh->SetCanEverAffectNavigation(false);
    Mesh->RegisterComponent();
    Actor->SetActorTransform(Transform);
    Actor->Tags.Add(VisualTag);
    Actor->Tags.Add(DisplayTag);
    if(Lights) Lights->RegisterWorldEmitters(Mesh,Model,*Path,CachedMpq,CachedAssetCache);
    if (auto* AnimatedMesh=Cast<USkeletalMeshComponent>(Mesh))
    {
        auto* Animation=NewObject<UWowAnimationController>(Actor);
        Actor->AddInstanceComponent(Animation);
        Animation->RegisterComponent();
        Animation->InitializeRuntime(AnimatedMesh,Model);
    }
    if(IsSelectable)
    {
        const FBox Bounds=SkeletalMesh ? SkeletalMesh->GetBounds().GetBox() : StaticMesh->GetBoundingBox();
        auto* Selection=NewObject<UBoxComponent>(Actor,TEXT("GameObjectSelection"));
        Actor->AddInstanceComponent(Selection);
        Selection->SetupAttachment(Mesh);
        Selection->SetRelativeLocation(Bounds.GetCenter());
        const FVector Extent = Bounds.GetExtent();
        Selection->SetBoxExtent(IsReadable ? FVector(FMath::Max(Extent.X, 12.), FMath::Max(Extent.Y, 12.), FMath::Max(Extent.Z, 12.)) : Extent);
        Selection->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
        Selection->SetCollisionObjectType(ECC_Pawn);
        Selection->SetCollisionResponseToAllChannels(ECR_Ignore);
        Selection->SetCollisionResponseToChannel(ECC_Visibility,ECR_Block);
        Selection->SetGenerateOverlapEvents(false);
        Selection->SetCanEverAffectNavigation(false);
        Selection->RegisterComponent();
    }
    SpawnedEntityActors.Add(Entity.Guid,Actor);
    StartGameObjectDespawn(Entity,*Actor);
    UE_LOG(LogWowGameObjectVisuals,Log,TEXT("%s visual guid=%llu entry=%u display=%u model=%s"),
        IsMailbox?TEXT("Mailbox"):IsReadable?TEXT("Readable object"):IsDuelArbiter?TEXT("Duel arbiter"):TEXT("Spell focus"),Entity.Guid,Entity.Entry,DisplayId,**Path);
}

void AWowGameplayController::ReadGameObjectDisplayModels()
{
    if (bReadGameObjectDisplayModels || !CachedMpq) return;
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
            if(Path.EndsWith(TEXT(".m2")) || Path.EndsWith(TEXT(".wmo"))) GameObjectDisplayModels.Add(DisplayTable.GetUInt(Row,0),MoveTemp(Path));
        }
    }
}

void AWowGameplayController::StartGameObjectDespawn(const FWowGameObjectEntity& Entity, AActor& Actor)
{
    if (!Entity.DespawnAnimationRevision || AppliedGameObjectDespawnRevisions.FindRef(Entity.Guid) == Entity.DespawnAnimationRevision) return;
    auto* Animation=FWowCharacterBuilder::GetAnimationController(&Actor);
    if (!Animation) return;
    const float Duration=Animation->PlayEmoteSequence(DespawnSequence);
    if (Duration <= 0.0f) return;
    AppliedGameObjectDespawnRevisions.Add(Entity.Guid,Entity.DespawnAnimationRevision);
    static const bool bAuditEnabled=FParse::Param(FCommandLine::Get(),TEXT("WowPacketAudit"));
    if (bAuditEnabled)
        UE_LOG(LogWowGameObjectVisuals, Log, TEXT("gameobject-despawn entry=%u animation=%u duration-ms=%d"),
            Entity.Entry, DespawnSequence, FMath::RoundToInt(Duration * 1000.0f));
}

bool AWowGameplayController::RetireGameObjectVisual(AActor& Actor)
{
    if (!Actor.ActorHasTag(VisualTag)) return false;
    const auto* Animation=FWowCharacterBuilder::GetAnimationController(&Actor);
    const auto* Runtime=Animation ? Animation->GetRuntimeInstance() : nullptr;
    if (!Runtime || Runtime->GetM2AnimationId() != int32(DespawnSequence)) return false;
    const float Remaining=Runtime->GetM2Duration() - Runtime->GetM2Time();
    if (Remaining <= 0.0f) return false;
    // The server may remove the interactive entity in the same update as the animation order.
    // The detached cosmetic finishes only the remaining authored time and cannot be targeted.
    Actor.SetActorEnableCollision(false);
    Actor.SetLifeSpan(Remaining);
    RetiringGameObjectVisuals.RemoveAll([](const auto& Item) { return !Item.IsValid(); });
    RetiringGameObjectVisuals.Add(&Actor);
    return true;
}

void AWowGameplayController::ClearRetiringGameObjectVisuals()
{
    for (const auto& Item : RetiringGameObjectVisuals)
        if (auto* Actor=Item.Get()) Actor->Destroy();
    RetiringGameObjectVisuals.Reset();
    AppliedGameObjectDespawnRevisions.Reset();
}

#if WITH_DEV_AUTOMATION_TESTS
#include "Engine/Engine.h"
#include "Misc/AutomationTest.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowGameObjectDespawnVisual, "WowUnreal.Animation.GameObjectDespawnVisual",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowGameObjectDespawnVisual::RunTest(const FString&)
{
    FString DataPath;
    FMpqManager Mpq;
    if (!FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath) || !Mpq.Initialize(DataPath))
    {
        AddError(TEXT("Supply -wowdata=<original Data directory>"));
        return false;
    }
    FWowAssetCache Cache;
    auto* World=UWorld::CreateWorld(EWorldType::Game,false);
    if (!World) { AddError(TEXT("Test world could not be created")); return false; }
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    auto* Controller=World->SpawnActor<AWowGameplayController>();
    Controller->CachedMpq=&Mpq;
    Controller->CachedAssetCache=&Cache;
    const TStrongObjectPtr<UWowConnectionManager> Net(NewObject<UWowConnectionManager>());
    auto& Handler=Net->PacketHandler;
    Handler.EntityManager.OnEntityUpdated.AddLambda([Controller](const FWowEntity& Entity)
    {
        if (Entity.IsGameObject()) Controller->SyncGameObjectVisual(static_cast<const FWowGameObjectEntity&>(Entity));
    });
    Handler.EntityManager.OnEntityDestroyed.AddUObject(Controller,&AWowGameplayController::OnEntityDestroyed);
    constexpr uint64 Guid=0xF11000000A000554ULL;
    auto& Entity=Handler.EntityManager.PromoteToTyped(Guid,WowTypeMask::OBJECT|WowTypeMask::GAMEOBJECT);
    Entity.Entry=21680;
    Entity.SetField(GameObjectField::DISPLAY_ID,787);
    Entity.SetField(GameObjectField::BYTES_1,16u<<8);
    Handler.HandlePacket(WowOpcode::SMSG_GAMEOBJECT_DESPAWN_ANIM,{0x54,0x05,0x00,0x0A,0x00,0x00,0x10,0xF1});
    auto* Actor=Controller->SpawnedEntityActors.FindRef(Guid).Get();
    auto* Animation=FWowCharacterBuilder::GetAnimationController(Actor);
    const auto* Runtime=Animation ? Animation->GetRuntimeInstance() : nullptr;
    if (TestTrue(TEXT("Visible model starts the original two-second 157 as a pending order"), Runtime
        && Runtime->GetM2AnimationId()==int32(DespawnSequence) && FMath::IsNearlyEqual(Runtime->GetM2Duration(),2.f)))
    {
        Handler.HandlePacket(WowOpcode::SMSG_DESTROY_OBJECT,{0x54,0x05,0x00,0x0A,0x00,0x00,0x10,0xF1,0});
        TestTrue(TEXT("Realm removal cannot leave an interactive object while the two-second effect completes"),
            !Handler.EntityManager.Find(Guid) && !Controller->SpawnedEntityActors.Contains(Guid)
            && IsValid(Actor) && !Actor->GetActorEnableCollision() && Actor->GetLifeSpan()>0.0f && Actor->GetLifeSpan()<=2.0f);
    }
    Controller->ClearRetiringGameObjectVisuals();
    World->DestroyWorld(false);
    GEngine->DestroyWorldContext(World);
    return true;
}
#endif
