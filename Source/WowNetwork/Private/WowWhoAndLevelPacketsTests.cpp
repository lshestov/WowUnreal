#include "WowPacketHandler.h"
#include "WowOpcodes.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowWhoAndLevelPackets, "WowUnreal.Network.WhoAndLevelPackets",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowWhoAndLevelPackets::RunTest(const FString&)
{
    FWowPacketHandler Handler;
    const auto AddWord = [](TArray<uint8>& Bytes, uint32 Value)
    {
        for (int Shift = 0; Shift < 32; Shift += 8) Bytes.Add(uint8(Value >> Shift));
    };
    const auto AddText = [](TArray<uint8>& Bytes, const TCHAR* Value)
    {
        const FTCHARToUTF8 Utf8(Value);
        Bytes.Append(reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length());
        Bytes.Add(0);
    };
    FWowPacketHandler::FWhoQuery Query;
    Query.MinLevel = 9;
    Query.MaxLevel = 12;
    Query.Name = TEXT("É");
    Query.Guild = TEXT("Owls");
    Query.RaceMask = 8;
    Query.ClassMask = 128;
    Query.Zones = {12, 1519};
    Query.Words = {TEXT("wood"), TEXT("mage")};
    TArray<uint8> Expected = {9,0,0,0, 12,0,0,0, 0xc3,0x89,0, 'O','w','l','s',0,
        8,0,0,0, 128,0,0,0, 2,0,0,0, 12,0,0,0, 0xef,5,0,0,
        2,0,0,0, 'w','o','o','d',0, 'm','a','g','e',0};
    int32 Sends = 0;
    Handler.OnSendPacket.BindLambda([&](uint32 Opcode, const TArray<uint8>& Body)
    {
        ++Sends;
        TestEqual(TEXT("WHO request opcode"), Opcode, uint32(WowOpcode::CMSG_WHO));
        TestTrue(TEXT("WHO request field order, masks and UTF-8"), Body == Expected);
    });
    Handler.SendWhoQuery(Query);
    Query.Words.SetNum(5);
    Handler.SendWhoQuery(Query);
    TestEqual(TEXT("One request within the search word count"), Sends, 1);

    TArray<uint8> Reply = {2,0,0,0, 17,0,0,0};
    const auto AddPlayer = [&](const TCHAR* Name, const TCHAR* Guild, uint8 Gender, uint32 Zone)
    {
        AddText(Reply, Name);
        AddText(Reply, Guild);
        for (uint32 Field : {10u, 8u, 1u}) AddWord(Reply, Field);
        Reply.Add(Gender);
        AddWord(Reply, Zone);
    };
    AddPlayer(TEXT("Élan"), TEXT("Owls"), 1, 1519);
    AddPlayer(TEXT("Rook"), TEXT(""), 0, 12);
    Handler.HandlePacket(WowOpcode::SMSG_WHO, Reply);
    TestEqual(TEXT("Displayed rows"), Handler.WhoResults.Num(), 2);
    TestEqual(TEXT("Total results can exceed displayed rows"), Handler.WhoTotal, 17u);
    if (Handler.WhoResults.Num() == 2)
    {
        TestEqual(TEXT("UTF-8 name retained"), Handler.WhoResults[0].Name, FString(TEXT("Élan")));
        TestEqual(TEXT("Gender precedes zone"), Handler.WhoResults[0].Gender, uint8(1));
        TestEqual(TEXT("Full zone word"), Handler.WhoResults[0].Zone, 1519u);
        TestEqual(TEXT("Second row starts after zone"), Handler.WhoResults[1].Name, FString(TEXT("Rook")));
    }
    Reply.Pop();
    Handler.HandlePacket(WowOpcode::SMSG_WHO, Reply);
    TestEqual(TEXT("Truncated second row does not replace previous results"), Handler.WhoRevision, 1u);
    Handler.HandlePacket(WowOpcode::SMSG_WHO, {0,0,0,0, 0,0,0,0});
    TestEqual(TEXT("Valid empty reply clears the list"), Handler.WhoResults.Num(), 0);

    int32 Notifications = 0;
    Handler.OnLevelUp.AddLambda([&](uint32 Level)
    {
        ++Notifications;
        TestEqual(TEXT("New level"), Level, 10u);
    });
    TArray<uint8> LevelUp;
    for (uint32 Field = 10; Field < 24; ++Field) AddWord(LevelUp, Field);
    Handler.HandlePacket(WowOpcode::SMSG_LEVELUP_INFO, LevelUp);
    TestEqual(TEXT("HP gain"), Handler.LastLevelUp.Health, 11u);
    TestEqual(TEXT("Mana gain"), Handler.LastLevelUp.Power[0], 12u);
    TestEqual(TEXT("Seventh power gain"), Handler.LastLevelUp.Power[6], 18u);
    TestEqual(TEXT("Strength follows all seven powers"), Handler.LastLevelUp.Stats[0], 19u);
    TestEqual(TEXT("Spirit gain"), Handler.LastLevelUp.Stats[4], 23u);
    LevelUp.Pop();
    Handler.HandlePacket(WowOpcode::SMSG_LEVELUP_INFO, LevelUp);
    TestEqual(TEXT("Only a complete level-up notifies"), Notifications, 1);
    return true;
}
#endif
