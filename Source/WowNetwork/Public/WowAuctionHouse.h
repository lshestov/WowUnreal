#pragma once

#include "WowEntity.h"

enum class EWowAuctionList : uint8 { Browse, Bidder, Owner, Count };
enum class EWowAuctionAction : uint32 { Sell, Cancel, Bid };

struct FWowAuctionRow
{
    uint32 Id = 0;
    FWowMailAttachment Item;
    uint64 Owner = 0, Bidder = 0;
    uint32 StartBid = 0, Increment = 0, Buyout = 0, Bid = 0;
    double ExpiresAt = 0;
    bool bSold = false;
};

struct FWowAuctionSort
{
    uint8 Column = 0;
    bool bReversed = false;
};

struct FWowAuctionQuery
{
    FString Name;
    uint32 Offset = 0, InventoryType = MAX_uint32, Class = MAX_uint32;
    uint32 Subclass = MAX_uint32, Quality = MAX_uint32;
    uint8 MinLevel = 0, MaxLevel = 0;
    bool bUsable = false, bGetAll = false;
};

struct FWowAuctionResults
{
    TArray<FWowAuctionRow> Rows;
    TArray<FWowAuctionSort> Sort;
    uint32 Total = 0, SelectedId = 0;
    double ReplyDeadline = 0, NextQuery = 0;
    bool bRefresh = false;
};

struct FWowAuctionSaleStack
{
    uint64 Guid = 0;
    uint32 Count = 0;
};

struct FWowAuctionSale
{
    TArray<FWowAuctionSaleStack> Sources;
    uint32 StartBid = 0, Buyout = 0, Duration = 0;
    uint32 StackSize = 0, Total = 0, Completed = 0;
};

struct FWowAuctionHouse
{
    uint64 Guid = 0, RequestedGuid = 0, SellItem = 0;
    uint32 Id = 0;
    double NextGetAll = 0;
    FWowAuctionResults Lists[uint8(EWowAuctionList::Count)];
    TOptional<FWowAuctionQuery> LastBrowse;
    TArray<uint32> Outbid;
    TSet<uint32> RequestedItems;
    TSet<uint64> RequestedNames;
    TArray<FWowAuctionRow> PendingSales;
    FWowAuctionSale Sale;
    TOptional<EWowAuctionAction> PendingAction;
    EWowAuctionList BidList = EWowAuctionList::Browse;
    uint32 PendingId = 0;
    double ActionDeadline = 0;
    bool bClearBrowse = false;
    bool bAuctionsTabShowing = false;

    FWowAuctionResults& List(EWowAuctionList Type) { return Lists[uint8(Type)]; }
    const FWowAuctionResults& List(EWowAuctionList Type) const { return Lists[uint8(Type)]; }
};
