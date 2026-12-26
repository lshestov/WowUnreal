#include "WowPacketHandler.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowGuildBankSlotMoveTest, "WowUnreal.Network.GuildBankSlotMove",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

namespace
{
constexpr uint64 SlotMoveVault = 0xF110000101000011;
constexpr uint32 SlotMoveCloth = 2589;
constexpr uint32 SlotMoveOre = 2770;

template <typename T> void AppendSlotMoveValue(TArray<uint8>& Data, T Value)
{
    Data.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value));
}

struct FSlotMoveTestRow
{
    uint8 Slot;
    uint32 Item = 0;
    uint32 Count = 0;
    uint32 Flags = 0;
};

TArray<uint8> SlotMoveTabList(uint8 Tab, bool bFull, uint32 Remaining, std::initializer_list<FSlotMoveTestRow> Rows)
{
    TArray<uint8> Data;
    AppendSlotMoveValue(Data, uint64(0)); // Bank balance.
    Data.Add(Tab);
    AppendSlotMoveValue(Data, Remaining);
    Data.Add(bFull);
    if (bFull && Tab == 0) Data.Append({2, 'A',0, 'a',0, 'B',0, 'b',0});
    Data.Add(uint8(Rows.size()));
    for (const auto& Row : Rows)
    {
        Data.Add(Row.Slot);
        AppendSlotMoveValue(Data, Row.Item);
        if (!Row.Item) continue;
        AppendSlotMoveValue(Data, Row.Flags);
        AppendSlotMoveValue(Data, uint32(0)); // Random property.
        AppendSlotMoveValue(Data, Row.Count);
        Data.AddZeroed(6); // Enchantment, charges and socket count.
    }
    return Data;
}
}

bool FWowGuildBankSlotMoveTest::RunTest(const FString&)
{
    using EMove = FWowPacketHandler::EGuildBankWithdrawal;
    using EFailure = FWowPacketHandler::EGuildBankWithdrawalFailure;
    FWowPacketHandler Handler;
    TArray<TPair<uint32, TArray<uint8>>> Sent;
    Handler.OnSendPacket.BindLambda([&](uint32 Op, const TArray<uint8>& Body) { Sent.Emplace(Op, Body); });
    constexpr uint64 PlayerGuid = 77;
    Handler.EntityManager.LocalPlayerGuid = PlayerGuid;
    auto& Player = Handler.EntityManager.PromoteToTyped(PlayerGuid, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Player.SetField(PlayerField::GUILD_ID, 42);
    Player.SetField(PlayerField::GUILD_RANK, 3);
    Handler.ItemTemplates.FindOrAdd(SlotMoveCloth).MaxStack = 20;

    TArray<uint8> Permissions;
    AppendSlotMoveValue(Permissions, uint32(3)); // Rank.
    Permissions.AddZeroed(8); // Guild rights and money allowance.
    Permissions.Add(2);
    AppendSlotMoveValue(Permissions, uint32(3)); // View and put on each tab.
    AppendSlotMoveValue(Permissions, uint32(2));
    AppendSlotMoveValue(Permissions, uint32(3));
    AppendSlotMoveValue(Permissions, uint32(3));
    Permissions.AddZeroed(32);
    if (!TestTrue(TEXT("A local member activates the vault"), Handler.ActivateGuildBank(SlotMoveVault))) return false;
    Handler.HandlePacket(WowOpcode::MSG_GUILD_PERMISSIONS, Permissions);

    const auto List = [&](uint8 Tab, bool bFull, uint32 Remaining, std::initializer_list<FSlotMoveTestRow> Rows)
    {
        Handler.HandlePacket(WowOpcode::SMSG_GUILD_BANK_LIST, SlotMoveTabList(Tab, bFull, Remaining, Rows));
    };
    const auto Locked = [&](uint8 FromTab, uint8 FromSlot, uint8 ToTab, uint8 ToSlot)
    {
        return Handler.IsGuildBankItemLocked(FromTab, FromSlot) && Handler.IsGuildBankItemLocked(ToTab, ToSlot);
    };
    List(0, true, 0, {{4, SlotMoveCloth, 7}, {6, SlotMoveCloth, 18}});
    const auto ClothAt = [&](uint8 Tab, uint8 Slot, uint32 Count)
    {
        const auto* Item = Handler.GuildBankItems[Tab].Find(Slot);
        return Item && Item->ItemId == SlotMoveCloth && Item->Count == Count;
    };
    if (!TestTrue(TEXT("Activation populates tab zero"), ClothAt(0, 4, 7))) return false;
    TestTrue(TEXT("A destination in a tab still loading cannot be treated as empty"), Handler.QueryGuildBankTab(1) &&
        Handler.MoveGuildBankItem(0, 4, 1, 9, 0, 0.0) == EMove::Ignored);
    List(1, true, 3, {{10, SlotMoveOre, 5}});
    Sent.Reset();

    Handler.GuildBankMemberAccess.TabRights[0] = 1;
    TestTrue(TEXT("The stock client requires put permission on the target tab"),
        Handler.MoveGuildBankItem(0, 4, 0, 5, 3, 0.0) == EMove::Denied && Sent.IsEmpty());
    Handler.GuildBankMemberAccess.TabRights[0] = 3;
    TestTrue(TEXT("Cross-tab transfers require a source allowance"),
        Handler.MoveGuildBankItem(0, 4, 1, 9, 0, 0.0) == EMove::LimitReached && Sent.IsEmpty());

    const uint32 SourceRevision = Handler.GuildBankSlotRevision[0][4];
    const uint32 NeighborRevision = Handler.GuildBankSlotRevision[0][6];
    TestTrue(TEXT("A partial move within the tab works with no remaining withdrawals"),
        Handler.MoveGuildBankItem(0, 4, 0, 5, 3, 1.0) == EMove::Sent && Locked(0, 4, 0, 5));
    TestTrue(TEXT("The 12340 request writes destination first, followed by source and split size"),
        Sent.Num() == 1 && Sent.Last().Key == WowOpcode::CMSG_GUILD_BANK_SWAP_ITEMS &&
        Sent.Last().Value == TArray<uint8>({0x11,0,0,1,1,0,0x10,0xF1, 1, 0,5,0,0,0,0, 0,4,0x1D,0x0A,0,0, 0, 3,0,0,0}));
    TestTrue(TEXT("A pending tab transfer blocks another item write and leaves both slots server-owned"),
        Handler.WithdrawGuildBankItem(0, 6, 1.1) == EMove::Ignored &&
        Handler.MoveGuildBankItem(0, 4, 0, 5, 3, 1.1) == EMove::Ignored &&
        ClothAt(0, 4, 7) && !Handler.GuildBankItems[0].Contains(5));
    List(0, false, 0, {{4, SlotMoveCloth, 4}});
    TestTrue(TEXT("Only the original source changing is insufficient to release either lock"), Locked(0, 4, 0, 5));
    List(0, false, 0, {{5, SlotMoveCloth, 3}});
    TestTrue(TEXT("Both exact endpoints settle the move and only their revisions change"),
        !Handler.IsGuildBankItemLocked(0, 4) && !Handler.IsGuildBankItemLocked(0, 5) && ClothAt(0, 5, 3) &&
        Handler.GuildBankSlotRevision[0][4] != SourceRevision && Handler.GuildBankSlotRevision[0][6] == NeighborRevision);

    TestTrue(TEXT("Merging caps the count at the selected target stack's headroom"),
        Handler.MoveGuildBankItem(0, 4, 0, 6, 0, 2.0) == EMove::Sent && Sent.Last().Value[22] == 2);
    List(0, false, 0, {{4, SlotMoveCloth, 2}, {6, SlotMoveCloth, 20}});
    TestTrue(TEXT("A full same-item target rejects a second merge"),
        Handler.MoveGuildBankItem(0, 4, 0, 6, 0, 2.1) == EMove::InvalidDestination && !Handler.IsGuildBankItemLocked(0, 4));

    List(0, false, 2, {});
    Handler.GuildBankMemberAccess.TabRights[1] = 1;
    TestTrue(TEXT("A read-only destination cannot accept a cross-tab move"),
        Handler.MoveGuildBankItem(0, 5, 1, 9, 0, 3.0) == EMove::Denied);
    Handler.GuildBankMemberAccess.TabRights[1] = 3;
    Handler.GuildBankMemberAccess.TabRights[0] = 1;
    TestTrue(TEXT("The source needs no deposit permission when the cross-tab target is empty"),
        Handler.MoveGuildBankItem(0, 5, 1, 9, 0, 3.0) == EMove::Sent && Sent.Last().Value[22] == 3);
    List(1, false, 3, {{9, SlotMoveCloth, 3}});
    TestTrue(TEXT("When the destination tab arrives first both slots remain locked"), Locked(0, 5, 1, 9));
    List(0, false, 1, {{5}});
    TestTrue(TEXT("The move spends one withdrawal on its source tab"), ClothAt(1, 9, 3) &&
        !Handler.GuildBankItems[0].Contains(5) && Handler.GuildBankRemainingWithdraw[0] == 1 &&
        Handler.GuildBankRemainingWithdraw[1] == 3 && !Handler.IsGuildBankItemLocked(0, 5));

    TestTrue(TEXT("An exchange additionally needs deposit permission on its source"),
        Handler.MoveGuildBankItem(0, 4, 1, 10, 0, 4.0) == EMove::Denied);
    Handler.GuildBankMemberAccess.TabRights[0] = 3;
    TestTrue(TEXT("Partial selection cannot exchange a different stack"),
        Handler.MoveGuildBankItem(0, 4, 1, 10, 1, 4.0) == EMove::InvalidDestination);
    TestTrue(TEXT("An exchange sends the occupied slot's entry before the source entry"),
        Handler.MoveGuildBankItem(0, 4, 1, 10, 0, 4.0) == EMove::Sent && Sent.Last().Value ==
        TArray<uint8>({0x11,0,0,1,1,0,0x10,0xF1, 1, 1,10,0xD2,0x0A,0,0, 0,4,0x1D,0x0A,0,0, 0, 2,0,0,0}));
    List(0, false, 0, {{4, SlotMoveOre, 5}});
    TestTrue(TEXT("An exchange also waits for the destination when the source arrives first"), Locked(0, 4, 1, 10));
    List(1, false, 2, {{10, SlotMoveCloth, 2}});
    TestTrue(TEXT("The exchange settles with both permissions counters updated"), ClothAt(1, 10, 2) &&
        Handler.GuildBankRemainingWithdraw[1] == 2 && !Handler.IsGuildBankItemLocked(1, 10));

    const uint32 BeforeNoChange = Handler.GuildBankSlotRevision[0][4];
    List(0, false, 2, {{4, SlotMoveOre, 5}});
    TestEqual(TEXT("Equivalent slot deltas preserve the held selection"), Handler.GuildBankSlotRevision[0][4], BeforeNoChange);
    List(0, false, 2, {{4, SlotMoveOre, 5, 0x10}});
    List(0, false, 2, {{4, SlotMoveOre, 5}});
    TestEqual(TEXT("A visible instance change and restoration invalidates a held selection"),
        Handler.GuildBankSlotRevision[0][4], BeforeNoChange + 2);

    TestTrue(TEXT("Send a move that the realm will refuse silently"), Handler.MoveGuildBankItem(0, 4, 1, 11, 0, 5.0) == EMove::Sent);
    const int32 SentAfterMove = Sent.Num();
    TestTrue(TEXT("Read both unresolved tabs without repeating the write"), Handler.PollGuildBankWithdrawalFailure(7.0) == EFailure::None &&
        Sent.Num() == SentAfterMove + 2 && Sent[SentAfterMove].Key == WowOpcode::CMSG_GUILD_BANK_QUERY_TAB &&
        Sent.Last().Key == WowOpcode::CMSG_GUILD_BANK_QUERY_TAB && Sent[SentAfterMove].Value[8] == 0 && Sent.Last().Value[8] == 1);
    List(0, true, 2, {{4, SlotMoveOre, 5}, {6, SlotMoveCloth, 20}});
    TestTrue(TEXT("Keep both locks until the other readback arrives"), Locked(0, 4, 1, 11));
    List(1, true, 2, {{9, SlotMoveCloth, 3}, {10, SlotMoveCloth, 2}});
    TestTrue(TEXT("An unchanged pair of authoritative snapshots reports one unconfirmed result and permits a retry"),
        Handler.PollGuildBankWithdrawalFailure(7.1) == EFailure::Unconfirmed &&
        Handler.PollGuildBankWithdrawalFailure(7.2) == EFailure::None && !Handler.IsGuildBankItemLocked(0, 4) &&
        Handler.MoveGuildBankItem(0, 4, 1, 11, 0, 7.3) == EMove::Sent);
    List(0, false, 1, {{4}});
    const int32 SentBeforeSecondReadback = Sent.Num();
    TestTrue(TEXT("Read back only the missing destination delta"), Handler.PollGuildBankWithdrawalFailure(9.4) == EFailure::None &&
        Sent.Num() == SentBeforeSecondReadback + 1 && Sent.Last().Value[8] == 1);
    List(1, true, 2, {{9, SlotMoveCloth, 3}, {10, SlotMoveCloth, 2}, {11, SlotMoveOre, 5}});
    TestTrue(TEXT("An exact full readback can settle the missing side"), !Handler.IsGuildBankItemLocked(1, 11) &&
        Handler.PollGuildBankWithdrawalFailure(9.5) == EFailure::None);
    return true;
}
#endif
