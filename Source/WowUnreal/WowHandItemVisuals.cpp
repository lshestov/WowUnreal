#include "WowGameplayController.h"
#include "Coord/WowCoordinate.h"
#include "Formats/Dbc/DbcStore.h"
#include "Formats/M2Types.h"
#include "WowDoodadManager.h"
#include "WowM2EmitterComponent.h"

void AWowGameplayController::FHandItemVisual::Reset()
{
    for (auto& Effect : Effects) if (auto* Component = Effect.Get()) Component->DestroyComponent();
    Effects.Reset();
    Weapon.Reset();
    Id = 0;
}

void AWowGameplayController::UpdateHandItemVisual(FHandItemVisual& Visual,
    const FWowEquipmentManager::FWorldHandSlot& Slot, uint32 Enchantments)
{
    const auto& Store = FDbcStore::Get();
    const auto& Items = Store.ItemUi();
    const auto* Display = Store.ItemDisplayInfo().GetById(Slot.DisplayId);
    auto* Weapon = Slot.Component.Get();
    const uint32 Id = Weapon && Display ? Items.ResolveWeaponVisual(Display->ItemVisual, Enchantments) : 0;
    if (Id == Visual.Id && Weapon == Visual.Weapon.Get()) return;
    Visual.Reset();
    Visual.Id = Id;
    Visual.Weapon = Weapon;
    const auto* Effects = Id ? Items.WeaponVisual(Id) : nullptr;
    if (!Effects || !Weapon) return;
    FString Path;
    if (!FWowEquipmentManager::ResolveEquipmentPaths(CachedMpq, Slot.DisplayId, Slot.Attachment, Path, nullptr,0,0,true)) return;
    const auto WeaponModel = FWowDoodadManager::GetOrParseM2(Path,CachedMpq);
    if (!WeaponModel) return;
    for (const FM2Attachment& Point : WeaponModel->Attachments)
    {
        if (Point.Id >= uint32(Effects->Num())) continue;
        const FString& EffectPath = (*Effects)[Point.Id];
        if (EffectPath.IsEmpty()) continue;
        const auto EffectModel = FWowDoodadManager::GetOrParseM2(EffectPath,CachedMpq);
        if (!EffectModel) continue;
        auto* WeaponOwner = Weapon->GetOwner();
        auto* Component = NewObject<UWowM2EmitterComponent>(WeaponOwner);
        WeaponOwner->AddInstanceComponent(Component);
        Component->SetupAttachment(Weapon);
        // The equipment mesh is rendered in bind pose, so the M2 model-space point follows its grip.
        Component->SetRelativeLocation(FWowCoordinate::ModelToUE(Point.Position));
        Component->ComponentTags.Add(*EffectPath);
        Component->RegisterComponent();
        if (!Component->Initialize(EffectModel, CachedMpq, CachedAssetCache, 60.f))
        {
            Component->DestroyComponent();
            continue;
        }
        Component->ExtendEmission(TNumericLimits<double>::Max());
        Visual.Effects.Add(Component);
    }
}
