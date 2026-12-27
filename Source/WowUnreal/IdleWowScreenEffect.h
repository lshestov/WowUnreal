#pragma once

#include "Formats/Dbc/ScreenEffectDbc.h"
#include "Formats/Dbc/SpellDbc.h"
#include "WowEntity.h"

namespace IdleWowScreenEffect
{
inline const FScreenEffectDbcEntry* Select(const FWowEntity* Player, uint32 InstanceType,
    const FSpellDbc* Spells, const FScreenEffectDbc& ScreenEffects, double* AuraUpdatedAt = nullptr)
{
    if (AuraUpdatedAt) *AuraUpdatedAt = 0.;
    constexpr uint32 ScreenEffectAura = 260;
    constexpr uint32 ArenaInstanceType = 4;
    constexpr uint32 GhostFlag = 0x10;
    constexpr uint32 InvisibilityGlowFlag = 0x40000000;

    if (!Player)
        return ScreenEffects.GetById(0);

    if (Spells)
    {
        // Build 12340 scans aura slots in reverse and takes the first screen effect in the spell.
        for (int32 AuraSlot = Player->Auras.Num() - 1; AuraSlot >= 0; --AuraSlot)
        {
            const uint32 SpellId = Player->Auras[AuraSlot].SpellId;
            const FSpellDbcEntry* Spell = SpellId ? Spells->GetById(SpellId) : nullptr;
            if (!Spell)
                continue;

            for (int32 EffectIndex = 0; EffectIndex < UE_ARRAY_COUNT(Spell->EffectApplyAuraName); ++EffectIndex)
                if (Spell->EffectApplyAuraName[EffectIndex] == ScreenEffectAura)
                {
                    if (AuraUpdatedAt) *AuraUpdatedAt = Player->Auras[AuraSlot].UpdatedAt;
                    return ScreenEffects.GetById(static_cast<uint32>(Spell->EffectMiscValue[EffectIndex]));
                }
        }
    }

    if (InstanceType != ArenaInstanceType && (Player->GetField(PlayerField::FLAGS) & GhostFlag))
        return ScreenEffects.GetById(1);

    if (Player->GetField(PlayerField::FIELD_BYTES2) & InvisibilityGlowFlag)
        return ScreenEffects.GetById(81);

    return ScreenEffects.GetById(0);
}
}
