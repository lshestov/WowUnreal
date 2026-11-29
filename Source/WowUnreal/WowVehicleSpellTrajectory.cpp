#include "WowGameplayController.h"
#include "Components/SkeletalMeshComponent.h"
#include "Coord/WowCoordinate.h"
#include "Engine/World.h"
#include "Formats/Dbc/DbcStore.h"
#include "Formats/M2Types.h"
#include "WowCharacterBuilder.h"
#include "WowConnectionManager.h"
#include "WowSkeletalMeshBuilder.h"

namespace
{
FVector LaunchPosition(AActor* Actor, const FVector& Fallback)
{
    const auto* Animation = Actor ? FWowCharacterBuilder::GetAnimationController(Actor) : nullptr;
    auto* Mesh = Animation ? Animation->GetModelMesh() : nullptr;
    const auto Model = Animation ? Animation->GetRuntimeModel() : nullptr;
    if (!Model || !Mesh) return Fallback;
    // Wrath prefers the aim event, then the unit's left, right and central spell emitters.
    for (const TCHAR* Token : {TEXT("$AIM"), TEXT("$CSL"), TEXT("$CSR"), TEXT("$CST")})
    {
        const auto* Event = Model->Events.FindByPredicate([Token](const FM2Data::FEvent& E) { return E.Token == Token; });
        if (!Event) continue;
        if (Model->Bones.IsValidIndex(int32(Event->Bone)))
        {
            const FName Bone = FWowSkeletalMeshBuilder::GetBoneName(int32(Event->Bone));
            if (Mesh->GetBoneIndex(Bone) != INDEX_NONE)
            {
                const FVector Local = Event->Position - Model->Bones[Event->Bone].PivotPoint;
                return Mesh->GetSocketTransform(Bone).TransformPosition(FWowCoordinate::ModelToUE(Local));
            }
        }
        return Mesh->GetComponentTransform().TransformPosition(FWowCoordinate::ModelToUE(Event->Position));
    }
    return Fallback;
}
}

TOptional<FWowVehicleSpellTrajectory> AWowGameplayController::BuildVehicleSpellTrajectory(
    const FWowEntity& Base, const FSpellDbcEntry& Spell) const
{
    const auto& Data = FDbcStore::Get();
    const auto* Missile = Data.Spells().GetMissile(Spell.MissileId);
    const auto* Vehicle = Data.MapUi().Vehicle(Base.VehicleId);
    auto* World = GetWorld();
    if (!World || !ConnectionManager || !Vehicle || !Missile || !(Missile->Flags & 1)) return {};

    FWowVehicleSpellTrajectory Shot;
    Shot.Pitch = Vehicle->Flags & 0x10 ? FMath::Clamp(Base.Movement.Pitch, Vehicle->MinPitch, Vehicle->MaxPitch)
        : (Missile->MinPitch + Missile->MaxPitch) * 0.5f;
    const float Power = Vehicle->Flags & 0x800 ? ConnectionManager->VehicleAimPower : 0.5f;
    Shot.Speed = FMath::Lerp(Missile->MinSpeed, Missile->MaxSpeed, Power);
    if (!FMath::IsFinite(Shot.Speed) || Shot.Speed <= 0 || !FMath::IsFinite(Shot.Pitch)) return {};

    const auto* VehicleActor = SpawnedEntityActors.Find(Base.Guid);
    AActor* Actor = VehicleActor ? VehicleActor->Get() : nullptr;
    const FVector Origin = FWowCoordinate::WowToUE(Base.Movement.Position.X, Base.Movement.Position.Y, Base.Movement.Position.Z);
    FVector Point = LaunchPosition(Actor, Origin);
    Shot.Source = FWowCoordinate::UEToWow(Point);
    const FRotator Aim(FMath::RadiansToDegrees(Shot.Pitch), -FMath::RadiansToDegrees(Base.Movement.Orientation), 0);
    FVector Velocity = Aim.Vector() * Shot.Speed * FWowCoordinate::SCALE;
    const FVector Gravity(0, 0, -Missile->Gravity * FWowCoordinate::SCALE);
    constexpr float Step = 0.1f;
    const int32 Steps = Missile->MaxDuration > KINDA_SMALL_NUMBER
        ? FMath::Clamp(FMath::FloorToInt(Missile->MaxDuration / Step), 1, 200) : 200;
    FCollisionQueryParams Trace(SCENE_QUERY_STAT(WowVehicleSpell), true, Actor);
    Trace.AddIgnoredActor(GetPawn());
    for (int32 Index = 0; Index < Steps; ++Index)
    {
        const FVector Next = Point + Velocity * Step + Gravity * (0.5f * Step * Step);
        FHitResult Hit;
        if (World->LineTraceSingleByChannel(Hit, Point, Next, ECC_Visibility, Trace))
        {
            Point = Hit.ImpactPoint;
            break;
        }
        Point = Next;
        Velocity += Gravity * Step;
    }
    Shot.Destination = FWowCoordinate::UEToWow(Point);
    return Shot;
}
