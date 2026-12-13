#include "WowPacketHandler.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowInteractionConfirmationsTest, "WowUnreal.Network.InteractionConfirmations",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowInteractionConfirmationsTest::RunTest(const FString&)
{
    FWowPacketHandler Handler;
    TArray<TPair<uint32,TArray<uint8>>> Sent;
    Handler.OnSendPacket.BindLambda([&](uint32 Op, const TArray<uint8>& Data) { Sent.Emplace(Op, Data); });

    constexpr uint64 Sharer = 0x020304;
    const TArray<uint8> Quest = {0xAB,0x0C,0,0, 'T','i','t','l','e',0, 4,3,2,0,0,0,0,0};
    auto TruncatedQuest = Quest;
    TruncatedQuest.Pop();
    Handler.HandlePacket(WowOpcode::SMSG_QUEST_CONFIRM_ACCEPT, TruncatedQuest);
    TestTrue(TEXT("A truncated quest confirmation creates no prompt or response"),
        Handler.QuestAcceptConfirmation.QuestId == 0 && !Handler.ConfirmAcceptQuest() && Sent.IsEmpty());
    Handler.HandlePacket(WowOpcode::SMSG_QUEST_CONFIRM_ACCEPT, Quest);
    TestTrue(TEXT("Party confirmation carries the title and full sharer GUID"),
        Handler.QuestAcceptConfirmation.QuestId == 0xCAB && Handler.QuestAcceptConfirmation.Title == TEXT("Title")
        && Handler.QuestAcceptConfirmation.PlayerGuid == Sharer);
    TestTrue(TEXT("An unknown sharer triggers the normal name query"),
        Sent.Num() == 1 && Sent.Last().Key == WowOpcode::CMSG_NAME_QUERY
        && Sent.Last().Value == TArray<uint8>({4,3,2,0,0,0,0,0}));
    Handler.PlayerNameCache.Add(Sharer, TEXT("Sharer"));
    Handler.HandlePacket(WowOpcode::SMSG_QUEST_CONFIRM_ACCEPT, TruncatedQuest);
    TestTrue(TEXT("The valid offer remains available after a truncated replacement"), Handler.ConfirmAcceptQuest());
    TestTrue(TEXT("Accept sends only the little-endian quest ID"), Sent.Num() == 2
        && Sent.Last().Key == WowOpcode::CMSG_QUEST_CONFIRM_ACCEPT && Sent.Last().Value == TArray<uint8>({0xAB,0x0C,0,0}));
    TestFalse(TEXT("Acceptance consumes the prompt"), Handler.ConfirmAcceptQuest());
    Handler.HandlePacket(WowOpcode::SMSG_QUEST_CONFIRM_ACCEPT, Quest);
    Handler.DeclineQuestConfirmation();
    TestTrue(TEXT("Decline is local and consumes the offer"), !Handler.ConfirmAcceptQuest() && Sent.Num() == 2);
    Handler.HandlePacket(WowOpcode::SMSG_QUEST_CONFIRM_ACCEPT, Quest);
    Handler.ResetGroupState();
    TestFalse(TEXT("Leaving the group clears a pending offer"), Handler.ConfirmAcceptQuest());

    // Timeout 60000 ms, encounters 0 and 5, previous save flag.
    const TArray<uint8> Warning = {0x60,0xEA,0,0, 0x21,0,0,0, 1};
    const double Start = FPlatformTime::Seconds();
    Handler.HandlePacket(WowOpcode::SMSG_INSTANCE_LOCK_WARNING_QUERY, Warning);
    TestTrue(TEXT("Warning publishes its deadline, encounter mask, and save flag"),
        Handler.InstanceLockWarning.Deadline >= Start + 60.0
        && Handler.InstanceLockWarning.Deadline <= FPlatformTime::Seconds() + 60.0
        && Handler.InstanceLockWarning.CompletedEncountersMask == 0x21 && Handler.InstanceLockWarning.Extending);
    auto InvalidWarning = Warning;
    InvalidWarning.Last() = 2;
    const uint32 Revision = Handler.InstanceLockWarning.Revision;
    Handler.HandlePacket(WowOpcode::SMSG_INSTANCE_LOCK_WARNING_QUERY, InvalidWarning);
    TestEqual(TEXT("An invalid flag preserves the valid warning"), Handler.InstanceLockWarning.Revision, Revision);
    TestTrue(TEXT("An active warning can be accepted"), Handler.RespondInstanceLock(true));
    TestTrue(TEXT("Raid acceptance sends one true byte"), Sent.Num() == 3
        && Sent.Last().Key == WowOpcode::CMSG_INSTANCE_LOCK_RESPONSE && Sent.Last().Value == TArray<uint8>({1}));
    TestFalse(TEXT("Acceptance consumes the warning"), Handler.RespondInstanceLock(false));
    Handler.HandlePacket(WowOpcode::SMSG_INSTANCE_LOCK_WARNING_QUERY, Warning);
    TestTrue(TEXT("A new warning can be declined"), Handler.RespondInstanceLock(false));
    TestTrue(TEXT("Raid decline sends one false byte"), Sent.Num() == 4
        && Sent.Last().Key == WowOpcode::CMSG_INSTANCE_LOCK_RESPONSE && Sent.Last().Value == TArray<uint8>({0}));
    Handler.HandlePacket(WowOpcode::SMSG_INSTANCE_LOCK_WARNING_QUERY, Warning);
    Handler.InstanceLockWarning.Deadline = FPlatformTime::Seconds() - 1.0;
    TestTrue(TEXT("Expiry consumes without responding"), !Handler.RespondInstanceLock(false)
        && Handler.InstanceLockWarning.Deadline == 0.0 && Sent.Num() == 4);

    Handler.HandlePacket(WowOpcode::SMSG_QUEST_CONFIRM_ACCEPT, Quest);
    Handler.HandlePacket(WowOpcode::SMSG_INSTANCE_LOCK_WARNING_QUERY, Warning);
    Handler.HandlePacket(WowOpcode::SMSG_TRANSFER_PENDING, {1,0,0,0});
    TestTrue(TEXT("Map transfer clears both prompts without responding"),
        !Handler.ConfirmAcceptQuest() && !Handler.RespondInstanceLock(true) && Sent.Num() == 4);
    return true;
}
#endif
