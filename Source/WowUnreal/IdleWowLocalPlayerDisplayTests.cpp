#include "Misc/AutomationTest.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/Texture.h"
#include "Engine/World.h"
#include "Formats/Dbc/DbcStore.h"
#include "Materials/MaterialInterface.h"
#include "Mpq/MpqManager.h"
#include "WowAnimationController.h"
#include "WowAssetCache.h"
#include "WowLocalPlayerModel.h"
#include "WowPlayerCharacter.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowLocalPlayerDisplayFields, "WowUnreal.PlayerDisplay.Fields",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowLocalPlayerDisplayFields::RunTest(const FString&)
{
    FWowPlayerEntity Player;
    Player.SetField(UnitField::DISPLAYID, 49);
    TestEqual(TEXT("Display without native id waits for identity"), WowLocalPlayerModel::DisplayOverride(Player), 0u);
    Player.SetField(UnitField::NATIVEDISPLAYID, 49);
    Player.SetField(PlayerField::BYTES_3, 0x6800); // Other bytes are unrelated.
    Player.SetField(UnitField::BYTES_0, (1 << 8) | 1);
    TestEqual(TEXT("Native Human Male has no display override"), WowLocalPlayerModel::DisplayOverride(Player), 0u);

    Player.SetField(UnitField::DISPLAYID, 13730);
    Player.SetField(UnitField::BYTES_0, (2 << 16) | (1 << 8) | 1);
    TestEqual(TEXT("Snowman comes from the active display"), WowLocalPlayerModel::DisplayOverride(Player), 13730u);
    TestEqual(TEXT("Snowman display sex does not replace player identity"), WowLocalPlayerModel::NativeGender(Player, {}), uint8(0));

    Player.SetField(PlayerField::BYTES_3, 0x6801);
    TestEqual(TEXT("Native Female while an ungendered model is active"), WowLocalPlayerModel::NativeGender(Player, TOptional<uint8>(0)), uint8(1));
    Player.Fields.Remove(PlayerField::BYTES_3);
    TestEqual(TEXT("Login snapshot supplies native sex before player field"), WowLocalPlayerModel::NativeGender(Player, TOptional<uint8>(1)), uint8(1));
    Player.SetField(UnitField::DISPLAYID, 50);
    Player.SetField(UnitField::NATIVEDISPLAYID, 50);
    Player.SetField(UnitField::BYTES_0, (1 << 16) | (1 << 8) | 1);
    TestEqual(TEXT("Returning to the native model clears the override"), WowLocalPlayerModel::DisplayOverride(Player), 0u);
    TestEqual(TEXT("Native model byte is usable as the last identity source"), WowLocalPlayerModel::NativeGender(Player, {}), uint8(1));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowLocalPlayerDisplayAssets, "WowUnreal.PlayerDisplay.MpqRoundTrip",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowLocalPlayerDisplayAssets::RunTest(const FString&)
{
    FString Path;
    if (!FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Path))
    {
        AddError(TEXT("Supply -wowdata=<existing client Data>"));
        return false;
    }
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Existing MPQs open"), Mpq.Initialize(Path))) return false;
    auto& Dbc = FDbcStore::Get();
    Dbc.LoadAll(Mpq);
    Dbc.LoadDeferred(Mpq);
    FWowAssetCache Cache;
    UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    auto* Player = World->SpawnActor<AWowPlayerCharacter>();
    auto* Body = Player->GetMesh();
    const FTransform PawnTransform = Player->GetActorTransform();
    const float Capsule = Player->GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight();
    const auto HasTexture = [&](const TCHAR* Name)
    {
        for (const auto* Material : Body->GetMaterials())
        {
            UTexture* Texture = nullptr;
            if (Material && Material->GetTextureParameterValue(FMaterialParameterInfo(TEXT("BaseTexture")), Texture)
                && Texture && Texture->GetName().Contains(Name)) return true;
        }
        return false;
    };

    TestTrue(TEXT("Human Male model loads"), Player->SetCharacterModelWithEquipment(World, &Mpq, &Cache, 1, 0));
    TestTrue(TEXT("Human Male starts with his own atlas"), HasTexture(TEXT("CharTex_1_0")));
    const auto* NativeMesh = Body->GetSkeletalMeshAsset();
    TestTrue(TEXT("Snowman display loads via CreatureDisplayInfo"), Player->SetCharacterDisplayModel(World, &Mpq, &Cache, 13730));
    TestTrue(TEXT("The Snowman replaces the body and skin"), Body->GetSkeletalMeshAsset() != NativeMesh && HasTexture(TEXT("SnowMan01")));
    TestTrue(TEXT("The Snowman retains the 1.4 display scale"), FMath::IsNearlyEqual(Body->GetRelativeScale3D().Z, 1.4, .001));
    TestTrue(TEXT("The copied animation controller owns the active model"), Player->AnimationController
        && Player->AnimationController->GetRuntimeModel().IsValid());

    TestTrue(TEXT("A subsequent creature display can replace the Snowman"), Player->SetCharacterDisplayModel(World, &Mpq, &Cache, 856));
    TestTrue(TEXT("Polymorph uses the authored Sheep texture"), HasTexture(TEXT("Sheep.blp")));
    TestTrue(TEXT("Clearing the override restores the Human Male body"), Player->SetCharacterModelWithEquipment(World, &Mpq, &Cache, 1, 0));
    TestTrue(TEXT("The native atlas and scale are restored"), HasTexture(TEXT("CharTex_1_0"))
        && Body->GetRelativeScale3D().Equals(FVector::OneVector));
    TestTrue(TEXT("Display changes do not replace or move the pawn"), Player->GetActorTransform().Equals(PawnTransform));
    TestEqual(TEXT("Display changes leave the gameplay capsule intact"), Player->GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight(), Capsule);

    GEngine->DestroyWorldContext(World);
    World->DestroyWorld(false);
    return true;
}
#endif
