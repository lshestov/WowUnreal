#include "Net/WowPacketAudit.h"
#include "WowPacketHandler.h"
#include "Logging/LogMacros.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

DEFINE_LOG_CATEGORY_STATIC(LogWowPacketAudit, Log, All);
DEFINE_LOG_CATEGORY_STATIC(LogWowPacketAuditFlight, Log, All);
DEFINE_LOG_CATEGORY_STATIC(LogWowPacketAuditMovement, Log, All);

namespace WowPacketAudit
{
    bool Enabled()
    {
        static const bool bEnabled = FParse::Param(FCommandLine::Get(), TEXT("WowPacketAudit"));
        return bEnabled;
    }

    static bool ReadAuditGuid(FPacketReader& Reader, uint64& Guid)
    {
        if (!Reader.CanRead(1)) return false;
        int32 GuidBytes = 0;
        for (uint8 Mask = Reader.Data[Reader.Pos]; Mask; Mask >>= 1) GuidBytes += Mask & 1;
        if (!Reader.CanRead(1 + GuidBytes)) return false;
        Guid = Reader.ReadPackedGuid();
        return Guid != 0;
    }

    static void MovementOrder(EDirection Direction, uint32 Opcode, FPacketReader Reader)
    {
        using namespace WowOpcode;
        const bool bReceive = Direction == EDirection::Rx;
        const bool bCollision = Opcode == (bReceive ? SMSG_MOVE_SET_COLLISION_HGT : CMSG_MOVE_SET_COLLISION_HGT_ACK);
        const bool bRoot = bReceive ? Opcode == SMSG_FORCE_MOVE_ROOT || Opcode == SMSG_FORCE_MOVE_UNROOT
            : Opcode == CMSG_FORCE_MOVE_ROOT_ACK || Opcode == CMSG_FORCE_MOVE_UNROOT_ACK;
        const bool bKnockback = Opcode == (bReceive ? SMSG_MOVE_KNOCK_BACK : CMSG_MOVE_KNOCK_BACK_ACK);
        const bool bSurfaceEffect = bReceive
            ? Opcode == SMSG_MOVE_WATER_WALK || Opcode == SMSG_MOVE_LAND_WALK ||
                (Opcode >= SMSG_MOVE_FEATHER_FALL && Opcode <= SMSG_MOVE_UNSET_HOVER)
            : Opcode == CMSG_MOVE_WATER_WALK_ACK || Opcode == CMSG_MOVE_FEATHER_FALL_ACK || Opcode == CMSG_MOVE_HOVER_ACK;
        const bool bSplineRate = bReceive && ((Opcode >= SMSG_SPLINE_SET_RUN_SPEED && Opcode <= SMSG_SPLINE_SET_TURN_RATE)
            || Opcode == SMSG_SPLINE_SET_FLIGHT_SPEED || Opcode == SMSG_SPLINE_SET_FLIGHT_BACK_SPEED
            || Opcode == SMSG_SPLINE_SET_PITCH_RATE);
        if (!bCollision && !bRoot && !bKnockback && !bSplineRate && !bSurfaceEffect) return;

        uint64 Guid;
        if (!ReadAuditGuid(Reader, Guid) || !Reader.CanRead(4)) return;
        if (bSplineRate && Reader.Remaining() == 4)
        {
            const float Value = Reader.ReadFloat();
            UE_LOG(LogWowPacketAuditMovement, Log, TEXT("movement direction=rx opcode=0x%04X guid=%llu value=%.5f"), Opcode, Guid, Value);
            return;
        }

        const uint32 Counter = Reader.ReadU32();
        if (bReceive)
        {
            if (((bRoot || bSurfaceEffect) && Reader.Remaining() == 0) || (bKnockback && Reader.Remaining() == 16))
                UE_LOG(LogWowPacketAuditMovement, Log, TEXT("movement direction=rx opcode=0x%04X guid=%llu counter=%u"), Opcode, Guid, Counter);
            if (bCollision && Reader.Remaining() == 4)
            {
                const float Height = Reader.ReadFloat();
                UE_LOG(LogWowPacketAuditMovement, Log, TEXT("movement direction=rx opcode=0x%04X guid=%llu counter=%u height=%.5f"),
                    Opcode, Guid, Counter, Height);
            }
            return;
        }
        const int32 MinimumMovementBytes = bKnockback ? 46 : bCollision || bSurfaceEffect ? 34 : 30;
        if (!Reader.CanRead(MinimumMovementBytes)) return;
        const uint32 Flags = Reader.ReadU32();
        Reader.Skip(14); // Extra flags, movement clock, X and Y.
        const float Z = Reader.ReadFloat();
        if (bCollision)
        {
            FPacketReader HeightReader(Reader.Data + Reader.Size - 4, 4);
            const float Height = HeightReader.ReadFloat();
            UE_LOG(LogWowPacketAuditMovement, Log, TEXT("movement direction=tx opcode=0x%04X guid=%llu counter=%u flags=0x%08X z=%.2f height=%.5f"),
                Opcode, Guid, Counter, Flags, Z, Height);
        }
        else if (bSurfaceEffect)
        {
            FPacketReader ApplyReader(Reader.Data + Reader.Size - 4, 4);
            const float Apply = ApplyReader.ReadFloat();
            UE_LOG(LogWowPacketAuditMovement, Log, TEXT("movement direction=tx opcode=0x%04X guid=%llu counter=%u flags=0x%08X z=%.2f apply=%.1f"),
                Opcode, Guid, Counter, Flags, Z, Apply);
        }
        else
            UE_LOG(LogWowPacketAuditMovement, Log, TEXT("movement direction=tx opcode=0x%04X guid=%llu counter=%u flags=0x%08X z=%.2f"),
                Opcode, Guid, Counter, Flags, Z);
    }

    static void CompoundMovement(FPacketReader Reader)
    {
        if (!Reader.CanRead(4)) return;
        const uint32 PackedBytes = Reader.ReadU32();
        if (PackedBytes != uint32(Reader.Remaining())) return;
        while (Reader.Remaining())
        {
            const int32 Size = Reader.ReadU8();
            if (Size < 2 || Size > Reader.Remaining()) return;
            const uint16 Opcode = Reader.ReadU16();
            UE_LOG(LogWowPacketAuditMovement, Log, TEXT("movement direction=rx opcode=0x051E child=0x%04X"), Opcode);
            MovementOrder(EDirection::Rx, Opcode, FPacketReader(Reader.Data + Reader.Pos, Size - 2));
            Reader.Skip(Size - 2);
        }
    }

    void Auth(EDirection Direction, uint8 Command)
    {
        if (Enabled())
            UE_LOG(LogWowPacketAudit, Log, TEXT("channel=auth direction=%s opcode=0x%04X"),
                Direction == EDirection::Tx ? TEXT("tx") : TEXT("rx"), uint32(Command));
    }

    void World(EDirection Direction, uint32 Opcode, int32 PayloadBytes, const uint8* Payload)
    {
        if (!Enabled()) return;
        const TCHAR* DirectionName = Direction == EDirection::Tx ? TEXT("tx") : TEXT("rx");
        UE_LOG(LogWowPacketAudit, Log, TEXT("channel=world direction=%s opcode=0x%04X bytes=%d"),
            DirectionName, Opcode, PayloadBytes);
        if (!Payload || PayloadBytes < 1) return;
        const bool bMovementEdge = Opcode == WowOpcode::MSG_MOVE_SET_FACING || Opcode == WowOpcode::MSG_MOVE_SET_WALK_MODE
            || Opcode == WowOpcode::MSG_MOVE_SET_RUN_MODE || Opcode == WowOpcode::MSG_MOVE_START_ASCEND
            || Opcode == WowOpcode::MSG_MOVE_STOP_ASCEND || Opcode == WowOpcode::MSG_MOVE_START_DESCEND;
        if (bMovementEdge || Opcode == WowOpcode::MSG_MOVE_SET_PITCH || Opcode == WowOpcode::MSG_MOVE_START_FORWARD
            || Opcode == WowOpcode::MSG_MOVE_HEARTBEAT || Opcode == WowOpcode::MSG_MOVE_STOP)
        {
            FPacketReader Fields(Payload, PayloadBytes);
            uint64 Mover;
            uint32 Time;
            FWowMovementInfo Move;
            if (ReadAuditGuid(Fields, Mover) && FWowPacketHandler::ParseMovementPayload(Fields, Move, Time))
            {
                UE_CLOG(bMovementEdge, LogWowPacketAuditMovement, Log, TEXT("motion-edge direction=%s opcode=0x%04X guid=%llu flags=0x%08X facing=%.5f"),
                    DirectionName, Opcode, Mover, Move.MoveFlags, Move.Orientation);
                UE_CLOG(!bMovementEdge && (Move.MoveFlags & WowMovementFlags::FLYING), LogWowPacketAuditFlight, Log, TEXT("flight-pitch direction=%s opcode=0x%04X guid=%llu flags=0x%08X pitch=%.5f z=%.3f"),
                    DirectionName, Opcode, Mover, Move.MoveFlags, Move.Pitch, Move.Position.Z);
            }
        }
        if (Direction == EDirection::Rx && Opcode == WowOpcode::SMSG_MULTIPLE_MOVES)
            CompoundMovement(FPacketReader(Payload, PayloadBytes));
        else
            MovementOrder(Direction, Opcode, FPacketReader(Payload, PayloadBytes));

        const bool bFlightAck = Direction == EDirection::Tx && Opcode == WowOpcode::CMSG_MOVE_SET_CAN_FLY_ACK;
        const bool bFlightOrder = Direction == EDirection::Rx &&
            (Opcode == WowOpcode::SMSG_MOVE_SET_CAN_FLY || Opcode == WowOpcode::SMSG_MOVE_UNSET_CAN_FLY);
        if (!bFlightAck && !bFlightOrder) return;

        FPacketReader Reader(Payload, PayloadBytes);
        uint64 Guid;
        if (!ReadAuditGuid(Reader, Guid) || !Reader.CanRead(4)) return;
        const uint32 Counter = Reader.ReadU32();
        if (bFlightOrder && Reader.Remaining() == 0)
        {
            UE_LOG(LogWowPacketAuditFlight, Log, TEXT("flight direction=rx opcode=0x%04X guid=%llu counter=%u"),
                Opcode, Guid, Counter);
        }
        if (bFlightAck && Reader.CanRead(34))
        {
            const uint32 Flags = Reader.ReadU32();
            Reader.Skip(14); // Extra flags, movement clock, X and Y.
            const float Z = Reader.ReadFloat();
            FPacketReader ApplyReader(Payload + PayloadBytes - 4, 4);
            const float Apply = ApplyReader.ReadFloat();
            UE_LOG(LogWowPacketAuditFlight, Log, TEXT("flight direction=tx opcode=0x%04X guid=%llu counter=%u flags=0x%08X z=%.2f apply=%.1f"),
                Opcode, Guid, Counter, Flags, Z, Apply);
        }
    }
}
