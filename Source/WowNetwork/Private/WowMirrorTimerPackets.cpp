#include "WowPacketHandler.h"

const FWowMirrorTimer* FWowPacketHandler::GetMirrorTimer(uint32 Slot) const
{
    return Slot < FWowMirrorTimer::SlotCount ? MirrorTimers[Slot].GetPtrOrNull() : nullptr;
}

void FWowPacketHandler::ResetMirrorTimers()
{
    for (uint32 Slot = 0; Slot < FWowMirrorTimer::SlotCount; ++Slot)
    {
        if (!MirrorTimers[Slot].IsSet()) continue;
        MirrorTimers[Slot].Reset();
        OnMirrorTimer.Broadcast(EWowMirrorTimerEvent::Stop, Slot);
    }
}

void FWowPacketHandler::HandleStartMirrorTimer(FPacketReader& R)
{
    if (R.Remaining() != 21) return;

    const uint32 Slot = R.ReadU32();
    FWowMirrorTimer Timer;
    Timer.ValueMilliseconds = static_cast<int32>(R.ReadU32());
    Timer.MaximumMilliseconds = static_cast<int32>(R.ReadU32());
    Timer.Scale = static_cast<int32>(R.ReadU32());
    const uint8 Paused = R.ReadU8();
    Timer.SpellId = R.ReadU32();
    if (Slot >= FWowMirrorTimer::SlotCount || Paused > 1) return;

    Timer.bPaused = Paused != 0;
    Timer.UpdatedAt = FPlatformTime::Seconds();
    MirrorTimers[Slot] = Timer;
    OnMirrorTimer.Broadcast(EWowMirrorTimerEvent::Start, Slot);
}

void FWowPacketHandler::HandlePauseMirrorTimer(FPacketReader& R)
{
    if (R.Remaining() != 5) return;

    const uint32 Slot = R.ReadU32();
    const uint8 Paused = R.ReadU8();
    if (Slot >= FWowMirrorTimer::SlotCount || Paused > 1 || !MirrorTimers[Slot].IsSet()) return;

    auto& Timer = MirrorTimers[Slot].GetValue();
    const double Now = FPlatformTime::Seconds();
    Timer.ValueMilliseconds = Timer.ProgressAt(Now);
    Timer.UpdatedAt = Now;
    Timer.bPaused = Paused != 0;
    OnMirrorTimer.Broadcast(EWowMirrorTimerEvent::Pause, Slot);
}

void FWowPacketHandler::HandleStopMirrorTimer(FPacketReader& R)
{
    if (R.Remaining() != 4) return;

    const uint32 Slot = R.ReadU32();
    if (Slot >= FWowMirrorTimer::SlotCount) return;

    MirrorTimers[Slot].Reset();
    OnMirrorTimer.Broadcast(EWowMirrorTimerEvent::Stop, Slot);
}
