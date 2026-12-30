#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Camera/CameraTypes.h"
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
#include "WowOpcodes.h"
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
    Controller->SetAsLocalPlayerController();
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
    const auto FindAtlas = [](USkeletalMeshComponent* Mesh) -> UTexture2D*
    {
        if (!Mesh) return nullptr;
        for (const auto* Material : Mesh->GetMaterials())
        {
            UTexture* Texture = nullptr;
            if (!Material || !Material->GetTextureParameterValue(FMaterialParameterInfo(TEXT("BaseTexture")), Texture))
                continue;
            auto* Candidate = Cast<UTexture2D>(Texture);
            if (Candidate && Candidate->GetSizeX() == 512 && Candidate->GetSizeY() == 512) return Candidate;
        }
        return nullptr;
    };
    const auto Atlas = [&]() { return FindAtlas(Player->GetMesh()); };
    const auto UsesAtlas = [](const UTexture2D* Texture, const TCHAR* Name)
    {
        return Texture && Texture->GetName().Contains(Name);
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

    // A nondefault character enumeration deliberately disagrees with the world create.
    FWowCharacterInfo Character;
    Character.Guid = Guid;
    Character.Race = 1;
    Character.Skin = Character.HairStyle = Character.HairColor = Character.FacialHair = 1;
    Controller->ConnectionManager->CachedCharacters.Add(Character);
    Controller->SetupLocalPlayerCharacterModel(Local);
    if (!TestTrue(TEXT("The pre-create character can use the enumeration snapshot"),
        UsesAtlas(Atlas(), TEXT("CharTex_1_0_1_0_1_1_1")))) return false;

    Entities.OnEntityCreated.AddUObject(Controller, &AWowGameplayController::OnEntityCreated);
    Entities.OnEntityUpdated.AddUObject(Controller, &AWowGameplayController::OnEntityUpdated);
    int32 InventoryUpdates = 0;
    Handler.OnPlayerInventoryUpdate.AddLambda([&InventoryUpdates] { ++InventoryUpdates; });
    const auto UpdatePlayer = [&](uint8 Id, bool bCreate, TArray<TPair<uint16, uint32>> Fields)
    {
        TArray<uint8> Packet;
        const auto Write = [&](auto Value) { Packet.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value)); };
        Write(uint32(1));
        Packet.Append({bCreate ? UpdateType::CREATE_OBJECT : UpdateType::VALUES, 1, Id});
        if (bCreate)
        {
            Write(uint8(4)); // TYPEID_PLAYER
            Write(uint16(UpdateFlag::LIVING));
            FWowMovementInfo Move;
            const TArray<uint8> Movement = UWowConnectionManager::BuildMovementPacket(Id, Move, 1000);
            Packet.Append(Movement.GetData() + 2, Movement.Num() - 2); // Packed low-byte GUID is already present.
            for (int32 Speed = 0; Speed < 9; ++Speed) Write(7.f);
        }
        Fields.Sort([](const auto& Left, const auto& Right) { return Left.Key < Right.Key; });
        TArray<uint32> Mask;
        Mask.SetNumZeroed(Fields.Last().Key / 32 + 1);
        for (const auto& Field : Fields) Mask[Field.Key / 32] |= 1u << (Field.Key % 32);
        Write(uint8(Mask.Num()));
        for (const uint32 Bits : Mask) Write(Bits);
        for (const auto& Field : Fields) Write(Field.Value);
        Handler.HandlePacket(WowOpcode::SMSG_UPDATE_OBJECT, Packet);
    };
    constexpr uint8 PeerGuid = 2;
    constexpr uint32 PlayerType = WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER;
    const TArray<TPair<uint16, uint32>> CreateFields{
        {ObjectField::TYPE, PlayerType}, {UnitField::HEALTH, 100}, {UnitField::BYTES_0, 0x0101}};
    const auto PeerAtlas = [&]() -> UTexture2D*
    {
        auto* Actor = Controller->SpawnedEntityActors.FindRef(PeerGuid).Get();
        return IsValid(Actor) ? FindAtlas(FindObjectFast<USkeletalMeshComponent>(Actor, TEXT("CharacterMesh"))) : nullptr;
    };
    UpdatePlayer(Guid, true, CreateFields);
    UpdatePlayer(PeerGuid, true, CreateFields);
    Controller->UpdateRemotePlayerModels();
    if (!TestTrue(TEXT("A default world create supersedes a nondefault enumeration in both rendered views"),
        UsesAtlas(Atlas(), TEXT("CharTex_1_0_0_0_0_0_0")) && UsesAtlas(PeerAtlas(), TEXT("CharTex_1_0_0_0_0_0_0")))) return false;
    const auto BeforeCustomization = AtlasCrc();
    const int32 InventoryBefore = InventoryUpdates;
    for (const uint8 Id : {uint8(Guid), PeerGuid})
    {
        UpdatePlayer(Id, false, {{PlayerField::BYTES, 0x02010001u}}); // Skin 1, face 0, style 1, color 2.
        UpdatePlayer(Id, false, {{PlayerField::BYTES_2, 1u}}); // Facial style only.
    }
    Controller->UpdateRemotePlayerModels();
    const auto AfterCustomization = AtlasCrc();
    if (!TestTrue(TEXT("Appearance-only values packets refresh the real body atlas in both views without inventory events"),
        UsesAtlas(Atlas(), TEXT("CharTex_1_0_1_0_1_2_1")) && UsesAtlas(PeerAtlas(), TEXT("CharTex_1_0_1_0_1_2_1")) &&
        BeforeCustomization.IsSet() && AfterCustomization.IsSet() && BeforeCustomization != AfterCustomization &&
        InventoryUpdates == InventoryBefore)) return false;

    const auto* LocalBeforeBank = Atlas();
    const auto* PeerBeforeBank = PeerAtlas();
    UpdatePlayer(Guid, false, {{PlayerField::BYTES_2, 0x01010001u}});
    UpdatePlayer(PeerGuid, false, {{PlayerField::BYTES_2, 0x01010001u}});
    Controller->UpdateRemotePlayerModels();
    TestTrue(TEXT("Only the local bank byte triggers inventory refresh and neither atlas changes"),
        InventoryUpdates == InventoryBefore + 1 && Local.GetFieldByte(PlayerField::BYTES_2, 2) == 1 &&
        Atlas() == LocalBeforeBank && PeerAtlas() == PeerBeforeBank);
    UpdatePlayer(Guid, false, {{PlayerField::BYTES, 0u}, {PlayerField::BYTES_2, 0u}});
    UpdatePlayer(PeerGuid, true, CreateFields); // A later create with omitted fields clears stale hair on the same GUID.
    Controller->UpdateRemotePlayerModels();
    TestTrue(TEXT("Explicit zero values and a later default create both restore the original model texture"),
        UsesAtlas(Atlas(), TEXT("CharTex_1_0_0_0_0_0_0")) && AtlasCrc() == BeforeCustomization &&
        UsesAtlas(PeerAtlas(), TEXT("CharTex_1_0_0_0_0_0_0")));

    Controller->ConnectionManager->SetState(EWowSessionState::WorldInGame);
    Local.SetField(UnitField::BYTES_1, WowStandState::SIT_HIGH);
    const auto AuthoritativeAppearance = Controller->LocalPlayerAppearance;
    const auto Enumeration = Controller->ConnectionManager->CachedCharacters[0];
    FMinimalViewInfo NormalView;
    Player->CalcCamera(.016f, NormalView);
    auto& Barber = Handler.Barber;
    Barber.Open = true;
    Barber.DisplayId = Local.GetDisplayId();
    Barber.PlayerGuid = Guid;
    Barber.Selection.Current.Hair = 1;
    ++Barber.Revision;
    Controller->UpdateBarberPresentation();
    // An equipment overlay (here the barber bib) is a new transient composite, not the named skin atlas.
    const auto PreviewAtlas = AtlasCrc();
    const auto& Rendered = Controller->BarberPreviewAppearance;
    TestTrue(TEXT("The barber preview displays the selected hair only on the owner's model"),
        PreviewAtlas.IsSet() && PreviewAtlas != BeforeCustomization && Rendered.IsValidIndex(5) && Rendered[5] == 1 &&
        UsesAtlas(PeerAtlas(), TEXT("CharTex_1_0_0_0_0_0_0")) &&
        Local.GetField(PlayerField::BYTES) == 0 && Local.GetField(PlayerField::BYTES_2) == 0 &&
        Controller->LocalPlayerAppearance == AuthoritativeAppearance &&
        Controller->ConnectionManager->CachedCharacters[0].HairStyle == Enumeration.HairStyle);
    FMinimalViewInfo ChairView;
    Player->CalcCamera(.016f, ChairView);
    TestTrue(TEXT("The barber view frames the front of the player at close range"),
        FVector::DotProduct(ChairView.Location - Player->GetActorLocation(), Player->GetActorForwardVector()) > 0.0 &&
        !ChairView.Location.Equals(NormalView.Location));

    Barber.Selection.Current = Barber.Selection.Original;
    ++Barber.Revision;
    Controller->UpdateBarberPresentation();
    TestTrue(TEXT("Reset restores the original style with the close-up still active"),
        AtlasCrc().IsSet() && AtlasCrc() != BeforeCustomization && Rendered.IsValidIndex(5) && Rendered[5] == 0 &&
        Controller->BarberCameraPawn.Get() == Player);

    Barber.Selection.Current.Hair = 1;
    ++Barber.Revision;
    Controller->UpdateBarberPresentation();
    Local.SetField(UnitField::BYTES_1, WowStandState::STAND);
    Handler.CloseBarberShop();
    Controller->UpdateBarberPresentation();
    FMinimalViewInfo RestoredView;
    Player->CalcCamera(.016f, RestoredView);
    TestTrue(TEXT("Closing restores the exact field-based material and normal camera"),
        AtlasCrc() == BeforeCustomization && Controller->BarberPreviewAppearance.IsEmpty() &&
        RestoredView.Location.Equals(NormalView.Location) && RestoredView.Rotation.Equals(NormalView.Rotation));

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
