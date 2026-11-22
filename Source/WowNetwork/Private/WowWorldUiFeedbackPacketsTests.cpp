#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Formats/Dbc/DbcStore.h"
#include "Mpq/MpqManager.h"
#include "WowConnectionManager.h"
#include "WowPacketHandler.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowWorldUiFeedbackPacketsTest, "WowUnreal.Network.WorldUiFeedback",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FWowWorldUiFeedbackPacketsTest::RunTest(const FString&)
{
    const TArray<uint8> ItemQuery{0x34, 0x12, 0, 0, 0, 0, 0, 0x40, 184, 0, 0, 0, 1};
    const TArray<uint8> NpcQuery{0x18, 0, 0, 0, 0x27, 1, 0x30, 0xf1, 62, 0, 0, 0, 1};
    TestTrue(TEXT("Item and NPC quest queries share the original 13-byte writer and final byte 1"),
        UWowConnectionManager::BuildQuestQueryPacket(0x4000000000001234ull, 184) == ItemQuery &&
        UWowConnectionManager::BuildQuestQueryPacket(0xF130012700000018ull, 62) == NpcQuery);

    FWowPacketHandler Handler;
    TArray<uint32> Sent;
    TArray<TArray<uint8>> Payloads;
    Handler.OnSendPacket.BindLambda([&](uint32 Opcode, const TArray<uint8>& Data)
    {
        Sent.Add(Opcode);
        Payloads.Add(Data);
    });

    int32 Kicked = 0;
    Handler.GroupInfo.MemberCount = 3;
    Handler.Lfg.PartyLocks.FindOrAdd(2).Add(3, 4);
    Handler.Lfg.RoleCheck.State = 2;
    Handler.Lfg.Proposal.Valid = true;
    Handler.OnGroupUninvited.AddLambda([&] { ++Kicked; });
    Handler.HandlePacket(WowOpcode::SMSG_GROUP_UNINVITE, {0});
    TestTrue(TEXT("Trailing bytes cannot remove the player from a party"), Kicked == 0 && Handler.GroupInfo.MemberCount == 3);
    Handler.HandlePacket(WowOpcode::SMSG_GROUP_UNINVITE, {});
    TestTrue(TEXT("A real uninvite clears party and party-specific LFG state"), Kicked == 1 && !Handler.GroupInfo.MemberCount
        && Handler.Lfg.PartyLocks.IsEmpty() && !Handler.Lfg.RoleCheck.State && !Handler.Lfg.Proposal.Valid);

    constexpr uint64 Thor = 0xF130020B00001234ull;
    constexpr uint64 OtherNpc = 0xF130020C00001234ull;
    Handler.EntityManager.PromoteToTyped(Thor, WowTypeMask::UNIT).SetField(UnitField::NPC_FLAGS, WowNpcFlags::FLIGHTMASTER);
    Handler.EntityManager.PromoteToTyped(OtherNpc, WowTypeMask::UNIT);
    Handler.RequestTaxiNodeStatus(OtherNpc);
    Handler.RequestTaxiNodeStatus(Thor);
    Handler.RequestTaxiNodeStatus(Thor);
    const TArray<uint8> Query{0x34, 0x12, 0, 0, 0x0B, 0x02, 0x30, 0xF1};
    TestTrue(TEXT("The flightmaster is queried once using its full GUID"), Sent.Num() == 1
        && Sent[0] == WowOpcode::CMSG_TAXINODE_STATUS_QUERY && Payloads[0] == Query && !Handler.IsUndiscoveredTaxiNode(Thor));
    Handler.HandlePacket(WowOpcode::SMSG_TAXINODE_STATUS, Query);
    TArray<uint8> TaxiStatus = Query;
    TaxiStatus.Add(2);
    Handler.HandlePacket(WowOpcode::SMSG_TAXINODE_STATUS, TaxiStatus);
    TestFalse(TEXT("Missing or invalid status cannot show a marker"), Handler.IsUndiscoveredTaxiNode(Thor));
    TaxiStatus.Last() = 0;
    Handler.HandlePacket(WowOpcode::SMSG_TAXINODE_STATUS, TaxiStatus);
    TestTrue(TEXT("The unknown status enables the marker"), Handler.IsUndiscoveredTaxiNode(Thor));
    TaxiStatus.Last() = 1;
    Handler.HandlePacket(WowOpcode::SMSG_TAXINODE_STATUS, TaxiStatus);
    TestFalse(TEXT("Discovery clears the previously shown marker"), Handler.IsUndiscoveredTaxiNode(Thor));
    Handler.ResetGossipState();
    Handler.RequestTaxiNodeStatus(Thor);
    TestTrue(TEXT("Known status is scoped to a character session"), Sent.Num() == 2 && Payloads.Last() == Query);

    const TArray<uint8> PlayerGuid{0x2A, 0, 0, 0, 0, 0, 0, 0};
    Handler.HandlePacket(WowOpcode::SMSG_BATTLEGROUND_PLAYER_JOINED, {0x2A, 0});
    Handler.HandlePacket(WowOpcode::SMSG_BATTLEGROUND_PLAYER_JOINED, PlayerGuid);
    Handler.HandlePacket(WowOpcode::SMSG_BATTLEGROUND_PLAYER_LEFT, PlayerGuid);
    const auto& Notices = Handler.Pvp.BattlegroundNotices;
    TestTrue(TEXT("The two notices share a single lookup and retain their arrival order"), Notices.Num() == 2 && Notices[0].Guid == 42
        && Notices[0].bJoined && !Notices[1].bJoined && Sent.Num() == 3 && Sent.Last() == WowOpcode::CMSG_NAME_QUERY);

    TArray<uint64> Destroyed;
    Handler.OnArenaUnitDestroyed.AddLambda([&](uint64 Guid) { Destroyed.Add(Guid); });
    Handler.EntityManager.PromoteToTyped(42, WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Handler.HandlePacket(WowOpcode::SMSG_ARENA_UNIT_DESTROYED, {0x2A, 0});
    Handler.HandlePacket(WowOpcode::SMSG_ARENA_UNIT_DESTROYED, PlayerGuid);
    TestTrue(TEXT("The arena hint is exact and leaves entity destruction to the ordinary object update"),
        Destroyed.Num() == 1 && Destroyed[0] == 42 && Handler.EntityManager.Find(42));

    Handler.HandlePacket(WowOpcode::SMSG_INSTANCE_RESET_FAILED, {3, 0, 0, 0, 36, 0, 0, 0});
    Handler.HandlePacket(WowOpcode::SMSG_INSTANCE_RESET_FAILED, {1, 0, 0, 0, 36, 0, 0, 0});
    Handler.HandlePacket(WowOpcode::SMSG_INSTANCE_RESET, {36, 0, 0, 0});
    TestTrue(TEXT("Reset responses preserve the authoritative map and failure reason"), Handler.InstanceResetNotices.Num() == 2
        && Handler.InstanceResetNotices[0].Reason == 1 && Handler.InstanceResetNotices[0].Map == 36
        && Handler.InstanceResetNotices[1].Reason == INDEX_NONE && Handler.InstanceResetNotices[1].Map == 36);
    Handler.ResetMapState();
    TestTrue(TEXT("Reset notices are character-scoped"), Handler.InstanceResetNotices.IsEmpty() && !Handler.CanShowResetInstances());
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsLoaded())
    {
        FString DataPath;
        FMpqManager Mpq;
        if (!TestTrue(TEXT("Open original Map and MapDifficulty records"),
            FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath) && Mpq.Initialize(DataPath))) return false;
        Dbc.LoadAll(Mpq);
    }
    Handler.CurrentMapId = 0;
    Handler.HandlePacket(WowOpcode::SMSG_UPDATE_LAST_INSTANCE, {36, 0, 0, 0});
    Handler.HandlePacket(WowOpcode::SMSG_UPDATE_INSTANCE_OWNERSHIP, {1, 0, 0});
    TestFalse(TEXT("A truncated ownership message cannot surface the reset option"), Handler.CanShowResetInstances());
    Handler.HandlePacket(WowOpcode::SMSG_UPDATE_INSTANCE_OWNERSHIP, {1, 0, 0, 0});
    TestTrue(TEXT("Authoritative ownership and a recent resettable dungeon enable the stock option"), Handler.CanShowResetInstances());
    Handler.SendResetInstances();
    TestTrue(TEXT("The normal menu sends the original empty reset request"), Sent.Num() == 4 &&
        Sent.Last() == WowOpcode::CMSG_RESET_INSTANCES && Payloads.Last().IsEmpty());
    Handler.HandlePacket(WowOpcode::SMSG_UPDATE_INSTANCE_OWNERSHIP, {0, 0, 0, 0});
    TestFalse(TEXT("Server can clear ownership independently of the latest map"), Handler.CanShowResetInstances());
    return true;
}
#endif
