#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Components/CanvasPanel.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "Misc/ScopeExit.h"
#include "Subsystems/SubsystemCollection.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowGameplayController.h"
#include "WowUIManager.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowUnitPowerLifecycleTest, "WowUnreal.Hud.UnitPowerLifecycle",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowUnitPowerLifecycleTest::RunTest(const FString&)
{
    UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Test world"), World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    ON_SCOPE_EXIT { World->DestroyWorld(false); GEngine->DestroyWorldContext(World); };

    const TStrongObjectPtr<UGameInstance> Instance(NewObject<UGameInstance>());
    const TStrongObjectPtr<UWowUIManager> UI(NewObject<UWowUIManager>(Instance.Get()));
    const TStrongObjectPtr<UCanvasPanel> Canvas(NewObject<UCanvasPanel>());
    FSubsystemCollection<UGameInstanceSubsystem> Subsystems;
    UI->Initialize(Subsystems);
    ON_SCOPE_EXIT { UI->Deinitialize(); };
    auto& Frames = *UI->GetFrameManager();
    Frames.Initialize(Canvas.Get());
    UI->GetEventSystem()->CreateFrameObject(Frames.FindFrame(TEXT("UIParent")), TEXT("UIParent"));

    auto* Controller = World->SpawnActor<AWowGameplayController>();
    if (!TestNotNull(TEXT("Gameplay controller"), Controller)) return false;
    Controller->ConnectionManager = NewObject<UWowConnectionManager>(Controller);
    Controller->BindEntityEvents();
    Controller->UIManager = UI.Get();
    UI->SetConnectionManager(Controller->ConnectionManager);

    auto& Lua = *UI->GetLuaVM();
    if (!TestTrue(TEXT("Observe the unit token and queried mana at delivery"), Lua.ExecuteString(TEXT(R"lua(
        manaEvents = {}
        resourceEvents = {}
        local observer = CreateFrame('Frame', nil, UIParent)
        local read = {
            UNIT_HEALTH = UnitHealth, UNIT_MAXHEALTH = UnitHealthMax,
            UNIT_MANA = function(unit) return UnitPower(unit, 0) end,
            UNIT_MAXMANA = function(unit) return UnitPowerMax(unit, 0) end,
            UNIT_POWER = UnitPower,
            UNIT_RAGE = function(unit) return UnitPower(unit, 1) end,
        }
        for event in pairs(read) do observer:RegisterEvent(event) end
        observer:SetScript('OnEvent', function(_, event, unit)
            local bucket = resourceEvents[event] or {}
            resourceEvents[event] = bucket
            local row = {unit, read[event](unit)}
            bucket[#bucket + 1] = row
            if event == 'UNIT_MANA' then manaEvents[#manaEvents + 1] = row end
        end)
        function ExpectBoth(event, value)
            local rows = assert(resourceEvents[event], event)
            assert(#rows == 2, event)
            assert(rows[1][1] == 'player' and rows[1][2] == value, event)
            assert(rows[2][1] == 'target' and rows[2][2] == value, event)
        end
    )lua")))) return false;

    auto& Packets = Controller->ConnectionManager->PacketHandler;
    // Wrath sends the packed unit GUID, the power type and the new little-endian value.
    constexpr uint64 PlayerGuid = 0x86140271;
    const auto PowerPacket = [&Packets](uint8 Value, uint8 Type = 0)
    {
        Packets.HandlePacket(WowOpcode::SMSG_POWER_UPDATE, {0x0F, 0x71, 0x02, 0x14, 0x86, Type, Value, 0, 0, 0});
    };
    const auto UpdateField = [&Packets](uint16 Field, uint32 Value, uint8 GuidLow = 0x71)
    {
        const uint8 Words = Field / 32 + 1;
        TArray<uint8> Data{1, 0, 0, 0, 0, 0x0F, GuidLow, 0x02, 0x14, 0x86, Words};
        const auto WriteU32 = [&Data](uint32 Bits)
        {
            for (int32 Shift = 0; Shift < 32; Shift += 8) Data.Add(static_cast<uint8>(Bits >> Shift));
        };
        for (uint8 Word = 0; Word < Words; ++Word)
            WriteU32(Word == Field / 32 ? 1u << (Field % 32) : 0u);
        WriteU32(Value);
        Packets.HandlePacket(WowOpcode::SMSG_UPDATE_OBJECT, Data);
    };
    PowerPacket(12);
    TestTrue(TEXT("A power packet before the unit exists publishes no unit event"),
        Lua.ExecuteString(TEXT("assert(#manaEvents == 0)")));

    auto& Entities = Packets.EntityManager;
    Entities.LocalPlayerGuid = PlayerGuid;
    auto& Player = Entities.PromoteToTyped(PlayerGuid, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Player.SetField(UnitField::HEALTH, 100);
    Player.SetField(UnitField::MAXHEALTH, 100);
    Player.SetField(UnitField::MAXPOWER1, 100);
    PowerPacket(24);
    TestTrue(TEXT("Valid early data updates the unit before FrameXML is loaded"),
        Lua.ExecuteString(TEXT("assert(#manaEvents == 0 and UnitPower('player') == 24)")));

    UI->bUILoaded = true;
    Controller->bHasDeferredSpawn = true;
    Controller->ApplyDeferredSpawn();
    TestTrue(TEXT("Entry synchronizes the latest power snapshot with the player token"),
        Lua.ExecuteString(TEXT("assert(#manaEvents == 1 and manaEvents[1][1] == 'player' and manaEvents[1][2] == 24)")));

    PowerPacket(36);
    PowerPacket(36);
    Packets.HandlePacket(WowOpcode::SMSG_POWER_UPDATE, {0x0F, 0x71, 0x02, 0x14, 0x86, 0});
    TestTrue(TEXT("A changed value emits one typed event through the live packet path"), Lua.ExecuteString(TEXT(
        "assert(#manaEvents == 2 and manaEvents[2][1] == 'player' and manaEvents[2][2] == 36)")));

    // Select through Lua to verify dispatch against the current connection
    // target even before the controller copies it for world highlighting.
    if (!TestTrue(TEXT("Select the local player through the stock token"), Lua.ExecuteString(TEXT(
        "TargetUnit('player'); assert(UnitIsUnit('target','player')); resourceEvents = {}")))) return false;

    PowerPacket(48);
    PowerPacket(48);
    UpdateField(UnitField::POWER1, 48);
    TestTrue(TEXT("0480 and a replayed object power field deliver each alias once"), Lua.ExecuteString(TEXT(
        "ExpectBoth('UNIT_MANA',48); ExpectBoth('UNIT_POWER',48); assert(not resourceEvents.UNIT_MAXMANA)")));

    Lua.ExecuteString(TEXT("resourceEvents = {}"));
    UpdateField(UnitField::HEALTH, 1);
    UpdateField(UnitField::HEALTH, 1);
    TestTrue(TEXT("Both health bars learn the actual health after release"), Lua.ExecuteString(TEXT(
        "ExpectBoth('UNIT_HEALTH',1); assert(not resourceEvents.UNIT_MAXHEALTH and not resourceEvents.UNIT_MANA)")));

    Lua.ExecuteString(TEXT("resourceEvents = {}"));
    UpdateField(UnitField::MAXHEALTH, 150);
    UpdateField(UnitField::MAXHEALTH, 150);
    UpdateField(UnitField::MAXPOWER1, 125);
    UpdateField(UnitField::MAXPOWER1, 125);
    TestTrue(TEXT("Maximum-only changes update both aliases without replaying the current events"), Lua.ExecuteString(TEXT(
        "ExpectBoth('UNIT_MAXHEALTH',150); ExpectBoth('UNIT_MAXMANA',125); "
        "assert(not resourceEvents.UNIT_HEALTH and not resourceEvents.UNIT_MANA)")));

    Lua.ExecuteString(TEXT("resourceEvents = {}"));
    UpdateField(UnitField::POWER1, 60);
    PowerPacket(60);
    PowerPacket(36, 1);
    PowerPacket(36, 1);
    TestTrue(TEXT("Object power changes and the non-displayed rage type also have both aliases"), Lua.ExecuteString(TEXT(
        "ExpectBoth('UNIT_MANA',60); ExpectBoth('UNIT_RAGE',3); "
        "assert(UnitPower('player',1,true)==36 and UnitPower('target',1,true)==36)")));

    constexpr uint64 OtherGuid = 0x86140272;
    auto& Other = Entities.PromoteToTyped(OtherGuid, WowTypeMask::OBJECT | WowTypeMask::UNIT);
    Other.SetField(UnitField::HEALTH, 100);
    Other.SetField(UnitField::MAXHEALTH, 100);
    Other.SetField(UnitField::BYTES_0, 3u << 24); // Energy is displayed, mana has a separate bar.
    Other.SetField(UnitField::MAXPOWER1, 150);
    Controller->ConnectionManager->SendSetSelection(OtherGuid);
    if (!TestTrue(TEXT("Select a different target through the connection"), Lua.ExecuteString(TEXT(
        "assert(UnitExists('target') and not UnitIsUnit('target','player')); resourceEvents = {}")))) return false;
    UpdateField(UnitField::HEALTH, 17, 0x72);
    UpdateField(UnitField::HEALTH, 17, 0x72);
    TestTrue(TEXT("A separate target gets one health event exclusively under target"), Lua.ExecuteString(TEXT(
        "local events=assert(resourceEvents.UNIT_HEALTH); assert(#events==1 and events[1][1]=='target' and events[1][2]==17)")));
    TestTrue(TEXT("A first snapshot includes the mana maximum while energy is displayed"), Lua.ExecuteString(TEXT(
        "local events=assert(resourceEvents.UNIT_MAXMANA); assert(#events==1 and events[1][1]=='target' and events[1][2]==150)")));
    Lua.ExecuteString(TEXT("resourceEvents = {}"));
    PowerPacket(72);
    TestTrue(TEXT("The local power change publishes only player after switching targets"), Lua.ExecuteString(TEXT(
        "local events=assert(resourceEvents.UNIT_MANA); assert(#events==1 and events[1][1]=='player' and events[1][2]==72)")));

    if (!TestTrue(TEXT("An addon can clear the target during a health event"), Lua.ExecuteString(TEXT(R"lua(
        resourceEvents = {}
        local change = CreateFrame("Frame", nil, UIParent)
        change:RegisterEvent("UNIT_HEALTH")
        change:SetScript("OnEvent", function(_, _, unit) if unit == "target" then ClearTarget() end end)
    )lua")))) return false;
    Other.SetField(UnitField::HEALTH, 19);
    Other.SetField(UnitField::MAXHEALTH, 110);
    Other.SetField(UnitField::MAXPOWER1, 160);
    Entities.OnEntityUpdated.Broadcast(Other);
    TestTrue(TEXT("The old target cannot publish further changes after it is cleared"), Lua.ExecuteString(TEXT(
        "assert(not UnitExists('target') and resourceEvents.UNIT_HEALTH and not resourceEvents.UNIT_MAXHEALTH "
        "and not resourceEvents.UNIT_MAXMANA and not resourceEvents.UNIT_POWER)")));
    return true;
}
#endif
