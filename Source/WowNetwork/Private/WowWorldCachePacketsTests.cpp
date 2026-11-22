#include "WowPacketHandler.h"
#include "Formats/Dbc/DbcStore.h"
#include "Mpq/MpqManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowWorldQueryCacheTest, "WowUnreal.Network.WorldQueryCacheAndDismount",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowWorldQueryCacheTest::RunTest(const FString&)
{
    FWowPacketHandler Handler;
    Handler.HandlePacket(WowOpcode::SMSG_CLIENTCACHE_VERSION, {1,0,0,0});
    Handler.QuestTemplates.FindOrAdd(42);
    Handler.MissingGameObjects.Add(77);
    Handler.RequestedItems.Add(12);
    Handler.HandlePacket(WowOpcode::SMSG_CLIENTCACHE_VERSION, {2,0,0});
    Handler.HandlePacket(WowOpcode::SMSG_CLIENTCACHE_VERSION, {1,0,0,0});
    TestTrue(TEXT("Same or malformed version keeps cache"), Handler.QuestTemplates.Contains(42));
    Handler.HandlePacket(WowOpcode::SMSG_CLIENTCACHE_VERSION, {2,0,0,0});
    TestFalse(TEXT("New version invalidates quest templates"), Handler.QuestTemplates.Contains(42));
    TestFalse(TEXT("New version invalidates negative lookups"), Handler.MissingGameObjects.Contains(77));
    TestFalse(TEXT("Invalidated items can be requested again"), Handler.RequestedItems.Contains(12));
    Handler.HandlePacket(WowOpcode::SMSG_LEARNED_DANCE_MOVES, {1,0,0,0, 0,0,0,128});
    Handler.HandlePacket(WowOpcode::SMSG_LEARNED_DANCE_MOVES, {0,0,0,0});
    TestEqual(TEXT("The full 64-bit dance unlock mask survives truncation"), Handler.LearnedDanceMoves, uint64(0x8000000000000001ull));

    auto& Vehicle = Handler.EntityManager.PromoteToTyped(42, WowTypeMask::UNIT);
    auto& Rider = Handler.EntityManager.PromoteToTyped(43, WowTypeMask::UNIT);
    Vehicle.SetField(UnitField::MOUNTDISPLAYID, 777);
    Rider.Movement.TransportGuid = 42;
    int32 DismountSounds = 0;
    Handler.OnObjectSound.AddLambda([&](uint32 Sound, uint64 Source)
    {
        if (Sound == 3089 && Source == 42) ++DismountSounds;
    });
    Handler.HandlePacket(WowOpcode::SMSG_DISMOUNT, {1,42});
    TestEqual(TEXT("Occupied mount is preserved"), Vehicle.GetField(UnitField::MOUNTDISPLAYID), 777u);
    Rider.Movement.TransportGuid = 0;
    Handler.HandlePacket(WowOpcode::SMSG_LEARNED_DANCE_MOVES, {0,0,0,0,0,0,0,0});
    TestEqual(TEXT("Last passenger leaving completes dismount"), Vehicle.GetField(UnitField::MOUNTDISPLAYID), 0u);
    Handler.HandlePacket(WowOpcode::SMSG_DISMOUNT, {1,42});
    TestEqual(TEXT("Repeated teardown emits one dismount sound"), DismountSounds, 1);
    Vehicle.SetField(UnitField::MOUNTDISPLAYID, 777);
    Handler.HandlePacket(WowOpcode::SMSG_DISMOUNT, {1,42,0});
    TestEqual(TEXT("Malformed dismount does not change mount"), Vehicle.GetField(UnitField::MOUNTDISPLAYID), 777u);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowCreatureReactionSoundsTest, "WowUnreal.Network.CreatureReactionSounds",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowCreatureReactionSoundsTest::RunTest(const FString&)
{
    FString DataPath;
    if (!FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath))
    {
        AddWarning(TEXT("Matching MPQ path is required for the creature reaction audio fixture"));
        return true;
    }
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Original game data opens"), Mpq.Initialize(DataPath))) return false;
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
    FWowPacketHandler Handler;
    auto& Kobold = Handler.EntityManager.PromoteToTyped(99, WowTypeMask::UNIT);
    Kobold.SetField(UnitField::DISPLAYID, 26);
    TArray<uint32> Kits;
    Handler.OnCreatureReactionSound.AddLambda([&](uint32 Kit, uint64 Guid)
    {
        TestEqual(TEXT("Sound stays on its world unit"), Guid, uint64(99));
        Kits.Add(Kit);
    });
    TArray<uint8> Frame = {99,0,0,0,0,0,0,0, 0,0,0,0};
    for (uint8 Reaction : {0,1,2,3,4})
    {
        Frame[8] = Reaction;
        Handler.HandlePacket(WowOpcode::SMSG_AI_REACTION, Frame);
    }
    Frame.Pop();
    Handler.HandlePacket(WowOpcode::SMSG_AI_REACTION, Frame);
    TestTrue(TEXT("Original Kobold alert and aggro sound kits"), Kits == TArray<uint32>({1107u,694u}));
    return true;
}
#endif
