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
#include "PhysicsEngine/BodySetup.h"
#include "ProceduralMeshComponent.h"
#include "WowAssetCache.h"
#include "WowDoodadManager.h"
#include "WowCharacterBuilder.h"
#include "WowConnectionManager.h"
#include "WowEntity.h"
#include "WowEventSystem.h"
#include "WowM2LightSubsystem.h"
#include "WowM2AnimInstance.h"
#include "WowM2EmitterComponent.h"
#include "WowRuntimeMeshMaterials.h"
#include "WowSkeletalMeshBuilder.h"
#include "WowTerrainMaterial.h"
#include "WowUIManager.h"
#include "WowWorldCollision.h"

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
const FName SelectionName(TEXT("GameObjectSelection"));
const FName CollisionTag(TEXT("WowGameObjectCollision"));

bool MayHavePageText(uint8 Type)
{
    return Type == WowGameObjectType::TEXT_OBJECT || Type == WowGameObjectType::GOOBER;
}

bool IsWorldContainerOrSwitch(uint8 Type)
{
    return Type == WowGameObjectType::CHEST || Type == WowGameObjectType::DOOR || Type == WowGameObjectType::BUTTON;
}

FQuat GameObjectRotation(const FWowGameObjectEntity& Entity)
{
    // Both M2 builders swap model X/Y. WoW world space instead reflects Y,
    // so the actor needs a -90-degree local correction after the world rotation.
    const FQuat ModelAxes(FVector::UpVector, -HALF_PI);
    if (Entity.WorldRotation.IsSet())
    {
        const FQuat& Q = Entity.WorldRotation.GetValue();
        return FQuat(-Q.X, Q.Y, -Q.Z, Q.W) * ModelAxes;
    }
    return FQuat(FVector::UpVector, -Entity.Movement.Orientation) * ModelAxes;
}

void AddGameObjectCollision(UMeshComponent& Mesh, const FM2Data& Model)
{
    if (Model.CollisionIndices.IsEmpty()) return;
    TArray<FVector> Vertices;
    TArray<int32> Indices;
    FWowWorldCollision::AppendM2(Model, FTransform::Identity, Vertices, Indices);
    if (Indices.IsEmpty()) return;

    auto* Actor = Mesh.GetOwner();
    auto* Collision = NewObject<UProceduralMeshComponent>(Actor, CollisionTag);
    Actor->AddInstanceComponent(Collision);
    Collision->SetupAttachment(&Mesh);
    Collision->ComponentTags.Add(CollisionTag);
    Collision->bUseAsyncCooking = true;
    Collision->bUseComplexAsSimpleCollision = true;
    Collision->GetBodySetup()->bDoubleSidedGeometry = true;
    Collision->SetCollisionObjectType(ECC_WorldDynamic);
    Collision->SetCollisionResponseToAllChannels(ECR_Ignore);
    Collision->SetCollisionResponseToChannel(ECC_Pawn, ECR_Block);
    Collision->SetCollisionResponseToChannel(ECC_Camera, ECR_Block);
    Collision->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Collision->SetGenerateOverlapEvents(false);
    Collision->SetHiddenInGame(true);
    Collision->SetVisibility(false);
    Collision->SetCanEverAffectNavigation(false);
    Collision->RegisterComponent();
    Collision->CreateMeshSection(0, Vertices, Indices, TArray<FVector>(), TArray<FVector2D>(),
        TArray<FColor>(), TArray<FProcMeshTangent>(), true);
}

void SyncGameObjectCollision(AActor& Actor, bool bSelectable, bool bSolid)
{
    if (auto* Selection = FindObjectFast<UBoxComponent>(&Actor, SelectionName))
        Selection->SetCollisionEnabled(bSelectable && !Actor.IsHidden() ? ECollisionEnabled::QueryOnly : ECollisionEnabled::NoCollision);
    if (auto* Collision = FindObjectFast<UProceduralMeshComponent>(&Actor, CollisionTag))
        Collision->SetCollisionEnabled(bSolid && !Actor.IsHidden() ? ECollisionEnabled::QueryOnly : ECollisionEnabled::NoCollision);
}

FBox GameObjectInteractionBounds(const AActor& Actor)
{
    // Keep the click range tied to the visual and selection components. Some
    // small selectable fixtures share collision geometry with a larger prop.
    FBox Bounds(ForceInit);
    const TInlineComponentArray<UPrimitiveComponent*> Components(&Actor);
    for (const auto* Component : Components)
        if (Component->IsRegistered() && !Component->ComponentHasTag(CollisionTag))
            Bounds += Component->Bounds.GetBox();
    return Bounds;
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

struct FGameObjectOpenKey
{
    uint64 Guid;
    uint8 Bag;
    uint8 Slot;
};

TOptional<FGameObjectOpenKey> FindGameObjectOpenKey(const FWowEntityManager& Entities, uint32 Entry)
{
    const auto* Player = Entities.GetLocalPlayer();
    if (!Player || !Entry) return {};
    const auto Matches = [&Entities,Entry](uint64 Guid)
    {
        const auto* Item = Entities.FindItem(Guid);
        return Item && Item->Entry == Entry && Item->GetStackCount() > 0;
    };
    constexpr uint8 Backpack = 255;
    constexpr uint8 BackpackStart = 23, BackpackEnd = 39, KeyringStart = 86, KeyringEnd = 118;
    for (const auto& Range : {FIntPoint(KeyringStart,KeyringEnd), FIntPoint(BackpackStart,BackpackEnd)})
        for (int32 Slot = Range.X; Slot < Range.Y; ++Slot)
            if (const uint64 Guid = Player->GetField64(PlayerField::INV_SLOT_HEAD + Slot * 2); Matches(Guid))
                return FGameObjectOpenKey{Guid, Backpack, uint8(Slot)};

    for (uint8 Bag = 1; Bag <= 4; ++Bag)
        if (const auto* Container = Entities.FindContainer(Player->GetBagGuid(Bag)))
            for (int32 Slot = 0; Slot < Container->GetNumSlots(); ++Slot)
                if (const uint64 Guid = Container->GetItemGuidAtSlot(Slot); Matches(Guid))
                    return FGameObjectOpenKey{Guid, uint8(Bag + 18), uint8(Slot)};
    return {};
}

uint32 FindGameObjectOpenKeySpell(const FWowItemTemplate& Item)
{
    for (const auto& ItemSpell : Item.Spells)
    {
        if (!ItemSpell.Id || (ItemSpell.Trigger != 0 && ItemSpell.Trigger != 5)) continue;
        if (const auto* Spell = FDbcStore::Get().Spells().GetById(ItemSpell.Id))
            for (int32 Effect = 0; Effect < 3; ++Effect)
            {
                constexpr uint32 GameObject = 23, GameObjectOrItem = 26;
                const auto IsGameObjectTarget = [](uint32 Target) { return Target == GameObject || Target == GameObjectOrItem; };
                if (Spell->Effect[Effect] == SpellEffectOpenLock &&
                    (IsGameObjectTarget(Spell->EffectImplicitTargetA[Effect]) || IsGameObjectTarget(Spell->EffectImplicitTargetB[Effect])))
                    return ItemSpell.Id;
            }
    }
    return 0;
}

void AddLayeredGameObjectEffects(USkeletalMeshComponent& Mesh, const TSharedPtr<const FM2Data>& Model,
    FMpqManager* Mpq, FWowAssetCache* Cache)
{
    TArray<int32> LayeredPasses;
    for (int32 Index = 0; Index < Model->RenderPasses.Num(); ++Index)
    {
        const auto& Pass = Model->RenderPasses[Index];
        // The procedural material supports independent UV streams, texture animation and vertex opacity.
        if (Pass.BlendMode == 4 && (Pass.Flags & 1) && !(Pass.Flags & 8) &&
            Pass.TextureCount == 2 && Pass.TexCoord <= 1 && Pass.SecondaryTexCoord <= 1 &&
            Model->Submeshes.IsValidIndex(Pass.SubmeshIndex))
            LayeredPasses.Add(Index);
    }
    if (LayeredPasses.IsEmpty()) return;

    AActor* Owner = Mesh.GetOwner();
    auto* Effects = NewObject<UWowM2EmitterComponent>(Owner);
    Owner->AddInstanceComponent(Effects);
    Effects->SetupAttachment(&Mesh);
    Effects->RegisterComponent();
    if (!Effects->Initialize(Model, Mpq, Cache, 0.f, false, true, LayeredPasses))
    {
        Effects->DestroyComponent();
        return;
    }

    // The skeletal builder creates one slot for each pass with a valid submesh, in source order.
    int32 Slot = 0;
    for (int32 Index = 0; Index < Model->RenderPasses.Num(); ++Index)
    {
        if (!Model->Submeshes.IsValidIndex(Model->RenderPasses[Index].SubmeshIndex)) continue;
        if (Effects->RendersGeometryPass(Index)) Mesh.ShowMaterialSection(Slot, Slot, false, 0);
        ++Slot;
    }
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
            const auto* Pass = Model.RenderPasses.IsValidIndex(Section.RenderPassIndex)
                ? &Model.RenderPasses[Section.RenderPassIndex] : nullptr;
            UTexture2D* Texture = nullptr;
            if (Model.TexturePaths.IsValidIndex(Section.TextureIndex))
            {
                const FString& TexturePath = Model.TexturePaths[Section.TextureIndex];
                Texture = FWowTerrainMaterial::LoadBlpTexture(TexturePath, Mpq, Cache);
                if (!Texture && !TexturePath.IsEmpty())
                    Texture = FWowTerrainMaterial::LoadBlpTexture(FPaths::GetPath(Path) / FPaths::GetCleanFilename(TexturePath), Mpq, Cache);
            }

            const bool bAdditive = Pass && (Pass->BlendMode == 3 || Pass->BlendMode == 4);
            const bool bModulate = Pass && (Pass->BlendMode == 5 || Pass->BlendMode == 6);
            if (Texture && (bAdditive || bModulate))
            {
                const TCHAR* EffectPath = bModulate ? TEXT("/Game/Materials/M_WowCreatureModulate")
                    : TEXT("/Game/Materials/M_WowCreatureAdd");
                if (UMaterialInterface* Effect = LoadObject<UMaterialInterface>(nullptr, EffectPath))
                {
                    auto* Material = UMaterialInstanceDynamic::Create(Effect, Mesh);
                    Material->SetTextureParameterValue(TEXT("ParticleTexture"), Texture);
                    Material->SetScalarParameterValue(TEXT("SphereMap"), Pass->TexCoord == MAX_uint16 ? 1.f : 0.f);
                    if (bModulate)
                        Material->SetScalarParameterValue(TEXT("ModulationGain"), Pass->BlendMode == 6 ? 2.f : 1.f);
                    else
                        Material->SetScalarParameterValue(TEXT("IgnoreAlpha"), Pass->BlendMode == 3 ? 1.f : 0.f);
                    Mesh->GetMaterials()[Section.SectionIndex].MaterialInterface = Material;
                    continue;
                }
            }

            // Opaque M2 passes can store unrelated data in the BLP alpha channel.
            // Only alpha-tested passes should use the fixed cutout material.
            const bool bUseCoverage = AlphaMaterial && Pass && Pass->BlendMode != 1;
            auto* Material = UMaterialInstanceDynamic::Create(bUseCoverage ? AlphaMaterial : BaseMaterial, Mesh);
            if (bUseCoverage)
            {
                Material->SetScalarParameterValue(FWowRuntimeMeshMaterials::DisplayOpacityParameter, 1.f);
                Material->SetScalarParameterValue(TEXT("TextureAlphaMode"), Pass->BlendMode == 0 ? 0.f : 2.f);
                Material->SetScalarParameterValue(TEXT("ShowBackfaces"), (Pass->Flags & 4) ? 1.f : 0.f);
            }
            if (Texture) Material->SetTextureParameterValue(TEXT("BaseTexture"), Texture);
            Mesh->GetMaterials()[Section.SectionIndex].MaterialInterface = Material;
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
    if (GameObjectInteractionBounds(*Actor).ComputeSquaredDistanceToPoint(PlayerPawn->GetActorLocation()) > FMath::Square(InteractionRange))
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
        TOptional<FGameObjectOpenKey> OpeningKey;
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
                    if (!IsOpenActionAllowed(Object, Requirement.W)) continue;
                    if (Requirement.X == 1)
                    {
                        const auto Key = FindGameObjectOpenKey(Packets.EntityManager, Requirement.Y);
                        if (!Key.IsSet()) continue;
                        const auto* Item = Packets.ItemTemplates.Find(Requirement.Y);
                        if (!Item)
                        {
                            ConnectionManager->RequestItemTemplate(Requirement.Y);
                            return;
                        }
                        OpeningSpell = FindGameObjectOpenKeySpell(*Item);
                        if (OpeningSpell) OpeningKey = Key;
                    }
                    else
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
        if (OpeningKey.IsSet())
            ConnectionManager->SendUseItem(OpeningKey->Bag, OpeningKey->Slot, OpeningKey->Guid, OpeningSpell, Entity.Guid);
        else if (OpeningSpell) ConnectionManager->SendGameObjectOpenLock(OpeningSpell, Entity.Guid);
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
    const bool bHasSelection = IsMailbox || IsReadable || IsContainerOrSwitch;
    const bool IsSelectable = bHasSelection && !(Entity.GetGameObjectFlags() & NotSelectable);
    const bool HasVisual=DisplayId!=0 && (bHasSelection || Type==SpellFocusType || IsDuelArbiter);
    // ResetAnimState uses the replicated display state. startOpen affects
    // the lock's CheckPropState, not the pose of an already spawned door.
    const bool bOpen = Entity.GetGameObjectState() != ReadyState;
    // AzerothCore can send a despawn animation immediately after resetting a
    // door. The object stays in the world. Only retirement, visibility and
    // the current state control its physics, never the animation counter.
    const bool bSolid = Entity.GetGameObjectState() == ReadyState;
    const FName DisplayTag=HasVisual ? FName(*FString::Printf(TEXT("WowGameObjectDisplay_%u_%u"),uint32(Type),DisplayId)) : NAME_None;
    const FVector Position=FWowCoordinate::WowToUE(Entity.Movement.Position);
    const float Scale=FMath::IsFinite(Entity.Scale) && Entity.Scale>0 ? Entity.Scale : 1.f;
    const bool HasTransform=!Position.ContainsNaN() && FMath::IsFinite(Entity.Movement.Orientation);
    const FTransform Transform(HasTransform ? GameObjectRotation(Entity) : FQuat::Identity,
        HasTransform ? Position : FVector::ZeroVector,FVector(Scale));
    if(IsValid(ExistingActor))
    {
        if(!ExistingActor->ActorHasTag(VisualTag)) return;
        if(HasVisual && ExistingActor->ActorHasTag(DisplayTag))
        {
            if(HasTransform && !ExistingActor->GetActorTransform().Equals(Transform))
                ExistingActor->SetActorTransform(Transform);
            SyncGameObjectCollision(*ExistingActor, IsSelectable, bSolid);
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
        AddLayeredGameObjectEffects(*AnimatedMesh, Model, CachedMpq, CachedAssetCache);
    }
    if (bHasSelection)
    {
        const FBox Bounds=SkeletalMesh ? SkeletalMesh->GetBounds().GetBox() : StaticMesh->GetBoundingBox();
        auto* Selection=NewObject<UBoxComponent>(Actor,SelectionName);
        Actor->AddInstanceComponent(Selection);
        Selection->SetupAttachment(Mesh);
        Selection->SetRelativeLocation(Bounds.GetCenter());
        const FVector Extent = Bounds.GetExtent();
        Selection->SetBoxExtent(Extent.ComponentMax(FVector(12.)));
        Selection->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Selection->SetCollisionObjectType(ECC_Pawn);
        Selection->SetCollisionResponseToAllChannels(ECR_Ignore);
        Selection->SetCollisionResponseToChannel(ECC_Visibility,ECR_Block);
        Selection->SetGenerateOverlapEvents(false);
        Selection->SetCanEverAffectNavigation(false);
        Selection->RegisterComponent();
        AddGameObjectCollision(*Mesh, *Model);
        if (IsReadable) Actor->Tags.Add(TEXT("WowReadableObject"));
    }
    SyncGameObjectCollision(*Actor, IsSelectable, bSolid);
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

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowGameObjectKeyLocation, "WowUnreal.GameObject.KeyLocation",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowGameObjectKeyLocation::RunTest(const FString&)
{
    FWowEntityManager Entities;
    Entities.LocalPlayerGuid = 1;
    auto& Player = Entities.PromoteToTyped(1, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    auto& Key = Entities.PromoteToTyped(2, WowTypeMask::OBJECT | WowTypeMask::ITEM);
    auto& Wrong = Entities.PromoteToTyped(3, WowTypeMask::OBJECT | WowTypeMask::ITEM);
    Key.Entry = 5396;
    Wrong.Entry = 5020;
    Key.SetField(ItemField::STACK_COUNT, 1);
    Wrong.SetField(ItemField::STACK_COUNT, 1);
    Player.SetField(PlayerField::INV_SLOT_HEAD + 39 * 2, 2);
    Player.SetField(PlayerField::INV_SLOT_HEAD + 23 * 2, 3);
    TestFalse(TEXT("Wrong backpack key and correct bank key do not satisfy the lock"),
        FindGameObjectOpenKey(Entities, 5396).IsSet());
    Player.SetField(PlayerField::INV_SLOT_HEAD + 86 * 2, 2);
    auto Found = FindGameObjectOpenKey(Entities, 5396);
    TestTrue(TEXT("A keyring key uses its absolute slot in bag 255"),
        Found.IsSet() && Found->Bag == 255 && Found->Slot == 86 && Found->Guid == 2);
    Player.SetField(PlayerField::INV_SLOT_HEAD + 86 * 2, 0);
    Player.SetField(PlayerField::INV_SLOT_HEAD + 24 * 2, 2);
    Found = FindGameObjectOpenKey(Entities, 5396);
    TestTrue(TEXT("A backpack key uses its absolute slot in bag 255"),
        Found.IsSet() && Found->Bag == 255 && Found->Slot == 24);
    Player.SetField(PlayerField::INV_SLOT_HEAD + 24 * 2, 0);
    auto& Bag = Entities.PromoteToTyped(4, WowTypeMask::OBJECT | WowTypeMask::ITEM | WowTypeMask::CONTAINER);
    Player.SetField(PlayerField::INV_SLOT_HEAD + 19 * 2, 4);
    Bag.SetField(ContainerField::NUM_SLOTS, 4);
    Bag.SetField(ContainerField::SLOT_1 + 3 * 2, 2);
    Found = FindGameObjectOpenKey(Entities, 5396);
    TestTrue(TEXT("A key in the first equipped bag uses bag 19 and a zero-based slot"),
        Found.IsSet() && Found->Bag == 19 && Found->Slot == 3 && Found->Guid == 2);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowGameObjectCollisionChannels, "WowUnreal.Collision.GameObjectM2Channels",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowGameObjectCollisionChannels::RunTest(const FString&)
{
    auto* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Test world"), World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    auto* Actor = World->SpawnActor<AActor>();
    auto* Mesh = NewObject<UStaticMeshComponent>(Actor);
    Actor->SetRootComponent(Mesh);
    Mesh->SetMobility(EComponentMobility::Movable);
    Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Mesh->RegisterComponent();

    FWowGameObjectEntity Entity;
    Entity.WorldRotation = FRotator(5,35,-7).Quaternion();
    const FVector LocalPoint(0.7,-0.3,1.2);
    const FVector Rotated = Entity.WorldRotation->RotateVector(LocalPoint);
    TestTrue(TEXT("Swap model axes and preserve the realm's pitch, yaw and roll in world space"),
        GameObjectRotation(Entity).RotateVector(FVector(LocalPoint.Y,LocalPoint.X,LocalPoint.Z))
            .Equals(FVector(Rotated.X,-Rotated.Y,Rotated.Z), 0.0001));
    const FTransform Transform(GameObjectRotation(Entity), FVector(500,300,100), FVector(1.5));
    Actor->SetActorTransform(Transform);

    auto* Selection = NewObject<UBoxComponent>(Actor, SelectionName);
    Selection->SetupAttachment(Mesh);
    Selection->SetRelativeLocation(FVector(0,0,100));
    Selection->SetBoxExtent(FVector(25));
    Selection->SetCollisionResponseToAllChannels(ECR_Ignore);
    Selection->SetCollisionResponseToChannel(ECC_Visibility,ECR_Block);
    Selection->RegisterComponent();

    FM2Data Model;
    Model.CollisionVertices = {{-1,0,0}, {1,0,0}, {1,0,2}, {-1,0,2}};
    Model.CollisionIndices = {0,1,2,0,2,3};
    AddGameObjectCollision(*Mesh, Model);
    SyncGameObjectCollision(*Actor, true, true);

    const double Started = FPlatformTime::Seconds();
    ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, World, Actor, Transform, Started]()
    {
        const bool bReady = FWowWorldCollision::IsReady(Actor);
        if (!bReady && FPlatformTime::Seconds() - Started < 5) return false;
        TestTrue(TEXT("Authored mesh body cooked"), bReady);
        const FVector Start = Transform.TransformPosition(FVector(100,0,100));
        const FVector End = Transform.TransformPosition(FVector(-100,0,100));
        const auto SweepHitsMesh = [&](ECollisionChannel Channel)
        {
            FHitResult Hit;
            return World->SweepSingleByChannel(Hit, Start, End, FQuat::Identity, Channel, FCollisionShape::MakeSphere(12))
                && Hit.GetComponent() && Hit.GetComponent()->ComponentHasTag(CollisionTag);
        };
        const auto CanSelect = [&]()
        {
            FHitResult Hit;
            return World->LineTraceSingleByChannel(Hit, Start, End, ECC_Visibility)
                && Hit.GetComponent() && Hit.GetComponent()->GetFName() == SelectionName;
        };
        TestTrue(TEXT("Closed geometry blocks the pawn and camera"), SweepHitsMesh(ECC_Pawn) && SweepHitsMesh(ECC_Camera));
        TestTrue(TEXT("Visibility reaches the unchanged selection box"), CanSelect());
        SyncGameObjectCollision(*Actor, false, true);
        TestTrue(TEXT("An unselectable closed object can remain solid"), !CanSelect() && SweepHitsMesh(ECC_Pawn));
        SyncGameObjectCollision(*Actor, true, false);
        TestTrue(TEXT("Open geometry clears both probes and remains selectable"),
            !SweepHitsMesh(ECC_Pawn) && !SweepHitsMesh(ECC_Camera) && CanSelect());
        SyncGameObjectCollision(*Actor, true, true);
        TestTrue(TEXT("Closing restores the same collision body"), SweepHitsMesh(ECC_Pawn) && SweepHitsMesh(ECC_Camera));
        Actor->SetActorHiddenInGame(true);
        SyncGameObjectCollision(*Actor, true, true);
        TestTrue(TEXT("A hidden object has no camera, pawn or selection collision"),
            !SweepHitsMesh(ECC_Pawn) && !SweepHitsMesh(ECC_Camera) && !CanSelect());
        World->DestroyWorld(false);
        GEngine->DestroyWorldContext(World);
        return true;
    }));
    return true;
}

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
