#include "WowPacketHandler.h"

void FWowPacketHandler::HandlePetTameFailure(FPacketReader& R)
{
    if (R.Remaining() != 1) return;
    OnPetTameFailure.ExecuteIfBound(R.ReadU8());
}

void FWowPacketHandler::HandlePetLearnedSpell(FPacketReader& R)
{
    HandlePetSpellNotice(R, true);
}

void FWowPacketHandler::HandlePetUnlearnedSpell(FPacketReader& R)
{
    HandlePetSpellNotice(R, false);
}

void FWowPacketHandler::HandlePetSpellNotice(FPacketReader& R, bool bLearned)
{
    if (R.Remaining() != 4) return;
    const uint32 Spell = R.ReadU32();
    // The subsequent SMSG_PET_SPELLS owns the current pet's book and bar.
    if (Spell) OnPetSpellNotice.Broadcast(Spell, bLearned);
}
