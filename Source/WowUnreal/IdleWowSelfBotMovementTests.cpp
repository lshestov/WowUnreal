#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Components/CapsuleComponent.h"
#include "Coord/WowCoordinate.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/SpringArmComponent.h"
#include "InputActionValue.h"
#include "WowConnectionManager.h"
#include "WowGameplayController.h"
#include "WowPlayerCharacter.h"

namespace
{
template <typename T>
void Append(TArray<uint8>& Packet, T Value)
{
    Packet.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value));
}

void AppendPoint(TArray<uint8>& Packet, const FVector& Point)
{
    Append(Packet, float(Point.X));
    Append(Packet, float(Point.Y));
    Append(Packet, float(Point.Z));
}

TArray<uint8> MonsterMoveHeader(const FVector& Start, uint32 Id, uint8 Type)
{
    TArray<uint8> Packet = {1, 1, 0}; // Packed GUID 1 and movement extension.
    AppendPoint(Packet, Start);
    Append(Packet, Id);
    Append(Packet, Type);
    return Packet;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowSelfBotMovementTest, "WowUnreal.Player.SelfBotMovement",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowSelfBotMovementTest::RunTest(const FString&)
{
    UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Movement test world"), World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    auto* Controller = World->SpawnActor<AWowGameplayController>();
    auto* Pawn = World->SpawnActor<AWowPlayerCharacter>();
    Controller->Possess(Pawn);
    Controller->ConnectionManager = NewObject<UWowConnectionManager>(Controller);
    Controller->bOfflineUiPreview = true;
    Controller->bHasServerPosition = true;
    auto& Handler = Controller->ConnectionManager->PacketHandler;
    Handler.OnLocalMonsterMove.AddUObject(Controller, &AWowGameplayController::OnLocalMonsterMove);
    Handler.EntityManager.LocalPlayerGuid = 1;
    auto& Player = Handler.EntityManager.PromoteToTyped(1, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);

    const FVector Start(100, 200, 10);
    auto* Movement = Pawn->GetCharacterMovement();
    Movement->SetMovementMode(MOVE_Walking);
    const FVector CapsuleOffset(0, 0, Pawn->GetCapsuleComponent()->GetScaledCapsuleHalfHeight());
    Pawn->SetActorLocationAndRotation(FWowCoordinate::WowToUE(Start) + CapsuleOffset, FRotator::ZeroRotator);
    Controller->SetControlRotation(FRotator(-24, 31, 0));
    Pawn->CameraBoom->TargetArmLength = 525;
    Pawn->bIsAutoRunning = true;
    Movement->Velocity = FVector(150, 0, 0);
    Pawn->AddMovementInput(FVector::ForwardVector, 1.f, true);
    Controller->LastSentMovementFlags = WowMovementFlags::FALLING;
    Player.Movement.MoveFlags = WowMovementFlags::FALLING;
    Player.Movement.FallTime = 113;
    Player.Movement.JumpZSpeed = 6;

    auto Packet = MonsterMoveHeader(Start, 1, 0);
    Append(Packet, uint32(0)); // Ground spline with packed intermediate points.
    Append(Packet, uint32(2000));
    Append(Packet, uint32(2));
    AppendPoint(Packet, FVector(110, 210, 10));
    Append(Packet, uint32(0x7EC | (20 << 11))); // Midpoint minus (110, 200, 10), in quarter-yard units.
    Handler.HandlePacket(WowOpcode::SMSG_MONSTER_MOVE, Packet);
    TestTrue(TEXT("Server takes ownership as soon as the route arrives"), Pawn->IsServerSplineMovement());
    TestTrue(TEXT("Old auto-run, velocity and queued input are cleared"),
        !Pawn->bIsAutoRunning && Movement->Velocity.IsNearlyZero() && Pawn->GetPendingMovementInputVector().IsNearlyZero());
    TestEqual(TEXT("Manual movement simulation is suspended"), Movement->MovementMode.GetValue(), MOVE_None);
    Pawn->OnMove(FInputActionValue(FVector2D(0, 1)));
    TestTrue(TEXT("Manual input has no effect while the route is active"), Pawn->GetPendingMovementInputVector().IsNearlyZero());

    const auto CheckPosition = [&](const TCHAR* Sample, const FVector& Expected)
    {
        TestTrue(Sample, Player.Movement.Position.Equals(Expected, 0.001) &&
            Pawn->GetActorLocation().Equals(FWowCoordinate::WowToUE(Expected) + CapsuleOffset, 0.1));
    };
    Controller->UpdateLocalSplineMovement(0.5f);
    CheckPosition(TEXT("Pawn and entity agree before the bend"), FVector(105, 200, 10));
    Controller->UpdateLocalSplineMovement(1.0f);
    CheckPosition(TEXT("Pawn and entity agree after the bend"), FVector(110, 205, 10));
    TestTrue(TEXT("Pawn faces the second segment"), Pawn->GetActorRotation().Equals(FRotator(0, -90, 0), 0.01));
    TestTrue(TEXT("Camera preserves pitch and relative orbit through the turn"),
        Controller->GetControlRotation().Equals(FRotator(-24, -59, 0), 0.01));
    TestEqual(TEXT("Camera zoom is preserved"), Pawn->CameraBoom->TargetArmLength, 525.f);

    Controller->LastMovementPacketTime = -1;
    Controller->SendMovementUpdate(true, false);
    TestEqual(TEXT("No heartbeat while the server owns the path"), Controller->LastMovementPacketTime, -1.0);

    const FVector Stop(110, 206, 10);
    Handler.HandlePacket(WowOpcode::SMSG_MONSTER_MOVE, MonsterMoveHeader(Stop, 1, 1));
    CheckPosition(TEXT("Explicit stop immediately applies the final feet position"), Stop);
    TestFalse(TEXT("Stop releases server ownership"), Pawn->IsServerSplineMovement());
    TestEqual(TEXT("Stop clears the pre-spline fall flag"), Controller->LastSentMovementFlags, 0u);
    TArray<uint8> SpeedAck;
    Handler.OnSendPacket.BindLambda([&SpeedAck](uint32 Opcode, const TArray<uint8>& Bytes)
    {
        if (Opcode == 0xE3) SpeedAck = Bytes;
    });
    TArray<uint8> SpeedOrder = {1, 1};
    Append(SpeedOrder, uint32(22));
    SpeedOrder.Add(0); // Reserved run speed byte.
    Append(SpeedOrder, 7.f);
    Handler.HandlePacket(0xE2, SpeedOrder);
    if (TestFalse(TEXT("Stop followed by a forced-speed order receives an ACK"), SpeedAck.IsEmpty()))
    {
        FPacketReader Reader(SpeedAck);
        Reader.ReadPackedGuid();
        Reader.Skip(4);
        TestEqual(TEXT("Speed ACK has no stale jump flags"), Reader.ReadU32(), 0u);
        Reader.Skip(6);
        TestEqual(TEXT("Speed ACK starts from the server's stop pose"), Reader.ReadFloat(), float(Stop.X));
        Reader.Skip(12);
        TestEqual(TEXT("Speed ACK clears old fall time"), Reader.ReadU32(), 0u);
        TestEqual(TEXT("ACK speed follows the complete movement block"), Reader.ReadFloat(), 7.f);
        TestEqual(TEXT("Speed ACK has no stale jump payload"), Reader.Remaining(), 0);
    }
    TestTrue(TEXT("Manual movement baseline is the server stop position"),
        Controller->LastSentPosition.Equals(FWowCoordinate::WowToUE(Stop) + CapsuleOffset, 0.1));
    Pawn->OnMove(FInputActionValue(FVector2D(0, 1)));
    TestFalse(TEXT("Fresh manual input is accepted after stop"), Pawn->ConsumeMovementInputVector().IsNearlyZero());
    TestEqual(TEXT("Walking simulation resumes"), Movement->MovementMode.GetValue(), MOVE_Walking);
    Pawn->SetActorLocation(Pawn->GetActorLocation() + FVector(20, 0, 0));
    Controller->UpdateLocalSplineMovement(0.1f);
    TestFalse(TEXT("The stopped route does not snap the pawn back after manual movement"),
        Pawn->GetActorLocation().Equals(FWowCoordinate::WowToUE(Stop) + CapsuleOffset, 0.1));
    Controller->SendMovementUpdate(true, false);
    TestTrue(TEXT("Reporting resumes from the first manual position"),
        Controller->LastSentPosition.Equals(Pawn->GetActorLocation(), 0.1));

    Packet = MonsterMoveHeader(Stop, 2, 4);
    Append(Packet, 0.5f); // Arrival facing angle.
    Append(Packet, uint32(0));
    Append(Packet, uint32(1000));
    Append(Packet, uint32(1));
    const FVector Destination(112, 206, 10);
    AppendPoint(Packet, Destination);
    Handler.HandlePacket(WowOpcode::SMSG_MONSTER_MOVE, Packet);
    Controller->UpdateLocalSplineMovement(1.1f);
    CheckPosition(TEXT("Natural arrival applies the endpoint"), Destination);
    TestFalse(TEXT("Natural arrival releases server ownership"), Pawn->IsServerSplineMovement());
    TestTrue(TEXT("Natural arrival applies final server facing"),
        Pawn->GetActorRotation().Equals(FRotator(0, -FMath::RadiansToDegrees(0.5), 0), 0.01));

    Handler.HandlePacket(WowOpcode::SMSG_MONSTER_MOVE, Packet);
    TestTrue(TEXT("Server route is active before death"), Pawn->IsServerSplineMovement());
    Pawn->SetAwaitingSpiritRelease(true);
    Controller->UpdateLocalSplineMovement(0.25f);
    TestFalse(TEXT("Unreleased death cancels the remaining route"), Player.Movement.bHasActiveSpline);
    TestTrue(TEXT("Unreleased death removes queued server waypoints"), Player.Movement.SplineWaypoints.IsEmpty());
    Pawn->SetAwaitingSpiritRelease(false);
    Controller->UpdateLocalSplineMovement(0.5f);
    CheckPosition(TEXT("Releasing or resurrecting does not restart the old route"), Stop);
    TestFalse(TEXT("The canceled route does not reclaim movement input"), Pawn->IsServerSplineMovement());

    World->DestroyWorld(false);
    GEngine->DestroyWorldContext(World);
    return true;
}
#endif
