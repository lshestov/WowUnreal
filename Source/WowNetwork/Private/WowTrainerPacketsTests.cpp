#include "WowPacketHandler.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowTrainerPackets, "WowUnreal.Network.TrainerPackets",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowTrainerPackets::RunTest(const FString&)
{
    FWowPacketHandler Handler;
    const TArray<uint8> List = {
        1,2,0,0,0,0,3,4, 2,0,0,0, 1,0,0,0,
        49,0,0,0, 0, 225,0,0,0, 0,0,0,0, 1,0,0,0,
        10, 164,0,0,0, 25,0,0,0, 9,0,0,0, 10,0,0,0, 11,0,0,0, 'H','i',0
    };
    TArray<uint32> Sent;
    TArray<uint8> LastRequest;
    Handler.OnSendPacket.BindLambda([&](uint32 Opcode,const TArray<uint8>& Bytes){ Sent.Add(Opcode); LastRequest=Bytes; });
    Handler.HandlePacket(WowOpcode::SMSG_TRAINER_LIST,List);
    if (!TestEqual(TEXT("Offer received"),Handler.Trainer.Offers.Num(),1)) return false;
    TestEqual(TEXT("Greeting follows all requirements"),Handler.Trainer.Greeting,FString(TEXT("Hi")));
    TestEqual(TEXT("Profession cost"),Handler.Trainer.Offers[0].ProfessionCost,1u);
    TestEqual(TEXT("Last prerequisite"),Handler.Trainer.Offers[0].RequiredSpells[2],11u);
    TArray<uint8> Bad=List;
    Bad.Pop();
    Handler.HandlePacket(WowOpcode::SMSG_TRAINER_LIST,Bad);
    TestEqual(TEXT("Truncated greeting preserves panel"),Handler.TrainerRevision,1u);

    Handler.HandlePacket(WowOpcode::SMSG_SEND_UNLEARN_SPELLS,{1,0,0,0, 49,0,0,0});
    Handler.BuyTrainerSpell(49);
    TestTrue(TEXT("Superseded offer cannot be bought"), Sent.IsEmpty());
    Handler.HandlePacket(WowOpcode::SMSG_SEND_UNLEARN_SPELLS,{0,0,0,0});
    Handler.BuyTrainerSpell(49);
    const TArray<uint8> Purchase={1,2,0,0,0,0,3,4, 49,0,0,0};
    TestTrue(TEXT("Buy writes full trainer GUID and offered spell"),Sent.Num()==1 &&
        Sent[0]==WowOpcode::CMSG_TRAINER_BUY_SPELL && LastRequest==Purchase);
    Handler.BuyTrainerSpell(49);
    TestEqual(TEXT("No second purchase while pending"),Sent.Num(),1);
    TArray<uint8> Failure=Purchase;
    Failure.Append({1,0,0,0});
    Handler.HandlePacket(WowOpcode::SMSG_TRAINER_BUY_FAILED,Failure);
    TestEqual(TEXT("Failed transaction leaves the offer available"),Handler.Trainer.Offers[0].State,uint8(0));
    Handler.BuyTrainerSpell(49);
    Handler.HandlePacket(WowOpcode::SMSG_TRAINER_BUY_SUCCEEDED,Purchase);
    TestEqual(TEXT("Successful purchase becomes used"),Handler.Trainer.Offers[0].State,uint8(2));
    TestTrue(TEXT("Updated prices and new ranks requested from same trainer"),Sent.Num()==3 &&
        Sent.Last()==WowOpcode::CMSG_TRAINER_LIST && LastRequest==TArray<uint8>({1,2,0,0,0,0,3,4}));
    Handler.CloseTrainer();
    Handler.HandlePacket(WowOpcode::SMSG_TRAINER_BUY_SUCCEEDED,Purchase);
    TestTrue(TEXT("Late purchase cannot reopen a closed trainer"),Handler.Trainer.Guid==0 && Sent.Num()==3);
    return true;
}
#endif
