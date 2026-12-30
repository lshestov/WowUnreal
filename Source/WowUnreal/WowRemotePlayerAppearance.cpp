#include "WowRemotePlayerAppearance.h"

#include "Formats/Dbc/DbcStore.h"
#include "WowCharacterBuilder.h"
#include "WowConnectionManager.h"
#include "WowGameplayController.h"
#include "WowLocalPlayerModel.h"
#include "WowVisibleEquipment.h"
#include "Coord/WowCoordinate.h"

DEFINE_LOG_CATEGORY_STATIC(LogWowRemotePlayerAppearance, Log, All);

FWowRemotePlayerAppearance FWowRemotePlayerAppearance::Read(const FWowEntity& Entity)
{
    FWowRemotePlayerAppearance Appearance;
    Appearance.Race = Entity.GetFieldByte(UnitField::BYTES_0, 0);
    Appearance.Class = Entity.GetFieldByte(UnitField::BYTES_0, 1);
    Appearance.Gender = WowLocalPlayerModel::NativeGender(Entity, {});
    Appearance.Customization = Entity.GetField(PlayerField::BYTES);
    Appearance.FacialHair = Entity.GetFieldByte(PlayerField::BYTES_2, 0);
    for (int32 Index = 0; Index < UE_ARRAY_COUNT(WowBodyItemVisual::Slots); ++Index)
        Appearance.BodyEntries[Index] = WowVisibleEquipment::GetEntry(Entity, WowBodyItemVisual::Slots[Index]);
    return Appearance;
}

bool FWowRemotePlayerAppearance::HasSameCustomization(const FWowRemotePlayerAppearance& Other) const
{
    return Race == Other.Race && Gender == Other.Gender && Class == Other.Class &&
        Customization == Other.Customization && FacialHair == Other.FacialHair;
}

bool FWowRemotePlayerAppearance::operator==(const FWowRemotePlayerAppearance& Other) const
{
    return HasSameCustomization(Other) && FMemory::Memcmp(BodyEntries, Other.BodyEntries, sizeof(BodyEntries)) == 0;
}

void AWowGameplayController::ObserveRemotePlayerAppearance(const FWowEntity& Entity)
{
    const auto Desired = FWowRemotePlayerAppearance::Read(Entity);
    if (!Desired.Race) return;

    auto& Model = RemotePlayerModels.FindOrAdd(Entity.Guid);
    if (Model.Desired == Desired) return;

    ClearRemotePlayerItemWaiters(Entity.Guid);
    Model.Desired = Desired;
    DirtyRemotePlayerModels.Add(Entity.Guid);
}

void AWowGameplayController::ClearRemotePlayerItemWaiters(uint64 Guid)
{
    if (auto* Model = RemotePlayerModels.Find(Guid))
    {
        for (const uint32 Entry : Model->WaitingFor) RemotePlayerItemWaiters.RemoveSingle(Entry, Guid);
        Model->WaitingFor.Reset();
    }
}

void AWowGameplayController::OnRemotePlayerItemTemplate(uint32 Entry)
{
    for (auto It = RemotePlayerItemWaiters.CreateConstKeyIterator(Entry); It; ++It)
        DirtyRemotePlayerModels.Add(It.Value());
}

void AWowGameplayController::UpdateRemotePlayerModels()
{
    if (DirtyRemotePlayerModels.IsEmpty() || !ConnectionManager) return;
    CacheWorldResources();
    if (!CachedMpq || !CachedAssetCache || !GetWorld()) return;

    // Limit expensive mesh and atlas builds when many players enter view at once.
    constexpr int32 BudgetPerFrame = 4;
    const auto& Entities = ConnectionManager->PacketHandler.EntityManager;
    for (int32 Index = 0; Index < BudgetPerFrame && !DirtyRemotePlayerModels.IsEmpty(); ++Index)
    {
        auto It = DirtyRemotePlayerModels.CreateIterator();
        const uint64 Guid = *It;
        It.RemoveCurrent();
        if (const auto* Entity = Entities.Find(Guid)) RefreshRemotePlayerModel(*Entity);
    }
}

void AWowGameplayController::RefreshRemotePlayerModel(const FWowEntity& Entity)
{
    auto* Model = RemotePlayerModels.Find(Entity.Guid);
    if (!Model) return;

    ClearRemotePlayerItemWaiters(Entity.Guid);
    const auto& Desired = Model->Desired;

    const auto& Packets = ConnectionManager->PacketHandler;
    const auto& DbcItems = FDbcStore::Get().ItemUi();
    FWowCharacterBuilder::FCharacterParams Params;
    Params.Race = static_cast<FWowCharacterBuilder::ERace>(Desired.Race);
    Params.Gender = static_cast<FWowCharacterBuilder::EGender>(Desired.Gender);
    Params.Customization.RaceId = Params.BodyEquipment.RaceId = Desired.Race;
    Params.Customization.Gender = Params.BodyEquipment.Gender = Desired.Gender;
    Params.Customization.ClassId = Desired.Class;
    Params.Customization.SkinColor = Desired.Customization & 0xff;
    Params.Customization.FaceVariation = (Desired.Customization >> 8) & 0xff;
    Params.Customization.HairStyle = (Desired.Customization >> 16) & 0xff;
    Params.Customization.HairColor = Desired.Customization >> 24;
    Params.Customization.FacialHairStyle = Desired.FacialHair;

    decltype(Model->RenderedBody) Body;
    bool bComplete = true;
    for (int32 Index = 0; Index < UE_ARRAY_COUNT(Desired.BodyEntries); ++Index)
    {
        const uint32 Entry = Desired.BodyEntries[Index];
        const auto* Item = Packets.ItemTemplates.Find(Entry);
        const auto Visual = WowBodyItemVisual::Find(Entry, Item, DbcItems);
        const auto Display = Visual.Get(WowBodyItemVisual::FDisplay{});
        Body.Add(Display);
        FWowCharacterBuilder::AddCharacterEquipment(Params, Display.DisplayId, Display.InventoryType,
            WowBodyItemVisual::Slots[Index]);

        if (Entry && !Item && !Packets.MissingItemTemplates.Contains(Entry))
        {
            Model->WaitingFor.AddUnique(Entry);
            RemotePlayerItemWaiters.AddUnique(Entry, Entity.Guid);
            ConnectionManager->RequestItemTemplate(Entry, /*bAppearanceOnly=*/true);
            bComplete &= Visual.IsSet();
        }
    }

    const AActor* Previous = SpawnedEntityActors.FindRef(Entity.Guid);
    if (IsValid(Previous))
    {
        // Keep the current outfit when a custom item still has no display metadata.
        if (!bComplete) return;
        if (Model->Rendered.IsSet() && Model->Rendered.GetValue().HasSameCustomization(Desired) &&
            Model->RenderedBody == Body) return;
    }

    FVector Position = FWowCoordinate::WowToUE(Entity.Movement.Position);
    if (Position.ContainsNaN()) Position = FVector::ZeroVector;
    const FRotator Rotation(0, FMath::IsFinite(Entity.Movement.Orientation)
        ? -FMath::RadiansToDegrees(Entity.Movement.Orientation) : 0.0, 0);
    if (!IsValid(Previous)) Position = ResolveRemotePlayerSpawnPosition(Entity, Position);
    auto* Actor = FWowCharacterBuilder::SpawnCharacterWithEquipment(GetWorld(), CachedMpq, CachedAssetCache,
        Params, IsValid(Previous) ? Previous->GetActorLocation() : Position,
        IsValid(Previous) ? Previous->GetActorRotation() : Rotation);
    if (!Actor) return;

    InstallEntityModel(Entity, Actor);
    Model->Rendered = Desired;
    Model->RenderedBody = MoveTemp(Body);
    UE_LOG(LogWowRemotePlayerAppearance, Log,
        TEXT("Remote player model GUID=%llu race=%d gender=%d outfitReady=%d shirt=%u chest=%u legs=%u feet=%u"),
        Entity.Guid, Desired.Race, Desired.Gender, bComplete, Params.BodyEquipment.ShirtDisplayId,
        Params.BodyEquipment.ChestDisplayId, Params.BodyEquipment.PantsDisplayId, Params.BodyEquipment.BootsDisplayId);
}
