#include "WowPacketHandler.h"

namespace
{
constexpr uint8 BaseInventoryBag = 255;
constexpr uint8 FirstBackpackSlot = 23;
constexpr uint8 LastBackpackSlot = 38;
constexpr uint8 FirstBankSlot = 39;
constexpr uint8 LastBankSlot = 66;
constexpr uint32 UnitFlagInCombat = 0x00080000u;

bool ReadGuid(FPacketReader& Reader, uint64& Guid)
{
    if (!Reader.CanRead(1)) return false;
    const uint8 Mask = Reader.Data[Reader.Pos];
    if (!Reader.CanRead(1 + FMath::CountBits(Mask))) return false;
    Guid = Reader.ReadPackedGuid();
    return true;
}

bool ReadString(FPacketReader& Reader, FString& Value)
{
    if (!Reader.CanRead(1)) return false;
    Value = Reader.ReadCString();
    return Reader.Data[Reader.Pos - 1] == 0;
}

void AppendGuid(TArray<uint8>& Payload, uint64 Guid)
{
    const int32 MaskOffset = Payload.Add(0);
    for (int32 Byte = 0; Byte < 8; ++Byte)
    {
        if (const uint8 Value = uint8(Guid >> (Byte * 8)))
        {
            Payload[MaskOffset] |= uint8(1 << Byte);
            Payload.Add(Value);
        }
    }
}

void AppendString(TArray<uint8>& Payload, const FString& Value)
{
    const FTCHARToUTF8 Utf8(*Value);
    Payload.Append(reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length() + 1);
}
}

int32 FWowEquipmentSetItemLocation::ToLuaLocation(bool bForSlotFlyout) const
{
    if (Bag == BaseInventoryBag)
    {
        if (bForSlotFlyout && Slot >= FirstBackpackSlot && Slot <= LastBackpackSlot)
            return 0x300001 + Slot - FirstBackpackSlot;
        if (Slot <= LastBackpackSlot) return 0x100001 + Slot;
        return 0x400001 + Slot;
    }
    if (Bag >= 67) return 0x600001 + ((Bag - 66) << 8) + Slot;
    return 0x300001 + ((Bag - 18) << 8) + Slot;
}

const FWowEquipmentSet* FWowPacketHandler::FindEquipmentSet(uint32 Index) const
{
    return EquipmentSets.FindByPredicate([Index](const FWowEquipmentSet& Set) { return Set.Index == Index; });
}

const FWowEquipmentSet* FWowPacketHandler::FindEquipmentSet(const FString& Name) const
{
    return EquipmentSets.FindByPredicate([&](const FWowEquipmentSet& Set)
    {
        return Set.Name.Equals(Name, ESearchCase::CaseSensitive);
    });
}

TOptional<FWowEquipmentSetItemLocation> FWowPacketHandler::FindEquipmentSetItem(uint64 Guid) const
{
    const auto* Player = EntityManager.GetLocalPlayer();
    if (!Player || Guid <= FWowEquipmentSet::IgnoreSlot) return {};

    for (uint8 Slot = 0; Slot < FWowEquipmentSet::SlotCount; ++Slot)
        if (Player->GetEquipmentItemGuid(Slot) == Guid) return FWowEquipmentSetItemLocation{BaseInventoryBag, Slot};
    for (uint8 Slot = FirstBackpackSlot; Slot <= LastBackpackSlot; ++Slot)
        if (Player->GetBackpackItemGuid(Slot - FirstBackpackSlot) == Guid) return FWowEquipmentSetItemLocation{BaseInventoryBag, Slot};

    const auto FindInBag = [&](uint64 BagGuid, uint8 Bag) -> TOptional<FWowEquipmentSetItemLocation>
    {
        if (const auto* Container = EntityManager.FindContainer(BagGuid))
            for (int32 Slot = 0; Slot < Container->GetNumSlots(); ++Slot)
                if (Container->GetItemGuidAtSlot(Slot) == Guid) return FWowEquipmentSetItemLocation{Bag, uint8(Slot)};
        return {};
    };
    for (uint8 Bag = 1; Bag <= 4; ++Bag)
        if (auto Location = FindInBag(Player->GetBagGuid(Bag), 18 + Bag)) return Location;

    if (!CurrentBankerGuid) return {};
    for (uint8 Slot = FirstBankSlot; Slot <= LastBankSlot; ++Slot)
        if (Player->GetBankItemGuid(Slot - FirstBankSlot) == Guid) return FWowEquipmentSetItemLocation{BaseInventoryBag, Slot};
    for (uint8 Bag = 0; Bag < 7; ++Bag)
        if (auto Location = FindInBag(Player->GetBankBagGuid(Bag), 67 + Bag)) return Location;
    return {};
}

void FWowPacketHandler::ResetEquipmentSets()
{
    EquipmentSets.Reset();
    PendingEquipmentSetName.Reset();
    EquipmentSetSwap = {};
    bEquipmentSetListLoaded = false;
    ++EquipmentSetRevision;
    ++EquipmentSetSession;
}

void FWowPacketHandler::HandleEquipmentSetList(FPacketReader& Reader)
{
    if (!Reader.CanRead(4)) return;
    const uint32 Count = Reader.ReadU32();
    if (Count > FWowEquipmentSet::MaxSets) return;
    TArray<FWowEquipmentSet> Sets;
    Sets.Reserve(Count);
    uint32 SeenIndices = 0;
    TSet<uint64> SeenGuids;
    for (uint32 Row = 0; Row < Count; ++Row)
    {
        FWowEquipmentSet Set;
        if (!ReadGuid(Reader, Set.Guid) || !Set.Guid || SeenGuids.Contains(Set.Guid) || !Reader.CanRead(4)) return;
        Set.Index = Reader.ReadU32();
        if (Set.Index >= FWowEquipmentSet::MaxSets || (SeenIndices & (1u << Set.Index))) return;
        SeenIndices |= 1u << Set.Index;
        SeenGuids.Add(Set.Guid);
        if (!ReadString(Reader, Set.Name) || !ReadString(Reader, Set.Icon)) return;
        for (uint64& Guid : Set.Items)
            if (!ReadGuid(Reader, Guid)) return;
        Sets.Add(MoveTemp(Set));
    }
    if (Reader.Remaining()) return;
    EquipmentSets = MoveTemp(Sets);
    bEquipmentSetListLoaded = true;
    ++EquipmentSetRevision;
}

void FWowPacketHandler::HandleEquipmentSetSaved(FPacketReader& Reader)
{
    if (!Reader.CanRead(4)) return;
    const uint32 Index = Reader.ReadU32();
    uint64 Guid;
    if (!ReadGuid(Reader, Guid) || Reader.Remaining()) return;
    const int32 Row = EquipmentSets.IndexOfByPredicate([Index](const FWowEquipmentSet& Set) { return Set.Index == Index; });
    if (Row == INDEX_NONE || EquipmentSets[Row].Guid) return;
    if (Guid) EquipmentSets[Row].Guid = Guid;
    else EquipmentSets.RemoveAt(Row);
    ++EquipmentSetRevision;
}

void FWowPacketHandler::HandleEquipmentSetUseResult(FPacketReader& Reader)
{
    if (Reader.Remaining() != 1 || !HasPendingEquipmentSetSwap()) return;
    EquipmentSetSwap = {MoveTemp(PendingEquipmentSetName), Reader.ReadU8()};
    PendingEquipmentSetName.Reset();
    ++EquipmentSetSwapRevision;
}

bool FWowPacketHandler::SaveEquipmentSet(const FString& Name, const FString& Icon, uint32 IgnoredSlots,
    const FWowEquipmentSet* Existing)
{
    const auto* Player = EntityManager.GetLocalPlayer();
    const auto* Named = FindEquipmentSet(Name);
    if (!Player || !bEquipmentSetListLoaded || !OnSendPacket.IsBound() || Name.IsEmpty()
        || FTCHARToUTF8(*Name).Length() > 16 || FTCHARToUTF8(*Icon).Length() > 100
        || (Named && Named != Existing) || (Existing && !Existing->Guid)) return false;

    FWowEquipmentSet Set;
    if (Existing)
    {
        Set.Index = Existing->Index;
        Set.Guid = Existing->Guid;
    }
    else
    {
        while (Set.Index < FWowEquipmentSet::MaxSets && FindEquipmentSet(Set.Index)) ++Set.Index;
        if (Set.Index == FWowEquipmentSet::MaxSets) return false;
    }
    Set.Name = Name;
    Set.Icon = Icon;
    TArray<uint8> Payload;
    AppendGuid(Payload, Set.Guid);
    Payload.Append(reinterpret_cast<const uint8*>(&Set.Index), sizeof(Set.Index));
    AppendString(Payload, Set.Name);
    AppendString(Payload, Set.Icon);
    for (uint8 Slot = 0; Slot < FWowEquipmentSet::SlotCount; ++Slot)
    {
        Set.Items[Slot] = (IgnoredSlots & (1u << Slot)) ? FWowEquipmentSet::IgnoreSlot : Player->GetEquipmentItemGuid(Slot);
        AppendGuid(Payload, Set.Items[Slot]);
    }
    if (Existing) EquipmentSets[Existing - EquipmentSets.GetData()] = MoveTemp(Set);
    else EquipmentSets.Add(MoveTemp(Set));
    ++EquipmentSetRevision;
    OnSendPacket.Execute(WowOpcode::CMSG_EQUIPMENT_SET_SAVE, Payload);
    return true;
}

bool FWowPacketHandler::DeleteEquipmentSet(uint32 Index)
{
    const int32 Row = EquipmentSets.IndexOfByPredicate([Index](const FWowEquipmentSet& Set) { return Set.Index == Index; });
    if (Row == INDEX_NONE || !EquipmentSets[Row].Guid || !OnSendPacket.IsBound()) return false;
    TArray<uint8> Payload;
    AppendGuid(Payload, EquipmentSets[Row].Guid);
    EquipmentSets.RemoveAt(Row);
    ++EquipmentSetRevision;
    OnSendPacket.Execute(WowOpcode::CMSG_DELETEEQUIPMENT_SET, Payload);
    return true;
}

bool FWowPacketHandler::UseEquipmentSet(uint32 Index, FWowEquipmentSetWarnings& Warnings)
{
    Warnings = {};
    const auto* Player = EntityManager.GetLocalPlayer();
    const auto* Set = FindEquipmentSet(Index);
    if (!Player || !Set || !Set->Guid || HasPendingEquipmentSetSwap() || !OnSendPacket.IsBound()) return false;
    const bool bCombat = (Player->GetField(UnitField::FLAGS) & UnitFlagInCombat) != 0;
    TArray<uint8> Payload;
    Payload.Reserve(FWowEquipmentSet::SlotCount * 3);
    for (uint8 Slot = 0; Slot < FWowEquipmentSet::SlotCount; ++Slot)
    {
        uint64 Guid = Set->Items[Slot];
        FWowEquipmentSetItemLocation Source;
        if (bCombat && (Slot < PlayerField::EQUIPMENT_SLOT_MAINHAND || Slot > PlayerField::EQUIPMENT_SLOT_RANGED))
        {
            Warnings.bCombat |= Guid != FWowEquipmentSet::IgnoreSlot && Guid != Player->GetEquipmentItemGuid(Slot);
            Guid = FWowEquipmentSet::IgnoreSlot;
        }
        if (Guid > FWowEquipmentSet::IgnoreSlot)
        {
            if (const auto Location = FindEquipmentSetItem(Guid)) Source = Location.GetValue();
            else
            {
                Warnings.bMissingItem = true;
                Guid = FWowEquipmentSet::IgnoreSlot;
            }
        }
        AppendGuid(Payload, Guid);
        Payload.Add(Source.Bag);
        Payload.Add(Source.Slot);
    }
    PendingEquipmentSetName = Set->Name;
    OnSendPacket.Execute(WowOpcode::CMSG_EQUIPMENT_SET_USE, Payload);
    return true;
}
