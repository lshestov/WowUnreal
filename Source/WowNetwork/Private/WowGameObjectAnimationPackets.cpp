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

void FWowPacketHandler::HandleGameObjectCustomAnimation(FPacketReader& R)
{
    if (R.Remaining() != 12) return;
    auto* Object = EntityManager.FindGameObject(R.ReadU64());
    const uint32 Animation = R.ReadU32();
    if (!Object || Object->GetGameObjectType() != WowGameObjectType::FISHING_NODE || Animation >= 4) return;
    Object->FishingAnimation = uint8(Animation);
    ++Object->FishingAnimationRevision;
    EntityManager.OnEntityUpdated.Broadcast(*Object);
}

void FWowPacketHandler::HandleFishNotHooked(FPacketReader& R)
{
    if (!R.Remaining()) OnFishingNotice.Broadcast(false);
}

void FWowPacketHandler::HandleFishEscaped(FPacketReader& R)
{
    if (!R.Remaining()) OnFishingNotice.Broadcast(true);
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

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowFishingBitePacketTest, "WowUnreal.Network.FishingBite",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowFishingBitePacketTest::RunTest(const FString&)
{
    FWowPacketHandler Handler;
    constexpr uint64 Guid = 0xF110008B07000554ULL;
    auto& Object = static_cast<FWowGameObjectEntity&>(Handler.EntityManager.PromoteToTyped(Guid,
        WowTypeMask::OBJECT | WowTypeMask::GAMEOBJECT));
    const TArray<uint8> Bite{0x54,0x05,0x00,0x07,0x8B,0x00,0x10,0xF1,0,0,0,0};
    Handler.HandlePacket(WowOpcode::SMSG_GAMEOBJECT_CUSTOM_ANIM, Bite);
    TestEqual(TEXT("An unrelated game object cannot receive a fishing bite"), Object.FishingAnimationRevision, 0u);
    Object.SetField(GameObjectField::BYTES_1, 1u | (WowGameObjectType::FISHING_NODE << 8));
    int32 Updates = 0;
    Handler.EntityManager.OnEntityUpdated.AddLambda([&](const FWowEntity& Entity) { if (Entity.Guid == Guid) ++Updates; });
    auto Malformed = Bite;
    Malformed.Last() = 1; // 0x01000000 is outside the four custom slots.
    Handler.HandlePacket(WowOpcode::SMSG_GAMEOBJECT_CUSTOM_ANIM, Malformed);
    Malformed.Pop();
    Handler.HandlePacket(WowOpcode::SMSG_GAMEOBJECT_CUSTOM_ANIM, Malformed);
    TestEqual(TEXT("Malformed custom animation cannot refresh the bobber"), Updates, 0);
    Handler.HandlePacket(WowOpcode::SMSG_GAMEOBJECT_CUSTOM_ANIM, Bite);
    TestEqual(TEXT("Custom0 queues one animation on the matching bobber"), Object.FishingAnimationRevision, 1u);
    TestEqual(TEXT("A bite leaves the replicated display state alone"), Object.GetGameObjectState(), uint8(1));
    TestEqual(TEXT("A bite refreshes the world actor once"), Updates, 1);
    TArray<bool> Notices;
    Handler.OnFishingNotice.AddLambda([&](bool bEscaped) { Notices.Add(bEscaped); });
    Handler.HandlePacket(WowOpcode::SMSG_FISH_NOT_HOOKED, {1});
    Handler.HandlePacket(WowOpcode::SMSG_FISH_NOT_HOOKED, {});
    Handler.HandlePacket(WowOpcode::SMSG_FISH_ESCAPED, {});
    TestTrue(TEXT("Only complete fishing outcomes publish localized notices"), Notices == TArray<bool>{false, true});
    return true;
}
#endif
