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
        local observer = CreateFrame('Frame', nil, UIParent)
        observer:RegisterEvent('UNIT_MANA')
        observer:RegisterEvent('UNIT_HEALTH')
        observer:RegisterEvent('ACTIONBAR_UPDATE_STATE')
        observer:SetScript('OnEvent', function(_, event, unit)
            if event == 'UNIT_MANA' then
                manaEvents[#manaEvents + 1] = {unit, unit and UnitPower(unit)}
            end
        end)
    )lua")))) return false;

    auto& Packets = Controller->ConnectionManager->PacketHandler;
    // Wrath sends the packed unit GUID, the power type and the new little-endian value.
    constexpr uint64 PlayerGuid = 0x86140271;
    const auto PowerPacket = [&Packets](uint8 Value)
    {
        Packets.HandlePacket(WowOpcode::SMSG_POWER_UPDATE, {0x0F, 0x71, 0x02, 0x14, 0x86, 0, Value, 0, 0, 0});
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
    return true;
}
#endif
