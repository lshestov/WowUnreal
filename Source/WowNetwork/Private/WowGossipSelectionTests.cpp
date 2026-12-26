#include "WowPacketHandler.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowGossipSelectionTest, "WowUnreal.Network.GossipSelection",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowGossipSelectionTest::RunTest(const FString&)
{
    using EResult = EWowGossipSelectionResult;
    FWowPacketHandler Handler;
    Handler.EntityManager.LocalPlayerGuid = 1;
    auto& Player = Handler.EntityManager.PromoteToTyped(1, WowTypeMask::PLAYER);
    Player.SetField(PlayerField::COINAGE, 99999);

    TArray<TArray<uint8>> Selections;
    Handler.OnSendPacket.BindLambda([&](uint32 Opcode, const TArray<uint8>& Data)
    {
        if (Opcode == WowOpcode::CMSG_GOSSIP_SELECT_OPTION) Selections.Add(Data);
    });

    // Full GUID, menu 10638, no NPC text request, one option, no quests.
    const TArray<uint8> Header{0xB1, 0x58, 0x01, 0x25, 0x8A, 0, 0x30, 0xF1, 0x8E, 0x29, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0};
    TArray<uint8> Menu = Header;
    Menu.Append({3, 0, 0, 0, 0, 0, 0xA0, 0x86, 0x01, 0, 'X', 'P', 0, 'P', 'a', 'y', '?', 0, 0, 0, 0, 0});
    Handler.HandlePacket(WowOpcode::SMSG_GOSSIP_MESSAGE, Menu);
    const uint64 Revision = Handler.GossipMenu.Revision;
    if (!TestTrue(TEXT("The offer retains its revision, price and confirmation text"), Revision &&
        Handler.GossipMenu.Options.Num() == 1 && Handler.GossipMenu.Options[0].Money == 100000 &&
        Handler.GossipMenu.Options[0].Confirmation == TEXT("Pay?"))) return false;

    TestTrue(TEXT("Paid selection requires consent and a sufficient current balance"),
        Handler.SubmitGossipOption(Revision, 3, false) == EResult::Rejected &&
        Handler.SubmitGossipOption(Revision, 3, true) == EResult::NotEnoughMoney && Selections.IsEmpty());

    Player.SetField(PlayerField::COINAGE, 100000);
    Handler.HandlePacket(WowOpcode::SMSG_GOSSIP_MESSAGE, Menu);
    const uint64 FreshRevision = Handler.GossipMenu.Revision;
    TestTrue(TEXT("Even a replacement with identical wire IDs invalidates earlier consent"), FreshRevision != Revision &&
        Handler.SubmitGossipOption(Revision, 3, true) == EResult::Rejected && Selections.IsEmpty());

    const TArray<uint8> Expected{0xB1, 0x58, 0x01, 0x25, 0x8A, 0, 0x30, 0xF1, 0x8E, 0x29, 0, 0, 3, 0, 0, 0};
    TestTrue(TEXT("An exact balance submits the original GUID, menu and option once"),
        Handler.SubmitGossipOption(FreshRevision, 3, true) == EResult::Sent &&
        Handler.SubmitGossipOption(FreshRevision, 3, true) == EResult::Rejected &&
        Selections.Num() == 1 && Selections[0] == Expected && Player.GetField(PlayerField::COINAGE) == 100000);
    Handler.HandlePacket(WowOpcode::SMSG_GOSSIP_COMPLETE, {});
    TestTrue(TEXT("A closed menu cannot be selected"), Handler.SubmitGossipOption(FreshRevision, 3, true) == EResult::Rejected);

    Menu = Header;
    Menu.Append({3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 'F', 'r', 'e', 'e', 0, 0, 0, 0, 0, 0});
    Handler.HandlePacket(WowOpcode::SMSG_GOSSIP_MESSAGE, Menu);
    TestTrue(TEXT("An ordinary free option still sends directly"),
        Handler.SubmitGossipOption(Handler.GossipMenu.Revision, 3, false) == EResult::Sent &&
        Selections.Num() == 2 && Selections.Last() == Expected);
    return true;
}

#endif
