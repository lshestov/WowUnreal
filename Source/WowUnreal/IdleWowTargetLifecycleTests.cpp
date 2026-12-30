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
#include "Net/WowWorldSocket.h"
#include "WowOpcodes.h"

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
    auto* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Test world"), World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    ON_SCOPE_EXIT { World->DestroyWorld(false); GEngine->DestroyWorldContext(World); };

    auto* Controller = World->SpawnActor<AWowGameplayController>();
    if (!TestNotNull(TEXT("Game controller"), Controller)) return false;
    Controller->ConnectionManager = NewObject<UWowConnectionManager>(Controller);
    Controller->BindEntityEvents();
    auto& Connection = *Controller->ConnectionManager;
    auto& H = Connection.PacketHandler;
    // Inspect the normal write queue with no socket handle or worker thread.
    Connection.State = EWowSessionState::WorldInGame;
    Connection.WorldSocket = MakeShared<FWowWorldSocket, ESPMode::ThreadSafe>();
    auto& Socket = *Connection.WorldSocket;
    ON_SCOPE_EXIT { Connection.State = EWowSessionState::Disconnected; Controller->Destroy(); };

    TStrongObjectPtr<UGameInstance> Instance{NewObject<UGameInstance>()};
    TStrongObjectPtr<UWowUIManager> UI{NewObject<UWowUIManager>(Instance.Get())};
    FSubsystemCollection<UGameInstanceSubsystem> Subsystems;
    UI->Initialize(Subsystems);
    ON_SCOPE_EXIT { UI->Deinitialize(); };
    UI->SetConnectionManager(&Connection);
    auto* Lua = UI->GetLuaVM();
    if (!TestNotNull(TEXT("Production Lua bindings"), Lua)) return false;

    constexpr uint64 Owner = 1, GroupPlayer = 2, Stranger = 3;
    constexpr uint64 Corpse = WowHighGuid::UNIT | 0x06000101ULL;
    constexpr uint64 Other = WowHighGuid::UNIT | 0x06000102ULL;
    constexpr uint64 OwnPet = WowHighGuid::PET | 0x07000101ULL;
    constexpr uint64 GroupPet = WowHighGuid::PET | 0x07000102ULL;
    constexpr uint64 Chest = WowHighGuid::GAMEOBJECT | 0x08000101ULL;
    constexpr uint64 Container = WowHighGuid::ITEM | 0x08000102ULL;
    auto& Entities = H.EntityManager;
    Entities.LocalPlayerGuid = Owner;
    for (const uint64 Guid : {Owner, GroupPlayer, Stranger, Corpse, Other, OwnPet, GroupPet})
    {
        const uint32 PlayerMask = Guid <= Stranger ? WowTypeMask::PLAYER : 0;
        auto& Unit = Entities.PromoteToTyped(Guid, WowTypeMask::OBJECT | WowTypeMask::UNIT | PlayerMask);
        Unit.SetField(UnitField::HEALTH, 50);
        Unit.SetField(UnitField::MAXHEALTH, 50);
    }
    Entities.PromoteToTyped(Chest, WowTypeMask::OBJECT | WowTypeMask::GAMEOBJECT);
    Entities.PromoteToTyped(Container, WowTypeMask::OBJECT | WowTypeMask::ITEM | WowTypeMask::CONTAINER);

    auto Update = [&](uint64 Guid, uint16 Field, uint32 Value)
    {
        FTargetWire W;
        W.Add(uint32(1)).Add(uint8(0)).Add(uint8(0xff)).Add(Guid);
        const uint8 Blocks = Field / 32 + 1;
        W.Add(Blocks);
        for (uint8 I = 0; I < Blocks; ++I)
            W.Add(uint32(I == Field / 32 ? 1u << (Field % 32) : 0));
        W.Add(Value);
        H.HandlePacket(WowOpcode::SMSG_UPDATE_OBJECT, W.Data);
    };
    auto Health = [&](uint64 Guid, uint32 Value) { Update(Guid, UnitField::HEALTH, Value); };
    auto DynFlags = [&](uint64 Guid, uint32 Value) { Update(Guid, UnitField::DYNAMIC_FLAGS, Value); };
    auto Selected = [&](uint64 Guid)
    {
        return Controller->TargetGuid == Guid && uint64(Connection.GetTargetGuid()) == Guid;
    };
    auto ExpectPacket = [&](const TCHAR* Label, uint16 Opcode, TOptional<uint64> Guid = {})
    {
        FWowWorldSocket::FQueuedPacket Wire;
        const int32 Size = Guid.IsSet() ? 14 : 6;
        if (!TestTrue(Label, Socket.SendQueue.Dequeue(Wire) && Wire.Opcode == Opcode && Wire.Frame.Num() == Size))
            return;
        if (Guid.IsSet())
        {
            FPacketReader Reader(Wire.Frame.GetData() + 6, 8);
            TestEqual(TEXT("Packet GUID"), Reader.ReadU64(), Guid.GetValue());
        }
    };
    auto Select = [&](uint64 Guid)
    {
        Controller->SetTarget(Guid);
        ExpectPacket(TEXT("Selection fixture uses normal 013D"), WowOpcode::CMSG_SET_SELECTION, Guid);
    };
    auto ExpectDeselect = [&](const TCHAR* Label)
    {
        TestTrue(Label, Selected(0));
        ExpectPacket(TEXT("Clear selection uses 013D with zero GUID"), WowOpcode::CMSG_SET_SELECTION, uint64(0));
        TestTrue(TEXT("No extra packets after deselection"), Socket.SendQueue.IsEmpty());
    };
    auto OpenLoot = [&](uint64 Guid, uint8 Type, uint32 Gold, bool HasItem)
    {
        FTargetWire W;
        W.Add(Guid).Add(Type).Add(Gold).Add(uint8(HasItem));
        if (HasItem)
            W.Add(uint8(0)).Add(uint32(117)).Add(uint32(1)).Add(uint32(0)).Add(uint32(0)).Add(uint32(0)).Add(uint8(0));
        H.HandlePacket(WowOpcode::SMSG_LOOT_RESPONSE, W.Data);
        TestTrue(TEXT("0160 opens the specified source"), H.Loot.Open && H.Loot.Guid == Guid);
    };
    auto Release = [&](uint64 Guid, uint8 Success)
    {
        FTargetWire W;
        W.Add(Guid).Add(Success);
        H.HandlePacket(WowOpcode::SMSG_LOOT_RELEASE_RESPONSE, W.Data);
    };

    // 12340 CGUnit_C::DropTargetOnDeath: stop auto-repeat even for a retained
    // target. The dynamic dead flag and membership are both required to retain it.
    Select(Corpse);
    H.LocalAutoRepeatSpell = 75;
    Health(Corpse, 0);
    ExpectPacket(TEXT("A selected creature death stops auto-repeat before deselection"), WowOpcode::CMSG_CANCEL_AUTO_REPEAT_SPELL);
    ExpectDeselect(TEXT("A creature death clears both selection views"));
    TestEqual(TEXT("Automatic repeat is cleared locally"), H.LocalAutoRepeatSpell, 0u);
    TestTrue(TEXT("The corpse is still present in the world"), Entities.Find(Corpse) && Entities.Find(Corpse)->GetHealth() == 0);
    Select(Corpse);
    Health(Corpse, 0);
    DynFlags(Corpse, WowDynFlags::DEAD | WowDynFlags::LOOTABLE);
    TestTrue(TEXT("Repeated health and a late dead flag preserve a deliberate corpse selection"),
        Selected(Corpse) && Socket.SendQueue.IsEmpty());

    Select(Stranger);
    DynFlags(Stranger, WowDynFlags::DEAD);
    ExpectDeselect(TEXT("A dead-flag update clears an unrelated player even before health arrives"));

    H.GroupInfo.MemberCount = 2;
    H.GroupInfo.Members.SetNum(1);
    H.GroupInfo.Members[0].Guid = GroupPlayer;
    H.GroupInfo.Members[0].Status = 1;
    Select(GroupPlayer);
    Health(GroupPlayer, 0);
    ExpectDeselect(TEXT("Actual party death without the dynamic dead flag clears selection"));
    Health(GroupPlayer, 50);
    Select(GroupPlayer);
    H.LocalAutoRepeatSpell = 75;
    DynFlags(GroupPlayer, WowDynFlags::DEAD);
    ExpectPacket(TEXT("A retained party target still stops auto-repeat once"), WowOpcode::CMSG_CANCEL_AUTO_REPEAT_SPELL);
    Health(GroupPlayer, 0);
    TestTrue(TEXT("The party target remains selected after its follow-up health update"),
        Selected(GroupPlayer) && !H.LocalAutoRepeatSpell && Socket.SendQueue.IsEmpty());

    auto* Player = Entities.GetLocalPlayer();
    if (!TestNotNull(TEXT("Local player"), Player)) return false;
    Player->SetField(UnitField::SUMMON, uint32(OwnPet & MAX_uint32));
    Player->SetField(UnitField::SUMMON + 1, uint32(OwnPet >> 32));
    Select(OwnPet);
    DynFlags(OwnPet, WowDynFlags::DEAD);
    TestTrue(TEXT("A flagged local pet is retained via the SUMMON reference"), Selected(OwnPet) && Socket.SendQueue.IsEmpty());
    DynFlags(OwnPet, 0);
    Player->SetField(UnitField::CHARM, uint32(GroupPet & MAX_uint32));
    Player->SetField(UnitField::CHARM + 1, uint32(GroupPet >> 32));
    Select(OwnPet);
    DynFlags(OwnPet, WowDynFlags::DEAD);
    ExpectDeselect(TEXT("A controlled creature takes precedence over the old SUMMON GUID"));
    Select(GroupPet);
    DynFlags(GroupPet, WowDynFlags::DEAD);
    TestTrue(TEXT("A flagged local CHARM target is retained"), Selected(GroupPet) && Socket.SendQueue.IsEmpty());
    DynFlags(GroupPet, 0);
    Player->SetField(UnitField::CHARM, 0);
    Player->SetField(UnitField::CHARM + 1, 0);

    Entities.Remove(GroupPlayer);
    H.GroupInfo.GroupType = 1;
    auto& Remote = H.RemoteGroupMembers.FindOrAdd(GroupPlayer);
    Remote.Status = 1;
    Remote.Pet.Guid = GroupPet;
    Select(GroupPet);
    DynFlags(GroupPet, WowDynFlags::DEAD);
    TestTrue(TEXT("A flagged pet of an online raid member is retained"), Selected(GroupPet) && Socket.SendQueue.IsEmpty());
    DynFlags(GroupPet, 0);
    Remote.Status = 0;
    Select(GroupPet);
    DynFlags(GroupPet, WowDynFlags::DEAD);
    ExpectDeselect(TEXT("An offline owner's cached raid pet does not retain selection"));

    Select(Other);
    Update(Other, UnitField::BYTES_1, WowStandState::DEAD);
    ExpectDeselect(TEXT("A dead stand-state update is sufficient without the dynamic flag"));
    Update(Other, UnitField::BYTES_1, WowStandState::STAND);
    Select(Other);
    Connection.SendSetSelection(Owner);
    ExpectPacket(TEXT("An independent selection reaches the wire before the controller tick"), WowOpcode::CMSG_SET_SELECTION, Owner);
    Health(Other, 0);
    TestTrue(TEXT("An older target death never overwrites a newer connection selection"),
        uint64(Connection.GetTargetGuid()) == Owner && Socket.SendQueue.IsEmpty());
    Health(Other, 50);
    Select(0);
    Connection.SendSetSelection(Other);
    ExpectPacket(TEXT("Lua-style selection can precede its controller update"), WowOpcode::CMSG_SET_SELECTION, Other);
    Health(Other, 0);
    ExpectDeselect(TEXT("A dying unit selected only on the connection still clears selection"));
    Health(Other, 50);

    // 12340 CGGameUI::CloseLoot clears only the matching dead unit, even if
    // loot is uncollected. OnLootReleaseResponse invokes the same close.
    Select(Corpse);
    OpenLoot(Corpse, 1, 17, true);
    // The fallback loot window requests the uncached item's name on first
    // open. Verify the request separately from the Lua close transaction.
    FWowWorldSocket::FQueuedPacket Query;
    if (!TestTrue(TEXT("First open queries the uncached item once"),
        Socket.SendQueue.Dequeue(Query) && Query.Opcode == WowOpcode::CMSG_ITEM_QUERY_SINGLE && Query.Frame.Num() == 10))
        return false;
    FPacketReader ItemRequest(Query.Frame.GetData() + 6, 4);
    TestEqual(TEXT("Item template request matches loot"), ItemRequest.ReadU32(), 117u);
    TestTrue(TEXT("Opening loot sends no other packet"), Socket.SendQueue.IsEmpty());
    int32 Closed = 0;
    const auto ClosedObserver = H.OnLootClosed.AddLambda([&]
    {
        ++Closed;
        if (Closed == 1) Connection.SendLootRelease(Corpse);
    });
    ON_SCOPE_EXIT { H.OnLootClosed.Remove(ClosedObserver); };
    TestTrue(TEXT("The bound CloseLoot hides the stock loot slots synchronously"), Lua->ExecuteString(
        TEXT("assert(GetNumLootItems() == 2); CloseLoot(); assert(GetNumLootItems() == 0)"), TEXT("=TargetDeathAndLootLifecycle")));
    ExpectPacket(TEXT("CloseLoot sends exactly one 015F for a nonempty corpse"), WowOpcode::CMSG_LOOT_RELEASE, Corpse);
    ExpectDeselect(TEXT("Manual close deselects the corpse before its acknowledgement"));
    TestTrue(TEXT("A recursive close cannot send another release"), !H.Loot.Open && Closed == 1);
    Connection.SendLootRelease(Corpse);
    TestTrue(TEXT("Closing an already closed window is silent"), Socket.SendQueue.IsEmpty() && Closed == 1);

    Select(Corpse);
    OpenLoot(Corpse, 1, 17, true);
    Release(Corpse, 1);
    TestTrue(TEXT("The previous close acknowledgement preserves a reopened same-corpse window and selection"),
        Selected(Corpse) && H.Loot.Open && Closed == 1 && Socket.SendQueue.IsEmpty());
    Release(Other, 1);
    Release(Corpse, 0);
    Release(Corpse, 2);
    FTargetWire Truncated;
    Truncated.Add(Corpse);
    H.HandlePacket(WowOpcode::SMSG_LOOT_RELEASE_RESPONSE, Truncated.Data);
    TestTrue(TEXT("Wrong GUID, denial, invalid status and truncated release leave the active loot untouched"),
        Selected(Corpse) && H.Loot.Open && Closed == 1 && Socket.SendQueue.IsEmpty());
    H.HandlePacket(WowOpcode::SMSG_LOOT_REMOVED, {0});
    TestTrue(TEXT("An item removal alone does not close the loot"), Selected(Corpse) && H.Loot.Open && H.Loot.Gold == 17);
    Release(Corpse, 1);
    ExpectDeselect(TEXT("An unsolicited matching 0161 closes the corpse even with money left"));
    TestTrue(TEXT("One close notification per transaction"), !H.Loot.Open && Closed == 2);
    Select(Corpse);
    Release(Corpse, 1);
    TestTrue(TEXT("A duplicate 0161 cannot clear a reselected corpse"), Selected(Corpse) && Socket.SendQueue.IsEmpty() && Closed == 2);

    OpenLoot(Corpse, 1, 0, true);
    Connection.SendLootRelease(Corpse);
    ExpectPacket(TEXT("The next corpse close sends exactly one release"), WowOpcode::CMSG_LOOT_RELEASE, Corpse);
    ExpectDeselect(TEXT("The next corpse close also clears selection immediately"));
    Select(Corpse);
    Release(Corpse, 1);
    TestTrue(TEXT("A normal matching 0161 never clears a reselected corpse after local close"),
        Selected(Corpse) && !H.Loot.Open && Closed == 3 && Socket.SendQueue.IsEmpty());

    Select(Other);
    OpenLoot(Corpse, 1, 17, true);
    Connection.SendLootRelease(Corpse);
    ExpectPacket(TEXT("The release still names the loot source after changing target"), WowOpcode::CMSG_LOOT_RELEASE, Corpse);
    Release(Corpse, 1);
    TestTrue(TEXT("Neither close nor its acknowledgement clears a different unit"), Selected(Other) && Socket.SendQueue.IsEmpty());

    // Living pickpocket targets, objects and containers are different loot
    // sources. They all release on the wire without a deselection.
    for (const uint64 Guid : {Other, Chest, Container})
    {
        const uint64 ExpectedSelection = Guid == Container ? Other : Guid;
        Select(ExpectedSelection);
        OpenLoot(Guid, Guid == Other ? 2 : 1, 17, true);
        Connection.SendLootRelease(Guid);
        ExpectPacket(TEXT("The non-corpse release still names its source"), WowOpcode::CMSG_LOOT_RELEASE, Guid);
        TestTrue(TEXT("A non-corpse source closes without deselection"),
            Selected(ExpectedSelection) && !H.Loot.Open && Socket.SendQueue.IsEmpty());
        Release(Guid, 1);
        TestTrue(TEXT("The non-corpse acknowledgement is silent"), Selected(ExpectedSelection) && Socket.SendQueue.IsEmpty());
    }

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
