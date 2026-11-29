#pragma once

#include "WowEntity.h"

namespace WowSockets
{
inline constexpr int32 GemSlots = 3;
inline constexpr int32 FirstGemEnchant = 2;
inline constexpr int32 BonusEnchant = 5;
inline constexpr int32 PrismaticEnchant = 6;
inline constexpr uint32 Meta = 1;
inline constexpr uint32 Prismatic = 0;
inline constexpr uint32 Absent = MAX_uint32;

inline uint32 Color(const FWowItemTemplate& Item, const FWowItemEntity& Instance, int32 Index)
{
    if (Index < 0 || Index >= GemSlots) return Absent;
    if (Item.Sockets[Index].Color) return Item.Sockets[Index].Color;
    if (Instance.GetEnchantmentId(PrismaticEnchant))
    {
        for (int32 Slot = 0; Slot <= Index; ++Slot)
            if (!Item.Sockets[Slot].Color) return Slot == Index ? Prismatic : Absent;
    }
    return Absent;
}

inline bool CanPlace(uint32 SocketColor, uint32 GemColor)
{
    return SocketColor != Absent && GemColor && bool(SocketColor & Meta) == bool(GemColor & Meta);
}

inline bool Matches(uint32 SocketColor, uint32 GemColor)
{
    return CanPlace(SocketColor, GemColor) && (SocketColor == Prismatic || (SocketColor & GemColor));
}
}
