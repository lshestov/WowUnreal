#include "WowPacketHandler.h"

namespace
{
constexpr uint32 MaxPrice = 2147483647;
constexpr double ReplyTimeout = 10.0;
constexpr int32 AuctionRowBytes = 148;

template <typename T> void Append(TArray<uint8>& Data, T Value)
{
    Data.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value));
}

uint32 ListOpcode(EWowAuctionList List)
{
    switch (List)
    {
    case EWowAuctionList::Owner: return WowOpcode::CMSG_AUCTION_LIST_OWNER_ITEMS;
    case EWowAuctionList::Bidder: return WowOpcode::CMSG_AUCTION_LIST_BIDDER_ITEMS;
    default: return WowOpcode::CMSG_AUCTION_LIST_ITEMS;
    }
}
}

void FWowPacketHandler::RequestAuctionHouse(uint64 Guid)
{
    if (!Guid || !OnSendPacket.IsBound()) return;
    if (Auction.Guid && Auction.Guid != Guid) CloseAuctionHouse();
    Auction.RequestedGuid = Guid;
    TArray<uint8> Data;
    Append(Data, Guid);
    OnSendPacket.Execute(WowOpcode::MSG_AUCTION_HELLO, Data);
}

void FWowPacketHandler::HandleAuctionHello(FPacketReader& R)
{
    if (R.Remaining() != 13) return;
    const uint64 Guid = R.ReadU64();
    const uint32 House = R.ReadU32();
    const uint8 Enabled = R.ReadU8();
    if (!Guid || !House || Enabled > 1) return;
    if (Guid != Auction.RequestedGuid)
    {
        const auto* Npc = EntityManager.FindUnit(Guid);
        if (GossipMenu.Guid != Guid || !Npc || !(Npc->GetNpcFlags() & WowNpcFlags::AUCTIONEER)) return;
    }
    Auction.RequestedGuid = 0;
    if (!Enabled)
    {
        CloseAuctionHouse();
        OnAuctionEvent.Broadcast(TEXT("AUCTION_HOUSE_DISABLED"));
        return;
    }
    Auction.Guid = Guid;
    Auction.Id = House;
    if (Auction.List(EWowAuctionList::Browse).Sort.IsEmpty())
        Auction.List(EWowAuctionList::Browse).Sort = {{1,false},{0,true},{5,false},{6,false},{9,true},{8,false},{3,false}};
    if (Auction.List(EWowAuctionList::Owner).Sort.IsEmpty())
        Auction.List(EWowAuctionList::Owner).Sort = {{3,false},{4,false},{1,false},{0,true},{5,false},{8,false},{9,true}};
    if (Auction.List(EWowAuctionList::Bidder).Sort.IsEmpty())
        Auction.List(EWowAuctionList::Bidder).Sort = {{3,false},{8,false},{4,false},{6,false},{1,false},{0,true},{5,false},{9,false}};
    if (GossipMenu.Guid == Guid)
    {
        GossipMenu = {};
        OnGossipClosed.Broadcast();
    }
    OnAuctionEvent.Broadcast(TEXT("AUCTION_HOUSE_SHOW"));
}

void FWowPacketHandler::CloseAuctionHouse()
{
    const bool bWasOpen = Auction.Guid != 0;
    Auction = {};
    if (bWasOpen) OnAuctionEvent.Broadcast(TEXT("AUCTION_HOUSE_CLOSED"));
}

bool FWowPacketHandler::CanQueryAuctions(EWowAuctionList List, bool bGetAll) const
{
    const auto& Results = Auction.List(List);
    const double Now = FPlatformTime::Seconds();
    return Auction.Guid && OnSendPacket.IsBound() && Now >= Results.NextQuery &&
        Now >= Results.ReplyDeadline && (!bGetAll || Now >= Auction.NextGetAll);
}

void FWowPacketHandler::QueryAuctions(EWowAuctionList List, const FWowAuctionQuery& Query)
{
    if (!CanQueryAuctions(List, Query.bGetAll)) return;
    auto& Results = Auction.List(List);
    TArray<uint8> Data;
    Append(Data, Auction.Guid);
    Append(Data, Query.Offset);
    if (List == EWowAuctionList::Browse)
    {
        const FTCHARToUTF8 Name(*Query.Name);
        Data.Append(reinterpret_cast<const uint8*>(Name.Get()), Name.Length());
        Data.Add(0);
        Data.Add(Query.MinLevel);
        Data.Add(Query.MaxLevel);
        Append(Data, Query.InventoryType);
        Append(Data, Query.Class);
        Append(Data, Query.Subclass);
        Append(Data, Query.Quality);
        Data.Add(uint8(Query.bUsable));
        Data.Add(uint8(Query.bGetAll));
        Data.Add(uint8(Results.Sort.Num()));
        for (const auto& Sort : Results.Sort)
        {
            Data.Add(Sort.Column);
            Data.Add(uint8(Sort.bReversed));
        }
        Auction.LastBrowse = Query;
        if (Query.bGetAll) Auction.NextGetAll = FPlatformTime::Seconds() + 900;
        if (Auction.bClearBrowse)
        {
            Results.Rows.Reset();
            Results.Total = 0;
            Results.SelectedId = 0;
            Auction.bClearBrowse = false;
        }
    }
    else if (List == EWowAuctionList::Bidder)
    {
        Append(Data, uint32(Auction.Outbid.Num()));
        for (uint32 Id : Auction.Outbid) Append(Data, Id);
    }
    Results.ReplyDeadline = FPlatformTime::Seconds() + ReplyTimeout;
    Results.bRefresh = false;
    OnSendPacket.Execute(ListOpcode(List), Data);
    if (List == EWowAuctionList::Owner)
    {
        Data.SetNum(sizeof(Auction.Guid));
        OnSendPacket.Execute(WowOpcode::CMSG_AUCTION_LIST_PENDING_SALES, Data);
    }
}

void FWowPacketHandler::HandleAuctionBrowseList(FPacketReader& R) { ReadAuctionList(R, EWowAuctionList::Browse); }
void FWowPacketHandler::HandleAuctionOwnerList(FPacketReader& R) { ReadAuctionList(R, EWowAuctionList::Owner); }
void FWowPacketHandler::HandleAuctionBidderList(FPacketReader& R) { ReadAuctionList(R, EWowAuctionList::Bidder); }

void FWowPacketHandler::ReadAuctionList(FPacketReader& R, EWowAuctionList List)
{
    auto& Results = Auction.List(List);
    if (!Auction.Guid || !Results.ReplyDeadline || !R.CanRead(12)) return;
    const uint32 Count = R.ReadU32();
    if (R.Remaining() < 8 || (R.Remaining() - 8) % AuctionRowBytes != 0 ||
        Count != uint32((R.Remaining() - 8) / AuctionRowBytes)) return;
    TArray<FWowAuctionRow> Rows;
    Rows.Reserve(Count);
    const double Now = FPlatformTime::Seconds();
    for (uint32 Index = 0; Index < Count; ++Index)
    {
        auto& Row = Rows.AddDefaulted_GetRef();
        Row.Id = R.ReadU32();
        Row.Item.ItemEntry = R.ReadU32();
        for (auto& Enchant : Row.Item.Enchantments)
        {
            Enchant.Id = R.ReadU32();
            Enchant.Duration = R.ReadU32();
            Enchant.Charges = R.ReadU32();
        }
        Row.Item.RandomPropertyId = int32(R.ReadU32());
        Row.Item.SuffixFactor = R.ReadU32();
        Row.Item.Count = R.ReadU32();
        Row.Item.Charges = R.ReadU32();
        R.Skip(4);
        Row.Owner = R.ReadU64();
        Row.StartBid = R.ReadU32();
        Row.Increment = R.ReadU32();
        Row.Buyout = R.ReadU32();
        Row.ExpiresAt = Now + R.ReadU32() / 1000.0;
        Row.Bidder = R.ReadU64();
        Row.Bid = R.ReadU32();
        if (!Row.Id || !Row.Item.ItemEntry || !Row.Item.Count) return;
    }
    const uint32 Total = R.ReadU32();
    if (Total < Count) return;
    Results.NextQuery = Now + R.ReadU32() / 1000.0;
    Results.ReplyDeadline = 0;
    Results.Rows = MoveTemp(Rows);
    Results.Total = Total;
    if (List == EWowAuctionList::Owner) Results.Rows.Append(Auction.PendingSales);
    NotifyAuctionList(List);
}

void FWowPacketHandler::HandleAuctionPendingSales(FPacketReader& R)
{
    if (!Auction.Guid || !R.CanRead(4)) return;
    const uint32 Count = R.ReadU32();
    if (Count > uint32(R.Remaining() / 14)) return;
    TArray<FWowAuctionRow> Pending;
    const double Now = FPlatformTime::Seconds();
    for (uint32 Index = 0; Index < Count; ++Index)
    {
        const FString Subject = R.ReadCString();
        const FString Body = R.ReadCString();
        if (!R.CanRead(12)) return;
        R.Skip(8); // Mail id and template id.
        const float Days = R.ReadFloat();
        TArray<FString> SubjectFields, BodyFields;
        Subject.ParseIntoArray(SubjectFields, TEXT(":"), false);
        Body.ParseIntoArray(BodyFields, TEXT(":"), false);
        if (SubjectFields.Num() < 4 || SubjectFields[2] != TEXT("2") || BodyFields.Num() < 5 ||
            !FMath::IsFinite(Days) || Days < 0) continue;
        auto& Row = Pending.AddDefaulted_GetRef();
        Row.Id = FCString::Strtoui64(*SubjectFields[3], nullptr, 10);
        Row.Item.ItemEntry = FCString::Atoi(*SubjectFields[0]);
        Row.Item.RandomPropertyId = FCString::Atoi(*SubjectFields[1]);
        Row.Item.Count = SubjectFields.Num() > 4 ? FMath::Max(1, FCString::Atoi(*SubjectFields[4])) : 1;
        Row.Owner = EntityManager.LocalPlayerGuid;
        Row.Bidder = FCString::Strtoui64(*BodyFields[0], nullptr, 16);
        Row.Bid = FCString::Atoi(*BodyFields[1]);
        Row.Buyout = FCString::Atoi(*BodyFields[2]);
        Row.ExpiresAt = Now + double(Days) * 86400;
        Row.bSold = true;
    }
    if (R.Remaining()) return;
    Auction.PendingSales = MoveTemp(Pending);
    auto& Owner = Auction.List(EWowAuctionList::Owner);
    Owner.Rows.RemoveAll([](const auto& Row) { return Row.bSold; });
    Owner.Rows.Append(Auction.PendingSales);
    NotifyAuctionList(EWowAuctionList::Owner);
}

void FWowPacketHandler::NotifyAuctionList(EWowAuctionList List)
{
    auto& Results = Auction.List(List);
    SortAuctionList(List);
    if (!Results.Rows.ContainsByPredicate([&Results](const auto& Row) { return Row.Id == Results.SelectedId; }))
        Results.SelectedId = 0;
    for (const auto& Row : Results.Rows)
    {
        for (uint64 Guid : {Row.Owner, Row.Bidder})
            if (Guid && !PlayerNameCache.Contains(Guid) && !Auction.RequestedNames.Contains(Guid))
            {
                Auction.RequestedNames.Add(Guid);
                RequestPlayerName(Guid);
            }
    }
    OnAuctionListChanged.Broadcast(List);
}

void FWowPacketHandler::SortAuctionList(EWowAuctionList List)
{
    auto& Results = Auction.List(List);
    if (List == EWowAuctionList::Browse && Results.Total > 50) return;
    const auto Price = [](const FWowAuctionRow& Row) { return Row.Bid ? Row.Bid : Row.StartBid; };
    const auto BuyoutOrBid = [&Price](const FWowAuctionRow& Row) { return Row.Buyout ? Row.Buyout : Price(Row); };
    const auto BidStatus = [this](const FWowAuctionRow& Row) { return Row.Bidder ? 1 + (Row.Bidder == EntityManager.LocalPlayerGuid) : 0; };
    const auto Compare = [](auto A, auto B) { return A < B ? -1 : (A > B ? 1 : 0); };
    Results.Rows.StableSort([&](const FWowAuctionRow& A, const FWowAuctionRow& B)
    {
        const auto* ItemA = ItemTemplates.Find(A.Item.ItemEntry);
        const auto* ItemB = ItemTemplates.Find(B.Item.ItemEntry);
        for (const auto& Sort : Results.Sort)
        {
            int32 Order = 0;
            switch (Sort.Column)
            {
            case 0: Order = Compare(ItemA ? FMath::Max(1u, ItemA->RequiredLevel) : 0, ItemB ? FMath::Max(1u, ItemB->RequiredLevel) : 0); break;
            case 1: Order = Compare(ItemB ? ItemB->Quality : 0, ItemA ? ItemA->Quality : 0); break;
            case 2: Order = Compare(BuyoutOrBid(A), BuyoutOrBid(B)); if (!Order) Order = Compare(Price(A), Price(B)); break;
            case 3: Order = Compare(B.bSold, A.bSold); if (!Order) Order = Compare(A.ExpiresAt, B.ExpiresAt); break;
            case 4: Order = Compare(BidStatus(B), BidStatus(A)); break;
            case 5: Order = FCString::Stricmp(ItemA ? *ItemA->Name : TEXT(""), ItemB ? *ItemB->Name : TEXT("")); break;
            case 6: Order = Compare(BuyoutOrBid(A), BuyoutOrBid(B)); break;
            case 7: Order = PlayerNameCache.FindRef(A.Owner).Compare(PlayerNameCache.FindRef(B.Owner), ESearchCase::IgnoreCase); break;
            case 8: Order = Compare(Price(A), Price(B)); break;
            case 9: Order = Compare(A.Item.Count, B.Item.Count); break;
            case 10: Order = Compare(A.Buyout, B.Buyout); break;
            default: break;
            }
            if (Order) return Sort.bReversed ? Order > 0 : Order < 0;
        }
        return A.Id < B.Id;
    });
}

void FWowPacketHandler::RefreshAuctionLists(uint32 ItemId, uint64 NameGuid)
{
    if (!Auction.Guid) return;
    for (uint8 Index = 0; Index < uint8(EWowAuctionList::Count); ++Index)
    {
        const auto List = EWowAuctionList(Index);
        if (Auction.List(List).Rows.ContainsByPredicate([=](const auto& Row)
            { return (ItemId && Row.Item.ItemEntry == ItemId) || (NameGuid && (Row.Owner == NameGuid || Row.Bidder == NameGuid)); }))
            NotifyAuctionList(List);
    }
    if (ItemId)
        if (const auto* Item = EntityManager.FindItem(Auction.SellItem); Item && Item->Entry == ItemId)
            OnAuctionEvent.Broadcast(TEXT("NEW_AUCTION_UPDATE"));
}

void FWowPacketHandler::TickAuctionHouse()
{
    if (!Auction.Guid) return;
    const double Now = FPlatformTime::Seconds();
    if (Auction.PendingAction && Now >= Auction.ActionDeadline)
    {
        if (Auction.PendingAction == EWowAuctionAction::Sell && Auction.Sale.Total > 1)
            OnAuctionEvent.Broadcast(TEXT("AUCTION_MULTISELL_FAILURE"));
        Auction.PendingAction.Reset();
        Auction.Sale = {};
    }
    for (uint8 Index = 0; Index < uint8(EWowAuctionList::Count); ++Index)
    {
        const auto List = EWowAuctionList(Index);
        auto& Results = Auction.List(List);
        if (Results.ReplyDeadline && Now >= Results.ReplyDeadline)
        {
            Results.ReplyDeadline = 0;
            OnAuctionListChanged.Broadcast(List);
        }
        if (!Results.bRefresh || !CanQueryAuctions(List)) continue;
        if (List == EWowAuctionList::Browse && Auction.LastBrowse)
        {
            auto Query = *Auction.LastBrowse;
            Query.bGetAll = false;
            QueryAuctions(List, Query);
        }
        else QueryAuctions(List, {});
    }
}

void FWowPacketHandler::SetAuctionSellItem(uint64 Guid)
{
    if (!Auction.Guid || Auction.PendingAction || Auction.SellItem == Guid) return;
    Auction.SellItem = Guid;
    OnAuctionEvent.Broadcast(TEXT("NEW_AUCTION_UPDATE"));
}

void FWowPacketHandler::StartAuctionSale(FWowAuctionSale Sale)
{
    if (!Auction.Guid || !Auction.SellItem || Auction.PendingAction || !OnSendPacket.IsBound() ||
        !Sale.StackSize || !Sale.Total || !Sale.StartBid || Sale.StartBid > MaxPrice || Sale.Buyout > MaxPrice ||
        (Sale.Buyout && Sale.Buyout < Sale.StartBid) ||
        (Sale.Duration != 720 && Sale.Duration != 1440 && Sale.Duration != 2880)) return;
    uint64 Count = 0;
    for (const auto& Source : Sale.Sources) Count += Source.Count;
    if (Count < uint64(Sale.Total) * Sale.StackSize) return;
    Auction.Sale = MoveTemp(Sale);
    Auction.PendingAction = EWowAuctionAction::Sell;
    if (Auction.Sale.Total > 1) OnAuctionMultisell.Broadcast(0, Auction.Sale.Total);
    SendNextAuctionStack();
}

void FWowPacketHandler::SendNextAuctionStack()
{
    auto& Sale = Auction.Sale;
    uint32 Remaining = Sale.StackSize;
    TArray<FWowAuctionSaleStack> Sources;
    for (auto& Source : Sale.Sources)
    {
        if (!Source.Count) continue;
        const uint32 Used = FMath::Min(Source.Count, Remaining);
        Source.Count -= Used;
        Remaining -= Used;
        Sources.Add({Source.Guid, Used});
        if (!Remaining) break;
    }
    // AzerothCore accepts at most 160 distinct source stacks per lot.
    if (Remaining || Sources.Num() > 160)
    {
        Auction.PendingAction.Reset();
        Auction.Sale = {};
        OnAuctionEvent.Broadcast(TEXT("AUCTION_MULTISELL_FAILURE"));
        return;
    }
    TArray<uint8> Data;
    Append(Data, Auction.Guid);
    Append(Data, uint32(Sources.Num()));
    for (const auto& Source : Sources)
    {
        Append(Data, Source.Guid);
        Append(Data, Source.Count);
    }
    Append(Data, Sale.StartBid);
    Append(Data, Sale.Buyout);
    Append(Data, Sale.Duration);
    Auction.ActionDeadline = FPlatformTime::Seconds() + ReplyTimeout;
    OnSendPacket.Execute(WowOpcode::CMSG_AUCTION_SELL_ITEM, Data);
}

void FWowPacketHandler::BidOnAuction(EWowAuctionList List, uint32 Id, uint32 Amount)
{
    if (!Auction.Guid || Auction.PendingAction || !OnSendPacket.IsBound() || List == EWowAuctionList::Owner || !Amount || Amount > MaxPrice) return;
    const auto* Row = Auction.List(List).Rows.FindByPredicate([Id](const auto& Entry) { return Entry.Id == Id; });
    if (!Row) return;
    if (Row->Owner == EntityManager.LocalPlayerGuid)
    {
        OnAuctionResult.Broadcast(EWowAuctionAction::Bid, 10);
        return;
    }
    const uint64 Required = Row->Buyout && Amount >= Row->Buyout ? Row->Buyout : (Row->Bid ? uint64(Row->Bid) + Row->Increment : Row->StartBid);
    if (Amount < Required) return;
    TArray<uint8> Data;
    Append(Data, Auction.Guid);
    Append(Data, Id);
    Append(Data, Amount);
    Auction.PendingAction = EWowAuctionAction::Bid;
    Auction.PendingId = Id;
    Auction.Outbid.Remove(Id);
    Auction.BidList = List;
    Auction.ActionDeadline = FPlatformTime::Seconds() + ReplyTimeout;
    OnSendPacket.Execute(WowOpcode::CMSG_AUCTION_PLACE_BID, Data);
}

void FWowPacketHandler::CancelAuction(uint32 Id)
{
    if (!Auction.Guid || Auction.PendingAction || !OnSendPacket.IsBound() ||
        !Auction.List(EWowAuctionList::Owner).Rows.ContainsByPredicate([Id](const auto& Row) { return Row.Id == Id && !Row.bSold; })) return;
    TArray<uint8> Data;
    Append(Data, Auction.Guid);
    Append(Data, Id);
    Auction.PendingAction = EWowAuctionAction::Cancel;
    Auction.PendingId = Id;
    Auction.ActionDeadline = FPlatformTime::Seconds() + ReplyTimeout;
    OnSendPacket.Execute(WowOpcode::CMSG_AUCTION_REMOVE_ITEM, Data);
}

void FWowPacketHandler::HandleAuctionResult(FPacketReader& R)
{
    if (!Auction.Guid || !Auction.PendingAction || (R.Remaining() != 12 && R.Remaining() != 16)) return;
    const uint32 Id = R.ReadU32();
    const auto Action = EWowAuctionAction(R.ReadU32());
    const uint32 Result = R.ReadU32();
    if (*Auction.PendingAction != Action || (Action != EWowAuctionAction::Sell && Id && Id != Auction.PendingId)) return;
    if (Action == EWowAuctionAction::Sell)
    {
        auto& Sale = Auction.Sale;
        if (!Result)
        {
            ++Sale.Completed;
            if (Sale.Total > 1) OnAuctionMultisell.Broadcast(Sale.Completed, Sale.Total);
            Auction.List(EWowAuctionList::Owner).bRefresh = true;
            if (Sale.Completed < Sale.Total)
            {
                SendNextAuctionStack();
                return;
            }
        }
        else if (Sale.Total > 1) OnAuctionEvent.Broadcast(TEXT("AUCTION_MULTISELL_FAILURE"));
        Auction.Sale = {};
        Auction.PendingAction.Reset();
        if (!Result) SetAuctionSellItem(0);
    }
    else
    {
        Auction.PendingAction.Reset();
        const auto List = Action == EWowAuctionAction::Cancel ? EWowAuctionList::Owner : Auction.BidList;
        Auction.List(List).bRefresh = true;
        if (Action == EWowAuctionAction::Bid) Auction.List(EWowAuctionList::Bidder).bRefresh = true;
    }
    OnAuctionResult.Broadcast(Action, Result);
}

void FWowPacketHandler::HandleAuctionBidderNotification(FPacketReader& R)
{
    if (!Auction.Guid || R.Remaining() != 32) return;
    R.Skip(4);
    const uint32 Id = R.ReadU32();
    R.Skip(8);
    const uint32 Bid = R.ReadU32();
    if (Bid) Auction.Outbid.AddUnique(Id);
    else Auction.Outbid.Remove(Id);
    Auction.List(EWowAuctionList::Bidder).bRefresh = true;
    Auction.List(EWowAuctionList::Browse).bRefresh = Auction.LastBrowse.IsSet();
}

void FWowPacketHandler::HandleAuctionOwnerNotification(FPacketReader& R)
{
    if (!Auction.Guid || R.Remaining() != 32) return;
    Auction.List(EWowAuctionList::Owner).bRefresh = true;
    Auction.List(EWowAuctionList::Browse).bRefresh = Auction.LastBrowse.IsSet();
}

void FWowPacketHandler::HandleAuctionRemovedNotification(FPacketReader& R)
{
    if (!Auction.Guid || R.Remaining() != 12) return;
    Auction.Outbid.Remove(R.ReadU32());
    Auction.List(EWowAuctionList::Bidder).bRefresh = true;
    Auction.List(EWowAuctionList::Browse).bRefresh = Auction.LastBrowse.IsSet();
}
