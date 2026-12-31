#include "Misc/AutomationTest.h"
#include "Components/CanvasPanel.h"
#include "Components/Image.h"
#include "Misc/ScopeExit.h"
#include "WowEventSystem.h"
#include "WowFrameManager.h"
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

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowTrainerPortraitTest, "WowUnreal.Hud.TrainerNpcPortrait",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowTrainerPortraitTest::RunTest(const FString&)
{
    FWowLuaVM Lua;
    if (!Lua.Initialize()) return false;
    const TStrongObjectPtr<UCanvasPanel> Canvas(NewObject<UCanvasPanel>());
    const TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& Handler = Connection->PacketHandler;
    auto& Entities = Handler.EntityManager;
    Entities.LocalPlayerGuid = 1;
    Entities.PromoteToTyped(1, WowTypeMask::PLAYER);
    constexpr uint64 FirstTrainer = 900, NextTrainer = 901, Merchant = 902;
    Entities.PromoteToTyped(FirstTrainer, WowTypeMask::UNIT).Entry = 2329;
    Entities.PromoteToTyped(NextTrainer, WowTypeMask::UNIT).Entry = 928;
    Entities.PromoteToTyped(Merchant, WowTypeMask::UNIT).Entry = 66;
    Handler.CreatureNameCache.Add(2329, TEXT("Michelle Belle"));
    Handler.CreatureNameCache.Add(928, TEXT("Brother Wilhelm"));
    Handler.CreatureNameCache.Add(66, TEXT("Merchant"));

    FWowFrameManager Frames;
    FWowEventSystem Events;
    FWowLuaContext Context;
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Entities;
    Context.FrameManager = &Frames;
    Context.EventSystem = &Events;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); Lua.Shutdown(); };
    Events.SetLuaVM(&Lua);
    Events.SetFrameManager(&Frames);
    Frames.SetEventSystem(&Events);
    Frames.Initialize(Canvas.Get());
    Events.CreateFrameObject(Frames.FindFrame(TEXT("UIParent")), TEXT("UIParent"));

    uint64 PortraitGuid = 0;
    bool bSetNamedPortrait = false;
    const FString PortraitName(TEXT("ClassTrainerFramePortrait"));
    Frames.OnPortrait = [&](const FString& Name, UImage* Image, uint64 Guid)
    {
        bSetNamedPortrait = Name == PortraitName && Image && Image == Frames.GetNamedTexture(PortraitName);
        PortraitGuid = Guid;
    };
    if (!TestTrue(TEXT("Create the named portrait region and use the stock trainer calls"), Lua.ExecuteString(TEXT(R"LUA(
        ClassTrainerFramePortrait = UIParent:CreateTexture('ClassTrainerFramePortrait')
        ClassTrainerNameText = UIParent:CreateFontString('ClassTrainerNameText')
        ClassTrainerNameText:SetFont([[Fonts\FRIZQT__.TTF]], 12)
        function PaintTrainer()
            SetPortraitTexture(ClassTrainerFramePortrait, 'npc')
            ClassTrainerNameText:SetText(UnitName('npc'))
        end
    )LUA")))) return false;

    const auto ReceiveTrainerList = [&](uint64 Guid)
    {
        TArray<uint8> Bytes;
        Bytes.Append(reinterpret_cast<const uint8*>(&Guid), sizeof(Guid));
        Bytes.Append({2,0,0,0, 0,0,0,0, 'H','i',0}); // type, zero offers, greeting
        Handler.HandlePacket(WowOpcode::SMSG_TRAINER_LIST, Bytes);
    };
    Handler.GossipMenu.Guid = FirstTrainer;
    ReceiveTrainerList(FirstTrainer);
    TestTrue(TEXT("Replacing gossip uses the trainer's GUID for the renderer and name without a selected target"),
        !Handler.GossipMenu.Guid && Lua.ExecuteString(TEXT("PaintTrainer(); assert(not UnitExists('target') and "
            "UnitExists('NPC') and ClassTrainerNameText:GetText()=='Michelle Belle')")) &&
        bSetNamedPortrait && PortraitGuid == FirstTrainer);

    Handler.GossipMenu.Guid = Merchant;
    ReceiveTrainerList(NextTrainer);
    TestTrue(TEXT("A subsequent trainer list replaces the portrait and takes precedence over old gossip"),
        Lua.ExecuteString(TEXT("PaintTrainer(); assert(ClassTrainerNameText:GetText()=='Brother Wilhelm')")) &&
        PortraitGuid == NextTrainer);

    Handler.Merchant.Guid = Merchant;
    Handler.Merchant.Open = true;
    TestTrue(TEXT("The resolver retains the established priority of an open merchant"),
        Lua.ExecuteString(TEXT("SetPortraitTexture('ClassTrainerFramePortrait', 'NPC'); assert(UnitName('NPC')=='Merchant')")) &&
        bSetNamedPortrait && PortraitGuid == Merchant);
    Handler.Merchant.Open = false;
    Lua.ExecuteString(TEXT("CloseTrainer()"));
    TestTrue(TEXT("Closing a trainer allows a live gossip NPC to resolve again"),
        !Handler.Trainer.Guid && Lua.ExecuteString(TEXT("PaintTrainer(); assert(UnitName('npc')=='Merchant')")) &&
        PortraitGuid == Merchant);

    Handler.CloseGossip();
    ReceiveTrainerList(Entities.LocalPlayerGuid);
    TestTrue(TEXT("A self trainer does not become the NPC or expose a stale portrait"),
        Lua.ExecuteString(TEXT("SetPortraitTexture(ClassTrainerFramePortrait, 'npc'); assert(not UnitExists('npc'))")) &&
        PortraitGuid == 0);
    return true;
}
#endif
