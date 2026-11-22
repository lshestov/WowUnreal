#include "Net/WowPacketAudit.h"
#include "Logging/LogMacros.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

DEFINE_LOG_CATEGORY_STATIC(LogWowPacketAudit, Log, All);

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

    void World(EDirection Direction, uint32 Opcode, int32 PayloadBytes)
    {
        if (Enabled())
            UE_LOG(LogWowPacketAudit, Log, TEXT("channel=world direction=%s opcode=0x%04X bytes=%d"),
                Direction == EDirection::Tx ? TEXT("tx") : TEXT("rx"), Opcode, PayloadBytes);
    }
}
