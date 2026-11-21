#include "Misc/AutomationTest.h"
#include "WowEventSystem.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowChatRecordTest, "WowUnreal.Hud.ChatRecordHistory",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowChatRecordTest::RunTest(const FString&)
{
    FWowEventSystem Events;
    const FString Sender = TEXT("Peer");
    Events.FireChatMessage(1, 7, 4, Sender, TEXT("first"), {});
    Events.FireChatMessage(7, 7, 4, Sender, TEXT("second"), {}, 0, {}, 42);
    Events.FireChatMessage(9, 7, 4, Sender, TEXT("outbound"), {});
    const auto* Whisper = Events.FindChatRecord(0, TEXT("pEeR"), {});
    if (!TestNotNull(TEXT("Whisper takes priority over say and outgoing messages"), Whisper)) return false;
    TestEqual(TEXT("The record keeps the incoming wire context"), Whisper->SenderContext, 42u);
    TestEqual(TEXT("Each chat event receives a distinct line ID"), Whisper->LineId, 2u);
    TestTrue(TEXT("Outgoing messages cannot select someone else's complaint record"),
        Events.FindChatRecord(3, {}, {}) == nullptr);
    FWowEventSystem Reloaded;
    Reloaded.RestoreChatHistory(Events);
    TestNotNull(TEXT("Reload preserves independent name and message lookup"),
        Reloaded.FindChatRecord(0, TEXT("PEER"), TEXT("FIRST")));
    for (int32 Index = 0; Index < 58; ++Index)
        Reloaded.FireChatMessage(1, 7, 4, Sender, TEXT("later"), {});
    TestTrue(TEXT("The oldest of 61 recorded rows expires"), Reloaded.FindChatRecord(1, {}, {}) == nullptr);
    TestNotNull(TEXT("The next oldest is still one of the last 60"), Reloaded.FindChatRecord(2, {}, {}));
    TestNotNull(TEXT("IDs continue from the pre-reload counter"), Reloaded.FindChatRecord(61, {}, {}));
    return true;
}
#endif
