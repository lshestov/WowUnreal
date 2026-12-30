#include "WowPacketHandler.h"
#include "WowQuestItemProgress.h"
#include "Misc/Compression.h"
#include "Net/WowPacketAudit.h"

DEFINE_LOG_CATEGORY_STATIC(LogWowObjectUpdate, Log, All);

namespace
{
bool ReadPackedUpdateGuid(FPacketReader& Reader, uint64& Guid)
{
    if (!Reader.CanRead(1)) return false;
    const uint8 Mask = Reader.Data[Reader.Pos];
    int32 Bytes = 1;
    for (int32 Bit = 0; Bit < 8; ++Bit) Bytes += (Mask >> Bit) & 1;
    if (!Reader.CanRead(Bytes)) return false;
    Guid = Reader.ReadPackedGuid();
    return true;
}

bool ReadUpdateVector(FPacketReader& Reader, FVector& Vector)
{
    if (!Reader.CanRead(12)) return false;
    Vector = {Reader.ReadFloat(), Reader.ReadFloat(), Reader.ReadFloat()};
    return !Vector.ContainsNaN();
}

bool ReadUpdateOrientation(FPacketReader& Reader, float& Angle)
{
    if (!Reader.CanRead(4)) return false;
    Angle = Reader.ReadFloat();
    return FMath::IsFinite(Angle);
}

bool ReadCreateSpline(FPacketReader& Reader, FWowMovementInfo& Move)
{
    if (!Reader.CanRead(4)) return false;
    using namespace WowSplineFlags;
    Move.SplineFlags = Reader.ReadU32();
    if (Move.SplineFlags & FinalAngle)
    {
        Move.SplineMoveType = 4;
        if (!ReadUpdateOrientation(Reader, Move.SplineFacingAngle)) return false;
    }
    else if (Move.SplineFlags & FinalTarget)
    {
        Move.SplineMoveType = 3;
        if (!Reader.CanRead(8)) return false;
        Move.SplineFacingTarget = Reader.ReadU64();
    }
    else if (Move.SplineFlags & FinalPoint)
    {
        Move.SplineMoveType = 2;
        if (!ReadUpdateVector(Reader, Move.SplineFacingPoint)) return false;
    }

    if (!Reader.CanRead(32)) return false;
    Move.SplineElapsed = static_cast<float>(Reader.ReadU32());
    Move.SplineDuration = Reader.ReadU32();
    Move.SplineId = Reader.ReadU32();
    FWowCreateSpline Shape;
    Shape.DurationModifier = Reader.ReadFloat();
    Shape.NextDurationModifier = Reader.ReadFloat();
    Shape.VerticalAcceleration = Reader.ReadFloat();
    Shape.EffectStart = Reader.ReadU32();
    Shape.bTransportRelative = Move.TransportGuid != 0;
    if (!FMath::IsFinite(Shape.DurationModifier) || !FMath::IsFinite(Shape.NextDurationModifier)
        || !FMath::IsFinite(Shape.VerticalAcceleration)
        || Shape.DurationModifier <= 0.f || Shape.NextDurationModifier <= 0.f) return false;

    const uint32 NodeCount = Reader.ReadU32();
    constexpr int32 TailBytes = 1 + 12;
    if (Reader.Remaining() < TailBytes
        || NodeCount > static_cast<uint32>((Reader.Remaining() - TailBytes) / 12)
        || (NodeCount > 0 && NodeCount < 4)) return false;
    if (NodeCount > 0)
    {
        // A create spline carries both virtual controls. These shape the
        // curve and are outside the playable node range.
        if (!ReadUpdateVector(Reader, Shape.LeadingControl) || !ReadUpdateVector(Reader, Move.SplineStartPosition)) return false;
        Move.SplineWaypoints.Reserve(static_cast<int32>(NodeCount) - 3);
        for (uint32 Index = 2; Index < NodeCount - 1; ++Index)
        {
            FVector Node;
            if (!ReadUpdateVector(Reader, Node)) return false;
            Move.SplineWaypoints.Emplace(Node);
        }
        if (!ReadUpdateVector(Reader, Shape.TrailingControl)) return false;
    }

    const uint8 Mode = Reader.ReadU8();
    if (Mode > 1 || !ReadUpdateVector(Reader, Shape.Endpoint)) return false;
    Shape.bCatmullRom = Mode == 1;
    Move.bHasActiveSpline = NodeCount > 0 && Move.SplineDuration > 0 && !(Move.SplineFlags & (Done | NoSpline));
    if (Move.bHasActiveSpline)
    {
        Move.CreateSpline = MoveTemp(Shape);
        Move.CacheCreateSplineLengths();
    }
    else
    {
        Move.SplineWaypoints.Reset();
    }
    return true;
}

void ApplyObjectMovement(FWowEntity& Entity, uint16 Flags, const FWowMovementInfo& Movement)
{
    if (Flags & UpdateFlag::LIVING)
    {
        const float CollisionHeight = Entity.Movement.CollisionHeight;
        Entity.Movement = Movement;
        Entity.Movement.CollisionHeight = CollisionHeight;
    }
    else if (Flags & (UpdateFlag::POSITION | UpdateFlag::STATIONARY_POSITION))
    {
        Entity.Movement.bPositionFromCreate = false;
        Entity.Movement.Position = Movement.Position;
        Entity.Movement.Orientation = Movement.Orientation;
        if (Flags & UpdateFlag::POSITION)
        {
            Entity.Movement.TransportGuid = Movement.TransportGuid;
            Entity.Movement.TransportOffset = Movement.TransportOffset;
            Entity.Movement.TransportOrientation = Movement.TransportOrientation;
        }
    }
}
}

void FWowPacketHandler::HandleUpdateObject(FPacketReader& R)
{
    uint32 BlockCount = 0;
    if (!ApplyObjectUpdatePacket(R, BlockCount)) return;
    UE_LOG(LogWowObjectUpdate, Verbose, TEXT("UPDATE_OBJECT: %u blocks (%d entities tracked)"), BlockCount, EntityManager.Num());
}

void FWowPacketHandler::HandleCompressedUpdateObject(FPacketReader& R)
{
    if (!R.CanRead(4)) return;
    const uint32 Size = R.ReadU32();
    if (!R.Remaining() || Size == 0 || Size > 10 * 1024 * 1024) return;
    TArray<uint8> Decompressed;
    Decompressed.SetNumUninitialized(static_cast<int32>(Size));
    if (!FCompression::UncompressMemory(NAME_Zlib, Decompressed.GetData(), Decompressed.Num(), R.Data + R.Pos, R.Remaining())) return;
    FPacketReader Body(Decompressed);
    uint32 BlockCount = 0;
    if (!ApplyObjectUpdatePacket(Body, BlockCount)) return;
    UE_LOG(LogWowObjectUpdate, Verbose, TEXT("COMPRESSED_UPDATE_OBJECT: %u blocks (%d entities tracked)"),
        BlockCount, EntityManager.Num());
}

bool FWowPacketHandler::ApplyObjectUpdatePacket(FPacketReader& R, uint32& BlockCount)
{
    if (!R.CanRead(4)) return false;
    BlockCount = R.ReadU32();
    if (BlockCount > static_cast<uint32>(R.Remaining() / 2)) return false;
    TArray<FObjectUpdate, TInlineAllocator<4>> Updates;
    for (uint32 Index = 0; Index < BlockCount; ++Index)
    {
        if (!ReadUpdateBlock(R, Updates.AddDefaulted_GetRef())) return false;
    }
    if (R.Remaining()) return false;
    const auto* PlayerBefore = EntityManager.GetLocalPlayer();
    const uint64 PreviousCharm = PlayerBefore ? PlayerBefore->GetField64(UnitField::CHARM) : 0;
    const uint64 PreviousSummon = PreviousCharm ? PlayerBefore->GetField64(UnitField::SUMMON) : 0;
    bool bQuestItemsChanged = false;
    bool bBagContentsChanged = false;
    for (const FObjectUpdate& Update : Updates)
    {
        // A split or merge can leave the player's inventory GUIDs untouched.
        // Notify once after all item and container values in this packet have landed.
        if (!bBagContentsChanged && Update.Type == UpdateType::VALUES && EntityManager.LocalPlayerGuid)
        {
            const auto* Item = EntityManager.FindItem(Update.Guid);
            if (Item && Item->GetField64(ItemField::OWNER) == EntityManager.LocalPlayerGuid)
            {
                bBagContentsChanged = Update.Fields.ContainsByPredicate([Item](const auto& Field)
                {
                    return (Field.Key == ItemField::STACK_COUNT ||
                        (Item->IsContainer() && Field.Key >= ContainerField::SLOT_1 && Field.Key < ContainerField::END))
                        && Item->GetField(Field.Key) != Field.Value;
                });
            }
        }
        if (bQuestItemsChanged || QuestLog.IsEmpty() || Update.Type == UpdateType::MOVEMENT)
        {
            ApplyUpdateBlock(Update);
            continue;
        }
        for (const uint64 Removed : Update.Removed)
            if (WowQuestItemProgress::Contribution(*this, Removed).Key) { bQuestItemsChanged = true; break; }
        const auto Before = WowQuestItemProgress::Contribution(*this, Update.Guid);
        ApplyUpdateBlock(Update);
        bQuestItemsChanged |= Before != WowQuestItemProgress::Contribution(*this, Update.Guid);
    }
    // Let FrameXML see the final inventory even when several stacks changed together.
    if (bQuestItemsChanged) OnQuestLogChanged.Broadcast();
    ReconcileGuildBankWithdrawal();
    if (bBagContentsChanged) OnPlayerInventoryUpdate.Broadcast();
    ReconcileClientControl();
    RefreshLocalPetName();

    // Releasing a puppet can clear the control bar without sending the surviving pet's spells.
    // The controller already requests information for a new summon in the same update.
    if (const auto* Player = EntityManager.GetLocalPlayer(); PreviousSummon && Player && !Player->GetField64(UnitField::CHARM))
    {
        const uint64 Pet = Player->GetField64(UnitField::SUMMON);
        if (Pet == PreviousSummon && PetActionBar.PetGuid != Pet)
            OnSendPacket.ExecuteIfBound(WowOpcode::CMSG_REQUEST_PET_INFO, {});
    }
    return true;
}

bool FWowPacketHandler::ReadUpdateBlock(FPacketReader& R, FObjectUpdate& Update)
{
    if (!R.CanRead(1)) return false;
    Update.Type = R.ReadU8();
    if (Update.Type == UpdateType::OUT_OF_RANGE_OBJECTS || Update.Type == UpdateType::NEAR_OBJECTS)
    {
        if (!R.CanRead(4)) return false;
        const uint32 Count = R.ReadU32();
        if (Count > static_cast<uint32>(R.Remaining())) return false;
        for (uint32 Index = 0; Index < Count; ++Index)
        {
            uint64 Guid = 0;
            if (!ReadPackedUpdateGuid(R, Guid)) return false;
            if (Update.Type == UpdateType::OUT_OF_RANGE_OBJECTS) Update.Removed.Add(Guid);
        }
        return true;
    }

    if (Update.Type > UpdateType::CREATE_OBJECT2 || !ReadPackedUpdateGuid(R, Update.Guid) || !Update.Guid) return false;
    if (Update.Type == UpdateType::VALUES) return ReadUpdateFields(R, Update.Fields);
    if (Update.Type != UpdateType::MOVEMENT)
    {
        if (!R.CanRead(1)) return false;
        Update.ObjectType = R.ReadU8();
    }
    if (!ReadUpdateMovement(R, Update)) return false;
    return Update.Type == UpdateType::MOVEMENT || ReadUpdateFields(R, Update.Fields);
}

bool FWowPacketHandler::ReadUpdateMovement(FPacketReader& R, FObjectUpdate& Update)
{
    if (!R.CanRead(2)) return false;
    const uint16 Flags = R.ReadU16();
    Update.MovementFlags = Flags;
    auto& Move = Update.Movement;
    if (Flags & UpdateFlag::LIVING)
    {
        if (!ReadMovementInfo(R, Move)) return false;
    }
    else if (Flags & UpdateFlag::POSITION)
    {
        if (!ReadPackedUpdateGuid(R, Move.TransportGuid)
            || !ReadUpdateVector(R, Move.Position) || !ReadUpdateVector(R, Move.TransportOffset)
            || !ReadUpdateOrientation(R, Move.Orientation) || !ReadUpdateOrientation(R, Move.TransportOrientation)) return false;
    }
    else if (Flags & UpdateFlag::STATIONARY_POSITION)
    {
        if (!ReadUpdateVector(R, Move.Position) || !ReadUpdateOrientation(R, Move.Orientation)) return false;
    }

    const int32 EarlyTrailerBytes = ((Flags & 0x0008) ? 4 : 0) + ((Flags & UpdateFlag::LOWGUID) ? 4 : 0);
    if (!R.CanRead(EarlyTrailerBytes)) return false;
    R.Skip(EarlyTrailerBytes);
    if (Flags & UpdateFlag::HAS_TARGET)
    {
        uint64 Target = 0;
        if (!ReadPackedUpdateGuid(R, Target)) return false;
    }
    if (Flags & UpdateFlag::TRANSPORT)
    {
        if (!R.CanRead(4)) return false;
        Update.TransportProgress = R.ReadU32();
    }
    if (Flags & UpdateFlag::VEHICLE)
    {
        if (!R.CanRead(8)) return false;
        Update.VehicleId = R.ReadU32();
        if (!FMath::IsFinite(R.ReadFloat())) return false;
    }
    if (Flags & UpdateFlag::ROTATION)
    {
        if (!R.CanRead(8)) return false;
        // Inverse of GameObject::UpdatePackedRotation. The sign of W is folded
        // into the three signed, fixed-point components before transmission.
        const uint64 Packed = R.ReadU64();
        const auto Unpack = [](uint64 Bits, uint32 Sign)
        {
            const uint32 Raw = uint32(Bits) & (2 * Sign - 1);
            return (int32(Raw ^ Sign) - int32(Sign)) / double(Sign);
        };
        const double X = Unpack(Packed >> 42, 1u << 21);
        const double Y = Unpack(Packed >> 21, 1u << 20);
        const double Z = Unpack(Packed, 1u << 20);
        const double W2 = 1.0 - X*X - Y*Y - Z*Z;
        if (W2 >= -1.e-6)
            Update.WorldRotation = FQuat(X, Y, Z, FMath::Sqrt(FMath::Max(0.0, W2))).GetNormalized();
    }
    return true;
}

bool FWowPacketHandler::ReadMovementInfo(FPacketReader& R, FWowMovementInfo& Out)
{
    uint32 Time = 0;
    if (!ParseMovementPayload(R, Out, Time, false) || !R.CanRead(36)) return false;
    float* Speeds[] = {&Out.WalkSpeed, &Out.RunSpeed, &Out.RunBackSpeed, &Out.SwimSpeed, &Out.SwimBackSpeed,
        &Out.FlightSpeed, &Out.FlightBackSpeed, &Out.TurnRate, &Out.PitchRate};
    for (float* Speed : Speeds)
    {
        *Speed = R.ReadFloat();
        if (!FMath::IsFinite(*Speed)) return false;
    }
    return !(Out.MoveFlags & 0x08000000) || ReadCreateSpline(R, Out);
}

bool FWowPacketHandler::ReadUpdateFields(FPacketReader& R, TArray<TPair<uint16, uint32>>& Fields)
{
    if (!R.CanRead(1)) return false;
    const uint8 Count = R.ReadU8();
    if (!R.CanRead(Count * 4)) return false;
    TArray<uint32, TInlineAllocator<8>> Masks;
    for (int32 Index = 0; Index < Count; ++Index) Masks.Add(R.ReadU32());
    for (int32 Block = 0; Block < Count; ++Block)
    {
        const uint32 Mask = Masks[Block];
        for (int32 Bit = 0; Bit < 32; ++Bit)
        {
            if (!(Mask & (1u << Bit))) continue;
            if (!R.CanRead(4)) return false;
            Fields.Emplace(static_cast<uint16>(Block * 32 + Bit), R.ReadU32());
        }
    }
    return true;
}

void FWowPacketHandler::ApplyUpdateBlock(const FObjectUpdate& Update)
{
    const uint64 Guid = Update.Guid;
    if (Update.Type == UpdateType::NEAR_OBJECTS) return;
    if (Update.Type == UpdateType::OUT_OF_RANGE_OBJECTS)
    {
        for (const uint64 Removed : Update.Removed)
        {
            if (Removed == GuildBankGuid) CloseGuildBank();
            CacheGroupUnit(Removed);
            EntityManager.Remove(Removed);
            ++EntitiesDestroyed;
        }
        return;
    }
    if (Update.Type == UpdateType::VALUES)
    {
        FWowEntity* Entity = EntityManager.Find(Guid);
        if (!Entity) return;
        const int32 PreviousHealth = Entity->IsUnit() ? Entity->GetHealth() : 0;
        ApplyUpdateFields(Update.Fields, *Entity);
        if (Guid == EntityManager.LocalPlayerGuid && GuildPermissionGuildId)
            CheckGuildBankMembership();
        if (PreviousHealth > 0 && Entity->IsUnit() && Entity->GetHealth() == 0)
        {
            RecordUnitDeath(Guid);
            OnEntityDeath.Broadcast(Guid);
        }
        if (const uint32 TypeMask = Entity->GetField(ObjectField::TYPE); TypeMask != 0)
        {
            Entity = &EntityManager.PromoteToTyped(Guid, TypeMask);
            Entity->Entry = Entity->GetField(ObjectField::ENTRY);
            Entity->Scale = Entity->GetFieldFloat(ObjectField::SCALE_X);
            if (Entity->Scale == 0.f) Entity->Scale = 1.f;
        }
        if (Guid == EntityManager.LocalPlayerGuid && Entity->IsUnit() && Entity->GetHealth() == 0)
        {
            CloseGuildBank();
            OnPlayerDeath.Broadcast();
        }
        ++EntitiesUpdated;
        EntityManager.OnEntityUpdated.Broadcast(*Entity);
        return;
    }

    FWowEntity& BaseEntity = EntityManager.GetOrCreate(Guid);
    ApplyObjectMovement(BaseEntity, Update.MovementFlags, Update.Movement);
    if (Update.TransportProgress.IsSet())
    {
        BaseEntity.GameObjectTransportProgress = Update.TransportProgress;
        BaseEntity.GameObjectTransportReceivedAt = FPlatformTime::Seconds();
    }
    if (Update.MovementFlags & UpdateFlag::VEHICLE) BaseEntity.VehicleId = Update.VehicleId;
    if (Update.Type == UpdateType::MOVEMENT)
    {
        if (auto* Object = EntityManager.FindGameObject(Guid); Object && (Update.MovementFlags & UpdateFlag::ROTATION))
            Object->WorldRotation = Update.WorldRotation;
        EntityManager.OnEntityUpdated.Broadcast(BaseEntity);
        return;
    }

    BaseEntity.Movement.bPositionFromCreate = (Update.MovementFlags &
        (UpdateFlag::LIVING | UpdateFlag::POSITION | UpdateFlag::STATIONARY_POSITION)) != 0;
    BaseEntity.ObjectTypeId = Update.ObjectType;
    ApplyUpdateFields(Update.Fields, BaseEntity);
    BaseEntity.TypeMask = BaseEntity.GetField(ObjectField::TYPE);
    FWowEntity& Entity = EntityManager.PromoteToTyped(Guid, BaseEntity.TypeMask);
    if (auto* Object = EntityManager.FindGameObject(Guid)) Object->WorldRotation = Update.WorldRotation;
    Entity.ObjectTypeId = Update.ObjectType;
    if (Entity.IsPlayer())
    {
        // A player create omits zero-valued public fields. Materialize those defaults
        // for its appearance, including when a map transfer retained the local entity.
        for (const uint16 Field : {PlayerField::BYTES, PlayerField::BYTES_2})
            if (!Update.Fields.ContainsByPredicate([Field](const auto& Value) { return Value.Key == Field; }))
                Entity.SetField(Field, 0);
    }
    Entity.Entry = Entity.GetField(ObjectField::ENTRY);
    Entity.Scale = Entity.GetFieldFloat(ObjectField::SCALE_X);
    if (Entity.Scale == 0.f) Entity.Scale = 1.f;
    if (Entity.Movement.CreateSpline.IsSet() && WowPacketAudit::Enabled())
    {
        const auto& Move = Entity.Movement;
        const auto& Shape = Move.CreateSpline.GetValue();
        UE_LOG(LogWowObjectUpdate, Log, TEXT("create-spline entry=%u elapsed=%.0f duration=%u mode=%s points=%d"),
            Entity.Entry, Move.SplineElapsed, Move.SplineDuration, Shape.bCatmullRom ? TEXT("catmull-rom") : TEXT("linear"),
            Move.SplineWaypoints.Num());
    }
    ++EntitiesCreated;
    if (Guid == EntityManager.LocalPlayerGuid) RefreshQuestLog();
    EntityManager.OnEntityCreated.Broadcast(Entity);
    if (Entity.IsItem()) OnPlayerInventoryUpdate.Broadcast();
}

void FWowPacketHandler::ApplyUpdateFields(const TArray<TPair<uint16, uint32>>& Fields, FWowEntity& Entity)
{
    if (Fields.IsEmpty()) return;
    const bool bLocalPlayer = Entity.IsPlayer() && Entity.Guid == EntityManager.LocalPlayerGuid;
    bool bInventoryUpdated = false;
    bool bHealthUpdated = false;
    bool bPowerUpdated = false;
    for (const auto& Field : Fields)
    {
        const uint16 Index = Field.Key;
        if (bLocalPlayer && Index == PlayerField::COINAGE && Entity.GetField(Index) != Field.Value)
        {
            bInventoryUpdated = true;
            // Several wallet updates can arrive between two HUD ticks. Retain the
            // exact personal leg of a bank transfer even when a later update supersedes it.
            const int64 Delta = int64(Field.Value) - Entity.GetField(Index);
            if (PendingGuildBankDeposit && PendingGuildBankDeposit->Player == Entity.Guid &&
                Delta == -int64(PendingGuildBankDeposit->Amount))
                PendingGuildBankDeposit->bSawDebit = true;
            if (PendingGuildBankMoneyWithdrawal && PendingGuildBankMoneyWithdrawal->Player == Entity.Guid &&
                Delta == int64(PendingGuildBankMoneyWithdrawal->Amount))
                PendingGuildBankMoneyWithdrawal->bSawCredit = true;
        }
        if (bLocalPlayer && Index == PlayerField::BYTES_2 &&
            Entity.GetFieldByte(Index, 2) != static_cast<uint8>(Field.Value >> 16))
            bInventoryUpdated = true; // Only the bank bag count belongs to inventory.
        Entity.SetField(Index, Field.Value);
        if (Entity.IsItem() && !Field.Value && Index >= ItemField::ENCHANTMENT_1_1
            && Index <= ItemField::ENCHANTMENT_12_3 && (Index - ItemField::ENCHANTMENT_1_1) % 3 == 0)
        {
            EntityManager.UpdateItemEnchantTime(Entity.Guid, (Index - ItemField::ENCHANTMENT_1_1) / 3, 0);
        }
        if (Index == GameObjectField::DYNAMIC && (Entity.ObjectTypeId == 5 || Entity.IsGameObject()))
            Entity.GameObjectTransportDynamicReceivedAt = FPlatformTime::Seconds();
        bInventoryUpdated |= Entity.IsPlayer()
            && ((Index >= PlayerField::INV_SLOT_HEAD && Index <= PlayerField::INV_SLOT_LAST + 1)
                || (Index >= PlayerField::PACK_SLOT_START && Index <= PlayerField::PACK_SLOT_END)
                || (Index >= PlayerField::BANK_SLOT_START && Index <= PlayerField::BANK_SLOT_END)
                || (Index >= PlayerField::BANKBAG_SLOT_1 && Index <= PlayerField::BANKBAG_SLOT_END)
                || (Index >= PlayerField::KEYRING_SLOT_START && Index <= PlayerField::KEYRING_SLOT_END)
                || Index == PlayerField::AMMO_ID);
        bHealthUpdated |= Entity.IsUnit() && (Index == UnitField::HEALTH || Index == UnitField::MAXHEALTH);
        bPowerUpdated |= Entity.IsUnit() && ((Index >= UnitField::POWER1 && Index <= UnitField::POWER7)
            || (Index >= UnitField::MAXPOWER1 && Index <= UnitField::MAXPOWER7));
    }
    if (Entity.Guid == EntityManager.LocalPlayerGuid) RefreshQuestLog();
    if (bInventoryUpdated) OnPlayerInventoryUpdate.Broadcast();
    if (bHealthUpdated) OnUnitHealthUpdate.Broadcast(Entity.Guid);
    if (bPowerUpdated) OnUnitPowerUpdate.Broadcast(Entity.Guid);
}
