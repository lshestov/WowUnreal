#include "WowPacketHandler.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowResurrectionPackets,"WowUnreal.Network.ResurrectionOffer",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowResurrectionPackets::RunTest(const FString&)
{
    FWowPacketHandler Handler;
    auto& Player = Handler.EntityManager.PromoteToTyped(1,WowTypeMask::PLAYER);
    Handler.EntityManager.LocalPlayerGuid=1;
    Player.SetField(UnitField::MAXHEALTH,100);
    Player.SetField(UnitField::HEALTH,0);
    TArray<uint8> Reply;
    uint32 LastOpcode=0;
    int32 Sends=0;
    Handler.OnSendPacket.BindLambda([&](uint32 Code,const TArray<uint8>& Data){
        LastOpcode=Code; Reply=Data; ++Sends;
    });
    TArray<FString> Names;
    Handler.OnResurrectRequest.AddLambda([&](const FString& Name){ Names.Add(Name); });
    const TArray<uint8> Offer={17,0,0,0,0,0,0,0, 1,0,0,0, 0, 0,0};
    Handler.HandlePacket(WowOpcode::SMSG_RESURRECT_REQUEST,Offer);
    const TArray<uint8> Guid={17,0,0,0,0,0,0,0};
    TestTrue(TEXT("Ordinary unnamed player triggers name lookup"),LastOpcode==WowOpcode::CMSG_NAME_QUERY && Reply==Guid && Names.IsEmpty());
    TArray<uint8> Name={1,17,0,'A','d','a',0,0,1,0,5,1,'A',0,'B',0,'C',0,'D',0,'E',0};
    TArray<uint8> Short=Name; Short.Pop();
    Handler.HandlePacket(WowOpcode::SMSG_NAME_QUERY_RESPONSE,Short);
    TestTrue(TEXT("Incomplete declined name cannot resolve offer"), Names.IsEmpty());
    Handler.HandlePacket(WowOpcode::SMSG_NAME_QUERY_RESPONSE,Name);
    TestTrue(TEXT("Named stock offer announced once"),Names.Num()==1 && Names[0]==TEXT("Ada"));
    Handler.RespondToResurrection(false);
    TArray<uint8> Expected=Guid; Expected.Add(0);
    TestTrue(TEXT("Decline sends full GUID + zero"), LastOpcode==WowOpcode::CMSG_RESURRECT_RESPONSE && Reply==Expected);
    Handler.RespondToResurrection(true);
    TestEqual(TEXT("A stale dialog cannot answer twice"), Sends,2);
    Handler.HandlePacket(WowOpcode::SMSG_RESURRECT_REQUEST,Offer);
    Handler.RespondToResurrection(true);
    Expected.Last()=1;
    TestTrue(TEXT("Cached player offer can be accepted"), Names.Num()==2 && Reply==Expected);
    TestEqual(TEXT("Response does not resurrect locally"),Player.GetHealth(),0);
    const TArray<uint8> Npc={12,0,0,0,0,0,0,1, 4,0,0,0,'N','p','c',0,1,1,0,0,0,0};
    Handler.HandlePacket(WowOpcode::SMSG_RESURRECT_REQUEST,Npc);
    TestTrue(TEXT("Explicit NPC name and both flags"),Names.Num()==3 && Names.Last()==TEXT("Npc") &&
        Handler.ResurrectionOffer.Sickness && Handler.ResurrectionOffer.UseTimer);
    Player.SetField(UnitField::HEALTH,100);
    Handler.RespondToResurrection(true);
    TestTrue(TEXT("Revival clears offer without another transaction"),Sends==3 && !Handler.ResurrectionOffer.Guid);
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowSpiritHealerPackets, "WowUnreal.Network.SpiritHealer",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowSpiritHealerPackets::RunTest(const FString&)
{
    FWowPacketHandler Handler;
    auto& Player = Handler.EntityManager.PromoteToTyped(1, WowTypeMask::PLAYER);
    Handler.EntityManager.LocalPlayerGuid = 1;
    constexpr uint64 Guid = 0xF13000195B012345ull;
    auto& Healer = Handler.EntityManager.PromoteToTyped(Guid, WowTypeMask::UNIT);
    Healer.SetField(UnitField::NPC_FLAGS, WowNpcFlags::SPIRIT_HEALER | WowNpcFlags::GOSSIP);
    const TArray<uint8> Offer{0x45,0x23,0x01,0x5B,0x19,0x00,0x30,0xF1};
    Handler.HandlePacket(WowOpcode::SMSG_SPIRIT_HEALER_CONFIRM, Offer);
    TestEqual(TEXT("Living players cannot start a spirit healer resurrection"), Handler.SpiritHealerGuid, uint64(0));
    Player.SetField(PlayerField::FLAGS, 0x10);
    for (int32 Size=0; Size<8; ++Size)
        Handler.HandlePacket(WowOpcode::SMSG_SPIRIT_HEALER_CONFIRM, TArray<uint8>(Offer.GetData(), Size));
    TestEqual(TEXT("All partial GUID lengths leave the pending offer empty"), Handler.SpiritHealerGuid, uint64(0));
    Handler.HandlePacket(WowOpcode::SMSG_SPIRIT_HEALER_CONFIRM, Offer);
    TestEqual(TEXT("Ghost remembers the full NPC GUID"), Handler.SpiritHealerGuid, Guid);
    int32 Sent = 0;
    Handler.OnSendPacket.BindLambda([&](uint32 Opcode,const TArray<uint8>& Body) {
        ++Sent;
        TestTrue(TEXT("Accept uses the original full, unpacked GUID"), Opcode == 0x021C && Body == Offer);
    });
    int32 Closed = 0;
    Handler.OnGossipClosed.AddLambda([&] { ++Closed; });
    Handler.GossipMenu.Guid = Guid;
    Handler.CloseGossip();
    Handler.CloseGossip();
    Handler.AcceptSpiritHealer();
    TestTrue(TEXT("Cancel closes the menu once and discards the offer without sending"), !Handler.GossipMenu.Guid && Closed == 1 && Sent == 0);
    Handler.HandlePacket(WowOpcode::SMSG_SPIRIT_HEALER_CONFIRM, Offer);
    Handler.AcceptSpiritHealer();
    Handler.AcceptSpiritHealer();
    TestEqual(TEXT("Double click sends one activation"), Sent, 1);
    Handler.GossipMenu.Guid = Guid;
    constexpr uint64 OtherGuid = Guid + 1;
    Handler.EntityManager.PromoteToTyped(OtherGuid, WowTypeMask::UNIT);
    Handler.EntityManager.Remove(OtherGuid);
    TestTrue(TEXT("An unrelated despawn keeps the conversation open"), Handler.GossipMenu.Guid == Guid && Closed == 1);
    Handler.EntityManager.Remove(Guid);
    TestTrue(TEXT("Losing visibility of the speaker closes its conversation"), !Handler.GossipMenu.Guid && Closed == 2);
    return true;
}
#endif
