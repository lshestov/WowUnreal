#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkeletalMeshSocket.h"
#include "Components/SkeletalMeshComponent.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "WowPlayerCharacter.h"
#include "WowSkeletalMeshBuilder.h"
#include "WowAnimationController.h"
#include "InputActionValue.h"
#include "WowM2AnimInstance.h"
#include "WowPortraitCameraData.h"
#include "Formats/Dbc/DbcStore.h"
#include "Formats/M2Parser.h"
#include "Formats/M2Types.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowPortraitCameraParser,"WowUnreal.Rendering.PortraitCameraParser",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FIdleWowPortraitCameraParser::RunTest(const FString&)
{
    // 12340 MD20 header, two 100-byte records and one spline-array/key pair.
    TArray<uint8> Bytes; Bytes.SetNumZeroed(548);
    TArray<uint8> Skin; Skin.SetNumZeroed(48); const uint32 SkinMagic=0x4E494B53; FMemory::Memcpy(Skin.GetData(),&SkinMagic,4);
    const auto U32=[&](int32 At,uint32 V) {FMemory::Memcpy(Bytes.GetData()+At,&V,4);};
    const auto F32=[&](int32 At,float V) {FMemory::Memcpy(Bytes.GetData()+At,&V,4);};
    U32(0,0x3032444D); U32(4,264); U32(272,2); U32(276,304);
    U32(304,1); F32(308,.7f); F32(340,4);
    U32(404,0); F32(408,PI/4); F32(440,.6f); F32(448,1.9f); F32(472,.1f); F32(480,1.8f);
    U32(432,1); U32(436,504); U32(504,1); U32(508,512); F32(512,.2f);
    const auto Parsed=FM2Parser::Parse(Bytes,Skin);
    TestTrue(TEXT("Camera-only fixture parses"),Parsed.bIsValid);
    if(TestEqual(TEXT("Camera stride is exactly 100 bytes"),Parsed.Cameras.Num(),2))
    {
        TestEqual(TEXT("Portrait type follows the preceding character camera"),Parsed.Cameras[1].Type,0);
        TestTrue(TEXT("First spline value is added to its base pivot"),Parsed.Cameras[1].Position.Equals(FVector(.8,0,1.9),.0001));
        TestTrue(TEXT("Target pivot has its own track"),Parsed.Cameras[1].Target.Equals(FVector(.1,0,1.8),.0001));
        TestTrue(TEXT("HumanMale's 45-degree M2 angle projects to 31.82 degrees on the square portrait"),FMath::IsNearlyEqual(Parsed.Cameras[1].HorizontalFovDegrees(1.f),31.819805f,.0001f));
        TestTrue(TEXT("Widescreen model views retain their own horizontal FOV"),FMath::IsNearlyEqual(Parsed.Cameras[1].HorizontalFovDegrees(16.f/9.f),38.228477f,.0001f));
    }
    U32(436,MAX_uint32);
    const auto BrokenTrack=FM2Parser::Parse(Bytes,Skin);
    TestTrue(TEXT("Out-of-file optional spline keeps the finite base camera"),BrokenTrack.Cameras.Num()==2 && BrokenTrack.Cameras[1].Position.Equals(FVector(.6,0,1.9),.0001));
    U32(276,MAX_uint32);
    TestEqual(TEXT("Out-of-file camera array is rejected without allocation"),FM2Parser::Parse(Bytes,Skin).Cameras.Num(),0);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowRuntimeAnimations, "WowUnreal.Animation.RuntimePlayback",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FIdleWowRuntimeAnimations::RunTest(const FString& Parameters)
{
    UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    auto Data = MakeShared<FM2Data>();
    // Original bone order intentionally differs from UE's parent-first order.
    Data->Bones.SetNum(3);
    Data->Bones[0].ParentBone = 2;
    Data->Bones[0].KeyBoneId = 6;
    Data->Bones[0].PivotPoint = FVector(1, 0, 0);
    Data->Bones[1].ParentBone = 0;
    Data->Bones[2].ParentBone = -1;
    Data->Vertices.SetNum(3);
    Data->Vertices[1].Position = FVector(1, 0, 0);
    Data->Vertices[2].Position = FVector(0, 0, 1);
    for (auto& V : Data->Vertices) { V.BoneWeights[0] = 255; V.Normal = FVector(0, 1, 0); }
    Data->Indices = {0, 1, 2};
    Data->BoundingBox = FBox(FVector::ZeroVector, FVector(1, 1, 1));
    Data->Cameras.Add({1,.6f,FVector(10,0,2),FVector(0,0,2)});
    Data->Cameras.Add({0,PI/4,FVector(.6,-.4,1.9),FVector(.06,.03,1.86)});
    for (int32 Id : {0, 1, 4, 5, 13, 25, 28, 37, 38, 39, 40, 16, 19, 69})
    {
        FM2AnimationData Clip;
        Clip.AnimationId = Id;
        Clip.Duration = Id == 16 ? 1 : 1000;
        Clip.MoveSpeed = Id == 5 ? 7.0f : Id == 4 ? 2.5f : 0;
        Clip.BoneTracks.SetNum(3);
        auto& Track = Clip.BoneTracks[0];
        Track.TransTimestamps = {0, 100, 1000};
        Track.TransValues = {FVector::ZeroVector, FVector(10, 0, 0), FVector::ZeroVector};
        if (Id==0) Track.TransValues[0].Z=-.25f; // Stand lowers the head relative to the bind pose.
        Track.RotTimestamps = {0, 1000};
        Track.RotValues = {FQuat::Identity, FQuat(FVector::UpVector, PI / 2)};
        Data->AnimationTracks.Add(MoveTemp(Clip));
    }
    auto* Skeleton = FWowSkeletalMeshBuilder::CreateSkeleton(*Data, TEXT("AnimationTest"));
    auto* Mesh = FWowSkeletalMeshBuilder::CreateSkeletalMesh(*Data, Skeleton, TEXT("AnimationTest"), nullptr, nullptr, nullptr, nullptr, true);
    const auto* Portrait=Cast<UWowPortraitCameraData>(Mesh->GetAssetUserDataOfClass(UWowPortraitCameraData::StaticClass()));
    if(TestNotNull(TEXT("Runtime skeletal asset retains the portrait camera rather than the character-info camera"),Portrait))
    {
        TestTrue(TEXT("Authored camera changes model axes and metres exactly once"),Portrait->Position.Equals(FVector(-40,60,190),.001));
        TestTrue(TEXT("Authored portrait target retains its independent pivot"),Portrait->Target.Equals(FVector(3,6,186),.001));
        TestTrue(TEXT("Captured portraits retain the square render target's horizontal FOV"),FMath::IsNearlyEqual(Portrait->SquareFovDegrees,31.819805f,.0001f));
        TestTrue(TEXT("Camera 1 keeps its own pose and original FOV until the paper doll aspect is known"),
            Portrait->PaperDollPosition.Equals(FVector(0,1000,200),.001) &&
            Portrait->PaperDollTarget.Equals(FVector(0,0,200),.001) &&
            FMath::IsNearlyEqual(Portrait->PaperDollFov,.6f,.0001f));
    }
    auto* Player = World->SpawnActor<AWowPlayerCharacter>();
    Player->GetMesh()->SetSkeletalMesh(Mesh);
    TestTrue(TEXT("Runtime portrait head socket is discoverable through the component socket cache"),
        Player->GetMesh()->DoesSocketExist(TEXT("WowPortraitHead")));
    if(const auto* Socket=Mesh->FindSocket(TEXT("WowPortraitHead")))
        TestEqual(TEXT("Portrait socket retains the original M2 bone name after parent-first remapping"),
            Socket->BoneName, FWowSkeletalMeshBuilder::GetBoneName(0));
    auto* Controller = NewObject<UWowAnimationController>(Player);
    Controller->InitializeRuntime(Player->GetMesh(), Data);
    auto* Instance = Controller->GetRuntimeInstance();
    if (!TestNotNull(TEXT("Native animation instance, without editor sequence generation"), Instance))
    {
        World->DestroyWorld(false); GEngine->DestroyWorldContext(World); return false;
    }
    const int32 Bone = Mesh->GetRefSkeleton().FindBoneIndex(FWowSkeletalMeshBuilder::GetBoneName(0));
    Instance->NativeUpdateAnimation(0.55f);
    const auto& Stand=Instance->GetPortraitStandPose();
    TestTrue(TEXT("The portrait baseline samples the first Stand key independently of live playback"),
        Stand.IsValidIndex(Bone) && Stand[Bone].GetTranslation().Equals(Mesh->GetRefSkeleton().GetRefBonePose()[Bone].GetTranslation()+FVector(0,0,-25),.01));
    TArray<FTransform> Pose;
    Instance->SampleLocalPose(Pose);
    TestTrue(TEXT("Nonuniform timestamps are interpolated in milliseconds, with mapped local pivot"),
        FMath::IsNearlyEqual(Pose[Bone].GetTranslation().Y, 600.0, 0.01));
    TestTrue(TEXT("Quaternion basis reflection is normalized"), Pose[Bone].GetRotation().IsNormalized());
    TestTrue(TEXT("Rotation follows elapsed time, rather than key index"),
        FMath::IsNearlyEqual(Pose[Bone].GetRotation().GetAngle(), 0.55 * PI / 2, 0.001)
        || FMath::IsNearlyEqual(Pose[Bone].GetRotation().GetAngle(), 2 * PI - 0.55 * PI / 2, 0.001));
    TestTrue(TEXT("Missing track keeps the child reference transform"), Pose[2].Equals(Mesh->GetRefSkeleton().GetRefBonePose()[2]));
    TestFalse(TEXT("Missing animation is reported, allowing a real fallback"), Instance->PlayM2Animation(65535, true));
    Instance->NativeUpdateAnimation(1.0f);
    TestTrue(TEXT("Loop wraps by clip duration"), FMath::IsNearlyEqual(Instance->GetM2Time(), 0.55f, 0.0001f));
    Instance->PlayM2Animation(5, false);
    TArray<FTransform> Blended;
    Instance->SampleLocalPose(Blended);
    TestTrue(TEXT("State transition starts at the previous pose"), Blended[Bone].Equals(Pose[Bone], 0.01));
    Instance->NativeUpdateAnimation(2.0f);
    TestEqual(TEXT("One-shot clamps at final frame"), Instance->GetM2Time(), 1.0f);

    auto* Movement = Player->GetCharacterMovement();
    Player->ApplyServerSpeeds(7.f,2.5f,4.5f);
    Player->OnMove(FInputActionValue(FVector2D(0,-1)));
    TestFalse(TEXT("Reverse input preserves facing instead of turning into the movement vector"),Movement->bOrientRotationToMovement);
    TestEqual(TEXT("Backpedalling uses the authoritative run-back speed"),Movement->MaxWalkSpeed,450.f);
    Player->ApplyServerSpeeds(3.5f,1.25f,2.25f);
    TestEqual(TEXT("A server speed change applies while reverse input is held"),Movement->MaxWalkSpeed,225.f);
    Player->OnToggleWalk();
    TestEqual(TEXT("Backpedalling in walking mode retains walking speed"),Movement->MaxWalkSpeed,125.f);
    Player->OnToggleWalk();
    Player->OnMove(FInputActionValue(FVector2D::ZeroVector));
    TestTrue(TEXT("Completed or cancelled input restores forward orientation"),Movement->bOrientRotationToMovement);
    TestEqual(TEXT("Releasing reverse input restores the current server run speed"),Movement->MaxWalkSpeed,350.f);
    Player->OnMove(FInputActionValue(FVector2D(1,0)));
    TestEqual(TEXT("Sideways input preserves the server run speed"),Movement->MaxWalkSpeed,350.f);
    TestFalse(TEXT("Strafing preserves the character's facing"),Movement->bOrientRotationToMovement);
    TestEqual(TEXT("Sideways input reports only strafe"),Player->GetHorizontalMovementInputFlags(),WowMovementFlags::STRAFE_RIGHT);
    Player->OnMove(FInputActionValue(FVector2D(-1,-1)));
    TestEqual(TEXT("Diagonal input reports both directions"),Player->GetHorizontalMovementInputFlags(),
        WowMovementFlags::BACKWARD | WowMovementFlags::STRAFE_LEFT);
    Player->OnMove(FInputActionValue(FVector2D(0,1)));
    TestEqual(TEXT("Forward input preserves the server run speed"),Movement->MaxWalkSpeed,350.f);
    Player->OnMove(FInputActionValue(FVector2D::ZeroVector));
    TestEqual(TEXT("Input completion clears all movement directions"),Player->GetHorizontalMovementInputFlags(),0u);
    Player->OnMove(FInputActionValue(FVector2D(0,-1)));
    Player->ClearHorizontalMovementInput();
    TestEqual(TEXT("Input flushing also clears active movement directions"),Player->GetHorizontalMovementInputFlags(),0u);
    Player->ApplyServerSpeeds(7.f,2.5f,4.5f);
    Movement->SetMovementMode(MOVE_Walking);
    Movement->Velocity = FVector(700, 0, 0);
    Player->ApplyServerSpeeds(3.5f, 2.5f, 4.5f, 4.722f, 2.5f);
    TestEqual(TEXT("Daze clamps moving ground velocity immediately"), Movement->Velocity.Size2D(), 350.0);
    TestEqual(TEXT("A run-only order keeps the independent swim cap"), Movement->MaxSwimSpeed, 4.722f * 100.f);
    Controller->UpdateLocalPlayerState(Player, false);
    TestEqual(TEXT("Dazed running keeps the Run gait"), Instance->GetM2AnimationId(), 5);
    Player->ApplyServerSpeeds(7.f, 2.5f, 4.5f);
    TestEqual(TEXT("Expiring Daze restores the run cap"), Movement->MaxWalkSpeed, 700.f);
    Controller->UpdateLocalPlayerState(Player, true);
    TestEqual(TEXT("Walking toggle uses Walk"), Instance->GetM2AnimationId(), 4);
    Movement->Velocity = -Player->GetActorForwardVector()*450.f;
    Controller->UpdateLocalPlayerState(Player,false);
    TestEqual(TEXT("Actual reverse movement selects Walkbackwards"),Instance->GetM2AnimationId(),13);
    Controller->UpdateLocalPlayerState(Player,true);
    TestEqual(TEXT("Walking mode cannot change backpedalling into a forward gait"),Instance->GetM2AnimationId(),13);
    Movement->Velocity = FVector::ZeroVector;
    Controller->UpdateLocalPlayerState(Player, false);
    TestEqual(TEXT("Stopping returns to Stand"), Instance->GetM2AnimationId(), 0);
    Movement->SetMovementMode(MOVE_Falling);
    Movement->Velocity = FVector(0, 0, 400);
    Controller->UpdateLocalPlayerState(Player, false);
    TestEqual(TEXT("Jump starts with takeoff"), Instance->GetM2AnimationId(), 37);
    TestFalse(TEXT("Takeoff does not lock out falling or landing"), Controller->IsPlayingOneShot());
    Movement->Velocity.Z = -100;
    Instance->NativeUpdateAnimation(1.f);
    Controller->UpdateLocalPlayerState(Player, false);
    TestEqual(TEXT("Descending through an ordinary jump keeps the airborne jump pose"), Instance->GetM2AnimationId(), 38);
    Movement->SetMovementMode(MOVE_Walking);
    Movement->Velocity = FVector::ZeroVector;
    Controller->UpdateLocalPlayerState(Player, false);
    TestEqual(TEXT("Landing plays the landing clip"), Instance->GetM2AnimationId(), 39);
    Movement->Velocity=Player->GetActorForwardVector()*700.f;
    Controller->UpdateLocalPlayerState(Player,false);
    TestEqual(TEXT("Starting movement interrupts the remaining landing recovery"),Instance->GetM2AnimationId(),5);
    TestFalse(TEXT("Landing cannot leave a locomotion lock after movement resumes"),Controller->IsPlayingOneShot());
    Movement->SetMovementMode(MOVE_Falling);
    Movement->Velocity.Z=400;
    Controller->UpdateLocalPlayerState(Player,false);
    Movement->SetMovementMode(MOVE_Walking);
    Movement->Velocity.Z=0;
    Controller->UpdateLocalPlayerState(Player,false);
    TestEqual(TEXT("A moving landing proceeds straight to the running gait"),Instance->GetM2AnimationId(),5);
    Movement->SetMovementMode(MOVE_Falling);
    Movement->Velocity=FVector(0,0,-1000);
    Controller->UpdateLocalPlayerState(Player,false);
    TestEqual(TEXT("A genuine long fall still uses Fall"),Instance->GetM2AnimationId(),40);
    Movement->SetMovementMode(MOVE_Walking);
    Movement->Velocity=FVector::ZeroVector;
    Controller->UpdateLocalPlayerState(Player,false);
    TestEqual(TEXT("A stationary long-fall landing retains its recovery"),Instance->GetM2AnimationId(),39);
    Controller->PlayAttackAnimation(EWowAnimId::Attack2HL);
    Movement->Velocity=Player->GetActorForwardVector()*700.f;
    Controller->UpdateLocalPlayerState(Player,false);
    TestEqual(TEXT("Movement only interrupts landing, never a melee swing that replaced it"),Instance->GetM2AnimationId(),19);
    Movement->Velocity=FVector::ZeroVector;
    Controller->SetCombatReadyAnimation(EWowAnimId::Ready2HL);
    TestTrue(TEXT("A staff uses the long two-handed attack"), Controller->PlayAttackAnimation(EWowAnimId::Attack2HL));
    TestEqual(TEXT("Weapon swing plays its own track"),Instance->GetM2AnimationId(),19);
    TestFalse(TEXT("An incoming wound cannot interrupt the swing"),Controller->PlayWoundAnimation());
    Controller->UpdateDeathPose();
    TestEqual(TEXT("Death interrupts an ongoing melee swing"), Instance->GetM2AnimationId(),1);
    TestFalse(TEXT("Late combat packets cannot reanimate the corpse"),Controller->PlayWoundAnimation() || Controller->PlayAttackAnimation());
    Instance->NativeUpdateAnimation(2.f);
    Controller->UpdateDeathPose();
    TestEqual(TEXT("A model without a Dead loop holds the last death frame"),Instance->GetM2Time(),Instance->GetM2Duration());
    Controller->RestoreLivingPose();
    Controller->UpdateLocalPlayerState(Player,false,true);
    TestEqual(TEXT("Resurrection restores equipped combat stance"),Instance->GetM2AnimationId(),28);
    TestTrue(TEXT("Combat fallback finds actual unarmed animation"), Controller->PlayAttackAnimation(EWowAnimId::Attack1H));
    TestEqual(TEXT("Unavailable 1H clip does not pretend to play idle"), Instance->GetM2AnimationId(), 16);
    TestTrue(TEXT("Dance can use the same native runtime path"), Controller->PlayAnimationById(EWowAnimId::Dance));

    // Exercise the actual UE evaluation proxy and component bone transforms.
    Player->GetMesh()->TickAnimation(0.25f, false);
    Player->GetMesh()->RefreshBoneTransforms();
    const FTransform Evaluated = Player->GetMesh()->GetBoneSpaceTransforms()[Bone];
    TestFalse(TEXT("Mesh receives the animated pose through the native proxy"),
        Evaluated.Equals(Mesh->GetRefSkeleton().GetRefBonePose()[Bone], 0.001));

    auto* Other = World->SpawnActor<AWowPlayerCharacter>();
    Other->GetMesh()->SetSkeletalMesh(Mesh);
    auto* Copied = NewObject<UWowAnimationController>(Other);
    Copied->InitializeFromController(Other->GetMesh(), Controller);
    TestTrue(TEXT("Player controller transfer preserves runtime clips"), Copied->PlayAnimationById(EWowAnimId::Run));
    Copied->GetRuntimeInstance()->SetM2MovementSpeed(3.5f, 1.0f);
    TestEqual(TEXT("Gait rate follows actual travel speed"), Copied->GetRuntimeInstance()->GetM2PlayRate(), 0.5f);
    FWowMovementInfo Travel;
    Travel.MoveFlags = WowMovementFlags::FORWARD;
    Copied->UpdateAnimationState(Travel, true);
    TestEqual(TEXT("A moving combat NPC runs instead of sliding in a ready stance"), Copied->GetRuntimeInstance()->GetM2AnimationId(), 5);
    Travel.MoveFlags = 0;
    Copied->UpdateAnimationState(Travel, true);
    TestEqual(TEXT("Combat ready is used after stopping"), Copied->GetRuntimeInstance()->GetM2AnimationId(), 25);
    Copied->UpdateAnimationState(Travel, false);
    Travel.MoveFlags=WowMovementFlags::BACKWARD;
    Copied->UpdateAnimationState(Travel,false);
    TestEqual(TEXT("A remote player's BACKWARD flag selects the same reverse gait"),Copied->GetRuntimeInstance()->GetM2AnimationId(),13);
    Travel.MoveFlags=0;
    Copied->UpdateAnimationState(Travel,false);
    TestNotEqual(TEXT("Each character owns an independent playback instance"), Copied->GetRuntimeInstance(), Instance);
    Other->SetupAnimationController(Copied);
    Other->GetCharacterMovement()->SetMovementMode(MOVE_Walking);
    Other->GetCharacterMovement()->Velocity = FVector::ZeroVector;
    Copied->PlayAttackAnimation();
    const double Started = FPlatformTime::Seconds();
    ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, World, Other, Copied, Started]()
    {
        if (Copied->IsPlayingOneShot() && FPlatformTime::Seconds() - Started < 2.0) return false;
        Copied->UpdateLocalPlayerState(Other);
        TestEqual(TEXT("One-shot completion returns to idle even when movement state stayed idle"),
            Copied->GetRuntimeInstance()->GetM2AnimationId(), 0);
        World->DestroyWorld(false);
        GEngine->DestroyWorldContext(World);
        return true;
    }));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowPlayerFlightLocomotion, "WowUnreal.Animation.PlayerFlightLocomotion",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowPlayerFlightLocomotion::RunTest(const FString&)
{
    using namespace WowMovementFlags;
    auto* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Flight test world"), World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    ON_SCOPE_EXIT { World->DestroyWorld(false); GEngine->DestroyWorldContext(World); };

    auto Data = MakeShared<FM2Data>();
    Data->Bones.SetNum(1);
    Data->Bones[0].ParentBone = -1;
    Data->Vertices.SetNum(3);
    Data->Vertices[1].Position = FVector(1, 0, 0);
    Data->Vertices[2].Position = FVector(0, 0, 1);
    for (auto& Vertex : Data->Vertices)
    {
        Vertex.BoneWeights[0] = 255;
        Vertex.Normal = FVector(0, 1, 0);
    }
    Data->Indices = {0, 1, 2};
    Data->BoundingBox = FBox(FVector::ZeroVector, FVector(1, 1, 1));
    for (const int32 Id : {0, 5, 37, 38, 39, 40, 41, 42, 43, 44, 45, 51})
    {
        auto& Clip = Data->AnimationTracks.AddDefaulted_GetRef();
        Clip.AnimationId = Id;
        Clip.Duration = 1000;
        Clip.BoneTracks.SetNum(1);
        auto& Track = Clip.BoneTracks[0];
        Track.TransTimestamps = {0, 1000};
        Track.TransValues = {FVector::ZeroVector, FVector(0, 0, 0.1)};
    }
    auto* Skeleton = FWowSkeletalMeshBuilder::CreateSkeleton(*Data, TEXT("PlayerFlightLocomotion"));
    auto* Mesh = FWowSkeletalMeshBuilder::CreateSkeletalMesh(*Data, Skeleton, TEXT("PlayerFlightLocomotion"),
        nullptr, nullptr, nullptr, nullptr, true);
    if (!TestNotNull(TEXT("Synthetic model contains ground, fall, air and spell sequences"), Mesh)) return false;

    auto* Player = World->SpawnActor<AWowPlayerCharacter>();
    auto* Peer = World->SpawnActor<AWowPlayerCharacter>(FVector(1000, 0, 100), FRotator::ZeroRotator);
    if (!TestNotNull(TEXT("Local player"), Player) || !TestNotNull(TEXT("Remote player"), Peer)) return false;
    const auto MakeAnimation = [&](AWowPlayerCharacter* Character)
    {
        auto* Animation = NewObject<UWowAnimationController>(Character);
        Character->GetMesh()->SetSkeletalMesh(Mesh);
        Animation->InitializeRuntime(Character->GetMesh(), Data);
        return Animation;
    };
    auto* Local = MakeAnimation(Player);
    auto* Remote = MakeAnimation(Peer);
    if (!TestNotNull(TEXT("Local playback"), Local->GetRuntimeInstance())
        || !TestNotNull(TEXT("Remote playback"), Remote->GetRuntimeInstance())) return false;

    auto* Movement = Player->GetCharacterMovement();
    const auto CheckLocal = [&](const TCHAR* Description, uint32 Flags, FVector Velocity, int32 Expected)
    {
        const FTransform Before = Player->GetActorTransform();
        Movement->Velocity = Velocity;
        Local->UpdateLocalPlayerState(Player, false, false, int32(Flags));
        TestEqual(Description, Local->GetRuntimeInstance()->GetM2AnimationId(), Expected);
        TestTrue(TEXT("Updating the local pose preserves the player's position and velocity"),
            Player->GetActorTransform().Equals(Before) && Movement->Velocity.Equals(Velocity));
    };
    FWowMovementInfo Wire;
    Wire.Position = FVector(10, 20, 30);
    const auto CheckPeer = [&](const TCHAR* Description, uint32 Flags, int32 Expected,
                               bool bUsePlayerFlight = true, bool bCasting = false)
    {
        Wire.MoveFlags = Flags;
        const FTransform Before = Peer->GetActorTransform();
        Remote->UpdateAnimationState(Wire, false, bCasting, bUsePlayerFlight);
        TestEqual(Description, Remote->GetRuntimeInstance()->GetM2AnimationId(), Expected);
        TestTrue(TEXT("Updating a replicated pose preserves its placement and movement flags"),
            Peer->GetActorTransform().Equals(Before) && Wire.Position.Equals(FVector(10, 20, 30)) && Wire.MoveFlags == Flags);
    };

    Movement->SetMovementMode(MOVE_Walking);
    Player->SetFlightPermission(true);
    CheckLocal(TEXT("Permission keeps the grounded idle"), CAN_FLY, FVector::ZeroVector, 0);
    CheckLocal(TEXT("Permission keeps the grounded run"), CAN_FLY | FORWARD, FVector(700, 0, 0), 5);
    CheckPeer(TEXT("Received CAN_FLY keeps the grounded idle"), CAN_FLY, 0);
    CheckPeer(TEXT("Received CAN_FLY keeps the grounded run"), CAN_FLY | FORWARD, 5);
    CheckPeer(TEXT("The mount and seat fallback does not opt into player flight"), FLYING | FORWARD, 5, false);

    Player->Jump();
    if (!TestTrue(TEXT("Native takeoff starts actual personal flight"), Player->IsPlayerFlying())) return false;
    constexpr uint32 Flight = CAN_FLY | FLYING;
    CheckLocal(TEXT("Hover uses SwimIdle"), Flight, FVector::ZeroVector, 41);
    CheckLocal(TEXT("Pure ascent is idle even with residual planar velocity"), Flight | ASCENDING, FVector(25, 0, 900), 41);
    CheckLocal(TEXT("Pure descent remains idle"), Flight | DESCENDING, FVector(0, 0, -900), 41);
    CheckLocal(TEXT("Forward with ascent selects Swim"), Flight | FORWARD | ASCENDING, FVector(600, 0, 700), 42);
    CheckLocal(TEXT("A forward command with a vertical view still selects Swim"), Flight | FORWARD, FVector(0, 0, 900), 42);
    CheckLocal(TEXT("Left takes precedence over simultaneous forward"), Flight | FORWARD | STRAFE_LEFT, FVector(600, -600, 0), 43);
    CheckLocal(TEXT("Strafe right selects SwimRight"), Flight | STRAFE_RIGHT, FVector(0, 900, 0), 44);
    CheckLocal(TEXT("Backwards with descent selects SwimBackward"), Flight | BACKWARD | DESCENDING, FVector(-600, 0, -900), 45);
    CheckLocal(TEXT("Unrelated MOVE_Flying uses the existing fallback"), 0, FVector(700, 0, 0), 5);

    CheckPeer(TEXT("Remote hover uses SwimIdle"), Flight, 41);
    CheckPeer(TEXT("Remote ascent without horizontal flags uses SwimIdle"), Flight | ASCENDING, 41);
    CheckPeer(TEXT("Remote descent without horizontal flags uses SwimIdle"), Flight | DESCENDING, 41);
    CheckPeer(TEXT("Remote forward with descent"), Flight | FORWARD | DESCENDING, 42);
    CheckPeer(TEXT("Remote left strafe with forward"), Flight | STRAFE_LEFT | FORWARD, 43);
    CheckPeer(TEXT("Remote right strafe"), Flight | STRAFE_RIGHT, 44);
    CheckPeer(TEXT("Remote backwards"), Flight | BACKWARD, 45);
    CheckPeer(TEXT("Explicit cast pose keeps its priority"), Flight | FORWARD, 51, true, true);
    CheckPeer(TEXT("The flight pose resumes after casting"), Flight, 41);
    CheckPeer(TEXT("Real swimming still animates pure ascent"), SWIMMING | ASCENDING, 42);
    CheckPeer(TEXT("A swimming snapshot retains priority if flight also appears"), SWIMMING | FLYING | ASCENDING, 42);
    CheckPeer(TEXT("A falling report wins over the previous flight flag"), FLYING | FALLING_FAR, 40);

    Player->SetFlightPermission(false);
    CheckLocal(TEXT("Removing flight permission returns to Fall"), 0, FVector(0, 0, -900), 40);
    Movement->SetMovementMode(MOVE_Walking);
    CheckLocal(TEXT("Fall to ground plays the existing landing sequence"), 0, FVector::ZeroVector, 39);
    CheckLocal(TEXT("Ground movement recovers the normal run"), 0, FVector(700, 0, 0), 5);
    Movement->SetMovementMode(MOVE_Swimming);
    CheckLocal(TEXT("Actual swimming with vertical velocity still uses Swim"), 0, FVector(0, 0, 500), 42);

    // Keep the installed DBC intact after the fixture. The miniature table deliberately
    // exercises a valid fallback, an unavailable clip outside the table and a cycle.
    auto& AnimationData = FDbcStore::Get().AnimationData();
    FAnimationDataDbc OriginalAnimationData = MoveTemp(AnimationData);
    ON_SCOPE_EXIT { AnimationData = MoveTemp(OriginalAnimationData); };
    const uint32 Rows[][8] = {
        {42, 0, 0, 0, 0, 42, 42, 0},
        {43, 0, 0, 0, 0, 42, 43, 0},
        {44, 0, 0, 0, 0, 45, 44, 0},
        {45, 0, 0, 0, 0, 44, 45, 0},
    };
    const uint32 Header[] = {0x43424457, UE_ARRAY_COUNT(Rows), 8, sizeof(Rows[0]), 1};
    TArray<uint8> TableBytes;
    TableBytes.Append(reinterpret_cast<const uint8*>(Header), sizeof(Header));
    TableBytes.Append(reinterpret_cast<const uint8*>(Rows), sizeof(Rows));
    TableBytes.Add(0);
    FDbcParser TableParser;
    if (!TestTrue(TEXT("Load the deterministic animation fallback table"),
        TableParser.Parse(TableBytes) && AnimationData.Load(TableParser))) return false;

    const auto Partial = MakeShared<FM2Data>(*Data);
    Partial->AnimationTracks.RemoveAll([](const FM2AnimationData& Clip)
        { return Clip.AnimationId == 41 || (Clip.AnimationId >= 43 && Clip.AnimationId <= 45); });
    Local->InitializeRuntime(Player->GetMesh(), Partial);
    Remote->InitializeRuntime(Peer->GetMesh(), Partial);
    Movement->SetMovementMode(MOVE_Walking);
    Player->SetFlightPermission(true);
    CheckLocal(TEXT("The partial model can play its normal run before takeoff"), CAN_FLY | FORWARD, FVector(700, 0, 0), 5);
    Player->Jump();
    if (!TestTrue(TEXT("The partial model is airborne"), Player->IsPlayerFlying())) return false;
    CheckLocal(TEXT("Missing hover without a DBC entry clears the old run to Stand"), Flight, FVector::ZeroVector, 0);
    CheckLocal(TEXT("A present directional fallback wins over the neutral default"),
        Flight | STRAFE_LEFT, FVector(0, -900, 0), 42);
    CheckLocal(TEXT("A cyclic directional fallback reaches Stand"), Flight | STRAFE_RIGHT, FVector(0, 900, 0), 0);
    Local->GetRuntimeInstance()->NativeUpdateAnimation(.25f);
    CheckLocal(TEXT("Polling the same missing direction keeps Stand"), Flight | STRAFE_RIGHT, FVector(0, 900, 0), 0);
    TestTrue(TEXT("Polling a resolved fallback does not restart its clock"),
        Local->GetRuntimeInstance()->GetM2Time() > .15f);

    CheckPeer(TEXT("Actual swimming still picks its present vertical-motion clip"), SWIMMING | ASCENDING, 42);
    Remote->GetRuntimeInstance()->NativeUpdateAnimation(.25f);
    CheckPeer(TEXT("Entering flight with the same available clip keeps it playing"), Flight | FORWARD, 42);
    TestTrue(TEXT("A medium change does not restart an available shared clip"),
        Remote->GetRuntimeInstance()->GetM2Time() > .15f);
    CheckPeer(TEXT("The partial model can also hover on the neutral default"), Flight, 0);
    CheckPeer(TEXT("The remote directional fallback also uses the present DBC clip"), Flight | STRAFE_LEFT, 42);

    const auto NoStand = MakeShared<FM2Data>(*Partial);
    NoStand->AnimationTracks.RemoveAll([](const FM2AnimationData& Clip)
        { return Clip.AnimationId == 0 || Clip.AnimationId == 42; });
    Remote->InitializeRuntime(Peer->GetMesh(), NoStand);
    CheckPeer(TEXT("A model with neither flight clips nor Stand can still run"), CAN_FLY | FORWARD, 5);
    CheckPeer(TEXT("The last resort is the neutral reference pose rather than the old run"), Flight, INDEX_NONE);
    Remote->GetRuntimeInstance()->NativeUpdateAnimation(.25f);
    CheckPeer(TEXT("The reference fallback remains stable"), Flight | DESCENDING, INDEX_NONE);
    TArray<FTransform> Pose;
    Remote->GetRuntimeInstance()->SampleLocalPose(Pose);
    const auto& Reference = Mesh->GetRefSkeleton().GetRefBonePose();
    TestTrue(TEXT("Reference fallback samples the model's neutral bone transform after blending"),
        Pose.IsValidIndex(0) && Reference.IsValidIndex(0) && Pose[0].Equals(Reference[0]));
    CheckPeer(TEXT("Returning to land resolves an available clip after reference fallback"), CAN_FLY | FORWARD, 5);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowSpellLayers,"WowUnreal.Animation.SpellLayers",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FIdleWowSpellLayers::RunTest(const FString&)
{
    UWorld* World=UWorld::CreateWorld(EWorldType::Game,false);
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    auto Data=MakeShared<FM2Data>(); Data->Bones.SetNum(5);
    // Torso and feet are interleaved in M2 order; the skeleton is remapped by UE.
    Data->Bones[0].ParentBone=3; Data->Bones[0].KeyBoneId=4;
    Data->Bones[1].ParentBone=0;
    Data->Bones[2].ParentBone=3;
    Data->Bones[3].ParentBone=-1;
    Data->Bones[4].ParentBone=0; Data->Bones[4].KeyBoneId=6;
    Data->Vertices.SetNum(3); Data->Vertices[1].Position=FVector(1,0,0); Data->Vertices[2].Position=FVector(0,0,1);
    for(auto& V:Data->Vertices) {V.BoneWeights[0]=255; V.Normal=FVector(0,1,0);}
    Data->Indices={0,1,2}; Data->BoundingBox=FBox(FVector::ZeroVector,FVector(1,1,1));
    for(int32 Id:{0,1,5,52,54,125})
    {
        FM2AnimationData Clip; Clip.AnimationId=Id; Clip.Duration=Id==54?300:1000; Clip.MoveSpeed=Id==5?7:0;
        Clip.BoneTracks.SetNum(5);
        auto& Torso=Clip.BoneTracks[0]; Torso.RotTimestamps={0}; Torso.RotValues={FQuat(FVector::UpVector,Id==52?.8f:Id==125?1.2f:Id==54?.6f:.1f)};
        auto& Foot=Clip.BoneTracks[2]; Foot.TransTimestamps={0,1000};
        Foot.TransValues={FVector::ZeroVector,FVector(Id==5?2:20,0,0)};
        Data->AnimationTracks.Add(MoveTemp(Clip));
    }
    auto* Skeleton=FWowSkeletalMeshBuilder::CreateSkeleton(*Data,TEXT("SpellLayerTest"));
    auto* Mesh=FWowSkeletalMeshBuilder::CreateSkeletalMesh(*Data,Skeleton,TEXT("SpellLayerTest"),nullptr,nullptr,nullptr,nullptr,true);
    auto* Player=World->SpawnActor<AWowPlayerCharacter>(); Player->GetMesh()->SetSkeletalMesh(Mesh);
    auto* Controller=NewObject<UWowAnimationController>(Player); Controller->InitializeRuntime(Player->GetMesh(),Data);
    auto* Runtime=Controller->GetRuntimeInstance();
    if(TestNotNull(TEXT("Runtime spell-layer fixture initializes"),Runtime))
    {
        const int32 Foot=Mesh->GetRefSkeleton().FindBoneIndex(FWowSkeletalMeshBuilder::GetBoneName(2));
        const int32 Torso=Mesh->GetRefSkeleton().FindBoneIndex(FWowSkeletalMeshBuilder::GetBoneName(0));
        TestEqual(TEXT("Only spine descendants belong to the torso mask after bone remapping"),Runtime->GetSpellTorsoBoneCount(),3);
        Runtime->PlayM2Animation(5,true); Runtime->SetM2MovementSpeed(14,1); Runtime->NativeUpdateAnimation(.2f);
        TArray<FTransform> Before,Started,Mixed,Base;
        Runtime->SampleLocalPose(Before); Runtime->PlayM2SpellAnimation(INDEX_NONE,52,true); Runtime->SampleLocalPose(Started);
        TestTrue(TEXT("Spell transition begins at the previous composed pose"),Before[Torso].Equals(Started[Torso],.001));
        Runtime->NativeUpdateAnimation(.2f); Runtime->SampleLocalPose(Mixed);
        TestTrue(TEXT("Spell clock is independent of the doubled locomotion rate"),FMath::IsNearlyEqual(Runtime->GetM2SpellTime(),.2f,.001f) && FMath::IsNearlyEqual(Runtime->GetM2Time(),.8f,.001f));
        Runtime->StopM2SpellAnimation(true); Runtime->SampleLocalPose(Base);
        TestTrue(TEXT("Moving feet keep the locomotion clip, not spell leg keys"),Mixed[Foot].Equals(Base[Foot],.001));
        TestFalse(TEXT("Torso receives the spell pose while feet keep moving"),Mixed[Torso].Equals(Base[Torso],.001));
        Runtime->PlayM2SpellAnimation(INDEX_NONE,52,true); Runtime->NativeUpdateAnimation(.2f); Runtime->SampleLocalPose(Before);
        Runtime->PlayM2Animation(0,true); Runtime->SampleLocalPose(Started);
        TestTrue(TEXT("Stopping movement blends into the stationary spell stance without a leg snap"),Before[Foot].Equals(Started[Foot],.001));
        Runtime->NativeUpdateAnimation(.2f); Runtime->PlayM2Animation(5,true); Runtime->NativeUpdateAnimation(.2f);
        Runtime->PlayM2SpellAnimation(54,125,true); Runtime->NativeUpdateAnimation(.5f);
        TestTrue(TEXT("Large frame delta crosses the intro and retains elapsed hold time"),Runtime->GetM2SpellAnimationId()==125 && FMath::IsNearlyEqual(Runtime->GetM2SpellTime(),.2f,.001f));
        Runtime->StopM2SpellAnimation(); Runtime->NativeUpdateAnimation(.2f);
        TestFalse(TEXT("Stopping drains the layer without replacing locomotion"),Runtime->HasM2SpellAnimation());
        TestEqual(TEXT("Run remains active after spell cleanup"),Runtime->GetM2AnimationId(),5);
        Runtime->PlayM2SpellAnimation(65535,125,true);
        TestEqual(TEXT("Missing intro falls back to an available hold"),Runtime->GetM2SpellAnimationId(),125);
        Runtime->PlayM2SpellAnimation(54,65535,true); Runtime->NativeUpdateAnimation(.6f);
        TestFalse(TEXT("Intro-only kit terminates rather than inventing a hold"),Runtime->HasM2SpellAnimation());
        TestFalse(TEXT("Unavailable intro and hold are reported"),Runtime->PlayM2SpellAnimation(65535,65534,true));
        Runtime->PlayM2SpellAnimation(54,125,true); Runtime->NativeUpdateAnimation(.1f);
        Runtime->StopM2SpellAnimation(); Runtime->NativeUpdateAnimation(1.f);
        TestFalse(TEXT("Cancelled intro never activates its queued hold later"),Runtime->HasM2SpellAnimation());
        Runtime->PlayM2SpellAnimation(INDEX_NONE,54,false); Runtime->NativeUpdateAnimation(.2f);
        TestTrue(TEXT("Release is active before the one-shot ends"),Runtime->GetM2SpellAnimationId()==54 && !Runtime->IsM2SpellLooping());
        Runtime->NativeUpdateAnimation(.3f);
        TestFalse(TEXT("Release fades away after one authored clip"),Runtime->HasM2SpellAnimation());
        Runtime->PlayM2SpellAnimation(INDEX_NONE,52,true); Controller->PlayAnimationById(EWowAnimId::Death,false);
        TestTrue(TEXT("Death immediately removes the spell pose and plays the death clip"),!Runtime->HasM2SpellAnimation() && Runtime->GetM2AnimationId()==1);
        Data->Bones[0].KeyBoneId=-1; Data->Bones[4].KeyBoneId=-1;
        Runtime->InitializeModel(Data); Runtime->PlayM2Animation(5,true); Runtime->NativeUpdateAnimation(.2f);
        Runtime->PlayM2SpellAnimation(INDEX_NONE,52,true); Runtime->NativeUpdateAnimation(.2f); Runtime->SampleLocalPose(Mixed);
        Runtime->StopM2SpellAnimation(true); Runtime->SampleLocalPose(Base);
        TestTrue(TEXT("Models without torso/head keybones use a finite full-body fallback"),Runtime->GetSpellTorsoBoneCount()==0 && !Mixed[Foot].Equals(Base[Foot],.001));
    }
    World->DestroyWorld(false); GEngine->DestroyWorldContext(World); return true;
}
#endif
