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
#endif
