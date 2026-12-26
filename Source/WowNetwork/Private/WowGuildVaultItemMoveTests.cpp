#include "WowPacketHandler.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowGuildVaultItemMoveTest, "WowUnreal.Network.GuildVaultItemMove",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

namespace
{
constexpr uint64 Banker = 0xF110000101000011;
constexpr uint32 Wool = 2592;
constexpr uint8 SourceSlot = 13;
constexpr uint8 DepositSlot = 14;

template <typename T> void AppendWireValue(TArray<uint8>& Data, T Value)
{
    Data.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value));
}

TArray<uint8> ItemMovePermissions(uint32 Rights)
{
    TArray<uint8> Data;
    AppendWireValue(Data, uint32(3)); // Rank.
    Data.AddZeroed(8); // Guild rights and money allowance.
    Data.Add(1); // One bank tab.
    AppendWireValue(Data, Rights);
    AppendWireValue(Data, uint32(3));
    Data.AddZeroed(40); // Five unused tabs.
    return Data;
}

TArray<uint8> ItemMoveVaultList(bool bFull, uint32 Remaining, uint8 Slot, uint32 Count)
{
    TArray<uint8> Data;
    AppendWireValue(Data, uint64(0)); // Bank balance.
    Data.Add(0); // Tab.
    AppendWireValue(Data, Remaining);
    Data.Add(bFull);
    if (bFull) Data.Append({1, 'T', 0, 'i', 0});
    Data.Append({1, Slot});
    AppendWireValue(Data, Wool);
    Data.AddZeroed(8); // Flags and property.
    AppendWireValue(Data, Count);
    Data.AddZeroed(6); // Permanent enchant, charges and socket count.
    return Data;
}
}

bool FWowGuildVaultItemMoveTest::RunTest(const FString&)
{
    using EResult = FWowPacketHandler::EGuildBankWithdrawal;
    constexpr uint8 PlayerGuid = 77;
    constexpr uint8 BackpackStack = 17;
    constexpr uint8 OtherStack = 18;
    constexpr uint8 BagGuid = 25;
    constexpr uint8 BagStack = 26;
    FWowPacketHandler Handler;
    TArray<TArray<uint8>> Moves;
    Handler.OnSendPacket.BindLambda([&](uint32 Op, const TArray<uint8>& Data)
    {
        if (Op == 0x03E9) Moves.Add(Data);
    });
    Handler.EntityManager.LocalPlayerGuid = PlayerGuid;
    auto& Player = Handler.EntityManager.PromoteToTyped(PlayerGuid, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Player.SetField(PlayerField::GUILD_ID, 42);
    Player.SetField(PlayerField::GUILD_RANK, 3);
    Handler.ItemTemplates.FindOrAdd(Wool).MaxStack = 20;

    const auto AddStack = [&](uint8 Guid, uint32 Count)
    {
        auto& Item = Handler.EntityManager.PromoteToTyped(Guid, WowTypeMask::OBJECT | WowTypeMask::ITEM);
        Item.Entry = Wool;
        Item.SetField(ItemField::OWNER, PlayerGuid);
        Item.SetField(ItemField::STACK_COUNT, Count);
    };
    AddStack(BackpackStack, 2);
    AddStack(OtherStack, 2);
    AddStack(BagStack, 8);
    Player.SetField(PlayerField::PACK_SLOT_START + 2, BackpackStack);
    Player.SetField(PlayerField::PACK_SLOT_START + 4, OtherStack);
    Player.SetField(PlayerField::INV_SLOT_BAG_1 + 6, BagGuid);
    auto& Bag = Handler.EntityManager.PromoteToTyped(BagGuid, WowTypeMask::OBJECT | WowTypeMask::ITEM | WowTypeMask::CONTAINER);
    Bag.SetField(ContainerField::NUM_SLOTS, 8);
    Bag.SetField(ContainerField::SLOT_1 + 4, BagStack);

    const auto Open = [&](uint32 Rights, uint32 Allowance)
    {
        Handler.CloseGuildBank();
        Handler.ActivateGuildBank(Banker);
        Handler.HandlePacket(WowOpcode::MSG_GUILD_PERMISSIONS, ItemMovePermissions(Rights));
        Handler.HandlePacket(WowOpcode::SMSG_GUILD_BANK_LIST, ItemMoveVaultList(true, Allowance, SourceSlot, 7));
    };
    const auto SetCount = [&](uint8 Guid, uint8 Count)
    {
        Handler.HandlePacket(WowOpcode::SMSG_UPDATE_OBJECT, {1,0,0,0, 0,1,Guid, 1,0,0x40,0,0, Count,0,0,0});
    };

    Open(1, 3);
    TestTrue(TEXT("View-only access cannot deposit into a visible empty slot"),
        Handler.DepositGuildBankItemFromBag(0, DepositSlot, 4, 3, 3, 1.0) == EResult::Denied && Moves.IsEmpty());
    TestTrue(TEXT("An oversized split and addresses outside carried inventory send no move"),
        Handler.WithdrawGuildBankItemToBag(0, SourceSlot, 0, 2, 8, 1.0) == EResult::Ignored &&
        Handler.WithdrawGuildBankItemToBag(0, SourceSlot, 0, 17, 4, 1.0) == EResult::InvalidDestination &&
        Handler.WithdrawGuildBankItemToBag(0, SourceSlot, 5, 1, 4, 1.0) == EResult::InvalidDestination && Moves.IsEmpty());
    Handler.ItemTemplates.FindChecked(Wool).MaxStack = 5;
    TestTrue(TEXT("A destination holding two items cannot accept four into a five-item stack"),
        Handler.WithdrawGuildBankItemToBag(0, SourceSlot, 0, 2, 4, 1.0) == EResult::InvalidDestination && Moves.IsEmpty());
    Handler.ItemTemplates.FindChecked(Wool).MaxStack = 20;
    TestTrue(TEXT("A four-item split selects backpack wire slot 24"),
        Handler.WithdrawGuildBankItemToBag(0, SourceSlot, 0, 2, 4, 2.0) == EResult::Sent && Moves.Num() == 1 &&
        Moves[0] == TArray<uint8>({0x11,0,0,1,1,0,0x10,0xF1, 0,0,13, 0x20,0x0A,0,0, 0,255,24,1, 4,0,0,0}));
    TestTrue(TEXT("The transfer locks precisely the source bank slot and selected bag slot"),
        Handler.IsGuildBankItemLocked(0, SourceSlot) && Handler.IsGuildBankBagSlotLocked(0, 2) &&
        !Handler.IsGuildBankItemLocked(0, DepositSlot) && !Handler.IsGuildBankBagSlotLocked(0, 3));
    Handler.HandlePacket(WowOpcode::SMSG_GUILD_BANK_LIST, ItemMoveVaultList(false, 2, SourceSlot, 3));
    SetCount(OtherStack, 6);
    TestTrue(TEXT("The vault decrease and a matching quantity in another bag slot cannot confirm the split"),
        Handler.IsGuildBankItemLocked(0, SourceSlot) && Handler.GuildBankRemainingWithdraw[0] == 2 &&
        Handler.WithdrawGuildBankItem(0, SourceSlot, 3.0) == EResult::Ignored && Moves.Num() == 1);
    SetCount(BackpackStack, 6);
    TestTrue(TEXT("A matching authoritative selected-slot update completes the withdrawal"),
        !Handler.IsGuildBankItemLocked(0, SourceSlot) && !Handler.IsGuildBankBagSlotLocked(0, 2));

    Open(3, 0);
    TestTrue(TEXT("Deposit rights with no withdrawals can place a three-item split from equipped bag four into the bank"),
        Handler.DepositGuildBankItemFromBag(0, DepositSlot, 4, 3, 3, 4.0) == EResult::Sent && Moves.Num() == 2 &&
        Moves[1] == TArray<uint8>({0x11,0,0,1,1,0,0x10,0xF1, 0,0,14, 0,0,0,0, 0,22,2,0, 3,0,0,0}));
    SetCount(BagStack, 5);
    Handler.HandlePacket(WowOpcode::SMSG_GUILD_BANK_LIST, ItemMoveVaultList(false, 0, DepositSlot, 4));
    TestTrue(TEXT("A changed vault slot with the wrong count leaves the deposit pending"),
        Handler.IsGuildBankItemLocked(0, DepositSlot) && Handler.IsGuildBankBagSlotLocked(4, 3));
    Handler.HandlePacket(WowOpcode::SMSG_GUILD_BANK_LIST, ItemMoveVaultList(false, 0, DepositSlot, 3));
    TestTrue(TEXT("The expected source and destination counts confirm the deposit without spending an allowance"),
        !Handler.IsGuildBankItemLocked(0, DepositSlot) && !Handler.IsGuildBankBagSlotLocked(4, 3) &&
        Handler.GuildBankItems[0].FindRef(DepositSlot).Count == 3 && Handler.GuildBankRemainingWithdraw[0] == 0);

    auto* Carried = Handler.EntityManager.FindItem(BagStack);
    if (!TestNotNull(TEXT("The deposit source remains in its bag"), Carried)) return false;
    Carried->SetField(ItemField::FLAGS, 1);
    TestTrue(TEXT("A bound item cannot be deposited into an empty slot"),
        Handler.DepositGuildBankItemFromBag(0, DepositSlot + 1, 4, 3, 0, 5.0) == EResult::Ignored && Moves.Num() == 2);
    Carried->SetField(ItemField::FLAGS, 0);
    for (const uint32 Reason : {0u, 1u, 2u, 3u, 4u, 5u})
    {
        Carried->SetField(ItemField::FLAGS, Reason == 0 ? 8u : 0u);
        Carried->SetField(ItemField::DURATION, Reason == 1 ? 1800u : 0u);
        auto& Template = Handler.ItemTemplates.FindChecked(Wool);
        Template.Flags = Reason == 2 ? 2u : Reason == 3 ? 0x10000u : 0u;
        Template.DurationSeconds = Reason == 3 ? 1800u : 0u;
        Template.RestrictedArea = Reason == 4 ? 12u : 0u;
        Template.RestrictedMap = Reason == 5 ? 369u : 0u;
        const TCHAR* Message = Handler.GuildBankDepositItemError(*Carried);
        TestTrue(TEXT("Wrapped, temporary or location-restricted items do not reach the server or acquire a lock"),
            Message && FString(Message) == (Reason == 0 ? TEXT("ERR_GUILD_BANK_WRAPPED_ITEM") : TEXT("ERR_GUILD_BANK_CONJURED_ITEM"))
            && Handler.DepositGuildBankItemFromBag(0, DepositSlot + 1, 4, 3, 0, 5.0) == EResult::Ignored
            && Moves.Num() == 2 && !Handler.IsGuildBankBagSlotLocked(4, 3));
    }
    Handler.ItemTemplates.Remove(Wool);
    TestTrue(TEXT("An uncached source cannot bypass template restrictions or acquire a lock"),
        Handler.DepositGuildBankItemFromBag(0, DepositSlot + 1, 4, 3, 0, 5.0) == EResult::Ignored &&
        Moves.Num() == 2 && !Handler.IsGuildBankBagSlotLocked(4, 3));
    Handler.ItemTemplates.FindOrAdd(Wool).MaxStack = 20;
    Handler.HandlePacket(WowOpcode::SMSG_GUILD_BANK_LIST, ItemMoveVaultList(false, 0, DepositSlot, 18));
    TestTrue(TEXT("An invalid source count cannot become valid by shrinking it to the destination's remaining space"),
        Handler.DepositGuildBankItemFromBag(0, DepositSlot, 4, 3, 6, 6.0) == EResult::Ignored && Moves.Num() == 2);
    TestTrue(TEXT("Dropping a five-item stack onto eighteen of twenty deposits exactly two"),
        Handler.DepositGuildBankItemFromBag(0, DepositSlot, 4, 3, 0, 6.0) == EResult::Sent && Moves.Num() == 3 &&
        Moves[2] == TArray<uint8>({0x11,0,0,1,1,0,0x10,0xF1, 0,0,14, 0x20,0x0A,0,0, 0,22,2,0, 2,0,0,0}));
    SetCount(BagStack, 3);
    Handler.HandlePacket(WowOpcode::SMSG_GUILD_BANK_LIST, ItemMoveVaultList(false, 0, DepositSlot, 20));
    TestTrue(TEXT("The clamped transfer confirms against three carried and twenty deposited"),
        !Handler.IsGuildBankItemLocked(0, DepositSlot) && !Handler.IsGuildBankBagSlotLocked(4, 3));
    TestTrue(TEXT("A full bank stack declines a further deposit without a packet"),
        Handler.DepositGuildBankItemFromBag(0, DepositSlot, 4, 3, 1, 7.0) == EResult::InvalidDestination && Moves.Num() == 3);

    TArray<TPair<int32, int32>> Refreshes;
    Handler.OnPlayerInventoryUpdate.AddLambda([&]
    {
        Refreshes.Emplace(Handler.EntityManager.FindItem(BackpackStack)->GetStackCount(), Carried->GetStackCount());
    });
    const TArray<uint8> Merge = {2,0,0,0,
        0,1,BackpackStack, 1,0,0x40,0,0, 5,0,0,0,
        0,1,BagStack,      1,0,0x40,0,0, 4,0,0,0};
    Handler.HandlePacket(WowOpcode::SMSG_UPDATE_OBJECT, Merge);
    TestTrue(TEXT("One packet changing two stack counts refreshes the UI once with both final values"),
        Refreshes.Num() == 1 && Refreshes[0].Key == 5 && Refreshes[0].Value == 4);
    Handler.HandlePacket(WowOpcode::SMSG_UPDATE_OBJECT, Merge);
    Handler.EntityManager.FindItem(OtherStack)->SetField(ItemField::OWNER, PlayerGuid + 1);
    SetCount(OtherStack, 2);
    TestEqual(TEXT("Repeated values and foreign inventory leave the local bags alone"), Refreshes.Num(), 1);
    Bag.SetField(ItemField::OWNER, PlayerGuid);
    constexpr uint16 Slot = ContainerField::SLOT_1 + 4;
    TArray<uint8> EmptyBagSlot = {1,0,0,0, 0,1,BagGuid, uint8(Slot / 32 + 1)};
    EmptyBagSlot.AddZeroed((Slot / 32) * 4);
    AppendWireValue(EmptyBagSlot, uint32(1) << (Slot % 32));
    AppendWireValue(EmptyBagSlot, uint32(0));
    Handler.HandlePacket(WowOpcode::SMSG_UPDATE_OBJECT, EmptyBagSlot);
    TestTrue(TEXT("An equipped bag slot can change without a player field update"),
        Refreshes.Num() == 2 && Bag.GetField64(Slot) == 0);

    using EFailure = FWowPacketHandler::EGuildBankWithdrawalFailure;
    Bag.SetField(Slot, BagStack);
    Open(1, 0);
    TestTrue(TEXT("Auto-deposit requires put rights even when the tab is visible"),
        Handler.AutoDepositGuildBankItem(0, 4, 3, 10.0) == EResult::Denied && Moves.Num() == 3);
    Open(3, 0);
    for (uint8 Index = 0; Index < FWowPacketHandler::GuildBankMaxSlots; ++Index)
    {
        auto& Stack = Handler.GuildBankItems[0].FindOrAdd(Index);
        Stack.ItemId = Wool;
        Stack.Count = 20;
    }
    Handler.GuildBankItems[0].FindChecked(SourceSlot).Count = 18;
    TestTrue(TEXT("A full tab with only two units of merge space cannot take the whole four-item stack"),
        Handler.AutoDepositGuildBankItem(0, 4, 3, 10.0) == EResult::InvalidDestination && Moves.Num() == 3);
    Open(3, 0);
    Handler.HandlePacket(WowOpcode::SMSG_GUILD_BANK_LIST, ItemMoveVaultList(false, 0, SourceSlot, 18));
    TestTrue(TEXT("Auto-deposit uses destination 255, zero bank entry and zero split size"),
        Handler.AutoDepositGuildBankItem(0, 4, 3, 11.0) == EResult::Sent && Moves.Num() == 4
        && Moves.Last() == TArray<uint8>({0x11,0,0,1,1,0,0x10,0xF1, 0,0,255, 0,0,0,0, 0,22,2,0, 0,0,0,0}));
    TestTrue(TEXT("The source bag slot locks and duplicate writes are blocked"),
        Handler.IsGuildBankBagSlotLocked(4, 3) && Handler.AutoDepositGuildBankItem(0, 4, 3, 11.1) == EResult::Ignored
        && Moves.Num() == 4 && Bag.GetField64(Slot) == BagStack);
    Handler.HandlePacket(WowOpcode::SMSG_GUILD_BANK_LIST, ItemMoveVaultList(false, 0, SourceSlot, 20));
    Handler.HandlePacket(WowOpcode::SMSG_UPDATE_OBJECT, EmptyBagSlot);
    TestTrue(TEXT("An emptied bag slot and a partial bank increase cannot confirm the transfer"),
        Handler.IsGuildBankBagSlotLocked(4, 3));
    Handler.HandlePacket(WowOpcode::SMSG_GUILD_BANK_LIST, ItemMoveVaultList(false, 0, DepositSlot, 2));
    TestTrue(TEXT("The summed increase across the merged and new bank stacks completes the deposit"),
        !Handler.IsGuildBankBagSlotLocked(4, 3) && Handler.GuildBankRemainingWithdraw[0] == 0
        && Handler.PollGuildBankWithdrawalFailure(11.2) == EFailure::None);

    Bag.SetField(Slot, BagStack);
    Open(3, 0);
    TestTrue(TEXT("A fresh explicit action starts another deposit"),
        Handler.AutoDepositGuildBankItem(0, 4, 3, 12.0) == EResult::Sent && Moves.Num() == 5);
    TestTrue(TEXT("A quiet server triggers readback and leaves the source locked"),
        Handler.PollGuildBankWithdrawalFailure(14.0) == EFailure::None && Handler.IsGuildBankBagSlotLocked(4, 3));
    Handler.HandlePacket(WowOpcode::SMSG_GUILD_BANK_LIST, ItemMoveVaultList(true, 0, SourceSlot, 7));
    TestTrue(TEXT("An unchanged full readback reports one failure without replaying the deposit"),
        Handler.PollGuildBankWithdrawalFailure(14.1) == EFailure::Unconfirmed && !Handler.IsGuildBankBagSlotLocked(4, 3)
        && Handler.PollGuildBankWithdrawalFailure(14.2) == EFailure::None && Moves.Num() == 5 && Bag.GetField64(Slot) == BagStack);
    return true;
}
#endif
