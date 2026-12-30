#include "HAL/PlatformTime.h"
#include "Misc/AutomationTest.h"
#include "WowPacketHandler.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowQuestResetTimerTest, "WowUnreal.Network.QuestResetTimer",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowQuestResetTimerTest::RunTest(const FString&)
{
    FWowPacketHandler Handler;
    int32 Requests = 0;
    int32 Updates = 0;
    Handler.OnSendPacket.BindLambda([&](uint32 Opcode, const TArray<uint8>& Body)
    {
        TestEqual(TEXT("Time query opcode"), Opcode, 0x01CEu);
        TestTrue(TEXT("Time query body is empty"), Body.IsEmpty());
        ++Requests;
    });
    Handler.OnQuestLogChanged.AddLambda([&] { ++Updates; });

    const double Start = FPlatformTime::Seconds();
    // The words are intentionally different. The first is a Unix epoch, the second is 10 seconds.
    const TArray<uint8> Reply{0x00,0xF1,0x53,0x65, 10,0,0,0};
    Handler.HandlePacket(0x01CF, Reply);
    Handler.RefreshQuestResetTimer(Start);
    TestEqual(TEXT("Inactive clock ignores time responses"), Handler.QuestResetSeconds(Start), 0);
    TestEqual(TEXT("Inactive clock sends no query"), Requests, 0);

    Handler.StartQuestResetTimer(Start);
    Handler.RefreshQuestResetTimer(Start + 1.0);
    TestEqual(TEXT("Only one query while waiting for the initial reply"), Requests, 1);
    Handler.HandlePacket(0x01CF, {0x00,0xF1,0x53,0x65});
    TestEqual(TEXT("Truncated reply leaves the timer empty"), Handler.QuestResetSeconds(Start), 0);
    Handler.RefreshQuestResetTimer(Start + 5.0);
    TestEqual(TEXT("A lost reply can be retried"), Requests, 2);

    const double Before = FPlatformTime::Seconds();
    Handler.HandlePacket(0x01CF, Reply);
    const double After = FPlatformTime::Seconds();
    TestEqual(TEXT("Use the remaining seconds field"), Handler.QuestResetSeconds(After), 10);
    TestEqual(TEXT("Count down in whole seconds"), Handler.QuestResetSeconds(After + 3.25), 7);
    Handler.HandlePacket(0x01CF, {0,0,0,0, 90,0,0,0, 1});
    TestEqual(TEXT("Trailing data does not alter the accepted reply"), Updates, 1);
    TestEqual(TEXT("Keep one second until the reset boundary"), Handler.QuestResetSeconds(Before + 9.5), 1);
    Handler.RefreshQuestResetTimer(Before + 9.5);
    TestEqual(TEXT("No premature reset query"), Requests, 2);
    TestEqual(TEXT("Clamp the expired countdown to zero"), Handler.QuestResetSeconds(After + 10.0), 0);
    Handler.RefreshQuestResetTimer(After + 10.0);
    Handler.RefreshQuestResetTimer(After + 10.5);
    TestEqual(TEXT("Expiry sends one new query"), Requests, 3);

    const double ResetBefore = FPlatformTime::Seconds();
    Handler.HandlePacket(0x01CF, {0x0A,0xF1,0x53,0x65, 0,0,0,0});
    TestEqual(TEXT("A reply on the reset boundary shows zero"), Handler.QuestResetSeconds(FPlatformTime::Seconds()), 0);
    Handler.RefreshQuestResetTimer(ResetBefore + 0.5);
    TestEqual(TEXT("Wait for the realm to advance through the reset boundary"), Requests, 3);
    const double BeforeExpiredReply = FPlatformTime::Seconds();
    Handler.HandlePacket(0x01CF, {0x0B,0xF1,0x53,0x65, 0xFF,0xFF,0xFF,0xFF});
    const double AfterExpiredReply = FPlatformTime::Seconds();
    TestEqual(TEXT("A signed overdue interval remains zero"), Handler.QuestResetSeconds(AfterExpiredReply), 0);
    Handler.RefreshQuestResetTimer(BeforeExpiredReply + 0.5);
    TestEqual(TEXT("Overdue replies receive the same short delay"), Requests, 3);
    Handler.RefreshQuestResetTimer(AfterExpiredReply + 1.0);
    TestEqual(TEXT("A later query can receive the next cycle"), Requests, 4);

    const double BeforeNextCycle = FPlatformTime::Seconds();
    Handler.HandlePacket(0x01CF, {0x0C,0xF1,0x53,0x65, 0x80,0x51,0x01,0});
    const double AfterNextCycle = FPlatformTime::Seconds();
    TestEqual(TEXT("The next daily timer replaces the expired interval"),
        Handler.QuestResetSeconds(AfterNextCycle), 86400);
    Handler.RefreshQuestResetTimer(BeforeNextCycle + 3599.5);
    TestEqual(TEXT("Hourly refresh is still pending"), Requests, 4);
    Handler.RefreshQuestResetTimer(AfterNextCycle + 3600.0);
    TestEqual(TEXT("Long countdowns also refresh after an hour"), Requests, 5);
    TestTrue(TEXT("A periodic query leaves the working timer available"),
        Handler.QuestResetSeconds(AfterNextCycle + 3600.0) > 0);

    Handler.ResetQuestResetTimer();
    Handler.HandlePacket(0x01CF, Reply);
    Handler.RefreshQuestResetTimer(AfterNextCycle + 3605.0);
    TestEqual(TEXT("Reset clears the last character's countdown"), Handler.QuestResetSeconds(FPlatformTime::Seconds()), 0);
    TestEqual(TEXT("Late reply does not update the journal"), Updates, 4);
    TestEqual(TEXT("Reset cancels the next query"), Requests, 5);
    return true;
}

#endif
