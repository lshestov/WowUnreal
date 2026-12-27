#include "Misc/AutomationTest.h"
#include "WowTargetCycle.h"
#include "WowConnectionManager.h"
#include "WowUIManager.h"
#include "UObject/StrongObjectPtr.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowNearestTargetCycleTest, "WowUnreal.World.NearestTargetCycle",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowNearestTargetCycleTest::RunTest(const FString&)
{
    constexpr auto Enemy = EWowTargetSearch::Enemy;
    const FVector Facing(1, 0, 0);
    using Cycle = FWowTargetCycle;
    FWowTargetCycle Selector;
    TArray<Cycle::FCandidate> Candidates = {
        Cycle::Candidate(30, FVector(16, 0, 0), Facing).GetValue(),
        Cycle::Candidate(10, FVector(8, 0, 0), Facing).GetValue(),
        Cycle::Candidate(20, FVector(12, 0, 0), Facing).GetValue(),
        Cycle::Candidate(40, FVector(-2, 0, 0), Facing).GetValue(),
    };
    TestFalse(TEXT("Beyond 41 yards in front"), Cycle::Candidate(50, FVector(42, 0, 0), Facing).IsSet());
    TestFalse(TEXT("Beyond 10 yards to the side"), Cycle::Candidate(60, FVector(0, 11, 0), Facing).IsSet());
    TestEqual(TEXT("Start with nearest in the front sector"), Selector.Select(Candidates, Enemy, 1, 0, 10.0, false), uint64(10));
    TestEqual(TEXT("Second press advances"), Selector.Select(Candidates, Enemy, 1, 10, 10.15, false), uint64(20));
    TestEqual(TEXT("Third press reaches a third GUID"), Selector.Select(Candidates, Enemy, 1, 20, 10.3, false), uint64(30));
    TestEqual(TEXT("Reverse goes back one"), Selector.Select(Candidates, Enemy, 1, 30, 10.4, true), uint64(20));
    Candidates.RemoveAll([](const Cycle::FCandidate& Candidate) { return Candidate.Guid == 30; });
    TestEqual(TEXT("An invisible candidate is skipped"), Selector.Select(Candidates, Enemy, 1, 20, 10.5, false), uint64(40));
    TestEqual(TEXT("After three seconds the list resets"), Selector.Select(Candidates, Enemy, 1, 40, 13.55, false), uint64(10));
    TestEqual(TEXT("New target type rebuilds from the closest candidate"), Selector.Select(Candidates, EWowTargetSearch::Friend, 1, 10, 13.6, true), uint64(10));
    Candidates.Reset();
    TestEqual(TEXT("An empty list does not request a different target"), Selector.Select(Candidates, Enemy, 1, 10, 14.0, false), uint64(0));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowNearestTargetFiltersTest, "WowUnreal.World.NearestTargetFilters",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowNearestTargetFiltersTest::RunTest(const FString&)
{
    TStrongObjectPtr<UWowConnectionManager> Connection{NewObject<UWowConnectionManager>()};
    auto& Handler = Connection->PacketHandler;
    auto& Entities = Handler.EntityManager;
    constexpr uint64 Owner=1, Party=2, OtherParty=3, Outside=4, Enemy=5;
    Entities.LocalPlayerGuid = Owner;
    for (const uint64 Guid : {Owner, Party, OtherParty, Outside, Enemy})
    {
        auto& Unit = Entities.PromoteToTyped(Guid, WowTypeMask::PLAYER | WowTypeMask::UNIT);
        Unit.SetField(UnitField::HEALTH, 100);
    }
    Handler.GroupInfo.MemberCount = 3;
    Handler.GroupInfo.GroupType = 1;
    Handler.GroupInfo.Members.SetNum(2);
    Handler.GroupInfo.Members[0].Guid = Party;
    Handler.GroupInfo.Members[1].Guid = OtherParty;
    Handler.GroupInfo.Members[1].Group = 1;
    Entities.Find(Owner)->SetField(PlayerField::BASE, 90);
    Entities.Find(Enemy)->SetField(PlayerField::BASE, 90);
    Entities.Find(Owner)->SetField(PlayerField::BASE + 8, 1);
    Entities.Find(Enemy)->SetField(PlayerField::BASE + 8, 2);
    const auto Match = [&](uint64 Guid, EWowTargetSearch Search)
    {
        return UWowUIManager::MatchesTargetSearch(*Connection, Owner, Guid, Search);
    };
    TestTrue(TEXT("Party search uses the local subgroup"), Match(Party, EWowTargetSearch::Party)
        && !Match(OtherParty, EWowTargetSearch::Party));
    TestTrue(TEXT("Raid search includes both groups without selecting the outsider"),
        Match(Party, EWowTargetSearch::Raid) && Match(OtherParty, EWowTargetSearch::Raid)
        && !Match(Outside, EWowTargetSearch::Raid));
    TestTrue(TEXT("Enemy-player search follows duel and health state"),
        Match(Enemy, EWowTargetSearch::EnemyPlayer) && !Match(Party, EWowTargetSearch::EnemyPlayer));
    Entities.Find(Enemy)->SetField(UnitField::HEALTH, 0);
    TestFalse(TEXT("Enemy search skips corpses"), Match(Enemy, EWowTargetSearch::Enemy));
    TestTrue(TEXT("Friend-player search recognizes the party"), Match(Party, EWowTargetSearch::FriendPlayer));
    return true;
}
#endif
