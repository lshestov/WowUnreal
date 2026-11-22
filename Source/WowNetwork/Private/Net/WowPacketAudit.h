#pragma once

#include "CoreTypes.h"

namespace WowPacketAudit
{
    enum class EDirection { Tx, Rx };
    void Auth(EDirection Direction, uint8 Command);
    void World(EDirection Direction, uint32 Opcode, int32 PayloadBytes, const uint8* Payload = nullptr);
}
