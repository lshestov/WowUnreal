#include "Misc/AutomationTest.h"
#include "Misc/SecureHash.h"
#include "WowPacketHandler.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowRealmAddonRulesTest, "WowUnreal.Network.RealmAddonRules",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FWowRealmAddonRulesTest::RunTest(const FString&)
{
    const auto MakeReply = [](uint32 Id, uint32 Time, uint32 Flags, const ANSICHAR* Version = "1.0")
    {
        TArray<uint8> Body;
        const auto Word = [&](uint32 Value)
        {
            for (int32 Byte = 0; Byte < 4; ++Byte) Body.Add(uint8((Value >> (Byte * 8)) & 0xffu));
        };
        const auto Digest = [&](const ANSICHAR* Label)
        {
            FMD5 Md5;
            Md5.Update(reinterpret_cast<const uint8*>(Label), FCStringAnsi::Strlen(Label));
            uint8 Hash[16];
            Md5.Final(Hash);
            Body.Append(Hash, UE_ARRAY_COUNT(Hash));
        };
        Word(1);
        Word(Id);
        Digest("OwnedFixture");
        Digest(Version);
        Word(Time);
        Word(Flags);
        return Body;
    };

    FWowPacketHandler Handler;
    auto& Rules = Handler.RealmAddonRules;
    Rules.StartRealm();
    const auto Receive = [&](const TArray<uint8>& Reply)
    {
        Handler.HandlePacket(WowOpcode::SMSG_ADDON_INFO, Reply);
    };
    const auto Banned = [&](const TCHAR* Version = TEXT("1.0"))
    {
        return Rules.IsBanned(TEXT("OwnedFixture"), Version);
    };
    const TArray<uint8> Initial = MakeReply(17, 5, 1);
    for (int32 Cut = 0; Cut < Initial.Num(); ++Cut) Receive(TArray<uint8>(Initial.GetData(), Cut));
    TArray<uint8> Trailing = Initial;
    Trailing.Add(0);
    Receive(Trailing);
    TestTrue(TEXT("Malformed responses have no authority to release startup or change restrictions"),
        Rules.IsAwaitingReply() && Rules.GetMessageCount() == 0 && !Rules.HasRestrictions());

    Receive({0, 0, 0, 0});
    TestTrue(TEXT("A complete empty response releases startup and is counted"),
        !Rules.IsAwaitingReply() && Rules.GetMessageCount() == 1 && !Banned());
    Receive(Initial);
    TestTrue(TEXT("A complete version-specific rule applies to only that installed version"),
        Rules.GetMessageCount() == 2 && Banned() && !Banned(TEXT("2.0"))
        && !Rules.IsBanned(TEXT("UnrelatedFixture"), TEXT("1.0")));

    const auto Lift = MakeReply(17, 7, 0);
    Receive(TArray<uint8>(Lift.GetData(), Lift.Num() - 1));
    TestTrue(TEXT("A truncated newer record cannot lift a rule"),
        Rules.GetMessageCount() == 2 && Banned());
    Receive(Lift);
    Receive(Initial);
    TestTrue(TEXT("A newer inactive record lifts its rule and a stale response cannot restore it"),
        Rules.GetMessageCount() == 4 && !Banned());

    Receive(MakeReply(17, 8, 1, ""));
    Receive({0, 0, 0, 0});
    TestTrue(TEXT("An empty version means any version and an empty delta leaves a prior rule intact"),
        Rules.GetMessageCount() == 6 && Banned() && Banned(TEXT("2.0")));

    Rules.StartRealm();
    TestTrue(TEXT("Another realm gets a fresh independent policy"),
        Rules.GetMessageCount() == 0 && Rules.IsAwaitingReply() && !Banned());
    Rules.Reset();
    TestFalse(TEXT("Offline loading need not wait for any realm"), Rules.IsAwaitingReply());
    return true;
}
#endif
