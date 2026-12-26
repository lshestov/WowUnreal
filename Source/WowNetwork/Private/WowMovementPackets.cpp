#include "WowConnectionManager.h"
#include "Net/WowWorldSocket.h"
#include "Net/WowPacketAudit.h"
#include "Algo/Find.h"

DEFINE_LOG_CATEGORY_STATIC(LogWowMovement, Log, All);

namespace
{
template<typename T> void AppendMove(TArray<uint8>& Data,T Value)
{
    Data.Append(reinterpret_cast<const uint8*>(&Value),sizeof(Value));
}
void PackedMoveGuid(TArray<uint8>& Data,uint64 Guid)
{
    const int32 MaskPosition=Data.Add(0);
    for (int32 I=0; I<8; ++I)
        if (const uint8 Byte=uint8(Guid>>(I*8))) { Data[MaskPosition]|=uint8(1<<I); Data.Add(Byte); }
}

bool ReadMovementGuid(FPacketReader& Reader, uint64& Guid)
{
    if (!Reader.CanRead(1)) return false;
    int32 GuidBytes = 0;
    for (uint8 Mask = Reader.Data[Reader.Pos]; Mask; Mask >>= 1) GuidBytes += Mask & 1;
    if (!Reader.CanRead(1 + GuidBytes)) return false;
    Guid = Reader.ReadPackedGuid();
    return Guid != 0;
}

void ApplyRootOrder(FWowMovementInfo& Move, bool bRooted)
{
    using namespace WowMovementFlags;
    Move.MoveFlags &= ~(ROOT | PENDING_ROOT);
    if (!bRooted) return;
    if (Move.MoveFlags & FALLING)
        Move.MoveFlags |= PENDING_ROOT;
    else
    {
        Move.MoveFlags &= ~(0x3Fu | PITCH_UP | PITCH_DOWN | ASCENDING | DESCENDING);
        Move.MoveFlags |= ROOT;
    }
}

void ApplySplineFlight(FWowMovementInfo& Move, bool Enable)
{
    using namespace WowMovementFlags;
    uint32& Flags = Move.MoveFlags;
    if (Enable)
    {
        // StartFlight uses the existing permission. The separate player grant carries a counter.
        if (!(Flags & CAN_FLY) || (Flags & PENDING_ROOT)) return;
        Flags = (Flags & ~(FALLING | FALLING_FAR | SWIMMING | SPLINE_ELEVATION)) | FLYING;
        Move.SplineFlightFallStartedAt = 0;
        constexpr uint32 Forward = 1, Backward = 2, Left = 4, Right = 8;
        if (Flags & PENDING_STOP)
        {
            Flags &= ~(Forward | Backward);
            Move.bHasActiveSpline = false;
        }
        if (Flags & PENDING_STRAFE_STOP) Flags &= ~(Left | Right);
        if (Flags & (PENDING_FORWARD | PENDING_BACKWARD))
            Flags = (Flags & ~(Forward | Backward)) | ((Flags & PENDING_FORWARD) ? Forward : Backward);
        if (!(Move.MoveFlags2 & WowMovementFlag2::NoStrafe) && (Flags & (PENDING_STRAFE_LEFT | PENDING_STRAFE_RIGHT)))
            Flags = (Flags & ~(Left | Right)) | ((Flags & PENDING_STRAFE_LEFT) ? Left : Right);
        Flags &= ~(PENDING_STOP | PENDING_STRAFE_STOP | PENDING_FORWARD | PENDING_BACKWARD | PENDING_STRAFE_LEFT | PENDING_STRAFE_RIGHT);
        return;
    }

    Flags &= ~(PITCH_UP | PITCH_DOWN | ASCENDING | DESCENDING | FLYING);
    Move.Pitch = 0;
    const uint32 Spline = Move.bHasActiveSpline ? Move.SplineFlags : 0;
    if ((Flags & (ON_TRANSPORT | ROOT | FALLING | SWIMMING | DISABLE_GRAVITY))
        || (Move.MoveFlags2 & WowMovementFlag2::DisableGravity)
        || (Spline & (WowSplineFlags::Falling | WowSplineFlags::Parabolic | WowSplineFlags::Flying))) return;
    Flags = (Flags & ~SPLINE_ELEVATION) | FALLING;
    Move.FallTime = 0;
    Move.JumpZSpeed = 0;
    Move.SplineFlightFallStartedAt = FPlatformTime::Seconds();
}
}

TArray<uint8> UWowConnectionManager::BuildMovementPacket(uint64 Guid,const FWowMovementInfo& Move,uint32 TimeMilliseconds,
    TOptional<uint32> OrderCounter)
{
    TArray<uint8> Data;
    PackedMoveGuid(Data,Guid);
    if (OrderCounter.IsSet()) AppendMove(Data, OrderCounter.GetValue());
    AppendMove(Data,Move.MoveFlags); AppendMove(Data,Move.MoveFlags2); AppendMove(Data,TimeMilliseconds);
    AppendMove(Data,float(Move.Position.X)); AppendMove(Data,float(Move.Position.Y)); AppendMove(Data,float(Move.Position.Z)); AppendMove(Data,Move.Orientation);
    if (Move.MoveFlags&0x00000200)
    {
        PackedMoveGuid(Data,Move.TransportGuid);
        AppendMove(Data,float(Move.TransportOffset.X)); AppendMove(Data,float(Move.TransportOffset.Y)); AppendMove(Data,float(Move.TransportOffset.Z));
        AppendMove(Data,Move.TransportOrientation); AppendMove(Data,Move.TransportTime); AppendMove(Data,Move.TransportSeat);
        if (Move.MoveFlags2 & WowMovementFlag2::InterpolatedMovement) AppendMove(Data,Move.TransportTime2);
    }
    if ((Move.MoveFlags&(0x00200000|0x02000000)) || (Move.MoveFlags2 & WowMovementFlag2::AlwaysAllowPitching)) AppendMove(Data,Move.Pitch);
    AppendMove(Data,Move.FallTime);
    if (Move.MoveFlags&0x00001000)
    {
        AppendMove(Data,Move.JumpZSpeed); AppendMove(Data,Move.JumpSinAngle); AppendMove(Data,Move.JumpCosAngle); AppendMove(Data,Move.JumpXYSpeed);
    }
    if (Move.MoveFlags&0x04000000) AppendMove(Data,Move.SplineElevation);
    return Data;
}

TArray<uint8> UWowConnectionManager::BuildTransportChangeMovementPacket(uint64 Guid, const FWowMovementInfo& Movement,
    uint32 TimeMilliseconds, uint32 PreviousTransportTime)
{
    FWowMovementInfo Report = Movement;
    // Wrath includes the transport block on both edges. On disembark its zero GUID
    // is accompanied by the mover's world pose and the preceding transport time.
    Report.MoveFlags |= WowMovementFlags::ON_TRANSPORT;
    Report.MoveFlags2 &= ~WowMovementFlag2::InterpolatedMovement;
    Report.TransportSeat = -1;
    if (!Report.TransportGuid)
    {
        Report.TransportOffset = Report.Position;
        Report.TransportOrientation = Report.Orientation;
        Report.TransportTime = PreviousTransportTime;
    }
    else if (PreviousTransportTime != Report.TransportTime)
    {
        Report.MoveFlags2 |= WowMovementFlag2::InterpolatedMovement;
        Report.TransportTime2 = PreviousTransportTime;
    }
    return BuildMovementPacket(Guid, Report, TimeMilliseconds);
}

void UWowConnectionManager::SendMovementInfo(int32 Opcode,const FWowMovementInfo& Movement,uint64 ControlledGuid)
{
    if (!WorldSocket.IsValid() || State!=EWowSessionState::WorldInGame) return;
    const uint64 Guid=ControlledGuid ? ControlledGuid : PacketHandler.EntityManager.LocalPlayerGuid;
    if (!Guid || PacketHandler.GetActiveMover()!=Guid) return;
    PacketHandler.RememberLocalMovement(Guid, Movement);
    uint32 PreviousTransportTime = 0;
    if (auto* Local=PacketHandler.EntityManager.FindUnit(Guid))
    {
        auto& Current=Local->Movement;
        PreviousTransportTime = Current.TransportTime;
        Current.Position=Movement.Position; Current.Orientation=Movement.Orientation; Current.MoveFlags=Movement.MoveFlags;
        Current.MoveFlags2=Movement.MoveFlags2;
        Current.TransportGuid=Movement.TransportGuid; Current.TransportOffset=Movement.TransportOffset;
        Current.TransportOrientation=Movement.TransportOrientation; Current.TransportSeat=Movement.TransportSeat;
        Current.TransportTime=Movement.TransportTime; Current.TransportTime2=Movement.TransportTime2;
        Current.SplineElevation=Movement.SplineElevation; Current.Pitch=Movement.Pitch;
    }
    // The protocol clock is milliseconds, independent of the CPU cycle counter.
    const uint32 Time=uint32(uint64(FPlatformTime::Seconds()*1000.0));
    auto Body = Opcode == WowOpcode::CMSG_MOVE_CHNG_TRANSPORT
        ? BuildTransportChangeMovementPacket(Guid, Movement, Time, PreviousTransportTime)
        : BuildMovementPacket(Guid, Movement, Time);
    WorldSocket->SendPacket(uint32(Opcode), Body);
}

void FWowPacketHandler::RememberLocalMovement(uint64 Guid, const FWowMovementInfo& Movement)
{
    LastLocalMovementGuid = Guid;
    LastLocalMovement = Movement;
}

void FWowPacketHandler::SendMovementOrderAck(uint16 Opcode, uint64 Guid, uint32 Counter,
    const FWowMovementInfo& Movement, TOptional<float> Value)
{
    if (!OnSendPacket.IsBound()) return;
    const uint32 Time = uint32(uint64(FPlatformTime::Seconds() * 1000.0));
    TArray<uint8> Ack = UWowConnectionManager::BuildMovementPacket(Guid, Movement, Time, Counter);
    if (Value.IsSet()) AppendMove(Ack, Value.GetValue());
    OnSendPacket.Execute(Opcode, Ack);
}

void FWowPacketHandler::BeginVehicleSeatChange(uint64 Rider)
{
    // A full or unavailable seat can leave a request without a server reply.
    ExpireVehicleSeatChange(FPlatformTime::Seconds());
    if (PendingSeatChange.Rider == 0)
    {
        PendingSeatChange.Rider = Rider;
        PendingSeatChange.Deadline = FPlatformTime::Seconds() + 2.0;
    }
}

void FWowPacketHandler::ExpireVehicleSeatChange(double Now)
{
    if (PendingSeatChange.Rider && Now >= PendingSeatChange.Deadline)
        FinishVehicleSeatChange();
}

void FWowPacketHandler::FinishVehicleSeatChange()
{
    const uint64 Guid = PendingSeatChange.Rider;
    auto Orders = MoveTemp(PendingSeatChange.RootOrders);
    PendingSeatChange = {};
    const auto* Rider = EntityManager.GetLocalPlayer();
    if (!Rider || Rider->Guid != Guid || Orders.IsEmpty()) return;

    // Server reboarding can issue unroot, a dismount spline and root before the
    // actual seat arrives. The realm applies the transport in *each* movement ACK.
    using namespace WowMovementFlags;
    for (const FSeatRootOrder& Order : Orders)
    {
        FWowMovementInfo Pose = Rider->Movement;
        if (Pose.TransportGuid)
        {
            Pose.MoveFlags |= ON_TRANSPORT;
            Pose.MoveFlags &= ~(FALLING | FALLING_FAR);
        }
        else
            Pose.MoveFlags &= ~ON_TRANSPORT;
        ApplyRootOrder(Pose, Order.AckOpcode == WowOpcode::CMSG_FORCE_MOVE_ROOT_ACK);
        SendMovementOrderAck(Order.AckOpcode, Guid, Order.Counter, Pose);
    }
}

void FWowPacketHandler::HandleLocalKnockBack(FPacketReader& Reader)
{
    uint64 Guid;
    if (!ReadMovementGuid(Reader, Guid) || Reader.Remaining()!=20 || Guid!=GetActiveMover()) return;
    auto* Unit=EntityManager.FindUnit(Guid);
    if (!Unit) return;
    const uint32 Counter=Reader.ReadU32();
    const float Cos=Reader.ReadFloat(), Sin=Reader.ReadFloat(), XY=Reader.ReadFloat(), Z=Reader.ReadFloat();
    if (!FMath::IsFinite(Cos) || !FMath::IsFinite(Sin) || !FMath::IsFinite(XY) || XY<0 || !FMath::IsFinite(Z)) return;
    auto Move=LastLocalMovementGuid==Guid ? LastLocalMovement : Unit->Movement;
    using namespace WowMovementFlags;
    if (Move.MoveFlags & ROOT) Move.MoveFlags |= PENDING_ROOT;
    Move.MoveFlags &= ~(ROOT|SWIMMING|FLYING|CAN_FLY|ASCENDING|DESCENDING|FALLING_FAR|0x04000002u);
    Move.MoveFlags |= FALLING|0x00004001u; // FORWARD | PENDING_STOP during forced displacement
    Move.FallTime=0;
    Move.JumpCosAngle=Cos; Move.JumpSinAngle=Sin; Move.JumpXYSpeed=XY; Move.JumpZSpeed=Z;
    if (Guid==EntityManager.LocalPlayerGuid) OnLocalKnockBack.Broadcast(Move);
    Unit->Movement=Move;
    RememberLocalMovement(Guid,Move);
    SendMovementOrderAck(WowOpcode::CMSG_MOVE_KNOCK_BACK_ACK,Guid,Counter,Move);
    if (WowPacketAudit::Enabled())
        UE_LOG(LogWowMovement, Log, TEXT("knockback mover=%016llX counter=%u cos=%.4f sin=%.4f xy=%.3f z=%.3f flags=%08X"),
            Guid,Counter,Cos,Sin,XY,Z,Move.MoveFlags);
}

void FWowPacketHandler::HandleObserverKnockBack(FPacketReader& Reader)
{
    uint64 Guid;
    if (!ReadMovementGuid(Reader,Guid) || Guid==GetActiveMover() || Reader.Remaining()<16) return;
    auto* Unit=EntityManager.FindUnit(Guid);
    if (!Unit) return;
    FPacketReader Payload(Reader.Data+Reader.Pos,Reader.Remaining()-16);
    auto Move=Unit->Movement;
    uint32 Stamp;
    if (!ParseMovementPayload(Payload,Move,Stamp)) return;
    Reader.Skip(Payload.Pos);
    const float Sin=Reader.ReadFloat(), Cos=Reader.ReadFloat(), XY=Reader.ReadFloat(), Z=Reader.ReadFloat();
    if (!FMath::IsFinite(Cos) || !FMath::IsFinite(Sin) || !FMath::IsFinite(XY) || XY<0 || !FMath::IsFinite(Z)) return;
    Move.JumpSinAngle=Sin; Move.JumpCosAngle=Cos; Move.JumpXYSpeed=XY; Move.JumpZSpeed=Z;
    Move.KnockbackReceivedAt=FPlatformTime::Seconds();
    Unit->Movement=Move;
    EntityManager.OnEntityUpdated.Broadcast(*Unit);
    if (WowPacketAudit::Enabled())
        UE_LOG(LogWowMovement, Log, TEXT("knockback-observer mover=%016llX xy=%.3f z=%.3f"),Guid,XY,Z);
}

void FWowPacketHandler::HandleClientControl(FPacketReader& Reader)
{
    uint64 Guid;
    if (!ReadMovementGuid(Reader,Guid) || Reader.Remaining()!=1) return;
    const uint8 Allowed=Reader.ReadU8();
    if (Allowed>1) return;
    ClientControlOrders.Add(Guid,Allowed!=0);
    ReconcileClientControl();
    if (WowPacketAudit::Enabled())
        UE_LOG(LogWowMovement, Log, TEXT("client-control guid=%016llX allowed=%d active=%016llX"),Guid,Allowed,GetActiveMover());
}

void FWowPacketHandler::ReconcileClientControl()
{
    const auto* Player=EntityManager.GetLocalPlayer();
    if (!Player || ClientControlOrders.IsEmpty()) return;
    const uint64 Camera=Player->GetField64(PlayerField::FARSIGHT);
    const auto* CameraUnit = Camera ? EntityManager.FindUnit(Camera) : nullptr;
    // Keep an explicitly ordered viewpoint pending while it is missing. A late
    // removal or create must not hand input to the hunter before FARSIGHT clears.
    const bool bOrderedCamera = Camera && ClientControlOrders.Contains(Camera);
    const uint64 View = CameraUnit || bOrderedCamera ? Camera : Player->Guid;
    const bool* Order=ClientControlOrders.Find(View);
    const uint64 Next = View == Player->Guid ? (!Order || *Order ? View : 0) : (CameraUnit && Order && *Order ? View : 0);
    const uint64 Previous=GetActiveMover();
    if (Next==Previous) return;
    ActiveMoverOverride=Next;
    if (Previous==Player->Guid && !Player->Movement.bHasActiveSpline)
    {
        auto Move=LastLocalMovementGuid==Previous ? LastLocalMovement : Player->Movement;
        Move.MoveFlags &= ~(0xFu|WowMovementFlags::PITCH_UP|WowMovementFlags::PITCH_DOWN);
        const uint32 Time=uint32(uint64(FPlatformTime::Seconds()*1000.0));
        OnSendPacket.ExecuteIfBound(WowOpcode::CMSG_MOVE_NOT_ACTIVE_MOVER,UWowConnectionManager::BuildMovementPacket(Previous,Move,Time));
    }
    if (Next)
    {
        TArray<uint8> Body;
        AppendMove(Body,Next);
        OnSendPacket.ExecuteIfBound(WowOpcode::CMSG_SET_ACTIVE_MOVER,Body);
    }
    OnLocalMovementControl.Broadcast(Next==Player->Guid);
}

void FWowPacketHandler::HandleMultipleMoves(FPacketReader& Reader)
{
    if (!Reader.CanRead(4)) return;
    const uint32 PackedBytes = Reader.ReadU32();
    if (PackedBytes != uint32(Reader.Remaining())) return;

    struct FMoveFrame { uint16 Opcode; int32 Offset; int32 Length; };
    TArray<FMoveFrame, TInlineAllocator<4>> Frames;
    while (Reader.Remaining() > 0)
    {
        const int32 Size = Reader.ReadU8();
        if (Size < 2 || Size > Reader.Remaining()) return;
        const uint16 Opcode = Reader.ReadU16();
        if (Opcode == WowOpcode::SMSG_MULTIPLE_MOVES || Opcode == 0x02FB) return; // Compressed moves wrapper.
        Frames.Add({Opcode, Reader.Pos, Size - 2});
        Reader.Skip(Size - 2);
    }

    // Validate every frame boundary before dispatching any of the child messages.
    for (const FMoveFrame& Frame : Frames)
        HandlePacket(Frame.Opcode, TArray<uint8>(Reader.Data + Frame.Offset, Frame.Length));
}

bool FWowPacketHandler::HandleMovementOrder(uint16 Opcode, const TArray<uint8>& Data)
{
    using namespace WowOpcode;
    struct FSplineSpeedOrder { uint16 Opcode; float FWowMovementInfo::*Value; };
    static constexpr FSplineSpeedOrder SplineOrders[] = {
        {SMSG_SPLINE_SET_RUN_SPEED, &FWowMovementInfo::RunSpeed},
        {SMSG_SPLINE_SET_RUN_BACK_SPEED, &FWowMovementInfo::RunBackSpeed},
        {SMSG_SPLINE_SET_SWIM_SPEED, &FWowMovementInfo::SwimSpeed},
        {SMSG_SPLINE_SET_WALK_SPEED, &FWowMovementInfo::WalkSpeed},
        {SMSG_SPLINE_SET_SWIM_BACK_SPEED, &FWowMovementInfo::SwimBackSpeed},
        {SMSG_SPLINE_SET_TURN_RATE, &FWowMovementInfo::TurnRate},
        {SMSG_SPLINE_SET_FLIGHT_SPEED, &FWowMovementInfo::FlightSpeed},
        {SMSG_SPLINE_SET_FLIGHT_BACK_SPEED, &FWowMovementInfo::FlightBackSpeed},
        {SMSG_SPLINE_SET_PITCH_RATE, &FWowMovementInfo::PitchRate}
    };
    static constexpr FSplineSpeedOrder ObserverOrders[] = {
        {MSG_MOVE_SET_RUN_SPEED, &FWowMovementInfo::RunSpeed},
        {MSG_MOVE_SET_RUN_BACK_SPEED, &FWowMovementInfo::RunBackSpeed},
        {MSG_MOVE_SET_SWIM_SPEED, &FWowMovementInfo::SwimSpeed},
        {MSG_MOVE_SET_WALK_SPEED, &FWowMovementInfo::WalkSpeed},
        {MSG_MOVE_SET_SWIM_BACK_SPEED, &FWowMovementInfo::SwimBackSpeed},
        {MSG_MOVE_SET_TURN_RATE, &FWowMovementInfo::TurnRate},
        {MSG_MOVE_SET_FLIGHT_SPEED, &FWowMovementInfo::FlightSpeed},
        {MSG_MOVE_SET_FLIGHT_BACK_SPEED, &FWowMovementInfo::FlightBackSpeed},
        {MSG_MOVE_SET_PITCH_RATE, &FWowMovementInfo::PitchRate}
    };
    const FSplineSpeedOrder* ObserverOrder = Algo::FindBy(ObserverOrders, Opcode, &FSplineSpeedOrder::Opcode);
    const FSplineSpeedOrder* SplineOrder = Algo::FindBy(SplineOrders, Opcode, &FSplineSpeedOrder::Opcode);
    const bool bRootOrder = Opcode == SMSG_FORCE_MOVE_ROOT || Opcode == SMSG_FORCE_MOVE_UNROOT;
    const bool bLocalHeightOrder = Opcode == SMSG_MOVE_SET_COLLISION_HGT;
    const bool bObserverHeight = Opcode == MSG_MOVE_SET_COLLISION_HGT;
    const bool bSwimMode = Opcode == SMSG_SPLINE_MOVE_START_SWIM || Opcode == SMSG_SPLINE_MOVE_STOP_SWIM;
    const bool bWalkMode = Opcode == SMSG_SPLINE_MOVE_SET_WALK_MODE || Opcode == SMSG_SPLINE_MOVE_SET_RUN_MODE;
    const bool bSplineRoot = Opcode == SMSG_SPLINE_MOVE_ROOT || Opcode == SMSG_SPLINE_MOVE_UNROOT;
    const bool bGravity = Opcode == SMSG_SPLINE_MOVE_GRAVITY_ENABLE || Opcode == SMSG_SPLINE_MOVE_GRAVITY_DISABLE;
    const bool bSplineFlight = Opcode == SMSG_SPLINE_MOVE_SET_FLYING || Opcode == SMSG_SPLINE_MOVE_UNSET_FLYING;
    const bool bObserverFlight = Opcode == MSG_MOVE_UPDATE_CAN_FLY || Opcode == CMSG_MOVE_SET_FLY;
    if (!ObserverOrder && !SplineOrder && !bRootOrder && !bLocalHeightOrder && !bObserverHeight && !bSwimMode && !bWalkMode && !bSplineRoot && !bGravity && !bSplineFlight && !bObserverFlight) return false;

    FPacketReader Reader(Data);
    uint64 Guid;
    if (!ReadMovementGuid(Reader, Guid)) return true;
    FWowEntity* Entity = EntityManager.Find(Guid);
    if (!Entity || !Entity->IsUnit()) return true;

    if (bObserverFlight)
    {
        // The paired realm forwards the original takeoff opcode to observers.
        // Both observer forms exclude the originating session and never require an ACK.
        if (Guid == EntityManager.LocalPlayerGuid || Guid == GetActiveMover()) return true;
        using namespace WowMovementFlags;
        const FWowMovementInfo& Previous = Entity->Movement;
        FWowMovementInfo Movement = Previous;
        uint32 Time = 0;
        if (!ParseMovementPayload(Reader, Movement, Time)) return true;
        if (Opcode == MSG_MOVE_UPDATE_CAN_FLY && !(Movement.MoveFlags & CAN_FLY) && ((Previous.MoveFlags | Movement.MoveFlags) & FLYING))
        {
            // Stock OnUpdateCanFly stops flight on revocation. Keep the server's authoritative fall status.
            Movement.MoveFlags &= ~(FLYING | ASCENDING | DESCENDING | PITCH_UP | PITCH_DOWN);
            Movement.Pitch = 0.0f;
        }
        constexpr uint32 SplineEnabled = 0x08000000;
        if ((Movement.MoveFlags & SplineEnabled) && Previous.bHasActiveSpline)
        {
            Movement.bHasActiveSpline = true;
            Movement.SplineWaypoints = Previous.SplineWaypoints;
            Movement.CreateSpline = Previous.CreateSpline;
        }
        if (WowPacketAudit::Enabled())
            UE_LOG(LogWowMovement, Log, TEXT("observer-flight opcode=0x%04X guid=%016llX before=%08X flags=%08X pitch=%.5f z=%.3f"),
                Opcode, Guid, Previous.MoveFlags, Movement.MoveFlags, Movement.Pitch, Movement.Position.Z);
        Entity->Movement = MoveTemp(Movement);
        EntityManager.OnEntityUpdated.Broadcast(*Entity);
        return true;
    }

    if (bSplineFlight)
    {
        if (Reader.Remaining()) return true;
        auto& Movement = Entity->Movement;
        const uint32 Before = Movement.MoveFlags;
        const bool Enabled = Opcode == SMSG_SPLINE_MOVE_SET_FLYING;
        ApplySplineFlight(Movement, Enabled);
        if (WowPacketAudit::Enabled())
            UE_LOG(LogWowMovement, Log, TEXT("spline-flight guid=%016llX enabled=%d before=%08X flags=%08X"), Guid, Enabled, Before, Movement.MoveFlags);
        EntityManager.OnEntityUpdated.Broadcast(*Entity);
        return true;
    }
    if (bGravity)
    {
        if (Reader.Remaining()) return true;
        using namespace WowMovementFlags;
        auto& Movement = Entity->Movement;
        const bool Enabled = Opcode == SMSG_SPLINE_MOVE_GRAVITY_ENABLE;
        if (Enabled) Movement.MoveFlags &= ~DISABLE_GRAVITY;
        else
        {
            Movement.MoveFlags |= DISABLE_GRAVITY;
            if (!(Movement.bHasActiveSpline && (Movement.SplineFlags & WowSplineFlags::Falling)))
            {
                Movement.MoveFlags &= ~(FALLING | FALLING_FAR);
                Movement.FallTime=0;
                Movement.SplineFlightFallStartedAt=0;
            }
        }
        if (WowPacketAudit::Enabled())
            UE_LOG(LogWowMovement, Log, TEXT("spline-gravity guid=%016llX enabled=%d flags=%08X"), Guid, Enabled, Movement.MoveFlags);
        EntityManager.OnEntityUpdated.Broadcast(*Entity);
        return true;
    }
    if (bSplineRoot)
    {
        if (Reader.Remaining()) return true;
        using namespace WowMovementFlags;
        auto& Movement = Entity->Movement;
        if (Opcode == SMSG_SPLINE_MOVE_ROOT)
        {
            // Stop the uncontrolled unit at its current authoritative position; keep its facing and surface mode.
            Movement.MoveFlags &= ~(0x0Fu | PITCH_UP | PITCH_DOWN | FALLING | FALLING_FAR | ASCENDING | DESCENDING | FLYING | 0x0C000000u);
            Movement.MoveFlags |= ROOT;
            Movement.bHasActiveSpline = false;
            Movement.SplineWaypoints.Reset();
            Movement.CreateSpline.Reset();
        }
        else Movement.MoveFlags &= ~ROOT;
        EntityManager.OnEntityUpdated.Broadcast(*Entity);
        return true;
    }
    if (bSwimMode || bWalkMode)
    {
        if (Reader.Remaining()) return true;
        const uint32 Flag = bSwimMode ? WowMovementFlags::SWIMMING : 0x100u; // MOVEFLAG_WALKING
        const bool Enabled = Opcode == SMSG_SPLINE_MOVE_START_SWIM || Opcode == SMSG_SPLINE_MOVE_SET_WALK_MODE;
        if (Enabled) Entity->Movement.MoveFlags |= Flag;
        else Entity->Movement.MoveFlags &= ~Flag;
        if (bSwimMode && WowPacketAudit::Enabled())
            UE_LOG(LogWowMovement, Log, TEXT("spline-swim guid=%016llX enabled=%d flags=%08X"), Guid, Enabled, Entity->Movement.MoveFlags);
        EntityManager.OnEntityUpdated.Broadcast(*Entity);
        return true;
    }

    if (SplineOrder)
    {
        if (Reader.Remaining() != 4) return true;
        const float Value = Reader.ReadFloat();
        if (!FMath::IsFinite(Value) || Value < 0.0f) return true;
        // Active spline position remains governed by the server's route and duration.
        Entity->Movement.*(SplineOrder->Value) = Value;
        EntityManager.OnEntityUpdated.Broadcast(*Entity);
        return true;
    }

    if (bObserverHeight || ObserverOrder)
    {
        if (Guid == EntityManager.LocalPlayerGuid || Reader.Remaining() < 4) return true;
        FPacketReader MovementReader(Reader.Data + Reader.Pos, Reader.Remaining() - 4);
        FPacketReader ValueReader(Data.GetData() + Data.Num() - 4, 4);
        const float Value = ValueReader.ReadFloat();
        FWowMovementInfo Movement = Entity->Movement;
        uint32 Time = 0;
        if (!FMath::IsFinite(Value) || Value < 0.0f || (bObserverHeight && Value == 0.0f)) return true;
        if (!ParseMovementPayload(MovementReader, Movement, Time)) return true;
        if (ObserverOrder)
            Movement.*(ObserverOrder->Value) = Value;
        else
            Movement.CollisionHeight = Value;
        Entity->Movement = MoveTemp(Movement);
        EntityManager.OnEntityUpdated.Broadcast(*Entity);
        return true;
    }

    const bool bControlledRemoteRoot = bRootOrder && Guid != EntityManager.LocalPlayerGuid && Guid == GetActiveMover();
    if ((Guid != EntityManager.LocalPlayerGuid && !bControlledRemoteRoot) || Reader.Remaining() != (bRootOrder ? 4 : 8)) return true;
    const uint32 Counter = Reader.ReadU32();
    FWowMovementInfo Report = LastLocalMovementGuid == Guid ? LastLocalMovement : Entity->Movement;
    if (bRootOrder)
    {
        using namespace WowMovementFlags;
        const bool bRooted = Opcode == SMSG_FORCE_MOVE_ROOT;
        if (bRooted && Entity->Movement.bHasActiveSpline)
        {
            Report.bHasActiveSpline = false;
            Report.SplineWaypoints.Reset();
            Report.MoveFlags &= ~0x08000000u; // Clear server spline ownership on a local force-root.
            Entity->Movement.bHasActiveSpline = false;
            Entity->Movement.SplineWaypoints.Reset();
        }

        if (!bControlledRemoteRoot) OnLocalRootChanged.Broadcast(bRooted, Report);
        ApplyRootOrder(Report, bRooted);
        Entity->Movement.MoveFlags = Report.MoveFlags;
        RememberLocalMovement(Guid, Report);
        const uint16 AckOpcode = bRooted ? CMSG_FORCE_MOVE_ROOT_ACK : CMSG_FORCE_MOVE_UNROOT_ACK;
        if (PendingSeatChange.Rider == Guid)
            PendingSeatChange.RootOrders.Add(FSeatRootOrder{AckOpcode, Counter});
        else
            SendMovementOrderAck(AckOpcode, Guid, Counter, Report);
    }
    else
    {
        const float Height = Reader.ReadFloat();
        if (!FMath::IsFinite(Height) || Height <= 0.0f) return true;
        OnLocalCollisionHeightChanged.Broadcast(Height, Report);
        Report.CollisionHeight = Height;
        Entity->Movement.CollisionHeight = Height;
        RememberLocalMovement(Guid, Report);
        SendMovementOrderAck(CMSG_MOVE_SET_COLLISION_HGT_ACK, Guid, Counter, Report, Height);
    }
    return true;
}

bool FWowPacketHandler::HandleMovementEffect(uint16 Opcode, const TArray<uint8>& Data)
{
    using namespace WowOpcode;
    using namespace WowMovementFlags;
    struct FMovementEffect
    {
        uint16 Enable, Disable, Ack, Observer, SplineEnable, SplineDisable;
        uint32 Flag;
    };
    static constexpr FMovementEffect Effects[] = {
        {SMSG_MOVE_WATER_WALK, SMSG_MOVE_LAND_WALK, CMSG_MOVE_WATER_WALK_ACK, MSG_MOVE_WATER_WALK,
            SMSG_SPLINE_MOVE_WATER_WALK, SMSG_SPLINE_MOVE_LAND_WALK, WATER_WALK},
        {SMSG_MOVE_FEATHER_FALL, SMSG_MOVE_NORMAL_FALL, CMSG_MOVE_FEATHER_FALL_ACK, MSG_MOVE_FEATHER_FALL,
            SMSG_SPLINE_MOVE_FEATHER_FALL, SMSG_SPLINE_MOVE_NORMAL_FALL, SAFE_FALL},
        {SMSG_MOVE_SET_HOVER, SMSG_MOVE_UNSET_HOVER, CMSG_MOVE_HOVER_ACK, MSG_MOVE_HOVER,
            SMSG_SPLINE_MOVE_SET_HOVER, SMSG_SPLINE_MOVE_UNSET_HOVER, HOVER}
    };
    const FMovementEffect* Effect = Algo::FindByPredicate(Effects, [Opcode](const FMovementEffect& Candidate)
    {
        return Opcode == Candidate.Enable || Opcode == Candidate.Disable || Opcode == Candidate.Observer
            || Opcode == Candidate.SplineEnable || Opcode == Candidate.SplineDisable;
    });
    if (!Effect) return false;

    FPacketReader Reader(Data);
    uint64 Guid;
    if (!ReadMovementGuid(Reader, Guid)) return true;
    FWowEntity* Entity = EntityManager.Find(Guid);
    if (!Entity || !Entity->IsUnit()) return true;
    const bool bLocal = Guid == EntityManager.LocalPlayerGuid;
    if (Opcode == Effect->Observer)
    {
        if (bLocal) return true;
        FWowMovementInfo Movement = Entity->Movement;
        uint32 Time = 0;
        if (!ParseMovementPayload(Reader, Movement, Time)) return true;
        Entity->Movement = MoveTemp(Movement);
        EntityManager.OnEntityUpdated.Broadcast(*Entity);
        return true;
    }

    const bool bForceOrder = Opcode == Effect->Enable || Opcode == Effect->Disable;
    const bool bEnable = Opcode == Effect->Enable || Opcode == Effect->SplineEnable;
    if (Reader.Remaining() != (bForceOrder ? 4 : 0) || (bForceOrder && !bLocal)) return true;
    const auto ApplyFlag = [Effect, bEnable](uint32 Flags)
    {
        return bEnable ? Flags | Effect->Flag : Flags & ~Effect->Flag;
    };
    if (!bLocal)
    {
        Entity->Movement.MoveFlags = ApplyFlag(Entity->Movement.MoveFlags);
        EntityManager.OnEntityUpdated.Broadcast(*Entity);
        return true;
    }

    FWowMovementInfo Report = LastLocalMovementGuid == Guid ? LastLocalMovement : Entity->Movement;
    const uint32 Flags = ApplyFlag(Entity->Movement.MoveFlags) & SurfaceEffects;
    Report.MoveFlags = (Report.MoveFlags & ~SurfaceEffects) | Flags;
    OnLocalSurfaceEffectsChanged.Broadcast(Flags, Report);
    Entity->Movement.MoveFlags = Report.MoveFlags;
    RememberLocalMovement(Guid, Report);
    if (bForceOrder)
        SendMovementOrderAck(Effect->Ack, Guid, Reader.ReadU32(), Report, bEnable ? 1.0f : 0.0f);
    return true;
}

void FWowPacketHandler::HandleLocalFlightPermission(bool bCanFly, const TArray<uint8>& Data)
{
    if (Data.IsEmpty()) return;
    int32 GuidBytes = 0;
    for (uint8 Mask = Data[0]; Mask; Mask >>= 1) GuidBytes += Mask & 1;
    if (Data.Num() != 1 + GuidBytes + int32(sizeof(uint32))) return;

    FPacketReader Reader(Data);
    const uint64 Guid = Reader.ReadPackedGuid();
    auto* Player = EntityManager.GetLocalPlayer();
    if (!Player || Guid != Player->Guid) return;

    const uint32 Counter = Reader.ReadU32();
    FWowMovementInfo Report = LastLocalMovementGuid == Guid ? LastLocalMovement : Player->Movement;
    if (bCanFly)
    {
        Report.MoveFlags |= WowMovementFlags::CAN_FLY;
    }
    else
    {
        Report.MoveFlags &= ~WowMovementFlags::CAN_FLY;
        if (Report.MoveFlags & WowMovementFlags::FLYING)
        {
            Report.MoveFlags &= ~(WowMovementFlags::FLYING | WowMovementFlags::ASCENDING |
                WowMovementFlags::DESCENDING | WowMovementFlags::PITCH_UP | WowMovementFlags::PITCH_DOWN);
            Report.MoveFlags |= WowMovementFlags::FALLING;
            Report.Pitch = 0.0f;
            Report.FallTime = 0;
            Report.JumpZSpeed = 0.0f;
            Report.JumpSinAngle = 0.0f;
            Report.JumpCosAngle = 1.0f;
            Report.JumpXYSpeed = 0.0f;
        }
    }

    // The local mover can sample its current pose and apply the physics transition before the ACK.
    OnLocalFlightPermissionChanged.Broadcast(bCanFly, Report);
    RememberLocalMovement(Guid, Report);
    Player->Movement.MoveFlags = Report.MoveFlags;

    if (OnSendPacket.IsBound())
    {
        const uint32 Time = uint32(uint64(FPlatformTime::Seconds() * 1000.0));
        TArray<uint8> Ack = UWowConnectionManager::BuildMovementPacket(Guid, Report, Time, Counter);
        const float Apply = bCanFly ? 1.0f : 0.0f;
        AppendMove(Ack, Apply);
        OnSendPacket.Execute(WowOpcode::CMSG_MOVE_SET_CAN_FLY_ACK, Ack);
        UE_LOG(LogWowMovement, Verbose, TEXT("Flight permission enabled=%d guid=%llu ACK counter=%u flags=0x%08X z=%.2f apply=%.1f"),
            bCanFly, Guid, Counter, Report.MoveFlags, Report.Position.Z, Apply);
    }
}

bool FWowPacketHandler::HandleForcedSpeed(uint16 Opcode, const TArray<uint8>& Data)
{
    struct FSpeedOrder
    {
        uint16 Opcode;
        uint16 Ack;
        float FWowMovementInfo::*Speed;
    };
    static constexpr FSpeedOrder Orders[] = {
        {0x00E2, 0x00E3, &FWowMovementInfo::RunSpeed},
        {0x00E4, 0x00E5, &FWowMovementInfo::RunBackSpeed},
        {0x00E6, 0x00E7, &FWowMovementInfo::SwimSpeed},
        {0x02DA, 0x02DB, &FWowMovementInfo::WalkSpeed},
        {0x02DC, 0x02DD, &FWowMovementInfo::SwimBackSpeed},
        {0x0381, 0x0382, &FWowMovementInfo::FlightSpeed},
        {0x0383, 0x0384, &FWowMovementInfo::FlightBackSpeed},
        {0x02DE, 0x02DF, &FWowMovementInfo::TurnRate},
        {0x045C, 0x045D, &FWowMovementInfo::PitchRate}
    };
    const FSpeedOrder* Order = Algo::FindBy(Orders, Opcode, &FSpeedOrder::Opcode);
    if (!Order) return false;
    if (Data.IsEmpty()) return true;

    // 3.3.5a run orders include a reserved byte after the movement counter.
    const bool bRun = Order->Speed == &FWowMovementInfo::RunSpeed;
    int32 GuidBytes = 0;
    for (uint8 Mask = Data[0]; Mask; Mask >>= 1) GuidBytes += Mask & 1;
    if (Data.Num() != 1 + GuidBytes + 4 + int32(bRun) + 4) return true;

    FPacketReader Reader(Data);
    const uint64 Guid = Reader.ReadPackedGuid();
    const uint32 Counter = Reader.ReadU32();
    if (bRun) Reader.ReadU8();
    const float Speed = Reader.ReadFloat();
    FWowEntity* Player = EntityManager.GetLocalPlayer();
    if (!Player || Guid != Player->Guid || !FMath::IsFinite(Speed) || Speed < 0.f) return true;

    Player->Movement.*(Order->Speed) = Speed;
    const FWowMovementInfo& Current = LastLocalMovementGuid == Guid ? LastLocalMovement : Player->Movement;
    const uint32 Time = uint32(uint64(FPlatformTime::Seconds() * 1000.0));
    TArray<uint8> Ack = UWowConnectionManager::BuildMovementPacket(Guid, Current, Time, Counter);
    AppendMove(Ack, Speed);
    if (OnSendPacket.IsBound())
    {
        OnSendPacket.Execute(Order->Ack, Ack);
        if (bRun)
            UE_LOG(LogWowMovement, Verbose, TEXT("Accepted run speed %.3f yd/s; queued ACK 0x%04X counter=%u"),Speed,Order->Ack,Counter);
    }
    EntityManager.OnEntityUpdated.Broadcast(*Player);
    return true;
}

TArray<uint8> UWowConnectionManager::BuildTeleportAckPacket(uint64 Guid,uint32 OrderCounter,uint32 TimeMilliseconds)
{
    TArray<uint8> Data; PackedMoveGuid(Data,Guid); AppendMove(Data,OrderCounter); AppendMove(Data,TimeMilliseconds); return Data;
}
void UWowConnectionManager::SendTeleportAck(uint64 Guid,uint32 OrderCounter,uint32 TimeMilliseconds)
{
    if(!WorldSocket || State!=EWowSessionState::WorldInGame || Guid!=PacketHandler.EntityManager.LocalPlayerGuid) return;
    WorldSocket->SendPacket(WowOpcode::MSG_MOVE_TELEPORT_ACK,BuildTeleportAckPacket(Guid,OrderCounter,TimeMilliseconds));
}

bool FWowPacketHandler::ParseMovementPayload(FPacketReader& R, FWowMovementInfo& Out, uint32& Time, bool bRequireEnd)
{
    FWowMovementInfo Move=Out;
    Move.bPositionFromCreate=false;
    Move.KnockbackReceivedAt=0;
    Move.SplineFlightFallStartedAt=0;
    const auto ReadGuid=[&](uint64& Guid) {
        if(!R.CanRead(1)) return false; const uint8 Mask=R.ReadU8(); int32 Count=0;
        for(int32 I=0;I<8;++I) if(Mask&(1<<I)) ++Count; if(!R.CanRead(Count)) return false;
        Guid=0; for(int32 I=0;I<8;++I) if(Mask&(1<<I)) Guid|=uint64(R.ReadU8())<<(8*I); return true;
    };
    if(!R.CanRead(26)) return false;
    Move.MoveFlags=R.ReadU32(); Move.MoveFlags2=R.ReadU16(); const uint32 Stamp=R.ReadU32();
    Move.Position={R.ReadFloat(),R.ReadFloat(),R.ReadFloat()}; Move.Orientation=R.ReadFloat();
    if(Move.Position.ContainsNaN() || !FMath::IsFinite(Move.Orientation) || FMath::Abs(Move.Position.X)>20000 || FMath::Abs(Move.Position.Y)>20000) return false;
    Move.TransportGuid=0; Move.TransportOffset=FVector::ZeroVector; Move.TransportOrientation=0;
    Move.TransportSeat=-1; Move.TransportTime=Move.TransportTime2=0;
    if(Move.MoveFlags&0x200)
    {
        if(!ReadGuid(Move.TransportGuid) || !R.CanRead(21)) return false;
        Move.TransportOffset={R.ReadFloat(),R.ReadFloat(),R.ReadFloat()}; Move.TransportOrientation=R.ReadFloat();
        Move.TransportTime=R.ReadU32(); Move.TransportSeat=int8(R.ReadU8());
        if(Move.TransportOffset.ContainsNaN() || !FMath::IsFinite(Move.TransportOrientation)) return false;
        if (Move.MoveFlags2 & WowMovementFlag2::InterpolatedMovement)
        {
            if (!R.CanRead(4)) return false;
            Move.TransportTime2=R.ReadU32();
        }
    }
    Move.Pitch=0;
    if((Move.MoveFlags&0x02200000) || (Move.MoveFlags2 & WowMovementFlag2::AlwaysAllowPitching)) {if(!R.CanRead(4)) return false; Move.Pitch=R.ReadFloat(); if(!FMath::IsFinite(Move.Pitch)) return false;}
    if(!R.CanRead(4)) return false; Move.FallTime=R.ReadU32();
    Move.JumpZSpeed=Move.JumpSinAngle=Move.JumpXYSpeed=0; Move.JumpCosAngle=1;
    if(Move.MoveFlags&0x1000)
    {
        if(!R.CanRead(16)) return false; Move.JumpZSpeed=R.ReadFloat(); Move.JumpSinAngle=R.ReadFloat(); Move.JumpCosAngle=R.ReadFloat(); Move.JumpXYSpeed=R.ReadFloat();
        if(!FMath::IsFinite(Move.JumpZSpeed) || !FMath::IsFinite(Move.JumpSinAngle) || !FMath::IsFinite(Move.JumpCosAngle) || !FMath::IsFinite(Move.JumpXYSpeed)) return false;
    }
    Move.SplineElevation=0;
    if(Move.MoveFlags&0x04000000)
    {
        if(!R.CanRead(4)) return false;
        Move.SplineElevation=R.ReadFloat();
        if(!FMath::IsFinite(Move.SplineElevation)) return false;
    }
    if(bRequireEnd && R.Remaining()) return false;
    Move.bHasActiveSpline=false; Move.SplineWaypoints.Reset(); Move.CreateSpline.Reset(); Out=Move; Time=Stamp; return true;
}
