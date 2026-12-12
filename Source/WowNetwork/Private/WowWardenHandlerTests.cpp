#include "Misc/AutomationTest.h"
#include "WowOpcodes.h"
#include "WowPacketHandler.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowRealmModuleOfferTest, "WowUnreal.Network.RealmModuleOffer",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowRealmModuleOfferTest::RunTest(const FString&)
{
    // Independent wire vectors for SessionKeyGenerator<SHA1> and WardenModuleUse
    // using synthetic session bytes 0..39 and a 1024-byte module announcement.
    TArray<uint8> Key;
    for (uint8 N = 0; N < 40; ++N) Key.Add(N);
    const TArray<uint8> Offer{
        0x4D,0x2A,0xDD,0x16,0xDE,0x9C,0x75,0xF3,0x29,0xF6,0xCC,0x7D,0x9B,0x94,0xA8,0xB5,
        0x68,0xE2,0xA9,0x5E,0x2A,0xEA,0x5F,0x4A,0x2A,0x87,0xBA,0xB8,0x36,0x6A,0xA3,0x03,
        0xF6,0xEC,0xCD,0xD8,0x7A};
    FWowPacketHandler Handler;
    TArray<uint8> Replies;
    Handler.OnSendPacket.BindLambda([&](uint32 Opcode, const TArray<uint8>& Data)
    {
        TestTrue(TEXT("A single status byte goes to the module endpoint"),
            Opcode == WowOpcode::CMSG_WARDEN_DATA && Data.Num() == 1);
        Replies.Append(Data);
    });
    Handler.InitializeWarden(Key);
    Handler.HandlePacket(WowOpcode::SMSG_WARDEN_DATA, Offer);
    TestTrue(TEXT("The client reports failure to load the native module"), Replies == TArray<uint8>{0x3D});

    AddExpectedMessagePlain(TEXT("Malformed Warden module offer"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Exact, 1);
    Handler.HandlePacket(WowOpcode::SMSG_WARDEN_DATA, {0x23});
    TestEqual(TEXT("No reply to a truncated offer"), Replies.Num(), 1);
    Handler.HandlePacket(WowOpcode::SMSG_WARDEN_DATA, {
        0x03,0x06,0x28,0xE9,0x39,0x7C,0xC9,0x9E,0x10,0xD6,0xFB,0xBD,0xC8,0x7E,0x0C,0x49,
        0xD5,0x3A,0x98,0x05,0x55,0xA0,0x7A,0x41,0x01,0x73,0x73,0x1A,0x2A,0x86,0x72,0x6E,
        0x76,0x0F,0x28,0xEE,0x8E});
    TestTrue(TEXT("Both directions retain their independent positions"), Replies == TArray<uint8>{0x3D,0x84});
    Handler.InitializeWarden(Key);
    Handler.HandlePacket(WowOpcode::SMSG_WARDEN_DATA, Offer);
    TestTrue(TEXT("Reconnecting resets both directions"), Replies == TArray<uint8>{0x3D,0x84,0x3D});
    return true;
}
#endif
