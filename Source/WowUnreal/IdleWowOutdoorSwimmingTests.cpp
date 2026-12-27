#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Camera/CameraComponent.h"
#include "Components/BoxComponent.h"
#include "Components/CapsuleComponent.h"
#include "Coord/WowCoordinate.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Formats/Dbc/DbcStore.h"
#include "Formats/M2Types.h"
#include "GameFramework/SpringArmComponent.h"
#include "InputActionValue.h"
#include "Misc/ScopeExit.h"
#include "WowAnimationController.h"
#include "WowCameraOptions.h"
#include "WowConnectionManager.h"
#include "WowGameplayController.h"
#include "WowLoginController.h"
#include "WowPlayerCharacter.h"
#include "WowPlayerMovementComponent.h"
#include "WowTerrainTile.h"
#include "WowWmoArea.h"
#include "WowWorldManager.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowOutdoorSwimmingTest, "WowUnreal.Player.OutdoorSwimming",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowOutdoorSwimmingTest::RunTest(const FString&)
{
    UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Swimming test world"), World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    ON_SCOPE_EXIT
    {
        World->DestroyWorld(false);
        GEngine->DestroyWorldContext(World);
    };

    // Physical MH2O surface. At a capsule
    // height of 176, Wrath's 75% entry point is 132 cm below the surface.
    const FVector OpenWater(-1000, 1000, 0);
    auto* Manager = World->SpawnActor<AWowWorldManager>();
    auto* Tile = World->SpawnActor<AWowTerrainTile>();
    Tile->TileCoord = FWowCoordinate::WorldToTile(OpenWater);
    const FIntPoint Chunk = FWowCoordinate::WorldToChunk(OpenWater);
    auto& Liquid = Tile->LiquidChunks.FindOrAdd(Chunk.Y * 16 + Chunk.X).Layers.AddDefaulted_GetRef();
    Liquid.LiquidType = 1;
    Liquid.MinHeight = 3.f;
    Liquid.MaxHeight = 3.f;
    Liquid.ExistsBitmap = MAX_uint64;
    Manager->LoadedTiles.Add(AWowWorldManager::TileKey(Tile->TileCoord.X, Tile->TileCoord.Y), Tile);
    const auto SurfaceZ = Manager->GetOutdoorLiquidSurfaceZ(OpenWater);
    if (!TestTrue(TEXT("Player is over the loaded MH2O surface at 300 cm"), SurfaceZ && FMath::IsNearlyEqual(*SurfaceZ, 300.0)))
        return false;

    auto* Controller = World->SpawnActor<AWowGameplayController>();
    auto* Pawn = World->SpawnActor<AWowPlayerCharacter>();
    Controller->SetAsLocalPlayerController();
    Controller->Possess(Pawn);
    auto* Movement = CastChecked<UWowPlayerMovementComponent>(Pawn->GetCharacterMovement());
    Pawn->ApplyServerSpeeds(7.f, 2.5f, 4.5f, 4.f, 2.25f);
    FDbcStore TestDbc;
    const FVector CapsuleOffset(0, 0, Pawn->GetCapsuleComponent()->GetScaledCapsuleHalfHeight());
    if (!TestTrue(TEXT("The standalone controller possesses the local swimmer"), Pawn->GetController() == Controller && Pawn->IsLocallyControlled()) ||
        !TestTrue(TEXT("The capsule and character movement are initialized"), Movement->HasValidData()) ||
        !TestTrue(TEXT("The local swimmer is eligible for outdoor liquid"), Movement->CanUseOutdoorLiquid(Movement->GetLocalPlayerEntity())))
        return false;
    const auto PlaceFeet = [&](const FVector& Feet)
    {
        Pawn->SetActorLocation(Feet + CapsuleOffset, false, nullptr, ETeleportType::TeleportPhysics);
        Movement->StopMovementImmediately();
    };
    const auto SampleDepth = [&](double FeetZ)
    {
        PlaceFeet(FVector(OpenWater.X, OpenWater.Y, FeetZ));
        Movement->UpdateOutdoorSwimming(TestDbc);
    };
    const auto Box = [&](const FVector& Position, const FVector& Extent)
    {
        auto* Actor = World->SpawnActor<AActor>();
        auto* Shape = NewObject<UBoxComponent>(Actor);
        Actor->SetRootComponent(Shape);
        Shape->SetBoxExtent(Extent);
        Shape->SetCollisionObjectType(ECC_WorldStatic);
        Shape->SetCollisionResponseToAllChannels(ECR_Block);
        Shape->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
        Shape->SetWorldLocation(Position);
        Shape->RegisterComponent();
        return Actor;
    };

    auto* Login = World->SpawnActor<AWowLoginController>();
    Login->WorldManager = Manager;
    const FVector WaterArrival(OpenWater.X, OpenWater.Y, 225);
    auto* Seabed = Box(FVector(OpenWater.X, OpenWater.Y, -1010), FVector(80, 80, 10));
    PlaceFeet(WaterArrival);
    Login->SuspendPawnUntilGroundReady(Pawn);
    TestTrue(TEXT("A liquid arrival resumes movement without waiting for a floor at the server height"),
        Login->TrySnapPawnToGround(Pawn, false));
    TestTrue(TEXT("A near-surface login preserves the server height and resumes falling above the seabed"),
        Pawn->GetActorEnableCollision() && Movement->IsFalling() &&
        Movement->GetActorFeetLocation().Equals(WaterArrival, 0.1));
    Movement->UpdateOutdoorSwimming(TestDbc);
    TestFalse(TEXT("Preserving the arrival height does not skip the normal immersion threshold"), Movement->IsSwimming());

    PlaceFeet(OpenWater);
    TestTrue(TEXT("A deeper liquid arrival also preserves the server height"),
        Login->TrySnapPawnToGround(Pawn, false) && Movement->GetActorFeetLocation().Equals(OpenWater, 0.1));
    Movement->UpdateOutdoorSwimming(TestDbc);
    TestTrue(TEXT("A submerged login begins swimming at the server height"),
        Movement->IsSwimming() && Movement->GetActorFeetLocation().Equals(OpenWater, 0.1));
    Seabed->Destroy();

    auto* WadeFloor = Box(FVector(OpenWater.X, OpenWater.Y, 225), FVector(80, 80, 10));
    PlaceFeet(FVector(OpenWater.X, OpenWater.Y, 250));
    TestTrue(TEXT("A nearby shallow-water floor still supports a walking arrival"),
        Login->TrySnapPawnToGround(Pawn, false) && Movement->IsMovingOnGround() &&
        FMath::IsNearlyEqual(Movement->GetActorFeetLocation().Z, 237.0, 0.5));
    WadeFloor->Destroy();

    auto* TunnelFloor = Box(FVector(OpenWater.X, OpenWater.Y, -110), FVector(80, 80, 10));
    auto* TunnelCeiling = Box(FVector(OpenWater.X, OpenWater.Y, 230), FVector(80, 80, 10));
    PlaceFeet(OpenWater);
    TestTrue(TEXT("A ceiling between the spawn and the exterior water keeps the tunnel floor eligible"),
        Login->TrySnapPawnToGround(Pawn, false) && Movement->IsMovingOnGround() &&
        FMath::IsNearlyEqual(Movement->GetActorFeetLocation().Z, -98.0, 0.5));
    TunnelCeiling->Destroy();
    TunnelFloor->Destroy();

    Movement->SetMovementMode(MOVE_Walking);
    PlaceFeet(FVector(OpenWater.X, OpenWater.Y, 166));
    if (!TestTrue(TEXT("The test surface has unobstructed water above the player's feet"),
        Movement->HasLiquidClearance(Pawn->GetActorLocation() - CapsuleOffset, *SurfaceZ))) return false;
    SampleDepth(170);
    TestTrue(TEXT("130 cm of water is below the entry threshold"), Movement->IsMovingOnGround());
    SampleDepth(166);
    TestTrue(TEXT("134 cm of water starts swimming"), Movement->IsSwimming());
    SampleDepth(170);
    TestTrue(TEXT("The same 130 cm depth keeps an already swimming character in water"), Movement->IsSwimming());
    Box(FVector(OpenWater.X, OpenWater.Y, 160), FVector(80, 80, 10));
    SampleDepth(172);
    TestTrue(TEXT("128 cm of water over a walkable bank returns to walking"), Movement->IsMovingOnGround());

    const FVector BridgeFeet(-2200, 1000, 350);
    Box(BridgeFeet - FVector(0, 0, 12), FVector(120, 120, 10));
    PlaceFeet(BridgeFeet);
    Movement->UpdateOutdoorSwimming(TestDbc);
    TestTrue(TEXT("A bridge above the same water stays walkable"), Movement->IsMovingOnGround());

    const FVector TunnelFeet(-2400, 1900, 2);
    Box(TunnelFeet - FVector(0, 0, 12), FVector(120, 120, 10));
    Box(TunnelFeet + FVector(0, 0, 220), FVector(120, 120, 10));
    PlaceFeet(TunnelFeet);
    Movement->UpdateOutdoorSwimming(TestDbc);
    TestTrue(TEXT("A solid tunnel ceiling excludes exterior water above it"), Movement->IsMovingOnGround());

    const FVector Start(-2000, 2400, 0);
    PlaceFeet(Start);
    Movement->SetMovementMode(MOVE_Falling);
    Movement->Velocity.Z = 100;
    Movement->UpdateOutdoorSwimming(TestDbc);
    TestTrue(TEXT("An upward jump stays airborne until it descends"), Movement->IsFalling());
    Movement->Velocity.Z = -100;
    Movement->UpdateOutdoorSwimming(TestDbc);
    TestTrue(TEXT("Descending into deep water enters swimming and clears fall velocity"),
        Movement->IsSwimming() && Movement->Velocity.IsNearlyZero());

    const auto Swim = [&](const FVector& Direction)
    {
        Movement->Acceleration = Direction * Movement->GetMaxAcceleration();
        for (int32 Index = 0; Index < 25; ++Index) Movement->PhysSwimming(0.02f, 0);
        Movement->Acceleration = FVector::ZeroVector;
    };
    Swim(FVector::ForwardVector);
    TestTrue(TEXT("Swimming uses the four-yard server cap and produces horizontal displacement"),
        FMath::IsNearlyEqual(Movement->Velocity.X, 400.0, 1.0) && Pawn->GetActorLocation().X > Start.X + 150);

    Pawn->OnMove(FInputActionValue(FVector2D(0, -1)));
    Pawn->ConsumeMovementInputVector();
    Swim(-FVector::ForwardVector);
    TestTrue(TEXT("Swimming backwards uses the separate 2.25-yard server cap"),
        FMath::IsNearlyEqual(Movement->Velocity.X, -225.0, 1.0));
    Pawn->OnMove(FInputActionValue(FVector2D::ZeroVector));

    Pawn->OnJumpPressed();
    Swim(FVector::ZeroVector);
    Swim(FVector::ZeroVector);
    const double FeetZ = Pawn->GetActorLocation().Z - CapsuleOffset.Z;
    TestTrue(TEXT("Space ascends to the 168 cm surface limit and stays in swimming mode"),
        Movement->IsSwimming() && FMath::IsNearlyEqual(FeetZ, 168.0, 1.0));
    Pawn->OnJumpReleased();
    Swim(FVector::ZeroVector);
    TestTrue(TEXT("Without input a swimmer holds depth"), Movement->Velocity.IsNearlyZero() &&
        FMath::IsNearlyEqual(Pawn->GetActorLocation().Z - CapsuleOffset.Z, FeetZ, 0.1));

    Controller->ConnectionManager = NewObject<UWowConnectionManager>(Controller);
    auto& Entities = Controller->ConnectionManager->PacketHandler.EntityManager;
    Entities.LocalPlayerGuid = 1;
    auto& Report = Entities.PromoteToTyped(1, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Report.Movement.TransportGuid = 2;
    Movement->UpdateOutdoorSwimming(TestDbc);
    TestFalse(TEXT("A transport passenger leaves local swimming"), Movement->IsSwimming());
    PlaceFeet(Start);
    Report.Movement.TransportGuid = 0;
    Report.Movement.bHasActiveSpline = true;
    Movement->UpdateOutdoorSwimming(TestDbc);
    TestFalse(TEXT("An active server spline prevents local swimming"), Movement->IsSwimming());
    Report.Movement.bHasActiveSpline = false;
    Movement->UpdateOutdoorSwimming(TestDbc);
    TestTrue(TEXT("The same feet position starts swimming after server movement ends"), Movement->IsSwimming());

    // The stock Human male native display references model 49, whose collision
    // height is 2.031 yards and whose display/model scales are both 1.
    const auto DbcRow = [](uint32 Fields)
    {
        const uint32 Header[] = {0x43424457, 1, Fields, Fields * 4, 1};
        TArray<uint8> Bytes;
        Bytes.Append(reinterpret_cast<const uint8*>(Header), sizeof(Header));
        Bytes.AddZeroed(Fields * 4 + 1);
        return Bytes;
    };
    const auto WriteField = [](TArray<uint8>& Row, int32 Column, const auto& Value)
    {
        static_assert(sizeof(Value) == 4);
        FMemory::Memcpy(Row.GetData() + 20 + Column * 4, &Value, sizeof(Value));
    };
    auto Display = DbcRow(16);
    WriteField(Display, 0, 49u);
    WriteField(Display, 1, 49u);
    WriteField(Display, 4, 1.f);
    auto Model = DbcRow(17);
    WriteField(Model, 0, 49u);
    WriteField(Model, 4, 1.f);
    WriteField(Model, 14, 0.6666667f);
    WriteField(Model, 15, 2.031f);
    FDbcParser Parser;
    if (!TestTrue(TEXT("Stock Human display and model fields load"),
        Parser.Parse(Display) && TestDbc.CreatureDisplayInfo().Load(Parser) &&
        Parser.Parse(Model) && TestDbc.CreatureModelData().Load(Parser))) return false;
    Report.SetField(UnitField::NATIVEDISPLAYID, 49);
    Report.Scale = 0.5f;
    TestEqual(TEXT("Object scales below one retain the stock 152.325 cm entry depth"),
        Movement->GetSwimEntryDepth(TestDbc), 152.325, 0.001);
    Report.Scale = 1.25f;
    TestEqual(TEXT("Object scales above one multiply the native collision height"),
        Movement->GetSwimEntryDepth(TestDbc), 190.40625, 0.001);
    Report.Scale = 1.f;
    Movement->SetMovementMode(MOVE_Falling);
    const auto SampleNativeDepth = [&](double Depth)
    {
        PlaceFeet(FVector(Start.X, Start.Y, 300 - Depth));
        Movement->UpdateOutdoorSwimming(TestDbc);
        return Movement->IsSwimming();
    };
    TestFalse(TEXT("151 cm of water is below the stock Human entry threshold"), SampleNativeDepth(151));
    TestTrue(TEXT("153 cm of water enters stock Human swimming"), SampleNativeDepth(153));
    TestTrue(TEXT("150 cm of water stays above the stock 149.547 cm exit threshold"), SampleNativeDepth(150));
    TestFalse(TEXT("149 cm of water exits stock Human swimming"), SampleNativeDepth(149));
    TestEqual(TEXT("The stock liquid thresholds leave the Unreal capsule height unchanged"),
        Pawn->GetCapsuleComponent()->GetScaledCapsuleHalfHeight(), 88.f);

    const auto CameraModel = MakeShared<FM2Data>();
    CameraModel->AttachmentLookup.Init(INDEX_NONE, 18);
    CameraModel->AttachmentLookup[17] = 0;
    auto& Eye = CameraModel->Attachments.AddDefaulted_GetRef();
    Eye.Id = 17;
    Eye.Position.Z = 1.8;
    CameraModel->Animations.SetNum(2);
    CameraModel->Animations[0].BoundsMaxZ = 2.1f;
    CameraModel->Animations[1].AnimationId = 42;
    CameraModel->Animations[1].BoundsMaxZ = 1.7f;
    auto* Animation = NewObject<UWowAnimationController>(Pawn);
    Animation->InitializeRuntime(Pawn->GetMesh(), CameraModel);
    Pawn->SetupAnimationController(Animation);
    const auto CameraPivotHeight = [&]()
    {
        return Pawn->CameraBoom->GetComponentLocation().Z - Movement->GetActorFeetLocation().Z;
    };
    const auto SampleSwimmingCamera = [&](double Depth, float CollisionHeight = 2.031f)
    {
        if (!TestTrue(TEXT("The camera checks a swimmer over the loaded liquid"), SampleNativeDepth(Depth))) return -1.0;
        Pawn->UpdatePlayerCameraPivot(true, CollisionHeight, 1.f);
        return CameraPivotHeight();
    };
    TestTrue(TEXT("At the surface the third-person pivot clears the liquid by 2/9 yard"),
        FMath::IsNearlyEqual(SampleSwimmingCamera(153.0), 175.22222, .01));
    const double SurfaceLimit = 203.1 - 100.0 * 2.0 / 9.0;
    TestTrue(TEXT("The pivot stays above the water just before the head submerges"),
        FMath::IsNearlyEqual(SampleSwimmingCamera(SurfaceLimit - .01), 203.09, .01));
    TestTrue(TEXT("The pivot drops below the water just after the head submerges"),
        FMath::IsNearlyEqual(SampleSwimmingCamera(SurfaceLimit + .01), 97.55444, .01));
    TestTrue(TEXT("The underwater limit retains the 5/6-yard minimum for short collision boxes"),
        FMath::IsNearlyEqual(SampleSwimmingCamera(153.0, 1.2f), 83.33333, .01));
    TestTrue(TEXT("A sufficiently deep swimmer keeps the original animation pivot"),
        FMath::IsNearlyEqual(SampleSwimmingCamera(300.0), 149.72222, .01));

    const float PreviousArmLength = Pawn->CameraBoom->TargetArmLength;
    constexpr float ViewTwoArm = 555.f;
    constexpr double WaterlineClearance = 100.0 * 2.0 / 9.0;
    Pawn->CameraBoom->TargetArmLength = ViewTwoArm;
    const auto SampleArm = [&](double Pitch, double Yaw = 90.0)
    {
        Controller->SetControlRotation(FRotator(Pitch, Yaw, 0.0));
        auto* Arm = Pawn->CameraBoom.Get();
        Arm->TickComponent(.016f, LEVELTICK_All, &Arm->PrimaryComponentTick);
        return Pawn->FollowCamera->GetComponentLocation();
    };
    SampleSwimmingCamera(153.0);
    const FVector Air = SampleArm(-10.0);
    const FVector CloseToWater = SampleArm(2.0);
    const FVector SurfaceHit = SampleArm(10.0);
    TestTrue(TEXT("A near-water endpoint rises by the native clearance without retracting the arm"),
        FMath::IsNearlyEqual(CloseToWater.Z, *SurfaceZ + WaterlineClearance, .01) &&
        FMath::IsNearlyEqual(Start.Y - CloseToWater.Y, ViewTwoArm * FMath::Cos(FMath::DegreesToRadians(2.0)), .01));
    auto* BumpObstacle = Box(FVector(Start.X, Start.Y - 400.0, *SurfaceZ + 30.0), FVector(4, 4, 3));
    const FVector BlockedBump = SampleArm(2.0);
    BumpObstacle->Destroy();
    TestTrue(TEXT("An obstacle on the raised sightline blocks the liquid bump even away from the endpoint"),
        FMath::IsNearlyEqual(BlockedBump.Z, *SurfaceZ + WaterlineClearance -
            ViewTwoArm * FMath::Sin(FMath::DegreesToRadians(2.0)), .01));
    const double SurfaceHitRange = WaterlineClearance / FMath::Sin(FMath::DegreesToRadians(10.0)) - 100.0 / 9.0;
    TestTrue(TEXT("Pitching up over a surfaced swimmer retracts to the liquid hit plus clearance"),
        FMath::IsNearlyEqual(SurfaceHit.Z, *SurfaceZ + WaterlineClearance, .01) &&
        FMath::IsNearlyEqual(Start.Y - SurfaceHit.Y, SurfaceHitRange * FMath::Cos(FMath::DegreesToRadians(10.0)), .5));
    TestTrue(TEXT("Moving the pitch back restores the original position and selected zoom"),
        Air.Equals(SampleArm(-10.0), .01) && Pawn->CameraBoom->TargetArmLength == ViewTwoArm);

    auto* CameraOptions = World->GetSubsystem<UWowCameraOptions>();
    if (!TestNotNull(TEXT("Camera preferences belong to the test world"), CameraOptions)) return false;
    CameraOptions->bWaterCollision = false;
    const FVector Crossed = SampleArm(10.0);
    TestTrue(TEXT("Unchecked Camera Water Collision lets the selected arm cross MH2O"),
        Crossed.Z < *SurfaceZ && FMath::IsNearlyEqual(Start.Y - Crossed.Y,
            ViewTwoArm * FMath::Cos(FMath::DegreesToRadians(10.0)), .01));
    TestTrue(TEXT("The original endpoint clearance remains active when liquid retraction is off"),
        SampleArm(2.0).Equals(CloseToWater, .01));
    auto* DryWall = Box(FVector(Start.X, Start.Y - 200.0, *SurfaceZ), FVector(30.0, 10.0, 100.0));
    TestTrue(TEXT("A wall still retracts the arm while liquid retraction is off"),
        Start.Y - SampleArm(10.0).Y < 200.0);
    DryWall->Destroy();
    CameraOptions->bWaterCollision = true;
    TestTrue(TEXT("Re-enabling the option restores the liquid hit during the same swim"),
        SampleArm(10.0).Equals(SurfaceHit, .01) && Pawn->CameraBoom->TargetArmLength == ViewTwoArm);

    SampleSwimmingCamera(SurfaceLimit + 1.0);
    const FVector SubmergedHit = SampleArm(-25.0);
    TestTrue(TEXT("Pitching down behind a submerged swimmer holds the camera below the water"),
        FMath::IsNearlyEqual(SubmergedHit.Z, *SurfaceZ - WaterlineClearance, .01) &&
        Start.Y - SubmergedHit.Y < 200.0);
    SampleSwimmingCamera(300.0);
    const FVector Deep = SampleArm(-10.0);
    TestTrue(TEXT("A camera already deep below the water keeps the full zoom distance"),
        FMath::IsNearlyEqual(FVector::Distance(Deep, Pawn->CameraBoom->GetComponentLocation()), ViewTwoArm, .01));

    const FVector ShoreFeet(Start.X, 3260.0, *SurfaceZ - 153.0);
    PlaceFeet(ShoreFeet);
    Movement->UpdateOutdoorSwimming(TestDbc);
    TestTrue(TEXT("The shore-mask case starts with a swimmer inside the wet chunk"), Movement->IsSwimming());
    Pawn->UpdatePlayerCameraPivot(true, 2.031f, 1.f);
    const FVector BeyondShore = SampleArm(10.0, -90.0);
    TestTrue(TEXT("The arm crosses the water height freely beyond the liquid mask"),
        BeyondShore.Z < *SurfaceZ && !Manager->GetLiquidSurfaceZ(BeyondShore) &&
        FMath::IsNearlyEqual(FVector::Distance(BeyondShore, Pawn->CameraBoom->GetComponentLocation()), ViewTwoArm, .01));

    const double ShoreEdge = FWowCoordinate::CHUNK_SIZE * FWowCoordinate::SCALE;
    PlaceFeet(FVector(Start.X, ShoreEdge - 50.0, *SurfaceZ - 153.0));
    Movement->UpdateOutdoorSwimming(TestDbc);
    Pawn->UpdatePlayerCameraPivot(true, 2.031f, 1.f);
    const FVector HitBeforeShore = SampleArm(45.0, -90.0);
    const double HitOffset = WaterlineClearance - 100.0 / 9.0 * FMath::Cos(FMath::DegreesToRadians(45.0));
    TestTrue(TEXT("Pitching into water hits the surface before the first dry sample beyond the shore"),
        FMath::IsNearlyEqual(HitBeforeShore.Z, *SurfaceZ + WaterlineClearance, .01) &&
        FMath::IsNearlyEqual(HitBeforeShore.Y, ShoreEdge - 50.0 + HitOffset, .5));

    const auto CheckWalkingClearance = [&](const FVector& Feet, bool bWetFeet, const TCHAR* Label)
    {
        auto* Ground = Box(Feet - FVector(0, 0, 10), FVector(80, 80, 10));
        PlaceFeet(Feet);
        Movement->SetMovementMode(MOVE_Walking);
        Movement->UpdateOutdoorSwimming(TestDbc);
        Pawn->UpdatePlayerCameraPivot(true, 2.031f, 1.f);
        const double PivotZ = Pawn->CameraBoom->GetComponentLocation().Z;
        const double Pitch = FMath::RadiansToDegrees(FMath::Asin((PivotZ - *SurfaceZ - 10.0) / ViewTwoArm));
        const FVector View = SampleArm(Pitch);
        TestTrue(Label, !Movement->IsSwimming() && Manager->GetLiquidSurfaceZ(Feet).IsSet() == bWetFeet &&
            Manager->GetLiquidSurfaceZ(View).IsSet() && FMath::IsNearlyEqual(View.Z, *SurfaceZ + WaterlineClearance, .01));
        Ground->Destroy();
    };
    CheckWalkingClearance(FVector(Start.X, ShoreEdge + 167.0, *SurfaceZ), false,
        TEXT("A camera above the water retains clearance when the player stands on dry land"));
    CheckWalkingClearance(FVector(Start.X, Start.Y, *SurfaceZ - 20.0), true,
        TEXT("A camera above the water retains clearance when the player is wading"));

    // Clip less than half a yard off the corner of one 4 1/6-yard liquid cell.
    constexpr int32 StripCell = 3;
    const FIntPoint StripChunk(Chunk.X + 2, Chunk.Y);
    auto& Strip = Tile->LiquidChunks.FindOrAdd(StripChunk.Y * 16 + StripChunk.X).Layers.AddDefaulted_GetRef();
    Strip.LiquidType = 1;
    Strip.XOffset = Strip.YOffset = StripCell;
    Strip.Width = Strip.Height = 1;
    Strip.ExistsBitmap = uint64(1) << (StripCell * 8 + StripCell);
    Strip.MinHeight = Strip.MaxHeight = 3.f;
    const auto CellEdge = [&](int32 TileIndex, int32 ChunkIndex)
    {
        return double(TileIndex) * FWowCoordinate::TILE_SIZE + ChunkIndex * FWowCoordinate::CHUNK_SIZE +
            StripCell * FWowCoordinate::UNIT_SIZE;
    };
    const FVector StripHit = FWowCoordinate::AdtToUE(CellEdge(Tile->TileCoord.X, StripChunk.X), 3.f,
        CellEdge(Tile->TileCoord.Y, StripChunk.Y)) + FVector(-12.0, 12.0, 0.0);
    const FRotator StripView(20.0, -135.0, 0.0);
    const FVector StripDirection = -StripView.Vector();
    const FVector StripPivot = StripHit - StripDirection * (ViewTwoArm * .43);
    const FVector StripEnd = StripPivot + StripDirection * ViewTwoArm;
    const auto CheckStrip = [&]() { return SampleArm(StripView.Pitch, StripView.Yaw); };
    Pawn->CameraBoom->SetWorldLocation(StripPivot);
    TestTrue(TEXT("The thin MH2O crossing starts and ends outside the wet cell"),
        !Manager->GetLiquidSurfaceZ(StripPivot) && !Manager->GetLiquidSurfaceZ(StripEnd) &&
        Manager->GetLiquidSurfaceZ(StripHit).IsSet());
    FVector StripCamera = StripHit - StripDirection * (100.0 / 9.0);
    StripCamera.Z = *SurfaceZ + WaterlineClearance;
    TestTrue(TEXT("The arm retracts at an intervening liquid surface with two dry endpoints"),
        CheckStrip().Equals(StripCamera, .5));
    const FVector StripMiss(30.0, -30.0, 0.0);
    Pawn->CameraBoom->SetWorldLocation(StripPivot + StripMiss);
    TestTrue(TEXT("Moving the same arm past the dry corner restores the full zoom"),
        CheckStrip().Equals(StripEnd + StripMiss, .01));

    Pawn->CameraBoom->SetWorldLocation(StripPivot);
    auto* Vehicle = Box(StripPivot + StripDirection * 70.0, FVector(15.0, 15.0, 25.0));
    TestTrue(TEXT("The unoccupied vehicle blocks the arm before the liquid"),
        FVector::Distance(StripPivot, CheckStrip()) < 70.0);
    Pawn->SetVehicleCamera(99999, 0, Vehicle);
    TestTrue(TEXT("A seat ignores its vehicle's solid geometry and still retracts at the liquid"),
        CheckStrip().Equals(StripCamera, .5) && Pawn->CameraBoom->TargetArmLength == ViewTwoArm);
    Pawn->SetVehicleCamera(0, -1, nullptr);
    Vehicle->Destroy();

    // A nonplanar MLIQ cell makes the diagonal used by Wrath's physical trace observable.
    auto* Wmo = Box(FVector(5000.0, 10000.0, 500.0), FVector(1.0));
    Wmo->SetActorEnableCollision(false);
    Wmo->SetActorRotation(FRotator(0.0, 35.0, 0.0));
    auto* Area = NewObject<UWowWmoAreaComponent>(Wmo);
    Area->RegisterComponent();
    Area->Bounds = FBox(FVector(-1.0), FVector(6.0));
    Area->Groups.AddDefaulted_GetRef().Bounds = Area->Bounds;
    auto& WmoLayer = Area->Liquids.FindOrAdd(0);
    WmoLayer.Type = 13;
    auto& Slope = WmoLayer.Data;
    Slope.XVerts = Slope.YVerts = 2;
    Slope.XTiles = Slope.YTiles = 1;
    Slope.TileFlags = {0};
    Slope.Vertices.SetNum(4);
    Slope.Vertices[3].Height = 4.f;
    Manager->TrackWmoLiquid(*Area);

    const FVector LocalPivot(FWmoLiquidData::TileSize * .4, FWmoLiquidData::TileSize * .7, 3.0);
    const FVector LocalDirection = FRotator(-20.0, 0.0, 0.0).Vector();
    const FVector WmoPivot = Area->ToWorld(LocalPivot);
    const FVector WmoEnd = Area->ToWorld(LocalPivot + LocalDirection * (ViewTwoArm / FWowCoordinate::SCALE));
    const FRotator WmoView = (WmoPivot - WmoEnd).Rotation();
    const double HeightPerX = 4.0 / FWmoLiquidData::TileSize;
    const double DistanceToSlope = (LocalPivot.Z - 1.6) / (HeightPerX * LocalDirection.X - LocalDirection.Z);
    const FVector LocalHit = LocalPivot + LocalDirection * DistanceToSlope;
    const auto Hit = Manager->TraceLiquidSurface(WmoPivot, WmoEnd);
    TestTrue(TEXT("The first hit is on the physical diagonal of the rotated WMO's sloped liquid"),
        Hit && Hit->Equals(Area->ToWorld(LocalHit), .01));
    FVector LocalCamera = LocalPivot + LocalDirection * (DistanceToSlope - 1.0 / 9.0);
    LocalCamera.Z = LocalCamera.X * HeightPerX + 2.0 / 9.0;
    Pawn->CameraBoom->SetWorldLocation(WmoPivot);
    TestTrue(TEXT("The arm backs off and clears the local height of the sloped WMO"),
        SampleArm(WmoView.Pitch, WmoView.Yaw).Equals(Area->ToWorld(LocalCamera), .01));
    Wmo->SetActorLocationAndRotation(FVector(-12000.0, -14000.0, 500.0), FRotator(8.0, -30.0, -5.0));
    const auto MovedHit = Manager->TraceLiquidSurface(Area->ToWorld(LocalPivot),
        Area->ToWorld(LocalPivot + LocalDirection * (ViewTwoArm / FWowCoordinate::SCALE)));
    TestTrue(TEXT("The liquid on a moving and tilted WMO follows its current transform"),
        MovedHit && MovedHit->Equals(Area->ToWorld(LocalHit), .01) && !Manager->TraceLiquidSurface(WmoPivot, WmoEnd));
    Wmo->Destroy();

    Pawn->CameraBoom->TargetArmLength = 0.f;
    TestTrue(TEXT("First person uses the model pivot without the third-person water limit"),
        FMath::IsNearlyEqual(SampleSwimmingCamera(153.0), 149.72222, .01) &&
        SampleArm(10.0).Equals(Pawn->CameraBoom->GetComponentLocation(), .01));
    Pawn->CameraBoom->TargetArmLength = PreviousArmLength;

    PlaceFeet(Start + FVector(-30000, -30000, 0));
    TestFalse(TEXT("A missing liquid tile supplies no swimming depth"), Movement->GetSwimmingLiquidDepth().IsSet());
    Pawn->UpdatePlayerCameraPivot(true, 2.031f, 1.f);
    TestTrue(TEXT("A swimmer without a loaded water surface keeps the animation pivot"),
        FMath::IsNearlyEqual(CameraPivotHeight(), 149.72222, .01));
    Movement->SetMovementMode(MOVE_Walking);
    Pawn->UpdatePlayerCameraPivot(true, 2.031f, 1.f);
    TestTrue(TEXT("Outside the liquid the normal standing pivot applies"),
        FMath::IsNearlyEqual(CameraPivotHeight(), 186.43333, .01) && Pawn->CameraBoom->TargetArmLength == PreviousArmLength);
    return true;
}
#endif
