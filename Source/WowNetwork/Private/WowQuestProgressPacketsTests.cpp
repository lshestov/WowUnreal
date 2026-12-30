#include "WowPacketHandler.h"
#include "WowOpcodes.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowQuestProgressPackets, "WowUnreal.Network.QuestProgressPackets",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowQuestProgressPackets::RunTest(const FString&)
{
    FWowPacketHandler Handler;
    int32 Requests = 0;
    Handler.OnSendPacket.BindLambda([&](uint32 Opcode, const TArray<uint8>& Body)
    {
        ++Requests;
        TestEqual(TEXT("Query uses opcode 0x0500"), Opcode, 0x0500u);
        TestTrue(TEXT("Query has no fields"), Body.IsEmpty());
    });
    Handler.QueryCompletedQuests();
    TestEqual(TEXT("One query sent"), Requests, 1);

    int32 Updates = 0;
    Handler.OnQuestQueryComplete.AddLambda([&] { ++Updates; });
    Handler.HandlePacket(0x0501, {2,0,0,0, 62,0,0,0, 0xfc,0x30,0,0});
    TestEqual(TEXT("Two 32-bit completed IDs"), Handler.CompletedQuests.Num(), 2);
    TestTrue(TEXT("Both quest IDs are retained"), Handler.CompletedQuests.Contains(62) && Handler.CompletedQuests.Contains(12540));
    Handler.HandlePacket(0x0501, {2,0,0,0, 62,0,0,0});
    Handler.HandlePacket(0x0501, {0xff,0xff,0xff,0xff});
    Handler.HandlePacket(0x0501, {0,0,0,0, 1});
    Handler.HandlePacket(0x0501, {1,0,0,0, 0,0,0,0});
    TestEqual(TEXT("Malformed responses preserve the complete snapshot"), Handler.CompletedQuests.Num(), 2);
    TestEqual(TEXT("Malformed responses do not fire a completion event"), Updates, 1);
    Handler.HandlePacket(0x0501, {0,0,0,0});
    TestEqual(TEXT("An empty reply replaces stale results"), Handler.CompletedQuests.Num(), 0);
    TestEqual(TEXT("An empty reply still fires a completion event"), Updates, 2);

    int32 FullLog = 0;
    int32 Invalid = 0;
    int32 Failed = 0;
    Handler.OnQuestLogFull.AddLambda([&] { ++FullLog; });
    Handler.OnQuestInvalid.AddLambda([&](uint32 Reason)
    {
        ++Invalid;
        TestEqual(TEXT("Reason is a complete uint32"), Reason, 29u);
    });
    Handler.OnQuestFailed.AddLambda([&](uint32 Quest, uint32 Reason)
    {
        ++Failed;
        TestEqual(TEXT("Failed quest ID"), Quest, 62u);
        TestEqual(TEXT("Failure reason follows quest ID"), Reason, 50u);
    });
    Handler.HandlePacket(0x0195, {0});
    Handler.HandlePacket(0x0195, {});
    Handler.HandlePacket(0x018f, {29,0,0});
    Handler.HandlePacket(0x018f, {29,0,0,0});
    Handler.HandlePacket(0x0192, {62,0,0,0, 50,0,0});
    Handler.HandlePacket(0x0192, {62,0,0,0, 50,0,0,0});
    TestEqual(TEXT("One empty full log notice"), FullLog, 1);
    TestEqual(TEXT("One full invalid notice"), Invalid, 1);
    TestEqual(TEXT("One full failure notice"), Failed, 1);

    Handler.QuestLog.AddDefaulted_GetRef().QuestId = 62;
    Handler.QuestLog.AddDefaulted_GetRef().QuestId = 100;
    int32 Timers = 0;
    int32 LogChanges = 0;
    Handler.OnQuestTimerFailed.AddLambda([&](uint32 Quest)
    {
        ++Timers;
        TestEqual(TEXT("Only the matching quest's timer expired"), Quest, 62u);
    });
    Handler.OnQuestLogChanged.AddLambda([&] { ++LogChanges; });
    Handler.HandlePacket(0x0197, {100,0,0});
    Handler.HandlePacket(0x0197, {62,0,0,0});
    Handler.HandlePacket(0x0197, {62,0,0,0});
    Handler.HandlePacket(0x0198, {62,0,0,0});
    TestTrue(TEXT("The selected quest stays failed"), Handler.QuestLog[0].bTimerExpired && Handler.QuestLog[0].State == 2u);
    TestEqual(TEXT("A different quest remains active"), Handler.QuestLog[1].State, 0u);
    TestEqual(TEXT("The repeated expiry is ignored"), Timers, 1);
    TestEqual(TEXT("Only the expiry changes the journal"), LogChanges, 1);

    // The realm does not change player quest fields on every partial item pickup.
    Handler.EntityManager.LocalPlayerGuid = 77;
    Handler.QuestTemplates.FindOrAdd(100).ItemId[0] = 1528;
    auto& Stack = Handler.EntityManager.PromoteToTyped(17, WowTypeMask::OBJECT | WowTypeMask::ITEM);
    Stack.Entry = 1528;
    Stack.SetField(ItemField::OWNER, 77);
    Stack.SetField(ItemField::STACK_COUNT, 1);
    const TArray<uint8> TwoItems = {1,0,0,0, 0,1,17, 1,0,0x40,0,0, 2,0,0,0};
    Handler.HandlePacket(WowOpcode::SMSG_UPDATE_OBJECT, TwoItems);
    TestEqual(TEXT("An owned objective stack refreshes the tracker"), LogChanges, 2);
    Handler.HandlePacket(WowOpcode::SMSG_UPDATE_OBJECT, TwoItems);
    TestEqual(TEXT("An unchanged stack does not fire twice"), LogChanges, 2);
    Handler.HandlePacket(WowOpcode::SMSG_DESTROY_OBJECT, {17,0,0,0,0,0,0,0,0});
    TestEqual(TEXT("Removing the last stack refreshes the tracker"), LogChanges, 3);

    // A cold query for the use spell can be the last missing piece of a tracker button.
    auto& Quest = Handler.QuestTemplates.FindChecked(100);
    Quest.ObjectiveSourceItemId[1] = 35127;
    TArray<uint8> Query{0x37,0x89,0,0};
    Query.AddZeroed(12);
    const ANSICHAR Name[] = "Pile of Fake Furs";
    Query.Append(reinterpret_cast<const uint8*>(Name), UE_ARRAY_COUNT(Name));
    Query.AddZeroed(3 + 88 + 72); // alternate names, zero stats, damage through ranged modifier
    Query.Append({0x05,0xb4,0,0}); // spell 46085, trigger 0
    Query.AddZeroed(5 * 24 - 4 + 4 + 1 + 116);
    Handler.HandlePacket(WowOpcode::SMSG_ITEM_QUERY_SINGLE_RESPONSE, Query);
    TestEqual(TEXT("An unflagged objective source does not refresh the tracker"), LogChanges, 3);
    Quest.Flags |= FWowQuestTemplate::DisplayItemInTrackerFlag;
    Handler.ItemTemplates.Remove(35127);
    Handler.HandlePacket(WowOpcode::SMSG_ITEM_QUERY_SINGLE_RESPONSE, Query);
    TestEqual(TEXT("A late response for a displayed objective source refreshes the tracker"), LogChanges, 4);
    Quest.Flags = 0;
    Quest.SourceItemId = 35127;
    Handler.ItemTemplates.Remove(35127);
    Handler.HandlePacket(WowOpcode::SMSG_ITEM_QUERY_SINGLE_RESPONSE, Query);
    TestEqual(TEXT("A primary quest source works without the display flag"), LogChanges, 5);
    auto& Source = Handler.EntityManager.PromoteToTyped(17, WowTypeMask::OBJECT | WowTypeMask::ITEM);
    Source.Entry = 35127;
    Source.SetField(ItemField::OWNER, 77);
    Handler.HandlePacket(WowOpcode::SMSG_DESTROY_OBJECT, {17,0,0,0,0,0,0,0,0});
    TestEqual(TEXT("Losing the source item removes the button even without an item objective"), LogChanges, 6);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowQuestObjectiveFieldRefresh, "WowUnreal.Network.QuestObjectiveFieldRefresh",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowQuestObjectiveFieldRefresh::RunTest(const FString&)
{
    FWowPacketHandler Handler;
    constexpr uint8 Guid = 77;
    constexpr uint16 QuestSlot = PlayerField::BASE + 0x000A;
    Handler.EntityManager.LocalPlayerGuid = Guid;
    auto& Player = Handler.EntityManager.PromoteToTyped(Guid, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Player.SetField(QuestSlot, 905);
    Handler.RefreshQuestLog();
    TArray<uint64> NotifiedCounts;
    Handler.OnQuestLogChanged.AddLambda([&]
    {
        NotifiedCounts.Add(Handler.EntityManager.GetLocalPlayer()->GetField64(QuestSlot + 2));
    });

    const auto ApplyField = [&Handler, Guid](uint16 Index, uint32 Value)
    {
        TArray<uint8> Packet{1,0,0,0, 0,1,Guid}; // one VALUES block with a packed GUID
        const uint8 Words = uint8(Index / 32 + 1);
        Packet.Add(Words);
        const int32 MaskOffset = Packet.AddZeroed(Words * 4);
        Packet[MaskOffset + Index / 8] = uint8(1u << (Index % 8));
        for (int32 Byte = 0; Byte < 4; ++Byte) Packet.Add(uint8(Value >> (Byte * 8)));
        Handler.HandlePacket(WowOpcode::SMSG_UPDATE_OBJECT, Packet);
    };

    Handler.HandlePacket(WowOpcode::SMSG_QUEST_UPDATE_ADD_KILL,
        {0x89,0x03,0,0, 0xfa,0x1a,0,0x80, 1,0,0,0, 1,0,0,0, 0,0,0,0,0,0,0,0});
    TestTrue(TEXT("The objective notice precedes the authoritative player field"), NotifiedCounts == TArray<uint64>{0});
    ApplyField(QuestSlot + 2, 1);
    TestTrue(TEXT("Updated objective counts notify the tracker after the fields are applied"), NotifiedCounts == TArray<uint64>{0,1});
    ApplyField(QuestSlot + 2, 1);
    ApplyField(UnitField::LEVEL, 33);
    TestTrue(TEXT("Identical counters and unrelated player updates do not notify again"), NotifiedCounts == TArray<uint64>{0,1});
    ApplyField(QuestSlot + 3, 1);
    TestTrue(TEXT("An objective in the upper counter word also refreshes the tracker"), NotifiedCounts == TArray<uint64>{0,1,0x100000001ull});
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowQuestDialogMoney, "WowUnreal.Network.QuestDialogMoney",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowQuestDialogMoney::RunTest(const FString&)
{
    auto BuildQuestDialog = [](bool bOffer, uint32 RawMoney)
    {
        TArray<uint8> Packet;
        auto Write32 = [&Packet](uint32 Value)
        {
            for (int32 Shift = 0; Shift < 32; Shift += 8)
                Packet.Add(static_cast<uint8>(Value >> Shift));
        };
        Write32(34210); // Giver GUID, low word
        Write32(0);
        if (!bOffer) Packet.AddZeroed(8); // Divider GUID
        Write32(13846);
        Packet.AddZeroed(bOffer ? 2 : 3); // Title, text and optional objective strings
        Packet.Add(0); // Activate
        Write32(0); // Flags
        Write32(0); // Suggested players
        if (!bOffer) Packet.Add(0); // Finished
        if (bOffer) Write32(0); // Detail emotes follow the rewards
        Write32(0); // Choice items
        Write32(0); // Fixed items
        Write32(RawMoney);
        Packet.AddZeroed(bOffer ? 100 : 96); // XP, honor, spells, bonuses and reputations
        if (!bOffer) Write32(0); // No emotes on details
        return Packet;
    };
    FWowPacketHandler Handler;
    Handler.HandlePacket(WowOpcode::SMSG_QUESTGIVER_OFFER_REWARD, BuildQuestDialog(true, 0xFFFE7960u));
    TestEqual(TEXT("An offer preserves a signed ten-gold fee"), Handler.QuestDetails.RequiredMoney, 100000u);
    TestEqual(TEXT("A fee does not become a positive reward"), Handler.QuestDetails.RewardMoney, 0u);
    Handler.HandlePacket(WowOpcode::SMSG_QUESTGIVER_QUEST_DETAILS, BuildQuestDialog(false, 0x80000000u));
    TestEqual(TEXT("The minimum signed amount fits the unsigned fee field"), Handler.QuestDetails.RequiredMoney, 2147483648u);
    Handler.HandlePacket(WowOpcode::SMSG_QUESTGIVER_OFFER_REWARD, BuildQuestDialog(true, 12345u));
    TestEqual(TEXT("A positive reward amount stays a reward"), Handler.QuestDetails.RewardMoney, 12345u);
    TestEqual(TEXT("A fresh offer has no stale fee"), Handler.QuestDetails.RequiredMoney, 0u);
    Handler.HandlePacket(WowOpcode::SMSG_QUESTGIVER_OFFER_REWARD, BuildQuestDialog(true, 0u));
    TestEqual(TEXT("A free offer has no stale reward"), Handler.QuestDetails.RewardMoney, 0u);
    return true;
}

#endif
