#pragma once

#include "WowBarberShop.h"

enum class EWowBarberEvent : uint8
{
    Open, Close, Success, Applied, NoMoney, NotSeated
};

struct FWowBarberSession
{
    FWowBarberSelection Selection;
    TArray<EWowBarberEvent> Events;
    uint64 PlayerGuid = 0;
    uint64 ChairGuid = 0;
    uint32 DisplayId = 0;
    uint32 Revision = 0;
    bool Enabled = false;
    bool Open = false;
    bool Interrupted = false;
    bool Pending = false;
    double Deadline = 0;

    // The result and the replicated appearance can straddle the stand-up packet.
    TOptional<FWowBarberAppearance> Submitted;
};
