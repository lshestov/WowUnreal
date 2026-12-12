#include "WowGameplayController.h"
#include "Components/BoxComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Coord/WowCoordinate.h"
#include "Engine/StaticMesh.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "Formats/DbcParser.h"
#include "Formats/Dbc/DbcStore.h"
#include "Formats/M2Types.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Mpq/MpqManager.h"
#include "WowAssetCache.h"
#include "WowDoodadManager.h"
#include "WowCharacterBuilder.h"
#include "WowConnectionManager.h"
#include "WowEntity.h"
#include "WowEventSystem.h"
#include "WowM2LightSubsystem.h"
#include "WowM2AnimInstance.h"
#include "WowRuntimeMeshMaterials.h"
#include "WowSkeletalMeshBuilder.h"
#include "WowTerrainMaterial.h"
#include "WowUIManager.h"

DEFINE_LOG_CATEGORY_STATIC(LogWowGameObjectVisuals,Log,All);

namespace
{
const FName VisualTag(TEXT("WowGameObjectVisual"));
constexpr uint32 DespawnSequence = 157; // Original CGGameObject_C_TypeAnimated ANIMSTATE_DESPAWN.
constexpr uint32 InUse = 0x01;
constexpr uint32 Locked = 0x02;
constexpr uint32 InteractCondition = 0x04;
constexpr uint32 NotSelectable = 0x10;
constexpr uint32 QuestActivation = 0x01;
constexpr uint32 SpellEffectOpenLock = 33;
constexpr uint8 ReadyState = 1;
const FName OpenTag(TEXT("WowGameObjectOpen"));

bool MayHavePageText(uint8 Type)
{
    return Type == WowGameObjectType::TEXT_OBJECT || Type == WowGameObjectType::GOOBER;
}

bool IsWorldContainerOrSwitch(uint8 Type)
{
    return Type == WowGameObjectType::CHEST || Type == WowGameObjectType::DOOR || Type == WowGameObjectType::BUTTON;
}

uint32 FindOpenLockSpell(const FWowPacketHandler& Packets, const FIntVector4& Requirement)
{
    const auto& Spells = FDbcStore::Get().Spells();
    const auto Matches = [&Requirement](const FSpellDbcEntry* Spell)
    {
        if (!Spell) return false;
        for (int32 Effect = 0; Effect < 3; ++Effect)
            if (Spell->Effect[Effect] == SpellEffectOpenLock &&
                (Requirement.X == 3 || Spell->EffectMiscValue[Effect] == Requirement.Y))
                return true;
        return false;
    };
    if (Requirement.X == 3)
        return Matches(Spells.GetById(Requirement.Y)) ? Requirement.Y : 0;
    if (Requirement.X != 2) return 0;

    // The basic opening spells are available to all players, independent of their spellbook.
    constexpr uint32 BasicOpeningSpells[] = {3365, 6247, 6477, 6478};
    for (const uint32 Spell : BasicOpeningSpells)
        if (Matches(Spells.GetById(Spell))) return Spell;

    const auto* Player = Packets.EntityManager.GetLocalPlayer();
    if (!Player) return 0;
    const uint32 SkillId = Requirement.Y == 1 ? 633 : Requirement.Y == 2 ? 182 :
        Requirement.Y == 3 ? 186 : Requirement.Y == 19 ? 356 : Requirement.Y == 20 ? 773 : 0;
    if (SkillId)
    {
        bool bHasSkill = false;
        for (int32 Index = 0; Index < 128; ++Index)
        {
            const uint16 Field = PlayerField::SKILL_INFO + Index * 3;
            if ((Player->GetField(Field) & 0xFFFF) != SkillId) continue;
            const uint32 Bonuses = Player->GetField(Field + 2);
            const int32 Rank = (Player->GetField(Field + 1) & 0xFFFF) +
                int16(Bonuses & 0xFFFF) + int16(Bonuses >> 16);
            bHasSkill = Rank >= Requirement.Z;
            break;
        }
        if (!bHasSkill) return 0;
    }
    for (const uint32 Spell : Packets.KnownSpells)
        if (Matches(Spells.GetById(Spell))) return Spell;
    return 0;
}

bool IsOpenActionAllowed(const FWowGameObjectEntity& Entity, int32 Action)
{
    const uint8 State = Entity.GetGameObjectState();
    if (State == 2) return false;
    if (Action == 4) return true;
    if (Action == 2) return State == 0;
    if (State != ReadyState) return false;
    const bool bLocked = (Entity.GetGameObjectFlags() & Locked) != 0;
    return Action == 3 || (Action == 1 && bLocked) || (Action == 0 && !bLocked);
}

USkeletalMesh* GameObjectAnimatedMesh(const FString& Path, const FM2Data& Model, FMpqManager* Mpq, FWowAssetCache* Cache)
{
    FString Key=TEXT("GameObject/") + Path.ToLower();
    Key.ReplaceInline(TEXT("/"),TEXT("\\"));
    if (auto* Cached=Cache->FindSkelMesh(Key)) return Cached;
    const FString Name=FPaths::GetBaseFilename(Path);
    auto* Skeleton=FWowSkeletalMeshBuilder::CreateSkeleton(Model,Name);
    if (!Skeleton) return nullptr;
    TArray<FGeosetSectionInfo> Sections;
    auto* Mesh=FWowSkeletalMeshBuilder::CreateSkeletalMesh(Model,Skeleton,Name,Mpq,Cache,&Sections);
    if (!Mesh) return nullptr;
    if (auto* BaseMaterial=LoadObject<UMaterialInterface>(nullptr,TEXT("/Game/Materials/M_WowCharacter")))
    {
        auto* AlphaMaterial = FWowRuntimeMeshMaterials::GetCreatureAlphaMaterial();
        for (const auto& Section : Sections)
        {
            if (!Mesh->GetMaterials().IsValidIndex(Section.SectionIndex)) continue;
            // Opaque M2 passes can store unrelated data in the BLP alpha channel.
            // Only alpha-tested passes should use the fixed cutout material.
            const auto* Pass = Model.RenderPasses.IsValidIndex(Section.RenderPassIndex)
                ? &Model.RenderPasses[Section.RenderPassIndex] : nullptr;
            const bool bUseCoverage = AlphaMaterial && Pass && Pass->BlendMode != 1;
            auto* Material=UMaterialInstanceDynamic::Create(bUseCoverage ? AlphaMaterial : BaseMaterial,Mesh);
            if (bUseCoverage)
            {
                Material->SetScalarParameterValue(FWowRuntimeMeshMaterials::DisplayOpacityParameter, 1.f);
                Material->SetScalarParameterValue(TEXT("TextureAlphaMode"), Pass->BlendMode == 0 ? 0.f : 2.f);
                Material->SetScalarParameterValue(TEXT("ShowBackfaces"), (Pass->Flags & 4) ? 1.f : 0.f);
            }
            if (Model.TexturePaths.IsValidIndex(Section.TextureIndex))
            {
                const FString& TexturePath=Model.TexturePaths[Section.TextureIndex];
                auto* Texture=FWowTerrainMaterial::LoadBlpTexture(TexturePath,Mpq,Cache);
                if (!Texture && !TexturePath.IsEmpty())
                    Texture=FWowTerrainMaterial::LoadBlpTexture(FPaths::GetPath(Path) / FPaths::GetCleanFilename(TexturePath),Mpq,Cache);
                if (Texture) Material->SetTextureParameterValue(TEXT("BaseTexture"),Texture);
            }
            Mesh->GetMaterials()[Section.SectionIndex].MaterialInterface=Material;
        }
    }
    Cache->CacheSkelMesh(Key,Mesh);
    return Mesh;
}
}

void AWowGameplayController::InteractWithGameObject(const FWowEntity& Entity)
{
    if (!ConnectionManager || !Entity.IsGameObject()) return;
    const auto& Object = static_cast<const FWowGameObjectEntity&>(Entity);
    const uint8 Type = Object.GetGameObjectType();
    const bool bMailbox = Type == WowGameObjectType::MAILBOX;
    if (!bMailbox && !MayHavePageText(Type) && !IsWorldContainerOrSwitch(Type)) return;
    const auto DisplayError = [this](const TCHAR* Key, const TCHAR* Fallback)
    {
        const auto* Events = UIManager ? UIManager->GetEventSystem() : nullptr;
        const FString Message = Events ? Events->ResolveText(Key) : FString();
        FireUIEvent(TEXT("UI_ERROR_MESSAGE"), {Message.IsEmpty() || Message == Key ? FString(Fallback) : Message});
    };
    auto& Packets = ConnectionManager->PacketHandler;
    const auto* Template = Packets.GameObjectTemplates.Find(Entity.Entry);
    if (!bMailbox && !Template)
    {
        Packets.RequestGameObjectTemplate(Entity.Entry, Entity.Guid);
        return;
    }
    if (MayHavePageText(Type) && !Template->PageText()) return;
    const auto* Actor = SpawnedEntityActors.FindRef(Entity.Guid).Get();
    const auto* PlayerPawn = GetPawn().Get();
    const double InteractionRange = (Type == WowGameObjectType::TEXT_OBJECT ? 5.5555553 : 5.) * FWowCoordinate::SCALE;
    if (!IsValid(Actor) || !PlayerPawn) return;
    if (Actor->GetComponentsBoundingBox(true).ComputeSquaredDistanceToPoint(PlayerPawn->GetActorLocation()) > FMath::Square(InteractionRange))
    {
        DisplayError(TEXT("ERR_USE_TOO_FAR"), TEXT("You are too far away."));
        return;
    }
    const uint32 Flags = Object.GetGameObjectFlags();
    if ((Flags & NotSelectable) ||
        ((Flags & InteractCondition) && !(Object.GetField(GameObjectField::DYNAMIC) & QuestActivation)))
    {
        DisplayError(TEXT("ERR_USE_CANT_OPEN"), TEXT("You can't open that."));
        return;
    }
    if (Flags & InUse)
    {
        DisplayError(Type == WowGameObjectType::CHEST ? TEXT("ERR_CHEST_IN_USE") : TEXT("ERR_USE_OBJECT_MOVING"),
            TEXT("That object is in use."));
        return;
    }
    if (bMailbox)
    {
        UE_LOG(LogWowGameObjectVisuals, Log, TEXT("Opening mailbox guid=%llu entry=%u"), Entity.Guid, Entity.Entry);
        ShowMailbox(static_cast<int64>(Entity.Guid));
    }
    else if (Type == WowGameObjectType::TEXT_OBJECT)
    {
        Packets.ReadWorldItemText(Entity.Guid);
    }
    else
    {
        const uint32 LockId = Template->Data[Type == WowGameObjectType::DOOR || Type == WowGameObjectType::BUTTON ? 1 : 0];
        uint32 OpeningSpell = 0;
        if (LockId)
        {
            CacheWorldResources();
            if (!bReadGameObjectLocks && CachedMpq)
            {
                TArray<uint8> Bytes;
                FDbcParser Table;
                if (CachedMpq->ReadFile(TEXT("DBFilesClient\\Lock.dbc"), Bytes) && Table.Parse(Bytes) && Table.GetFieldCount() >= 33)
                {
                    for (uint32 Row = 0; Row < Table.GetRecordCount(); ++Row)
                    {
                        auto& Requirements = GameObjectLocks.FindOrAdd(Table.GetUInt(Row, 0));
                        for (uint32 Slot = 0; Slot < 8; ++Slot)
                            if (const uint32 Kind = Table.GetUInt(Row, 1 + Slot))
                                Requirements.Emplace(Kind, Table.GetUInt(Row, 9 + Slot), Table.GetUInt(Row, 17 + Slot), Table.GetUInt(Row, 25 + Slot));
                    }
                    bReadGameObjectLocks = true;
                }
            }
            if (const auto* Requirements = GameObjectLocks.Find(LockId))
            {
                for (const auto& Requirement : *Requirements)
                {
                    if (IsOpenActionAllowed(Object, Requirement.W))
                        OpeningSpell = FindOpenLockSpell(Packets, Requirement);
                    if (OpeningSpell) break;
                }
            }
            if (!OpeningSpell)
            {
                DisplayError(Type == WowGameObjectType::DOOR ? TEXT("ERR_DOOR_LOCKED") : TEXT("ERR_USE_CANT_OPEN"), TEXT("That object is locked."));
                return;
            }
        }
        else if (Flags & Locked)
        {
            DisplayError(Type == WowGameObjectType::DOOR ? TEXT("ERR_DOOR_LOCKED") : TEXT("ERR_USE_CANT_OPEN"), TEXT("That object is locked."));
            return;
        }
        UE_LOG(LogWowGameObjectVisuals, Log, TEXT("gameobject-use guid=%llu entry=%u lock=%u spell=%u"), Entity.Guid, Entity.Entry, LockId, OpeningSpell);
        if (OpeningSpell) ConnectionManager->SendGameObjectOpenLock(OpeningSpell, Entity.Guid);
        else ConnectionManager->SendGameObjectUse(static_cast<int64>(Entity.Guid));
    }
    ConnectionManager->ReportGameObjectUse(Entity.Guid);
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
    const bool IsContainerOrSwitch = IsWorldContainerOrSwitch(Type);
    const bool NeedsTemplate = MayHavePageText(Type) || IsContainerOrSwitch;
    const auto* Template = ConnectionManager && NeedsTemplate
        ? ConnectionManager->PacketHandler.GameObjectTemplates.Find(Entity.Entry) : nullptr;
    if (ConnectionManager && NeedsTemplate && !Template)
        ConnectionManager->RequestGameObjectTemplate(Entity.Entry, Entity.Guid);
    const bool IsReadable = Template && Template->PageText();
    const bool IsSelectable = (IsMailbox || IsReadable || IsContainerOrSwitch) && !(Entity.GetGameObjectFlags() & NotSelectable);
    const bool HasVisual=DisplayId!=0 && (IsMailbox || IsReadable || IsContainerOrSwitch || Type==SpellFocusType || IsDuelArbiter);
    const bool bStartOpen = Template && (Type == WowGameObjectType::DOOR || Type == WowGameObjectType::BUTTON) && Template->Data[0];
    const bool bOpen = (Entity.GetGameObjectState() != ReadyState) != bStartOpen;
    const FName DisplayTag=HasVisual ? FName(*FString::Printf(TEXT("WowGameObjectDisplay_%u_%u"),uint32(Type),DisplayId)) : NAME_None;
    const FVector Position=FWowCoordinate::WowToUE(Entity.Movement.Position);
    const float Scale=FMath::IsFinite(Entity.Scale) && Entity.Scale>0 ? Entity.Scale : 1.f;
    const bool HasTransform=!Position.ContainsNaN() && FMath::IsFinite(Entity.Movement.Orientation);
    // Both M2 builders map local forward (+X) to Unreal +Y. Network facing
    // zero points along Unreal +X, as it does for the transport M2 display.
    const FTransform Transform(FRotator(0,HasTransform ? -90.0 - FMath::RadiansToDegrees(Entity.Movement.Orientation) : 0,0),
        HasTransform ? Position : FVector::ZeroVector,FVector(Scale));
    if(IsValid(ExistingActor))
    {
        if(!ExistingActor->ActorHasTag(VisualTag)) return;
        if(HasVisual && ExistingActor->ActorHasTag(DisplayTag))
        {
            if(HasTransform && !ExistingActor->GetActorTransform().Equals(Transform))
                ExistingActor->SetActorTransform(Transform);
            ExistingActor->SetActorEnableCollision(IsSelectable);
            if (IsContainerOrSwitch && (Template || Type == WowGameObjectType::CHEST))
                SyncGameObjectAnimation(Entity, *ExistingActor, bOpen, false);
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
    const bool bHasAnimation = Model->AnimationTracks.ContainsByPredicate([IsContainerOrSwitch](const FM2AnimationData& Clip)
    {
        return (Clip.AnimationId == DespawnSequence ||
            (IsContainerOrSwitch && Clip.AnimationId >= 146 && Clip.AnimationId <= 149)) && !Clip.BoneTracks.IsEmpty();
    });
    auto* SkeletalMesh=bHasAnimation ? GameObjectAnimatedMesh(*Path,*Model,CachedMpq,CachedAssetCache) : nullptr;
    auto* StaticMesh=SkeletalMesh ? nullptr : FWowDoodadManager::GetOrCreateStaticMesh(*Path,CachedMpq,CachedAssetCache);
    if(Type!=SpellFocusType && !SkeletalMesh && !StaticMesh) return;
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
    if(IsMailbox || IsReadable || IsContainerOrSwitch)
    {
        const FBox Bounds=SkeletalMesh ? SkeletalMesh->GetBounds().GetBox() : StaticMesh->GetBoundingBox();
        auto* Selection=NewObject<UBoxComponent>(Actor,TEXT("GameObjectSelection"));
        Actor->AddInstanceComponent(Selection);
        Selection->SetupAttachment(Mesh);
        Selection->SetRelativeLocation(Bounds.GetCenter());
        const FVector Extent = Bounds.GetExtent();
        Selection->SetBoxExtent(Extent.ComponentMax(FVector(12.)));
        Selection->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
        Selection->SetCollisionObjectType(ECC_Pawn);
        Selection->SetCollisionResponseToAllChannels(ECR_Ignore);
        Selection->SetCollisionResponseToChannel(ECC_Visibility,ECR_Block);
        Selection->SetGenerateOverlapEvents(false);
        Selection->SetCanEverAffectNavigation(false);
        Selection->RegisterComponent();
    }
    SpawnedEntityActors.Add(Entity.Guid,Actor);
    if (IsContainerOrSwitch && (Template || Type == WowGameObjectType::CHEST))
        SyncGameObjectAnimation(Entity, *Actor, bOpen, true);
    StartGameObjectDespawn(Entity,*Actor);
    UE_LOG(LogWowGameObjectVisuals,Log,TEXT("%s visual guid=%llu entry=%u display=%u model=%s"),
        IsMailbox?TEXT("Mailbox"):IsReadable?TEXT("Readable object"):IsContainerOrSwitch?TEXT("World object"):IsDuelArbiter?TEXT("Duel arbiter"):TEXT("Spell focus"),
        Entity.Guid,Entity.Entry,DisplayId,**Path);
}

void AWowGameplayController::SyncGameObjectAnimation(const FWowGameObjectEntity& Entity, AActor& Actor, bool bOpen, bool bInitial)
{
    static const FName InitializedTag(TEXT("WowGameObjectStateInitialized"));
    bInitial |= !Actor.ActorHasTag(InitializedTag);
    if (!bInitial && bOpen == Actor.ActorHasTag(OpenTag)) return;
    Actor.Tags.AddUnique(InitializedTag);
    if (bOpen) Actor.Tags.AddUnique(OpenTag);
    else Actor.Tags.Remove(OpenTag);

    auto* Animation = FWowCharacterBuilder::GetAnimationController(&Actor);
    auto* Runtime = Animation ? Animation->GetRuntimeInstance() : nullptr;
    if (Runtime && Runtime->GetM2AnimationId() != int32(DespawnSequence))
    {
        const int32 Stable = bOpen ? 149 : 147;
        const int32 Transition = bOpen ? 148 : 146;
        if ((bInitial || !Runtime->PlayM2Animation(Transition, false)) && !Runtime->PlayM2Animation(Stable, true))
            Runtime->PlayM2Animation(Transition, false);
    }
    UE_LOG(LogWowGameObjectVisuals, Log, TEXT("gameobject-state guid=%llu entry=%u state=%u open=%d"),
        Entity.Guid, Entity.Entry, Entity.GetGameObjectState(), bOpen);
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
