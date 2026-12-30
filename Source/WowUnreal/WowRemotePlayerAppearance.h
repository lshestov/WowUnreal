#pragma once

#include "WowEntity.h"
#include "WowBodyItemVisual.h"

struct FWowRemotePlayerAppearance
{
    static FWowRemotePlayerAppearance Read(const FWowEntity& Entity);
    bool HasSameCustomization(const FWowRemotePlayerAppearance& Other) const;
    bool operator==(const FWowRemotePlayerAppearance& Other) const;

    uint32 Customization = 0;
    uint8 Race = 0;
    uint8 Gender = 0;
    uint8 Class = 0;
    uint8 FacialHair = 0;
    uint32 BodyEntries[UE_ARRAY_COUNT(WowBodyItemVisual::Slots)] = {};
};
