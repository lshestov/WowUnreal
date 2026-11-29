#include "Misc/AutomationTest.h"
#include "Components/CanvasPanel.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"
#include "WowFrameManager.h"
#include "WowLuaVM.h"
#include "../LuaApi/LuaApiRegistry.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowGroupRollTest, "WowUnreal.Hud.GroupRollAndPvpFlags",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowGroupRollTest::RunTest(const FString&)
{
    FWowLuaVM Lua;
    Lua.Initialize();
    FWowFrameManager Frames;
    FWowEventSystem Events;
    FWowLuaContext Context;
    const TStrongObjectPtr<UCanvasPanel> Canvas(NewObject<UCanvasPanel>());
    const TStrongObjectPtr<UWowConnectionManager> Net(NewObject<UWowConnectionManager>());
    auto& Handler = Net->PacketHandler;
    Context.ConnectionManager = Net.Get();
    Context.EntityManager = &Handler.EntityManager;
    Context.EventSystem = &Events;
    Context.FrameManager = &Frames;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    Events.SetLuaVM(&Lua);
    Events.SetFrameManager(&Frames);
    Frames.SetEventSystem(&Events);
    Frames.Initialize(Canvas.Get());
    Handler.EntityManager.LocalPlayerGuid = 1;
    Handler.EntityManager.PromoteToTyped(1, WowTypeMask::PLAYER);
    TArray<uint32> Opcodes;
    TArray<TArray<uint8>> Bodies;
    Handler.OnSendPacket.BindLambda([&](uint32 Opcode, const TArray<uint8>& Body) {
        Opcodes.Add(Opcode);
        Bodies.Add(Body);
    });
    TestTrue(TEXT("Register a chat listener and exercise ordinary Lua sends"), Lua.ExecuteString(TEXT(R"LUA(
        RANDOM_ROLL_RESULT = '%s rolls %d (%d-%d)'
        OPT_OUT_LOOT_TOGGLE_ON = 'passing'; OPT_OUT_LOOT_TOGGLE_OFF = 'eligible'
        format=string.format
        RollText={}
        local f=CreateFrame('Frame'); f:RegisterEvent('CHAT_MSG_SYSTEM')
        f:SetScript('OnEvent',function(_,_,text) table.insert(RollText,text) end)
        RandomRoll('9','3'); RandomRoll(1,1000001); RandomRoll('0','80')
        SetOptOutOfLoot(1); assert(GetOptOutOfLoot()==1)
        SetOptOutOfLoot(nil); assert(GetOptOutOfLoot()==nil)
    )LUA")));
    const TArray<uint32> ExpectedOps{0x01FB, 0x0409, 0x0409};
    const TArray<TArray<uint8>> ExpectedBodies{{0,0,0,0,80,0,0,0}, {1,0,0,0}, {0,0,0,0}};
    TestTrue(TEXT("Only valid rolls and the two exact 32-bit switches were sent"), Opcodes == ExpectedOps && Bodies == ExpectedBodies);

    TArray<uint8> Reply{1,0,0,0,100,0,0,0,94,0,0,0,42,0,0,0,0,0,0,0};
    for (int32 Size=0; Size < Reply.Num(); ++Size)
        Handler.HandlePacket(WowOpcode::MSG_RANDOM_ROLL, TArray<uint8>(Reply.GetData(), Size));
    TestTrue(TEXT("Incomplete messages neither announce nor request a name"), Handler.PendingRandomRolls.IsEmpty() && Opcodes == ExpectedOps);
    Handler.HandlePacket(WowOpcode::MSG_RANDOM_ROLL, Reply);
    WowLuaApi::UpdateSocialState(Lua.GetState());
    TestTrue(TEXT("Uncached roller requests a name and keeps the result"), Opcodes.Num() == 4
        && Opcodes.Last() == WowOpcode::CMSG_NAME_QUERY && Handler.PendingRandomRolls.Num() == 1);
    Handler.PlayerNameCache.Add(42, TEXT("Neighbor"));
    WowLuaApi::UpdateSocialState(Lua.GetState());
    FWowFriendInfo Ignored;
    Ignored.Guid = 42;
    Handler.IgnoreList.Add(Ignored);
    Handler.HandlePacket(WowOpcode::MSG_RANDOM_ROLL, Reply);
    WowLuaApi::UpdateSocialState(Lua.GetState());
    TestTrue(TEXT("Localized announcements are delivered once and respect ignore"), Lua.ExecuteString(TEXT(
        "assert(#RollText==3 and RollText[1]=='passing' and RollText[2]=='eligible' and RollText[3]=='Neighbor rolls 94 (1-100)')")));
    auto* Player = Handler.EntityManager.GetLocalPlayer();
    if (!TestNotNull(TEXT("Owned player"), Player)) return false;
    Player->SetField(PlayerField::FLAGS, 0x200);
    Player->SetField(UnitField::BYTES_2, 0x500);
    WowLuaApi::UpdatePvpState(Lua.GetState());
    TestTrue(TEXT("Requested, active, and free-for-all PvP are separate flags"), Lua.ExecuteString(TEXT(
        "assert(GetPVPDesired()==1 and UnitIsPVP('player')==1 and UnitIsPVPFreeForAll('player')==1 and not IsPVPTimerRunning())")));
    Player->SetField(PlayerField::FLAGS, 0x40000);
    Player->SetField(UnitField::BYTES_2, 0x100);
    WowLuaApi::UpdatePvpState(Lua.GetState());
    TestTrue(TEXT("The Wrath timer starts on the server flag edge while the unit remains flagged"), Lua.ExecuteString(TEXT(
        "assert(GetPVPDesired()==0 and UnitIsPVP('player')==1 and not UnitIsPVPFreeForAll('player') and IsPVPTimerRunning()==1 and GetPVPTimer()>295000 and GetPVPTimer()<=301000)")));
    Player->SetField(PlayerField::FLAGS, 0);
    Player->SetField(UnitField::BYTES_2, 0);
    WowLuaApi::UpdatePvpState(Lua.GetState());
    TestTrue(TEXT("A server clear cancels the timer"), Lua.ExecuteString(TEXT("assert(not IsPVPTimerRunning() and not UnitIsPVP('player'))")));
    WowLuaApi::ClearContext(Lua.GetState());
    return true;
}
#endif
