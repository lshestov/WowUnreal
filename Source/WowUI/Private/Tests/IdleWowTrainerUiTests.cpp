#include "Misc/AutomationTest.h"
#include "WowConnectionManager.h"
#include "WowLuaVM.h"
#include "../LuaApi/LuaApiRegistry.h"
#include "UObject/StrongObjectPtr.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowTrainerUiTest, "WowUnreal.Hud.TrainerServices",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowTrainerUiTest::RunTest(const FString&)
{
    FWowLuaVM Lua;
    Lua.Initialize();
    const TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    FWowLuaContext Context;
    auto& Handler = Connection->PacketHandler;
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Handler.EntityManager;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    Handler.EntityManager.LocalPlayerGuid = 1;
    auto& Player = Handler.EntityManager.PromoteToTyped(1, WowTypeMask::PLAYER);
    Player.SetField(PlayerField::COINAGE, 100);
    Player.SetField(PlayerField::CHARACTER_POINTS1, 4);
    Player.SetField(PlayerField::CHARACTER_POINTS2, 2);

    auto& Trainer = Handler.Trainer;
    Trainer.Guid = 900;
    Trainer.Greeting = TEXT("Which skill would you like to learn?");
    Trainer.Offers.SetNum(3);
    auto& Available = Trainer.Offers[0];
    Available.Spell = 1000501;
    Available.Cost = 32;
    Available.TalentCost = 1;
    Available.Level = 4;
    auto& Unavailable = Trainer.Offers[1];
    Unavailable.Spell = 1000502;
    Unavailable.Cost = 60;
    Unavailable.Level = 10;
    Unavailable.State = 1;
    Unavailable.RequiredSpells[0] = 1000100;
    Unavailable.RequiredSpells[2] = 1000101;
    Handler.KnownSpells.Add(1000100);
    auto& Used = Trainer.Offers[2];
    Used.Spell = 1000503;
    Used.State = 2;
    ++Handler.TrainerRevision;

    int32 Purchases = 0;
    Handler.OnSendPacket.BindLambda([&](uint32 Opcode, const TArray<uint8>& Payload)
    {
        if (Opcode != WowOpcode::CMSG_TRAINER_BUY_SPELL) return;
        FPacketReader Reader(Payload);
        TestTrue(TEXT("The selected offer sends the trainer GUID and server spell ID"),
            Reader.ReadU64() == 900 && Reader.ReadU32() == Available.Spell && !Reader.Remaining());
        ++Purchases;
    });

    TestTrue(TEXT("Default filters group visible offers and auto-select the first learnable skill"), Lua.ExecuteString(TEXT(R"LUA(
        assert(GetTrainerGreetingText() == 'Which skill would you like to learn?')
        assert(GetNumTrainerServices() == 3 and select(3, GetTrainerServiceInfo(1)) == 'header')
        assert(select(2, GetTrainerServiceInfo(1)) == '')
        assert(GetTrainerSelectionIndex() == 2 and select(3, GetTrainerServiceInfo(2)) == 'available')
        assert(select(3, GetTrainerServiceInfo(3)) == 'unavailable' and GetTrainerServiceLevelReq(3) == 10)
        local money,talent,profession = GetTrainerServiceCost(2)
        assert(money == 32 and talent == 1 and profession == 0)
        local talentPoints,professionPoints = UnitCharacterPoints('player')
        assert(talentPoints == 4 and professionPoints == 2)
        assert(GetTrainerServiceNumAbilityReq(3) == 2)
        assert(select(2, GetTrainerServiceAbilityReq(3,1)))
        assert(not select(2, GetTrainerServiceAbilityReq(3,2)))
    )LUA")));

    TestTrue(TEXT("Stock header controls keep headers visible and avoid selecting hidden services"), Lua.ExecuteString(TEXT(R"LUA(
        CollapseTrainerSkillLine(1)
        assert(GetNumTrainerServices() == 1 and not GetTrainerSelectionIndex())
        assert(not select(4, GetTrainerServiceInfo(1)))
        ExpandTrainerSkillLine(0)
        assert(GetNumTrainerServices() == 3 and GetTrainerSelectionIndex() == 2)
        SetTrainerSkillLineFilter(1, 0)
        assert(GetNumTrainerServices() == 0 and not GetTrainerSkillLineFilter(1))
        SetTrainerSkillLineFilter(0)
        assert(GetNumTrainerServices() == 3 and GetTrainerSkillLineFilter(1))
    )LUA")));

    TestTrue(TEXT("Unavailable or already learned rows cannot produce a purchase"), Lua.ExecuteString(TEXT(R"LUA(
        BuyTrainerService(3)
        SetTrainerServiceTypeFilter('used', 1, 1)
        assert(GetNumTrainerServices() == 2 and select(3, GetTrainerServiceInfo(2)) == 'used')
        BuyTrainerService(2)
        SetTrainerServiceTypeFilter('available', 1, 1)
        assert(GetNumTrainerServices() == 2 and select(3, GetTrainerServiceInfo(2)) == 'available')
    )LUA")));
    TestEqual(TEXT("Filtering never sends a purchase"), Purchases, 0);
    TestTrue(TEXT("Duplicate clicks are coalesced while a purchase is pending"), Lua.ExecuteString(TEXT("BuyTrainerService(2); BuyTrainerService(2)")));
    TestEqual(TEXT("Exactly one real request"), Purchases, 1);
    TestTrue(TEXT("Closing hides the previous trainer's cached rows"), Lua.ExecuteString(TEXT("CloseTrainer(); assert(GetNumTrainerServices() == 0)")));
    WowLuaApi::ClearContext(Lua.GetState());
    return true;
}
#endif
