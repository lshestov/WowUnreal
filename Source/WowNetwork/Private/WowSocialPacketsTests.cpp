#include "Misc/AutomationTest.h"
#include "WowOpcodes.h"
#include "WowPacketHandler.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowContactPacketsTest, "WowUnreal.Network.ContactList",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FWowContactPacketsTest::RunTest(const FString&)
{
    // One online friend with a note, one ignored character without presence, one offline friend.
    const TArray<uint8> Mixed = {
        7,0,0,0, 3,0,0,0,
        42,0,0,0,0,0,0,0, 1,0,0,0, 'i','n','n',0, 4, 12,0,0,0, 80,0,0,0, 8,0,0,0,
        43,0,0,0,0,0,0,0, 2,0,0,0, 0,
        44,0,0,0,0,0,0,0, 1,0,0,0, 0, 0
    };
    FWowPacketHandler Handler;
    Handler.PlayerNameCache.Add(42, TEXT("Mage"));
    Handler.PlayerNameCache.Add(44, TEXT("Rogue"));
    int32 NameRequests = 0;
    Handler.OnSendPacket.BindLambda([&](uint32 Opcode, const TArray<uint8>& Body)
    {
        TestTrue(TEXT("Ask the server for the unknown ignore's full GUID"), Opcode == WowOpcode::CMSG_NAME_QUERY && Body.Num() == 8 && Body[0] == 43);
        ++NameRequests;
    });
    Handler.HandlePacket(WowOpcode::SMSG_FRIEND_LIST, Mixed);
    if (!TestEqual(TEXT("Friends are separated from ignores"), Handler.FriendsList.Num(), 2)
        || !TestEqual(TEXT("Ignore rows consume no status byte"), Handler.IgnoreList.Num(), 1)) return false;
    const auto& First = Handler.FriendsList[0];
    TestTrue(TEXT("Online DND friend precedes offline and retains all fields"),
        First.Guid == 42 && First.Status == 4 && First.AreaId == 12 && First.Class == 8 && First.Level == 80 && First.Note == TEXT("inn"));
    TestEqual(TEXT("One name query"), NameRequests, 1);
    const uint32 Revision = Handler.FriendRevision;
    for (int32 Cut = 0; Cut < Mixed.Num(); ++Cut)
    {
        Handler.HandlePacket(WowOpcode::SMSG_FRIEND_LIST, TArray<uint8>(Mixed.GetData(), Cut));
    }
    TArray<uint8> Extra = Mixed;
    Extra.Add(0);
    Handler.HandlePacket(WowOpcode::SMSG_FRIEND_LIST, Extra);
    TestTrue(TEXT("Incomplete/trailing data preserves both snapshots"), Handler.FriendRevision == Revision && Handler.IgnoreList.Num() == 1 && Handler.FriendsList.Num() == 2);
    Handler.HandlePacket(WowOpcode::SMSG_FRIEND_STATUS, {3,42,0,0,0,0,0,0,0});
    TestTrue(TEXT("Live disconnect keeps the last known area, level, class and note"),
        !Handler.FriendsList[0].bConnected && Handler.FriendsList[0].AreaId == 12 && Handler.FriendsList[0].Level == 80
        && Handler.FriendsList[0].Class == 8 && Handler.FriendsList[0].Note == TEXT("inn"));
    Handler.HandlePacket(WowOpcode::SMSG_FRIEND_STATUS, {2,42,0,0,0,0,0,0,0, 2, 12,0,0,0, 65,0,0,0, 8,0,0,0});
    TestTrue(TEXT("Online notification retained existing note"), Handler.FriendsList[0].Status == 2 && Handler.FriendsList[0].Note == TEXT("inn"));
    Handler.HandlePacket(WowOpcode::SMSG_FRIEND_LIST, {1,0,0,0, 0,0,0,0});
    TestTrue(TEXT("Friend-only refresh leaves ignore list intact"), Handler.FriendsList.IsEmpty() && Handler.IgnoreList.Num() == 1);
    Handler.HandlePacket(WowOpcode::SMSG_FRIEND_STATUS, {7,42,0,0,0,0,0,0,0, 'x',0});
    TestTrue(TEXT("Offline add includes a note"), Handler.FriendsList.Num() == 1 && Handler.FriendsList[0].Note == TEXT("x"));
    Handler.HandlePacket(WowOpcode::SMSG_FRIEND_STATUS, {6,42,0,0,0,0,0,0,0, 'y',0, 0, 0,0,0,0, 0,0,0,0, 0,0,0,0});
    TestTrue(TEXT("The online result has three words even when the presence byte is zero"),
        Handler.FriendsList.Num() == 1 && Handler.FriendsList[0].Note == TEXT("y")
        && Handler.FriendsList[0].Status == 0 && Handler.FriendsList[0].bConnected);
    Handler.HandlePacket(WowOpcode::SMSG_FRIEND_STATUS, {5,42,0,0,0,0,0,0,0});
    Handler.HandlePacket(WowOpcode::SMSG_FRIEND_STATUS, {16,43,0,0,0,0,0,0,0});
    TestTrue(TEXT("Both removals take effect"), Handler.FriendsList.IsEmpty() && Handler.IgnoreList.IsEmpty());
    Handler.ContactNotices.Reset();
    Handler.HandlePacket(WowOpcode::SMSG_FRIEND_STATUS, {9,0,0,0,0,0,0,0,0});
    Handler.HandlePacket(WowOpcode::SMSG_FRIEND_STATUS, {9,0,0,0,0,0,0,0,0,99});
    TestTrue(TEXT("A complete nameless error is delivered once"), Handler.ContactNotices.Num()==1 &&
        Handler.ContactNotices[0].Result==9 && !Handler.ContactNotices[0].NameGuid);
    int32 Lookups=0;
    Handler.OnSendPacket.BindLambda([&](uint32 Opcode, const TArray<uint8>&)
    {
        if (Opcode==WowOpcode::CMSG_NAME_QUERY) ++Lookups;
    });
    Handler.HandlePacket(WowOpcode::SMSG_FRIEND_STATUS, {8,99,0,0,0,0,0,0,0});
    Handler.HandlePacket(WowOpcode::SMSG_FRIEND_STATUS, {8,99,0,0,0,0,0,0,0});
    TestEqual(TEXT("Several messages about an unknown friend share one name query"), Lookups, 1);
    TestEqual(TEXT("The UI retains each actual result until its name arrives"), Handler.ContactNotices.Num(), 3);
    AddExpectedMessagePlain(TEXT("NAME_QUERY_RESPONSE: GUID=99 not found"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Exact, 1);
    Handler.HandlePacket(WowOpcode::SMSG_NAME_QUERY_RESPONSE,{1,99,1});
    TestTrue(TEXT("Failed name lookup releases waiting messages"), Handler.MissingContactNames.Contains(99));
    Handler.ResetContacts();
    TestTrue(TEXT("Character logout discards pending messages and name lookups"),
        Handler.ContactNotices.IsEmpty() && Handler.PendingContactNames.IsEmpty() && Handler.MissingContactNames.IsEmpty());
    return true;
}
#endif
