#include "WowConnectionManager.h"

namespace
{
template<typename T> void Append(TArray<uint8>& Data, T Value)
{
    Data.Append(reinterpret_cast<const uint8*>(&Value),sizeof(Value));
}
}

void UWowConnectionManager::SendQuestQuery(uint64 Guid, uint32 Quest)
{
    if (GetState()!=EWowSessionState::WorldInGame) return;
    SendRawPacket(WowOpcode::CMSG_QUESTGIVER_QUERY_QUEST, BuildQuestQueryPacket(Guid, Quest));
}

TArray<uint8> UWowConnectionManager::BuildQuestQueryPacket(uint64 GiverGuid, uint32 QuestId)
{
    TArray<uint8> Data;
    Append(Data, GiverGuid);
    Append(Data, QuestId);
    Data.Add(1); // Build 12340 CGPlayer_C::QueryQuest uses this byte for both NPCs and items.
    return Data;
}

void UWowConnectionManager::SendItemQuestQuery(uint64 ItemGuid, uint32 QuestId)
{
    const auto* Item = PacketHandler.EntityManager.FindItem(ItemGuid);
    const auto* Data = Item ? PacketHandler.ItemTemplates.Find(Item->Entry) : nullptr;
    if (!Data || !QuestId || Data->StartQuest != QuestId || IsItemInTrade(ItemGuid) || IsItemInOutgoingMail(ItemGuid)) return;
    const auto Position = PacketHandler.FindEquipmentSetItem(ItemGuid);
    if (!Position || (Position->Bag == 255 ? Position->Slot >= 39 : Position->Bag >= 67)) return;
    SendQuestQuery(ItemGuid, QuestId);
}

void UWowConnectionManager::RequestQuestTemplate(uint32 Id)
{
    if(GetState()!=EWowSessionState::WorldInGame || !Id || PacketHandler.QuestTemplates.Contains(Id) || PacketHandler.RequestedQuestTemplates.Contains(Id)) return;
    PacketHandler.RequestedQuestTemplates.Add(Id); TArray<uint8> Data; Append(Data,Id); SendRawPacket(WowOpcode::CMSG_QUEST_QUERY,Data);
}

TArray<uint8> UWowConnectionManager::BuildQuestAcceptPacket(uint64 Guid,uint32 Quest,const FWowQuestDetails* Offer)
{
    const bool Matches=Offer && Offer->QuestId==Quest && Offer->QuestGiverGuid==Guid;
    TArray<uint8> Data;
    Append(Data,Matches && Offer->DividerGuid ? Offer->DividerGuid : Guid);
    Append(Data,Quest);
    Append(Data,Matches ? uint32(Offer->Finished) : 0u);
    return Data;
}

bool UWowConnectionManager::SendQuestShare(uint32 QuestId)
{
    if (GetState() != EWowSessionState::WorldInGame || !WorldSocket.IsValid() || PacketHandler.GroupInfo.Members.IsEmpty()) return false;
    const auto* Quest = PacketHandler.QuestTemplates.Find(QuestId);
    if (!Quest || !(Quest->Flags & FWowQuestTemplate::ShareableFlag) || !PacketHandler.QuestLog.ContainsByPredicate(
        [QuestId](const FWowQuestLogEntry& Entry) { return Entry.QuestId == QuestId; })) return false;

    TArray<uint8> Data;
    Append(Data, QuestId);
    SendRawPacket(WowOpcode::CMSG_PUSHQUESTTOPARTY, Data);
    return true;
}

bool UWowConnectionManager::SendSharedQuestDecline(uint32 QuestId)
{
    auto& Offer = PacketHandler.QuestDetails;
    const uint64 Sharer = Offer.GetSharingPlayer(PacketHandler.EntityManager.LocalPlayerGuid);
    if (GetState() != EWowSessionState::WorldInGame || !WorldSocket.IsValid() || !Sharer
        || Offer.QuestId != QuestId || Offer.bShareResponseSent) return false;

    TArray<uint8> Data;
    Append(Data, Sharer);
    Append(Data, QuestId);
    Data.Add(3); // QUEST_PARTY_MSG_DECLINE_QUEST.
    Offer.bShareResponseSent = true;
    SendRawPacket(WowOpcode::MSG_QUEST_PUSH_RESULT, Data);
    return true;
}

void UWowConnectionManager::SendQuestComplete(uint64 Guid, uint32 Quest)
{
    if (GetState()!=EWowSessionState::WorldInGame) return;
    TArray<uint8> Data; Append(Data,Guid); Append(Data,Quest);
    SendRawPacket(WowOpcode::CMSG_QUESTGIVER_COMPLETE_QUEST,Data);
}

void UWowConnectionManager::SendQuestRequestReward(uint64 Guid, uint32 Quest)
{
    const auto& Dialog = PacketHandler.QuestDetails;
    if (GetState() != EWowSessionState::WorldInGame || Dialog.QuestGiverGuid != Guid || Dialog.QuestId != Quest
        || !Dialog.RequestedItems.IsSet() || !Dialog.RequestedItems->bCanComplete) return;
    TArray<uint8> Data;
    Append(Data, Guid);
    Append(Data, Quest);
    SendRawPacket(WowOpcode::CMSG_QUESTGIVER_REQUEST_REWARD, Data);
}

void UWowConnectionManager::SendLootMoney()
{
    if (PacketHandler.Loot.Guid && PacketHandler.Loot.Gold) SendRawPacket(WowOpcode::CMSG_LOOT_MONEY);
}

void UWowConnectionManager::SendQuestAbandon(uint32 Quest)
{
    if (GetState()!=EWowSessionState::WorldInGame) return;
    const auto* Player=PacketHandler.EntityManager.GetLocalPlayer();
    if (!Player) return;
    for (uint8 Slot=0; Slot<25; ++Slot)
        if (Player->GetField(PlayerField::BASE+0x000A+Slot*5)==Quest)
        {
            SendRawPacket(0x0194,{Slot}); return;
        }
}

void UWowConnectionManager::RequestItemTemplate(uint32 Id, bool bAppearanceOnly)
{
    if (!Id || PacketHandler.ItemTemplates.Contains(Id) || GetState() != EWowSessionState::WorldInGame) return;

    // A real consumer can join a pending appearance query without sending it twice.
    if (!bAppearanceOnly) PacketHandler.AppearanceOnlyItemQueries.Remove(Id);
    if (PacketHandler.RequestedItems.Contains(Id)) return;

    PacketHandler.RequestedItems.Add(Id);
    if (bAppearanceOnly) PacketHandler.AppearanceOnlyItemQueries.Add(Id);
    TArray<uint8> Data;
    Append(Data, Id);
    SendRawPacket(WowOpcode::CMSG_ITEM_QUERY_SINGLE, Data);
}

int32 UWowConnectionManager::GetBonusActionOffset() const
{
    if (PacketHandler.HasControlledVehicleActionBar()) return 5;
    const auto* Player=PacketHandler.EntityManager.GetLocalPlayer();
    const uint8 Form=Player?Player->GetFieldByte(UnitField::BYTES_2,3):0;
    switch (Form)
    {
    case 1: case 17: return 1;
    case 18: return 2;
    case 5: case 8: case 19: return 3;
    case 31: return 4;
    default: return 0;
    }
}

uint32 UWowConnectionManager::GetActionSlotData(int32 SlotIndex) const
{
    if (SlotIndex >= VehicleActionStart && SlotIndex < VehicleActionStart + VehicleActionCount &&
        PacketHandler.HasControlledVehicleActionBar())
    {
        const auto* Action = PacketHandler.GetControlledVehicleActionSlot(SlotIndex - VehicleActionStart);
        return Action ? Action->ActionId : 0;
    }
    return PacketHandler.ActionButtons.IsValidIndex(SlotIndex) ? PacketHandler.ActionButtons[SlotIndex] : 0;
}

int32 UWowConnectionManager::GetActionBarPage() const
{
    return PacketHandler.HasControlledVehicleActionBar() ? 1 : ActionBarPage;
}

bool UWowConnectionManager::ChangeActionBarPage(int32 Page)
{
    if (Page < 1 || Page > ActionBarPageCount || Page == ActionBarPage) return false;
    ActionBarPage = Page;
    InvalidateDeferredItemContext();
    return true;
}

int32 UWowConnectionManager::GetVisibleActionSlot(int32 ButtonIndex) const
{
    if (ButtonIndex < 0 || ButtonIndex >= 12) return INDEX_NONE;
    const int32 Page = GetActionBarPage();
    const int32 Bonus = Page == 1 ? GetBonusActionOffset() : 0;
    return ButtonIndex + (Bonus ? ActionBarPageCount + Bonus - 1 : Page - 1) * 12;
}
