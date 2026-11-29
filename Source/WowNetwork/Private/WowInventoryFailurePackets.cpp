#include "WowPacketHandler.h"

void FWowPacketHandler::HandleInventoryChangeFailure(FPacketReader& R)
{
    if (!R.CanRead(1)) return;

    FWowInventoryFailure Failure;
    Failure.Result = R.ReadU8();
    if (Failure.Result == FWowInventoryFailure::Success || !R.CanRead(17)) return;

    Failure.Item = R.ReadU64();
    Failure.OtherItem = R.ReadU64();
    Failure.Bag = R.ReadU8();
    switch (Failure.Result)
    {
    case FWowInventoryFailure::RequiredLevel:
    case FWowInventoryFailure::PurchaseLevel:
    case FWowInventoryFailure::LimitCarried:
    case FWowInventoryFailure::LimitSocketed:
    case FWowInventoryFailure::LimitEquipped:
        if (!R.CanRead(4)) return;
        Failure.RequiredLevelOrCategory = R.ReadU32();
        break;
    case FWowInventoryFailure::BindConfirm:
        if (!R.CanRead(20)) return;
        Failure.SourceContainer = R.ReadU64();
        Failure.SourceSlot = R.ReadU32();
        Failure.DestinationContainer = R.ReadU64();
        break;
    }
    if (R.Remaining() == 0)
    {
        if (PendingLootGuid && (PendingLootGuid == Failure.Item || PendingLootGuid == Failure.OtherItem)
            && EntityManager.FindItem(PendingLootGuid)) PendingLootGuid = 0;
        if (PendingSocketItem == Failure.Item || PendingSocketItem == Failure.OtherItem) PendingSocketItem = 0;
        OnInventoryFailure.Broadcast(Failure);
    }
}
