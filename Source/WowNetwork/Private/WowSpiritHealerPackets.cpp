#include "WowPacketHandler.h"
#include "WowOpcodes.h"

void FWowPacketHandler::HandleSpiritHealerConfirm(FPacketReader& Reader)
{
    if (Reader.Remaining() == 8) OfferSpiritHealer(Reader.ReadU64());
}

void FWowPacketHandler::OfferSpiritHealer(uint64 Guid)
{
    const auto* Player = EntityManager.GetLocalPlayer();
    const auto* Healer = EntityManager.FindUnit(Guid);
    if (!Player || !(Player->GetField(PlayerField::FLAGS) & 0x10) || !Healer ||
        !(Healer->GetField(UnitField::NPC_FLAGS) & WowNpcFlags::SPIRIT_HEALER)) return;
    SpiritHealerGuid = Guid;
    ++SpiritHealerRevision;
}

void FWowPacketHandler::AcceptSpiritHealer()
{
    if (!SpiritHealerGuid || !OnSendPacket.IsBound()) return;
    TArray<uint8> Body;
    Body.Append(reinterpret_cast<const uint8*>(&SpiritHealerGuid), sizeof(SpiritHealerGuid));
    SpiritHealerGuid = 0;
    OnSendPacket.Execute(WowOpcode::CMSG_SPIRIT_HEALER_ACTIVATE, Body);
}
