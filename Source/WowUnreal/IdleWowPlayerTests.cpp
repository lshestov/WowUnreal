#include "Misc/AutomationTest.h"
#include "HAL/PlatformTime.h"
#include "Engine/World.h"
#include "Engine/Engine.h"
#include "Engine/SkeletalMesh.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "WowSkeletalMeshBuilder.h"
#include "Formats/M2Types.h"
#include "Formats/M2Parser.h"
#include "WowAnimationController.h"
#include "Mpq/MpqManager.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "WowPlayerCharacter.h"
#include "WowTerrainTile.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/SpringArmComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Camera/CameraComponent.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowRuntimePlayerMesh, "WowUnreal.Player.RuntimeSkeletalMesh",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FIdleWowRuntimePlayerMesh::RunTest(const FString& Parameters)
{
    FM2Data Data;
    Data.Bones.SetNum(1);
    Data.Bones[0].ParentBone = -1;
    Data.Bones[0].PivotPoint = FVector::ZeroVector;
    Data.Vertices.SetNum(3);
    Data.Vertices[0].Position = FVector::ZeroVector;
    Data.Vertices[1].Position = FVector(1, 0, 0);
    Data.Vertices[2].Position = FVector(0, 0, 2);
    for (auto& Vertex : Data.Vertices)
    {
        Vertex.Normal = FVector(0, 1, 0);
        Vertex.TexCoord = FVector2D::ZeroVector;
        FMemory::Memzero(Vertex.BoneWeights);
        FMemory::Memzero(Vertex.BoneIndices);
        Vertex.BoneWeights[0] = 255;
    }
    Data.Indices = {0, 1, 2};
    Data.BoundingBox = FBox(FVector::ZeroVector, FVector(1, 1, 2));
    USkeleton* Skeleton = FWowSkeletalMeshBuilder::CreateSkeleton(Data, TEXT("PlayerTest"));
    USkeletalMesh* Mesh = FWowSkeletalMeshBuilder::CreateSkeletalMesh(Data, Skeleton, TEXT("PlayerTest"), nullptr, nullptr, nullptr, nullptr, true);
    if (!TestNotNull(TEXT("Runtime mesh"), Mesh)) return false;
    const auto* Render = Mesh->GetResourceForRendering();
    if (!TestNotNull(TEXT("Actual render data, not an empty skeletal shell"), Render)) return false;
    TestEqual(TEXT("One resident LOD"), Render->LODRenderData.Num(), 1);
    const auto& Lod = Render->LODRenderData[0];
    TestEqual(TEXT("Visible vertices"), Lod.GetNumVertices(), 3u);
    TestEqual(TEXT("Vertex skin weights"), Lod.SkinWeightVertexBuffer.GetNumVertices(), 3u);
    TestEqual(TEXT("Triangle material section"), Lod.RenderSections[0].NumTriangles, 1u);
    TestEqual(TEXT("Root-bone mapping"), Lod.RenderSections[0].BoneMap.Num(), 1);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowPlayerCamera, "WowUnreal.Player.LoginCamera",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FIdleWowPlayerCamera::RunTest(const FString& Parameters)
{
    UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Test world"), World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    auto* Player = World->SpawnActor<AWowPlayerCharacter>();
    auto* Controller = World->SpawnActor<APlayerController>();
    Controller->Possess(Player);
    const FVector Feet(100, 200, 300);
    Player->ApplyLoginSpawn(Feet, 0.0f);
    const float HalfHeight = Player->GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
    TestEqual(TEXT("Spawn is feet plus capsule, without a growing altitude offset"), Player->GetActorLocation().Z, Feet.Z + HalfHeight);
    TestEqual(TEXT("The original third-person preset starts at 5.55 yards"), Player->CameraBoom->TargetArmLength, 555.0f);
    TestTrue(TEXT("The original third-person preset looks ten degrees down"), FMath::IsNearlyZero(FMath::FindDeltaAngleDegrees(Controller->GetControlRotation().Pitch, -10.0), 0.01));
    TestTrue(TEXT("A 54-degree vertical angle gives 84.342 degrees horizontally at the fallback aspect"),
        FMath::IsNearlyEqual(Player->FollowCamera->FieldOfView, 84.34202f, .01f));
    Player->ApplyLoginSpawn(Feet, 0.0f);
    TestEqual(TEXT("Repeated spawn does not accumulate height"), Player->GetActorLocation().Z, Feet.Z + HalfHeight);
    Player->ApplyLoginSpawn(Feet,1.25f);
    TestTrue(TEXT("Server facing survives the movement coordinate round trip"),FMath::IsNearlyEqual(-FMath::DegreesToRadians(Player->GetActorRotation().Yaw),1.25,.001));
    TestTrue(TEXT("Camera and player use the same converted facing"),FMath::IsNearlyZero(FMath::FindDeltaAngleDegrees(Controller->GetControlRotation().Yaw,Player->GetActorRotation().Yaw),.001));
    World->DestroyWorld(false);
    GEngine->DestroyWorldContext(World);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowFootCameraPivot, "WowUnreal.Player.FootCameraPivot",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FIdleWowFootCameraPivot::RunTest(const FString&)
{
    FString DataPath;
    if (!FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath))
    {
        AddError(TEXT("Supply existing -wowdata"));
        return false;
    }
    FMpqManager Mpq;
    if (!Mpq.Initialize(DataPath)) return false;
    const FString ModelPath = TEXT("Character\\Human\\Male\\HumanMale.m2");
    TArray<uint8> ModelBytes, SkinBytes;
    if (!TestTrue(TEXT("Read the stock human male"), Mpq.ReadFile(ModelPath, ModelBytes) &&
            Mpq.ReadFile(TEXT("Character\\Human\\Male\\HumanMale00.skin"), SkinBytes))) return false;
    const auto Model = MakeShared<FM2Data>(FM2Parser::Parse(ModelBytes, SkinBytes));
    if (!TestTrue(TEXT("Human male model parses"), Model->bIsValid)) return false;

    auto* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Test world"), World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    auto* Player = World->SpawnActor<AWowPlayerCharacter>();
    auto* Controller = World->SpawnActor<APlayerController>();
    Controller->Possess(Player);
    const FVector Feet(100, 200, 300);
    Player->ApplyLoginSpawn(Feet, .3f);
    auto* Animation = NewObject<UWowAnimationController>(Player);
    Animation->InitializeRuntime(Player->GetMesh(), Model);
    Player->SetupAnimationController(Animation);
    const FVector DefaultBoom = Player->CameraBoom->GetRelativeLocation();
    const FVector DefaultSocket = Player->CameraBoom->SocketOffset;
    const auto HeightCm = [&]() { return Player->CameraBoom->GetComponentLocation().Z - Feet.Z; };

    Player->UpdatePlayerCameraPivot(true, 2.031f, 1.f);
    TestTrue(TEXT("Human camera uses its attachment height capped by the native collision box"),
        FMath::IsNearlyEqual(HeightCm(), 186.4333, .01));
    TestEqual(TEXT("The model pivot uses world height"), Player->CameraBoom->SocketOffset.Z, 0.0);
    TestEqual(TEXT("The model pivot preserves the preset zoom arm"), Player->CameraBoom->TargetArmLength, 555.f);
    Controller->SetControlRotation(FRotator(60, 30, 0));
    Player->UpdatePlayerCameraPivot(true, 2.1f, 1.f);
    TestTrue(TEXT("Pitch does not move the vertical pivot and the attachment remains the source"),
        FMath::IsNearlyEqual(HeightCm(), 190.0269, .01));

    Player->SetVehicleCamera(999999, 0, nullptr);
    Player->UpdatePlayerCameraPivot(true, 2.031f, 1.f);
    TestTrue(TEXT("Vehicle camera restores both previous offsets"),
        Player->CameraBoom->GetRelativeLocation().Equals(DefaultBoom) && Player->CameraBoom->SocketOffset.Equals(DefaultSocket));
    Player->SetVehicleCamera(0, -1, nullptr);
    Player->UpdatePlayerCameraPivot(true, 2.031f, 1.f);
    TestTrue(TEXT("Dismount restores the character pivot"), FMath::IsNearlyEqual(HeightCm(), 186.4333, .01));
    auto* Mover = World->SpawnActor<AWowPlayerCharacter>();
    Player->SetControlledUnitMovement(Mover);
    Player->UpdatePlayerCameraPivot(true, 2.031f, 1.f);
    TestTrue(TEXT("The controlled unit retains the camera pivot after handoff"),
        (Player->CameraBoom->GetComponentLocation() + Player->CameraBoom->TargetOffset).Equals(Mover->GetActorLocation()));
    Player->SetControlledUnitMovement(nullptr);
    Player->UpdatePlayerCameraPivot(true, 2.031f, 1.f);
    TestTrue(TEXT("Returning control restores the character pivot"), FMath::IsNearlyEqual(HeightCm(), 186.4333, .01));
    Player->UpdatePlayerCameraPivot(false, 0.f, 1.f);
    TestTrue(TEXT("Existing camera geometry is restored when the model pivot is disabled"),
        Player->CameraBoom->GetRelativeLocation().Equals(DefaultBoom) && Player->CameraBoom->SocketOffset.Equals(DefaultSocket));

    Player->GetCharacterMovement()->SetMovementMode(MOVE_Swimming);
    Player->UpdatePlayerCameraPivot(true, 2.031f, 1.f);
    // Stock HumanMale.m2 sequence 42 max Z is 1.68432951, versus 2.12919998 in Stand.
    TestTrue(TEXT("Swimming uses the original swim animation bounds relative to Stand"),
        FMath::IsNearlyEqual(HeightCm(), 145.53987, .01));
    Player->UpdatePlayerCameraPivot(true, 0.6f, 1.f);
    TestTrue(TEXT("A tiny collision height retains the original minimum pivot"), FMath::IsNearlyEqual(HeightCm(), 83.33333, .01));
    Player->GetCharacterMovement()->SetMovementMode(MOVE_Walking);
    Player->UpdatePlayerCameraPivot(true, 2.031f, 1.f);
    TestTrue(TEXT("Leaving the water restores the standing pivot"), FMath::IsNearlyEqual(HeightCm(), 186.4333, .01));

    TArray<uint8> MountBytes, MountSkinBytes;
    if (TestTrue(TEXT("Read the stock Golden Gryphon"), Mpq.ReadFile(TEXT("Creature\\Gryphon\\Gryphon_Mount.m2"), MountBytes) &&
        Mpq.ReadFile(TEXT("Creature\\Gryphon\\Gryphon_Mount00.skin"), MountSkinBytes)))
    {
        auto MountModel = MakeShared<FM2Data>(FM2Parser::Parse(MountBytes, MountSkinBytes));
        auto* MountMesh = NewObject<USkeletalMeshComponent>(Player);
        auto* MountAnimation = NewObject<UWowAnimationController>(Player);
        MountAnimation->InitializeRuntime(MountMesh, MountModel);
        Player->UpdatePlayerCameraPivot(true, 4.f, 1.f, MountAnimation);
        // Stock mount attachment 0 Z is 1.56762099. HumanMale sequence 91 max Z is 1.14937472.
        TestTrue(TEXT("The saddle and the mounted rider animation determine the pivot together"),
            FMath::IsNearlyEqual(HeightCm(), 248.80649, .01));
        Player->UpdatePlayerCameraPivot(true, 2.1f, 1.f, MountAnimation);
        TestTrue(TEXT("The mounted pivot preserves the collision height limit"), FMath::IsNearlyEqual(HeightCm(), 193.33333, .01));

        // The stock Gryphon supplies a zero offset. Exercise a nonzero offset in the same record.
        auto* FlightOffset = MountModel->Events.FindByPredicate([](const FM2Data::FEvent& Event) { return Event.Token == TEXT("$CFM"); });
        if (TestNotNull(TEXT("The stock Golden Gryphon contains the flight camera event"), FlightOffset))
            FlightOffset->Position.Z = 0.75;
        Player->SetFlightPermission(true);
        Player->UpdatePlayerCameraPivot(true, 4.f, .05f, MountAnimation);
        TestTrue(TEXT("The camera eases into a mount's authored flight offset"),
            Player->CameraBoom->SocketOffset.Z > 0.0 && Player->CameraBoom->SocketOffset.Z < 75.0);
        Player->UpdatePlayerCameraPivot(true, 4.f, 1.f, MountAnimation);
        TestEqual(TEXT("A flight camera event lifts the camera along its own up axis"), Player->CameraBoom->SocketOffset.Z, 75.0);
        Player->CameraBoom->TargetArmLength = 100.f;
        Player->UpdatePlayerCameraPivot(true, 4.f, 1.f, MountAnimation);
        TestEqual(TEXT("The closest views keep the model pivot without the flight offset"), Player->CameraBoom->SocketOffset.Z, 0.0);
        Player->SetFlightPermission(false);
        Player->UpdatePlayerCameraPivot(true, 2.031f, 1.f);
        TestTrue(TEXT("Dismount restores standing height at the current zoom"),
            FMath::IsNearlyEqual(HeightCm(), 186.4333, .01) && Player->CameraBoom->TargetArmLength == 100.f);
    }
    World->DestroyWorld(false);
    GEngine->DestroyWorldContext(World);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowGroundCollision, "WowUnreal.Player.RuntimeTerrainFloor",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FIdleWowGroundCollision::RunTest(const FString& Parameters)
{
    UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Test world"), World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    auto Data = MakeUnique<FAdtData>();
    Data->bIsValid = true;
    for (auto& Chunk : Data->Chunks) Chunk.Holes = MAX_uint16;
    auto& Ground = Data->Chunks[136];
    Ground.Holes = 0;
    Ground.IndexX = 8; Ground.IndexY = 8; Ground.WorldZ = 10.0f;
    for (FVector& Normal : Ground.Normals) Normal = FVector(0, 1, 0);
    auto* Tile = World->SpawnActor<AWowTerrainTile>();
    Tile->BuildFromAdtData(*Data, 32, 32, nullptr, nullptr);
    const double Started = FPlatformTime::Seconds();
    ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, World, Started]()
    {
        FHitResult Hit;
        FCollisionQueryParams Query;
        Query.bTraceComplex = true;
        const bool Found = World->LineTraceSingleByChannel(Hit, FVector(-1000, 1000, 2000), FVector(-1000, 1000, 0), ECC_WorldStatic, Query);
        if (!Found && FPlatformTime::Seconds() - Started < 5.0) return false;
        TestTrue(TEXT("Runtime terrain supplies actual ground collision"), Found);
        if (Found) TestTrue(TEXT("Floor height matches ADT, in centimeters"), FMath::IsNearlyEqual(Hit.ImpactPoint.Z, 1000.0, 1.0));
        World->DestroyWorld(false);
        GEngine->DestroyWorldContext(World);
        return true;
    }));
    return true;
}
#endif
