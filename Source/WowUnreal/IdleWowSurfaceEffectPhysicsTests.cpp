#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Components/BoxComponent.h"
#include "Components/CapsuleComponent.h"
#include "Coord/WowCoordinate.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Formats/Dbc/DbcStore.h"
#include "GameFramework/PlayerController.h"
#include "Misc/ScopeExit.h"
#include "WowEntity.h"
#include "WowPlayerCharacter.h"
#include "WowPlayerMovementComponent.h"
#include "WowTerrainTile.h"
#include "WowWorldManager.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowSurfaceEffectPhysicsTest, "WowUnreal.Player.SurfaceMovementEffects",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowSurfaceEffectPhysicsTest::RunTest(const FString&)
{
    UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Movement-effects physics world"), World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    ON_SCOPE_EXIT
    {
        World->DestroyWorld(false);
        GEngine->DestroyWorldContext(World);
    };
    auto* Controller = World->SpawnActor<APlayerController>();
    auto* Pawn = World->SpawnActor<AWowPlayerCharacter>();
    Controller->SetAsLocalPlayerController();
    Controller->Possess(Pawn);
    auto* Mover = CastChecked<UWowPlayerMovementComponent>(Pawn->GetCharacterMovement());
    const FVector CapsuleOffset(0, 0, Pawn->GetCapsuleComponent()->GetScaledCapsuleHalfHeight());
    const auto PlaceFeet = [&](FVector Feet) { Pawn->SetActorLocation(Feet + CapsuleOffset, false, nullptr, ETeleportType::TeleportPhysics); };
    const auto FeetNow = [&] { return Pawn->GetActorLocation() - CapsuleOffset; };

    const FVector OpenWater(-1000, 1000, 0);
    auto* Manager = World->SpawnActor<AWowWorldManager>();
    auto* Tile = World->SpawnActor<AWowTerrainTile>();
    Tile->TileCoord = FWowCoordinate::WorldToTile(OpenWater);
    const FIntPoint Chunk = FWowCoordinate::WorldToChunk(OpenWater);
    auto& Liquid = Tile->LiquidChunks.FindOrAdd(Chunk.Y * 16 + Chunk.X).Layers.AddDefaulted_GetRef();
    Liquid.LiquidType = 1;
    Liquid.MinHeight = 3.0f;
    Liquid.MaxHeight = 3.0f;
    Liquid.ExistsBitmap = MAX_uint64;
    Manager->LoadedTiles.Add(AWowWorldManager::TileKey(Tile->TileCoord.X, Tile->TileCoord.Y), Tile);

    Mover->SetServerSurfaceEffects(WowMovementFlags::WATER_WALK, 1.0f);
    Mover->SetMovementMode(MOVE_Falling);
    Mover->Velocity = FVector(0.0, 0.0, -400.0);
    PlaceFeet(FVector(OpenWater.X, OpenWater.Y, 275.0));
    Mover->UpdateSurfaceMovement(320.0, 0.1f);
    TestTrue(TEXT("A descending water-walker is caught by the MH2O surface"), Mover->IsMovingOnGround() && !Mover->IsSwimming());
    TestEqual(TEXT("Water support puts the feet at the water level"), FeetNow().Z, 300.0);
    const FVector AtWaterSurface = FeetNow();
    Mover->SetServerSurfaceEffects(0, 1.0f);
    TestEqual(TEXT("Removing water support preserves the current position"), FeetNow(), AtWaterSurface);
    TestTrue(TEXT("Removing water support in deep water resumes gravity"), Mover->IsFalling());
    PlaceFeet(FVector(OpenWater.X, OpenWater.Y, 140.0));
    Mover->Velocity = FVector(0.0, 0.0, -100.0);
    FDbcStore TestDbc;
    Mover->UpdateOutdoorSwimming(TestDbc);
    TestTrue(TEXT("The unbuffed mover enters swimming below the surface"), Mover->IsSwimming());

    const FVector Gravity(0.0, 0.0, -1900.0);
    const FVector Falling(50.0, 20.0, -2500.0);
    Mover->SetServerSurfaceEffects(WowMovementFlags::SAFE_FALL, 1.0f);
    const FVector Slowed = Mover->NewFallVelocity(Falling, Gravity, 4.0f);
    TestEqual(TEXT("Feather fall clamps only downward velocity to seven yards per second"), Slowed, FVector(50.0, 20.0, -700.0));
    Mover->SetServerSurfaceEffects(0, 1.0f);
    const FVector Normal = Mover->NewFallVelocity(Falling, Gravity, 4.0f);
    TestTrue(TEXT("Normal fall restores the original terminal speed"), FMath::IsNearlyEqual(Normal.Z, -6014.8003, 0.01));

    const FVector DryGround(4000, 4000, 0);
    auto* FloorActor = World->SpawnActor<AActor>();
    auto* FloorShape = NewObject<UBoxComponent>(FloorActor);
    FloorActor->SetRootComponent(FloorShape);
    FloorShape->SetBoxExtent(FVector(300, 300, 20));
    FloorShape->SetCollisionObjectType(ECC_WorldStatic);
    FloorShape->SetCollisionResponseToAllChannels(ECR_Block);
    FloorShape->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
    FloorShape->SetWorldLocation(DryGround - FVector(0, 0, 20));
    FloorShape->RegisterComponent();
    PlaceFeet(DryGround + FVector(0, 0, 2));
    Mover->SetMovementMode(MOVE_Walking);
    Mover->Velocity = FVector::ZeroVector;
    Mover->SetServerSurfaceEffects(WowMovementFlags::HOVER, 1.0f);
    TestEqual(TEXT("Enabling hover does not teleport the mover"), FeetNow(), DryGround + FVector(0, 0, 2));
    Mover->UpdateSurfaceMovement(2.0, 0.1f);
    TestTrue(TEXT("Hover rises at 3.5 yards per second"), FMath::IsNearlyEqual(FeetNow().Z, 37.0, 1.0));
    Mover->UpdateSurfaceMovement(FeetNow().Z, 0.3f);
    TestTrue(TEXT("Hover settles one yard above the terrain"), FMath::IsNearlyEqual(FeetNow().Z, 100.0, 1.0));
    const FVector HoverFeet = FeetNow();
    Mover->SetServerSurfaceEffects(0, 1.0f);
    TestEqual(TEXT("Removing hover preserves horizontal and vertical position"), FeetNow(), HoverFeet);
    TestTrue(TEXT("Removing hover above the terrain resumes the fall"), Mover->IsFalling());

    PlaceFeet(DryGround + FVector(0, 0, 500));
    Mover->SetServerSurfaceEffects(WowMovementFlags::HOVER, 1.0f);
    Mover->UpdateSurfaceMovement(500.0, 0.1f);
    TestTrue(TEXT("Hover continues falling with no terrain in range"), Mover->IsFalling());
    return true;
}
#endif
