#pragma once

#include "WowEntity.h"

namespace WowLocalPlayerModel
{
inline uint32 DisplayOverride(const FWowEntity& Entity)
{
    const uint32 Display = Entity.GetDisplayId();
    const uint32 Native = Entity.GetNativeDisplayId();
    return Native && Display != Native ? Display : 0;
}

inline uint8 NativeGender(const FWowEntity& Entity, TOptional<uint8> CachedGender)
{
    // UNIT_FIELD_BYTES_0 reports the sex of the current display. It can be 2
    // for a creature form, while PLAYER_BYTES_3 keeps the player's own sex.
    if (Entity.Fields.Contains(PlayerField::BYTES_3))
    {
        const uint8 Gender = Entity.GetFieldByte(PlayerField::BYTES_3, 0);
        if (Gender <= 1) return Gender;
    }
    if (CachedGender.IsSet() && CachedGender.GetValue() <= 1) return CachedGender.GetValue();
    const uint8 DisplayGender = Entity.GetFieldByte(UnitField::BYTES_0, 2);
    return DisplayGender == 1 && DisplayOverride(Entity) == 0 ? 1 : 0;
}
}
