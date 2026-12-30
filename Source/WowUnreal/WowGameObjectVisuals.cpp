#include "WowGameplayController.h"
#include "WowPlayerCharacter.h"
#include "CollisionQueryParams.h"
#include "Components/BoxComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Coord/WowCoordinate.h"
#include "Engine/StaticMesh.h"
#include "Engine/SkeletalMesh.h"
#include "EngineUtils.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "Kismet/GameplayStatics.h"
#include "Materials/Material.h"
#include "Formats/BlpParser.h"
#include "Formats/DbcParser.h"
#include "Formats/Dbc/DbcStore.h"
#include "Formats/AdtTypes.h"
#include "Formats/M2Types.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Mpq/MpqManager.h"
#include "PhysicsEngine/BodySetup.h"
#include "ProceduralMeshComponent.h"
#include "Serialization/BulkDataScopedLock.h"
#include "TextureResource.h"
#include "TimerManager.h"
#include "WowAssetCache.h"
#include "WowDoodadManager.h"
#include "WowCharacterBuilder.h"
#include "WowConnectionManager.h"
#include "WowEntity.h"
#include "WowEventSystem.h"
#include "WowM2LightSubsystem.h"
#include "WowM2AnimInstance.h"
#include "WowM2EmitterComponent.h"
#include "WowPlayerMovementComponent.h"
#include "WowRuntimeMeshMaterials.h"
#include "WowSkeletalMeshBuilder.h"
#include "WowSkyManager.h"
#include "WowTerrainMaterial.h"
#include "WowTextureFactory.h"
#include "WowUIManager.h"
#include "WowWmoRenderer.h"
#include "WowWorldCollision.h"
#include "WowWorldManager.h"

DEFINE_LOG_CATEGORY_STATIC(LogWowGameObjectVisuals,Log,All);

struct FWowPosedGameObjectSelection
{
    TWeakObjectPtr<UBoxComponent> Proxy;
    TWeakObjectPtr<USkeletalMeshComponent> Mesh;
    TSharedPtr<const FM2Data> Model;
    TArray<int32> MeshBones;
    TArray<FBox> BoneBounds;
    TArray<FTransform> PosedBones;
    TArray<FMatrix> SkinMatrices;
    TArray<FVector> PosedVertices;
    FBox PoseBounds = FBox(ForceInit);
    bool bHaveVertices = false;
    int32 FirstIndex = 0;
    int32 EndIndex = 0;

    bool HasSelectionPose() const;
    bool Trace(const FVector& Start, const FVector& End, double& ClosestTime);
};

namespace
{
const FName VisualTag(TEXT("WowGameObjectVisual"));
constexpr uint32 DespawnSequence = 157; // Original CGGameObject_C_TypeAnimated ANIMSTATE_DESPAWN.
constexpr uint32 InUse = 0x01;
constexpr uint32 Locked = 0x02;
constexpr uint32 InteractCondition = 0x04;
constexpr uint32 NotSelectable = 0x10;
constexpr uint32 QuestActivation = 0x01;
constexpr uint32 NoInteract = 0x04;
constexpr uint32 SpellEffectOpenLock = 33;
constexpr uint8 ReadyState = 1;
constexpr uint8 AlternateActiveState = 2;
constexpr double ShopInteractionRange = 5.5555553 * FWowCoordinate::SCALE;
constexpr double FishingInteractionRange = 100. * FWowCoordinate::SCALE;
constexpr int32 FirstCustomSequence = 153;
constexpr int32 DoorClosingSequence = 146;
constexpr int32 DoorClosedSequence = 147;
constexpr int32 DoorOpeningSequence = 148;
constexpr int32 DoorOpenSequence = 149;
const FName OpenTag(TEXT("WowGameObjectOpen"));
const FName ClosingDoorTag(TEXT("WowGameObjectClosingDoor"));
const FName SelectionName(TEXT("GameObjectSelection"));
const FName CollisionTag(TEXT("WowGameObjectCollision"));
const FName SuppressHighlightTag(TEXT("WowGameObjectSuppressHighlight"));
constexpr uint8 DestructibleBuildingType = 33;
constexpr uint32 DestructibleDamaged = 0x200;
constexpr uint32 DestructibleDestroyed = 0x400;
constexpr int32 DestructibleModelProperty = 18;

bool MayHavePageText(uint8 Type)
{
    return Type == WowGameObjectType::TEXT_OBJECT || Type == WowGameObjectType::GOOBER;
}

bool IsWorldContainerOrSwitch(uint8 Type)
{
    return Type == WowGameObjectType::CHEST || Type == WowGameObjectType::DOOR || Type == WowGameObjectType::BUTTON;
}

TSharedPtr<FWowPosedGameObjectSelection> MakePosedGameObjectSelection(
    UBoxComponent& Proxy, USkeletalMeshComponent& Mesh, TSharedPtr<const FM2Data> Model)
{
    // Keep CPU picking bounded. Mixed render passes need their own hit-test
    // eligibility and alpha handling, and authored collision keeps its existing path.
    constexpr int32 MaxBones = 16;
    constexpr int32 MaxVertices = 256;
    constexpr int32 MaxIndices = 256 * 3;
    if (!Model->CollisionIndices.IsEmpty() || Model->RenderPasses.Num() != 1
        || Model->Bones.IsEmpty() || Model->Bones.Num() > MaxBones || Model->Vertices.Num() > MaxVertices
        || !Model->AnimationTracks.ContainsByPredicate([](const FM2AnimationData& Clip)
        {
            return Clip.AnimationId >= DoorClosingSequence && Clip.AnimationId <= DoorOpenSequence
                && Clip.BoneTracks.ContainsByPredicate([](const FM2BoneTrack& Track) { return !Track.IsEmpty(); });
        })) return nullptr;

    const auto& Pass = Model->RenderPasses[0];
    const auto HasNonOpaqueAlpha = [](const FM2ParticleFloatTrack& Track)
    {
        return Track.Sequences.ContainsByPredicate([](const auto& Curve)
        {
            return Curve.Values.ContainsByPredicate([](float Alpha) { return Alpha != 1.f; });
        });
    };
    if (Pass.BlendMode != 0 || !Pass.bGeometryHitTestPass
        || (Model->Colors.IsValidIndex(Pass.ColorIndex) && HasNonOpaqueAlpha(Model->Colors[Pass.ColorIndex].Alpha))
        || (Model->TextureWeights.IsValidIndex(Pass.AlphaIndex) && HasNonOpaqueAlpha(Model->TextureWeights[Pass.AlphaIndex]))
        || !Model->Submeshes.IsValidIndex(Pass.SubmeshIndex)) return nullptr;
    const auto& Section = Model->Submeshes[Pass.SubmeshIndex];
    const int32 FirstIndex = Section.StartTriangle;
    const int32 Count = Section.NumTriangles;
    if (!Count || Count > MaxIndices || FirstIndex % 3 || Count % 3
        || FirstIndex + Count > Model->Indices.Num()) return nullptr;
    for (int32 Index = FirstIndex; Index < FirstIndex + Count; ++Index)
        if (!Model->Vertices.IsValidIndex(Model->Indices[Index])) return nullptr;

    auto Data = MakeShared<FWowPosedGameObjectSelection>();
    Data->Proxy = &Proxy;
    Data->Mesh = &Mesh;
    Data->Model = MoveTemp(Model);
    Data->FirstIndex = FirstIndex;
    Data->EndIndex = FirstIndex + Count;
    const auto* SkeletalMesh = Mesh.GetSkeletalMeshAsset();
    const auto& Skeleton = SkeletalMesh->GetRefSkeleton();
    for (int32 Bone = 0; Bone < Data->Model->Bones.Num(); ++Bone)
    {
        const int32 MeshBone = Skeleton.FindBoneIndex(FWowSkeletalMeshBuilder::GetBoneName(Bone));
        if (!SkeletalMesh->GetRefBasesInvMatrix().IsValidIndex(MeshBone)) return nullptr;
        Data->MeshBones.Add(MeshBone);
    }

    Data->BoneBounds.Init(FBox(ForceInit), Data->MeshBones.Num());
    for (const auto& Vertex : Data->Model->Vertices)
    {
        const FVector Position = FWowCoordinate::ModelToUE(Vertex.Position);
        if (Position.ContainsNaN()) return nullptr;
        int32 TotalWeight = 0;
        for (int32 Influence = 0; Influence < 4; ++Influence)
        {
            const uint8 Weight = Vertex.BoneWeights[Influence];
            if (!Weight) continue;
            const int32 Bone = Vertex.BoneIndices[Influence];
            if (!Data->BoneBounds.IsValidIndex(Bone)) return nullptr;
            Data->BoneBounds[Bone] += Position;
            TotalWeight += Weight;
        }
        if (TotalWeight != 255) return nullptr;
    }
    return Data;
}

bool IsPageLessQuestGoober(const FWowPacketHandler::FGameObjectTemplate& Template)
{
    // Restrict ordinary use to objective interactions. Event, spell, linked trap
    // and gossip goobers have their own server-side use paths.
    return Template.Type == WowGameObjectType::GOOBER && !Template.PageText() &&
        int32(Template.Data[1]) > 0 && !Template.Data[2] && !Template.Data[10] &&
        !Template.Data[12] && !Template.Data[19];
}

const FWowQuestLogEntry* FindActiveGooberQuest(const FWowGameObjectEntity& Object, const FWowPacketHandler::FGameObjectTemplate& Template,
    const FWowPacketHandler& Packets)
{
    if (!(Object.GetField(GameObjectField::DYNAMIC) & QuestActivation) ||
        (Object.GetGameObjectFlags() & (NotSelectable | InUse)) || Object.GetGameObjectState() != ReadyState)
        return nullptr;
    const uint32 QuestId = Template.Data[1];
    return Packets.QuestLog.FindByPredicate([QuestId](const FWowQuestLogEntry& Entry)
    {
        return Entry.QuestId == QuestId && !(Entry.State & 3) && !Entry.bTimerExpired;
    });
}

bool CanUseQuestGoober(const FWowGameObjectEntity& Object, const FWowPacketHandler::FGameObjectTemplate& Template,
    const FWowPacketHandler& Packets)
{
    const auto* ActiveQuest = FindActiveGooberQuest(Object, Template, Packets);
    const auto* Quest = Packets.QuestTemplates.Find(Template.Data[1]);
    const auto* Player = Packets.EntityManager.GetLocalPlayer();
    if (!ActiveQuest || !Quest || !Player) return false;
    const uint32 ObjectiveId = Object.Entry | 0x80000000u;
    for (int32 Slot = 0; Slot < 25; ++Slot)
    {
        const uint16 Field = PlayerField::BASE + 0x000A + Slot * 5;
        if (Player->GetField(Field) != Quest->Id) continue;
        // The player update carries four 16-bit counters, including progress restored on login.
        const uint64 Counters = Player->GetField64(Field + 2);
        for (int32 Objective = 0; Objective < UE_ARRAY_COUNT(Quest->CreatureId); ++Objective)
        {
            if (Quest->CreatureId[Objective] != ObjectiveId) continue;
            const uint32 Required = Quest->CreatureCount[Objective];
            const uint32 Replicated = uint32((Counters >> (Objective * 16)) & 0xffffu);
            // ADD_KILL can arrive before the player field update. The active quest entry is cleared on abandon.
            const auto* Credit = ActiveQuest->Objectives.FindByPredicate([ObjectiveId, Required](const auto& Row)
                { return Row.CreatureOrGOId == ObjectiveId && Row.Required == Required; });
            if (FMath::Max(Replicated, Credit ? Credit->Count : 0u) < Required) return true;
        }
        return false;
    }
    return false;
}

uint32 GameObjectLockId(const FWowPacketHandler::FGameObjectTemplate& Template)
{
    switch (Template.Type)
    {
    case WowGameObjectType::DOOR:
    case WowGameObjectType::BUTTON:
        return Template.Data[1];
    case WowGameObjectType::CHEST:
    case WowGameObjectType::GOOBER:
    case WowGameObjectType::QUESTGIVER:
        return Template.Data[0];
    default:
        return 0;
    }
}

FQuat GameObjectRotation(const FWowGameObjectEntity& Entity)
{
    // Both geometry formats swap model X/Y. WoW world space instead reflects Y,
    // so the actor needs a -90-degree local correction after the world rotation.
    const FQuat ModelAxes(FVector::UpVector, -HALF_PI);
    if (Entity.WorldRotation.IsSet())
    {
        const FQuat& Q = Entity.WorldRotation.GetValue();
        return FQuat(-Q.X, Q.Y, -Q.Z, Q.W) * ModelAxes;
    }
    return FQuat(FVector::UpVector, -Entity.Movement.Orientation) * ModelAxes;
}

FTransform PassengerPose(const FWowGameObjectEntity& Entity, const FWowGameObjectEntity& Surface)
{
    // UPDATEFLAG_POSITION carries the passenger offset but not its angle.
    // The packed rotation is relative to the deck, including on values updates.
    const double Heading = Surface.Movement.Orientation;
    const FVector Position = Surface.Movement.Position + Entity.Movement.TransportOffset.RotateAngleAxis(
        FMath::RadiansToDegrees(Heading), FVector::UpVector);
    return FTransform(FQuat(FVector::UpVector, -Heading) * GameObjectRotation(Entity), Position);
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

void SyncGameObjectBody(AActor& Actor, bool bSolid, const AWowGameplayController* Controller = nullptr, bool bClosingDoor = false)
{
    auto* Collision = FindObjectFast<UProceduralMeshComponent>(&Actor, CollisionTag);
    if (!Collision) return;
    const bool bEnable = bSolid && !Actor.IsHidden() && !Actor.ActorHasTag(ClosingDoorTag);
    const auto Mode = bEnable ? ECollisionEnabled::QueryOnly : ECollisionEnabled::NoCollision;
    if (Collision->GetCollisionEnabled() == Mode) return;
    Collision->SetCollisionEnabled(Mode);
    if (bEnable && Controller)
        if (const auto* Character = Cast<ACharacter>(Controller->GetPawn()))
            if (auto* Movement = Cast<UWowPlayerMovementComponent>(Character->GetCharacterMovement()))
            {
                if (bClosingDoor) Movement->AllowExitFromClosingDoor(*Collision);
                else Movement->CheckArrivingGameObject(*Collision);
            }
}

void SyncGameObjectCollision(AActor& Actor, bool bSelectable, bool bSolid, const AWowGameplayController* Controller = nullptr,
    bool bClosingDoor = false)
{
    if (auto* Selection = FindObjectFast<UBoxComponent>(&Actor, SelectionName))
        Selection->SetCollisionEnabled(bSelectable && !Actor.IsHidden() ? ECollisionEnabled::QueryOnly : ECollisionEnabled::NoCollision);
    SyncGameObjectBody(Actor, bSolid, Controller, bClosingDoor);
}

bool PlayObjectTransition(UWowM2AnimInstance& Runtime, bool bOpen, bool bReverseDoor)
{
    const int32 Transition = bOpen ? DoorOpeningSequence : DoorClosingSequence;
    const int32 Opposite = bOpen ? DoorClosingSequence : DoorOpeningSequence;
    const float Duration = Runtime.GetM2Duration();
    float StartProgress = 0.f;
    // Wrath starts the opposite sequence at one minus the old sequence's progress.
    if (bReverseDoor && Runtime.GetM2AnimationId() == Opposite && Duration > Runtime.GetM2Time())
        StartProgress = 1.f - Runtime.GetM2Time() / Duration;
    return Runtime.PlayM2Animation(Transition, false, StartProgress);
}

void CompleteGameObjectTransition(AWowGameplayController& Controller, AActor& Actor, UWowM2AnimInstance& Runtime, bool bOpen)
{
    if (!Actor.GetActorEnableCollision() || Actor.ActorHasTag(OpenTag) != bOpen) return;
    const int32 Transition = bOpen ? DoorOpeningSequence : DoorClosingSequence;
    if (Runtime.GetM2AnimationId() != Transition) return;
    const float Remaining = Runtime.GetM2Duration() - Runtime.GetM2Time();
    if (Remaining > UE_KINDA_SMALL_NUMBER)
    {
        FTimerHandle Handle;
        Actor.GetWorldTimerManager().SetTimer(Handle, FTimerDelegate::CreateWeakLambda(&Actor,
            [Owner = TWeakObjectPtr<AWowGameplayController>(&Controller), MeshAnimation = TWeakObjectPtr<UWowM2AnimInstance>(&Runtime), &Actor, bOpen]
            {
                if (Owner.IsValid() && MeshAnimation.IsValid())
                    CompleteGameObjectTransition(*Owner.Get(), Actor, *MeshAnimation.Get(), bOpen);
            }), Remaining, false);
        return;
    }
    Runtime.PlayM2GameObjectState(bOpen ? DoorOpenSequence : DoorClosedSequence, false);
    if (!bOpen && Actor.Tags.Remove(ClosingDoorTag)) SyncGameObjectBody(Actor, true, &Controller, true);
}

FBox GameObjectSelectionBounds(const FM2Data& Model, const FBox& RenderBounds)
{
    // The animation envelope can include particle travel and empty space above
    // a mechanism. With no authored collision surface, use the bind geometry
    // for the selection proxy and leave the larger bounds for rendering.
    if (!Model.CollisionIndices.IsEmpty()) return RenderBounds;
    FBox Geometry(ForceInit);
    for (const FM2Vertex& Vertex : Model.Vertices)
        if (!Vertex.Position.ContainsNaN()) Geometry += FWowCoordinate::ModelToUE(Vertex.Position);
    return Geometry.IsValid ? Geometry : RenderBounds;
}

FBox GameObjectInteractionBounds(const AActor& Actor)
{
    // Measure against the same box used for picking. World models without
    // a selection box still use their visible components.
    FBox Bounds(ForceInit);
    const TInlineComponentArray<UPrimitiveComponent*> Components(&Actor);
    for (const auto* Component : Components)
    {
        if (!Component->IsRegistered() || Component->ComponentHasTag(CollisionTag)) continue;
        if (Component->GetFName() == SelectionName) return Component->Bounds.GetBox();
        Bounds += Component->Bounds.GetBox();
    }
    return Bounds;
}

bool IsWithinGameObjectDisplayRange(const AActor& Actor, const FBox* DisplayBounds, const FVector& PlayerFeet, double Range)
{
    // Wrath expands the scaled display bounds in model space before testing the player's feet.
    if (DisplayBounds)
    {
        const FTransform& Pose = Actor.GetActorTransform();
        const FBox Bounds(DisplayBounds->Min * Pose.GetScale3D(), DisplayBounds->Max * Pose.GetScale3D());
        return Bounds.ExpandBy(Range).IsInside(Pose.InverseTransformPositionNoScale(PlayerFeet));
    }
    return GameObjectInteractionBounds(Actor).ComputeSquaredDistanceToPoint(PlayerFeet) <= FMath::Square(Range);
}

bool HasGameObjectUseRestriction(const FWowGameObjectEntity& Object)
{
    const uint32 Flags = Object.GetGameObjectFlags();
    const uint32 Dynamic = Object.GetField(GameObjectField::DYNAMIC);
    return (Flags & NotSelectable) || ((Flags & InteractCondition) && !(Dynamic & QuestActivation)) ||
        ((Object.GetGameObjectType() == WowGameObjectType::QUESTGIVER ||
            Object.GetGameObjectType() == WowGameObjectType::FISHING_NODE) &&
            ((Dynamic & NoInteract) || Object.GetGameObjectState() == AlternateActiveState));
}

bool OwnsActiveFishingNode(const FWowGameObjectEntity& Object, const FWowEntity* Player)
{
    return Player && Player->Guid == Object.GetCreatorGuid() &&
        Player->GetField64(UnitField::CHANNEL_OBJECT) == Object.Guid;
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
    if (State == AlternateActiveState) return false;
    if (Action == 4) return true;
    if (Action == 2) return State == 0;
    if (State != ReadyState) return false;
    const bool bLocked = (Entity.GetGameObjectFlags() & Locked) != 0;
    return Action == 3 || (Action == 1 && bLocked) || (Action == 0 && !bLocked);
}

bool MatchesItemLock(const FWowGameObjectEntity& Object, const FIntVector4& Requirement, uint32 ItemEntry,
    const FSpellDbcEntry& Spell)
{
    if (!IsOpenActionAllowed(Object, Requirement.W)) return false;
    if (Requirement.X == 1) return uint32(Requirement.Y) == ItemEntry;
    if (Requirement.X == 3) return uint32(Requirement.Y) == Spell.ID;
    if (Requirement.X == 2)
    {
        for (int32 Effect = 0; Effect < UE_ARRAY_COUNT(Spell.Effect); ++Effect)
            if (Spell.Effect[Effect] == SpellEffectOpenLock && Spell.EffectMiscValue[Effect] == Requirement.Y)
                return true;
    }
    return false;
}

bool IsWorldItemSpellInRange(const FVector& PlayerFeet, const FVector& ObjectOrigin, const FWowUnitEntity& Player,
    const FWowPacketHandler& Packets, const FSpellDbcEntry& Spell, const FSpellDbc::FRange& Range)
{
    constexpr uint32 Melee = 1, Ranged = 2, FriendlyTarget = 0x100;
    const int32 Slot = (Spell.Targets & FriendlyTarget) ? 1 : 0;
    const double MeleeReach = FMath::Max(5.0, 2.0 * Player.GetFieldFloat(UnitField::COMBATREACH) + 1.3333334);
    const double Min = (Range.Flags & Melee) ? 0.0 : Range.Min[Slot] + ((Range.Flags & Ranged) ? MeleeReach : 0.0);
    const double Bonus = (Range.Flags & Melee) ? MeleeReach : 0.0;
    const double Max = Packets.ApplySpellModifier(Spell, FWowPacketHandler::ESpellModifierOp::Range, Range.Max[Slot]) + Bonus;
    const double DistanceSquared = FVector::DistSquared(PlayerFeet, ObjectOrigin);
    return Max >= Min && DistanceSquared >= FMath::Square(Min * FWowCoordinate::SCALE) &&
        DistanceSquared <= FMath::Square(Max * FWowCoordinate::SCALE);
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

bool SupportsGameObjectEffect(const FM2Data& Model, const FM2RenderPass& Pass)
{
    const bool bUnlit = (Pass.Flags & 1) != 0;
    const bool bDepthTestOnly = (Pass.Flags & 0x18) == 0x10;
    // The existing model materials support standard and alpha-weighted additive blending.
    return bUnlit && bDepthTestOnly && (Pass.BlendMode == 2 || Pass.BlendMode == 4) &&
        Model.Submeshes.IsValidIndex(Pass.SubmeshIndex) && Pass.TexCoord <= 1 &&
        Model.TexturePaths.IsValidIndex(Pass.TextureIndex) && !Model.TexturePaths[Pass.TextureIndex].IsEmpty() &&
        (Pass.TextureCount == 1 || (Pass.TextureCount == 2 && Pass.SecondaryTexCoord <= 1 &&
            Model.TexturePaths.IsValidIndex(Pass.SecondaryTextureIndex) && !Model.TexturePaths[Pass.SecondaryTextureIndex].IsEmpty()));
}

void AddLayeredGameObjectEffects(USkeletalMeshComponent& Mesh, const TSharedPtr<const FM2Data>& Model,
    FMpqManager* Mpq, FWowAssetCache* Cache)
{
    TArray<int32> LayeredPasses;
    for (int32 Index = 0; Index < Model->RenderPasses.Num(); ++Index)
    {
        if (SupportsGameObjectEffect(*Model, Model->RenderPasses[Index]))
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

bool HasOpaqueBC1Texture(const UTexture2D* Texture)
{
    if (!Texture || Texture->GetPixelFormat() != PF_DXT1) return false;
    const auto* PlatformData = Texture->GetPlatformData();
    if (!PlatformData || PlatformData->Mips.Num() == 0) return false;
    for (const auto& Mip : PlatformData->Mips)
    {
        if (!Mip.BulkData.IsBulkDataLoaded() || Mip.BulkData.IsLocked()) return false;
        const TBulkDataScopedReadLock<uint8> Blocks(Mip.BulkData);
        const uint8* Data = Blocks.GetData();
        if (!Data || Blocks.Num() == 0 || Blocks.Num() % 8) return false;
        for (int64 Block = 0; Block < Blocks.Num(); Block += 8)
        {
            uint16 Colors[2];
            uint32 Selectors;
            FMemory::Memcpy(Colors, Data + Block, sizeof(Colors));
            FMemory::Memcpy(&Selectors, Data + Block + sizeof(Colors), sizeof(Selectors));
            // In the three-color BC1 mode, only selector 3 supplies zero alpha.
            if (Colors[0] <= Colors[1] && (Selectors & (Selectors >> 1) & 0x55555555u)) return false;
        }
    }
    return true;
}

UTexture2D* LoadOpaqueGameObjectTexture(const FString& Path, FMpqManager& Mpq, FWowAssetCache& Cache)
{
    const FString Key=TEXT("GameObject/Opaque/") + Path.ToLower().Replace(TEXT("/"),TEXT("\\"));
    if (auto* Existing=Cache.FindTexture(Key)) return Existing;

    TArray<uint8> Raw;
    if (!Mpq.ReadFile(Path, Raw)) return nullptr;
    auto Blp=FBlpParser::Parse(Raw);
    if (!Blp.bIsValid) return nullptr;
    const auto Format=Blp.PixelFormat;
    if (Format != EBlpPixelFormat::DXT3 && Format != EBlpPixelFormat::DXT5 && Format != EBlpPixelFormat::RGBA8)
        return nullptr;

    // Opaque M2 passes can use the same BLP as a blended pass. Keep the shared texture's alpha
    // and change only the compressed alpha block (or the unpacked alpha byte) in this copy.
    for (auto& Mip : Blp.MipLevels)
    {
        const int32 Stride=Format==EBlpPixelFormat::RGBA8 ? 4 : 16;
        if (Mip.Data.Num() % Stride != 0) return nullptr;
        for (int32 Start=0; Start<Mip.Data.Num(); Start+=Stride)
        {
            uint8* Data=Mip.Data.GetData()+Start;
            if (Format==EBlpPixelFormat::DXT3)
                FMemory::Memset(Data, 255, 8);
            else if (Format==EBlpPixelFormat::DXT5)
            {
                FMemory::Memzero(Data, 8);
                Data[0]=255; // All sixteen selectors use endpoint zero.
            }
            else
                Data[3]=255;
        }
    }

    auto* Texture=FWowTextureFactory::CreateTexture(Blp, FPaths::GetBaseFilename(Path)+TEXT("_Opaque"));
    if (Texture) Cache.CacheTexture(Key, Texture);
    return Texture;
}

USkeletalMesh* GameObjectAnimatedMesh(const FString& Path, const FM2Data& Model, FMpqManager* Mpq,
    FWowAssetCache* Cache, bool bHasLayeredEffects)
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
            FString TexturePath;
            if (Model.TexturePaths.IsValidIndex(Section.TextureIndex))
            {
                TexturePath = Model.TexturePaths[Section.TextureIndex];
                Texture = FWowTerrainMaterial::LoadBlpTexture(TexturePath, Mpq, Cache);
                if (!Texture && !TexturePath.IsEmpty())
                {
                    TexturePath = FPaths::GetPath(Path) / FPaths::GetCleanFilename(TexturePath);
                    Texture = FWowTerrainMaterial::LoadBlpTexture(TexturePath, Mpq, Cache);
                }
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

            // The depth-writing material uses its texture alpha as a mask. Ensure that
            // authored opaque passes keep a full mask and can occlude the effects.
            bool bWritesDepth = Pass && Pass->BlendMode == 1;
            if (Pass && Pass->BlendMode == 0 && bHasLayeredEffects && Texture)
            {
                bWritesDepth = HasOpaqueBC1Texture(Texture);
                if (!bWritesDepth && Texture->GetPixelFormat() != PF_DXT1)
                    if (auto* Opaque=LoadOpaqueGameObjectTexture(TexturePath, *Mpq, *Cache))
                    {
                        Texture=Opaque;
                        bWritesDepth=true;
                    }
            }
            const bool bUseCoverage = AlphaMaterial && Pass && !bWritesDepth;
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

namespace
{
bool CanHighlightObject(const FWowGameObjectEntity& Object, const FWowPacketHandler& Packets)
{
    if (Object.GetGameObjectFlags() & NotSelectable) return false;
    // CGGameObject_C::CanHighlight looks up property 20, distinct from
    // the dynamic flag for quest sparkles and from permission to use a lock.
    const uint8 Type = Object.GetGameObjectType();
    if (Type == WowGameObjectType::BARBER_CHAIR)
        return !(Object.GetGameObjectFlags() & InUse) && !HasGameObjectUseRestriction(Object);
    if (Type == WowGameObjectType::FISHING_NODE)
        return OwnsActiveFishingNode(Object, Packets.EntityManager.GetLocalPlayer()) &&
            !(Object.GetGameObjectFlags() & InUse) && !HasGameObjectUseRestriction(Object);
    if (Type != WowGameObjectType::CHEST && Type != WowGameObjectType::GOOBER) return true;
    const auto* Template = Packets.GameObjectTemplates.Find(Object.Entry);
    if (!Template) return false;
    if (IsPageLessQuestGoober(*Template)) return FindActiveGooberQuest(Object, *Template, Packets) != nullptr;
    const int32 Quest = int32(Template->Data[Type == WowGameObjectType::CHEST ? 8 : 1]);
    return Quest <= 0 || Packets.QuestLog.ContainsByPredicate([Quest](const FWowQuestLogEntry& Entry)
    {
        return Entry.QuestId == uint32(Quest);
    });
}

bool HighlightM2(UMeshComponent& Mesh, const FLinearColor& Tint)
{
    // Mesh assets and their MIDs are shared by all spawns of the display.
    // Only override the hit component. Leave additive passes and water alone.
    if (Mesh.HasOverrideMaterials()) return false;
    bool bApplied = false;
    for (int32 Slot = 0; Slot < Mesh.GetNumMaterials(); ++Slot)
    {
        auto* Source = Cast<UMaterialInstanceDynamic>(Mesh.GetMaterial(Slot));
        if (!Source) continue;
        UMaterialInterface* Parent = Source->GetMaterial();
        UTexture* Texture = nullptr;
        const bool bSimple = Source->GetTextureParameterValue(FMaterialParameterInfo(TEXT("Layer0Texture")), Texture);
        if (bSimple)
        {
            Parent = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Materials/M_WowCharacter"));
            if (!Parent || !Texture) continue;
        }
        else if (!Source->GetTextureParameterValue(FMaterialParameterInfo(TEXT("BaseTexture")), Texture)) continue;
        auto* Instance = UMaterialInstanceDynamic::Create(Parent, &Mesh);
        if (bSimple)
        {
            Instance->SetTextureParameterValue(TEXT("BaseTexture"), Texture);
            Instance->SetScalarParameterValue(TEXT("Roughness"), .8f);
            Instance->SetScalarParameterValue(TEXT("Specular"), .5f);
        }
        else Instance->CopyParameterOverrides(Source);
        Instance->SetVectorParameterValue(TEXT("WowInteriorAmbient"), Tint);
        Mesh.SetMaterial(Slot, Instance);
        bApplied = true;
    }
    return bApplied;
}

bool HighlightWmoGroup(UMeshComponent& Mesh, const FLinearColor& Tint)
{
    if (Mesh.HasOverrideMaterials()) return false;
    bool bApplied = false;
    for (int32 Slot = 0; Slot < Mesh.GetNumMaterials(); ++Slot)
    {
        auto* Source = Cast<UMaterialInstanceDynamic>(Mesh.GetMaterial(Slot));
        FLinearColor Previous;
        if (!Source || !Source->GetVectorParameterValue(FMaterialParameterInfo(TEXT("ObjectHighlight")), Previous)) continue;
        auto* Instance = UMaterialInstanceDynamic::Create(Source->GetMaterial(), &Mesh);
        Instance->CopyParameterOverrides(Source);
        Instance->SetVectorParameterValue(TEXT("ObjectHighlight"), Tint);
        Mesh.SetMaterial(Slot, Instance);
        bApplied = true;
    }
    return bApplied;
}
}

void AWowGameplayController::UpdateGameObjectHover(uint64 Guid)
{
    const auto* Object = Guid && ConnectionManager ? ConnectionManager->PacketHandler.EntityManager.FindGameObject(Guid) : nullptr;
    auto* Actor = Object && CanHighlightObject(*Object, ConnectionManager->PacketHandler)
        ? SpawnedEntityActors.FindRef(Guid).Get() : nullptr;
    if (Actor && (!IsValid(Actor) || Actor->IsHidden() || Actor->ActorHasTag(SuppressHighlightTag)
        || (GetPawn() && GetPawn()->GetMovementBase() && GetPawn()->GetMovementBase()->GetOwner() == Actor)))
        Actor = nullptr;
    // Streaming may add render groups under a stationary cursor.
    const int32 ComponentCount = Actor ? Actor->GetComponents().Num() : 0;
    if (HoveredGameObject.Get() == Actor && ComponentCount == HoveredComponentCount) return;
    for (const auto& WeakMesh : HighlightedObjectMeshes)
    {
        auto* Mesh = WeakMesh.Get();
        if (!Mesh) continue;
        Mesh->EmptyOverrideMaterials();
    }
    HighlightedObjectMeshes.Reset();
    HoveredGameObject = Actor;
    HoveredComponentCount = ComponentCount;
    if (!Actor) return;
    const auto* Sky = Cast<AWowSkyManager>(UGameplayStatics::GetActorOfClass(this, AWowSkyManager::StaticClass()));
    if (!Sky) return;
    const FLinearColor Tint = Sky->GetObjectHighlightTint();
    for (auto* Mesh : TInlineComponentArray<UMeshComponent*>(Actor))
    {
        const bool bWmo = Mesh->ComponentHasTag(TEXT("WowGameObjectWmoMesh"));
        if (!bWmo && Mesh != Actor->GetRootComponent()) continue;
        if (bWmo ? HighlightWmoGroup(*Mesh, Tint) : HighlightM2(*Mesh, Tint))
            HighlightedObjectMeshes.Add(Mesh);
    }
}

void AWowGameplayController::ResumePendingKeyUse()
{
    // Item metadata and bag changes both publish OnPlayerInventoryUpdate.
    // Consume this click only once and revalidate it against the current bag,
    // player and spawn before running the normal range and lock checks.
    auto& Packets = ConnectionManager->PacketHandler;
    if (FPlatformTime::Seconds() > PendingKeyUse->Expires ||
        PendingKeyUse->Player != Packets.EntityManager.LocalPlayerGuid ||
        ConnectionManager->GetState() != EWowSessionState::WorldInGame)
    {
        PendingKeyUse.Reset();
        return;
    }
    if (!Packets.ItemTemplates.Contains(PendingKeyUse->Entry)) return;
    const auto Request = PendingKeyUse.GetValue();
    PendingKeyUse.Reset();
    const auto* Object = Packets.EntityManager.FindGameObject(Request.Object);
    const auto Key = FindGameObjectOpenKey(Packets.EntityManager, Request.Entry);
    if (!Object || !Key || Key->Guid != Request.Key || Object->GetGameObjectState() != Request.State ||
        !Request.Actor.IsValid() || Request.Actor.Get() != SpawnedEntityActors.FindRef(Request.Object).Get()) return;
    InteractWithGameObject(*Object);
}

const TArray<FIntVector4>* AWowGameplayController::GetGameObjectLockRequirements(uint32 LockId)
{
    if (!LockId) return nullptr;
    if (!bReadGameObjectLocks)
    {
        CacheWorldResources();
        TArray<uint8> Bytes;
        FDbcParser Table;
        if (CachedMpq && CachedMpq->ReadFile(TEXT("DBFilesClient\\Lock.dbc"), Bytes) &&
            Table.Parse(Bytes) && Table.GetFieldCount() >= 33)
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
    return GameObjectLocks.Find(LockId);
}

bool AWowGameplayController::CanTargetGameObjectWithItem(uint64 Guid)
{
    uint32 SpellId, ItemEntry;
    if (!Guid || !ConnectionManager || !ConnectionManager->GetPendingWorldItemSpell(SpellId, ItemEntry))
        return false;
    auto& Packets = ConnectionManager->PacketHandler;
    const auto* Object = Packets.EntityManager.FindGameObject(Guid);
    const auto* LocalPlayer = Packets.EntityManager.GetLocalPlayer();
    const auto* TargetingPawn = Cast<ACharacter>(GetPawn());
    const auto* Actor = SpawnedEntityActors.FindRef(Guid).Get();
    if (!Object || !LocalPlayer || !TargetingPawn || !IsValid(Actor) || Actor->IsHidden() ||
        (Object->GetGameObjectFlags() & (NotSelectable | InUse)) || !CanHighlightObject(*Object, Packets)) return false;

    const auto* Template = Packets.GameObjectTemplates.Find(Object->Entry);
    const auto* Requirements = Template ? GetGameObjectLockRequirements(GameObjectLockId(*Template)) : nullptr;
    const auto& Spells = FDbcStore::Get().Spells();
    const auto* Spell = Spells.GetById(SpellId);
    const auto* Range = Spell ? Spells.GetRange(Spell->RangeIndex) : nullptr;
    if (!Requirements || !Range || !Requirements->ContainsByPredicate([&](const FIntVector4& Requirement)
        { return MatchesItemLock(*Object, Requirement, ItemEntry, *Spell); })) return false;

    // The original targeting cursor compares the player's feet and the object's origin.
    const FVector Feet = TargetingPawn->GetActorLocation() - FVector(0, 0, TargetingPawn->GetCapsuleComponent()->GetScaledCapsuleHalfHeight());
    return IsWorldItemSpellInRange(Feet, Actor->GetActorLocation(), *LocalPlayer, Packets, *Spell, *Range);
}

namespace
{
FVector InteractionFeet(const APawn& Pawn)
{
    FVector Feet = Pawn.GetActorLocation();
    if (const auto* Character = Cast<ACharacter>(&Pawn))
        Feet.Z -= Character->GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
    return Feet;
}

bool InBarberChairRange(const FVector& Feet, const FVector& Seat)
{
    // 12340 uses the single chair slot and a strict three-yard limit for the initial click.
    return FVector::DistSquared(Feet, Seat) < FMath::Square(3. * FWowCoordinate::SCALE);
}

constexpr double VaultRange = 5. * FWowCoordinate::SCALE;
}

void AWowGameplayController::CheckGuildBankInteraction(uint64 Guid)
{
    // Include a pending activation. A late reply must not reopen an out-of-range vault.
    const auto& Entities = ConnectionManager->PacketHandler.EntityManager;
    const auto* LocalPlayerEntity = Entities.GetLocalPlayer();
    const auto* Entity = Entities.Find(Guid);
    const auto* Actor = SpawnedEntityActors.FindRef(Guid).Get();
    const auto* PlayerPawn = GetPawn().Get();
    const auto* Vault = Entity && Entity->IsGameObject() ? static_cast<const FWowGameObjectEntity*>(Entity) : nullptr;
    if (!PlayerPawn || !LocalPlayerEntity || LocalPlayerEntity->IsDead() || !Vault || Vault->GetGameObjectType() != WowGameObjectType::GUILD_BANK ||
        !IsValid(Actor) || Actor->IsHidden() || HasGameObjectUseRestriction(*Vault) ||
        !IsWithinGameObjectDisplayRange(*Actor, GameObjectDisplayBounds.Find(Vault->GetGameObjectDisplayId()),
            InteractionFeet(*PlayerPawn), VaultRange))
        ConnectionManager->CloseGuildBank();
}

void AWowGameplayController::InteractWithGameObject(const FWowEntity& Entity)
{
    PendingKeyUse.Reset();
    if (!ConnectionManager || !Entity.IsGameObject()) return;
    const auto& Object = static_cast<const FWowGameObjectEntity&>(Entity);
    const uint8 Type = Object.GetGameObjectType();
    const bool bMailbox = Type == WowGameObjectType::MAILBOX;
    const bool bGuildBank = Type == WowGameObjectType::GUILD_BANK;
    const bool bQuestgiver = Type == WowGameObjectType::QUESTGIVER;
    const bool bFishingNode = Type == WowGameObjectType::FISHING_NODE;
    const bool bBarberChair = Type == WowGameObjectType::BARBER_CHAIR;
    if (!bMailbox && !bGuildBank && !bQuestgiver && !bFishingNode && !bBarberChair &&
        !MayHavePageText(Type) && !IsWorldContainerOrSwitch(Type)) return;
    const auto DisplayError = [this](const TCHAR* Key, const TCHAR* Fallback)
    {
        const auto* Events = UIManager ? UIManager->GetEventSystem() : nullptr;
        const FString Message = Events ? Events->ResolveText(Key) : FString();
        FireUIEvent(TEXT("UI_ERROR_MESSAGE"), {Message.IsEmpty() || Message == Key ? FString(Fallback) : Message});
    };
    auto& Packets = ConnectionManager->PacketHandler;
    const auto* Template = Packets.GameObjectTemplates.Find(Entity.Entry);
    if (!bMailbox && !bGuildBank && !bFishingNode && !bBarberChair && !Template)
    {
        Packets.RequestGameObjectTemplate(Entity.Entry, Entity.Guid);
        return;
    }
    const bool bQuestGoober = Template && IsPageLessQuestGoober(*Template);
    if (MayHavePageText(Type) && !Template->PageText() && !bQuestGoober) return;
    if (bQuestGoober && !CanUseQuestGoober(Object, *Template, Packets)) return;
    auto* Actor = SpawnedEntityActors.FindRef(Entity.Guid).Get();
    const auto* PlayerPawn = GetPawn().Get();
    if (!IsValid(Actor) || Actor->IsHidden() || !PlayerPawn) return;
    if (bFishingNode && (!OwnsActiveFishingNode(Object, Packets.EntityManager.GetLocalPlayer()) || UsedFishingNode.Get() == Actor)) return;
    const double InteractionRange = bGuildBank ? VaultRange : bFishingNode ? FishingInteractionRange :
        bQuestgiver || Type == WowGameObjectType::TEXT_OBJECT ? ShopInteractionRange : 5. * FWowCoordinate::SCALE;
    const bool bUseDisplayBounds = bGuildBank || bQuestgiver || bFishingNode || bQuestGoober;
    const FVector PlayerPosition = bUseDisplayBounds || bBarberChair ? InteractionFeet(*PlayerPawn) : PlayerPawn->GetActorLocation();
    // The realm checks a barber chair's origin, rather than the edge of its selection box.
    const bool bInRange = bBarberChair
        ? InBarberChairRange(PlayerPosition, Actor->GetActorLocation())
        : bUseDisplayBounds
        ? IsWithinGameObjectDisplayRange(*Actor, GameObjectDisplayBounds.Find(Object.GetGameObjectDisplayId()), PlayerPosition, InteractionRange)
        : GameObjectInteractionBounds(*Actor).ComputeSquaredDistanceToPoint(PlayerPosition) <= FMath::Square(InteractionRange);
    if (!bInRange)
    {
        DisplayError(TEXT("ERR_USE_TOO_FAR"), TEXT("You are too far away."));
        return;
    }
    const uint32 Flags = Object.GetGameObjectFlags();
    if (HasGameObjectUseRestriction(Object))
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
    if (Packets.GuildBankGuid && Packets.GuildBankGuid != Entity.Guid)
        ConnectionManager->CloseGuildBank();
    if (bGuildBank)
    {
        const auto* LocalPlayerEntity = Packets.EntityManager.GetLocalPlayer();
        if (!LocalPlayerEntity || LocalPlayerEntity->IsDead()) return;
        if (!LocalPlayerEntity->GetField(PlayerField::GUILD_ID))
        {
            DisplayError(TEXT("ERR_GUILD_PLAYER_NOT_IN_GUILD"), TEXT("You are not in a guild."));
            return;
        }
        ConnectionManager->ActivateGuildBank(Entity.Guid);
        return;
    }
    if (bBarberChair)
    {
        Packets.UpdateBarberShop();
        const auto* Self = Packets.EntityManager.GetLocalPlayer();
        if (!Self || Self->IsDead() || Self->GetMountDisplayId() || Self->Movement.TransportGuid ||
            Self->GetDisplayId() != Self->GetNativeDisplayId() || Packets.GetActiveMover() != Self->Guid ||
            Packets.Barber.ChairGuid || Packets.Barber.Open || Packets.Barber.Submitted.IsSet()) return;
        CancelAutoFollow();
        if (auto* PlayerCharacter = Cast<AWowPlayerCharacter>(GetPawn())) PlayerCharacter->bIsAutoRunning = false;
        ConnectionManager->SendGameObjectUse(static_cast<int64>(Entity.Guid));
        Packets.BeginBarberInteraction(Entity.Guid);
    }
    else if (bMailbox)
    {
        UE_LOG(LogWowGameObjectVisuals, Log, TEXT("Opening mailbox guid=%llu entry=%u"), Entity.Guid, Entity.Entry);
        ShowMailbox(static_cast<int64>(Entity.Guid));
    }
    else if (Type == WowGameObjectType::TEXT_OBJECT)
    {
        Packets.ReadWorldItemText(Entity.Guid);
    }
    else if (bFishingNode)
    {
        // The realm ends the cast for an early click and opens loot after a bite.
        // Both replies may arrive after a second click on the same actor.
        UsedFishingNode = Actor;
        ConnectionManager->SendGameObjectUse(static_cast<int64>(Entity.Guid));
    }
    else
    {
        const uint32 LockId = GameObjectLockId(*Template);
        uint32 OpeningSpell = 0;
        TOptional<FGameObjectOpenKey> OpeningKey;
        if (LockId)
        {
            if (const auto* Requirements = GetGameObjectLockRequirements(LockId))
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
                            PendingKeyUse = FPendingKeyUse{Packets.EntityManager.LocalPlayerGuid, Entity.Guid,
                                Key->Guid, uint32(Requirement.Y), Object.GetGameObjectState(), FPlatformTime::Seconds() + 2.0, Actor};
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

bool FWowPosedGameObjectSelection::HasSelectionPose() const
{
    const auto* Selection = Proxy.Get();
    const auto* Component = Mesh.Get();
    const auto* SkeletalMesh = Component ? Component->GetSkeletalMeshAsset() : nullptr;
    const auto* Actor = Selection ? Selection->GetOwner() : nullptr;
    return Actor && Actor->GetActorEnableCollision() && !Actor->IsHidden()
        && Selection->GetCollisionEnabled() == ECollisionEnabled::QueryOnly && SkeletalMesh
        && Component->GetComponentSpaceTransforms().Num() == SkeletalMesh->GetRefSkeleton().GetNum();
}

bool FWowPosedGameObjectSelection::Trace(const FVector& Start, const FVector& End, double& ClosestTime)
{
    if (ClosestTime <= 0.) return false;
    const auto& Component = *Mesh.Get();
    const auto& Pose = Component.GetComponentSpaceTransforms();
    bool bPoseChanged = PosedBones.IsEmpty();
    for (int32 Bone = 0; Bone < PosedBones.Num() && !bPoseChanged; ++Bone)
        bPoseChanged = !PosedBones[Bone].Equals(Pose[MeshBones[Bone]]);
    if (bPoseChanged)
    {
        const auto& InverseBind = Component.GetSkeletalMeshAsset()->GetRefBasesInvMatrix();
        PoseBounds = FBox(ForceInit);
        PosedBones.SetNum(MeshBones.Num());
        SkinMatrices.SetNum(MeshBones.Num());
        for (int32 Bone = 0; Bone < MeshBones.Num(); ++Bone)
        {
            const int32 MeshBone = MeshBones[Bone];
            PosedBones[Bone] = Pose[MeshBone];
            SkinMatrices[Bone] = FMatrix(InverseBind[MeshBone]) * PosedBones[Bone].ToMatrixWithScale();
            if (BoneBounds[Bone].IsValid) PoseBounds += BoneBounds[Bone].TransformBy(SkinMatrices[Bone]);
        }
        // A weighted vertex is a convex combination of the transformed
        // influences. This union encloses its pose even between authored keys.
        bHaveVertices = false;
    }

    const FTransform& Transform = Component.GetComponentTransform();
    const FVector LocalStart = Transform.InverseTransformPosition(Start);
    const FVector LocalEnd = Transform.InverseTransformPosition(End);
    const FVector Direction = LocalEnd - LocalStart;
    const double LengthSquared = Direction.SizeSquared();
    const FVector TraceEnd = LocalStart + Direction * ClosestTime;
    if (LengthSquared <= UE_SMALL_NUMBER || !PoseBounds.IsValid
        || !FMath::LineBoxIntersection(PoseBounds, LocalStart, TraceEnd, TraceEnd - LocalStart)) return false;

    if (!bHaveVertices)
    {
        PosedVertices.SetNumUninitialized(Model->Vertices.Num());
        for (int32 Index = 0; Index < Model->Vertices.Num(); ++Index)
        {
            const auto& Vertex = Model->Vertices[Index];
            const FVector Reference = FWowCoordinate::ModelToUE(Vertex.Position);
            FVector Position = FVector::ZeroVector;
            for (int32 Influence = 0; Influence < 4; ++Influence)
            {
                if (const uint8 Weight = Vertex.BoneWeights[Influence])
                    Position += FVector(SkinMatrices[Vertex.BoneIndices[Influence]].TransformPosition(Reference)) * (Weight / 255.);
            }
            PosedVertices[Index] = Position;
        }
        bHaveVertices = true;
    }

    bool bHit = false;
    for (int32 Index = FirstIndex; Index < EndIndex; Index += 3)
    {
        FVector Point, Normal;
        if (!FMath::SegmentTriangleIntersection(LocalStart, TraceEnd, PosedVertices[Model->Indices[Index]],
            PosedVertices[Model->Indices[Index + 1]], PosedVertices[Model->Indices[Index + 2]], Point, Normal)) continue;
        const double Time = FVector::DotProduct(Point - LocalStart, Direction) / LengthSquared;
        if (Time >= 0. && Time < ClosestTime)
        {
            ClosestTime = Time;
            bHit = true;
        }
    }
    return bHit;
}

uint64 AWowGameplayController::TracePosedGameObjects(const FVector& Start, const FVector& End,
    FCollisionQueryParams& Query, FHitResult& Hit) const
{
    TArray<uint64, TInlineAllocator<8>> Active;
    for (const auto& Pair : PosedGameObjectSelections)
    {
        if (!Pair.Value->HasSelectionPose()) continue;
        Query.AddIgnoredComponent(Pair.Value->Proxy.Get());
        Active.Add(Pair.Key);
    }

    GetWorld()->LineTraceSingleByChannel(Hit, Start, End, ECC_Visibility, Query);
    double ClosestTime = Hit.bBlockingHit ? Hit.Time : 1.;
    uint64 Guid = 0;
    for (const uint64 Candidate : Active)
        if (PosedGameObjectSelections.FindChecked(Candidate)->Trace(Start, End, ClosestTime))
            Guid = Candidate;
    return Guid;
}

void AWowGameplayController::RefreshQuestObjectSelection()
{
    if (!ConnectionManager) return;
    // The realm may mark a nest active before the player's quest fields arrive.
    // Replay the eligibility check when the other input changes, including abandon.
    auto& Packets = ConnectionManager->PacketHandler;
    for (const auto& Pair : Packets.EntityManager.GetAll())
    {
        if (!Pair.Value->IsGameObject()) continue;
        const auto& Object = static_cast<const FWowGameObjectEntity&>(*Pair.Value);
        if (Object.GetGameObjectType() != WowGameObjectType::GOOBER || !SpawnedEntityActors.Contains(Object.Guid)) continue;
        const auto* Template = Packets.GameObjectTemplates.Find(Object.Entry);
        if (Template && IsPageLessQuestGoober(*Template)) SyncGameObjectVisual(Object);
    }
}

void AWowGameplayController::SyncActiveFishingNode(uint64 Guid)
{
    if (Guid == ActiveFishingNodeGuid) return;
    const uint64 Previous = ActiveFishingNodeGuid;
    ActiveFishingNodeGuid = Guid;
    auto& Entities = ConnectionManager->PacketHandler.EntityManager;
    for (const uint64 Changed : {Previous, Guid})
        if (const auto* Object = Entities.FindGameObject(Changed); Object && Object->GetGameObjectType() == WowGameObjectType::FISHING_NODE)
            SyncGameObjectVisual(*Object);
}

void AWowGameplayController::UpdateTransportGameObject(FWowGameObjectEntity& Entity, const FWowGameObjectEntity& Surface)
{
    const FTransform Pose = PassengerPose(Entity, Surface);
    Entity.Movement.Position = Pose.GetLocation();
    auto* Actor = SpawnedEntityActors.FindRef(Entity.Guid).Get();
    if (!IsValid(Actor)) return;
    Actor->SetActorLocationAndRotation(FWowCoordinate::WowToUE(Entity.Movement.Position), Pose.GetRotation());
}

void AWowGameplayController::SyncGameObjectVisual(const FWowGameObjectEntity& Entity)
{
    constexpr uint8 SpellFocusType=8;
    constexpr uint8 DuelArbiterType=16;
    auto* ExistingActor=SpawnedEntityActors.FindRef(Entity.Guid).Get();
    uint32 DisplayId=Entity.GetGameObjectDisplayId();
    const uint8 Type=Entity.GetGameObjectType();
    if (Entity.IsTransportSurface())
    {
        SyncTransportRoute(Entity);
        return;
    }
    const bool IsMailbox=Type==WowGameObjectType::MAILBOX;
    const bool bGuildBank = Type == WowGameObjectType::GUILD_BANK;
    const bool bGeneric = Type == WowGameObjectType::GENERIC;
    const bool bQuestgiver = Type == WowGameObjectType::QUESTGIVER;
    const bool bFishingNode = Type == WowGameObjectType::FISHING_NODE;
    const bool bBarberChair = Type == WowGameObjectType::BARBER_CHAIR;
    const bool IsDuelArbiter=Type==DuelArbiterType;
    const bool bDoor = Type == WowGameObjectType::DOOR;
    const bool IsContainerOrSwitch = IsWorldContainerOrSwitch(Type);
    const bool bDestructible = Type == DestructibleBuildingType;
    const bool NeedsTemplate = bQuestgiver || MayHavePageText(Type) || IsContainerOrSwitch || bDestructible;
    const auto* Template = ConnectionManager && NeedsTemplate
        ? ConnectionManager->PacketHandler.GameObjectTemplates.Find(Entity.Entry) : nullptr;
    if (ConnectionManager && NeedsTemplate && !Template)
        ConnectionManager->RequestGameObjectTemplate(Entity.Entry, Entity.Guid);
    const FIntVector4* DestructibleModel = nullptr;
    if (bDestructible && Template)
    {
        CacheWorldResources();
        if (CachedMpq && !bReadGameObjectDestructibleModels)
        {
            TArray<uint8> Bytes;
            FDbcParser Table;
            if (CachedMpq->ReadFile(TEXT("DBFilesClient\\DestructibleModelData.dbc"), Bytes) &&
                Table.Parse(Bytes) && Table.GetFieldCount() >= 17)
            {
                for (uint32 Row = 0; Row < Table.GetRecordCount(); ++Row)
                    GameObjectDestructibleModels.Emplace(Table.GetUInt(Row, 0), FIntVector4(
                        Table.GetUInt(Row, 3), Table.GetUInt(Row, 7), Table.GetUInt(Row, 11), Table.GetUInt(Row, 16)));
            }
            bReadGameObjectDestructibleModels = true;
        }
        DestructibleModel = GameObjectDestructibleModels.Find(Template->Data[DestructibleModelProperty]);
        if (!DisplayId)
        {
            // A missing state display inherits the preceding WMO in the 3.3.5 client.
            const uint32 Flags = Entity.GetGameObjectFlags();
            DisplayId = Template->Display;
            if (DestructibleModel && (Flags & (DestructibleDamaged | DestructibleDestroyed)))
            {
                if (DestructibleModel->X) DisplayId = DestructibleModel->X;
                if ((Flags & DestructibleDestroyed) && DestructibleModel->Y) DisplayId = DestructibleModel->Y;
            }
        }
    }
    const bool IsReadable = Template && Template->PageText();
    const auto* GooberLock = Type == WowGameObjectType::GOOBER && Template
        ? GetGameObjectLockRequirements(GameObjectLockId(*Template)) : nullptr;
    const bool bHasItemLock = GooberLock && GooberLock->ContainsByPredicate([](const FIntVector4& Requirement)
    {
        return Requirement.X == 1 && Requirement.Y != 0;
    });
    const bool bQuestGoober = Template && IsPageLessQuestGoober(*Template);
    const bool bExistingSelection = IsMailbox || bGuildBank || bQuestgiver || bFishingNode || bBarberChair ||
        IsReadable || IsContainerOrSwitch || bHasItemLock;
    const bool bHasSelection = bExistingSelection || bQuestGoober;
    const bool IsSelectable = bHasSelection && !(Entity.GetGameObjectFlags() & NotSelectable) &&
        (!(bFishingNode || bQuestGoober || bBarberChair) || (ConnectionManager && CanHighlightObject(Entity, ConnectionManager->PacketHandler)));
    const bool HasVisual=DisplayId!=0 && (bHasSelection || bGeneric || Type==SpellFocusType || IsDuelArbiter || bDestructible);
    // ResetAnimState uses the replicated display state. startOpen affects
    // the lock's CheckPropState, not the pose of an already spawned door.
    const bool bOpen = Entity.GetGameObjectState() != ReadyState;
    // Doors enable their M2 shell when the closing sequence reaches Closed.
    const bool bSolid = !bFishingNode && Entity.GetGameObjectState() == ReadyState;
    const bool bHighlight = bDestructible && DestructibleModel && !DestructibleModel->W && bSolid;
    const bool bPick = (IsSelectable || bHighlight) && !(Entity.GetGameObjectFlags() & NotSelectable);
    const bool bWmoSolid = bSolid && (!bQuestGoober || bExistingSelection);
    const auto SyncWmoState = [bDestructible, bHighlight, bPick, bWmoSolid](AActor& Actor)
    {
        if (bDestructible && !bHighlight) Actor.Tags.AddUnique(SuppressHighlightTag);
        else Actor.Tags.Remove(SuppressHighlightTag);
        // Destructible WMOs swap the entire active geometry, including the collision mesh.
        FWowWmoRenderer::SetGameObjectCollision(Actor, bPick, bDestructible || bWmoSolid);
    };
    const FName DisplayTag=HasVisual ? FName(*FString::Printf(TEXT("WowGameObjectDisplay_%u_%u"),uint32(Type),DisplayId)) : NAME_None;
    const auto* Surface = ConnectionManager && Entity.Movement.TransportGuid
        ? ConnectionManager->PacketHandler.EntityManager.FindGameObject(Entity.Movement.TransportGuid) : nullptr;
    const FTransform Pose = Surface && Surface->IsTransportSurface() ? PassengerPose(Entity, *Surface)
        : FTransform(GameObjectRotation(Entity), Entity.Movement.Position);
    const FVector Position=FWowCoordinate::WowToUE(Pose.GetLocation());
    const float Scale=FMath::IsFinite(Entity.Scale) && Entity.Scale>0 ? Entity.Scale : 1.f;
    const bool HasTransform=!Position.ContainsNaN() && FMath::IsFinite(Entity.Movement.Orientation);
    const FTransform Transform(HasTransform ? Pose.GetRotation() : FQuat::Identity,
        HasTransform ? Position : FVector::ZeroVector,FVector(Scale));
    const bool bExistingWmo = IsValid(ExistingActor) && ExistingActor->ActorHasTag(TEXT("WowGameObjectWmo"));
    const auto FindWmoManager = [&]() -> AWowWorldManager*
    {
        auto* World = GetWorld();
        if (!World || !CachedMpq || !CachedAssetCache) return nullptr;
        for (TActorIterator<AWowWorldManager> It(World); It; ++It)
            if (It->GetMpqManager() == CachedMpq && It->GetAssetCache() == CachedAssetCache) return *It;
        return nullptr;
    };
    if(IsValid(ExistingActor))
    {
        if(!ExistingActor->ActorHasTag(VisualTag)) return;
        if(HasVisual && ExistingActor->ActorHasTag(DisplayTag))
        {
            if(HasTransform && !ExistingActor->GetActorTransform().Equals(Transform))
                ExistingActor->SetActorTransform(Transform);
            if (bExistingWmo)
            {
                if (auto* Manager = FindWmoManager()) Manager->CancelGameObjectWmoReplacement(ExistingActor);
                SyncWmoState(*ExistingActor);
                return;
            }
            const bool bDoorClosedWithoutTransition = bDoor && bSolid && ExistingActor->ActorHasTag(OpenTag);
            if (IsContainerOrSwitch && (Template || bDoor || Type == WowGameObjectType::CHEST))
                SyncGameObjectAnimation(Entity, *ExistingActor, bOpen, false);
            SyncGameObjectCollision(*ExistingActor, IsSelectable, bSolid, this, bDoorClosedWithoutTransition);
            if (bFishingNode) StartFishingAnimation(Entity, *ExistingActor);
            StartGameObjectDespawn(Entity, *ExistingActor);
            return;
        }
    }
    const auto RetireExisting = [&]()
    {
        if (!IsValid(ExistingActor)) return;
        ExistingActor->Destroy();
        SpawnedEntityActors.Remove(Entity.Guid);
        PosedGameObjectSelections.Remove(Entity.Guid);
        AppliedGameObjectDespawnRevisions.Remove(Entity.Guid);
        AppliedFishingAnimationRevisions.Remove(Entity.Guid);
    };
    if (!HasVisual || !HasTransform)
    {
        if (HasVisual && bExistingWmo)
        {
            if (auto* Manager = FindWmoManager()) Manager->CancelGameObjectWmoReplacement(ExistingActor);
            return;
        }
        RetireExisting();
        return;
    }

    CacheWorldResources();
    auto* World=GetWorld();
    if(!World || !CachedMpq || !CachedAssetCache) return;
    ReadGameObjectDisplayModels();
    const FString* Path=GameObjectDisplayModels.Find(DisplayId);
    if (Path && Path->EndsWith(TEXT(".wmo")))
    {
        auto* Manager = FindWmoManager();
        if (!Manager) return;
        const auto ActivateVisual = [DisplayTag, IsReadable, SyncWmoState](AActor& Actor)
        {
            Actor.Tags.Add(VisualTag);
            Actor.Tags.Add(DisplayTag);
            if (IsReadable) Actor.Tags.Add(TEXT("WowReadableObject"));
            SyncWmoState(Actor);
        };
        if (bExistingWmo)
        {
            if (!ExistingActor->GetActorTransform().Equals(Transform)) ExistingActor->SetActorTransform(Transform);
            const TWeakObjectPtr<AWowGameplayController> Controller(this);
            const TWeakObjectPtr<AActor> Previous(ExistingActor);
            Manager->StreamGameObjectWmo(*Path, Transform, ExistingActor, DisplayTag,
                [Controller, Previous, ActivateVisual, Guid = Entity.Guid, Entry = Entity.Entry, DisplayId, Model = *Path](AActor& Actor)
                {
                    auto* Owner = Controller.Get();
                    auto* Old = Previous.Get();
                    if (!Owner || !Old || Old->IsActorBeingDestroyed() || Owner->SpawnedEntityActors.FindRef(Guid).Get() != Old)
                        return false;
                    if (Owner->HoveredGameObject.Get() == Old) Owner->UpdateGameObjectHover(0);
                    Old->SetActorHiddenInGame(true);
                    Old->SetActorEnableCollision(false);
                    Actor.SetActorHiddenInGame(false);
                    Actor.SetActorEnableCollision(true);
                    ActivateVisual(Actor);
                    Owner->SpawnedEntityActors.Add(Guid, &Actor);
                    Old->Destroy();
                    UE_LOG(LogWowGameObjectVisuals, Log, TEXT("World object WMO guid=%llu entry=%u display=%u model=%s"),
                        Guid, Entry, DisplayId, *Model);
                    return true;
                });
            return;
        }
        RetireExisting();
        auto* Actor = Manager->StreamGameObjectWmo(*Path, Transform);
        if (!Actor) return;
        ActivateVisual(*Actor);
        SpawnedEntityActors.Add(Entity.Guid, Actor);
        UE_LOG(LogWowGameObjectVisuals, Log, TEXT("World object WMO guid=%llu entry=%u display=%u model=%s"),
            Entity.Guid, Entity.Entry, DisplayId, **Path);
        return;
    }
    if (bExistingWmo && bDestructible)
    {
        if (auto* Manager = FindWmoManager()) Manager->CancelGameObjectWmoReplacement(ExistingActor);
        return;
    }
    RetireExisting();
    if (bDestructible) return;
    if(!Path || !Path->EndsWith(TEXT(".m2"))) return;

    const auto Model=FWowDoodadManager::GetOrParseM2(*Path,CachedMpq);
    if(!Model || (Type==SpellFocusType && Model->ParticleEmitters.IsEmpty())) return;
    const bool bHasAnimation = Model->AnimationTracks.ContainsByPredicate([IsContainerOrSwitch](const FM2AnimationData& Clip)
    {
        return (Clip.AnimationId == DespawnSequence ||
            (IsContainerOrSwitch && Clip.AnimationId >= 146 && Clip.AnimationId <= 149)) && !Clip.BoneTracks.IsEmpty();
    });
    const bool bHasLayeredEffects = Model->RenderPasses.ContainsByPredicate(
        [&Model](const FM2RenderPass& Pass){return SupportsGameObjectEffect(*Model, Pass);});
    auto* SkeletalMesh=bHasAnimation || bHasLayeredEffects || bFishingNode
        ? GameObjectAnimatedMesh(*Path,*Model,CachedMpq,CachedAssetCache,bHasLayeredEffects) : nullptr;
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
        if (bDoor || bFishingNode) AnimatedMesh->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPose;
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
    if (Lights && !bFishingNode) Lights->RegisterWorldEmitters(Mesh, Model, *Path, CachedMpq, CachedAssetCache);
    if (auto* AnimatedMesh=Cast<USkeletalMeshComponent>(Mesh))
    {
        auto* Animation=NewObject<UWowAnimationController>(Actor);
        Actor->AddInstanceComponent(Animation);
        Animation->RegisterComponent();
        Animation->InitializeRuntime(AnimatedMesh,Model);
        AddLayeredGameObjectEffects(*AnimatedMesh, Model, CachedMpq, CachedAssetCache);
        if (bFishingNode && !Model->ParticleEmitters.IsEmpty())
        {
            auto* Effects = NewObject<UWowM2EmitterComponent>(Actor);
            Actor->AddInstanceComponent(Effects);
            Effects->SetupAttachment(AnimatedMesh);
            // The authored emitter is invisible in Stand and enabled by Custom0.
            Effects->FollowParentAnimation();
            Effects->RegisterComponent();
            if (!Effects->Initialize(Model, CachedMpq, CachedAssetCache, 0.f, false, false)) Effects->DestroyComponent();
        }
    }
    if (bHasSelection)
    {
        const FBox Bounds = SkeletalMesh ? GameObjectSelectionBounds(*Model, SkeletalMesh->GetBounds().GetBox())
            : StaticMesh->GetBoundingBox();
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
        if (auto* AnimatedMesh = IsContainerOrSwitch ? Cast<USkeletalMeshComponent>(Mesh) : nullptr)
        {
            if (auto PosedSelection = MakePosedGameObjectSelection(*Selection, *AnimatedMesh, Model))
            {
                AnimatedMesh->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
                PosedGameObjectSelections.Add(Entity.Guid, MoveTemp(PosedSelection));
            }
        }
        if (IsReadable) Actor->Tags.Add(TEXT("WowReadableObject"));
    }
    // Generic objects can have authored geometry without an interaction box.
    // Barber chairs use a selection shell. Blocking the pawn with the seat mesh
    // would lift the server's chair teleport out of its seated origin.
    if (bGeneric || (bExistingSelection && !bFishingNode && !bBarberChair)) AddGameObjectCollision(*Mesh, *Model);
    SyncGameObjectCollision(*Actor, IsSelectable, bSolid, this);
    SpawnedEntityActors.Add(Entity.Guid,Actor);
    if (IsContainerOrSwitch && (Template || bDoor || Type == WowGameObjectType::CHEST))
        SyncGameObjectAnimation(Entity, *Actor, bOpen, true);
    if (bFishingNode) StartFishingAnimation(Entity, *Actor);
    StartGameObjectDespawn(Entity,*Actor);
    UE_LOG(LogWowGameObjectVisuals,Log,TEXT("%s visual guid=%llu entry=%u display=%u model=%s"),
        bGuildBank?TEXT("Guild vault"):IsMailbox?TEXT("Mailbox"):bQuestgiver?TEXT("Questgiver"):bFishingNode?TEXT("Fishing node"):bBarberChair?TEXT("Barber chair"):IsReadable?TEXT("Readable object"):(IsContainerOrSwitch || bGeneric)?TEXT("World object"):IsDuelArbiter?TEXT("Duel arbiter"):TEXT("Spell focus"),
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
    Actor.Tags.Remove(ClosingDoorTag);

    auto* Animation = FWowCharacterBuilder::GetAnimationController(&Actor);
    auto* Runtime = Animation ? Animation->GetRuntimeInstance() : nullptr;
    if (Runtime && Runtime->GetM2AnimationId() != int32(DespawnSequence))
    {
        const int32 Stable = bOpen ? DoorOpenSequence : DoorClosedSequence;
        const int32 Transition = bOpen ? DoorOpeningSequence : DoorClosingSequence;
        const bool bDoor = Entity.GetGameObjectType() == WowGameObjectType::DOOR;
        if (!bInitial && PlayObjectTransition(*Runtime, bOpen, bDoor))
        {
            // Wrath's doors enable their bounds in ANIMSTATE_CLOSED.
            if (bDoor && !bOpen) Actor.Tags.AddUnique(ClosingDoorTag);
            if (bDoor || Runtime->HasM2GameObjectReferencePose(Stable))
                CompleteGameObjectTransition(*this, Actor, *Runtime, bOpen);
        }
        else if (!Runtime->PlayM2GameObjectState(Stable, bInitial))
            Runtime->PlayM2Animation(Transition, false, bInitial && bDoor ? 1.f : 0.f);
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
            const uint32 DisplayId = DisplayTable.GetUInt(Row, 0);
            FString Path=DisplayTable.GetString(Row,1);
            if(Path.EndsWith(TEXT(".mdx")) || Path.EndsWith(TEXT(".mdl")))
            {
                Path.LeftChopInline(4);
                Path+=TEXT(".m2");
            }
            if (!Path.EndsWith(TEXT(".m2")) && !Path.EndsWith(TEXT(".wmo"))) continue;
            GameObjectDisplayModels.Add(DisplayId, MoveTemp(Path));
            if (DisplayTable.GetFieldCount() >= 18)
            {
                const FVector A = FWowCoordinate::ModelToUE(FVector(DisplayTable.GetFloat(Row, 12),
                    DisplayTable.GetFloat(Row, 13), DisplayTable.GetFloat(Row, 14)));
                const FVector B = FWowCoordinate::ModelToUE(FVector(DisplayTable.GetFloat(Row, 15),
                    DisplayTable.GetFloat(Row, 16), DisplayTable.GetFloat(Row, 17)));
                if (!A.ContainsNaN() && !B.ContainsNaN())
                    GameObjectDisplayBounds.Add(DisplayId, FBox(A.ComponentMin(B), A.ComponentMax(B)));
            }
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

void AWowGameplayController::StartFishingAnimation(const FWowGameObjectEntity& Entity, AActor& Actor)
{
    const uint32 Revision = Entity.FishingAnimationRevision;
    if (!Revision || AppliedFishingAnimationRevisions.FindRef(Entity.Guid) == Revision) return;
    const auto* Animation = FWowCharacterBuilder::GetAnimationController(&Actor);
    auto* Runtime = Animation ? Animation->GetRuntimeInstance() : nullptr;
    if (!Runtime) return;
    AppliedFishingAnimationRevisions.Add(Entity.Guid, Revision);
    const int32 Sequence = FirstCustomSequence + Entity.FishingAnimation;
    const bool bStarted = Runtime->PlayM2Animation(Sequence, false);
    UE_LOG(LogWowGameObjectVisuals, Log, TEXT("fishing-animation guid=%llu state=%u revision=%u sequence=%d started=%d duration=%.3f"),
        Entity.Guid, uint32(Entity.GetGameObjectState()), Revision, Sequence, bStarted, bStarted ? Runtime->GetM2Duration() : 0.f);
    if (!bStarted) return;
    FTimerHandle Timer;
    Actor.GetWorldTimerManager().SetTimer(Timer, FTimerDelegate::CreateWeakLambda(&Actor,
        [Controller = TWeakObjectPtr<AWowGameplayController>(this), Anim = TWeakObjectPtr<UWowM2AnimInstance>(Runtime),
            Guid = Entity.Guid, Revision, Sequence]
        {
            if (Controller.IsValid() && Anim.IsValid() && Anim->GetM2AnimationId() == Sequence &&
                Controller->AppliedFishingAnimationRevisions.FindRef(Guid) == Revision)
                Anim->PlayM2Animation(0, true);
        }), Runtime->GetM2Duration(), false);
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
    AppliedFishingAnimationRevisions.Reset();
    ActiveFishingNodeGuid = 0;
    UsedFishingNode.Reset();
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

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowQuestGooberUse, "WowUnreal.GameObject.QuestGooberEligibility",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowQuestGooberUse::RunTest(const FString&)
{
    FWowPacketHandler Packets;
    FWowGameObjectEntity Nest;
    Nest.Entry = 6906;
    Nest.SetField(GameObjectField::BYTES_1, 1u | (uint32(WowGameObjectType::GOOBER) << 8));
    Nest.SetField(GameObjectField::FLAGS, InteractCondition);
    auto& Template = Packets.GameObjectTemplates.Add(Nest.Entry);
    Template.Type = WowGameObjectType::GOOBER;
    Template.Data[0] = 75;
    Template.Data[1] = 905;
    TestTrue(TEXT("A page-less, locked quest nest is an ordinary use candidate"), IsPageLessQuestGoober(Template));
    Template.Data[7] = 1;
    TestFalse(TEXT("Leave readable goobers on the existing readable path"), IsPageLessQuestGoober(Template));
    Template.Data[7] = 0;
    Template.Data[1] = MAX_uint32;
    TestFalse(TEXT("Keep the separately targeted B2 flame outside ordinary quest-objective use"), IsPageLessQuestGoober(Template));
    Template.Data[1] = 905;
    Template.Data[2] = 4;
    TestFalse(TEXT("Leave scripted event goobers out of the quest-only use path"), IsPageLessQuestGoober(Template));
    Template.Data[2] = 0;
    Template.Data[10] = 1;
    TestFalse(TEXT("Leave spell-casting goobers out of the quest-only use path"), IsPageLessQuestGoober(Template));
    Template.Data[10] = 0;

    Nest.SetField(GameObjectField::DYNAMIC, QuestActivation);
    TestFalse(TEXT("Replicated activation without the local quest is insufficient"), FindActiveGooberQuest(Nest, Template, Packets) != nullptr);
    auto& Log = Packets.QuestLog.AddDefaulted_GetRef();
    Log.QuestId = 905;
    TestTrue(TEXT("An active, selectable nest for the local quest can be highlighted"), FindActiveGooberQuest(Nest, Template, Packets) != nullptr);
    TestFalse(TEXT("Do not send use without the matching objective metadata and player"), CanUseQuestGoober(Nest, Template, Packets));

    auto& Quest = Packets.QuestTemplates.Add(905);
    Quest.Id = 905;
    Quest.CreatureId[1] = 0x80000000u | 6907u;
    Quest.CreatureCount[1] = 1;
    Quest.CreatureId[3] = 0x80000000u | Nest.Entry;
    Quest.CreatureCount[3] = 1;
    Packets.EntityManager.LocalPlayerGuid = 1;
    auto& Player = Packets.EntityManager.PromoteToTyped(1, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    constexpr uint16 QuestField = PlayerField::BASE + 0x000A;
    Player.SetField(QuestField, 905);
    TestTrue(TEXT("The uncredited red nest has a pending objective"), CanUseQuestGoober(Nest, Template, Packets));
    const TArray<uint8> BlueCredit{0x89, 0x03, 0, 0, 0xfb, 0x1a, 0, 0x80,
        1, 0, 0, 0, 1, 0, 0, 0, 0x01, 0, 0, 0xfb, 0x1a, 0, 0x10, 0xf1};
    Packets.HandlePacket(WowOpcode::SMSG_QUEST_UPDATE_ADD_KILL, BlueCredit);
    TestTrue(TEXT("Credit for another nest does not consume the red objective"), CanUseQuestGoober(Nest, Template, Packets));
    auto RedCredit = BlueCredit;
    RedCredit[4] = RedCredit[19] = 0xfa;
    Packets.HandlePacket(WowOpcode::SMSG_QUEST_UPDATE_ADD_KILL, RedCredit);
    TestFalse(TEXT("Red credit prevents another use before the replicated counter arrives"), CanUseQuestGoober(Nest, Template, Packets));
    Player.SetField(QuestField, 0);
    TestFalse(TEXT("Cached credit cannot authorize use after the replicated quest slot is cleared"), CanUseQuestGoober(Nest, Template, Packets));
    Packets.RefreshQuestLog();
    Player.SetField(QuestField, 905);
    Packets.RefreshQuestLog();
    if (!TestTrue(TEXT("Reaccepting the same quest starts with no cached credit"),
        Packets.QuestLog.Num() == 1 && CanUseQuestGoober(Nest, Template, Packets))) return false;
    Player.SetField(QuestField + 3, 1u << 16);
    TestFalse(TEXT("A relog with the red objective already credited cannot use it again"), CanUseQuestGoober(Nest, Template, Packets));
    Player.SetField(QuestField + 3, 0);
    Packets.QuestLog[0].State = 2;
    TestFalse(TEXT("A failed quest cannot use the nest"), CanUseQuestGoober(Nest, Template, Packets));
    Packets.QuestLog[0].State = 0;
    Nest.SetField(GameObjectField::DYNAMIC, 0);
    TestFalse(TEXT("No use while the realm deactivates the nest"), CanUseQuestGoober(Nest, Template, Packets));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowGameObjectItemTarget, "WowUnreal.GameObject.ItemTarget",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowGameObjectItemTarget::RunTest(const FString&)
{
    FWowGameObjectEntity Flame;
    Flame.SetField(GameObjectField::BYTES_1, 1u | (uint32(WowGameObjectType::GOOBER) << 8));
    FSpellDbcEntry Spell{};
    Spell.ID = 1538;
    Spell.Targets = 0x4000;
    Spell.Effect[0] = 33;
    Spell.EffectImplicitTargetA[0] = 23;
    const FIntVector4 RodLock(1, 3710, 0, 0);
    TestTrue(TEXT("The rod fits a ready flame's item-key lock"), MatchesItemLock(Flame, RodLock, 3710, Spell));
    TestFalse(TEXT("Reject a different key and the wrong open action"),
        MatchesItemLock(Flame, RodLock, 3711, Spell) || MatchesItemLock(Flame, FIntVector4(1, 3710, 0, 1), 3710, Spell));
    Flame.SetField(GameObjectField::BYTES_1, 2u | (uint32(WowGameObjectType::GOOBER) << 8));
    TestFalse(TEXT("Reject the flame in alternate active state"), MatchesItemLock(Flame, RodLock, 3710, Spell));

    const FWowUnitEntity Player;
    const FWowPacketHandler Packets;
    FSpellDbc::FRange Range;
    Range.Max[0] = 20;
    const FVector Origin = FVector::ZeroVector;
    TestTrue(TEXT("Include the center at the twenty-yard targeting limit"),
        IsWorldItemSpellInRange(FVector(20.0 * FWowCoordinate::SCALE, 0, 0), Origin, Player, Packets, Spell, Range));
    TestFalse(TEXT("Exclude a target outside the limit, including vertical distance"),
        IsWorldItemSpellInRange(FVector(0, 0, 20.25 * FWowCoordinate::SCALE), Origin, Player, Packets, Spell, Range));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowGameObjectQuestgiver, "WowUnreal.GameObject.Questgiver",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowBarberChairTest, "WowUnreal.GameObject.BarberChair",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)


bool FIdleWowBarberChairTest::RunTest(const FString&)
{
    TestTrue(TEXT("The use radius stops before three yards"),
        InBarberChairRange(FVector(2.99 * FWowCoordinate::SCALE, 0, 0), FVector::ZeroVector) &&
        !InBarberChairRange(FVector(0, 3. * FWowCoordinate::SCALE, 0), FVector::ZeroVector));
    FString DataPath;
    FMpqManager Mpq;
    if (!FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath) || !Mpq.Initialize(DataPath))
    {
        AddError(TEXT("Supply -wowdata=<original Data directory>"));
        return false;
    }
    FWowAssetCache Cache;
    auto* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Test world"), World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    ON_SCOPE_EXIT
    {
        GEngine->DestroyWorldContext(World);
        World->DestroyWorld(false);
    };

    auto* Controller = World->SpawnActor<AWowGameplayController>();
    Controller->CachedMpq = &Mpq;
    Controller->CachedAssetCache = &Cache;
    Controller->ConnectionManager = NewObject<UWowConnectionManager>(Controller);
    auto& Handler = Controller->ConnectionManager->PacketHandler;
    constexpr uint64 ChairGuid = 0xF11002E8F700D6B5ull;
    auto& Chair = static_cast<FWowGameObjectEntity&>(Handler.EntityManager.PromoteToTyped(ChairGuid,
        WowTypeMask::OBJECT | WowTypeMask::GAMEOBJECT));
    Chair.Entry = 190711;
    Chair.Movement.Position = FVector(10, -5, 1);
    Chair.SetField(GameObjectField::DISPLAY_ID, 7896);
    Chair.SetField(GameObjectField::BYTES_1, ReadyState | (WowGameObjectType::BARBER_CHAIR << 8));
    Controller->SyncGameObjectVisual(Chair);
    auto* Actor = Controller->SpawnedEntityActors.FindRef(ChairGuid).Get();
    if (!TestNotNull(TEXT("The Stormwind chair renders with just replicated display and type"), Actor)) return false;
    auto* Selection = FindObjectFast<UBoxComponent>(Actor, SelectionName);
    if (!TestNotNull(TEXT("A selection shell belongs to the chair"), Selection)) return false;

    const FVector Mid = Selection->GetComponentLocation();
    const auto TraceChair = [Controller, Mid]
    {
        return Controller->TraceWorldUnit(Mid + FVector(0, 0, 250), Mid - FVector(0, 0, 250));
    };
    TestTrue(TEXT("The chair has a hit target that can highlight"), !Actor->IsHidden() &&
        CanHighlightObject(Chair, Handler) && TraceChair() == ChairGuid);
    const auto* Mesh = Cast<UPrimitiveComponent>(Actor->GetRootComponent());
    TestTrue(TEXT("The selection proxy cannot catch the pawn on the teleport into the seat"),
        Selection->GetCollisionResponseToChannel(ECC_Pawn) == ECR_Ignore && Mesh &&
        Mesh->GetCollisionEnabled() == ECollisionEnabled::NoCollision);

    Chair.SetField(GameObjectField::FLAGS, NotSelectable);
    Controller->SyncGameObjectVisual(Chair);
    TestTrue(TEXT("A disabled chair remains rendered without highlighting or picking"),
        Controller->SpawnedEntityActors.FindRef(ChairGuid).Get() == Actor && !Actor->IsHidden() &&
        !CanHighlightObject(Chair, Handler) && TraceChair() == 0);
    Chair.SetField(GameObjectField::FLAGS, 0);
    Controller->SyncGameObjectVisual(Chair);
    TestEqual(TEXT("Clearing the restriction restores selection on the existing chair"), TraceChair(), ChairGuid);
    return true;
}

bool FIdleWowGameObjectQuestgiver::RunTest(const FString&)
{
    FString DataPath;
    FMpqManager Mpq;
    if (!FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath) || !Mpq.Initialize(DataPath))
    {
        AddError(TEXT("Supply -wowdata=<original Data directory>"));
        return false;
    }
    FWowAssetCache Cache;
    UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Test world"), World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    auto* Controller = World->SpawnActor<AWowGameplayController>();
    Controller->CachedMpq = &Mpq;
    Controller->CachedAssetCache = &Cache;
    const TStrongObjectPtr<UWowConnectionManager> Net(NewObject<UWowConnectionManager>());
    auto& Packets = Net->PacketHandler;
    auto& Entity = static_cast<FWowGameObjectEntity&>(Packets.EntityManager.PromoteToTyped(1,
        WowTypeMask::OBJECT | WowTypeMask::GAMEOBJECT));
    Entity.Entry = 68;
    Entity.Scale = 1.79f;
    Entity.Movement.Position = FVector(-9668.23, 683.391, 36.3331);
    Entity.Movement.Orientation = 2.53949f;
    Entity.WorldRotation = FQuat(0.067211, 0.043912, 0.95288, 0.292532).GetNormalized();
    Entity.SetField(GameObjectField::DISPLAY_ID, 17);
    Entity.SetField(GameObjectField::BYTES_1, ReadyState | (WowGameObjectType::QUESTGIVER << 8));
    Entity.SetField(GameObjectField::FLAGS, InteractCondition);
    Entity.SetField(GameObjectField::DYNAMIC, QuestActivation);
    Controller->SyncGameObjectVisual(Entity);
    auto* Actor = Controller->SpawnedEntityActors.FindRef(Entity.Guid).Get();
    if (TestNotNull(TEXT("Display 17 loads before the questgiver template"), Actor))
    {
        const auto* Selection = FindObjectFast<UBoxComponent>(Actor, SelectionName);
        TestTrue(TEXT("The visible poster has a selectable proxy"), !Actor->IsHidden() && Selection &&
            Selection->GetCollisionEnabled() == ECollisionEnabled::QueryOnly &&
            Selection->GetCollisionResponseToChannel(ECC_Visibility) == ECR_Block && CanHighlightObject(Entity, Packets));
        const auto* Bounds = Controller->GameObjectDisplayBounds.Find(17);
        if (TestNotNull(TEXT("DBC display bounds are available"), Bounds))
        {
            const auto OutsideEdge = [Bounds, Actor, &Entity](double Yards)
            {
                const FVector Local(Bounds->Max.X * Entity.Scale + Yards * FWowCoordinate::SCALE, 0, 0);
                return Actor->GetActorTransform().TransformPositionNoScale(Local);
            };
            TestTrue(TEXT("Can open 5.25 yards from the rotated display bounds"),
                IsWithinGameObjectDisplayRange(*Actor, Bounds, OutsideEdge(5.25), ShopInteractionRange));
            TestFalse(TEXT("Cannot open 5.75 yards from the rotated display bounds"),
                IsWithinGameObjectDisplayRange(*Actor, Bounds, OutsideEdge(5.75), ShopInteractionRange));
            TestFalse(TEXT("Cannot open from well outside the bounds"),
                IsWithinGameObjectDisplayRange(*Actor, Bounds, OutsideEdge(10.0), ShopInteractionRange));
        }
        Entity.SetField(GameObjectField::FLAGS, InteractCondition | NotSelectable);
        Controller->SyncGameObjectVisual(Entity);
        TestTrue(TEXT("A not-selectable update leaves the same visible poster without picking or hover"),
            Controller->SpawnedEntityActors.FindRef(Entity.Guid).Get() == Actor && !Actor->IsHidden() && Selection &&
            Selection->GetCollisionEnabled() == ECollisionEnabled::NoCollision && !CanHighlightObject(Entity, Packets));
        TestTrue(TEXT("Not-selectable rejects use even with quest activation"), HasGameObjectUseRestriction(Entity));
        Entity.SetField(GameObjectField::FLAGS, InteractCondition);
        Entity.SetField(GameObjectField::DYNAMIC, 0);
        TestTrue(TEXT("Conditional questgiver with no activation rejects use"), HasGameObjectUseRestriction(Entity));
        Entity.SetField(GameObjectField::DYNAMIC, QuestActivation);
        Controller->SyncGameObjectVisual(Entity);
        TestTrue(TEXT("Clearing not-selectable restores picking"), Selection && Selection->GetCollisionEnabled() == ECollisionEnabled::QueryOnly);
        TestFalse(TEXT("Quest activation permits ordinary use"), HasGameObjectUseRestriction(Entity));
        Entity.SetField(GameObjectField::DYNAMIC, QuestActivation | NoInteract);
        TestTrue(TEXT("No-interact takes priority over quest activation"), HasGameObjectUseRestriction(Entity));
        Entity.SetField(GameObjectField::DYNAMIC, QuestActivation);
        Entity.SetField(GameObjectField::BYTES_1, AlternateActiveState | (WowGameObjectType::QUESTGIVER << 8));
        TestTrue(TEXT("An alternate-active questgiver rejects use"), HasGameObjectUseRestriction(Entity));
        Entity.SetField(GameObjectField::BYTES_1, ReadyState | (WowGameObjectType::GENERIC << 8));
        Controller->SyncGameObjectVisual(Entity);
        auto* Decoration = Controller->SpawnedEntityActors.FindRef(Entity.Guid).Get();
        TestTrue(TEXT("Changing the questgiver type keeps the model but drops its interaction proxy"),
            Decoration && Decoration != Actor && !Decoration->IsHidden() &&
            !FindObjectFast<UBoxComponent>(Decoration, SelectionName));
        Entity.SetField(GameObjectField::DISPLAY_ID, 5251);
        Controller->SyncGameObjectVisual(Entity);
        auto* Tree = Controller->SpawnedEntityActors.FindRef(Entity.Guid).Get();
        TestTrue(TEXT("The Winter Veil tree loads as scenery without a questgiver hit box"),
            Tree && Tree != Decoration && !Tree->IsHidden() && !FindObjectFast<UBoxComponent>(Tree, SelectionName));
        Entity.SetField(GameObjectField::DISPLAY_ID, 0);
        Controller->SyncGameObjectVisual(Entity);
        TestFalse(TEXT("A generic object without a display removes the old visual"),
            Controller->SpawnedEntityActors.Contains(Entity.Guid));
    }
    World->DestroyWorld(false);
    GEngine->DestroyWorldContext(World);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowGameObjectPosedSelection, "WowUnreal.GameObject.PosedSelection",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowGameObjectPosedSelection::RunTest(const FString&)
{
    FString DataPath;
    FMpqManager Mpq;
    if (!FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath) || !Mpq.Initialize(DataPath))
    {
        AddError(TEXT("Supply -wowdata=<original Data directory>"));
        return false;
    }

    FWowAssetCache Cache;
    auto* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Test world"), World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    auto* Controller = World->SpawnActor<AWowGameplayController>();
    Controller->CachedMpq = &Mpq;
    Controller->CachedAssetCache = &Cache;

    FWowGameObjectEntity Button;
    Button.Guid = 6582;
    Button.Entry = 142214;
    Button.Scale = 2.f;
    Button.Movement.Position = FVector(-551.574, 706.112, -325.738);
    Button.Movement.Orientation = .662801f;
    Button.WorldRotation = FQuat(.037235, -.102301, .323633, .939899).GetNormalized();
    Button.SetField(GameObjectField::DISPLAY_ID, 339);
    Button.SetField(GameObjectField::BYTES_1, ReadyState | (WowGameObjectType::BUTTON << 8));
    Controller->SyncGameObjectVisual(Button);
    auto* Actor = Controller->SpawnedEntityActors.FindRef(Button.Guid).Get();
    auto* Mesh = Actor ? Cast<USkeletalMeshComponent>(Actor->GetRootComponent()) : nullptr;
    auto* Animation = Actor ? FWowCharacterBuilder::GetAnimationController(Actor) : nullptr;
    auto* Runtime = Animation ? Animation->GetRuntimeInstance() : nullptr;
    if (TestNotNull(TEXT("142214 loads its original skeletal mesh"), Mesh)
        && TestNotNull(TEXT("142214 has a runtime M2 animation"), Runtime)
        && TestTrue(TEXT("142214 uses posed picking"), Controller->PosedGameObjectSelections.Contains(Button.Guid)))
    {
        // Model-space yards including the realm's scale. The full source
        // transform still rotates and places the ray in the world.
        const auto Point = [Actor, &Button](FVector2D XY, double Z)
        {
            return Actor->GetActorTransform().TransformPosition(
                FWowCoordinate::ModelToUE(FVector(XY.X, XY.Y, Z) / Button.Scale));
        };
        const auto Trace = [Controller, &Point](FVector2D XY)
        {
            return Controller->TraceWorldUnit(Point(XY, 20.), Point(XY, -20.));
        };
        const auto TraceOldBox = [World, &Point, Actor](FVector2D XY)
        {
            FHitResult Hit;
            return World->LineTraceSingleByChannel(Hit, Point(XY, 20.), Point(XY, -20.), ECC_Visibility)
                && Hit.GetActor() == Actor && Hit.GetComponent()->GetFName() == SelectionName;
        };
        const FVector2D Center(.1, 0.);
        const FVector2D OpenHole(.6158073416445404, .42758988924324504);
        const FVector2D OpenEdge(-.02020789193920791, -.5472387377172708);
        TestFalse(TEXT("Keyless Stand remains absent from generic clip playback"), Runtime->PlayM2Animation(0, true));
        TestTrue(TEXT("The original Closed sequence has a reference pose"), Runtime->HasM2GameObjectReferencePose(DoorClosedSequence));
        Controller->SyncGameObjectAnimation(Button, *Actor, false, true);
        TestEqual(TEXT("An initially closed object selects 147"), Runtime->GetM2AnimationId(), DoorClosedSequence);
        TestTrue(TEXT("Closed 147 keeps the original 200 ms clock and variation"),
            FMath::IsNearlyEqual(Runtime->GetM2Duration(), .2f, .0001f) && Runtime->GetM2VariationId() == 0);
        const struct FPoseCase
        {
            int32 Sequence;
            float Fraction;
            FVector2D Hole;
            TOptional<FVector2D> Edge;
        } Cases[] = {
            {147, 0.f, FVector2D(.5685692854443913, .6056020732969045), {}},
            {148, .5f, FVector2D(.6220258333594504, -.46247103102505205), FVector2D(-.019005008053755112, .0037513557821511334)},
            {149, 0.f, OpenHole, OpenEdge},
        };
        for (const auto& Case : Cases)
        {
            const FString Label = FString::Printf(TEXT("M2 sequence %d"), Case.Sequence);
            const bool bStarted = Case.Sequence == DoorClosedSequence ? Runtime->GetM2AnimationId() == DoorClosedSequence
                : Runtime->PlayM2Animation(Case.Sequence, true, Case.Fraction);
            if (!TestTrue(Label + TEXT(" starts"), bStarted)) continue;
            // Advance one loop to settle the crossfade at the same sample time.
            const float Duration = Runtime->GetM2Duration();
            Runtime->NativeUpdateAnimation(Duration);
            Mesh->TickAnimation(0.f, false);
            Mesh->RefreshBoneTransforms();
            TestTrue(Label + TEXT(" holds the reference sample time"),
                FMath::IsNearlyEqual(Runtime->GetM2Time(), Duration * Case.Fraction, 0.0001f));
            TestEqual(Label + TEXT(" center selects 142214"), Trace(Center), Button.Guid);
            TestTrue(Label + TEXT(" empty ray crossed the old box"), TraceOldBox(Case.Hole));
            TestEqual(Label + TEXT(" empty ray crosses no visible triangles"), Trace(Case.Hole), uint64(0));
            if (Case.Edge)
            {
                TestFalse(Label + TEXT(" visible edge was outside the old box"), TraceOldBox(*Case.Edge));
                TestEqual(Label + TEXT(" visible edge selects 142214"), Trace(*Case.Edge), Button.Guid);
            }
        }

        Controller->SyncGameObjectAnimation(Button, *Actor, true, true);
        Controller->SyncGameObjectAnimation(Button, *Actor, false, false);
        if (TestEqual(TEXT("Closing from Open plays the original transition"), Runtime->GetM2AnimationId(), DoorClosingSequence))
        {
            Runtime->NativeUpdateAnimation(Runtime->GetM2Duration());
            CompleteGameObjectTransition(*Controller, *Actor, *Runtime, false);
            Runtime->NativeUpdateAnimation(Runtime->GetM2Duration());
            Mesh->TickAnimation(0.f, false);
            Mesh->RefreshBoneTransforms();
            TestEqual(TEXT("A completed close returns to 147"), Runtime->GetM2AnimationId(), DoorClosedSequence);
            TestEqual(TEXT("The old open edge no longer selects the closed button"), Trace(OpenEdge), uint64(0));
            TestEqual(TEXT("The closed button still selects at its center"), Trace(Center), Button.Guid);
        }

        auto* Wall = World->SpawnActor<AActor>();
        auto* Body = NewObject<UBoxComponent>(Wall);
        Wall->SetRootComponent(Body);
        Body->SetBoxExtent(FVector(15.));
        Body->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
        Body->SetCollisionResponseToAllChannels(ECR_Ignore);
        Body->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
        Body->RegisterComponent();
        Wall->SetActorLocation(Point(Center, 5.));
        TestEqual(TEXT("A nearer world surface occludes 142214"), Trace(Center), uint64(0));
        Wall->Destroy();

        Button.SetField(GameObjectField::FLAGS, NotSelectable);
        Controller->SyncGameObjectVisual(Button);
        TestEqual(TEXT("Server flags still disable posed selection"), Trace(Center), uint64(0));
        Button.SetField(GameObjectField::FLAGS, 0);
        Controller->SyncGameObjectVisual(Button);
        TestEqual(TEXT("Restoring server flags enables the posed selection"), Trace(Center), Button.Guid);

        FWowGameObjectEntity Tram;
        Tram.Guid = 268559;
        Tram.Entry = 194437;
        Tram.Scale = 1.f;
        Tram.Movement.Position = FVector(2306.87, 274.237, 424.288);
        Tram.Movement.Orientation = 1.52255f;
        Tram.WorldRotation = FQuat(0., 0., .689845, .723957).GetNormalized();
        Tram.SetField(GameObjectField::DISPLAY_ID, 8504);
        Tram.SetField(GameObjectField::BYTES_1, ReadyState | (WowGameObjectType::BUTTON << 8));
        Controller->SyncGameObjectVisual(Tram);
        auto* TramActor = Controller->SpawnedEntityActors.FindRef(Tram.Guid).Get();
        const auto* TramProxy = TramActor ? FindObjectFast<UBoxComponent>(TramActor, SelectionName) : nullptr;
        if (TestNotNull(TEXT("Route 204's 194437 has its usual selection box"), TramProxy))
        {
            TestNotNull(TEXT("Route 204's 194437 has its authored collision body"),
                FindObjectFast<UProceduralMeshComponent>(TramActor, CollisionTag));
            TestFalse(TEXT("Route 204's 194437 retains the existing selection path"),
                Controller->PosedGameObjectSelections.Contains(Tram.Guid));
            const FVector Z(0., 0., TramProxy->Bounds.SphereRadius + 10.);
            TestEqual(TEXT("The tram control resolves at its realm transform"),
                Controller->TraceWorldUnit(TramProxy->Bounds.Origin + Z, TramProxy->Bounds.Origin - Z), Tram.Guid);

            // Put a real rear target behind the empty section of the open
            // Gnomeregan button's old box to prove it cannot steal the hit.
            const FVector Reposition = Point(OpenHole, -8.) - TramProxy->Bounds.Origin;
            TramActor->AddActorWorldOffset(Reposition);
            TestEqual(TEXT("The closed button covers the rear control"), Trace(OpenHole), Button.Guid);
            Controller->SyncGameObjectAnimation(Button, *Actor, true, true);
            Runtime->NativeUpdateAnimation(Runtime->GetM2Duration());
            Mesh->TickAnimation(0.f, false);
            Mesh->RefreshBoneTransforms();
            TestEqual(TEXT("The foreground button reopened"), Runtime->GetM2AnimationId(), DoorOpenSequence);
            TestEqual(TEXT("The empty foreground section preserves picking the tram control"), Trace(OpenHole), Tram.Guid);
        }

    }

    World->DestroyWorld(false);
    GEngine->DestroyWorldContext(World);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowFishingNodeInteraction, "WowUnreal.GameObject.FishingNodeInteraction",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowFishingNodeInteraction::RunTest(const FString&)
{
    const TStrongObjectPtr<UWowConnectionManager> Net(NewObject<UWowConnectionManager>());
    auto& Packets = Net->PacketHandler;
    auto& Entities = Packets.EntityManager;
    Entities.LocalPlayerGuid = 1;
    auto& Player = Entities.PromoteToTyped(1, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    auto& Bobber = static_cast<FWowGameObjectEntity&>(Entities.PromoteToTyped(2, WowTypeMask::OBJECT | WowTypeMask::GAMEOBJECT));
    Bobber.Entry = 35591;
    Bobber.SetField(GameObjectField::CREATED_BY, 3);
    Bobber.SetField(GameObjectField::BYTES_1, ReadyState | (WowGameObjectType::FISHING_NODE << 8));
    Player.SetField(UnitField::CHANNEL_OBJECT, 2);
    TestFalse(TEXT("A foreign bobber is not selectable even with matching channel GUID"), CanHighlightObject(Bobber, Packets));
    Bobber.SetField(GameObjectField::CREATED_BY, 1);
    Player.SetField(UnitField::CHANNEL_OBJECT, 4);
    TestFalse(TEXT("An old owned bobber is not selectable during another cast"), CanHighlightObject(Bobber, Packets));
    Player.SetField(UnitField::CHANNEL_OBJECT, 2);
    TestTrue(TEXT("An early click is allowed on the active owned cast"), CanHighlightObject(Bobber, Packets));
    Bobber.SetField(GameObjectField::BYTES_1, WowGameObjectType::FISHING_NODE << 8);
    TestTrue(TEXT("A bite leaves the bobber selectable"), CanHighlightObject(Bobber, Packets));
    Bobber.SetField(GameObjectField::FLAGS, NotSelectable);
    TestFalse(TEXT("Server flags can disable the current owned bobber"), CanHighlightObject(Bobber, Packets));

    UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Test world"), World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    auto* Actor = World->SpawnActor<AActor>();
    const FBox ModelBounds(FVector(-64, -20, -22), FVector(18, 40, 57)); // Display 668 in UE model axes.
    TestTrue(TEXT("An ordinary 20-yard cast is in range"),
        IsWithinGameObjectDisplayRange(*Actor, &ModelBounds, FVector(2000, 0, 0), FishingInteractionRange));
    TestTrue(TEXT("100 yards from the model origin can be within its expanded bounds"),
        IsWithinGameObjectDisplayRange(*Actor, &ModelBounds, FVector(10000, 0, 0), FishingInteractionRange));
    TestFalse(TEXT("The same active bobber rejects a clearly distant click"),
        IsWithinGameObjectDisplayRange(*Actor, &ModelBounds, FVector(10100, 0, 0), FishingInteractionRange));
    World->DestroyWorld(false);
    GEngine->DestroyWorldContext(World);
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
    // A rotating platform's mechanism stops below its deck. Its animation
    // envelope extends through the controls and must not intercept clicks.
    const FBox Envelope(FVector(-1200, -1800, -1018), FVector(1200, 1800, 6296));
    TestTrue(TEXT("A model without geometry keeps the render bounds"),
        GameObjectSelectionBounds(Model, Envelope).Equals(Envelope));
    Model.Vertices.SetNum(2);
    Model.Vertices[0].Position = FVector(-12, -9, -10.175);
    Model.Vertices[1].Position = FVector(12, 9, 50.987);
    const FBox Mechanism = GameObjectSelectionBounds(Model, Envelope);
    TestTrue(TEXT("A control 52 yards up is outside the visible mechanism"),
        Envelope.IsInside(FVector(0, 0, 5200)) && !Mechanism.IsInside(FVector(0, 0, 5200)));
    TestTrue(TEXT("Selectable vertices follow the mesh axes"),
        Mechanism.Max.Equals(FVector(900, 1200, 5098.7), .01));
    Model.CollisionVertices = {{-1,0,0}, {1,0,0}, {1,0,2}, {-1,0,2}};
    Model.CollisionIndices = {0,1,2,0,2,3};
    TestTrue(TEXT("An authored solid retains its normal selection bounds"),
        GameObjectSelectionBounds(Model, Envelope).Equals(Envelope));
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

#include "Camera/CameraComponent.h"
#include "Components/CapsuleComponent.h"
#include "GameFramework/SpringArmComponent.h"
#include "WowPlayerCharacter.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowGameObjectArrivalCamera, "WowUnreal.Collision.GameObjectArrivalCamera",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowGameObjectArrivalCamera::RunTest(const FString&)
{
    auto* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Test world"), World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    auto* Player = World->SpawnActor<AWowPlayerCharacter>();
    auto* Controller = World->SpawnActor<AWowGameplayController>();
    auto* Movement = CastChecked<UWowPlayerMovementComponent>(Player->GetCharacterMovement());
    Controller->Possess(Player);
    Controller->SetControlRotation(FRotator::ZeroRotator);
    Movement->CheckTeleportEnclosure({}, false);

    auto* Object = World->SpawnActor<AActor>();
    auto* Visual = NewObject<UStaticMeshComponent>(Object);
    Object->SetRootComponent(Visual);
    Visual->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Visual->RegisterComponent();
    FM2Data Model;
    Model.CollisionVertices = {{-1,-1,-1}, {1,-1,-1}, {1,1,-1}, {-1,1,-1},
        {-1,-1,1}, {1,-1,1}, {1,1,1}, {-1,1,1}};
    Model.CollisionIndices = {0,1,5,0,5,4, 1,2,6,1,6,5, 2,3,7,2,7,6, 3,0,4,3,4,7};
    AddGameObjectCollision(*Visual, Model);
    SyncGameObjectBody(*Object, true, Controller);
    auto* Body = FindObjectFast<UProceduralMeshComponent>(Object, CollisionTag);
    const double Started = FPlatformTime::Seconds();
    ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, World, Player, Movement, Object, Body, Started]()
    {
        const bool bReady = FWowWorldCollision::IsReady(Object);
        if (!bReady && FPlatformTime::Seconds() - Started < 5.) return false;
        TestTrue(TEXT("The shell is ready and remains solid"), bReady && Body->GetCollisionEnabled() == ECollisionEnabled::QueryOnly);
        auto* Capsule = Player->GetCapsuleComponent();
        TestTrue(TEXT("A shell that loads after login lets the placed pawn leave"),
            Capsule->GetMoveIgnoreComponents().Contains(Body));
        auto* Arm = Player->CameraBoom.Get();
        Arm->TickComponent(.016f, LEVELTICK_All, &Arm->PrimaryComponentTick);
        TestFalse(TEXT("The escape shell no longer retracts the camera"), Arm->IsCollisionFixApplied());
        TSet<FPrimitiveComponentId> Hidden;
        const auto DisplayId = CastChecked<UPrimitiveComponent>(Object->GetRootComponent())->GetPrimitiveSceneId();
        Movement->HideOccupiedObjects(Hidden);
        TestTrue(TEXT("The local view clears only the occupied visual"), Hidden.Num() == 1 && Hidden.Contains(DisplayId));
        Player->SetActorLocation(FVector(250, 0, 0), false);
        Movement->CheckTeleportEnclosure({}, false);
        Movement->CheckArrivingGameObject(*Body);
        Hidden.Reset();
        Movement->HideOccupiedObjects(Hidden);
        TestTrue(TEXT("The next view after leaving shows the visual again"), Hidden.IsEmpty());
        Arm->TickComponent(.016f, LEVELTICK_All, &Arm->PrimaryComponentTick);
        TestTrue(TEXT("From outside, the same shell blocks the camera and pawn"),
            Arm->IsCollisionFixApplied() && !Capsule->GetMoveIgnoreComponents().Contains(Body));
        World->DestroyWorld(false);
        GEngine->DestroyWorldContext(World);
        return true;
    }));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowDoorAnimationReversal, "WowUnreal.Animation.DoorReversal",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowDoorAnimationReversal::RunTest(const FString&)
{
    auto Data = MakeShared<FM2Data>();
    Data->Bones.SetNum(1);
    Data->Bones[0].ParentBone = -1;
    for (const int32 Sequence : {DoorOpeningSequence, DoorClosingSequence})
    {
        auto& Clip = Data->AnimationTracks.AddDefaulted_GetRef();
        Clip.AnimationId = Sequence;
        Clip.Duration = Sequence == DoorOpeningSequence ? 2000 : 1000;
        Clip.BoneTracks.SetNum(1);
    }
    auto* Runtime = NewObject<UWowM2AnimInstance>(NewObject<USkeletalMeshComponent>());
    Runtime->InitializeModel(Data);
    TestTrue(TEXT("A normal transition starts at the beginning"), PlayObjectTransition(*Runtime, true, true));
    TestEqual(TEXT("Initial opening time"), Runtime->GetM2Time(), 0.f);
    Runtime->NativeUpdateAnimation(.5f);
    TestTrue(TEXT("A running opening animation can be reversed"), PlayObjectTransition(*Runtime, false, true));
    TestEqual(TEXT("Quarter open means starting three quarters closed"), Runtime->GetM2Time(), .75f);
    Runtime->NativeUpdateAnimation(.125f);
    TestTrue(TEXT("The door can reverse again"), PlayObjectTransition(*Runtime, true, true));
    TestEqual(TEXT("A second reversal uses the new clip's normalized progress"), Runtime->GetM2Time(), .25f);
    Runtime->NativeUpdateAnimation(2.f);
    TestTrue(TEXT("Closing a fully open door starts a full transition"), PlayObjectTransition(*Runtime, false, true));
    TestEqual(TEXT("Full closing time starts at zero"), Runtime->GetM2Time(), 0.f);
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
