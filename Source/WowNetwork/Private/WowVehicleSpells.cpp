#include "WowConnectionManager.h"

#include "Formats/Dbc/DbcStore.h"
#include "WowOpcodes.h"

namespace
{
constexpr uint16 VehicleBar = 0x0800;
constexpr uint32 TargetUnit = 0x02;
constexpr uint32 TargetSource = 0x20;
constexpr uint32 TargetDestination = 0x40;
constexpr uint32 ExplicitUnitTargetMask = 0x0011058E;
constexpr uint8 TrajectoryCast = 0x02;
constexpr uint32 MovementSplineEnabled = 0x08000000;
constexpr uint32 MovementStatusApplied = 0x80000000;

const FSpellDbcEntry* VehicleSpell(const FWowPetActionSlot* Slot)
{
    const auto* Spell = Slot ? FDbcStore::Get().Spells().GetById(Slot->ActionId) : nullptr;
    return Spell && !(Spell->Attributes & 0x40) ? Spell : nullptr;
}

bool UsesUnitTarget(const FSpellDbcEntry& Spell)
{
    if (Spell.Targets & ExplicitUnitTargetMask) return true;
    const auto FromSelectedUnit = [](uint32 Target)
    {
        switch (Target)
        {
        case 6: case 21: case 25: case 35: case 45: case 57: case 61: case 90: case 95: return true;
        default: return false;
        }
    };
    for (int32 Effect = 0; Effect < 3; ++Effect)
        if (Spell.Effect[Effect] && (FromSelectedUnit(Spell.EffectImplicitTargetA[Effect]) || FromSelectedUnit(Spell.EffectImplicitTargetB[Effect])))
            return true;
    return false;
}

template<typename T> void AppendVehicleValue(TArray<uint8>& Packet, T Value)
{
    Packet.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value));
}

void AppendVehicleTargetGuid(TArray<uint8>& Packet, uint64 Guid)
{
    const int32 Mask = Packet.Add(0);
    for (int32 Byte = 0; Byte < 8; ++Byte)
    {
        if (const uint8 Data = uint8(Guid >> (8 * Byte)))
        {
            Packet[Mask] |= uint8(1 << Byte);
            Packet.Add(Data);
        }
    }
}

bool ValidCastPosition(const FVector& Position)
{
    return !Position.ContainsNaN() && Position.GetAbsMax() <= 32000.;
}

void AppendVehicleGround(TArray<uint8>& Packet, const FVector& Position)
{
    Packet.Add(0); // packed location transport GUID (world coordinates)
    AppendVehicleValue(Packet, float(Position.X));
    AppendVehicleValue(Packet, float(Position.Y));
    AppendVehicleValue(Packet, float(Position.Z));
}
}

bool FWowPacketHandler::HasOrdinaryPetActionBar() const
{
    const uint64 Pet = PetActionBar.PetGuid;
    return Pet && Pet != EntityManager.LocalPlayerGuid && !(PetActionBar.Flags & VehicleBar)
        && Pet == EntityManager.GetLocalPetGuid();
}

bool FWowPacketHandler::HasControlledVehicleActionBar() const
{
    const auto* Player = EntityManager.GetLocalPlayer();
    const auto* Base = GetRiddenVehicle(Player);
    const auto* Seat = Base ? FDbcStore::Get().MapUi().Seat(Base->VehicleId, Player->Movement.TransportSeat) : nullptr;
    return Seat && Seat->AbilityDisplay == 1 && Base->Guid == GetActiveMover() && Base->Guid == PetActionBar.PetGuid
        && Player->GetField64(UnitField::CHARM) == Base->Guid && (PetActionBar.Flags & VehicleBar) != 0;
}

const FWowPetActionSlot* FWowPacketHandler::GetControlledVehicleActionSlot(int32 Index) const
{
    const auto* Slot = HasControlledVehicleActionBar() ? PetActionBar.GetSlot(Index) : nullptr;
    if (!Slot || !Slot->ActionId) return nullptr;
    const uint8 Type = Slot->ActionType & 0x3f;
    return Type >= 8 && Type <= 17 ? Slot : nullptr;
}

bool UWowConnectionManager::SendVehicleActionBarSlot(int32 SlotIndex, int64 InTargetGuid)
{
    if (GetState() != EWowSessionState::WorldInGame) return false;
    const auto* Slot = PacketHandler.GetControlledVehicleActionSlot(SlotIndex);
    const auto* Spell = VehicleSpell(Slot);
    if (!Spell) return false;
    const uint64 Selected = uint64(InTargetGuid ? InTargetGuid : TargetGuid);
    if (PendingPetGroundSpell) CancelGroundSpell();
    if (const auto* Missile = FDbcStore::Get().Spells().GetMissile(Spell->MissileId); Missile && (Missile->Flags & 1u))
    {
        const auto* Base = PacketHandler.EntityManager.Find(PacketHandler.PetActionBar.PetGuid);
        if (!Base || !OnBuildVehicleSpellTrajectory.IsBound()) return false;
        const auto Trajectory = OnBuildVehicleSpellTrajectory.Execute(*Base, *Spell);
        return Trajectory && PacketHandler.RequestControlledVehicleCast(SlotIndex, NextSpellCastCount++, Selected, nullptr, &Trajectory.GetValue());
    }
    if (Spell->Targets & TargetDestination)
    {
        CancelFriendlySpell();
        PendingGroundSpell = Spell->ID;
        PendingVehicleGroundSlot = SlotIndex;
        PendingVehicleGroundCaster = PacketHandler.PetActionBar.PetGuid;
        OnCursorChanged.Broadcast();
        return true;
    }
    return PacketHandler.RequestControlledVehicleCast(SlotIndex, NextSpellCastCount++, Selected);
}

bool FWowPacketHandler::RequestControlledVehicleCast(int32 Index, uint8 Counter, uint64 SelectedGuid, const FVector* Ground,
    const FWowVehicleSpellTrajectory* Trajectory)
{
    const auto* Slot = GetControlledVehicleActionSlot(Index);
    const auto* Spell = VehicleSpell(Slot);
    return Spell && SendControlledSpellCast(*Spell, Counter, SelectedGuid, Ground, Trajectory);
}

bool FWowPacketHandler::CanTargetPetGroundSpell(uint64 Caster, uint32 Spell) const
{
    if (!HasOrdinaryPetActionBar() || PetActionBar.PetGuid != Caster) return false;
    const auto* Pet = EntityManager.Find(Caster);
    if (!Pet || !Pet->IsUnit() || Pet->GetHealth() <= 0) return false;

    const auto* Definition = FDbcStore::Get().Spells().GetById(Spell);
    if (!Definition || (Definition->Attributes & 0x40) || !(Definition->AttributesEx4 & 0x20) ||
        !(Definition->Targets & TargetDestination)) return false;

    return PetActionBar.KnownSpells.Contains(Spell) ||
        PetActionBar.ActionSlots.ContainsByPredicate([Spell](const FWowPetActionSlot& Slot)
        {
            return Slot.IsSpell() && Slot.ActionId == Spell;
        });
}

bool FWowPacketHandler::RequestPetGroundCast(uint64 Caster, uint32 Spell, uint8 Counter, uint64 Target, const FVector& Position)
{
    if (!CanTargetPetGroundSpell(Caster, Spell)) return false;
    const auto* Definition = FDbcStore::Get().Spells().GetById(Spell);
    return SendControlledSpellCast(*Definition, Counter, Target, &Position, nullptr);
}

bool FWowPacketHandler::SendControlledSpellCast(const FSpellDbcEntry& Definition, uint8 Counter, uint64 SelectedGuid,
    const FVector* Ground, const FWowVehicleSpellTrajectory* Trajectory)
{
    if (!OnSendPacket.IsBound()) return false;
    const auto* Spell = &Definition;
    const auto* Base = EntityManager.Find(PetActionBar.PetGuid);
    const auto* Missile = FDbcStore::Get().Spells().GetMissile(Spell->MissileId);
    const bool bNeedsTrajectory = Missile && (Missile->Flags & 1u);
    if (!Base || Base->GetHealth() <= 0 || bNeedsTrajectory != (Trajectory != nullptr)) return false;
    if (Trajectory && (!ValidCastPosition(Trajectory->Source) || !ValidCastPosition(Trajectory->Destination)
        || !FMath::IsFinite(Trajectory->Pitch) || !FMath::IsFinite(Trajectory->Speed) || Trajectory->Speed <= 0.f)) return false;
    if (!Trajectory && (bool(Spell->Targets & TargetDestination) != (Ground != nullptr) || (Ground && !ValidCastPosition(*Ground)))) return false;

    uint32 TargetMask = 0;
    if (Trajectory) TargetMask |= TargetSource | TargetDestination;
    else if (Ground) TargetMask |= TargetDestination;
    if (!Trajectory && (Spell->Targets & TargetSource)) TargetMask |= TargetSource;
    if (UsesUnitTarget(*Spell) && EntityManager.FindUnit(SelectedGuid)) TargetMask |= TargetUnit;

    TArray<uint8> Packet;
    Packet.Reserve(64);
    AppendVehicleValue(Packet, Base->Guid);
    Packet.Add(Counter);
    AppendVehicleValue(Packet, Spell->ID);
    Packet.Add(Trajectory ? TrajectoryCast : 0);
    AppendVehicleValue(Packet, TargetMask);
    if (TargetMask & TargetUnit) AppendVehicleTargetGuid(Packet, SelectedGuid);
    if (Trajectory)
    {
        AppendVehicleGround(Packet, Trajectory->Source);
        AppendVehicleGround(Packet, Trajectory->Destination);
        AppendVehicleValue(Packet, Trajectory->Pitch);
        AppendVehicleValue(Packet, Trajectory->Speed);
        // MSG_MOVE_STOP is allowed for the active mover unless it is on a server spline.
        const bool bIncludeMovement = !Base->Movement.bHasActiveSpline;
        Packet.Add(bIncludeMovement ? 1 : 0);
        if (bIncludeMovement)
        {
            auto Movement = Base->Movement;
            Movement.MoveFlags &= ~(MovementSplineEnabled | MovementStatusApplied | WowMovementFlags::ON_TRANSPORT);
            if (Movement.TransportGuid) Movement.MoveFlags |= WowMovementFlags::ON_TRANSPORT;
            const uint32 Clock = uint32(uint64(FPlatformTime::Seconds() * 1000.));
            AppendVehicleValue(Packet, uint32(WowOpcode::MSG_MOVE_STOP));
            Packet.Append(UWowConnectionManager::BuildMovementPacket(Base->Guid, Movement, Clock));
        }
    }
    else
    {
        if (TargetMask & TargetSource) AppendVehicleGround(Packet, Base->Movement.Position);
        if (Ground) AppendVehicleGround(Packet, *Ground);
    }

    ControlledCastRequests.Add(Counter, {Base->Guid, Spell->ID, FPlatformTime::Seconds() + 30.});
    CastFailures.Remove(Base->Guid);
    OnSendPacket.Execute(WowOpcode::CMSG_PET_CAST_SPELL, Packet);
    return true;
}

bool FWowPacketHandler::IsControlledVehicleCastPending(uint8 Counter, uint32 Spell) const
{
    return HasControlledVehicleActionBar() && IsControlledSpellCastPending(Counter, Spell);
}

bool FWowPacketHandler::IsControlledSpellCastPending(uint8 Counter, uint32 Spell) const
{
    const auto* Request = ControlledCastRequests.Find(Counter);
    return Request && Request->Spell == Spell && Request->Caster == PetActionBar.PetGuid &&
        (HasControlledVehicleActionBar() || HasOrdinaryPetActionBar()) && Request->Expires > FPlatformTime::Seconds();
}
