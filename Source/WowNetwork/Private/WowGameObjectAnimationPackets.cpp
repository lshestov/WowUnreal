#include "WowPacketHandler.h"

void FWowPacketHandler::HandleGameObjectDespawnAnimation(FPacketReader& R)
{
    if (R.Remaining() != 8) return;
    if (auto* Object = EntityManager.FindGameObject(R.ReadU64()))
    {
        ++Object->DespawnAnimationRevision;
        EntityManager.OnEntityUpdated.Broadcast(*Object);
    }
}

#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowGameObjectDespawnPacketTest, "WowUnreal.Network.GameObjectDespawnAnimation",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowGameObjectDespawnPacketTest::RunTest(const FString&)
{
    FWowPacketHandler Handler;
    constexpr uint64 Guid = 0xF11000000A000554ULL;
    auto& Raw = Handler.EntityManager.PromoteToTyped(Guid, WowTypeMask::OBJECT | WowTypeMask::GAMEOBJECT);
    auto* Object = Handler.EntityManager.FindGameObject(Raw.Guid);
    if (!TestNotNull(TEXT("Fixture contains a known game object"), Object)) return false;
    int32 Updates = 0;
    Handler.EntityManager.OnEntityUpdated.AddLambda([&](const FWowEntity& Entity)
    {
        if (Entity.Guid == Guid) ++Updates;
    });
    const TArray<uint8> Body{0x54,0x05,0x00,0x0A,0x00,0x00,0x10,0xF1};
    Handler.HandlePacket(WowOpcode::SMSG_GAMEOBJECT_DESPAWN_ANIM, {0x54,0x05,0x00,0x0A,0x00,0x00,0x10});
    Handler.HandlePacket(WowOpcode::SMSG_GAMEOBJECT_DESPAWN_ANIM, {0x55,0x05,0x00,0x0A,0x00,0x00,0x10,0xF1});
    TestEqual(TEXT("Incomplete or unknown object does not animate the fixture"), Updates, 0);
    Handler.HandlePacket(WowOpcode::SMSG_GAMEOBJECT_DESPAWN_ANIM, Body);
    TestEqual(TEXT("Full GUID updates exactly one existing game object"), Updates, 1);
    TestEqual(TEXT("The one-shot remains pending on the same live object for visual sync"), Object->DespawnAnimationRevision, 1u);
    TestTrue(TEXT("This packet does not remove the entity before the authoritative removal arrives"),
        Handler.EntityManager.Find(Guid) == Object);
    return true;
}
#endif
