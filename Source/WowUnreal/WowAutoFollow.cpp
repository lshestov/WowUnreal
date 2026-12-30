#include "WowGameplayController.h"

#include "Coord/WowCoordinate.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"
#include "WowPlayerCharacter.h"
#include "WowPlayerMovementComponent.h"
#include "WowUIManager.h"

namespace
{
constexpr double FollowRange = 30.0;
constexpr double StopDistance = 3.0;
constexpr double StartDistance = 4.5;
constexpr uint32 Stunned = 0x00040000u;

bool IsFollowTarget(const FWowUnitEntity* Unit)
{
    return Unit && Unit->IsPlayer() && !Unit->IsDead() && !Unit->IsOnTaxi()
        && !Unit->GetField64(UnitField::CHARMEDBY) && Unit->Movement.TransportSeat < 0
        && !(Unit->Movement.MoveFlags & (WowMovementFlags::FLYING | WowMovementFlags::SWIMMING));
}
}

bool AWowGameplayController::CanAutoFollowOnGround(const AWowPlayerCharacter* Follower) const
{
    if (!Follower || !ConnectionManager || !bHasServerPosition || bHasDeferredSpawn || bDeferSpawnTeleport
        || Follower->IsMoveInputIgnored() || Follower->IsAwaitingSpiritRelease()
        || Follower->IsServerSplineMovement()) return false;
    const auto& Packets = ConnectionManager->PacketHandler;
    const auto* LocalUnit = Packets.EntityManager.GetLocalPlayer();
    const auto* Movement = Cast<UWowPlayerMovementComponent>(Follower->GetCharacterMovement());
    return LocalUnit && !LocalUnit->IsDead() && !LocalUnit->IsOnTaxi() && !LocalUnit->Movement.bHasActiveSpline
        && !(LocalUnit->GetUnitFlags() & Stunned) && !LocalUnit->GetField(UnitField::CHANNEL_SPELL)
        && Packets.GetActiveMover() == LocalUnit->Guid && !Packets.GetRiddenVehicle(LocalUnit)
        && Movement && Movement->IsMovingOnGround() && !Movement->IsWaitingForTeleportGround();
}

void AWowGameplayController::StartAutoFollow(uint64 Guid)
{
    if (!Guid || !ConnectionManager) return;
    auto& Packets = ConnectionManager->PacketHandler;
    const auto* LocalUnit = Packets.EntityManager.GetLocalPlayer();
    if (!LocalUnit || LocalUnit->Guid == Guid) return;

    const auto Fail = [this](const TCHAR* Error)
    {
        const auto* Events = UIManager ? UIManager->GetEventSystem() : nullptr;
        if (Events) FireUIEvent(TEXT("UI_ERROR_MESSAGE"), {Events->ResolveText(Error)});
    };
    const auto* Target = Packets.EntityManager.FindUnit(Guid);
    if (!IsFollowTarget(Target)) return Fail(TEXT("ERR_INVALID_FOLLOW_TARGET"));
    if (LocalUnit->IsDead()) return Fail(TEXT("ERR_PLAYER_DEAD"));
    if (LocalUnit->GetUnitFlags() & Stunned) return Fail(TEXT("ERR_GENERIC_STUNNED"));
    auto* Follower = Cast<AWowPlayerCharacter>(GetPawn());
    if (!CanAutoFollowOnGround(Follower)) return Fail(TEXT("ERR_TOOBUSYTOFOLLOW"));

    CancelAutoFollow();
    const auto* Slot = SpawnedEntityActors.Find(Guid);
    const auto* Actor = Slot ? Slot->Get() : nullptr;
    if (!IsValid(Actor) || Actor->IsHidden()) return Fail(TEXT("ERR_GENERIC_NO_TARGET"));
    const FVector Offset = (Actor->GetActorLocation() - Follower->GetActorLocation()) / FWowCoordinate::SCALE;
    if (Offset.ContainsNaN() || Offset.SizeSquared() >= FMath::Square(FollowRange))
        return Fail(TEXT("ERR_AUTOFOLLOW_TOO_FAR"));
    if (Target->Movement.TransportGuid != LocalUnit->Movement.TransportGuid)
        return Fail(TEXT("ERR_INVALID_FOLLOW_TARGET"));

    Follower->bIsAutoRunning = false;
    AutoFollowCharacter = Follower;
    AutoFollowGuid = Guid;
    UpdateAutoFollow();
    FireUIEvent(TEXT("AUTOFOLLOW_BEGIN"), {Packets.PlayerNameCache.FindRef(Guid)});
}

void AWowGameplayController::UpdateAutoFollow()
{
    auto* Follower = AutoFollowCharacter.Get();
    if (Follower != GetPawn() || !CanAutoFollowOnGround(Follower)) return CancelAutoFollow();
    auto& Entities = ConnectionManager->PacketHandler.EntityManager;
    const auto* LocalUnit = Entities.GetLocalPlayer();
    const auto* Target = Entities.FindUnit(AutoFollowGuid);
    const auto* Slot = SpawnedEntityActors.Find(AutoFollowGuid);
    const auto* Actor = Slot ? Slot->Get() : nullptr;
    if (!IsFollowTarget(Target) || !IsValid(Actor) || Actor->IsHidden()
        || Target->Movement.TransportGuid != LocalUnit->Movement.TransportGuid) return CancelAutoFollow();

    const FVector Offset = (Actor->GetActorLocation() - Follower->GetActorLocation()) / FWowCoordinate::SCALE;
    const double DistanceSquared = Offset.SizeSquared2D();
    if (Offset.ContainsNaN() || DistanceSquared >= FMath::Square(FollowRange)) return CancelAutoFollow();

    // Keep tracking when the target stops. Resume only after the restart threshold.
    const double Restart = StartDistance * FMath::Max(1.f, LocalUnit->Movement.RunSpeed / 7.f);
    bAutoFollowMoving = bAutoFollowMoving ? DistanceSquared > FMath::Square(StopDistance)
        : DistanceSquared >= FMath::Square(Restart);
    if (bAutoFollowMoving) CancelBarberShopForMovement();
    Follower->SetAutoFollowDirection(bAutoFollowMoving ? Offset.GetSafeNormal2D() : FVector::ZeroVector);
}

void AWowGameplayController::CancelAutoFollow()
{
    if (!AutoFollowGuid) return;
    AutoFollowGuid = 0;
    bAutoFollowMoving = false;
    if (auto* Follower = AutoFollowCharacter.Get())
        Follower->SetAutoFollowDirection(FVector::ZeroVector);
    AutoFollowCharacter.Reset();
    FireUIEvent(TEXT("AUTOFOLLOW_END"));
}
