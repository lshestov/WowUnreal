#include "WowPacketHandler.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowGuildVaultTest, "WowUnreal.Network.GuildVault",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

namespace
{
template <typename T> void AppendGuildBankValue(TArray<uint8>& Bytes, T Value)
{
    Bytes.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value));
}

TArray<uint8> VaultPermissions(uint32 FirstRights, uint32 SecondRights, uint32 Rank = 3)
{
    TArray<uint8> Data;
    AppendGuildBankValue(Data, Rank);
    AppendGuildBankValue(Data, uint32(0));
    AppendGuildBankValue(Data, uint32(10000));
    Data.Add(2);
    AppendGuildBankValue(Data, FirstRights);
    AppendGuildBankValue(Data, uint32(FirstRights ? 4 : 0));
    AppendGuildBankValue(Data, SecondRights);
    AppendGuildBankValue(Data, uint32(SecondRights ? 2 : 0));
    Data.AddZeroed(32);
    return Data;
}

TArray<uint8> VaultList(uint8 Tab, bool bFull, uint8 Rows, uint32 Remaining = 3)
{
    TArray<uint8> Data;
    AppendGuildBankValue(Data, uint64(0x100000154));
    Data.Add(Tab);
    AppendGuildBankValue(Data, Remaining);
    Data.Add(bFull ? 1 : 0);
    if (Tab == 0 && bFull)
        Data.Append({2, 'C','l','o','t','h',0, 'c','l','o','t','h',0, 'G','e','m','s',0, 'g','e','m','s',0});
    Data.Add(Rows);
    return Data;
}

TArray<uint8> GuildWireEvent(uint8 Event, std::initializer_list<const char*> Params)
{
    TArray<uint8> Data{Event, uint8(Params.size())};
    for (const char* Param : Params)
    {
        Data.Append(reinterpret_cast<const uint8*>(Param), FCStringAnsi::Strlen(Param) + 1);
    }
    return Data;
}

void AppendVaultItem(TArray<uint8>& Data, uint8 Slot, uint32 Item, uint32 Count)
{
    Data.Add(Slot);
    AppendGuildBankValue(Data, Item);
    if (!Item) return;
    AppendGuildBankValue(Data, uint32(0x10)); // Flags.
    AppendGuildBankValue(Data, int32(-7)); // Random property.
    AppendGuildBankValue(Data, uint32(81)); // Conditional suffix seed.
    AppendGuildBankValue(Data, Count);
    AppendGuildBankValue(Data, uint32(6)); // Permanent enchantment.
    Data.Append({3, 1, 2}); // Spell charges, one socket, socket index.
    AppendGuildBankValue(Data, uint32(4));
}

void AppendVaultLogRow(TArray<uint8>& Data, uint8 Type, uint64 Player, uint32 ItemOrMoney, uint32 Age,
    uint32 Count = 0, uint8 Destination = 0)
{
    Data.Add(Type);
    AppendGuildBankValue(Data, Player);
    AppendGuildBankValue(Data, ItemOrMoney);
    if (Type == 1 || Type == 2 || Type == 3 || Type == 7) AppendGuildBankValue(Data, Count);
    if (Type == 3 || Type == 7) Data.Add(Destination);
    AppendGuildBankValue(Data, Age);
}
}

bool FWowGuildVaultTest::RunTest(const FString&)
{
    FWowPacketHandler Handler;
    constexpr uint64 Vault = 0xF110000101000011;
    constexpr uint8 PlayerGuid = 77;
    TArray<TPair<uint32,TArray<uint8>>> Sent;
    Handler.OnSendPacket.BindLambda([&](uint32 Op, const TArray<uint8>& Data) { Sent.Emplace(Op, Data); });

    Handler.EntityManager.LocalPlayerGuid = PlayerGuid;
    Handler.PlayerNameCache.Add(PlayerGuid, TEXT("Member"));
    auto& Player = Handler.EntityManager.PromoteToTyped(PlayerGuid, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Player.SetField(PlayerField::GUILD_ID, 42);
    Player.SetField(PlayerField::GUILD_RANK, 3);

    auto Initial = VaultList(0, true, 2);
    AppendVaultItem(Initial, 0, 2589, 12);
    AppendVaultItem(Initial, 97, 2592, 20);
    Handler.HandlePacket(WowOpcode::SMSG_GUILD_BANK_LIST, Initial);
    TestFalse(TEXT("Unsolicited metadata cannot open the vault"), Handler.GuildBankOpen);

    Handler.RequestGuildPermissions(); // A normal guild window refresh is already pending.
    TestTrue(TEXT("Valid activation tracks the object"), Handler.ActivateGuildBank(Vault) && Handler.GuildBankGuid == Vault);
    TestTrue(TEXT("Activation first asks for fresh permissions"),
        Sent.Num() == 2 && Sent.Last().Key == WowOpcode::MSG_GUILD_PERMISSIONS && Sent.Last().Value.IsEmpty());
    Handler.HandlePacket(WowOpcode::MSG_GUILD_PERMISSIONS, VaultPermissions(1, 0));
    TestEqual(TEXT("An older permissions reply cannot start activation"), Sent.Num(), 2);
    Handler.HandlePacket(WowOpcode::SMSG_GUILD_BANK_LIST, Initial);
    TestFalse(TEXT("A late full list cannot cross the permissions fence"), Handler.GuildBankOpen);
    Handler.HandlePacket(WowOpcode::MSG_GUILD_PERMISSIONS, VaultPermissions(1, 0));
    TestTrue(TEXT("Activation sends the fixed GUID and full-update byte"),
        Sent.Num() == 3 && Sent.Last().Key == WowOpcode::CMSG_GUILD_BANKER_ACTIVATE
        && Sent.Last().Value == TArray<uint8>({0x11,0,0,1,1,0,0x10,0xF1,1}));

    auto Truncated = Initial;
    Truncated.Pop();
    Handler.HandlePacket(WowOpcode::SMSG_GUILD_BANK_LIST, Truncated);
    TestTrue(TEXT("Malformed activation is atomic"), !Handler.GuildBankOpen && Handler.GuildBankTabNames.IsEmpty());
    Handler.HandlePacket(WowOpcode::SMSG_GUILD_BANK_LIST, Initial);
    if (!TestTrue(TEXT("Valid activation publishes two tab names and icons"),
        Handler.GuildBankOpen && Handler.GuildBankTabNames.Num() == 2
        && Handler.GuildBankTabNames[0].Name == TEXT("Cloth") && Handler.GuildBankTabNames[1].Icon == TEXT("gems"))) return false;
    TestEqual(TEXT("Balance uses all 64 bits"), Handler.GuildBankMoney, uint64(0x100000154));
    const auto* Item = Handler.GuildBankItems[0].Find(97);
    TestTrue(TEXT("Last slot retains stack, suffix, permanent enchantment, charges and socket index"),
        Item && Item->ItemId == 2592 && Item->Count == 20 && Item->RandomPropertyId == -7 && Item->RandomPropertySeed == 81
        && Item->Enchantment == 6 && Item->Charges == 3 && Item->SocketEnchants[0] == 0
        && Item->SocketEnchants[1] == 0 && Item->SocketEnchants[2] == 4);
    TestEqual(TEXT("The bank reports the member's finite remaining withdrawals"), Handler.GuildBankRemainingWithdraw[0], 3u);
    const uint32 RevisionBeforeBankEvents = Handler.GuildRevision;
    Handler.HandlePacket(WowOpcode::SMSG_GUILD_EVENT, GuildWireEvent(17, {"FEDCBA9876543210"}));
    TestEqual(TEXT("The server's hexadecimal balance event updates an open bank"), Handler.GuildBankMoney, uint64(0xFEDCBA9876543210));
    Handler.HandlePacket(WowOpcode::SMSG_GUILD_EVENT, GuildWireEvent(17, {"0123456789ABCDEG"}));
    TestEqual(TEXT("Invalid balance text leaves the displayed value intact"), Handler.GuildBankMoney, uint64(0xFEDCBA9876543210));
    Handler.HandlePacket(WowOpcode::SMSG_GUILD_EVENT, GuildWireEvent(16, {"0", "Materials", "new_icon"}));
    Handler.HandlePacket(WowOpcode::SMSG_GUILD_EVENT, GuildWireEvent(16, {"6", "Invalid", "invalid"}));
    TestTrue(TEXT("A tab rename updates the cached name and icon without querying or switching tabs"),
        Handler.GuildBankTabNames[0].Name == TEXT("Materials") && Handler.GuildBankTabNames[0].Icon == TEXT("new_icon"));
    TestEqual(TEXT("Bank events leave the guild roster revision alone"), Handler.GuildRevision, RevisionBeforeBankEvents);
    TestFalse(TEXT("A hidden tab cannot send a query"), Handler.QueryGuildBankTab(1));
    TestFalse(TEXT("A hidden tab cannot send a log query"), Handler.RequestGuildBankLog(1));
    TestTrue(TEXT("The money log uses wire tab six"), Handler.RequestGuildBankLog(6)
        && Sent.Last().Key == WowOpcode::MSG_GUILD_BANK_LOG_QUERY && Sent.Last().Value == TArray<uint8>({6}));
    TArray<uint8> CopperLog{6, 3};
    AppendVaultLogRow(CopperLog, 4, PlayerGuid, 123, 3800);
    AppendVaultLogRow(CopperLog, 5, PlayerGuid, 0x80000000u, 42);
    AppendVaultLogRow(CopperLog, 6, PlayerGuid, 31, 10);
    auto TruncatedLog = CopperLog;
    TruncatedLog.Pop();
    Handler.HandlePacket(WowOpcode::MSG_GUILD_BANK_LOG_QUERY, TruncatedLog);
    TestTrue(TEXT("A truncated log does not publish rows"), Handler.GuildBankTransactions[6].IsEmpty());
    TestTrue(TEXT("A truncated response permits a fresh request"), Handler.RequestGuildBankLog(6));
    Handler.HandlePacket(WowOpcode::MSG_GUILD_BANK_LOG_QUERY, CopperLog);
    const auto& MoneyRows = Handler.GuildBankTransactions[6];
    TestTrue(TEXT("Deposit, withdrawal and repair retain copper and wire order"),
        MoneyRows.Num() == 3 && MoneyRows[0].Type == 4 && MoneyRows[0].ItemOrMoney == 123 && MoneyRows[0].Seconds == 3800
        && MoneyRows[1].Type == 5 && MoneyRows[1].ItemOrMoney == 0x80000000u && MoneyRows[2].Type == 6);

    TArray<uint8> ItemLog{0, 3};
    AppendVaultLogRow(ItemLog, 1, PlayerGuid, 2589, 300, 20);
    AppendVaultLogRow(ItemLog, 2, PlayerGuid, 2589, 200, 8);
    AppendVaultLogRow(ItemLog, 3, PlayerGuid, 2592, 100, 7, 1);
    Handler.HandlePacket(WowOpcode::MSG_GUILD_BANK_LOG_QUERY, ItemLog);
    const auto& ItemRows = Handler.GuildBankTransactions[0];
    TestTrue(TEXT("An unsolicited item log does not cache rows"), ItemRows.IsEmpty());
    TestTrue(TEXT("A visible tab sends its zero-based log index"), Handler.RequestGuildBankLog(0)
        && Sent.Last().Key == WowOpcode::MSG_GUILD_BANK_LOG_QUERY && Sent.Last().Value == TArray<uint8>({0}));
    TestFalse(TEXT("Duplicate item requests wait for the pending reply"), Handler.RequestGuildBankLog(0));
    auto WrongTabLog = ItemLog;
    WrongTabLog[0] = 1;
    Handler.HandlePacket(WowOpcode::MSG_GUILD_BANK_LOG_QUERY, WrongTabLog);
    TestTrue(TEXT("The hidden destination retains no item rows"), Handler.GuildBankTransactions[1].IsEmpty());
    Handler.HandlePacket(WowOpcode::MSG_GUILD_BANK_LOG_QUERY, ItemLog);
    TestTrue(TEXT("Item log decodes deposit, withdrawal and a transfer out to another tab"),
        ItemRows.Num() == 3 && ItemRows[0].Type == 1 && ItemRows[0].Count == 20
        && ItemRows[1].Type == 2 && ItemRows[1].Count == 8
        && ItemRows[2].Type == 3 && ItemRows[2].ItemOrMoney == 2592 && ItemRows[2].Count == 7 && ItemRows[2].Destination == 1);
    TestTrue(TEXT("An item log can be refreshed"), Handler.RequestGuildBankLog(0));
    auto MalformedItemLog = ItemLog;
    MalformedItemLog.Add(0);
    Handler.HandlePacket(WowOpcode::MSG_GUILD_BANK_LOG_QUERY, MalformedItemLog);
    TestEqual(TEXT("Trailing data preserves the last complete snapshot"), ItemRows.Num(), 3);

    Handler.HandlePacket(WowOpcode::SMSG_GUILD_BANK_LIST, VaultList(1, true, 0));
    TestFalse(TEXT("A full reply for an unrequested tab has no effect"), Handler.GuildBankTabLoaded[1]);

    auto Partial = VaultList(0, false, 2, 2);
    AppendVaultItem(Partial, 0, 0, 0);
    AppendVaultItem(Partial, 34, 4306, 8);
    Handler.HandlePacket(WowOpcode::SMSG_GUILD_BANK_LIST, Partial);
    TestTrue(TEXT("Partial updates remove explicit empty rows and keep untouched slots"),
        !Handler.GuildBankItems[0].Contains(0) && Handler.GuildBankItems[0].Contains(34)
        && Handler.GuildBankItems[0].Contains(97) && Handler.GuildBankRemainingWithdraw[0] == 2);

    // AzerothCore logs cross-tab moves under the source, with no row for moves within a tab.
    auto SameTabMove = VaultList(0, false, 2, 2);
    AppendVaultItem(SameTabMove, 34, 0, 0);
    AppendVaultItem(SameTabMove, 35, 4306, 8);
    Handler.HandlePacket(WowOpcode::SMSG_GUILD_BANK_LIST, SameTabMove);
    TestTrue(TEXT("A same-tab move updates item slots"), !Handler.GuildBankItems[0].Contains(34)
        && Handler.GuildBankItems[0].Contains(35));
    TestTrue(TEXT("The same-tab move permits another item log refresh"), Handler.RequestGuildBankLog(0));
    Handler.HandlePacket(WowOpcode::MSG_GUILD_BANK_LOG_QUERY, ItemLog);
    TestEqual(TEXT("The unchanged server log is replaced without duplicate or synthesized rows"), ItemRows.Num(), 3);

    TestTrue(TEXT("A viewable tab can request a new snapshot"), Handler.QueryGuildBankTab(0));
    TestTrue(TEXT("Tab query sends the fixed GUID, zero-based tab and full-update byte"),
        Sent.Last().Key == WowOpcode::CMSG_GUILD_BANK_QUERY_TAB
        && Sent.Last().Value == TArray<uint8>({0x11,0,0,1,1,0,0x10,0xF1,0,1}));
    TestFalse(TEXT("The same tab holds one pending request"), Handler.QueryGuildBankTab(0));
    Handler.HandlePacket(WowOpcode::SMSG_GUILD_BANK_LIST, VaultList(0, true, 0));
    TestTrue(TEXT("An empty full reply replaces the old contents"), Handler.GuildBankTabLoaded[0] && Handler.GuildBankItems[0].IsEmpty());

    Handler.QueryGuildBankTab(0);
    Handler.RequestGuildBankLog(6);
    Handler.CloseGuildBank();
    Handler.HandlePacket(WowOpcode::MSG_GUILD_BANK_LOG_QUERY, CopperLog);
    TestTrue(TEXT("Closing clears all log rows and rejects a late response"), Handler.GuildBankTransactions[6].IsEmpty());
    Handler.HandlePacket(WowOpcode::SMSG_GUILD_BANK_LIST, Initial);
    Handler.HandlePacket(WowOpcode::SMSG_GUILD_EVENT, GuildWireEvent(17, {"1111111111111111"}));
    Handler.HandlePacket(WowOpcode::SMSG_GUILD_EVENT, GuildWireEvent(16, {"0", "Closed", "closed"}));
    TestTrue(TEXT("Closing discards pending replies and cached rows"), !Handler.GuildBankGuid && !Handler.GuildBankOpen
        && Handler.GuildBankTabNames.IsEmpty() && !Handler.GuildBankTabLoaded[0] && Handler.GuildBankMoney == 0);
    Handler.ActivateGuildBank(Vault);
    Handler.HandlePacket(WowOpcode::SMSG_GUILD_BANK_LIST, Initial);
    Handler.HandlePacket(WowOpcode::MSG_GUILD_PERMISSIONS, VaultPermissions(0, 1));
    Handler.HandlePacket(WowOpcode::SMSG_GUILD_BANK_LIST, Initial);
    TestTrue(TEXT("Activation can open a vault when tab zero's serialized items are private"),
        Handler.GuildBankOpen && !Handler.CanViewGuildBankTab(0) && Handler.GuildBankItems[0].IsEmpty()
        && !Handler.GuildBankTabLoaded[0] && Handler.CanViewGuildBankTab(1));
    Handler.QueryGuildBankTab(1);
    auto Second = VaultList(1, true, 1, 2);
    AppendVaultItem(Second, 40, 1206, 5);
    Handler.HandlePacket(WowOpcode::SMSG_GUILD_BANK_LIST, Second);
    TestTrue(TEXT("A member can load the other visible tab"),
        Handler.GuildBankTabLoaded[1] && Handler.GuildBankItems[1].Contains(40));
    TestTrue(TEXT("The visible second tab can request its own empty log"), Handler.RequestGuildBankLog(1));
    Handler.HandlePacket(WowOpcode::MSG_GUILD_BANK_LOG_QUERY, {1, 0});
    TestTrue(TEXT("The destination tab can have no matching source event"), Handler.GuildBankTransactions[1].IsEmpty());

    const int32 SentBeforeUnrelatedRank = Sent.Num();
    Handler.HandlePacket(WowOpcode::SMSG_GUILD_EVENT, GuildWireEvent(10, {"2", "Officer", "5"}));
    TestTrue(TEXT("An unrelated rank edit leaves an open member's subscription alone"),
        Sent.Num() == SentBeforeUnrelatedRank && Handler.GuildBankItems[1].Contains(40));

    TestTrue(TEXT("The second tab can request a log before a rank change"), Handler.RequestGuildBankLog(1));
    Handler.HandlePacket(WowOpcode::SMSG_GUILD_EVENT, GuildWireEvent(10, {"3", "Member", "5"}));
    TestTrue(TEXT("An edit to our rank hides old data and asks for fresh permissions without closing the bank"),
        Handler.GuildBankOpen && Handler.GuildBankItems[1].IsEmpty() && !Handler.CanViewGuildBankTab(1)
        && Sent.Last().Key == WowOpcode::MSG_GUILD_PERMISSIONS);
    Handler.HandlePacket(WowOpcode::MSG_GUILD_BANK_LOG_QUERY, WrongTabLog);
    TestTrue(TEXT("Refreshing permissions discards a late log reply"),
        !Handler.CanReadGuildBankLog(1) && Handler.GuildBankTransactions[1].IsEmpty());
    Handler.HandlePacket(WowOpcode::SMSG_GUILD_BANK_LIST, Second);
    Handler.HandlePacket(WowOpcode::MSG_GUILD_PERMISSIONS, VaultPermissions(1, 0));
    Handler.HandlePacket(WowOpcode::SMSG_GUILD_BANK_LIST, Second);
    TestTrue(TEXT("The permissions reply resubscribes at the current object before publishing data"),
        Sent.Last().Key == WowOpcode::CMSG_GUILD_BANKER_ACTIVATE && Handler.IsGuildBankRefreshing());
    Handler.HandlePacket(WowOpcode::SMSG_GUILD_BANK_LIST, Initial);
    TestTrue(TEXT("Revoked view rights purge existing rows and reject subsequent replies"),
        Handler.GuildBankOpen && Handler.CanViewGuildBankTab(0) && !Handler.CanViewGuildBankTab(1)
        && Handler.GuildBankItems[1].IsEmpty() && !Handler.GuildBankTabLoaded[1]);

    Handler.HandlePacket(WowOpcode::SMSG_GUILD_EVENT, GuildWireEvent(1, {"Leader", "Member", "Recruit"}));
    Handler.HandlePacket(WowOpcode::MSG_GUILD_PERMISSIONS, VaultPermissions(0, 1, 4));
    TestTrue(TEXT("A rank reply received before the player update cannot load the bank under the old rank"),
        Handler.IsGuildBankRefreshing() && !Handler.CanViewGuildBankTab(0)
        && Sent.Last().Key == WowOpcode::MSG_GUILD_PERMISSIONS);

    Player.SetField(PlayerField::GUILD_RANK, 4);
    Handler.HandlePacket(WowOpcode::SMSG_GUILD_BANK_LIST, Second); // Triggers the same membership check as a values update.
    Handler.HandlePacket(WowOpcode::MSG_GUILD_PERMISSIONS, VaultPermissions(0, 1, 4));
    Handler.HandlePacket(WowOpcode::SMSG_GUILD_BANK_LIST, Initial);
    TestTrue(TEXT("The new membership rank applies without closing the vault"),
        Handler.GuildBankOpen && !Handler.CanViewGuildBankTab(0) && Handler.CanViewGuildBankTab(1));
    Handler.QueryGuildBankTab(1);
    Handler.HandlePacket(WowOpcode::SMSG_GUILD_BANK_LIST, Second);
    Handler.HandlePacket(WowOpcode::SMSG_GUILD_EVENT, GuildWireEvent(18, {}));
    Handler.HandlePacket(WowOpcode::MSG_GUILD_PERMISSIONS, VaultPermissions(0, 1, 4));
    Handler.HandlePacket(WowOpcode::SMSG_GUILD_BANK_LIST, Initial);
    TestTrue(TEXT("An already loaded nonzero tab is queried again after the daily reset subscription fence"),
        Sent.Num() >= 2 && Sent[Sent.Num() - 2].Key == WowOpcode::CMSG_GUILD_BANK_QUERY_TAB
        && Sent[Sent.Num() - 2].Value[8] == 1 && Handler.GuildBankItems[1].IsEmpty());
    Handler.HandlePacket(WowOpcode::SMSG_GUILD_BANK_LIST, Second);
    auto Moved = VaultList(1, false, 2, 1);
    AppendVaultItem(Moved, 40, 0, 0);
    AppendVaultItem(Moved, 41, 1206, 5);
    Handler.HandlePacket(WowOpcode::SMSG_GUILD_BANK_LIST, Moved);
    TestTrue(TEXT("A slot move after resubscription arrives without a new tab query"),
        !Handler.GuildBankItems[1].Contains(40) && Handler.GuildBankItems[1].Contains(41)
        && Handler.GuildBankRemainingWithdraw[1] == 1);

    TArray<uint8> LeaveGuild{1,0,0,0, 0,1,PlayerGuid}; // one VALUES block with a packed GUID.
    const uint16 Field = PlayerField::GUILD_ID;
    const uint8 Words = uint8(Field / 32 + 1);
    LeaveGuild.Add(Words);
    const int32 MaskOffset = LeaveGuild.AddZeroed(Words * 4);
    LeaveGuild[MaskOffset + Field / 8] = uint8(1u << (Field % 8));
    AppendGuildBankValue(LeaveGuild, uint32(0));
    Handler.HandlePacket(WowOpcode::SMSG_UPDATE_OBJECT, LeaveGuild);
    TestTrue(TEXT("Leaving the guild closes the active vault"), !Handler.GuildBankGuid && Handler.GuildBankTabNames.IsEmpty());
    TestFalse(TEXT("A player without a guild cannot activate its vault"), Handler.ActivateGuildBank(Vault));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowGuildVaultWithdrawalTest, "WowUnreal.Network.GuildVaultWithdrawal",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowGuildVaultWithdrawalTest::RunTest(const FString&)
{
    using EResult = FWowPacketHandler::EGuildBankWithdrawal;
    using EFailure = FWowPacketHandler::EGuildBankWithdrawalFailure;
    constexpr uint64 Vault = 0xF110000101000011;
    constexpr uint8 PlayerGuid = 77;
    constexpr uint8 StackGuid = 17;
    constexpr uint8 Slot = 13;
    constexpr uint32 Wool = 2592;
    FWowPacketHandler Handler;
    TArray<TPair<uint32,TArray<uint8>>> Sent;
    Handler.OnSendPacket.BindLambda([&](uint32 Op, const TArray<uint8>& Data) { Sent.Emplace(Op, Data); });
    Handler.EntityManager.LocalPlayerGuid = PlayerGuid;
    auto& Player = Handler.EntityManager.PromoteToTyped(PlayerGuid, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Player.SetField(PlayerField::GUILD_ID, 42);
    Player.SetField(PlayerField::GUILD_RANK, 3);
    auto& Carried = Handler.EntityManager.PromoteToTyped(StackGuid, WowTypeMask::OBJECT | WowTypeMask::ITEM);
    Carried.Entry = Wool;
    Carried.SetField(ItemField::OWNER, PlayerGuid);
    Carried.SetField(ItemField::STACK_COUNT, 2);
    Player.SetField(PlayerField::INV_SLOT_HEAD + 23 * 2, StackGuid);
    Handler.QuestLog.AddDefaulted_GetRef().QuestId = 100;
    Handler.QuestTemplates.FindOrAdd(100).ItemId[0] = Wool;
    int32 QuestUpdates = 0;
    Handler.OnQuestLogChanged.AddLambda([&] { ++QuestUpdates; });

    const auto SetCarriedCount = [&Handler, StackGuid](uint8 Count)
    {
        Handler.HandlePacket(WowOpcode::SMSG_UPDATE_OBJECT, {1,0,0,0, 0,1,StackGuid, 1,0,0x40,0,0, Count,0,0,0});
    };
    const auto Open = [&Handler, Vault, Slot, Wool](uint32 Allowance, uint32 Rank = 3)
    {
        Handler.ActivateGuildBank(Vault);
        Handler.HandlePacket(WowOpcode::MSG_GUILD_PERMISSIONS, VaultPermissions(1, 0, Rank));
        auto Initial = VaultList(0, true, 1, Allowance);
        AppendVaultItem(Initial, Slot, Wool, 7);
        Handler.HandlePacket(WowOpcode::SMSG_GUILD_BANK_LIST, Initial);
        return Initial;
    };
    const auto ConfirmSourceEmpty = [&Handler, Slot](uint32 Allowance)
    {
        auto Delta = VaultList(0, false, 1, Allowance);
        AppendVaultItem(Delta, Slot, 0, 0);
        Handler.HandlePacket(WowOpcode::SMSG_GUILD_BANK_LIST, Delta);
    };
    const auto CountWrites = [&Sent]
    {
        return Sent.FilterByPredicate([](const auto& Entry) { return Entry.Key == 0x03E9; }).Num();
    };

    Open(1);
    TestTrue(TEXT("A hidden tab and an empty source cannot send an item move"),
        Handler.WithdrawGuildBankItem(1, Slot, 20.0) == EResult::Denied
        && Handler.WithdrawGuildBankItem(0, Slot + 1, 20.0) == EResult::Ignored && CountWrites() == 0);
    TestTrue(TEXT("View rights and one withdrawal suffice without deposit rights"),
        Handler.WithdrawGuildBankItem(0, Slot, 20.0) == EResult::Sent);
    TestTrue(TEXT("03E9 encodes the full stack and auto-store destination"),
        Sent.Last().Key == 0x03E9 && Sent.Last().Value == TArray<uint8>({
            0x11,0,0,1,1,0,0x10,0xF1, 0,0,13, 0x20,0x0A,0,0, 1, 7,0,0,0, 1, 0,0,0,0}));
    TestTrue(TEXT("A pending withdrawal only marks the existing slot locked"),
        Handler.IsGuildBankItemLocked(0, Slot) && Handler.GuildBankItems[0].FindChecked(Slot).Count == 7
        && Handler.GuildBankRemainingWithdraw[0] == 1 && Carried.GetField(ItemField::STACK_COUNT) == 2 && QuestUpdates == 0);
    auto Unrelated = VaultList(0, false, 1, 1);
    AppendVaultItem(Unrelated, Slot + 1, 2589, 4);
    Handler.HandlePacket(WowOpcode::SMSG_GUILD_BANK_LIST, Unrelated);
    TestTrue(TEXT("A nearby slot update cannot release a pending move"),
        Handler.WithdrawGuildBankItem(0, Slot + 1, 20.1) == EResult::Ignored && CountWrites() == 1);

    ConfirmSourceEmpty(0);
    TestTrue(TEXT("A zero-allowance source update alone leaves the action pending"),
        Handler.IsGuildBankItemLocked(0, Slot) && !Handler.GuildBankItems[0].Contains(Slot) && QuestUpdates == 0);
    SetCarriedCount(9);
    TestTrue(TEXT("Only the authoritative stack change completes the bank move and refreshes the quest"),
        !Handler.IsGuildBankItemLocked(0, Slot) && Carried.GetField(ItemField::STACK_COUNT) == 9 && QuestUpdates == 1);
    TestTrue(TEXT("The other occupied slot cannot use exhausted allowance"),
        Handler.WithdrawGuildBankItem(0, Slot + 1, 20.3) == EResult::LimitReached && CountWrites() == 1);

    Handler.CloseGuildBank();
    const auto Unchanged = Open(3);
    TestTrue(TEXT("The next explicit click can attempt a withdrawal"),
        Handler.WithdrawGuildBankItem(0, Slot, 30.0) == EResult::Sent);
    const int32 SentBeforeReadback = Sent.Num();
    TestTrue(TEXT("A silent refusal waits and can only send a read-only refresh"),
        Handler.PollGuildBankWithdrawalFailure(31.0) == EFailure::None && Sent.Num() == SentBeforeReadback
        && Handler.PollGuildBankWithdrawalFailure(32.0) == EFailure::None && Sent.Num() == SentBeforeReadback + 1
        && Sent.Last().Key == WowOpcode::CMSG_GUILD_BANK_QUERY_TAB && Handler.PollGuildBankWithdrawalFailure(33.0) == EFailure::None
        && Handler.IsGuildBankItemLocked(0, Slot) && Sent.Num() == SentBeforeReadback + 1);
    Handler.HandlePacket(WowOpcode::SMSG_GUILD_BANK_LIST, Unchanged);
    TestTrue(TEXT("An unchanged snapshot releases the slot once without changing allowance or inventory"),
        Handler.PollGuildBankWithdrawalFailure(33.1) == EFailure::Unconfirmed
        && Handler.PollGuildBankWithdrawalFailure(33.2) == EFailure::None
        && !Handler.IsGuildBankItemLocked(0, Slot) && Handler.GuildBankItems[0].FindChecked(Slot).Count == 7
        && Handler.GuildBankRemainingWithdraw[0] == 3 && Carried.GetField(ItemField::STACK_COUNT) == 9
        && QuestUpdates == 1 && CountWrites() == 2);

    TestTrue(TEXT("A following click can be pending during a connection loss"),
        Handler.WithdrawGuildBankItem(0, Slot, 35.0) == EResult::Sent);
    Handler.ResetGuildState();
    ConfirmSourceEmpty(2);
    TestTrue(TEXT("Session reset drops pending writes and ignores late replies"), !Handler.GuildBankOpen
        && !Handler.IsGuildBankItemLocked(0, Slot) && Handler.PollGuildBankWithdrawalFailure(55.0) == EFailure::None && CountWrites() == 3);

    Player.SetField(PlayerField::GUILD_RANK, 0);
    Open(MAX_uint32, 0);
    TestTrue(TEXT("A fresh leader snapshot permits an unlimited withdrawal only after another click"),
        CountWrites() == 3 && Handler.WithdrawGuildBankItem(0, Slot, 60.0) == EResult::Sent);
    SetCarriedCount(16);
    TestTrue(TEXT("Carried items can arrive first while the vault stays locked"),
        Handler.IsGuildBankItemLocked(0, Slot) && QuestUpdates == 2);
    ConfirmSourceEmpty(MAX_uint32);
    TestTrue(TEXT("Unlimited allowance remains unchanged when both authoritative updates arrive"),
        !Handler.IsGuildBankItemLocked(0, Slot) && Handler.GuildBankRemainingWithdraw[0] == MAX_uint32
        && Handler.GuildBankItems[0].IsEmpty() && CountWrites() == 4);

    Handler.CloseGuildBank();
    Open(MAX_uint32, 0);
    TestTrue(TEXT("Leader starts one more full-stack withdrawal"),
        Handler.WithdrawGuildBankItem(0, Slot, 70.0) == EResult::Sent);
    TArray<uint8> Failures;
    Handler.OnInventoryFailure.AddLambda([&](const FWowInventoryFailure& Failure) { Failures.Add(Failure.Result); });
    for (const bool bFull : {false, true})
    {
        auto Replaced = VaultList(0, bFull, 1, MAX_uint32);
        AppendVaultItem(Replaced, Slot, 2589, 7);
        Handler.HandlePacket(WowOpcode::SMSG_GUILD_BANK_LIST, Replaced);
        if (!bFull)
            TestTrue(TEXT("A swap delta alone waits for the ordered tab readback"),
                Handler.IsGuildBankItemLocked(0, Slot) && Handler.PollGuildBankWithdrawalFailure(72.1) == EFailure::None);
    }
    TestTrue(TEXT("A full tab with another item releases the slot without retrying or closing the bank"),
        Handler.PollGuildBankWithdrawalFailure(72.2) == EFailure::None && Failures.Num() == 1 && Failures[0] == 23 &&
        !Handler.IsGuildBankItemLocked(0, Slot) && Handler.GuildBankOpen &&
        Handler.GuildBankItems[0].FindChecked(Slot).ItemId == 2589 && CountWrites() == 5);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowGuildVaultWithdrawalCapacityTest, "WowUnreal.Network.GuildVaultWithdrawalCapacity",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowGuildVaultWithdrawalCapacityTest::RunTest(const FString&)
{
    using EFailure = FWowPacketHandler::EGuildBankWithdrawalFailure;
    using EResult = FWowPacketHandler::EGuildBankWithdrawal;

    constexpr uint64 Vault = 0xF110000101000011;
    constexpr uint64 PlayerGuid = 77;
    constexpr uint8 Slot = 13;
    constexpr uint32 Wool = 2592;
    constexpr uint32 HerbBag = 22250;
    constexpr uint32 Filler = 159;

    FWowPacketHandler Handler;
    uint32 LastOpcode = 0;
    Handler.OnSendPacket.BindLambda([&](uint32 Op, const TArray<uint8>&) { LastOpcode = Op; });
    Handler.EntityManager.LocalPlayerGuid = PlayerGuid;
    auto& Player = Handler.EntityManager.PromoteToTyped(PlayerGuid, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Player.SetField(PlayerField::GUILD_ID, 42);
    Player.SetField(PlayerField::GUILD_RANK, 3);

    for (uint32 Index = 0; Index < 16; ++Index)
    {
        const uint32 Guid = 100 + Index;
        auto& Item = Handler.EntityManager.PromoteToTyped(Guid, WowTypeMask::OBJECT | WowTypeMask::ITEM);
        Item.Entry = Filler;
        Item.SetField(ItemField::STACK_COUNT, 20);
        Player.SetField(PlayerField::PACK_SLOT_START + Index * 2, Guid);
    }

    auto& Template = Handler.ItemTemplates.FindOrAdd(Wool);
    Template.MaxStack = 20;
    auto& BagTemplate = Handler.ItemTemplates.FindOrAdd(HerbBag);
    BagTemplate.Class = 1;
    BagTemplate.Subclass = 2;
    auto& Bag = Handler.EntityManager.PromoteToTyped(120, WowTypeMask::OBJECT | WowTypeMask::ITEM | WowTypeMask::CONTAINER);
    Bag.Entry = HerbBag;
    Bag.SetField(ContainerField::NUM_SLOTS, 4);
    Player.SetField(PlayerField::INV_SLOT_BAG_1, 120);

    const auto MakeSnapshot = [](uint32 Count)
    {
        auto Snapshot = VaultList(0, true, 1, 3);
        AppendVaultItem(Snapshot, Slot, Wool, Count);
        return Snapshot;
    };
    Handler.ActivateGuildBank(Vault);
    Handler.HandlePacket(WowOpcode::MSG_GUILD_PERMISSIONS, VaultPermissions(1, 0));
    const auto Initial = MakeSnapshot(7);
    Handler.HandlePacket(WowOpcode::SMSG_GUILD_BANK_LIST, Initial);

    const auto Begin = [&]
    {
        TestTrue(TEXT("A right click always gives the realm the opportunity to auto-store"),
            Handler.WithdrawGuildBankItem(0, Slot, 30.0) == EResult::Sent && LastOpcode == 0x03E9);
        TestTrue(TEXT("Only the expected source tab is queried after a silent refusal"),
            Handler.PollGuildBankWithdrawalFailure(32.0) == EFailure::None && LastOpcode == WowOpcode::CMSG_GUILD_BANK_QUERY_TAB);
    };
    const auto Complete = [&](EFailure Expected, const FString& What, const TArray<uint8>& Refresh)
    {
        Handler.HandlePacket(WowOpcode::SMSG_GUILD_BANK_LIST, Refresh);
        TestTrue(What, Handler.PollGuildBankWithdrawalFailure(33.0) == Expected &&
            !Handler.IsGuildBankItemLocked(0, Slot) && Handler.GuildBankRemainingWithdraw[0] == 3);
    };
    const auto Check = [&](EFailure Expected, const FString& What)
    {
        Begin();
        Complete(Expected, What, Initial);
    };

    Check(EFailure::InventoryFull, TEXT("An empty herb bag offers no place for wool"));
    auto& First = *Handler.EntityManager.Find(100);
    First.Entry = Wool;
    First.SetField(ItemField::STACK_COUNT, 14);
    Check(EFailure::InventoryFull, TEXT("The server needs room for the whole stack even when six units could merge"));
    auto& Second = *Handler.EntityManager.Find(101);
    Second.Entry = Wool;
    Second.SetField(ItemField::STACK_COUNT, 19);
    Check(EFailure::Unconfirmed, TEXT("Enough merge capacity across two stacks rules out a full inventory"));

    First.Entry = Second.Entry = Filler;
    Handler.ItemTemplates.FindChecked(Wool).BagFamily = 0x20;
    Check(EFailure::Unconfirmed, TEXT("An eligible profession bag can hold the stack"));
    Handler.ItemTemplates.FindChecked(Wool).BagFamily = 0x100;
    Check(EFailure::Unconfirmed, TEXT("An eligible keyring can hold the stack"));
    Handler.ItemTemplates.FindChecked(Wool).BagFamily = 0x2000;
    Check(EFailure::Unconfirmed, TEXT("An eligible currency slot can hold the stack"));
    Handler.ItemTemplates.FindChecked(Wool).BagFamily = 0;

    Player.SetField(PlayerField::INV_SLOT_BAG_1, 121);
    Check(EFailure::Unconfirmed, TEXT("Pending equipped bag data cannot prove that the inventory is full"));
    Player.SetField(PlayerField::INV_SLOT_BAG_1, 120);

    Begin();
    Player.SetField(PlayerField::PACK_SLOT_START, 0);
    Complete(EFailure::Unconfirmed, TEXT("Space freed during the request prevents a specific full-inventory error"), Initial);
    Player.SetField(PlayerField::PACK_SLOT_START, 100);

    Begin();
    Complete(EFailure::Unconfirmed, TEXT("A changed source quantity is not reported as full inventory"), MakeSnapshot(6));
    TestEqual(TEXT("Readback presents the actual source stack"), Handler.GuildBankItems[0].FindChecked(Slot).Count, 6u);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowGuildVaultDepositTest, "WowUnreal.Network.GuildVaultDeposit",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowGuildVaultDepositTest::RunTest(const FString&)
{
    using EResult = FWowPacketHandler::EGuildBankDeposit;
    constexpr uint64 Vault = 0xF110000101000011;
    constexpr uint64 PlayerGuid = 77;

    FWowPacketHandler Handler;
    TArray<TArray<uint8>> Deposits;
    int32 MoneyQueries = 0;
    Handler.OnSendPacket.BindLambda([&](uint32 Op, const TArray<uint8>& Data)
    {
        if (Op == 0x03EC) Deposits.Add(Data);
        if (Op == 0x03EE && Data == TArray<uint8>({6})) ++MoneyQueries;
    });
    Handler.EntityManager.LocalPlayerGuid = PlayerGuid;
    auto& Player = Handler.EntityManager.PromoteToTyped(PlayerGuid, WowTypeMask::PLAYER | WowTypeMask::UNIT);
    Player.SetField(PlayerField::GUILD_ID, 42);
    Player.SetField(PlayerField::GUILD_RANK, 3);
    Player.SetField(PlayerField::COINAGE, 10000);

    const auto Open = [&]
    {
        Handler.ActivateGuildBank(Vault);
        Handler.HandlePacket(WowOpcode::MSG_GUILD_PERMISSIONS, VaultPermissions(1, 0));
        Handler.HandlePacket(WowOpcode::SMSG_GUILD_BANK_LIST, VaultList(0, true, 0));
    };

    TestTrue(TEXT("A closed vault cannot take a deposit"),
        Handler.DepositGuildBankMoney(123, 0.0) == EResult::Ignored && Deposits.IsEmpty());
    Open();
    TestTrue(TEXT("Zero and an overdraw of one copper never produce a write"),
        Handler.DepositGuildBankMoney(0, 10.0) == EResult::Ignored
        && Handler.DepositGuildBankMoney(10001, 10.0) == EResult::InsufficientFunds && Deposits.IsEmpty());
    TestTrue(TEXT("A viewer can deposit money using the banker GUID and copper amount"),
        Handler.DepositGuildBankMoney(123, 10.0) == EResult::Sent && Deposits.Num() == 1
        && Deposits[0] == TArray<uint8>({0x11,0,0,1,1,0,0x10,0xF1,123,0,0,0})
        && Player.GetField(PlayerField::COINAGE) == 10000 && Handler.GuildBankMoney == 0x100000154);

    Handler.HandlePacket(WowOpcode::SMSG_GUILD_EVENT, GuildWireEvent(17, {"00000001000001CF"}));
    TestTrue(TEXT("A shared balance change does not release a pending deposit"),
        !Handler.PollGuildBankDepositUnconfirmed(11.0)
        && Handler.DepositGuildBankMoney(123, 11.0) == EResult::Ignored && Deposits.Num() == 1);
    Handler.CloseGuildBank();
    Open();
    TestTrue(TEXT("Closing and reopening does not allow a second send while the wallet is unchanged"),
        Handler.DepositGuildBankMoney(123, 12.0) == EResult::Ignored && Deposits.Num() == 1);

    Player.SetField(PlayerField::COINAGE, 9877);
    TestTrue(TEXT("The confirmed wallet allows another explicit deposit"),
        !Handler.PollGuildBankDepositUnconfirmed(13.0) && Deposits.Num() == 1
        && Handler.DepositGuildBankMoney(9877, 14.0) == EResult::Sent && Deposits.Num() == 2);
    TestTrue(TEXT("A silent failure reports once and closes the old vault view without retry"),
        !Handler.PollGuildBankDepositUnconfirmed(23.0) && Handler.PollGuildBankDepositUnconfirmed(24.0)
        && !Handler.PollGuildBankDepositUnconfirmed(25.0) && !Handler.GuildBankOpen && Deposits.Num() == 2);
    Open();
    TestTrue(TEXT("A fresh vault view can submit a new action"),
        Handler.DepositGuildBankMoney(123, 26.0) == EResult::Sent && Deposits.Num() == 3);
    Handler.HandlePacket(0x0093, TArray<uint8>({22,0,0,0,0,28,0,0,0}));
    TestTrue(TEXT("A bank-full response ends the pending deposit without a second timeout error"),
        Handler.GuildResultCode == 28 && !Handler.PollGuildBankDepositUnconfirmed(36.5)
        && Handler.GuildBankOpen && Deposits.Num() == 3);
    TestTrue(TEXT("Only a new confirmation starts another deposit"),
        Handler.DepositGuildBankMoney(123, 37.0) == EResult::Sent && Deposits.Num() == 4);
    Handler.ResetGuildState();
    TestTrue(TEXT("Session reset drops pending state without a retry"),
        !Handler.PollGuildBankDepositUnconfirmed(48.0) && Deposits.Num() == 4);

    TestEqual(TEXT("An exact debit does not require the money journal"), MoneyQueries, 0);
    for (int32 Case = 0; Case < 4; ++Case)
    {
        Open();
        Player.SetField(PlayerField::COINAGE, 10000);
        const double Now = FPlatformTime::Seconds();
        const int32 Count = Deposits.Num();
        if (Case == 0) TestTrue(TEXT("A manual log read precedes the deposit"), Handler.RequestGuildBankLog(6));
        TestTrue(TEXT("Start a deposit before a concurrent debit"),
            Handler.DepositGuildBankMoney(123, Now) == EResult::Sent);
        Player.SetField(PlayerField::COINAGE, 9860);
        Handler.HandlePacket(WowOpcode::SMSG_GUILD_EVENT, GuildWireEvent(17, {"00000001000001CF"}));
        if (Case == 0)
        {
            TArray<uint8> Previous{6, 1};
            AppendVaultLogRow(Previous, 4, PlayerGuid, 123, 0);
            Handler.PollGuildBankDepositUnconfirmed(Now);
            Handler.HandlePacket(0x03EE, Previous);
            TestTrue(TEXT("A log query sent before the deposit cannot confirm it"),
                MoneyQueries == 1 && Handler.DepositGuildBankMoney(17, Now) == EResult::Ignored);
        }
        TestTrue(TEXT("One combined wallet debit prompts a single fresh log query"),
            !Handler.PollGuildBankDepositUnconfirmed(Now + 0.1)
            && !Handler.PollGuildBankDepositUnconfirmed(Now + 0.2)
            && MoneyQueries == Case + 2 && Deposits.Num() == Count + 1);
        TArray<uint8> Log{6, 2};
        AppendVaultLogRow(Log, 4, PlayerGuid, 123, 60);
        AppendVaultLogRow(Log, 4, Case == 0 ? 99 : PlayerGuid, Case == 1 ? 124 : 123, Case == 2 ? 60 : 0);
        Handler.HandlePacket(0x03EE, Log);
        TestTrue(TEXT("Only a fresh matching personal journal entry releases the next explicit action"),
            (Handler.DepositGuildBankMoney(17, Now + 0.3) == EResult::Sent) == (Case == 3));
        Handler.ResetGuildState();
    }
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowGuildVaultTabAdministrationTest, "WowUnreal.Network.GuildVaultTabAdministration",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowGuildVaultTabAdministrationTest::RunTest(const FString&)
{
    constexpr uint64 Vault = 0xF110000101000011;
    constexpr uint64 PlayerGuid = 77;
    FWowPacketHandler Handler;
    TArray<TPair<uint32, TArray<uint8>>> Sent;
    Handler.OnSendPacket.BindLambda([&](uint32 Op, const TArray<uint8>& Data) { Sent.Emplace(Op, Data); });
    Handler.EntityManager.LocalPlayerGuid = PlayerGuid;
    auto& Player = Handler.EntityManager.PromoteToTyped(PlayerGuid, WowTypeMask::PLAYER | WowTypeMask::UNIT);
    Player.SetField(PlayerField::GUILD_ID, 42);
    Player.SetField(PlayerField::GUILD_RANK, 3);
    Player.SetField(PlayerField::COINAGE, 5000000);

    Handler.ActivateGuildBank(Vault);
    Handler.HandlePacket(0x03FD, VaultPermissions(1, 4));
    TestTrue(TEXT("Repeating an interaction during activation preserves the in-flight response"),
        Handler.ActivateGuildBank(Vault) && Sent.Num() == 2);
    Handler.HandlePacket(0x03E8, VaultList(0, true, 0));
    TestTrue(TEXT("Purchase price is visible independently of the member's purchase permission"),
        Handler.GetGuildBankTabCost() == 5000000 && !Handler.CanBuyGuildBankTab() && !Handler.BuyGuildBankTab());
    TestTrue(TEXT("Read-only access permits the text query and denies writes, including a hidden tab with the edit bit"),
        Handler.QueryGuildBankText(0) && Sent.Last().Key == 0x040A && Sent.Last().Value == TArray<uint8>({0})
        && !Handler.SetGuildBankText(0, TEXT("Denied")) && !Handler.SetGuildBankText(1, TEXT("Hidden"))
        && !Handler.QueryGuildBankText(1) && !Handler.SetGuildBankTabInfo(0, TEXT("Denied"), TEXT("Icon")));

    Handler.HandlePacket(0x040A, {0, 'X'});
    Handler.HandlePacket(0x040A, {0, 'X', 0, 'Y'});
    Handler.HandlePacket(0x040A, {1, 'X', 0});
    TestTrue(TEXT("Malformed replies and notes for hidden tabs leave the cache empty"),
        !Handler.GetGuildBankText(0) && !Handler.GetGuildBankText(1) && Handler.GuildBankTextRevision[0] == 0);
    Handler.HandlePacket(0x040A, {0, 'H', 'i', 0});
    const FString* Note = Handler.GetGuildBankText(0);
    TestTrue(TEXT("The server's text packet publishes the note"), Note && *Note == TEXT("Hi"));
    Handler.HandlePacket(0x0092, GuildWireEvent(19, {"0"}));
    TestTrue(TEXT("A text change event requests a server readback"),
        Sent.Last().Key == 0x040A && Sent.Last().Value == TArray<uint8>({0}));

    Handler.HandlePacket(0x0092, GuildWireEvent(10, {"3", "Member", "5"}));
    Handler.HandlePacket(0x040A, {0, 'X', 0});
    TestTrue(TEXT("Permission refresh clears cached text and discards late packets"),
        !Handler.GetGuildBankText(0) && Handler.GuildBankTextRevision[0] == 2);
    Handler.HandlePacket(0x03FD, VaultPermissions(5, 0));
    Handler.HandlePacket(0x03E8, VaultList(0, true, 0));
    TestTrue(TEXT("An open note is re-queried under the member's refreshed permissions"),
        Sent.Num() >= 2 && Sent[Sent.Num() - 2].Key == 0x040A && Sent[Sent.Num() - 2].Value == TArray<uint8>({0}));
    Handler.HandlePacket(0x040A, {0, 'H', 'i', 0});
    TestTrue(TEXT("The text update right permits a UTF-8 write using the zero-based tab and C string"),
        Handler.SetGuildBankText(0, TEXT("\u00E9")) && Sent.Last().Key == 0x040B
        && Sent.Last().Value == TArray<uint8>({0, 0xC3, 0xA9, 0}));
    Note = Handler.GetGuildBankText(0);
    TestTrue(TEXT("Sending a text edit waits for the server before replacing the note"), Note && *Note == TEXT("Hi"));
    TestTrue(TEXT("The wire limit measures UTF-8 bytes and the realm rejects markup"),
        !Handler.SetGuildBankText(0, FString::ChrN(251, TCHAR(0xE9))) && !Handler.SetGuildBankText(0, TEXT("|Hitem:1")));
    TestTrue(TEXT("An empty write clears the note"), Handler.SetGuildBankText(0, TEXT(""))
        && Sent.Last().Key == 0x040B && Sent.Last().Value == TArray<uint8>({0, 0}));
    Handler.HandlePacket(0x040A, {0, 0});
    Note = Handler.GetGuildBankText(0);
    TestTrue(TEXT("A confirmed empty note is distinct from an unloaded note"), Note && Note->IsEmpty());

    Handler.CloseGuildBank();
    Handler.HandlePacket(0x040A, {0, 'X', 0});
    Player.SetField(PlayerField::GUILD_RANK, 0);
    Handler.ActivateGuildBank(Vault);
    Handler.HandlePacket(0x040A, {0, 'X', 0});
    Handler.HandlePacket(0x03FD, VaultPermissions(0, 0, 0));
    Handler.HandlePacket(0x03E8, VaultList(0, true, 0));
    TestTrue(TEXT("Reopening as leader loads fresh metadata with implicit write rights and no stale text"),
        !Handler.GetGuildBankText(0) && Handler.CanEditGuildBankText(0) && Handler.CanEditGuildBankTabInfo(1));
    TestTrue(TEXT("A leader can change a purchased tab's name and icon"),
        Handler.SetGuildBankTabInfo(1, TEXT("Ore"), TEXT("icon")) && Sent.Last().Key == 0x03EB
        && Sent.Last().Value == TArray<uint8>({0x11, 0, 0, 1, 1, 0, 0x10, 0xF1, 1, 'O', 'r', 'e', 0, 'i', 'c', 'o', 'n', 0}));
    TestTrue(TEXT("A tab rename waits for the server, and invalid metadata cannot be submitted"),
        Handler.GuildBankTabNames[1].Name == TEXT("Gems")
        && !Handler.SetGuildBankTabInfo(1, FString::ChrN(9, TCHAR(0xE9)), TEXT("icon"))
        && !Handler.SetGuildBankTabInfo(2, TEXT("New"), TEXT("icon")));
    Handler.HandlePacket(0x0092, GuildWireEvent(16, {"1", "Ore", "icon"}));
    TestTrue(TEXT("The server's metadata event publishes the purchased tab's new name and icon"),
        Handler.GuildBankTabNames[1].Name == TEXT("Ore") && Handler.GuildBankTabNames[1].Icon == TEXT("icon"));

    Player.SetField(PlayerField::COINAGE, 4999999);
    TestTrue(TEXT("A rich vault does not cover the player's purchase cost"),
        Handler.GetGuildBankTabCost() == 5000000 && !Handler.CanBuyGuildBankTab() && !Handler.BuyGuildBankTab());
    Player.SetField(PlayerField::COINAGE, 5000000);
    Sent.Reset();
    TestTrue(TEXT("Purchasing sends the banker address, next tab and one readback, suppressing a double click"),
        Handler.BuyGuildBankTab() && !Handler.BuyGuildBankTab() && Sent.Num() == 2
        && Sent[0].Key == 0x03EA && Sent[0].Value == TArray<uint8>({0x11, 0, 0, 1, 1, 0, 0x10, 0xF1, 2})
        && Sent[1].Key == 0x03FD && Handler.GuildBankTabs == 2 && Player.GetField(PlayerField::COINAGE) == 5000000);
    Handler.HandlePacket(0x0092, GuildWireEvent(15, {}));
    auto NewPermissions = VaultPermissions(0, 0, 0);
    NewPermissions[12] = 3;
    Handler.HandlePacket(0x03FD, NewPermissions); // Unsolicited permissions from the successful purchase.
    Handler.HandlePacket(0x03FD, NewPermissions);
    Handler.HandlePacket(0x03FD, NewPermissions);
    auto Expanded = VaultList(0, true, 0);
    Expanded[14] = 3;
    Expanded.Pop();
    Expanded.Append({0, 0, 0}); // A newly created tab has no name, icon or items.
    Handler.HandlePacket(0x03E8, Expanded);
    TestTrue(TEXT("Refresh after a successful purchase publishes the new tab alongside the existing tabs"),
        Handler.GuildBankTabNames.Num() == 3 && Handler.GuildBankTabNames[2].Name.IsEmpty()
        && Handler.GetGuildBankTabCost() == 10000000 && Handler.CanViewGuildBankTab(2));
    TestTrue(TEXT("An open bank requests the new nonzero tab automatically on the catalog refresh"),
        Sent.Num() >= 2 && Sent[Sent.Num() - 2].Key == 0x03E7
        && Sent[Sent.Num() - 2].Value == TArray<uint8>({0x11, 0, 0, 1, 1, 0, 0x10, 0xF1, 2, 1}));
    Handler.HandlePacket(0x03E8, VaultList(2, true, 0, MAX_uint32));
    constexpr uint8 BagStack = 45;
    auto& Item = Handler.EntityManager.PromoteToTyped(BagStack, WowTypeMask::OBJECT | WowTypeMask::ITEM);
    Item.Entry = 2589;
    Item.SetField(ItemField::OWNER, PlayerGuid);
    Item.SetField(ItemField::STACK_COUNT, 2);
    Player.SetField(PlayerField::PACK_SLOT_START, BagStack);
    Handler.ItemTemplates.FindOrAdd(2589).MaxStack = 20;
    TestTrue(TEXT("The first item deposit works on the newly purchased tab without a second selection"),
        Handler.GuildBankTabLoaded[2]
        && Handler.AutoDepositGuildBankItem(2, 0, 1, 30.0) == FWowPacketHandler::EGuildBankWithdrawal::Sent
        && Sent.Last().Key == 0x03E9 && Sent.Last().Value[9] == 2);

    Handler.CloseGuildBank();
    Player.SetField(PlayerField::GUILD_ID, 43);
    Handler.ActivateGuildBank(Vault);
    auto EmptyPermissions = VaultPermissions(0, 0, 0);
    EmptyPermissions[12] = 0;
    Handler.HandlePacket(0x03FD, EmptyPermissions);
    auto EmptyBank = VaultList(0, true, 0, MAX_uint32);
    EmptyBank.SetNum(14);
    EmptyBank.Append({0, 0});
    Handler.HandlePacket(0x03E8, EmptyBank);
    Sent.Reset();
    TestTrue(TEXT("A fresh guild opens with zero tabs and can purchase the first tab for its configured price"),
        Handler.GuildBankOpen && Handler.GuildBankTabs == 0 && Handler.GetGuildBankTabCost() == 1000000
        && Handler.BuyGuildBankTab() && Sent.Num() == 2 && Sent[0].Key == 0x03EA && Sent[0].Value[8] == 0);
    auto FirstPermissions = EmptyPermissions;
    FirstPermissions[12] = 1;
    Handler.HandlePacket(0x03FD, FirstPermissions); // Only the explicit purchase readback arrives.
    TestTrue(TEXT("A permissions readback without the purchase event requests the current catalog"),
        Sent.Last().Key == 0x03E6 && Handler.IsGuildBankRefreshing());
    EmptyBank[14] = 1;
    EmptyBank.Append({0, 0});
    Handler.HandlePacket(0x03E8, EmptyBank);
    TestTrue(TEXT("The first tab arrives ready to use with the catalog and leader permissions"),
        Handler.GuildBankTabs == 1 && Handler.GuildBankTabLoaded[0] && Handler.CanViewGuildBankTab(0)
        && Handler.CanEditGuildBankTabInfo(0) && Handler.GetGuildBankTabCost() == 2500000);
    return true;
}
#endif
