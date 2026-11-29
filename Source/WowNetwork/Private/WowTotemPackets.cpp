#include "WowPacketHandler.h"
#include "WowOpcodes.h"

void FWowPacketHandler::RegisterTotemHandlers()
{
    Handlers.Add(WowOpcode::SMSG_TOTEM_CREATED, &FWowPacketHandler::HandleTotemCreated);
    EntityManager.OnEntityDestroyed.AddRaw(this, &FWowPacketHandler::ForgetRemovedTotem);
    EntityManager.OnEntityCreated.AddRaw(this, &FWowPacketHandler::OnTotemUnitCreated);
    OnCreatureNameReceived.AddRaw(this, &FWowPacketHandler::OnTotemUnitName);
}

const FWowPacketHandler::FTotemSlot* FWowPacketHandler::GetActiveTotem(uint8 Slot) const
{
    return Slot < TotemSlotCount && Totems[Slot].Guid ? &Totems[Slot] : nullptr;
}

void FWowPacketHandler::HandleTotemCreated(FPacketReader& R)
{
    if (R.Remaining() != 17) return;
    const uint8 Slot = R.ReadU8();
    const uint64 Guid = R.ReadU64();
    const uint32 DurationMs = R.ReadU32();
    const uint32 SpellId = R.ReadU32();
    if (Slot >= TotemSlotCount || !Guid || !SpellId) return;
    for (const auto& Totem : Totems)
        if (Totem.Guid == Guid) return;

    Totems[Slot] = {Guid, SpellId, DurationMs, FPlatformTime::Seconds()};
    OnTotemUpdated.Broadcast(Slot + 1);
}

void FWowPacketHandler::DestroyTotem(uint8 Slot)
{
    if (!GetActiveTotem(Slot) || !OnSendPacket.IsBound()) return;
    OnSendPacket.Execute(WowOpcode::CMSG_TOTEM_DESTROYED, {Slot});
    ClearTotemSlot(Slot);
}

void FWowPacketHandler::ForgetRemovedTotem(uint64 Guid)
{
    if (!Guid) return;
    for (uint8 Slot = 0; Slot < TotemSlotCount; ++Slot)
        if (Totems[Slot].Guid == Guid) ClearTotemSlot(Slot);
}

void FWowPacketHandler::OnTotemUnitCreated(const FWowEntity& Entity)
{
    if (!Entity.IsUnit() || !CreatureNameCache.Contains(Entity.Entry)) return;
    for (uint8 Slot = 0; Slot < TotemSlotCount; ++Slot)
        if (Totems[Slot].Guid == Entity.Guid) OnTotemUpdated.Broadcast(Slot + 1);
}

void FWowPacketHandler::OnTotemUnitName(uint32 Entry, const FString&, const FString&)
{
    for (uint8 Slot = 0; Slot < TotemSlotCount; ++Slot)
    {
        if (!Totems[Slot].Guid) continue;
        const auto* Unit = EntityManager.FindUnit(Totems[Slot].Guid);
        if (Unit && Unit->Entry == Entry) OnTotemUpdated.Broadcast(Slot + 1);
    }
}

void FWowPacketHandler::ClearTotemSlot(uint8 Slot)
{
    if (!Totems[Slot].Guid) return;
    Totems[Slot] = {};
    OnTotemUpdated.Broadcast(Slot + 1);
}

void FWowPacketHandler::ResetTotems()
{
    for (uint8 Slot = 0; Slot < TotemSlotCount; ++Slot) ClearTotemSlot(Slot);
}
