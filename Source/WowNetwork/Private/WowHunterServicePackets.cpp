#include "WowPacketHandler.h"
#include "HAL/PlatformTime.h"
#include "WowConnectionManager.h"

namespace
{
template <typename ValueType>
void AppendHunterServiceValue(TArray<uint8>& Data, const ValueType& Value)
{
    Data.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value));
}

bool ReadPetNameText(FPacketReader& Reader, FString& Value, int32 Capacity)
{
    int32 Length = 0;
    while (Length < Reader.Remaining() && Length < Capacity && Reader.Data[Reader.Pos + Length]) ++Length;
    if (Length == Capacity || !Reader.CanRead(Length + 1)) return false;
    Value = Reader.ReadCString();
    return true;
}
}

void FWowPacketHandler::RegisterHunterServiceHandlers()
{
    Handlers.Add(WowOpcode::MSG_LIST_STABLED_PETS, &FWowPacketHandler::HandleStableList);
    Handlers.Add(WowOpcode::SMSG_STABLE_RESULT, &FWowPacketHandler::HandleStableResult);
    Handlers.Add(WowOpcode::SMSG_PET_NAME_QUERY_RESPONSE, &FWowPacketHandler::HandlePetNameResponse);
    Handlers.Add(WowOpcode::MSG_TALENT_WIPE_CONFIRM, &FWowPacketHandler::HandleTalentWipeOffer);
    Handlers.Add(WowOpcode::SMSG_SUMMON_REQUEST, &FWowPacketHandler::HandleSummonOffer);
}

FWowPacketHandler::FPetNameTarget FWowPacketHandler::LocalPetNameTarget() const
{
    const auto* Player = EntityManager.GetLocalPlayer();
    const uint64 Guid = Player ? Player->GetField64(UnitField::SUMMON) : 0;
    const auto* Pet = Guid ? EntityManager.Find(Guid) : nullptr;
    if (!Pet || !Pet->IsUnit() || Pet->IsPlayer()) return {};
    return {Guid, Pet->GetField(UnitField::PETNUMBER), Pet->GetField(UnitField::PET_NAME_TIMESTAMP)};
}

const FString* FWowPacketHandler::FindLocalPetName(uint64 Guid) const
{
    if (NamedLocalPet.Guid != Guid || LocalPetName.IsEmpty()) return nullptr;
    return NamedLocalPet == LocalPetNameTarget() ? &LocalPetName : nullptr;
}

void FWowPacketHandler::RefreshLocalPetName()
{
    const FPetNameTarget Pet = LocalPetNameTarget();
    if (!Pet.Number || NamedLocalPet == Pet || PendingPetNames.Contains(Pet.Number) || !OnSendPacket.IsBound()) return;

    TArray<uint8> Query;
    AppendHunterServiceValue(Query, Pet.Number);
    AppendHunterServiceValue(Query, Pet.Guid);
    // Replies carry a pet number only. Keep the requested GUID and timestamp until its reply arrives.
    PendingPetNames.Add(Pet.Number, Pet);
    OnSendPacket.Execute(WowOpcode::CMSG_PET_NAME_QUERY, Query);
}

void FWowPacketHandler::HandlePetNameResponse(FPacketReader& Reader)
{
    if (!Reader.CanRead(10)) return;
    const uint32 Number = Reader.ReadU32();
    if (!PendingPetNames.Contains(Number)) return;

    FString Name;
    if (!ReadPetNameText(Reader, Name, 80) || !Reader.CanRead(5)) return;
    const uint32 Timestamp = Reader.ReadU32();
    const uint8 HasDeclinedNames = Reader.ReadU8();
    if (HasDeclinedNames > 1 || (Name.IsEmpty() && (Timestamp || HasDeclinedNames))) return;
    if (HasDeclinedNames)
    {
        FString DeclinedName;
        for (int32 Case = 0; Case < 5; ++Case)
            if (!ReadPetNameText(Reader, DeclinedName, 96)) return;
    }
    if (Reader.Remaining()) return;

    FPetNameTarget Requested;
    PendingPetNames.RemoveAndCopyValue(Number, Requested);
    const FPetNameTarget Current = LocalPetNameTarget();
    if (!(Requested == Current))
    {
        RefreshLocalPetName();
        return;
    }
    if (!Name.IsEmpty() && Timestamp != Current.Timestamp) return;

    NamedLocalPet = Current;
    LocalPetName = MoveTemp(Name);
    if (!LocalPetName.IsEmpty()) OnLocalPetName.Broadcast(Current.Guid);
}

void FWowPacketHandler::SetAmmo(uint32 ItemId)
{
    TArray<uint8> Data;
    AppendHunterServiceValue(Data, ItemId);
    OnSendPacket.ExecuteIfBound(WowOpcode::CMSG_SET_AMMO, Data);
}

void FWowPacketHandler::RequestStableList(uint64 Guid)
{
    if (!Guid || !OnSendPacket.IsBound()) return;
    TArray<uint8> Data;
    AppendHunterServiceValue(Data, Guid);
    PendingStableListGuid = Guid;
    OnSendPacket.Execute(WowOpcode::MSG_LIST_STABLED_PETS, Data);
}

void FWowPacketHandler::CloseStable()
{
    const bool bWasOpen = Stable.Guid != 0;
    Stable = {};
    if (PendingStableListGuid) ClosedStableListGuid = PendingStableListGuid;
    PendingStableListGuid = 0;
    if (bWasOpen) OnStableClosed.Broadcast();
}

void FWowPacketHandler::HandleStableList(FPacketReader& Reader)
{
    if (!Reader.CanRead(10)) return;
    FStableSnapshot Next;
    Next.Guid = Reader.ReadU64();
    const uint8 Count = Reader.ReadU8();
    Next.Slots = Reader.ReadU8();
    if (!Next.Guid || Next.Slots > 4 || Count > Next.Slots + 1) return;

    TSet<uint32> Numbers;
    for (uint8 Index = 0; Index < Count; ++Index)
    {
        if (!Reader.CanRead(14)) return;
        FStablePet Pet;
        Pet.Number = Reader.ReadU32();
        Pet.Entry = Reader.ReadU32();
        Pet.Level = Reader.ReadU32();
        const int32 NameStart = Reader.Pos;
        Pet.Name = Reader.ReadCString();
        if (!Pet.Number || !Pet.Entry || Numbers.Contains(Pet.Number) || !Reader.CanRead(1) || Reader.Pos - NameStart > 128) return;
        Numbers.Add(Pet.Number);
        switch (Reader.ReadU8())
        {
            case 1:
                if (Next.Active.IsSet()) return;
                Next.Active = MoveTemp(Pet);
                break;
            case 2:
                Next.Stored.Add(MoveTemp(Pet));
                break;
            default:
                return;
        }
    }
    if (Reader.Remaining() || Next.Stored.Num() > Next.Slots) return;
    if (ClosedStableListGuid == Next.Guid && PendingStableListGuid != Next.Guid)
    {
        ClosedStableListGuid = 0;
        return;
    }
    if (PendingStableListGuid == Next.Guid) PendingStableListGuid = 0;
    if (ClosedStableListGuid == Next.Guid) ClosedStableListGuid = 0;

    const bool bOpening = Stable.Guid != Next.Guid;
    if (!bOpening)
    {
        Next.SelectedNumber = Stable.SelectedNumber;
        if (Next.GetSelectedIndex() < 0) Next.SelectedNumber = 0;
    }
    Stable = MoveTemp(Next);
    OnStableList.Broadcast(bOpening);
}

void FWowPacketHandler::HandleStableResult(FPacketReader& Reader)
{
    if (Reader.Remaining() != 1 || !Stable.Guid || !Stable.bActionPending) return;
    Stable.bActionPending = false;
    const uint8 Result = Reader.ReadU8();
    if (Result >= 8 && Result <= 10)
    {
        RequestStableList(Stable.Guid);
        return;
    }
    OnStableResult.Broadcast(Result);
}

void FWowPacketHandler::RequestStableAction(uint16 Opcode, uint32 PetNumber)
{
    if (!Stable.Guid || Stable.bActionPending || PendingStableListGuid || !OnSendPacket.IsBound()) return;
    TArray<uint8> Data;
    AppendHunterServiceValue(Data, Stable.Guid);
    if (PetNumber) AppendHunterServiceValue(Data, PetNumber);
    Stable.bActionPending = true;
    OnSendPacket.Execute(Opcode, Data);
}

void FWowPacketHandler::HandleTalentWipeOffer(FPacketReader& Reader)
{
    if (Reader.Remaining() != 12) return;
    const uint64 TrainerGuid = Reader.ReadU64();
    const uint32 Copper = Reader.ReadU32();
    if (!TrainerGuid && Copper) return;
    TalentWipeTrainerGuid = TrainerGuid;
    if (TrainerGuid) OnTalentWipeOffer.Broadcast(Copper);
    else OnTalentWipeRejected.Broadcast();
}

void FWowPacketHandler::ConfirmTalentWipe()
{
    if (!TalentWipeTrainerGuid || !OnSendPacket.IsBound()) return;
    TArray<uint8> Data;
    AppendHunterServiceValue(Data, TalentWipeTrainerGuid);
    TalentWipeTrainerGuid = 0;
    OnSendPacket.Execute(WowOpcode::MSG_TALENT_WIPE_CONFIRM, Data);
}

void FWowPacketHandler::HandleSummonOffer(FPacketReader& Reader)
{
    if (Reader.Remaining() != 16) return;
    const uint64 Guid = Reader.ReadU64();
    const uint32 Area = Reader.ReadU32();
    const uint32 TimeoutMs = Reader.ReadU32();
    if (!Guid || !TimeoutMs) return;
    SummonOffer = {Guid, Area, FPlatformTime::Seconds() + TimeoutMs / 1000.0};
    if (!PlayerNameCache.Contains(Guid))
    {
        TArray<uint8> Data;
        AppendHunterServiceValue(Data, Guid);
        OnSendPacket.ExecuteIfBound(WowOpcode::CMSG_NAME_QUERY, Data);
    }
    OnSummonOffer.Broadcast();
}

double FWowPacketHandler::SummonTimeLeft() const
{
    return FMath::Max(0.0, SummonOffer.ExpiresAt - FPlatformTime::Seconds());
}

bool FWowPacketHandler::CanAcceptSummon() const
{
    const auto* Player = EntityManager.GetLocalPlayer();
    constexpr uint32 BlockingFlags = 0x00040000u | 0x00080000u | 0x00400000u | 0x00800000u;
    return Player && !Player->IsDead() && !(Player->GetUnitFlags() & BlockingFlags) && !Player->IsOnTaxi();
}

void FWowPacketHandler::RespondToSummon(bool bAccept)
{
    if (!SummonOffer.Guid || !OnSendPacket.IsBound()) return;
    if (bAccept && (!CanAcceptSummon() || SummonTimeLeft() <= 0.0)) return;
    TArray<uint8> Data;
    AppendHunterServiceValue(Data, SummonOffer.Guid);
    Data.Add(bAccept ? 1 : 0);
    SummonOffer = {};
    OnSendPacket.Execute(WowOpcode::CMSG_SUMMON_RESPONSE, Data);
}

void FWowPacketHandler::ClearSummonOffer()
{
    if (!SummonOffer.Guid) return;
    SummonOffer = {};
    OnSummonCancelled.Broadcast();
}

void FWowPacketHandler::ResetHunterServices()
{
    CloseStable();
    ClosedStableListGuid = 0;
    NamedLocalPet = {};
    LocalPetName.Reset();
    PendingPetNames.Reset();
    TalentWipeTrainerGuid = 0;
    ClearSummonOffer();
}

void UWowConnectionManager::PickupAmmoCursor(uint32 ItemId, const FString& Link)
{
    CursorPayload = {};
    CursorPayload.Type = ECursorPayloadType::Ammo;
    CursorPayload.PrimaryId = ItemId;
    CursorPayload.Detail = Link;
    OnCursorChanged.Broadcast();
}

uint32 UWowConnectionManager::GetCursorAmmo() const
{
    return CursorPayload.Type == ECursorPayloadType::Ammo ? uint32(CursorPayload.PrimaryId) : 0;
}

void UWowConnectionManager::PickupStablePetCursor(uint32 PetNumber, const FString& Icon)
{
    CursorPayload = {};
    CursorPayload.Type = ECursorPayloadType::StablePet;
    CursorPayload.PrimaryId = PetNumber;
    CursorPayload.Detail = Icon;
    OnCursorChanged.Broadcast();
}

uint32 UWowConnectionManager::GetCursorStablePet() const
{
    return CursorPayload.Type == ECursorPayloadType::StablePet ? uint32(CursorPayload.PrimaryId) : 0;
}
