#include "WowPacketHandler.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowAuctionPacketsTest, "WowUnreal.Network.AuctionPackets",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

namespace
{
template <typename T> void Append(TArray<uint8>& Bytes, T Value)
{
    Bytes.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value));
}

TArray<uint8> Page(uint32 First, uint32 Count, uint32 Total)
{
    TArray<uint8> Bytes;
    Append(Bytes, Count);
    for (uint32 Id = First; Id < First + Count; ++Id)
    {
        Append(Bytes, Id);
        Append(Bytes, uint32(2589));
        for (int32 N = 0; N < 21; ++N) Append(Bytes, uint32(1700 + N));
        Append(Bytes, int32(-30));
        Append(Bytes, uint32(345));
        Append(Bytes, uint32(2));
        Append(Bytes, uint32(MAX_uint32));
        Append(Bytes, uint32(0));
        Append(Bytes, uint64(0xABCDE));
        Append(Bytes, uint32(1234));
        Append(Bytes, uint32(0));
        Append(Bytes, uint32(1399));
        Append(Bytes, uint32(43200000));
        Append(Bytes, uint64(0));
        Append(Bytes, uint32(0));
    }
    Append(Bytes, Total);
    Append(Bytes, uint32(300));
    return Bytes;
}
}

bool FWowAuctionPacketsTest::RunTest(const FString&)
{
    FWowPacketHandler H;
    const uint64 Npc = 0xF130000111222333;
    TArray<TPair<uint32,TArray<uint8>>> Sent;
    H.OnSendPacket.BindLambda([&](uint32 Op, const TArray<uint8>& Data) { Sent.Emplace(Op, Data); });
    TArray<FString> Events;
    H.OnAuctionEvent.AddLambda([&](const TCHAR* Event) { Events.Emplace(Event); });

    TArray<uint8> Hello;
    Append(Hello, Npc);
    Append(Hello, uint32(1));
    Hello.Add(1);
    H.HandlePacket(WowOpcode::MSG_AUCTION_HELLO, Hello);
    TestTrue(TEXT("Unsolicited auction hello cannot open a panel"), Events.IsEmpty());
    H.RequestAuctionHouse(Npc);
    TestTrue(TEXT("Hello uses an uncompressed GUID"), Sent.Num() == 1 &&
        Sent[0].Key == WowOpcode::MSG_AUCTION_HELLO && Sent[0].Value == TArray<uint8>({0x33,0x23,0x22,0x11,1,0,0x30,0xF1}));
    H.HandlePacket(WowOpcode::MSG_AUCTION_HELLO, Hello);
    TestTrue(TEXT("Requested enabled house opens the stock addon"), Events.Contains(TEXT("AUCTION_HOUSE_SHOW")));

    const auto Browse = EWowAuctionList::Browse;
    auto& Results = H.Auction.List(Browse);
    FWowAuctionQuery Query;
    Query.Name = TEXT("Linen");
    Query.MinLevel = 5;
    Query.MaxLevel = 20;
    Query.Class = 7;
    Query.Subclass = 5;
    Query.Quality = 1;
    Query.bUsable = true;
    Results.Sort = {{5, true}, {9, false}};
    H.QueryAuctions(Browse, Query);
    TestTrue(TEXT("Search awaits exactly one response"), !H.CanQueryAuctions(Browse));
    const TArray<uint8> First = {
        0x33,0x23,0x22,0x11,1,0,0x30,0xF1, 0,0,0,0, 'L','i','n','e','n',0,
        5,20, 0xFF,0xFF,0xFF,0xFF, 7,0,0,0, 5,0,0,0, 1,0,0,0, 1,0, 2,5,1,9,0
    };
    TestTrue(TEXT("Search writes filters and sort block in AzerothCore order"),
        Sent.Last().Key == WowOpcode::CMSG_AUCTION_LIST_ITEMS && Sent.Last().Value == First);
    H.HandlePacket(WowOpcode::SMSG_AUCTION_LIST_RESULT, Page(1, 50, 51));
    if (!TestEqual(TEXT("First page exposes 50 of 51 lots"), Results.Rows.Num(), 50)) return false;
    TestEqual(TEXT("Total survives pagination"), Results.Total, 51u);
    TestEqual(TEXT("Seventh enchantment is read"), Results.Rows[0].Item.Enchantments[6].Charges, 1720u);
    TestEqual(TEXT("Signed random property follows enchantments"), Results.Rows[0].Item.RandomPropertyId, -30);
    TestEqual(TEXT("Owner follows item fields"), Results.Rows[0].Owner, uint64(0xABCDE));

    Results.NextQuery = 0;
    Query.Offset = 50;
    H.QueryAuctions(Browse, Query);
    TArray<uint8> Second = First;
    Second[8] = 50;
    TestTrue(TEXT("Next page only changes the offset"), Sent.Last().Value == Second);
    auto Truncated = Page(51, 1, 51);
    Truncated.Pop();
    H.HandlePacket(WowOpcode::SMSG_AUCTION_LIST_RESULT, Truncated);
    TestEqual(TEXT("Truncation preserves the preceding page"), Results.Rows.Num(), 50);
    H.HandlePacket(WowOpcode::SMSG_AUCTION_LIST_RESULT, Page(51, 1, 51));
    if (!TestEqual(TEXT("Second page exposes one of 51 lots"), Results.Rows.Num(), 1)) return false;
    TestEqual(TEXT("Second page begins at the requested offset"), Results.Rows[0].Id, 51u);
    H.BidOnAuction(Browse, 51, 1399);
    TestTrue(TEXT("Buyout sends the selected lot and amount"), Sent.Last().Key == WowOpcode::CMSG_AUCTION_PLACE_BID &&
        Sent.Last().Value == TArray<uint8>({0x33,0x23,0x22,0x11,1,0,0x30,0xF1, 51,0,0,0, 0x77,5,0,0}));
    const int32 BeforeDuplicate = Sent.Num();
    H.BidOnAuction(Browse, 51, 1399);
    TestEqual(TEXT("Duplicate bid held while server result is pending"), Sent.Num(), BeforeDuplicate);
    H.HandlePacket(WowOpcode::SMSG_AUCTION_COMMAND_RESULT, {51,0,0,0, 2,0,0,0, 0,0,0,0, 0,0,0,0});
    TestTrue(TEXT("Buyout reply schedules a fresh page"), Results.bRefresh);
    Results.NextQuery = 0;
    H.TickAuctionHouse();
    TestFalse(TEXT("The buyout also requested a bidder refresh"), H.CanQueryAuctions(EWowAuctionList::Bidder));
    H.HandlePacket(WowOpcode::SMSG_AUCTION_BIDDER_LIST_RESULT, Page(1, 0, 0));
    // Let the next explicit bidder query run after its own list throttle.
    H.Auction.List(EWowAuctionList::Bidder).NextQuery = 0;
    TestTrue(TEXT("The bidder response released that list"), H.CanQueryAuctions(EWowAuctionList::Bidder));
    H.HandlePacket(WowOpcode::SMSG_AUCTION_LIST_RESULT, Page(1, 0, 50));
    TestTrue(TEXT("A now-empty second page retains the updated total"), Results.Rows.IsEmpty() && Results.Total == 50);
    Results.NextQuery = 0;
    H.QueryAuctions(Browse, {});
    H.HandlePacket(WowOpcode::SMSG_AUCTION_LIST_RESULT, Page(1, 0, 0));
    TestTrue(TEXT("No search matches is a successful empty response"), Results.Rows.IsEmpty() && Results.Total == 0 && !Results.ReplyDeadline);

    const uint64 Item = 0x400000000000000A;
    H.SetAuctionSellItem(Item);
    FWowAuctionSale Sale;
    Sale.Sources = {{Item, 3}};
    Sale.StartBid = 500;
    Sale.Buyout = 1000;
    Sale.Duration = 720;
    Sale.StackSize = 2;
    Sale.Total = 1;
    H.StartAuctionSale(MoveTemp(Sale));
    TestTrue(TEXT("Sale specifies source GUID, count, prices, and duration in minutes"), Sent.Last().Key == WowOpcode::CMSG_AUCTION_SELL_ITEM &&
        Sent.Last().Value == TArray<uint8>({0x33,0x23,0x22,0x11,1,0,0x30,0xF1, 1,0,0,0,
            10,0,0,0,0,0,0,0x40, 2,0,0,0, 0xF4,1,0,0, 0xE8,3,0,0, 0xD0,2,0,0}));
    H.HandlePacket(WowOpcode::SMSG_AUCTION_COMMAND_RESULT, {52,0,0,0, 0,0,0,0, 0,0,0,0});
    TestTrue(TEXT("Only the successful server reply clears the sell slot"), H.Auction.SellItem == 0);

    TArray<uint32> Published;
    H.OnAuctionMultisell.AddLambda([&](uint32 Completed, uint32) { Published.Add(Completed); });
    H.SetAuctionSellItem(Item);
    FWowAuctionSale Batch;
    Batch.Sources = {{Item, 3}, {Item + 1, 1}};
    Batch.StartBid = 500;
    Batch.Duration = 1440;
    Batch.StackSize = Batch.Total = 2;
    H.StartAuctionSale(MoveTemp(Batch));
    TestTrue(TEXT("First lot takes its stack from a single source"), Sent.Last().Value.Num() == 36 &&
        Sent.Last().Value[8] == 1 && Sent.Last().Value[20] == 2);
    H.HandlePacket(WowOpcode::SMSG_AUCTION_COMMAND_RESULT, {53,0,0,0, 0,0,0,0, 0,0,0,0});
    TestTrue(TEXT("Acknowledged first lot followed by two remaining source items"),
        Sent.Last().Key == WowOpcode::CMSG_AUCTION_SELL_ITEM && Sent.Last().Value.Num() == 48 &&
        Sent.Last().Value[8] == 2 && Sent.Last().Value[20] == 1 && Sent.Last().Value[32] == 1);
    H.HandlePacket(WowOpcode::SMSG_AUCTION_COMMAND_RESULT, {54,0,0,0, 0,0,0,0, 0,0,0,0});
    TestTrue(TEXT("All lots advance the stock multisell dialog"), Published == TArray<uint32>({0, 1, 2}) && !H.Auction.PendingAction);

    // HandleAuctionListOwnerItems and HandleAuctionListBidderItems both consume
    // GUID + offset even though the realm ignores the offset in these lists.
    FWowAuctionQuery PageQuery;
    PageQuery.Offset = 50;
    const TArray<uint8> Prefix = {0x33,0x23,0x22,0x11,1,0,0x30,0xF1,50,0,0,0};
    const int32 BeforeOwner = Sent.Num();
    H.QueryAuctions(EWowAuctionList::Owner, PageQuery);
    TestTrue(TEXT("Owner query and separate pending-sales request"),
        Sent.Num() == BeforeOwner + 2 && Sent[BeforeOwner].Key == 0x0259 && Sent[BeforeOwner].Value == Prefix &&
        Sent.Last().Key == WowOpcode::CMSG_AUCTION_LIST_PENDING_SALES && Sent.Last().Value == Sent[0].Value);
    H.Auction.Outbid = {0x01234567u, 42u};
    auto BidderBody = Prefix;
    BidderBody.Append({2,0,0,0, 0x67,0x45,0x23,0x01, 42,0,0,0});
    H.QueryAuctions(EWowAuctionList::Bidder, PageQuery);
    TestTrue(TEXT("Bidder query appends the number and IDs of outbid auctions"),
        Sent.Last().Key == 0x0264 && Sent.Last().Value == BidderBody);

    H.CloseAuctionHouse();
    H.HandlePacket(WowOpcode::SMSG_AUCTION_LIST_RESULT, Page(1, 1, 1));
    TestTrue(TEXT("Late list result does not reopen a closed auction"), !H.Auction.Guid && H.Auction.List(Browse).Rows.IsEmpty());
    return true;
}
#endif
