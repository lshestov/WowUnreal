#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Components/SkeletalMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "Formats/Dbc/DbcStore.h"
#include "Materials/MaterialInterface.h"
#include "Misc/Crc.h"
#include "Misc/ScopeExit.h"
#include "Mpq/MpqManager.h"
#include "WowAssetCache.h"
#include "WowConnectionManager.h"
#include "WowGameplayController.h"
#include "WowPlayerCharacter.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowLocalOutfitTest, "WowUnreal.PlayerDisplay.LocalOutfitUpdates",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowLocalOutfitTest::RunTest(const FString&)
{
    FString Path;
    if (!FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Path))
    {
        AddError(TEXT("Supply -wowdata=<existing client Data>"));
        return false;
    }

    FMpqManager Mpq;
    if (!TestTrue(TEXT("Existing MPQs open"), Mpq.Initialize(Path))) return false;
    FDbcStore::Get().LoadAll(Mpq);
    FDbcStore::Get().LoadDeferred(Mpq);
    FWowAssetCache Cache;
    UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    ON_SCOPE_EXIT
    {
        GEngine->DestroyWorldContext(World);
        World->DestroyWorld(false);
    };

    auto* Controller = World->SpawnActor<AWowGameplayController>();
    auto* Player = World->SpawnActor<AWowPlayerCharacter>();
    Controller->Possess(Player);
    Controller->CachedMpq = &Mpq;
    Controller->CachedAssetCache = &Cache;
    Controller->ConnectionManager = NewObject<UWowConnectionManager>(Controller);

    auto& Handler = Controller->ConnectionManager->PacketHandler;
    Handler.OnPlayerInventoryUpdate.AddUObject(Controller, &AWowGameplayController::OnPlayerInventoryUpdated);
    auto& Entities = Handler.EntityManager;
    constexpr uint64 Guid = 1;
    constexpr uint32 Shirt = 38, Pants = 39, Boots = 40, Sword = 49778, Ring = 5351;
    Entities.LocalPlayerGuid = Guid;
    auto& Local = Entities.PromoteToTyped(Guid, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Local.SetField(UnitField::BYTES_0, 0x0101); // Human male warrior.
    const auto SetVisible = [&](uint8 Slot, uint32 Entry)
    {
        Local.SetField(PlayerField::VISIBLE_ITEM_BASE + 2 * Slot, Entry);
    };
    const auto Atlas = [&]() -> UTexture2D*
    {
        for (const auto* Material : Player->GetMesh()->GetMaterials())
        {
            UTexture* Texture = nullptr;
            if (!Material || !Material->GetTextureParameterValue(FMaterialParameterInfo(TEXT("BaseTexture")), Texture))
                continue;
            auto* Candidate = Cast<UTexture2D>(Texture);
            if (Candidate && Candidate->GetSizeX() == 512 && Candidate->GetSizeY() == 512) return Candidate;
        }
        return nullptr;
    };
    const auto AtlasCrc = [&]() -> TOptional<uint32>
    {
        const auto* Texture = Atlas();
        auto* PlatformData = Texture ? Texture->GetPlatformData() : nullptr;
        if (!PlatformData || PlatformData->Mips.IsEmpty()) return {};
        auto& Bulk = PlatformData->Mips[0].BulkData;
        const int64 Size = Bulk.GetBulkDataSize();
        if (!Bulk.IsBulkDataLoaded() || Size != 512 * 512 * 4) return {};
        TOptional<uint32> Crc;
        if (const void* Data = Bulk.LockReadOnly()) Crc = FCrc::MemCrc32(Data, int32(Size));
        Bulk.Unlock();
        return Crc;
    };

    SetVisible(PlayerField::EQUIPMENT_SLOT_SHIRT, Shirt);
    SetVisible(PlayerField::EQUIPMENT_SLOT_LEGS, Pants);
    SetVisible(PlayerField::EQUIPMENT_SLOT_FEET, Boots);
    SetVisible(PlayerField::EQUIPMENT_SLOT_MAINHAND, Sword);
    SetVisible(PlayerField::EQUIPMENT_SLOT_FINGER1, Ring);
    Controller->SetupLocalPlayerCharacterModel(Local);
    const auto Equipped = AtlasCrc();
    if (!TestTrue(TEXT("The cold local body has an atlas before the ring or starter templates arrive"),
        Equipped.IsSet() && Handler.ItemTemplates.IsEmpty())) return false;

    SetVisible(PlayerField::EQUIPMENT_SLOT_SHIRT, 0);
    Controller->SetupLocalPlayerCharacterModel(Local);
    const auto Removed = AtlasCrc();
    if (!TestTrue(TEXT("Removing the shirt changes the atlas while the ring template is still absent"),
        Removed.IsSet() && Removed.GetValue() != Equipped.GetValue() && !Handler.ItemTemplates.Contains(Ring))) return false;

    auto* BeforeHidden = Atlas();
    Local.SetField(PlayerField::FLAGS, 0x400 | 0x800);
    SetVisible(PlayerField::EQUIPMENT_SLOT_HEAD, 90001);
    SetVisible(PlayerField::EQUIPMENT_SLOT_BACK, 90002);
    SetVisible(PlayerField::EQUIPMENT_SLOT_FINGER2, Ring);
    Controller->SetupLocalPlayerCharacterModel(Local);
    TestTrue(TEXT("Unknown hidden helm and cloak and an unseen ring do not invalidate the atlas"), Atlas() == BeforeHidden);

    SetVisible(PlayerField::EQUIPMENT_SLOT_SHIRT, Shirt);
    Controller->SetupLocalPlayerCharacterModel(Local);
    const auto Restored = AtlasCrc();
    TestTrue(TEXT("Item.dbc restores the same shirt before any server item template"),
        Restored.IsSet() && Restored.GetValue() == Equipped.GetValue() && Handler.ItemTemplates.IsEmpty());

    auto* BeforeRingReply = Atlas();
    auto& RingTemplate = Handler.ItemTemplates.FindOrAdd(Ring);
    RingTemplate.Id = Ring;
    RingTemplate.DisplayId = 6011;
    RingTemplate.InventoryType = 11;
    Handler.OnPlayerInventoryUpdate.Broadcast();
    TestTrue(TEXT("A reply about an invisible slot does not rebuild the body"), Atlas() == BeforeRingReply);

    auto& ShirtTemplate = Handler.ItemTemplates.FindOrAdd(Shirt);
    ShirtTemplate.Id = Shirt;
    ShirtTemplate.DisplayId = 9891;
    ShirtTemplate.InventoryType = 4;
    Handler.OnPlayerInventoryUpdate.Broadcast();
    TestTrue(TEXT("Matching authoritative appearance reuses the DBC atlas"), Atlas() == BeforeRingReply);

    ShirtTemplate.DisplayId = 3265; // Deliberately differs from Recruit's Shirt in Item.dbc.
    Handler.OnPlayerInventoryUpdate.Broadcast();
    const auto Overridden = AtlasCrc();
    TestTrue(TEXT("A server display change replaces the DBC appearance for the same item entry"),
        Overridden.IsSet() && Overridden.GetValue() != Equipped.GetValue());

    SetVisible(PlayerField::EQUIPMENT_SLOT_CHEST, 90003);
    SetVisible(PlayerField::EQUIPMENT_SLOT_SHIRT, 0);
    Controller->SetupLocalPlayerCharacterModel(Local);
    const auto RemovedWithUnknownChest = AtlasCrc();
    TestTrue(TEXT("A new unresolved visible item does not postpone removal from a different slot"),
        RemovedWithUnknownChest.IsSet() && RemovedWithUnknownChest.GetValue() == Removed.GetValue());

    const auto* Weapon = Controller->WorldHandEquipment.Find(Guid);
    TestTrue(TEXT("The unchanged sword remains attached through the world hand path"),
        Weapon && Weapon->Slots[0].DisplayId == 2380 && Weapon->Slots[0].Component.IsValid());
    return true;
}

#endif
