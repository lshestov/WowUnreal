#include "Net/WowPacketAudit.h"
#include "WowPacketHandler.h"
#include "Logging/LogMacros.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

DEFINE_LOG_CATEGORY_STATIC(LogWowPacketAudit, Log, All);
DEFINE_LOG_CATEGORY_STATIC(LogWowPacketAuditFlight, Log, All);
DEFINE_LOG_CATEGORY_STATIC(LogWowPacketAuditMovement, Log, All);
DEFINE_LOG_CATEGORY_STATIC(LogWowPacketAuditSpell, Log, All);
DEFINE_LOG_CATEGORY_STATIC(LogWowPacketAuditQuest, Log, All);
DEFINE_LOG_CATEGORY_STATIC(LogWowPacketAuditGameObject, Log, All);

namespace WowPacketAudit
{
    bool Enabled()
    {
        static const bool bEnabled = FParse::Param(FCommandLine::Get(), TEXT("WowPacketAudit"));
        return bEnabled;
    }

    static bool ReadAuditGuid(FPacketReader& Reader, uint64& Guid, bool bAllowZero = false)
    {
        if (!Reader.CanRead(1)) return false;
        int32 GuidBytes = 0;
        for (uint8 Mask = Reader.Data[Reader.Pos]; Mask; Mask >>= 1) GuidBytes += Mask & 1;
        if (!Reader.CanRead(1 + GuidBytes)) return false;
        Guid = Reader.ReadPackedGuid();
        return Guid != 0 || bAllowZero;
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
        if (bRoot)
        {
            FPacketReader PoseReader = Reader;
            FWowMovementInfo Pose;
            uint32 MoveTime;
            if (FWowPacketHandler::ParseMovementPayload(PoseReader, Pose, MoveTime))
                UE_LOG(LogWowPacketAuditMovement, Log, TEXT("movement-ack-transport opcode=0x%04X guid=%llu counter=%u transport=%llu seat=%d"),
                    Opcode, Guid, Counter, Pose.TransportGuid, int32(Pose.TransportSeat));
        }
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

    static void QuestInteraction(EDirection Direction, uint32 Opcode, FPacketReader Reader)
    {
        using namespace WowOpcode;
        if (Direction == EDirection::Tx && Opcode == CMSG_GAMEOBJ_USE && Reader.Remaining() == 8)
        {
            UE_LOG(LogWowPacketAuditQuest, Log, TEXT("gameobject-use guid=%llu"), Reader.ReadU64());
        }
        else if (Direction == EDirection::Tx && Opcode == CMSG_USE_ITEM && Reader.CanRead(24))
        {
            const uint32 Bag = Reader.ReadU8(), Slot = Reader.ReadU8(), Cast = Reader.ReadU8(), Spell = Reader.ReadU32();
            const uint64 Item = Reader.ReadU64();
            Reader.Skip(5); // Glyph slot and cast flags.
            const uint32 Mask = Reader.ReadU32();
            uint64 Guid;
            if (Mask == 0x0800 && ReadAuditGuid(Reader, Guid) && !Reader.Remaining())
                UE_LOG(LogWowPacketAuditQuest, Log, TEXT("gameobject-item-use guid=%llu mask=0x%04X spell=%u item=%llu bag=%u slot=%u cast=%u"),
                    Guid, Mask, Spell, Item, Bag, Slot, Cast);
        }
        else if (Direction == EDirection::Rx && Opcode == SMSG_QUESTGIVER_QUEST_DETAILS && Reader.CanRead(20))
        {
            const uint64 Guid = Reader.ReadU64();
            Reader.Skip(8); // Divider GUID.
            UE_LOG(LogWowPacketAuditQuest, Log, TEXT("quest-details guid=%llu quest=%u"), Guid, Reader.ReadU32());
        }
        else if (Direction == EDirection::Tx && Opcode == CMSG_QUESTGIVER_ACCEPT_QUEST && Reader.Remaining() == 16)
        {
            const uint64 Guid = Reader.ReadU64();
            UE_LOG(LogWowPacketAuditQuest, Log, TEXT("quest-accept guid=%llu quest=%u"), Guid, Reader.ReadU32());
        }
        else if (Direction == EDirection::Rx && Opcode == SMSG_QUERY_TIME_RESPONSE && Reader.Remaining() == 8)
        {
            const uint32 Epoch = Reader.ReadU32();
            const uint32 Remaining = Reader.ReadU32();
            UE_LOG(LogWowPacketAuditQuest, Log, TEXT("quest-reset-time epoch=%u remaining=%u"), Epoch, Remaining);
        }
        else if (Direction == EDirection::Rx && Opcode == SMSG_QUEST_UPDATE_ADD_KILL && Reader.Remaining() == 24)
        {
            const uint32 Quest = Reader.ReadU32(), Entry = Reader.ReadU32();
            const uint32 Count = Reader.ReadU32(), Required = Reader.ReadU32();
            const uint64 Guid = Reader.ReadU64();
            if (Entry & 0x80000000u)
                UE_LOG(LogWowPacketAuditQuest, Log, TEXT("gameobject-quest-credit guid=%llu entry=%u quest=%u count=%u/%u"),
                    Guid, Entry & 0x7fffffffu, Quest, Count, Required);
        }
    }

    static void FishingInteraction(EDirection Direction, uint32 Opcode, FPacketReader Reader)
    {
        using namespace WowOpcode;
        if (Direction != EDirection::Rx) return;
        if (Opcode == SMSG_GAMEOBJECT_CUSTOM_ANIM && Reader.Remaining() == 12)
        {
            const uint64 Guid = Reader.ReadU64();
            if (((Guid >> 24) & 0xFFFFFF) == 35591)
                UE_LOG(LogWowPacketAuditGameObject, Log, TEXT("fishing-bite guid=%llu animation=%u"), Guid, Reader.ReadU32());
        }
        else if (Opcode == SMSG_LOOT_RESPONSE && Reader.CanRead(14))
        {
            const uint64 Guid = Reader.ReadU64();
            if (Reader.ReadU8() != 3) return; // LOOT_FISHING.
            Reader.Skip(4); // Gold.
            const uint32 Count = Reader.ReadU8();
            if (Reader.Remaining() == Count * 22)
                UE_LOG(LogWowPacketAuditGameObject, Log, TEXT("fishing-loot guid=%llu items=%u"), Guid, Count);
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
        if (Direction == EDirection::Tx && Opcode == WowOpcode::CMSG_SET_ACTIVE_MOVER && PayloadBytes == 8)
        {
            FPacketReader Reader(Payload, PayloadBytes);
            UE_LOG(LogWowPacketAuditMovement, Log, TEXT("set-active-mover guid=%llu"), Reader.ReadU64());
        }
#if !UE_BUILD_SHIPPING
        if (Direction == EDirection::Tx && Opcode == WowOpcode::CMSG_ALTER_APPEARANCE && PayloadBytes == 16)
        {
            FPacketReader Reader(Payload, PayloadBytes);
            const uint32 Hair = Reader.ReadU32(), Color = Reader.ReadU32(), Facial = Reader.ReadU32(), Skin = Reader.ReadU32();
            UE_LOG(LogWowPacketAuditGameObject, Log, TEXT("barber-order hair=%u color=%u facial=%u skin=%u"),
                Hair, Color, Facial, Skin);
        }
        else if (Direction == EDirection::Rx && Opcode == WowOpcode::SMSG_BARBER_SHOP_RESULT && PayloadBytes == 4)
        {
            FPacketReader Reader(Payload, PayloadBytes);
            UE_LOG(LogWowPacketAuditGameObject, Log, TEXT("barber-result code=%u"), Reader.ReadU32());
        }
        else if (Direction == EDirection::Rx && Opcode == WowOpcode::SMSG_STANDSTATE_UPDATE && PayloadBytes == 1)
        {
            UE_LOG(LogWowPacketAuditMovement, Log, TEXT("stand-state pose=%u"), uint32(Payload[0]));
        }
#endif
        QuestInteraction(Direction, Opcode, FPacketReader(Payload, PayloadBytes));
        FishingInteraction(Direction, Opcode, FPacketReader(Payload, PayloadBytes));
        if (Direction == EDirection::Tx && Opcode == WowOpcode::CMSG_PET_CAST_SPELL && PayloadBytes >= 18)
        {
            FPacketReader Reader(Payload, PayloadBytes);
            const uint64 Guid = Reader.ReadU64();
            const uint32 Counter = Reader.ReadU8();
            const uint32 Spell = Reader.ReadU32();
            const uint32 Flags = Reader.ReadU8();
            const uint32 TargetMask = Reader.ReadU32();
            UE_LOG(LogWowPacketAuditSpell, Log, TEXT("controlled-spell-request guid=%llu counter=%u spell=%u flags=0x%02X targets=0x%08X"),
                Guid, Counter, Spell, Flags, TargetMask);
            if (Flags == 2 && TargetMask == 0x60 && Reader.CanRead(35))
            {
                const uint32 SourceTransport = Reader.ReadU8();
                const FVector Source{Reader.ReadFloat(), Reader.ReadFloat(), Reader.ReadFloat()};
                const uint32 DestinationTransport = Reader.ReadU8();
                const FVector Destination{Reader.ReadFloat(), Reader.ReadFloat(), Reader.ReadFloat()};
                const float Pitch = Reader.ReadFloat();
                const float Speed = Reader.ReadFloat();
                const uint32 EmbeddedMove = Reader.ReadU8();
                bool bValidTail = EmbeddedMove == 0 && !Reader.Remaining();
                if (EmbeddedMove == 1 && Reader.CanRead(4))
                {
                    const uint32 MovementOpcode = Reader.ReadU32();
                    uint64 Mover;
                    uint32 MoveTime;
                    FWowMovementInfo Pose;
                    if (MovementOpcode == WowOpcode::MSG_MOVE_STOP && ReadAuditGuid(Reader, Mover)
                        && FWowPacketHandler::ParseMovementPayload(Reader, Pose, MoveTime))
                    {
                        bValidTail = true;
                        UE_LOG(LogWowPacketAuditSpell, Log, TEXT("controlled-trajectory-movement guid=%llu counter=%u spell=%u opcode=0x%04X mover=%llu time=%u flags=0x%08X flags2=0x%04X position=(%.5f,%.5f,%.5f) orientation=%.5f pitch=%.5f"),
                            Guid, Counter, Spell, MovementOpcode, Mover, MoveTime, Pose.MoveFlags, uint32(Pose.MoveFlags2),
                            Pose.Position.X, Pose.Position.Y, Pose.Position.Z, Pose.Orientation, Pose.Pitch);
                    }
                }
                if (bValidTail && SourceTransport == 0 && DestinationTransport == 0
                    && !Source.ContainsNaN() && !Destination.ContainsNaN() && FMath::IsFinite(Pitch) && FMath::IsFinite(Speed))
                    UE_LOG(LogWowPacketAuditSpell, Log, TEXT("controlled-trajectory guid=%llu counter=%u spell=%u source=(%.5f,%.5f,%.5f) destination=(%.5f,%.5f,%.5f) pitch=%.5f speed=%.5f"),
                        Guid, Counter, Spell, Source.X, Source.Y, Source.Z, Destination.X, Destination.Y, Destination.Z, Pitch, Speed);
            }
        }
        if (Direction == EDirection::Rx && Opcode == WowOpcode::SMSG_PET_CAST_FAILED
            && (PayloadBytes == 6 || PayloadBytes == 10 || PayloadBytes == 14))
        {
            FPacketReader Reader(Payload, PayloadBytes);
            const uint32 Counter = Reader.ReadU8();
            const uint32 Spell = Reader.ReadU32();
            const uint32 Result = Reader.ReadU8();
            UE_LOG(LogWowPacketAuditSpell, Log, TEXT("controlled-spell-failure counter=%u spell=%u result=%u"),
                Counter, Spell, Result);
        }
        if (Direction == EDirection::Rx && Opcode == WowOpcode::SMSG_SPELL_GO)
        {
            FPacketReader Reader(Payload, PayloadBytes);
            uint64 Object, Caster;
            if (ReadAuditGuid(Reader, Object, true) && ReadAuditGuid(Reader, Caster) && Reader.CanRead(15))
            {
                const uint32 Counter = Reader.ReadU8();
                const uint32 Spell = Reader.ReadU32();
                UE_LOG(LogWowPacketAuditSpell, Log, TEXT("spell-go guid=%llu counter=%u spell=%u"), Caster, Counter, Spell);
            }
        }
        if (Direction == EDirection::Tx && Opcode == WowOpcode::CMSG_ACTIVATETAXI && PayloadBytes == 16)
        {
            FPacketReader Reader(Payload, PayloadBytes);
            const uint64 Npc = Reader.ReadU64();
            const uint32 From = Reader.ReadU32();
            const uint32 To = Reader.ReadU32();
            UE_LOG(LogWowPacketAuditMovement, Log, TEXT("taxi-request npc=%llu from=%u to=%u"), Npc, From, To);
        }
        if (Direction == EDirection::Rx && Opcode == WowOpcode::SMSG_MONSTER_MOVE)
        {
            FPacketReader Reader(Payload, PayloadBytes);
            uint64 Guid;
            if (ReadAuditGuid(Reader, Guid) && Reader.CanRead(30))
            {
                Reader.Skip(13); // movement extension and spline origin
                const uint32 Id = Reader.ReadU32();
                const uint8 Type = Reader.ReadU8();
                const uint32 Flags = Reader.ReadU32();
                if (Type == 0 && (Flags & WowSplineFlags::Flying))
                {
                    const uint32 Duration = Reader.ReadU32();
                    const uint32 Points = Reader.ReadU32();
                    UE_LOG(LogWowPacketAuditMovement, Log, TEXT("flying-spline guid=%llu id=%u duration=%u points=%u"),
                        Guid, Id, Duration, Points);
                }
            }
        }
        if (Direction == EDirection::Tx && Opcode == WowOpcode::CMSG_MOVE_SPLINE_DONE)
        {
            FPacketReader Reader(Payload, PayloadBytes);
            uint64 Guid;
            uint32 Time;
            FWowMovementInfo Move;
            if (ReadAuditGuid(Reader, Guid) && FWowPacketHandler::ParseMovementPayload(Reader, Move, Time, false) && Reader.Remaining() == 4)
                UE_LOG(LogWowPacketAuditMovement, Log, TEXT("spline-ack guid=%llu id=%u pos=(%.3f,%.3f,%.3f)"),
                    Guid, Reader.ReadU32(), Move.Position.X, Move.Position.Y, Move.Position.Z);
        }
        if (Direction == EDirection::Rx && Opcode == WowOpcode::SMSG_MONSTER_MOVE_TRANSPORT)
        {
            FPacketReader Reader(Payload, PayloadBytes);
            uint64 Guid;
            uint64 Transport;
            if (ReadAuditGuid(Reader, Guid) && ReadAuditGuid(Reader, Transport) && Reader.CanRead(19))
            {
                const int32 Seat = int8(Reader.ReadU8());
                UE_LOG(LogWowPacketAuditMovement, Log, TEXT("movement-transport-spline guid=%llu transport=%llu seat=%d"),
                    Guid, Transport, Seat);
            }
        }
        const bool bMovementEdge = Opcode == WowOpcode::MSG_MOVE_SET_FACING || Opcode == WowOpcode::MSG_MOVE_SET_WALK_MODE
            || Opcode == WowOpcode::MSG_MOVE_SET_RUN_MODE || Opcode == WowOpcode::MSG_MOVE_START_ASCEND
            || Opcode == WowOpcode::MSG_MOVE_STOP_ASCEND || Opcode == WowOpcode::MSG_MOVE_START_DESCEND;
        const bool bForwardEdge = Opcode == WowOpcode::MSG_MOVE_START_FORWARD || Opcode == WowOpcode::MSG_MOVE_STOP;
        const bool bAbsolutePitch = Opcode == WowOpcode::MSG_MOVE_SET_PITCH;
        const bool bPitchInput = bAbsolutePitch || (Opcode >= WowOpcode::MSG_MOVE_START_PITCH_UP && Opcode <= WowOpcode::MSG_MOVE_STOP_PITCH);
        const bool bFlightPitchSample = bAbsolutePitch || bForwardEdge || Opcode == WowOpcode::MSG_MOVE_HEARTBEAT;
        const bool bTransportChange = Opcode == WowOpcode::CMSG_MOVE_CHNG_TRANSPORT;
        const bool bFallBoundary = Opcode == WowOpcode::MSG_MOVE_JUMP || Opcode == WowOpcode::MSG_MOVE_FALL_LAND;
        const bool bOtherDirectionEdge = Opcode == WowOpcode::MSG_MOVE_START_BACKWARD
            || (Opcode >= WowOpcode::MSG_MOVE_START_STRAFE_LEFT && Opcode <= WowOpcode::MSG_MOVE_STOP_STRAFE);
        if (bMovementEdge || bPitchInput || bFlightPitchSample || bTransportChange || bFallBoundary || bOtherDirectionEdge)
        {
            FPacketReader Fields(Payload, PayloadBytes);
            uint64 Mover;
            uint32 Time;
            FWowMovementInfo Move;
            if (ReadAuditGuid(Fields, Mover) && FWowPacketHandler::ParseMovementPayload(Fields, Move, Time))
            {
                UE_CLOG(bTransportChange || (Move.TransportGuid && Move.TransportSeat < 0), LogWowPacketAuditMovement, Log,
                    TEXT("transport-motion direction=%s opcode=0x%04X guid=%llu transport=%llu seat=%d time=%u flags=0x%08X pos=(%.3f,%.3f,%.3f) offset=(%.3f,%.3f,%.3f)"),
                    DirectionName, Opcode, Mover, Move.TransportGuid, int32(Move.TransportSeat), Move.TransportTime, Move.MoveFlags,
                    Move.Position.X, Move.Position.Y, Move.Position.Z, Move.TransportOffset.X, Move.TransportOffset.Y, Move.TransportOffset.Z);
                UE_CLOG(bMovementEdge || bForwardEdge, LogWowPacketAuditMovement, Log, TEXT("motion-edge direction=%s opcode=0x%04X guid=%llu flags=0x%08X facing=%.5f"),
                    DirectionName, Opcode, Mover, Move.MoveFlags, Move.Orientation);
                UE_CLOG(bPitchInput, LogWowPacketAuditMovement, Log, TEXT("mover-pitch direction=%s opcode=0x%04X guid=%llu pitch=%.5f"),
                    DirectionName, Opcode, Mover, Move.Pitch);
                UE_CLOG(bFlightPitchSample && (Move.MoveFlags & WowMovementFlags::FLYING), LogWowPacketAuditFlight, Log, TEXT("flight-pitch direction=%s opcode=0x%04X guid=%llu flags=0x%08X pitch=%.5f z=%.3f"),
                    DirectionName, Opcode, Mover, Move.MoveFlags, Move.Pitch, Move.Position.Z);
                UE_CLOG(bFallBoundary || (Move.MoveFlags & WowMovementFlags::FALLING), LogWowPacketAuditMovement, Log,
                    TEXT("fall-motion direction=%s opcode=0x%04X guid=%llu time=%u flags=0x%08X fallTime=%u zSpeed=%.6f xySpeed=%.5f pos=(%.5f,%.5f,%.5f) transport=%llu"),
                    DirectionName, Opcode, Mover, Time, Move.MoveFlags, Move.FallTime, Move.JumpZSpeed, Move.JumpXYSpeed,
                    Move.Position.X, Move.Position.Y, Move.Position.Z, Move.TransportGuid);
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
