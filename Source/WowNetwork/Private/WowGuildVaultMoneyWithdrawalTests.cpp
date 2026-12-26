#include "WowPacketHandler.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowGuildVaultMoneyWithdrawalTest, "WowUnreal.Network.GuildVaultMoneyWithdrawal",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

namespace
{
template <typename T> void AppendWireValue(TArray<uint8>& Data, T Value)
{
    Data.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value));
}
}

bool FWowGuildVaultMoneyWithdrawalTest::RunTest(const FString&)
{
    using EResult = FWowPacketHandler::EGuildBankMoneyWithdrawal;
    constexpr uint64 Vault = 0xF110000101000011;
    constexpr uint64 PlayerGuid = 77;

    FWowPacketHandler Handler;
    TArray<TPair<uint32, TArray<uint8>>> Sent;
    Handler.OnSendPacket.BindLambda([&](uint32 Op, const TArray<uint8>& Data) { Sent.Emplace(Op, Data); });
    Handler.EntityManager.LocalPlayerGuid = PlayerGuid;
    auto& Player = Handler.EntityManager.PromoteToTyped(PlayerGuid, WowTypeMask::PLAYER | WowTypeMask::UNIT);
    Player.SetField(PlayerField::GUILD_ID, 42);
    Player.SetField(UnitField::HEALTH, 100);
    Player.SetField(PlayerField::COINAGE, 10000);

    const auto Open = [&](uint32 Rank, uint32 Rights, uint32 DailyLimit, uint64 Balance)
    {
        Handler.CloseGuildBank();
        Player.SetField(PlayerField::GUILD_RANK, Rank);
        Handler.ActivateGuildBank(Vault);
        TArray<uint8> Permissions;
        AppendWireValue(Permissions, Rank);
        AppendWireValue(Permissions, Rights);
        AppendWireValue(Permissions, DailyLimit);
        Permissions.AddZeroed(49); // No purchased tabs and six empty tab rights/slot pairs.
        Handler.HandlePacket(WowOpcode::MSG_GUILD_PERMISSIONS, Permissions);
        TArray<uint8> List;
        AppendWireValue(List, Balance);
        List.Append({0, 0, 0, 0, 0, 1, 0, 0}); // Tab zero, full update, zero tabs and items.
        Handler.HandlePacket(WowOpcode::SMSG_GUILD_BANK_LIST, List);
        Sent.Reset();
    };
    const auto Readback = [&](uint32 Money)
    {
        TArray<uint8> Data;
        AppendWireValue(Data, Money);
        Handler.HandlePacket(0x03FE, Data);
    };
    const auto SetBankBalance = [&](const char* Balance)
    {
        TArray<uint8> Data{17, 1};
        Data.Append(reinterpret_cast<const uint8*>(Balance), 17);
        Handler.HandlePacket(WowOpcode::SMSG_GUILD_EVENT, Data);
    };

    TestTrue(TEXT("A closed vault cannot send a cash withdrawal"),
        Handler.WithdrawGuildBankMoney(1, 1.0) == EResult::Ignored && Sent.IsEmpty());
    Open(3, 0x40000, 100, 500);
    Readback(100);
    TestTrue(TEXT("Repair-only allowance is insufficient for cash withdrawals"),
        !Handler.CanWithdrawGuildBankMoney() && Handler.WithdrawGuildBankMoney(1, 2.0) == EResult::Denied
        && Sent.IsEmpty());
    Open(3, 0x80000, 0, 500);
    Readback(0);
    TestTrue(TEXT("A cash right with a zero configured daily limit still denies the write"),
        !Handler.CanWithdrawGuildBankMoney() && Handler.WithdrawGuildBankMoney(1, 3.0) == EResult::Denied
        && Sent.IsEmpty());
    Open(3, 0x80000, 100, 500);
    TestTrue(TEXT("A reopen cannot spend the prior view's allowance before the query answers"),
        Handler.WithdrawGuildBankMoney(1, 4.0) == EResult::Ignored && Sent.IsEmpty());
    Readback(50);
    TestTrue(TEXT("The current copper allowance controls the write, independent of the configured daily limit"),
        Handler.CanWithdrawGuildBankMoney() && Handler.GetGuildBankWithdrawMoney() == 50
        && Handler.WithdrawGuildBankMoney(51, 5.0) == EResult::LimitReached && Sent.IsEmpty());
    TestTrue(TEXT("The exact allowance sends an independent 03ED payload and an ordered allowance query"),
        Handler.WithdrawGuildBankMoney(50, 5.0) == EResult::Sent && Sent.Num() == 2
        && Sent[0].Key == 0x03ED && Sent[0].Value == TArray<uint8>({0x11,0,0,1,1,0,0x10,0xF1,50,0,0,0})
        && Sent[1].Key == 0x03FE && Sent[1].Value.IsEmpty());
    TestTrue(TEXT("The wallet and shared balance are not credited optimistically and a duplicate is ignored"),
        Player.GetField(PlayerField::COINAGE) == 10000 && Handler.GuildBankMoney == 500
        && Handler.WithdrawGuildBankMoney(50, 5.1) == EResult::Ignored && Sent.Num() == 2);
    SetBankBalance("00000000000001C2");
    Readback(0);
    TestTrue(TEXT("Balance and allowance packets alone do not release an in-flight withdrawal"),
        Handler.GuildBankMoney == 450 && Handler.GetGuildBankWithdrawMoney() == 0
        && !Handler.PollGuildBankMoneyWithdrawalUnconfirmed(5.2)
        && Handler.WithdrawGuildBankMoney(1, 5.3) == EResult::Ignored);
    Player.SetField(PlayerField::COINAGE, 10050);
    TestTrue(TEXT("After the wallet confirms, a new attempt sees the exhausted allowance"),
        !Handler.PollGuildBankMoneyWithdrawalUnconfirmed(5.4)
        && Handler.WithdrawGuildBankMoney(1, 5.5) == EResult::LimitReached && Sent.Num() == 2);

    Open(0, 0, 0, 10);
    Readback(MAX_uint32);
    TestTrue(TEXT("The leader has unlimited rank allowance and is still constrained by the vault balance"),
        Handler.CanWithdrawGuildBankMoney() && Handler.GetGuildBankWithdrawMoney() == -1
        && Handler.WithdrawGuildBankMoney(11, 6.0) == EResult::InsufficientFunds && Sent.IsEmpty());
    Player.SetField(PlayerField::COINAGE, 0x7FFFFFF8);
    TestTrue(TEXT("AzerothCore's strict wallet cap rejects one copper beyond the highest valid total"),
        Handler.WithdrawGuildBankMoney(6, 6.1) == EResult::WalletFull && Sent.IsEmpty());
    TestTrue(TEXT("The exact wallet headroom is a valid withdrawal"),
        Handler.WithdrawGuildBankMoney(5, 6.2) == EResult::Sent && Sent.Num() == 2);
    Readback(MAX_uint32);
    TestTrue(TEXT("A readback without a balance event leaves the request pending while replies are arriving"),
        !Handler.PollGuildBankMoneyWithdrawalUnconfirmed(6.3) && Handler.WithdrawGuildBankMoney(5, 6.4) == EResult::Ignored);
    TestTrue(TEXT("A silent refusal reports once, with balances unchanged and no automatic resend"),
        Handler.PollGuildBankMoneyWithdrawalUnconfirmed(8.7) && !Handler.PollGuildBankMoneyWithdrawalUnconfirmed(8.8)
        && Handler.GuildBankOpen && Handler.GuildBankMoney == 10
        && Player.GetField(PlayerField::COINAGE) == 0x7FFFFFF8 && Sent.Num() == 2);
    TestTrue(TEXT("Only a new confirmation starts another withdrawal"),
        Handler.WithdrawGuildBankMoney(5, 9.0) == EResult::Sent && Sent.Num() == 4);
    SetBankBalance("0000000000000005");
    Readback(MAX_uint32);
    TestTrue(TEXT("A shared balance change with no personal credit times out and invalidates the old vault view"),
        !Handler.PollGuildBankMoneyWithdrawalUnconfirmed(9.5) && Handler.PollGuildBankMoneyWithdrawalUnconfirmed(19.0)
        && !Handler.GuildBankOpen && !Handler.PollGuildBankMoneyWithdrawalUnconfirmed(19.5) && Sent.Num() == 4);

    const auto WalletUpdate = [&](uint32 Copper)
    {
        constexpr uint16 Index = PlayerField::COINAGE;
        TArray<uint8> Data{1,0,0,0, 0,1,uint8(PlayerGuid), uint8(Index / 32 + 1)};
        Data.AddZeroed((Index / 32) * 4);
        AppendWireValue(Data, uint32(1) << (Index % 32));
        AppendWireValue(Data, Copper);
        Handler.HandlePacket(WowOpcode::SMSG_UPDATE_OBJECT, Data);
    };
    Open(0, 0, 0, 500);
    Readback(MAX_uint32);
    WalletUpdate(1000);
    TestTrue(TEXT("Leader starts the withdrawal after a wallet values packet"), Player.GetField(PlayerField::COINAGE) == 1000 &&
        Handler.WithdrawGuildBankMoney(50, 20.0) == EResult::Sent);
    SetBankBalance("0000000000000205"); // Another member adds 17 copper before our withdrawal.
    Readback(MAX_uint32);
    WalletUpdate(1050);
    WalletUpdate(1072);
    TestTrue(TEXT("The exact wallet credit and an unrelated shared balance event hold the write slot"),
        !Handler.PollGuildBankMoneyWithdrawalUnconfirmed(22.5) && Handler.WithdrawGuildBankMoney(50, 22.6) == EResult::Ignored);
    SetBankBalance("00000000000001D3"); // 517 - 50, our debit.
    SetBankBalance("00000000000001F4"); // Another member adds 33 copper before the HUD tick.
    TestTrue(TEXT("An intervening reward before polling preserves the exact credit without retrying"),
        !Handler.PollGuildBankMoneyWithdrawalUnconfirmed(31.0) && Handler.GuildBankOpen && Sent.Num() == 2);

    using EDeposit = FWowPacketHandler::EGuildBankDeposit;
    TestTrue(TEXT("A new deposit can start after credit"), Handler.DepositGuildBankMoney(50, 32.0) == EDeposit::Sent);
    WalletUpdate(1022);
    SetBankBalance("0000000000000205"); // Another member adds 17 copper, not our 50.
    TestTrue(TEXT("Even the exact expected wallet cannot settle a deposit without a matching bank credit"),
        !Handler.PollGuildBankDepositUnconfirmed(32.5) && Handler.DepositGuildBankMoney(50, 32.5) == EDeposit::Ignored &&
        Sent.Num() == 3);
    WalletUpdate(1050);
    SetBankBalance("0000000000000237"); // 517 + 50, our credit.
    SetBankBalance("0000000000000226"); // Another member withdraws 17 copper before the HUD tick.
    TestTrue(TEXT("The matching shared credit confirms the separate debit after another reward"),
        !Handler.PollGuildBankDepositUnconfirmed(43.0) && Handler.GuildBankOpen && Sent.Num() == 3);

    Open(3, 0x80000, 140, 500);
    Readback(140);
    TestTrue(TEXT("Member starts limited withdrawal"), Handler.WithdrawGuildBankMoney(50, 44.0) == EResult::Sent);
    Readback(90);
    TestTrue(TEXT("The exact allowance received first waits for the remaining observations"),
        !Handler.PollGuildBankMoneyWithdrawalUnconfirmed(46.1) && Handler.WithdrawGuildBankMoney(50, 46.2) == EResult::Ignored);
    SetBankBalance("00000000000001C2");
    TestTrue(TEXT("Balance and allowance still wait for the late wallet packet"),
        !Handler.PollGuildBankMoneyWithdrawalUnconfirmed(46.3) && Handler.WithdrawGuildBankMoney(50, 46.4) == EResult::Ignored);
    WalletUpdate(1120);
    TestTrue(TEXT("A coalesced wallet amount requires a matching personal allowance change and bank event"),
        !Handler.PollGuildBankMoneyWithdrawalUnconfirmed(55.0) && Handler.GuildBankOpen && Sent.Num() == 2);

    TestTrue(TEXT("Start a final limited withdrawal"), Handler.WithdrawGuildBankMoney(50, 56.0) == EResult::Sent);
    SetBankBalance("0000000000000190");
    Readback(90);
    WalletUpdate(1170);
    TestTrue(TEXT("Even exact wallet and balance deltas do not release an unchanged finite allowance"),
        !Handler.PollGuildBankMoneyWithdrawalUnconfirmed(56.5) && Handler.WithdrawGuildBankMoney(50, 56.6) == EResult::Ignored &&
        Handler.PollGuildBankMoneyWithdrawalUnconfirmed(67.0) && !Handler.GuildBankOpen && Sent.Num() == 4);
    Open(3, 0x80000, 140, 500);
    Readback(140);
    WalletUpdate(10000);
    TestTrue(TEXT("Issue a withdrawal before the next HUD update"), Handler.WithdrawGuildBankMoney(123, 70.0) == EResult::Sent);
    SetBankBalance("0000000000000179"); // 377
    Readback(17);
    TestTrue(TEXT("A missing wallet update still blocks a fast deposit"),
        Handler.DepositGuildBankMoney(157, 70.01) == EDeposit::Ignored && Sent.Num() == 2);
    WalletUpdate(10140); // Credit and an unrelated reward in the same update.
    TestTrue(TEXT("A second withdrawal can follow complete confirmation without a HUD tick"),
        Handler.WithdrawGuildBankMoney(17, 70.02) == EResult::Sent && Sent.Num() == 4);
    SetBankBalance("0000000000000168"); // 360
    WalletUpdate(10157);
    TestTrue(TEXT("A missing allowance still blocks a fast deposit"),
        Handler.DepositGuildBankMoney(157, 70.03) == EDeposit::Ignored && Sent.Num() == 4);
    Readback(0);
    TestTrue(TEXT("Enter submits the next deposit once before polling"),
        Handler.DepositGuildBankMoney(157, 70.04) == EDeposit::Sent &&
        Handler.DepositGuildBankMoney(157, 70.05) == EDeposit::Ignored && Sent.Num() == 5);
    WalletUpdate(10000);
    TestTrue(TEXT("An unmatched debit cannot release another operation"),
        Handler.WithdrawGuildBankMoney(1, 70.06) == EResult::Ignored);
    SetBankBalance("0000000000000205"); // 517
    TestTrue(TEXT("After the bank credit the next click sees the real zero allowance without polling"),
        Handler.WithdrawGuildBankMoney(1, 70.07) == EResult::LimitReached && Sent.Num() == 5);
    return true;
}
#endif
