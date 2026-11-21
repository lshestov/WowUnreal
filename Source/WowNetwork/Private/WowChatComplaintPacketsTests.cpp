#include "WowConnectionManager.h"
#include "WowOpcodes.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowChatComplaintPacketsTest, "WowUnreal.Network.ChatComplaintPackets",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FWowChatComplaintPacketsTest::RunTest(const FString& Parameters)
{
    const TArray<uint8> Expected = {
        1, 0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01,
        0x44, 0x33, 0x22, 0x11, 17, 0, 0, 0, 2, 0, 0, 0, 9, 0, 0, 0,
        0xC3, 0xA9, 0
    };
    TestTrue(TEXT("CMSG_COMPLAIN serializes the UTF-8 string and each field in wire order"),
        UWowConnectionManager::BuildChatComplaintPacket(0x0102030405060708ull, 0x11223344, 17, 2, 9,
            FString::Chr(0xE9)) == Expected);
    TestTrue(TEXT("Oversized descriptions cannot produce a server-rejected packet header"),
        UWowConnectionManager::BuildChatComplaintPacket(42, 0, 7, 0, 0, FString::ChrN(10210, TEXT('x'))).IsEmpty());

    FWowPacketHandler Handler;
    TestEqual(TEXT("Reporting starts disabled"), Handler.ChatComplaintMode, uint8(0));
    Handler.HandlePacket(WowOpcode::SMSG_FEATURE_SYSTEM_STATUS, {2, 0});
    TestEqual(TEXT("Server enables reporting with automatic ignore"), Handler.ChatComplaintMode, uint8(2));
    Handler.HandlePacket(WowOpcode::SMSG_FEATURE_SYSTEM_STATUS, {1});
    Handler.HandlePacket(WowOpcode::SMSG_FEATURE_SYSTEM_STATUS, {3, 1});
    TestEqual(TEXT("Truncated or invalid status preserves state"), Handler.ChatComplaintMode, uint8(2));
    Handler.RememberChatComplaint(42);
    TestTrue(TEXT("Reported sender is ignored in mode 2"), Handler.IsChatComplaintIgnored(42));

    int32 ChatCount = 0;
    uint32 SenderContext = 0;
    Handler.OnChatMessage.AddLambda([&](uint8, uint32, uint64, const FString&, const FString&, const FString&, uint32, uint32 Context)
    {
        ++ChatCount;
        SenderContext = Context;
    });
    const TArray<uint8> Whisper = {
        7, 7, 0, 0, 0, 42, 0, 0, 0, 0, 0, 0, 0, 0x44, 0x33, 0x22, 0x11,
        31, 0, 0, 0, 0, 0, 0, 0, 2, 0, 0, 0, 'x', 0, 0
    };
    Handler.HandlePacket(WowOpcode::SMSG_MESSAGECHAT, Whisper);
    TestEqual(TEXT("Ignored whisper does not reach chat listeners"), ChatCount, 0);
    Handler.HandlePacket(WowOpcode::SMSG_FEATURE_SYSTEM_STATUS, {1, 0});
    Handler.HandlePacket(WowOpcode::SMSG_MESSAGECHAT, Whisper);
    TestEqual(TEXT("Mode 1 delivers incoming chat"), ChatCount, 1);
    TestEqual(TEXT("Delegate retains raw sender context"), SenderContext, uint32(0x11223344));
    TestTrue(TEXT("Mode 1 still remembers reported senders"), Handler.HasComplainedAboutChatSender(42));

    int32 Acknowledgements = 0;
    Handler.OnChatComplaintAcknowledged.AddLambda([&] { ++Acknowledgements; });
    Handler.HandlePacket(WowOpcode::SMSG_COMPLAIN_RESULT, {});
    Handler.HandlePacket(WowOpcode::SMSG_COMPLAIN_RESULT, {0, 12});
    TestEqual(TEXT("Truncated and calendar-specific results have no chat acknowledgement"), Acknowledgements, 0);
    Handler.HandlePacket(WowOpcode::SMSG_COMPLAIN_RESULT, {0});
    Handler.HandlePacket(WowOpcode::SMSG_COMPLAIN_RESULT, {1, 0});
    TestEqual(TEXT("AzerothCore and Wrath results each acknowledge once"), Acknowledgements, 2);
    TestEqual(TEXT("Result 1 disables reporting"), Handler.ChatComplaintMode, uint8(0));

    Handler.HandlePacket(WowOpcode::SMSG_FEATURE_SYSTEM_STATUS, {2, 0});
    Handler.ResetChatComplaintState();
    TestEqual(TEXT("Logout reset disables reporting"), Handler.ChatComplaintMode, uint8(0));
    TestFalse(TEXT("Logout reset forgets reported senders"), Handler.HasComplainedAboutChatSender(42));
    return true;
}
#endif
