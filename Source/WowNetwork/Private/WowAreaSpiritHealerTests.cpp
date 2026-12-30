#include "WowPacketHandler.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowAreaSpiritHealerTest, "WowUnreal.Network.AreaSpiritHealer",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowAreaSpiritHealerTest::RunTest(const FString&)
{
    FWowPacketHandler Handler;
    auto& State = Handler.AreaSpiritHealer;
    auto& Entities = Handler.EntityManager;
    constexpr uint64 PlayerGuid = 1;
    constexpr uint64 GuideGuid = 0xF130000015001234ull;
    constexpr uint64 OtherGuid = 0xF130000015001235ull;
    Entities.LocalPlayerGuid = PlayerGuid;
    auto& Player = Entities.PromoteToTyped(PlayerGuid, WowTypeMask::PLAYER | WowTypeMask::UNIT);
    Player.SetField(UnitField::FACTIONTEMPLATE, 1);
    auto& Guide = Entities.PromoteToTyped(GuideGuid, WowTypeMask::UNIT);
    Guide.SetField(UnitField::FACTIONTEMPLATE, 1);
    Guide.SetField(UnitField::NPC_FLAGS, WowNpcFlags::SPIRIT_GUIDE);
    Guide.Movement.Position = FVector(20., 0., 0.);
    auto& Other = Entities.PromoteToTyped(OtherGuid, WowTypeMask::UNIT);
    Other.SetField(UnitField::FACTIONTEMPLATE, 0);
    Other.SetField(UnitField::NPC_FLAGS, WowNpcFlags::SPIRIT_GUIDE);
    Other.Movement.Position = FVector(1., 0., 0.);
    TArray<uint32> Sent;
    TArray<uint8> Body;
    Handler.OnSendPacket.BindLambda([&](uint32 Op, const TArray<uint8>& Data) { Sent.Add(Op); Body = Data; });
    const auto Timer = [](uint64 Guid, uint32 Ms)
    {
        TArray<uint8> Bytes;
        Bytes.Append(reinterpret_cast<const uint8*>(&Guid), sizeof(Guid));
        Bytes.Append(reinterpret_cast<const uint8*>(&Ms), sizeof(Ms));
        return Bytes;
    };
    const auto CheckGuidPacket = [&](uint32 Op)
    {
        FPacketReader Wire(Body);
        return !Sent.IsEmpty() && Sent.Last() == Op && Body.Num() == 8 && Wire.ReadU64() == GuideGuid;
    };

    Handler.UpdateAreaSpiritHealer();
    TestTrue(TEXT("A living player and an unsolicited timer cannot enter the flow"), Sent.IsEmpty() && !State.Guid);
    Handler.HandlePacket(WowOpcode::SMSG_AREA_SPIRIT_HEALER_TIME, Timer(GuideGuid, 27000));
    Player.SetField(PlayerField::FLAGS, 0x10);
    Handler.UpdateAreaSpiritHealer();
    Handler.UpdateAreaSpiritHealer();
    TestTrue(TEXT("A ghost at entry range queries the friendly guide once with an unpacked GUID"),
        Sent.Num() == 1 && CheckGuidPacket(WowOpcode::CMSG_AREA_SPIRIT_HEALER_QUERY) &&
        State.Guid == GuideGuid && !State.bInRange && Handler.GetAreaSpiritHealerTime() == 0 && !Handler.AcceptAreaSpiritHeal());

    const auto ValidTime = Timer(GuideGuid, 27900);
    for (int32 Length = 0; Length < ValidTime.Num(); ++Length)
        Handler.HandlePacket(WowOpcode::SMSG_AREA_SPIRIT_HEALER_TIME, TArray<uint8>(ValidTime.GetData(), Length));
    auto ExtraTime = ValidTime;
    ExtraTime.Add(0);
    Handler.HandlePacket(WowOpcode::SMSG_AREA_SPIRIT_HEALER_TIME, ExtraTime);
    Handler.HandlePacket(WowOpcode::SMSG_AREA_SPIRIT_HEALER_TIME, Timer(OtherGuid, 28000));
    Handler.HandlePacket(WowOpcode::SMSG_AREA_SPIRIT_HEALER_TIME, Timer(GuideGuid, 0));
    Handler.HandlePacket(WowOpcode::SMSG_AREA_SPIRIT_HEALER_TIME, Timer(GuideGuid, 30001));
    TestFalse(TEXT("Malformed, stale, zero and excessive timers do not open an offer"), State.bInRange);
    Handler.HandlePacket(WowOpcode::SMSG_AREA_SPIRIT_HEALER_TIME, ValidTime);
    const uint32 OpenRevision = State.Revision;
    TestTrue(TEXT("A valid timer opens the offer and exposes whole seconds"),
        State.bInRange && Handler.GetAreaSpiritHealerTime() == 27 && Sent.Num() == 1);
    const double OriginalDeadline = State.Deadline;
    Handler.HandlePacket(WowOpcode::SMSG_AREA_SPIRIT_HEALER_TIME, Timer(GuideGuid, 28900));
    TestTrue(TEXT("A duplicate timer cannot extend the countdown or repeat the open event"),
        State.Revision == OpenRevision && State.Deadline == OriginalDeadline);
    TestTrue(TEXT("Accept sends one queue packet and does not synthesize the waiting aura"),
        Handler.AcceptAreaSpiritHeal() && !Handler.AcceptAreaSpiritHeal() && Sent.Num() == 2 &&
        CheckGuidPacket(WowOpcode::CMSG_AREA_SPIRIT_HEALER_QUEUE) && !Player.Auras[2].bActive);

    TestTrue(TEXT("Cancel between sending the queue request and receiving its aura"),
        Handler.CancelAreaSpiritHeal() && !Handler.CancelAreaSpiritHeal() && Sent.Num() == 3 &&
        Sent.Last() == WowOpcode::CMSG_CANCEL_AURA && Body == TArray<uint8>{0x18, 0x0A, 0, 0} &&
        !State.bInRange && State.Revision != OpenRevision);
    const TArray<uint8> WaitingAura = {1, 1, 2, 0x18, 0x0A, 0, 0, 0x08, 60, 0};
    const TArray<uint8> RemovedAura = {1, 1, 2, 0, 0, 0, 0};
    Handler.HandlePacket(WowOpcode::SMSG_AURA_UPDATE, WaitingAura);
    Handler.UpdateAreaSpiritHealer();
    Handler.HandlePacket(WowOpcode::SMSG_AURA_UPDATE, RemovedAura);
    Handler.UpdateAreaSpiritHealer();
    Handler.HandlePacket(WowOpcode::SMSG_AREA_SPIRIT_HEALER_TIME, ValidTime);
    TestTrue(TEXT("A delayed aura and timer cannot reopen a cancelled guide while the ghost stays nearby"),
        !State.bInRange && State.Guid == GuideGuid && Sent.Num() == 3);

    TestTrue(TEXT("Clicking the same guide after cancellation reissues the query without moving"),
        Handler.RequestAreaSpiritHealer(GuideGuid) && !Handler.RequestAreaSpiritHealer(GuideGuid) &&
        Sent.Num() == 4 && CheckGuidPacket(WowOpcode::CMSG_AREA_SPIRIT_HEALER_QUERY));
    Handler.HandlePacket(WowOpcode::SMSG_AREA_SPIRIT_HEALER_TIME, ValidTime);
    TestTrue(TEXT("The new answer reopens the offer after an explicit click"), State.bInRange);

    Player.Movement.Position = FVector(-2., 0., 0.);
    Handler.UpdateAreaSpiritHealer();
    TestEqual(TEXT("Exactly 22 yards keeps the current guide"), State.Guid, GuideGuid);
    Player.Movement.Position = FVector(-2.01, 0., 0.);
    Handler.UpdateAreaSpiritHealer();
    TestTrue(TEXT("Leaving the outer ring releases the guide without a redundant cancel"), !State.Guid && Sent.Num() == 4);
    Player.Movement.Position = FVector(-0.01, 0., 0.);
    Handler.UpdateAreaSpiritHealer();
    TestTrue(TEXT("The outer ring cannot select a new guide"), !State.Guid && Sent.Num() == 4);
    Player.Movement.Position = FVector::ZeroVector;
    Handler.UpdateAreaSpiritHealer();
    TestTrue(TEXT("Re-entering the inner ring starts a new query"), Sent.Num() == 5 &&
        CheckGuidPacket(WowOpcode::CMSG_AREA_SPIRIT_HEALER_QUERY));
    Handler.HandlePacket(WowOpcode::SMSG_AREA_SPIRIT_HEALER_TIME, ValidTime);
    Handler.HandlePacket(WowOpcode::SMSG_AURA_UPDATE, WaitingAura);
    Handler.UpdateAreaSpiritHealer();
    TestFalse(TEXT("An existing authoritative waiting aura prevents an extra queue request"), Handler.AcceptAreaSpiritHeal());
    State.Deadline = FPlatformTime::Seconds() - 1.;
    TestEqual(TEXT("An expired timer clamps to zero"), Handler.GetAreaSpiritHealerTime(), 0);
    Player.Movement.Position = FVector(-4., 0., 0.);
    Handler.UpdateAreaSpiritHealer();
    TestTrue(TEXT("Leaving with a confirmed aura cancels once and closes"), Sent.Num() == 6 &&
        Sent.Last() == WowOpcode::CMSG_CANCEL_AURA && !State.Guid && !State.bInRange && Player.Auras[2].bActive);
    Handler.ResetAreaSpiritHealer();
    Handler.HandlePacket(WowOpcode::SMSG_AREA_SPIRIT_HEALER_TIME, ValidTime);
    TestTrue(TEXT("A world reset discards late packets without sending anything"), Sent.Num() == 6 && !State.Guid && !State.bInRange);

    Handler.HandlePacket(WowOpcode::SMSG_AURA_UPDATE, RemovedAura);
    Player.Movement.Position = FVector::ZeroVector;
    Handler.UpdateAreaSpiritHealer();
    Handler.HandlePacket(WowOpcode::SMSG_AREA_SPIRIT_HEALER_TIME, ValidTime);
    TestTrue(TEXT("The next wave starts a new queue"), Handler.AcceptAreaSpiritHeal() && Sent.Num() == 8);
    Handler.HandlePacket(WowOpcode::SMSG_AURA_UPDATE, WaitingAura);
    Handler.UpdateAreaSpiritHealer();
    State.Deadline = FPlatformTime::Seconds() - 1.;
    Player.SetField(PlayerField::FLAGS, 0);
    Handler.UpdateAreaSpiritHealer();
    Handler.UpdateAreaSpiritHealer();
    TestTrue(TEXT("Resurrection at an expired deadline cancels the waiting aura once, without removing it locally"),
        !State.Guid && !State.bInRange && Sent.Num() == 9 && Sent.Last() == WowOpcode::CMSG_CANCEL_AURA &&
        Body == TArray<uint8>{0x18, 0x0A, 0, 0} && Player.Auras[2].bActive);
    Handler.HandlePacket(WowOpcode::SMSG_AURA_UPDATE, RemovedAura);
    Handler.UpdateAreaSpiritHealer();
    TestTrue(TEXT("Only the server removes the waiting aura"), !Player.Auras[2].bActive && Sent.Num() == 9);
    return true;
}
#endif
