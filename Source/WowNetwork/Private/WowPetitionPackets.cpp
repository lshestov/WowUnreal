#include "WowPacketHandler.h"

namespace
{
constexpr uint32 TabardDesignerFlag = 0x00080000;
constexpr uint32 MaxPetitionId = 0x7fffffffu;
constexpr int32 MaxSignatures = 10;
constexpr int32 TitleLimit = 255;

bool IsPlayerGuid(uint64 Guid)
{
    return Guid && (Guid >> 48) == 0;
}

bool IsCharterGuid(uint64 Guid)
{
    return (Guid >> 48) == 0x4000;
}

TOptional<uint32> CharterTeamSize(uint32 Entry)
{
    switch (Entry)
    {
    case 5863: return 0u;
    case 23560: return 2u;
    case 23561: return 3u;
    case 23562: return 5u;
    default: return {};
    }
}

uint32 RegistrarFlags(const FWowEntityManager& Entities, uint64 Guid)
{
    const auto* Entity = Entities.Find(Guid);
    return Entity && Entity->IsUnit() && !Entity->IsPlayer() ? Entity->GetField(UnitField::NPC_FLAGS) : 0;
}

const FWowItemEntity* FindOwnedCharter(const FWowEntityManager& Entities, uint64 Guid)
{
    const auto* Item = Entities.FindItem(Guid);
    if (!Item || !CharterTeamSize(Item->Entry).IsSet()) return nullptr;
    return Entities.GetInventoryItems(false, false).Contains(Item) ? Item : nullptr;
}

bool ReadText(FPacketReader& Reader, FString& Value, int32 Limit)
{
    int32 Bytes = 0;
    while (Bytes <= Limit && Bytes < Reader.Remaining() && Reader.Data[Reader.Pos + Bytes]) ++Bytes;
    if (Bytes > Limit || Bytes == Reader.Remaining()) return false;
    Value = Reader.ReadCString();
    return true;
}

bool ValidTitle(const FString& Title)
{
    if (Title.TrimStartAndEnd().IsEmpty() || Title.Len() > TitleLimit) return false;
    const FTCHARToUTF8 Utf8(*Title);
    return Utf8.Length() <= TitleLimit && FCStringAnsi::Strlen(Utf8.Get()) == Utf8.Length();
}

struct FPetitionWire
{
    TArray<uint8> Bytes;
    template <typename T> void Add(T Value)
    {
        Bytes.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value));
    }
    void Text(const FString& Value)
    {
        const FTCHARToUTF8 Utf8(*Value);
        Bytes.Append(reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length() + 1);
    }
};
}

void FWowPacketHandler::RegisterPetitionHandlers()
{
    Handlers.Add(WowOpcode::SMSG_PETITION_SHOWLIST, &FWowPacketHandler::HandlePetitionRegistrar);
    Handlers.Add(WowOpcode::SMSG_PETITION_SHOW_SIGNATURES, &FWowPacketHandler::HandlePetitionSignatures);
    Handlers.Add(WowOpcode::SMSG_PETITION_QUERY_RESPONSE, &FWowPacketHandler::HandlePetitionDetails);
    Handlers.Add(WowOpcode::SMSG_PETITION_SIGN_RESULTS, &FWowPacketHandler::HandlePetitionSignResult);
    Handlers.Add(WowOpcode::MSG_PETITION_DECLINE, &FWowPacketHandler::HandlePetitionDecline);
    Handlers.Add(WowOpcode::SMSG_OFFER_PETITION_ERROR, &FWowPacketHandler::HandlePetitionOfferError);
    Handlers.Add(WowOpcode::MSG_PETITION_RENAME, &FWowPacketHandler::HandlePetitionRename);
    Handlers.Add(WowOpcode::SMSG_TURN_IN_PETITION_RESULTS, &FWowPacketHandler::HandlePetitionTurnInResult);
    EntityManager.OnEntityDestroyed.AddLambda([this](uint64 Guid)
    {
        if (Guid && (Guid == ExpectedPetitionRegistrarGuid || Guid == Petition.Registrar.Guid))
            ClosePetitionRegistrar();
        if (Guid && Guid == Petition.Charter.Guid && !Petition.Charter.bOffer) ClearPetition();
    });
}

void FWowPacketHandler::ResetPetitionState()
{
    ClosePetitionRegistrar();
    ClearPetition();
    PendingPetitionRenameGuid = 0;
    PendingPetitionRenameName.Reset();
    PendingPetitionTurnInGuid = 0;
    PendingPetitionTurnInRegistrarRevision = 0;
    bPendingPetitionArenaTurnIn = false;
    Petition.SignResult = {};
    Petition.TurnInResult = {};
    Petition.DeclinerGuid = 0;
    Petition.OfferErrorGuid = 0;
}

void FWowPacketHandler::ClosePetitionRegistrar()
{
    ExpectedPetitionRegistrarGuid = 0;
    if (!Petition.Registrar.Guid) return;
    Petition.Registrar = {};
    ++Petition.RegistrarRevision;
}

void FWowPacketHandler::ExpectPetitionRegistrarFromGossip(uint64 Guid)
{
    ClosePetitionRegistrar();
    if (RegistrarFlags(EntityManager, Guid) & WowNpcFlags::PETITIONER) ExpectedPetitionRegistrarGuid = Guid;
}

bool FWowPacketHandler::RequestPetitionRegistrar(uint64 NpcGuid)
{
    if (!OnSendPacket.IsBound() || !(RegistrarFlags(EntityManager, NpcGuid) & WowNpcFlags::PETITIONER)) return false;
    ExpectPetitionRegistrarFromGossip(NpcGuid);
    FPetitionWire Wire;
    Wire.Add(NpcGuid);
    OnSendPacket.Execute(WowOpcode::CMSG_PETITION_SHOWLIST, Wire.Bytes);
    return true;
}

bool FWowPacketHandler::BuyPetition(uint32 VendorIndex, const FString& Name)
{
    const auto& Registrar = Petition.Registrar;
    if (!Registrar.Guid || !(RegistrarFlags(EntityManager, Registrar.Guid) & WowNpcFlags::PETITIONER) ||
        !OnSendPacket.IsBound() || !ValidTitle(Name) ||
        !Registrar.Offers.ContainsByPredicate([VendorIndex](const auto& Offer) { return Offer.Index == VendorIndex; }))
        return false;

    FPetitionWire Wire;
    Wire.Add(Registrar.Guid);
    Wire.Bytes.AddZeroed(12); // Petition ID and owner GUID are supplied by the server.
    Wire.Text(Name);
    Wire.Bytes.AddZeroed(1); // Empty body.
    // 12340 writes seven uint32 fields through allowed races, then a uint16 gender mask.
    Wire.Bytes.AddZeroed(7 * 4 + 2);
    Wire.Bytes.AddZeroed(3 * 4 + 10); // Level bounds, choice count and ten empty choice strings.
    Wire.Add(VendorIndex);
    Wire.Add(uint32(0));
    OnSendPacket.Execute(WowOpcode::CMSG_PETITION_BUY, Wire.Bytes);
    return true;
}

bool FWowPacketHandler::OpenPetitionItem(uint64 ItemGuid)
{
    const auto* Item = FindOwnedCharter(EntityManager, ItemGuid);
    if (!Item || !OnSendPacket.IsBound()) return false;
    const uint32 Id = Item->GetField(ItemField::ENCHANTMENT_1_1);
    if (!Id || Id > MaxPetitionId) return false;

    if (Petition.Charter.Guid != ItemGuid || Petition.Charter.PetitionId != Id || Petition.Charter.bOffer)
    {
        ClosePetition();
        auto& Charter = Petition.Charter;
        Charter.Guid = ItemGuid;
        Charter.OwnerGuid = EntityManager.LocalPlayerGuid;
        Charter.PetitionId = Id;
        Charter.TeamSize = CharterTeamSize(Item->Entry).GetValue();
        ++Petition.CharterRevision;
    }
    // A repeat right-click can retry a request if the server never replied.
    bPendingPetitionSignatures = false;
    if (!Petition.Charter.bHasDetails) bPendingPetitionDetails = false;
    return RequestPetitionSignatures();
}

bool FWowPacketHandler::RequestPetitionSignatures()
{
    const auto& Charter = Petition.Charter;
    if (!Charter.Guid || Charter.bOffer || bPendingPetitionSignatures || !OnSendPacket.IsBound()) return false;
    bPendingPetitionSignatures = true;
    FPetitionWire Wire;
    Wire.Add(Charter.Guid);
    OnSendPacket.Execute(WowOpcode::CMSG_PETITION_SHOW_SIGNATURES, Wire.Bytes);
    return true;
}

void FWowPacketHandler::RequestPetitionDetails()
{
    const auto& Charter = Petition.Charter;
    if (!Charter.Guid || Charter.bHasDetails || bPendingPetitionDetails || !OnSendPacket.IsBound()) return;
    bPendingPetitionDetails = true;
    FPetitionWire Wire;
    Wire.Add(Charter.PetitionId);
    Wire.Add(Charter.Guid);
    OnSendPacket.Execute(WowOpcode::CMSG_PETITION_QUERY, Wire.Bytes);
}

void FWowPacketHandler::RequestPetitionNames()
{
    const auto& Charter = Petition.Charter;
    if (Charter.OwnerGuid != EntityManager.LocalPlayerGuid) RequestPlayerName(Charter.OwnerGuid);
    for (uint64 Signer : Charter.Signatures)
        if (Signer != EntityManager.LocalPlayerGuid) RequestPlayerName(Signer);
}

bool FWowPacketHandler::OfferPetition(uint64 TargetGuid)
{
    const auto& Charter = Petition.Charter;
    if (!Charter.IsReady() || Charter.bOffer || !FindOwnedCharter(EntityManager, Charter.Guid) ||
        !IsPlayerGuid(TargetGuid) || TargetGuid == EntityManager.LocalPlayerGuid ||
        !EntityManager.FindPlayer(TargetGuid) || !OnSendPacket.IsBound())
        return false;

    if (PetitionOfferTargets.Num() >= 32) PetitionOfferTargets.Reset();
    PetitionOfferTargets.Add(TargetGuid);
    FPetitionWire Wire;
    Wire.Add(Charter.TeamSize);
    Wire.Add(Charter.Guid);
    Wire.Add(TargetGuid);
    OnSendPacket.Execute(WowOpcode::CMSG_OFFER_PETITION, Wire.Bytes);
    return true;
}

bool FWowPacketHandler::SignPetition(uint8 Choice)
{
    auto& Charter = Petition.Charter;
    if (!Charter.IsReady() || !Charter.bOffer || Charter.bSignPending || !OnSendPacket.IsBound() ||
        Charter.Signatures.Contains(EntityManager.LocalPlayerGuid) ||
        uint32(Charter.Signatures.Num()) >= Charter.MaxSignatures)
        return false;

    Charter.bSignPending = true;
    ++Petition.CharterRevision;
    FPetitionWire Wire;
    Wire.Add(Charter.Guid);
    Wire.Add(Choice);
    OnSendPacket.Execute(WowOpcode::CMSG_PETITION_SIGN, Wire.Bytes);
    return true;
}

bool FWowPacketHandler::DeclinePetition()
{
    const auto& Charter = Petition.Charter;
    if (!Charter.IsReady() || !Charter.bOffer || Charter.bSignPending || !OnSendPacket.IsBound() ||
        Charter.Signatures.Contains(EntityManager.LocalPlayerGuid))
        return false;
    FPetitionWire Wire;
    Wire.Add(Charter.Guid);
    ClearPetition();
    OnSendPacket.Execute(WowOpcode::MSG_PETITION_DECLINE, Wire.Bytes);
    return true;
}

void FWowPacketHandler::ClosePetition()
{
    if (!DeclinePetition()) ClearPetition();
}

void FWowPacketHandler::ClearPetition()
{
    if (Petition.Charter.Guid)
    {
        if (PendingPetitionRenameGuid == Petition.Charter.Guid)
        {
            PendingPetitionRenameGuid = 0;
            PendingPetitionRenameName.Reset();
        }
        ++Petition.CharterRevision;
    }
    Petition.Charter = {};
    bPendingPetitionSignatures = false;
    bPendingPetitionDetails = false;
    PetitionOfferTargets.Reset();
}

bool FWowPacketHandler::RenamePetition(uint64 ItemGuid, const FString& Name)
{
    if (!FindOwnedCharter(EntityManager, ItemGuid) || !OnSendPacket.IsBound() || !ValidTitle(Name)) return false;
    PendingPetitionRenameGuid = ItemGuid;
    PendingPetitionRenameName = Name;
    FPetitionWire Wire;
    Wire.Add(ItemGuid);
    Wire.Text(Name);
    OnSendPacket.Execute(WowOpcode::MSG_PETITION_RENAME, Wire.Bytes);
    return true;
}

bool FWowPacketHandler::TurnInPetition(uint64 ItemGuid, const FWowPetitionBanner* Banner)
{
    const auto* Item = FindOwnedCharter(EntityManager, ItemGuid);
    if (!Item || PendingPetitionTurnInGuid || !OnSendPacket.IsBound()) return false;
    const bool bArena = CharterTeamSize(Item->Entry).GetValue() != 0;
    if (bArena != (Banner != nullptr)) return false;

    FPetitionWire Wire;
    Wire.Add(ItemGuid);
    if (Banner)
    {
        Wire.Add(Banner->Background);
        Wire.Add(Banner->Icon);
        Wire.Add(Banner->IconColor);
        Wire.Add(Banner->Border);
        Wire.Add(Banner->BorderColor);
    }
    PendingPetitionTurnInGuid = ItemGuid;
    PendingPetitionTurnInRegistrarRevision = Petition.RegistrarRevision;
    bPendingPetitionArenaTurnIn = bArena;
    OnSendPacket.Execute(WowOpcode::CMSG_TURN_IN_PETITION, Wire.Bytes);
    return true;
}

void FWowPacketHandler::HandlePetitionRegistrar(FPacketReader& R)
{
    if (!R.CanRead(9)) return;
    FWowPetitionState::FRegistrar Registrar;
    Registrar.Guid = R.ReadU64();
    const uint8 Count = R.ReadU8();
    if (!Registrar.Guid || Registrar.Guid != ExpectedPetitionRegistrarGuid || R.Remaining() != Count * 24)
        return;
    const uint32 Flags = RegistrarFlags(EntityManager, Registrar.Guid);
    if (!(Flags & WowNpcFlags::PETITIONER)) return;

    Registrar.bArena = !(Flags & TabardDesignerFlag);
    if (Count != (Registrar.bArena ? 3 : 1)) return;
    TSet<uint32> Indexes;
    constexpr uint32 ArenaTeamSizes[] = {2, 3, 5};
    for (int32 Row = 0; Row < Count; ++Row)
    {
        FWowPetitionState::FVendorOffer Offer;
        Offer.Index = R.ReadU32();
        Offer.ItemEntry = R.ReadU32();
        Offer.DisplayId = R.ReadU32();
        Offer.Cost = R.ReadU32();
        Offer.TeamSize = R.ReadU32();
        Offer.RequiredSignatures = R.ReadU32();
        if (!Offer.Index || Offer.Index > Count || !Offer.ItemEntry || Indexes.Contains(Offer.Index) ||
            Offer.TeamSize != (Registrar.bArena ? ArenaTeamSizes[Offer.Index - 1] : 0u))
            return;
        Indexes.Add(Offer.Index);
        Registrar.Offers.Add(Offer);
    }
    Registrar.Offers.Sort([](const auto& Left, const auto& Right) { return Left.Index < Right.Index; });
    ExpectedPetitionRegistrarGuid = 0;
    Petition.Registrar = MoveTemp(Registrar);
    ++Petition.RegistrarRevision;
    CloseGossip();
}

void FWowPacketHandler::HandlePetitionSignatures(FPacketReader& R)
{
    if (!R.CanRead(21) || !EntityManager.LocalPlayerGuid) return;
    const uint64 Guid = R.ReadU64();
    const uint64 Sender = R.ReadU64();
    const uint32 Id = R.ReadU32();
    const uint8 Count = R.ReadU8();
    if (!IsCharterGuid(Guid) || !IsPlayerGuid(Sender) || !Id || Id > MaxPetitionId ||
        Count > MaxSignatures || R.Remaining() != Count * 12)
        return;

    const bool bOffer = Sender != EntityManager.LocalPlayerGuid;
    const auto& Current = Petition.Charter;
    const bool bSame = Current.Guid == Guid && Current.PetitionId == Id && Current.bOffer == bOffer;
    if (!bOffer && (!bSame || !bPendingPetitionSignatures || !FindOwnedCharter(EntityManager, Guid))) return;
    if (bOffer && (FindOwnedCharter(EntityManager, Guid) ||
        IgnoreList.ContainsByPredicate([Sender](const FWowFriendInfo& Entry) { return Entry.Guid == Sender; })))
        return;

    TArray<uint64> Signers;
    for (int32 Index = 0; Index < Count; ++Index)
    {
        const uint64 Signer = R.ReadU64();
        R.ReadU32(); // Choice field, unused by guild and arena charters.
        if (!IsPlayerGuid(Signer) || Signers.Contains(Signer)) return;
        Signers.Add(Signer);
    }

    if (!bSame)
    {
        ClearPetition();
        Petition.Charter.Guid = Guid;
        Petition.Charter.PetitionId = Id;
        Petition.Charter.bOffer = true;
    }
    auto& Charter = Petition.Charter;
    bPendingPetitionSignatures = false;
    Charter.SenderGuid = Sender;
    Charter.Signatures = MoveTemp(Signers);
    Charter.bHasSignatures = true;
    ++Petition.CharterRevision;
    RequestPetitionDetails();
    RequestPetitionNames();
}

void FWowPacketHandler::HandlePetitionDetails(FPacketReader& R)
{
    if (!R.CanRead(12)) return;
    const uint32 Id = R.ReadU32();
    const uint64 Owner = R.ReadU64();
    auto& Charter = Petition.Charter;
    if (!Charter.Guid || Id != Charter.PetitionId || !IsPlayerGuid(Owner) ||
        (Charter.bOffer ? Owner == EntityManager.LocalPlayerGuid : Owner != EntityManager.LocalPlayerGuid))
        return;

    FString Name, Body;
    if (!ReadText(R, Name, TitleLimit) || Name.IsEmpty() || !ReadText(R, Body, 4095) || !R.CanRead(42))
        return;
    const uint32 Required = R.ReadU32();
    const uint32 Maximum = R.ReadU32();
    const uint32 SizeOrDeadline = R.ReadU32();
    R.Skip(4 * 4 + 2 + 2 * 4); // Issue date, restrictions and level bounds.
    const uint32 ChoiceCount = R.ReadU32();
    if (Required > Maximum || ChoiceCount > 10) return;

    FString Choice;
    for (int32 Index = 0; Index < 10; ++Index)
        if (!ReadText(R, Choice, 63)) return;

    if (R.Remaining() != 8) return;
    R.ReadU32(); // Vendor index, unused in query responses.
    const uint32 Type = R.ReadU32();
    if (Type > 1 || (Type && SizeOrDeadline != 2 && SizeOrDeadline != 3 && SizeOrDeadline != 5)) return;
    const uint32 TeamSize = Type ? SizeOrDeadline : 0;
    if ((!Charter.bOffer && Charter.TeamSize != TeamSize) || (Charter.bHasDetails && Charter.OwnerGuid != Owner))
        return;
    if (!bPendingPetitionDetails && !Charter.IsReady()) return;

    const bool bRefreshSignatures = Charter.IsReady() && !Charter.bOffer && !bPendingPetitionDetails;
    const bool bChanged = !Charter.bHasDetails || Charter.Name != Name || Charter.Body != Body ||
        Charter.RequiredSignatures != Required || Charter.MaxSignatures != Maximum || Charter.TeamSize != TeamSize;
    bPendingPetitionDetails = false;
    Charter.OwnerGuid = Owner;
    Charter.Name = MoveTemp(Name);
    Charter.Body = MoveTemp(Body);
    Charter.TeamSize = TeamSize;
    Charter.RequiredSignatures = Required;
    Charter.MaxSignatures = Maximum;
    Charter.bHasDetails = true;
    if (bChanged) ++Petition.CharterRevision;
    if (bRefreshSignatures) RequestPetitionSignatures();
    if (bChanged) RequestPetitionNames();
}

void FWowPacketHandler::HandlePetitionSignResult(FPacketReader& R)
{
    if (R.Remaining() != 20) return;
    FWowPetitionState::FSignResult Result;
    Result.Guid = R.ReadU64();
    Result.SignerGuid = R.ReadU64();
    Result.Code = R.ReadU32();
    Result.bLocalSigner = Result.SignerGuid == EntityManager.LocalPlayerGuid;

    auto& Charter = Petition.Charter;
    if (!Charter.Guid || Charter.Guid != Result.Guid || !IsPlayerGuid(Result.SignerGuid) || Result.Code > 11)
        return;
    if (Result.bLocalSigner)
    {
        if (!Charter.bOffer || !Charter.bSignPending) return;
        if (Result.Code == 0) ClearPetition();
        else
        {
            Charter.bSignPending = false;
            ++Petition.CharterRevision;
        }
    }
    else
    {
        if (Charter.bOffer || Charter.OwnerGuid != EntityManager.LocalPlayerGuid ||
            !FindOwnedCharter(EntityManager, Charter.Guid))
            return;
        PetitionOfferTargets.Remove(Result.SignerGuid);
        if (Result.Code == 0)
        {
            if (Charter.Signatures.Contains(Result.SignerGuid) || Charter.Signatures.Num() >= MaxSignatures) return;
            Charter.Signatures.Add(Result.SignerGuid);
            ++Petition.CharterRevision;
            RequestPlayerName(Result.SignerGuid);
        }
    }

    Petition.SignResult = Result;
    ++Petition.SignResultRevision;
}

void FWowPacketHandler::HandlePetitionDecline(FPacketReader& R)
{
    if (R.Remaining() != 8) return;
    const uint64 Decliner = R.ReadU64();
    if (!IsPlayerGuid(Decliner) || !PetitionOfferTargets.Remove(Decliner)) return;
    Petition.DeclinerGuid = Decliner;
    ++Petition.DeclineRevision;
    RequestPlayerName(Decliner);
}

void FWowPacketHandler::HandlePetitionOfferError(FPacketReader& R)
{
    if (R.Remaining() != 8 || !Petition.Charter.IsReady() ||
        Petition.Charter.bOffer || !Petition.Charter.TeamSize)
        return;
    const uint64 Target = R.ReadU64();
    if (!IsPlayerGuid(Target) || !PetitionOfferTargets.Remove(Target)) return;
    Petition.OfferErrorGuid = Target;
    ++Petition.OfferErrorRevision;
    RequestPlayerName(Target);
}

void FWowPacketHandler::HandlePetitionRename(FPacketReader& R)
{
    if (!R.CanRead(9)) return;
    const uint64 Guid = R.ReadU64();
    FString Name;
    if (!Guid || Guid != PendingPetitionRenameGuid || !ReadText(R, Name, TitleLimit) ||
        !Name.Equals(PendingPetitionRenameName, ESearchCase::CaseSensitive) ||
        R.Remaining() || !FindOwnedCharter(EntityManager, Guid))
        return;
    PendingPetitionRenameGuid = 0;
    PendingPetitionRenameName.Reset();
    auto& Charter = Petition.Charter;
    if (Charter.Guid != Guid || Charter.bOffer || !Charter.bHasDetails || Charter.Name == Name) return;
    Charter.Name = MoveTemp(Name);
    ++Petition.CharterRevision;
}

void FWowPacketHandler::HandlePetitionTurnInResult(FPacketReader& R)
{
    if (R.Remaining() != 4 || !PendingPetitionTurnInGuid) return;
    const uint32 Code = R.ReadU32();
    if (Code > 11) return;
    const uint64 Guid = PendingPetitionTurnInGuid;
    const bool bCloseRegistrar = PendingPetitionTurnInRegistrarRevision == Petition.RegistrarRevision;
    PendingPetitionTurnInGuid = 0;
    PendingPetitionTurnInRegistrarRevision = 0;
    bPendingPetitionArenaTurnIn = false;
    Petition.TurnInResult = {Guid, Code};
    ++Petition.TurnInResultRevision;
    if (Code == 0)
    {
        if (Petition.Charter.Guid == Guid) ClearPetition();
        if (bCloseRegistrar) ClosePetitionRegistrar();
    }
}

void FWowPacketHandler::HandlePetitionCommandError(bool bArena, uint32 Action, uint32 Code)
{
    if (!Code) return; // Guild success can precede its authoritative 01C5.
    if (Action == 0 && PendingPetitionTurnInGuid && bPendingPetitionArenaTurnIn == bArena)
    {
        PendingPetitionTurnInGuid = 0;
        PendingPetitionTurnInRegistrarRevision = 0;
        bPendingPetitionArenaTurnIn = false;
    }

    auto& Charter = Petition.Charter;
    if ((Action == 0 || Action == 1) && Charter.bSignPending && (Charter.TeamSize != 0) == bArena)
    {
        Charter.bSignPending = false;
        ++Petition.CharterRevision;
    }
}
