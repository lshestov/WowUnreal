#include "Misc/AutomationTest.h"
#include "Components/CanvasPanel.h"
#include "Engine/GameInstance.h"
#include "Misc/ScopeExit.h"
#include "Subsystems/SubsystemCollection.h"
#include "UObject/StrongObjectPtr.h"
#include "WowEventSystem.h"
#include "WowFrameManager.h"
#include "WowLuaVM.h"
#include "WowUIManager.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "WowGameplayController.h"
#include "WowConnectionManager.h"
#include "WowUpdateFields.h"

#if WITH_DEV_AUTOMATION_TESTS
namespace
{
struct FTargetWire
{
    TArray<uint8> Data;
    template<typename T> FTargetWire& Add(T Value)
    { Data.Append(reinterpret_cast<const uint8*>(&Value),sizeof(Value)); return *this; }
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowTargetLifecycleTest,"WowUnreal.World.TargetDeathAndLootLifecycle",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FIdleWowTargetLifecycleTest::RunTest(const FString&)
{
    UWorld* World=UWorld::CreateWorld(EWorldType::Game,false);
    if(!TestNotNull(TEXT("Test world"),World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    auto* Controller=World->SpawnActor<AWowGameplayController>();
    Controller->ConnectionManager=NewObject<UWowConnectionManager>(Controller);
    Controller->BindEntityEvents();
    auto& Connection=*Controller->ConnectionManager;
    auto& H=Connection.PacketHandler;
    constexpr uint64 Corpse=0xF130000006000101ULL,Other=0xF130000006000102ULL,Player=2;
    H.EntityManager.LocalPlayerGuid=1;
    for(const uint64 Guid:{Corpse,Other,Player})
    {
        auto& Unit=H.EntityManager.PromoteToTyped(Guid,WowTypeMask::OBJECT|WowTypeMask::UNIT|(Guid==Player?WowTypeMask::PLAYER:0));
        Unit.SetField(UnitField::HEALTH,50); Unit.SetField(UnitField::MAXHEALTH,50);
    }
    auto Health=[&](uint64 Guid,uint32 Value)
    {
        FTargetWire W; W.Add(uint32(1)).Add(uint8(0)).Add(uint8(0xff)).Add(Guid);
        const uint8 Blocks=UnitField::HEALTH/32+1; W.Add(Blocks);
        for(uint8 I=0;I<Blocks;++I) W.Add(uint32(I==UnitField::HEALTH/32?1u<<(UnitField::HEALTH%32):0));
        W.Add(Value); H.HandlePacket(WowOpcode::SMSG_UPDATE_OBJECT,W.Data);
    };
    auto Selected=[&](uint64 Guid)
    { return Controller->TargetGuid==Guid && uint64(Connection.GetTargetGuid())==Guid; };
    auto OpenLoot=[&](uint32 Gold,bool Item)
    {
        FTargetWire W; W.Add(Corpse).Add(uint8(1)).Add(Gold).Add(uint8(Item?1:0));
        if(Item) W.Add(uint8(0)).Add(uint32(117)).Add(uint32(1)).Add(uint32(0)).Add(uint32(0)).Add(uint32(0)).Add(uint8(0));
        H.HandlePacket(WowOpcode::SMSG_LOOT_RESPONSE,W.Data);
    };
    auto Release=[&](uint64 Guid,uint8 Success)
    { FTargetWire W; W.Add(Guid).Add(Success); H.HandlePacket(WowOpcode::SMSG_LOOT_RELEASE_RESPONSE,W.Data); };

    Controller->SetTarget(Corpse); Health(Corpse,0);
    TestTrue(TEXT("Authoritative creature death clears both selection views"),Selected(0));
    TestTrue(TEXT("Deselecting preserves the corpse for loot"),H.EntityManager.Find(Corpse) && H.EntityManager.Find(Corpse)->GetHealth()==0);
    Controller->SetTarget(Corpse); Health(Corpse,0);
    TestTrue(TEXT("A deliberate corpse selection survives repeated zero-health updates"),Selected(Corpse));
    Health(Corpse,50); Controller->SetTarget(0); Connection.SendSetSelection(Corpse); Health(Corpse,0);
    TestTrue(TEXT("Death also clears a fresh Lua selection before controller synchronization"),Selected(0));
    Controller->SetTarget(Player); Health(Player,0);
    TestTrue(TEXT("A dead player remains selected for resurrection"),Selected(Player));

    Health(Corpse,50); Controller->SetTarget(Corpse);
    Connection.SendSetSelection(Other); Health(Corpse,0);
    TestEqual(TEXT("Death cannot overwrite a newer Lua selection before controller synchronization"),uint64(Connection.GetTargetGuid()),Other);
    Controller->SetTarget(Corpse);
    int32 Completed=0; uint64 CompletedGuid=0;
    H.OnLootCompleted.AddLambda([&](uint64 Guid){++Completed; CompletedGuid=Guid;});
    OpenLoot(17,true); Release(Corpse,1);
    TestTrue(TEXT("Closing an uncollected corpse preserves selection"),Selected(Corpse) && Completed==0);
    OpenLoot(17,true);
    H.HandlePacket(WowOpcode::SMSG_LOOT_CLEAR_MONEY,{});
    Release(Corpse,1);
    TestTrue(TEXT("Uncollected items still prevent completion after collecting money"),Selected(Corpse) && Completed==0);
    OpenLoot(17,true);
    H.HandlePacket(WowOpcode::SMSG_LOOT_REMOVED,{0});
    Release(Corpse,1);
    TestTrue(TEXT("Uncollected money still prevents completion after collecting items"),Selected(Corpse) && Completed==0);
    OpenLoot(17,true);
    H.HandlePacket(WowOpcode::SMSG_LOOT_REMOVED,{0});
    H.HandlePacket(WowOpcode::SMSG_LOOT_CLEAR_MONEY,{});
    TestTrue(TEXT("The final slot acknowledgement alone waits for the server release"),Selected(Corpse) && H.Loot.Open);
    Release(Other,1); Release(Corpse,0); Release(Corpse,2);
    TestTrue(TEXT("Stale, denied and malformed releases cannot clear the corpse"),Selected(Corpse) && H.Loot.Open && Completed==0);
    Release(Corpse,1);
    TestTrue(TEXT("Exhausted loot acknowledgement clears the exact corpse selection"),Selected(0) && !H.Loot.Open && Completed==1 && CompletedGuid==Corpse);
    Controller->SetTarget(Corpse); Release(Corpse,1);
    TestTrue(TEXT("A duplicate release cannot clear a newly selected corpse"),Selected(Corpse) && Completed==1);
    OpenLoot(0,false); Connection.SendSetSelection(Other); Release(Corpse,1);
    TestEqual(TEXT("Delayed loot completion never clears a different new selection"),uint64(Connection.GetTargetGuid()),Other);
    Controller->SetTarget(Corpse); OpenLoot(0,false); Health(Corpse,50); Release(Corpse,1);
    TestTrue(TEXT("A resurrected creature is not deselected by old loot completion"),Selected(Corpse));

    Controller->Destroy(); World->DestroyWorld(false); GEngine->DestroyWorldContext(World);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowTargetHistoryAssistTest, "WowUnreal.Hud.TargetHistoryAndAssist",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowTargetHistoryAssistTest::RunTest(const FString&)
{
    auto* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Test world"), World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    ON_SCOPE_EXIT { World->DestroyWorld(false); GEngine->DestroyWorldContext(World); };

    auto* Controller = World->SpawnActor<AWowGameplayController>();
    if (!TestNotNull(TEXT("Game controller"), Controller)) return false;
    Controller->ConnectionManager = NewObject<UWowConnectionManager>(Controller);
    TStrongObjectPtr<UGameInstance> Instance{NewObject<UGameInstance>()};
    Controller->UIManager = NewObject<UWowUIManager>(Instance.Get());
    auto& UI = *Controller->UIManager;
    FSubsystemCollection<UGameInstanceSubsystem> Subsystems;
    UI.Initialize(Subsystems);
    ON_SCOPE_EXIT { UI.Deinitialize(); };
    UI.SetConnectionManager(Controller->ConnectionManager);
    TStrongObjectPtr<UCanvasPanel> Canvas{NewObject<UCanvasPanel>()};
    auto& Frames = *UI.GetFrameManager();
    Frames.Initialize(Canvas.Get());
    UI.GetEventSystem()->CreateFrameObject(Frames.FindFrame(TEXT("UIParent")), TEXT("UIParent"));
    Controller->BindEntityEvents();

    constexpr uint64 Owner = 1, Friend = 2, Enemy = 3, FarFriend = 4;
    auto& Handler = Controller->ConnectionManager->PacketHandler;
    auto& Entities = Handler.EntityManager;
    Entities.LocalPlayerGuid = Owner;
    for (const uint64 Guid : {Owner, Friend, Enemy, FarFriend})
    {
        auto& Unit = Entities.PromoteToTyped(Guid, WowTypeMask::UNIT | WowTypeMask::PLAYER);
        Unit.SetField(UnitField::HEALTH, 100);
        Unit.SetField(UnitField::MAXHEALTH, 100);
    }
    Handler.GroupInfo.MemberCount = 3;
    Handler.GroupInfo.Members.SetNum(2);
    Handler.GroupInfo.Members[0].Guid = Friend;
    Handler.GroupInfo.Members[1].Guid = FarFriend;
    Handler.PlayerNameCache.Add(Friend, TEXT("Testhelper"));
    Handler.PlayerNameCache.Add(FarFriend, TEXT("Testhelperfar"));
    Entities.Find(Friend)->Movement.Position.X = 4;
    Entities.Find(FarFriend)->Movement.Position.X = 8;
    Entities.Find(Friend)->SetField(UnitField::TARGET, uint32(Enemy));
    Entities.Find(Owner)->SetField(PlayerField::BASE, 90);
    Entities.Find(Enemy)->SetField(PlayerField::BASE, 90);
    Entities.Find(Owner)->SetField(PlayerField::BASE + 8, 1);
    Entities.Find(Enemy)->SetField(PlayerField::BASE + 8, 2);

    const auto Check = [&](const TCHAR* Label, const TCHAR* Script)
    {
        return TestTrue(Label, UI.GetLuaVM()->ExecuteString(Script, TEXT("=TargetHistoryAndAssist")));
    };
    if (!Check(TEXT("Observe target changes from Lua actions"), TEXT(R"lua(
        assert(GetBindingAction('F') == 'ASSISTTARGET' and GetBindingAction('G') == 'TARGETLASTHOSTILE')
        assert(SetBinding('CTRL-G', 'TARGETLASTTARGET') and GetBindingAction('CTRL-G') == 'TARGETLASTTARGET')
        changes = 0
        local f = CreateFrame('Frame', nil, UIParent)
        f:RegisterEvent('PLAYER_TARGET_CHANGED')
        f:RegisterEvent('UNIT_HEALTH')
        f:RegisterEvent('UNIT_MANA')
        healthUpdates, manaUpdates = 0, 0
        f:SetScript('OnEvent', function(_, event, unit)
            if event == 'PLAYER_TARGET_CHANGED' then changes = changes + 1 end
            if unit == 'target' then
                if event == 'UNIT_HEALTH' then healthUpdates = healthUpdates + 1 end
                if event == 'UNIT_MANA' then manaUpdates = manaUpdates + 1 end
            end
        end)
    )lua"))) return false;

    Controller->SetTarget(Enemy);
    Check(TEXT("Lua and native changes share all three histories"), TEXT(R"lua(
        local enemy = UnitGUID('target')
        assert(enemy)
        TargetUnit('party1')
        local friend = UnitGUID('target')
        assert(friend and friend ~= enemy)
        TargetLastEnemy()
        assert(UnitGUID('target') == enemy)
        TargetLastFriend()
        assert(UnitGUID('target') == friend)
        TargetLastTarget()
        assert(UnitGUID('target') == enemy)
        TargetLastTarget()
        assert(UnitGUID('target') == friend)
        ClearTarget()
        assert(not UnitExists('target'))
        TargetLastTarget()
        assert(UnitGUID('target') == friend)
        assert(changes == 8)
        assert(healthUpdates > 0 and manaUpdates == healthUpdates)
    )lua"));

    Check(TEXT("Assist follows the source's target and selecting it again is silent"), TEXT(R"lua(
        local expected = UnitGUID('party1target')
        assert(expected)
        local before = changes
        AssistUnit('party1')
        assert(UnitGUID('target') == expected and changes == before + 1)
        AssistUnit('Testhelper', true)
        assert(UnitGUID('target') == expected and changes == before + 1)
        TargetLastFriend()
        local friend = UnitGUID('target')
        AssistUnit('Testh', true)
        assert(UnitGUID('target') == friend)
        AssistUnit('Testh')
        assert(UnitGUID('target') == expected)
    )lua"));

    Entities.Remove(Enemy);
    Check(TEXT("A disappeared enemy cannot be restored by history or assist"), TEXT(R"lua(
        TargetUnit('party1')
        local friend = UnitGUID('target')
        local before = changes
        TargetLastEnemy()
        AssistUnit('party1')
        assert(UnitGUID('target') == friend and changes == before)
    )lua"));
    return true;
}
#endif
