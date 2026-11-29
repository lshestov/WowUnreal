#include "Misc/AutomationTest.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "StaticMeshResources.h"
#include "Components/StaticMeshComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Materials/MaterialInterface.h"
#include "Materials/Material.h"
#include "Formats/Dbc/DbcStore.h"
#include "Formats/Dbc/ItemDisplayInfoDbc.h"
#include "Coord/WowCoordinate.h"
#include "Mpq/MpqManager.h"
#include "WowAssetCache.h"
#include "WowAnimationController.h"
#include "WowCharacterBuilder.h"
#include "WowCharacterTexture.h"
#include "WowEquipmentManager.h"
#include "WowM2AnimInstance.h"
#include "WowPlayerCharacter.h"
#include "WowSessionState.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/GarbageCollection.h"

#if WITH_DEV_AUTOMATION_TESTS
namespace
{
template<typename T> void EquipAppend(TArray<uint8>& Bytes, const T& Value) { Bytes.Append(reinterpret_cast<const uint8*>(&Value), sizeof(T)); }
TArray<uint8> TextureBytes(UTexture2D* Texture)
{
    TArray<uint8> Bytes;
    if (!Texture || !Texture->GetPlatformData() || Texture->GetPlatformData()->Mips.IsEmpty()) return Bytes;
    auto& Bulk = Texture->GetPlatformData()->Mips[0].BulkData;
    const int64 Size = Bulk.GetBulkDataSize();
    if (Size <= 0 || Size > MAX_int32) return Bytes;
    if (const void* Pixels = Bulk.LockReadOnly()) Bytes.Append(static_cast<const uint8*>(Pixels), int32(Size));
    Bulk.Unlock();
    return Bytes;
}
TArray<UStaticMeshComponent*> EquipmentParts(AActor* Actor)
{
    TArray<UStaticMeshComponent*> Parts;
    Actor->GetComponents(Parts);
    Parts.RemoveAll([](const auto* Part) { return !Part->ComponentHasTag(TEXT("WowEquipment")); });
    return Parts;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowItemDisplayLayout, "WowUnreal.Equipment.WotlkDisplayLayout",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FIdleWowItemDisplayLayout::RunTest(const FString& Parameters)
{
    TArray<uint8> Strings = {0};
    auto String = [&Strings](const ANSICHAR* Text)
    {
        const uint32 Offset = Strings.Num();
        Strings.Append(reinterpret_cast<const uint8*>(Text), FCStringAnsi::Strlen(Text) + 1);
        return Offset;
    };
    TArray<uint32> Row;
    Row.Init(0, 25);
    Row[0] = 7541;
    Row[1] = String("Shoulder_Right.mdx"); Row[2] = String("Shoulder_Left.mdx");
    Row[7] = 3; Row[8] = 4; Row[9] = 5; Row[10] = 0xAABB;
    Row[13] = 99; Row[14] = 101;
    Row[15] = String("ArmWithoutNamingConvention"); Row[22] = String("BootTexture");
    Row[23] = 55; Row[24] = 66;
    TArray<uint8> Bytes;
    for (uint32 Header : {0x43424457u, 1u, 25u, 100u, uint32(Strings.Num())}) EquipAppend(Bytes, Header);
    for (uint32 Value : Row) EquipAppend(Bytes, Value);
    Bytes.Append(Strings);
    FDbcParser Parser;
    TestTrue(TEXT("25-column WotLK record"), Parser.Parse(Bytes));
    FItemDisplayInfoDbc Table;
    TestTrue(TEXT("Display table loads"), Table.Load(Parser));
    const auto* Item = Table.GetById(7541);
    if (!TestNotNull(TEXT("Item display lookup"), Item)) return false;
    TestEqual(TEXT("Exactly three geoset columns before flags"), Item->GeosetGroups[2], 5u);
    TestEqual(TEXT("Flags do not become a fake fourth geoset"), Item->Flags, 0xAABBu);
    TestEqual(TEXT("Helmet visibility column"), Item->HelmetGeosetVis[1], 101u);
    TestEqual(TEXT("First clothing column is 15"), Item->TextureOverlays[0], FString(TEXT("ArmWithoutNamingConvention")));
    TestEqual(TEXT("Last clothing column is 22"), Item->TextureOverlays[7], FString(TEXT("BootTexture")));
    TestEqual(TEXT("Item visual column"), Item->ItemVisual, 55u);
    TestEqual(TEXT("Particle color column"), Item->ParticleColorID, 66u);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowEquipmentModels, "WowUnreal.Equipment.MpqModelsAndTransfer",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FIdleWowEquipmentModels::RunTest(const FString& Parameters)
{
    FString DataPath;
    if (!FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath)) { AddError(TEXT("Supply -wowdata=<existing client Data>")); return false; }
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Existing MPQs open"), Mpq.Initialize(DataPath))) return false;
    auto& Dbc = FDbcStore::Get(); Dbc.LoadAll(Mpq); Dbc.LoadDeferred(Mpq);
    const auto& ItemData = Dbc.ItemUi();
    const uint32 Scourgebane = 3093u << 16;
    TestEqual(TEXT("Scourgebane visible on a weapon with a nonvisual permanent enchant"), ItemData.ResolveWeaponVisual(0,Scourgebane|250u),104u);
    TestEqual(TEXT("Crusader occupies the visual before a temporary enchant"), ItemData.ResolveWeaponVisual(0,Scourgebane|1900u),103u);
    TestEqual(TEXT("The display's intrinsic visual takes precedence"), ItemData.ResolveWeaponVisual(2,Scourgebane|1900u),2u);
    TestEqual(TEXT("Dense sharpening has no authored glow"), ItemData.ResolveWeaponVisual(0,1643u << 16),0u);
    const auto* Glow = ItemData.WeaponVisual(104);
    if (!TestTrue(TEXT("All five Scourgebane attachments resolve the MPQ's white glow"),
        Glow && Glow->Num()==5 && !Glow->ContainsByPredicate([](const FString& Path) { return !Path.EndsWith(TEXT("WhiteGlow_High.m2")); }))) return false;
    FWowAssetCache Cache;
    UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    FWowCharacterTexture::FCustomization Custom;
    TStrongObjectPtr<UTexture2D> Bare(FWowCharacterTexture::BuildCompositeTexture(&Mpq, &Cache, Custom));
    const auto Before = TextureBytes(Bare.Get());
    TestFalse(TEXT("Skin atlas has CPU pixels"), Before.IsEmpty());
    if (!Mpq.FileExists(TEXT("DBFilesClient\\CharComponentTextureLayouts.dbc")))
        TestTrue(TEXT("The original client without optional layout DBCs produces the complete 512x512 WotLK atlas"), Bare.IsValid() && Bare->GetSizeX()==512 && Bare->GetSizeY()==512);
    auto* Player = World->SpawnActor<AWowPlayerCharacter>();
    TArray<FWowCharacterEquipment> Items;
    for (const auto& Fixture : {FIntVector(9891, 4, 3), FIntVector(9892, 7, 6), FIntVector(10141, 8, 7), FIntVector(2380, 17, 15)})
    {
        FWowCharacterEquipment Item; Item.DisplayId = Fixture.X; Item.InventoryType = Fixture.Y; Item.Slot = Fixture.Z;
        Items.Add(Item);
    }
    Player->SetCharacterModelWithEquipment(World, &Mpq, &Cache, 1, 0, 0, 0, 0, 0, 0, &Items);
    UTexture* Clothed = nullptr;
    Player->GetMesh()->GetMaterial(0)->GetTextureParameterValue(FMaterialParameterInfo(TEXT("BaseTexture")), Clothed);
    const auto After = TextureBytes(Cast<UTexture2D>(Clothed));
    TestTrue(TEXT("Clothed atlas preserves its dimensions"), !Before.IsEmpty() && Before.Num() == After.Num());
    int32 Changed = 0;
    for (int32 Byte = 0; Byte < FMath::Min(Before.Num(), After.Num()); ++Byte) if (Before[Byte] != After[Byte]) ++Changed;
    TestTrue(TEXT("Actual starter shirt, pants and boots change the skin atlas"), Changed > 1000);
    TestTrue(TEXT("Cached base skin is immutable"), TextureBytes(Bare.Get()) == Before);
    TestEqual(TEXT("Player retains weapon after temporary model is destroyed"), EquipmentParts(Player).Num(), 1);

    using Attachment = FWowEquipmentManager::EAttachmentPoint;
    const auto* Greatsword = Dbc.ItemUi().ItemModel(49778);
    const auto PlayerModel = Player->AnimationController->GetRuntimeModel();
    if (TestNotNull(TEXT("Starter sword is present in Item.dbc"), Greatsword)
        && TestTrue(TEXT("Player has a runtime model"), PlayerModel.IsValid()))
    {
        FWowEquipmentManager::ClearEquipment(Player->GetMesh());
        FWowEquipmentManager::FWorldHandSlot MainHand;
        const auto Update = [&](uint8 State)
        {
            FWowEquipmentManager::UpdateWorldHandSlot(&Mpq, &Cache, Player->GetMesh(), *PlayerModel, MainHand,
                Greatsword->DisplayId, FWowEquipmentManager::GetWorldHandAttachment(0, Greatsword->InventoryType, Greatsword->Sheath, State));
        };
        Update(0);
        auto* Sword = MainHand.Component.Get();
        if (TestNotNull(TEXT("Starter greatsword attaches when sheathed"), Sword))
        {
            TestEqual(TEXT("Starter greatsword follows its back sheath bone"), Sword->GetAttachSocketName(),
                FWowEquipmentManager::GetAttachmentBoneName(*PlayerModel, Attachment::MainHandSheath));
            Update(1);
            TestEqual(TEXT("Drawing preserves the same sword component"), MainHand.Component.Get(), Sword);
            TestEqual(TEXT("The drawn sword follows the right palm"), Sword->GetAttachSocketName(),
                FWowEquipmentManager::GetAttachmentBoneName(*PlayerModel, Attachment::RightHand));
            Update(0);
            Update(0);
            TestEqual(TEXT("Repeated sheath updates retain just one sword"), EquipmentParts(Player).Num(), 1);
        }
    }

    if (PlayerModel && TestNotNull(TEXT("Player samples an animated M2 pose"),Player->AnimationController->GetRuntimeInstance()))
    {
        FWowEquipmentManager::ClearEquipment(Player->GetMesh());
        auto* Runtime=Player->AnimationController->GetRuntimeInstance();
        const auto* Stand=PlayerModel->AnimationTracks.FindByPredicate([](const FM2AnimationData& Clip)
        {
            return Clip.AnimationId==0 && Clip.SubAnimationId==0;
        });
        FWowEquipmentManager::FWorldHandSlot Daggers[2];
        const uint32 DaggerIds[]={2632,2207};
        for (uint8 Slot=0;Slot<2;++Slot)
        {
            const auto* Item=Dbc.ItemUi().ItemModel(DaggerIds[Slot]);
            if (!TestNotNull(TEXT("Actual dagger is present in Item.dbc"),Item)) continue;
            const auto Point=FWowEquipmentManager::GetWorldHandAttachment(Slot,Item->InventoryType,Item->Sheath,0);
            const auto* Socket=PlayerModel->Attachments.FindByPredicate([Point](const FM2Attachment& A)
            {
                return A.Id==static_cast<uint32>(Point);
            });
            if (!TestNotNull(TEXT("Dagger's authored hip socket is present"),Socket) ||
                !TestTrue(TEXT("Stand carries an authored hip rotation"),Stand && Stand->BoneTracks.IsValidIndex(Socket->Bone) &&
                    !Stand->BoneTracks[Socket->Bone].RotValues.IsEmpty())) continue;
            const auto& StandTrack=Stand->BoneTracks[Socket->Bone];
            TestTrue(TEXT("Human hip socket rotation belongs to a global sequence"),StandTrack.RotationGlobal>=0);
            const FQuat Authored=FWowCoordinate::ModelRotationToUE(StandTrack.RotValues[0]);
            const FName Bone=FWowEquipmentManager::GetAttachmentBoneName(*PlayerModel,Point);
            const int32 MeshBone=Player->GetMesh()->GetBoneIndex(Bone);
            FWowEquipmentManager::UpdateWorldHandSlot(&Mpq,&Cache,Player->GetMesh(),*PlayerModel,Daggers[Slot],Item->DisplayId,Point);
            const auto* Component=Daggers[Slot].Component.Get();
            if (!TestNotNull(TEXT("Dagger attaches to the sheathed character"),Component)) continue;
            for (const int32 AnimationId : {0,4,5,0})
            {
                if(!TestTrue(TEXT("Authored Stand/Walk/Run sequence plays"),Runtime->PlayM2Animation(AnimationId,true))) continue;
                Runtime->NativeUpdateAnimation(.2f);
                TArray<FTransform> Pose;
                Runtime->SampleLocalPose(Pose);
                TestTrue(TEXT("Moving and stopping preserve the authored hip rotation"),
                    Pose.IsValidIndex(MeshBone) && Pose[MeshBone].GetRotation().Equals(Authored,.001));
                TestEqual(TEXT("Each dagger retains its authored socket"),Component->GetAttachSocketName(),Bone);
            }
        }
        FWowEquipmentManager::ClearEquipment(Player->GetMesh());
    }

    FString ModelPath, TexturePath;
    TestTrue(TEXT("Human male guard helmet resolves"), FWowEquipmentManager::ResolveEquipmentPaths(&Mpq, 14964, Attachment::Helmet, ModelPath, &TexturePath, 1, 0));
    TestTrue(TEXT("The human model and shared Stormwind texture come from the head directory"),
        ModelPath.EndsWith(TEXT("Head\\Helm_Plate_B_01Stormwind_HuM.m2")) && TexturePath.EndsWith(TEXT("Head\\Helm_Plate_B_01Stormwind.blp")));
    TestTrue(TEXT("Dwarf female uses her own geometry for the same display"), FWowEquipmentManager::ResolveEquipmentPaths(&Mpq, 14964, Attachment::Helmet, ModelPath, nullptr, 3, 1)
        && ModelPath.EndsWith(TEXT("_DwF.m2")));
    FWowCharacterTexture::FBodyEquipment Helmet;
    Helmet.HelmetDisplayId = 14964;
    Custom.RaceId = 1;
    Custom.Gender = 0;
    Custom.FacialHairStyle = 6;
    const auto Visible = FWowCharacterBuilder::ComputeGeosetWithEquipment(Custom, Helmet);
    for (uint16 Group : {0, 1, 2, 3, 7})
        TestEqual(TEXT("Full guard helmet uses the concealed human hair, facial hair and ear variants"), Visible.FindRef(Group), uint16(1));
    TestEqual(TEXT("Removing the helmet restores the human ears"), FWowCharacterBuilder::ComputeDefaultGeosets(Custom).FindRef(7), uint16(2));

    AActor* Npc = FWowCharacterBuilder::SpawnCreatureByDisplayId(World, &Mpq, &Cache, 2072, FVector(100, 200, 300));
    if (!TestNotNull(TEXT("Deputy Willem actual display model"), Npc)) { World->DestroyWorld(false); GEngine->DestroyWorldContext(World); return false; }
    auto Parts = EquipmentParts(Npc);
    TestEqual(TEXT("Both pauldrons and the helmet spawn for Deputy Willem"), Parts.Num(), 3);
    const auto* Animation = FWowCharacterBuilder::GetAnimationController(Npc);
    const auto* Model = Animation ? Animation->GetRuntimeModel().Get() : nullptr;
    if (const auto* Mace = Dbc.ItemUi().ItemModel(3361); TestNotNull(TEXT("NPC mace is present in Item.dbc"), Mace) && Model)
    {
        FWowEquipmentManager::FWorldHandSlot VirtualMainHand;
        auto* NpcMesh = Npc->FindComponentByClass<USkeletalMeshComponent>();
        const auto Sheath = FWowEquipmentManager::GetWorldHandAttachment(0, Mace->InventoryType, Mace->Sheath, 0);
        FWowEquipmentManager::UpdateWorldHandSlot(&Mpq, &Cache, NpcMesh, *Model, VirtualMainHand, Mace->DisplayId, Sheath);
        TestTrue(TEXT("NPC virtual mace has a rendered equipment component"), VirtualMainHand.Component.IsValid());
        TestEqual(TEXT("A virtual weapon coexists with the NPC armor"), EquipmentParts(Npc).Num(), 4);
        FWowEquipmentManager::UpdateWorldHandSlot(&Mpq, &Cache, NpcMesh, *Model, VirtualMainHand, 0, Attachment::None);
        TestEqual(TEXT("Removing virtual equipment preserves the helmet and pauldrons"), EquipmentParts(Npc).Num(), 3);
    }
    const FName HeadBone = Model ? FWowEquipmentManager::GetAttachmentBoneName(*Model, Attachment::Helmet) : NAME_None;
    const UTexture2D* HelmetTexture = Cache.FindTexture(TexturePath);
    bool bHasStormwindHelmet = false;
    TSet<FName> Sockets;
    for (auto* Part : Parts)
    {
        Sockets.Add(Part->GetAttachSocketName());
        const UStaticMesh* Mesh = Part->GetStaticMesh();
        const auto* Render = Mesh ? Mesh->GetRenderData() : nullptr;
        if (!TestNotNull(TEXT("Equipment has actual render buffers"), Render)) continue;
        TestEqual(TEXT("Explicit cooked section slot"), Render->LODResources[0].Sections[0].MaterialIndex, 0);
        TestFalse(TEXT("Named material binding survives Game build"), Mesh->GetStaticMaterials()[0].MaterialSlotName.IsNone());
        TestEqual(TEXT("Equipment uses a cookable material"), Part->GetMaterial(0)->GetBaseMaterial()->GetPathName(), FString(TEXT("/Game/Materials/M_WowCharacter.M_WowCharacter")));
        UTexture* Texture = nullptr;
        TestTrue(TEXT("Equipment has its actual BLP texture"), Part->GetMaterial(0)->GetTextureParameterValue(FMaterialParameterInfo(TEXT("BaseTexture")), Texture) && Texture);
        if (!HeadBone.IsNone() && Part->GetAttachSocketName() == HeadBone && HelmetTexture && Texture == HelmetTexture)
            bHasStormwindHelmet = true;
    }
    TestTrue(TEXT("Deputy Willem wears the textured Stormwind helmet at attachment 11"), bHasStormwindHelmet);
    TestEqual(TEXT("Head and shoulders follow three different bones"), Sockets.Num(), 3);
    auto* NpcMesh = Npc->FindComponentByClass<USkeletalMeshComponent>();
    FWowEquipmentManager::CopyEquipment(NpcMesh, Player->GetMesh());
    FWowEquipmentManager::CopyEquipment(NpcMesh, Player->GetMesh());
    TestEqual(TEXT("Repeated transfer replaces equipment without duplication"), EquipmentParts(Player).Num(), 3);
    Npc->Destroy();
    CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
    TestEqual(TEXT("Transferred equipment survives source actor destruction and GC"), EquipmentParts(Player).Num(), 3);
    for (auto* Part : EquipmentParts(Player))
        TestTrue(TEXT("Transferred part remains registered on the player mesh"), Part->IsRegistered() && Part->GetAttachParent() == Player->GetMesh() && IsValid(Part->GetStaticMesh()) && IsValid(Part->GetMaterial(0)));
    FWowEquipmentManager::ClearEquipment(Player->GetMesh());
    TestEqual(TEXT("Rebuilding a naked model can clear prior equipment"), EquipmentParts(Player).Num(), 0);
    World->DestroyWorld(false); GEngine->DestroyWorldContext(World);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowWorldHandAttachmentRules, "WowUnreal.Equipment.WorldHandAttachmentRules",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FIdleWowWorldHandAttachmentRules::RunTest(const FString& Parameters)
{
    const auto Check = [this](const TCHAR* What, uint8 Slot, uint32 InventoryType, uint32 Sheath, uint8 State, uint32 Expected)
    {
        TestEqual(What, static_cast<uint32>(FWowEquipmentManager::GetWorldHandAttachment(Slot, InventoryType, Sheath, State)), Expected);
    };
    Check(TEXT("Main hand draws to the right palm"), 0, 17, 1, 1, 1);
    Check(TEXT("Off-hand weapon draws to the left palm"), 1, 22, 2, 1, 2);
    Check(TEXT("A drawn shield uses the left wrist"), 1, 14, 4, 1, 0);
    Check(TEXT("The right and left primary sheaths use separate links"), 0, 17, 1, 0, 26);
    Check(TEXT("The off-hand primary sheath has its own link"), 1, 22, 1, 0, 27);
    Check(TEXT("A sheathed shield uses the shield link"), 1, 14, 4, 0, 28);
    Check(TEXT("Back sheath right"), 0, 17, 2, 0, 30);
    Check(TEXT("Back sheath left"), 1, 22, 2, 0, 31);
    Check(TEXT("Hip sheath right"), 0, 13, 3, 0, 32);
    Check(TEXT("Hip sheath left"), 1, 22, 3, 0, 33);
    Check(TEXT("Items without a sheath are hidden when their hand is idle"), 1, 23, 0, 0, MAX_uint32);
    Check(TEXT("A bow is hidden in melee mode"), 2, 15, 0, 1, MAX_uint32);
    Check(TEXT("A bow uses the left palm in ranged mode"), 2, 15, 0, 2, 2);
    Check(TEXT("An equipped melee weapon is sheathed in ranged mode"), 0, 13, 3, 2, 32);
    return true;
}
#endif
