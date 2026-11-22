#pragma once
#include "CoreMinimal.h"

struct FWowInventoryFailure
{
    enum : uint8
    {
        Success = 0,
        RequiredLevel = 1,
        BagSubclass = 16,
        BindConfirm = 81,
        Silent = 83,
        LimitCarried = 84,
        LimitSocketed = 85,
        PurchaseLevel = 87,
        LimitEquipped = 89,
    };

    uint8 Result = Success;
    uint64 Item = 0;
    uint64 OtherItem = 0;
    uint8 Bag = 0;
    uint32 RequiredLevelOrCategory = 0;
    uint64 SourceContainer = 0;
    uint32 SourceSlot = 0;
    uint64 DestinationContainer = 0;
};
