#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Components/SkeletalMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/Texture.h"
#include "Engine/World.h"
#include "Formats/Dbc/DbcStore.h"
#include "Materials/MaterialInterface.h"
#include "Misc/ScopeExit.h"
#include "Mpq/MpqManager.h"
#include "WowAssetCache.h"
#include "WowConnectionManager.h"
#include "WowGameplayController.h"
#include "WowOpcodes.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowRemotePlayerAppearanceTest, "WowUnreal.PlayerDisplay.RemoteAppearance",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowRemotePlayerAppearanceTest::RunTest(const FString&)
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
    Controller->CachedMpq = &Mpq;
    Controller->CachedAssetCache = &Cache;
    Controller->ConnectionManager = NewObject<UWowConnectionManager>(Controller);
    auto& Handler = Controller->ConnectionManager->PacketHandler;
    Handler.OnItemTemplateReceived.AddUObject(Controller, &AWowGameplayController::OnRemotePlayerItemTemplate);
    auto& Entities = Handler.EntityManager;
    Entities.LocalPlayerGuid = 1;
    constexpr uint64 Guid = 2;
    constexpr uint32 OldShirt = 90001, NewShirt = 90002, Pants = 90003, Greatsword = 49778;
    constexpr uint32 StockShirt = 38;
    auto& Peer = Entities.PromoteToTyped(Guid, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Peer.SetField(UnitField::BYTES_0, 0x0101); // Human male warrior.
    Peer.SetField(PlayerField::BYTES, 1); // Skin color 1, all other customization bytes zero.
    const auto SetVisible = [&](uint8 Slot, uint32 Entry)
    {
        Peer.SetField(PlayerField::VISIBLE_ITEM_BASE + Slot * 2, Entry);
        Controller->ObserveRemotePlayerAppearance(Peer);
    };
    const auto Actor = [&]() -> AActor* { return Controller->SpawnedEntityActors.FindRef(Guid); };
    const auto Reply = [&](uint32 Entry, uint32 Display, uint32 InventoryType)
    {
        TArray<uint8> Query;
        const auto Write = [&](uint32 Value) { Query.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value)); };
        Write(Entry);
        Query.AddZeroed(12);
        Query.Append({'T', 0, 0, 0, 0}); // Name and three alternate names.
        Write(Display);
        Query.AddZeroed(5 * sizeof(uint32));
        Write(InventoryType);
        Query.AddZeroed(88 - 7 * sizeof(uint32) + 196 + 1 + 116);
        Handler.HandlePacket(WowOpcode::SMSG_ITEM_QUERY_SINGLE_RESPONSE, Query);
    };
    const auto UsesAtlas = [](AActor* Model, const FString& Name)
    {
        const auto* Mesh = FindObjectFast<USkeletalMeshComponent>(Model, TEXT("CharacterMesh"));
        if (!Mesh) return false;
        for (const auto* Material : Mesh->GetMaterials())
        {
            UTexture* Texture = nullptr;
            if (Material && Material->GetTextureParameterValue(FMaterialParameterInfo(TEXT("BaseTexture")), Texture) &&
                Texture && Texture->GetName().Contains(Name)) return true;
        }
        return false;
    };

    SetVisible(PlayerField::EQUIPMENT_SLOT_SHIRT, OldShirt);
    SetVisible(PlayerField::EQUIPMENT_SLOT_LEGS, Pants);
    SetVisible(PlayerField::EQUIPMENT_SLOT_MAINHAND, Greatsword);
    Controller->UpdateRemotePlayerModels();
    auto* Initial = Actor();
    if (!TestNotNull(TEXT("The player is visible while item metadata is outstanding"), Initial)) return false;
    TestTrue(TEXT("The initial mesh uses the server-selected skin atlas"), UsesAtlas(Initial, TEXT("CharTex_1_0_1_")));
    const FVector Position(100.0, 200.0, 300.0);
    Initial->SetActorLocation(Position);

    SetVisible(PlayerField::EQUIPMENT_SLOT_SHIRT, NewShirt);
    Controller->UpdateRemotePlayerModels();
    Reply(OldShirt, 9891, 4);
    TestTrue(TEXT("An obsolete shirt response has no waiter"), Controller->DirtyRemotePlayerModels.IsEmpty());
    Reply(NewShirt, 3265, 4);
    TestTrue(TEXT("The current shirt response wakes the stationary player"), Controller->DirtyRemotePlayerModels.Contains(Guid));
    Controller->UpdateRemotePlayerModels();
    TestTrue(TEXT("An incomplete outfit leaves the current image intact"), Actor() == Initial);
    Reply(Pants, 9892, 7);
    Controller->UpdateRemotePlayerModels();
    auto* Equipped = Actor();
    if (!TestTrue(TEXT("The final template applies the current outfit"), IsValid(Equipped) && Equipped != Initial)) return false;
    TestFalse(TEXT("Equipment bakes a distinct atlas for this body"), UsesAtlas(Equipped, TEXT("CharTex_1_0_1_")));
    TestEqual(TEXT("An equipment update preserves the interpolated position"), Equipped->GetActorLocation(), Position);

    Peer.SetField(UnitField::HEALTH, 100);
    Controller->ObserveRemotePlayerAppearance(Peer);
    Controller->UpdateRemotePlayerModels();
    TestTrue(TEXT("An unrelated update reuses the equipped actor"), Actor() == Equipped);

    const auto HasSword = [&]()
    {
        const auto* Hand = Controller->WorldHandEquipment.Find(Guid);
        return Hand && Hand->Slots[0].DisplayId == 2380 && Hand->Slots[0].Component.IsValid();
    };
    TestTrue(TEXT("The equipped body still carries the sword via the world hand path"), HasSword());
    SetVisible(PlayerField::EQUIPMENT_SLOT_SHIRT, 0);
    SetVisible(PlayerField::EQUIPMENT_SLOT_LEGS, 0);
    Controller->UpdateRemotePlayerModels();
    if (!TestTrue(TEXT("Removing clothing restores the unmodified skin atlas"),
        Actor() != Equipped && UsesAtlas(Actor(), TEXT("CharTex_1_0_1_")))) return false;
    TestTrue(TEXT("The sword remains attached after removing clothing"), HasSword());

    SetVisible(PlayerField::EQUIPMENT_SLOT_SHIRT, OldShirt);
    Controller->UpdateRemotePlayerModels();
    TestFalse(TEXT("Equipping a cached item builds the outfit without a new response"), UsesAtlas(Actor(), TEXT("CharTex_1_0_1_")));

    SetVisible(PlayerField::EQUIPMENT_SLOT_SHIRT, StockShirt);
    Controller->UpdateRemotePlayerModels();
    auto* StockOutfit = Actor();
    TestTrue(TEXT("A stock shirt is shown from Item.dbc while the server template is absent"),
        IsValid(StockOutfit) && !Handler.ItemTemplates.Contains(StockShirt) &&
        Controller->RemotePlayerModels.FindChecked(Guid).RenderedBody[2].DisplayId == 9891);
    Reply(StockShirt, 9891, 4);
    Controller->UpdateRemotePlayerModels();
    TestTrue(TEXT("Identical server visuals reuse the stock outfit"), Actor() == StockOutfit);

    constexpr uint32 ChangedTemplateShirt = 45;
    SetVisible(PlayerField::EQUIPMENT_SLOT_SHIRT, ChangedTemplateShirt);
    Controller->UpdateRemotePlayerModels();
    auto* BeforeOverride = Actor();
    Reply(ChangedTemplateShirt, 9891, 4);
    Controller->UpdateRemotePlayerModels();
    TestTrue(TEXT("An authoritative visual override replaces the DBC outfit"),
        Actor() != BeforeOverride && Controller->RemotePlayerModels.FindChecked(Guid).RenderedBody[2].DisplayId == 9891);

    const auto Field = [](uint8 Slot) { return PlayerField::VISIBLE_ITEM_BASE + Slot * 2; };
    Peer.SetField(Field(PlayerField::EQUIPMENT_SLOT_HEAD), 90005);
    Peer.SetField(Field(PlayerField::EQUIPMENT_SLOT_BACK), 90006);
    const auto Unhidden = FWowRemotePlayerAppearance::Read(Peer);
    Peer.SetField(PlayerField::FLAGS, 0x400 | 0x800);
    const auto Hidden = FWowRemotePlayerAppearance::Read(Peer);
    TestTrue(TEXT("Hide Helm and Hide Cloak clear only the corresponding visible entries"),
        Unhidden.BodyEntries[0] == 90005 && Unhidden.BodyEntries[9] == 90006 &&
        !Hidden.BodyEntries[0] && !Hidden.BodyEntries[9]);

    constexpr uint32 DepartingShirt = 90004;
    SetVisible(PlayerField::EQUIPMENT_SLOT_SHIRT, DepartingShirt);
    Controller->UpdateRemotePlayerModels();
    Controller->OnEntityDestroyed(Guid);
    Entities.Remove(Guid);
    Reply(DepartingShirt, 9891, 4);
    TestTrue(TEXT("A reply after leaving view cannot revive the player's pending model"),
        Controller->DirtyRemotePlayerModels.IsEmpty() && !Controller->RemotePlayerModels.Contains(Guid) && !Actor());
    return true;
}

#endif
