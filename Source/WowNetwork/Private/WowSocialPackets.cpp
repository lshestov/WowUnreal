#include "WowPacketHandler.h"
#include "WowOpcodes.h"

namespace
{
constexpr uint32 FriendMask = 1;
constexpr uint32 IgnoreMask = 2;

bool ReadNote(FPacketReader& R, FString& Note)
{
    if (!R.CanRead(1)) return false;
    Note = R.ReadCString();
    return R.Data[R.Pos - 1] == 0;
}

bool ReadPresenceDetails(FPacketReader& R, FWowFriendInfo& Contact)
{
    if (!R.CanRead(12)) return false;
    Contact.AreaId = R.ReadU32();
    Contact.Level = R.ReadU32();
    Contact.Class = R.ReadU32();
    return true;
}

void SortContacts(TArray<FWowFriendInfo>& Rows)
{
    Rows.Sort([](const FWowFriendInfo& A, const FWowFriendInfo& B)
    {
        if (A.bConnected != B.bConnected) return A.bConnected;
        const int32 Order = A.Name.Compare(B.Name, ESearchCase::IgnoreCase);
        return Order ? Order < 0 : A.Guid < B.Guid;
    });
}
}

void FWowPacketHandler::RefreshContacts(uint32 Mask)
{
    TSet<uint64> Missing;
    auto Resolve = [&](TArray<FWowFriendInfo>& Rows)
    {
        for (auto& Row : Rows)
        {
            Row.Name = PlayerNameCache.FindRef(Row.Guid);
            if (Row.Name.IsEmpty()) Missing.Add(Row.Guid);
        }
        SortContacts(Rows);
    };
    if (Mask & FriendMask) { Resolve(FriendsList); ++FriendRevision; }
    if (Mask & IgnoreMask) { Resolve(IgnoreList); ++IgnoreRevision; }
    for (uint64 Guid : Missing) RequestPlayerName(Guid);
    if (Mask & FriendMask) OnFriendListUpdated.Broadcast();
}

void FWowPacketHandler::RequestPlayerName(uint64 Guid)
{
    if (!Guid || PlayerNameCache.Contains(Guid) || PendingContactNames.Contains(Guid) || !OnSendPacket.IsBound()) return;
    PendingContactNames.Add(Guid);
    MissingContactNames.Remove(Guid);
    TArray<uint8> Request;
    Request.Append(reinterpret_cast<const uint8*>(&Guid), sizeof(Guid));
    OnSendPacket.Execute(WowOpcode::CMSG_NAME_QUERY, Request);
}

void FWowPacketHandler::RequestRandomRoll(uint32 Minimum, uint32 Maximum)
{
    if (!Maximum || Minimum > Maximum || Maximum > 1000000 || !OnSendPacket.IsBound()) return;
    const uint32 Bounds[] = {Minimum, Maximum};
    TArray<uint8> Body;
    Body.Append(reinterpret_cast<const uint8*>(Bounds), sizeof(Bounds));
    OnSendPacket.Execute(WowOpcode::MSG_RANDOM_ROLL, Body);
}

void FWowPacketHandler::HandleRandomRoll(FPacketReader& Reader)
{
    if (Reader.Remaining() != 20) return;
    const FRandomRollResult Roll{Reader.ReadU32(), Reader.ReadU32(), Reader.ReadU32(), Reader.ReadU64()};
    if (!Roll.Roller || Roll.Result < Roll.Minimum || Roll.Result > Roll.Maximum) return;
    if (IgnoreList.ContainsByPredicate([&](const FWowFriendInfo& Entry) { return Entry.Guid == Roll.Roller; })) return;
    // An uncached name arrives asynchronously. Bound the number of announcements retained until then.
    if (PendingRandomRolls.Num() >= 256) PendingRandomRolls.RemoveAt(0);
    PendingRandomRolls.Add(Roll);
    if (Roll.Roller != EntityManager.LocalPlayerGuid) RequestPlayerName(Roll.Roller);
}

void FWowPacketHandler::SetPassOnGroupLoot(bool bPass)
{
    if (!OnSendPacket.IsBound()) return;
    bPassOnGroupLoot = bPass;
    OnSendPacket.Execute(WowOpcode::CMSG_OPT_OUT_OF_LOOT, {uint8(bPass), 0, 0, 0});
}

void FWowPacketHandler::SendWhoQuery(const FWhoQuery& Query)
{
    if (!OnSendPacket.IsBound() || Query.Zones.Num()>10 || Query.Words.Num()>4) return;
    TArray<uint8> Payload;
    const auto Number=[&](uint32 Value){ Payload.Append(reinterpret_cast<const uint8*>(&Value),sizeof(Value)); };
    const auto String=[&](const FString& Value)
    {
        const FTCHARToUTF8 Bytes(*Value);
        Payload.Append(reinterpret_cast<const uint8*>(Bytes.Get()),Bytes.Length());
        Payload.Add(0);
    };
    Number(Query.MinLevel); Number(Query.MaxLevel);
    String(Query.Name); String(Query.Guild);
    Number(Query.RaceMask); Number(Query.ClassMask);
    Number(Query.Zones.Num());
    for (uint32 Zone : Query.Zones) Number(Zone);
    Number(Query.Words.Num());
    for (const auto& Word : Query.Words) String(Word);
    OnSendPacket.Execute(WowOpcode::CMSG_WHO,Payload);
}

void FWowPacketHandler::UpdateContactName(uint64 Guid, const FString& Name)
{
    PendingContactNames.Remove(Guid);
    MissingContactNames.Remove(Guid);
    const auto Update = [&](TArray<FWowFriendInfo>& Rows)
    {
        auto* Row = Rows.FindByPredicate([Guid](const auto& Entry) { return Entry.Guid == Guid; });
        if (!Row || Row->Name == Name) return false;
        Row->Name = Name;
        SortContacts(Rows);
        return true;
    };
    if (Update(FriendsList)) { ++FriendRevision; OnFriendListUpdated.Broadcast(); }
    if (Update(IgnoreList)) ++IgnoreRevision;
}

void FWowPacketHandler::ResetContacts()
{
    ContactNotices.Reset();
    PendingRandomRolls.Reset();
    PendingContactNames.Reset();
    MissingContactNames.Reset();
    WhoResults.Reset();
    WhoTotal=0;
    WhoRevision=0;
    FriendsList.Reset();
    IgnoreList.Reset();
    ++FriendRevision;
    ++IgnoreRevision;
}

void FWowPacketHandler::HandleFriendList(FPacketReader& R)
{
    if (!R.CanRead(8)) return;
    const uint32 Mask = R.ReadU32();
    const uint32 Count = R.ReadU32();
    if (Count > uint32(R.Remaining()) / 13) return;

    TArray<FWowFriendInfo> Friends, Ignores;
    TSet<uint64> Seen;
    for (uint32 Index = 0; Index < Count; ++Index)
    {
        if (!R.CanRead(13)) return;
        FWowFriendInfo Contact;
        Contact.Guid = R.ReadU64();
        const uint32 Flags = R.ReadU32();
        if (!Contact.Guid || Seen.Contains(Contact.Guid) || !(Flags & Mask) || !ReadNote(R, Contact.Note)) return;
        Seen.Add(Contact.Guid);
        if (Flags & FriendMask)
        {
            if (!R.CanRead(1)) return;
            Contact.Status = R.ReadU8();
            Contact.bConnected = Contact.Status != 0;
            if (Contact.Status && !ReadPresenceDetails(R, Contact)) return;
        }
        if (Flags & Mask & FriendMask) Friends.Add(Contact);
        if (Flags & Mask & IgnoreMask) Ignores.Add(Contact);
    }
    if (R.Remaining()) return;
    if (Mask & FriendMask) FriendsList = MoveTemp(Friends);
    if (Mask & IgnoreMask) IgnoreList = MoveTemp(Ignores);
    RefreshContacts(Mask);
}

void FWowPacketHandler::HandleFriendStatus(FPacketReader& R)
{
    if (!R.CanRead(9)) return;
    const uint8 Result = R.ReadU8();
    FWowFriendInfo Contact;
    Contact.Guid = R.ReadU64();
    const auto Matches = [&](const FWowFriendInfo& Entry) { return Entry.Guid == Contact.Guid; };
    const bool Added = Result == 6 || Result == 7;
    if (Added && !ReadNote(R, Contact.Note)) return;
    if (Result == 2 || Result == 6)
    {
        if (!R.CanRead(1)) return;
        Contact.Status = R.ReadU8();
        Contact.bConnected = true;
        if (!ReadPresenceDetails(R, Contact)) return;
    }
    if (R.Remaining()) return;

    // The observed friend/ignore errors with no name still carry a zero GUID.
    const bool Named = Result == 2 || Result == 3 || (Result >= 5 && Result <= 8)
        || (Result >= 14 && Result <= 16) || (Result >= 21 && Result <= 23);
    if (Result <= 24 || Result == 28)
    {
        if (Named && !Contact.Guid) return;
        if (ContactNotices.Num() >= 256) ContactNotices.RemoveAt(0);
        ContactNotices.Add({Result, Named ? Contact.Guid : 0});
        if (Named) RequestPlayerName(Contact.Guid);
    }
    if (!Contact.Guid) return;

    switch (Result)
    {
    case 3: // Offline
        if (auto* Existing = FriendsList.FindByPredicate(Matches))
        {
            // A live disconnect carries no replacement for the last zone, level or class.
            Existing->bConnected = false;
            RefreshContacts(FriendMask);
        }
        return;
    case 2: // Online
        if (auto* Existing = FriendsList.FindByPredicate(Matches))
        {
            Contact.Note = MoveTemp(Existing->Note);
            *Existing = MoveTemp(Contact);
            RefreshContacts(FriendMask);
        }
        return;
    case 5: // Removed
        FriendsList.RemoveAll(Matches);
        break;
    case 6: // Added online
    case 7: // Added offline
        FriendsList.RemoveAll(Matches);
        FriendsList.Add(MoveTemp(Contact));
        break;
    case 15: // Ignore added
    case 16: // Ignore removed
        IgnoreList.RemoveAll(Matches);
        if (Result == 15) IgnoreList.Add(MoveTemp(Contact));
        RefreshContacts(IgnoreMask);
        return;
    default:
        return;
    }
    RefreshContacts(FriendMask);
}
