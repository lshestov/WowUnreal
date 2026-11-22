#include "Net/WowPacketAudit.h"
#include "WowPacketHandler.h"
#include "Logging/LogMacros.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

DEFINE_LOG_CATEGORY_STATIC(LogWowPacketAudit, Log, All);
DEFINE_LOG_CATEGORY_STATIC(LogWowPacketAuditFlight, Log, All);

namespace WowPacketAudit
{
    static bool Enabled()
    {
        static const bool bEnabled = FParse::Param(FCommandLine::Get(), TEXT("WowPacketAudit"));
        return bEnabled;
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

        const bool bFlightAck = Direction == EDirection::Tx && Opcode == WowOpcode::CMSG_MOVE_SET_CAN_FLY_ACK;
        const bool bFlightOrder = Direction == EDirection::Rx &&
            (Opcode == WowOpcode::SMSG_MOVE_SET_CAN_FLY || Opcode == WowOpcode::SMSG_MOVE_UNSET_CAN_FLY);
        if ((!bFlightAck && !bFlightOrder) || !Payload || PayloadBytes < 1) return;

        int32 GuidBytes = 0;
        for (uint8 Mask = Payload[0]; Mask; Mask >>= 1) GuidBytes += Mask & 1;
        FPacketReader Reader(Payload, PayloadBytes);
        if (!Reader.CanRead(1 + GuidBytes + 4)) return;
        const uint64 Guid = Reader.ReadPackedGuid();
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
