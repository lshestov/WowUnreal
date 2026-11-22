#include "WowConnectionManager.h"
#include "Net/WowWorldSocket.h"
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
        AppendMove(Data,Move.TransportOrientation); AppendMove(Data,uint32(0)); AppendMove(Data,uint8(0));
        if (Move.MoveFlags2 & WowMovementFlag2::InterpolatedMovement) AppendMove(Data,uint32(0));
    }
    if ((Move.MoveFlags&(0x00200000|0x02000000)) || (Move.MoveFlags2 & WowMovementFlag2::AlwaysAllowPitching)) AppendMove(Data,Move.Pitch);
    AppendMove(Data,Move.FallTime);
    if (Move.MoveFlags&0x00001000)
    {
        AppendMove(Data,Move.JumpZSpeed); AppendMove(Data,Move.JumpSinAngle); AppendMove(Data,Move.JumpCosAngle); AppendMove(Data,Move.JumpXYSpeed);
    }
    if (Move.MoveFlags&0x04000000) AppendMove(Data,0.f);
    return Data;
}

void UWowConnectionManager::SendMovementInfo(int32 Opcode,const FWowMovementInfo& Movement)
{
    if (!WorldSocket.IsValid() || State!=EWowSessionState::WorldInGame) return;
    PacketHandler.RememberLocalMovement(PacketHandler.EntityManager.LocalPlayerGuid, Movement);
    if (auto* Local=PacketHandler.EntityManager.GetLocalPlayer())
    {
        Local->Movement.Position=Movement.Position; Local->Movement.Orientation=Movement.Orientation; Local->Movement.MoveFlags=Movement.MoveFlags;
    }
    // The protocol clock is milliseconds, independent of the CPU cycle counter.
    const uint32 Time=uint32(uint64(FPlatformTime::Seconds()*1000.0));
    WorldSocket->SendPacket(uint32(Opcode),BuildMovementPacket(PacketHandler.EntityManager.LocalPlayerGuid,Movement,Time));
}

void FWowPacketHandler::RememberLocalMovement(uint64 Guid, const FWowMovementInfo& Movement)
{
    LastLocalMovementGuid = Guid;
    LastLocalMovement = Movement;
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
        {0x0383, 0x0384, &FWowMovementInfo::FlightBackSpeed}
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

bool FWowPacketHandler::ParseMovementPayload(FPacketReader& R,FWowMovementInfo& Out,uint32& Time)
{
    FWowMovementInfo Move=Out;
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
    if(Move.MoveFlags&0x200)
    {
        if(!ReadGuid(Move.TransportGuid) || !R.CanRead(21)) return false;
        Move.TransportOffset={R.ReadFloat(),R.ReadFloat(),R.ReadFloat()}; Move.TransportOrientation=R.ReadFloat(); R.ReadU32(); R.ReadU8();
        if(Move.TransportOffset.ContainsNaN() || !FMath::IsFinite(Move.TransportOrientation)) return false;
        if (Move.MoveFlags2 & WowMovementFlag2::InterpolatedMovement)
        {
            if (!R.CanRead(4)) return false;
            R.ReadU32();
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
    if(Move.MoveFlags&0x04000000) {if(!R.CanRead(4) || !FMath::IsFinite(R.ReadFloat())) return false;}
    if(R.Remaining()) return false;
    Move.bHasActiveSpline=false; Move.SplineWaypoints.Reset(); Out=Move; Time=Stamp; return true;
}
