#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
#include "Components/CanvasPanel.h"
#include "Formats/Dbc/DbcStore.h"
#include "Internationalization/Regex.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/ScopeExit.h"
#include "Mpq/MpqManager.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"
#include "WowFrameManager.h"
#include "WowKeyBindings.h"
#include "WowLuaVM.h"
#include "../LuaApi/LuaApiRegistry.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowActionBarPageTest, "WowUnreal.Gameplay.ActionBarPage",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowActionBarPageTest::RunTest(const FString&)
{
    FString Path;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open the original action bar script and bindings archive"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Path) && Mpq.Initialize(Path))) return false;
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
    if (!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);

    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Initialize the Lua VM"), Lua.Initialize())) return false;
    TArray<uint8> Script;
    if (!TestTrue(TEXT("Load original page arrows and slot calculation"),
        Mpq.ReadFile(TEXT("Interface\\FrameXML\\ActionButton.lua"), Script) &&
        Lua.ExecuteBuffer(Script, TEXT("ActionButton.lua")))) return false;
    const TStrongObjectPtr<UCanvasPanel> Canvas(NewObject<UCanvasPanel>());
    const TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    FWowFrameManager Frames;
    FWowEventSystem Events;
    FWowLuaContext Context;
    Context.FrameManager = &Frames;
    Context.EventSystem = &Events;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); };
    Events.SetLuaVM(&Lua);
    Events.SetFrameManager(&Frames);
    Frames.SetEventSystem(&Events);
    Frames.Initialize(Canvas.Get());
    Events.CreateFrameObject(Frames.FindFrame(TEXT("UIParent")), TEXT("UIParent"));

    TestTrue(TEXT("The offline page works without a connection"), Lua.ExecuteString(TEXT(
        "assert(GetActionBarPage()==1 and GetCurrentActionBarPage()==1); ChangeActionBarPage(2); "
        "assert(GetActionBarPage()==2 and GetCurrentActionBarPage()==2)")));

    Context.ConnectionManager = Connection.Get();
    auto& Packets = Connection->PacketHandler;
    Context.EntityManager = &Packets.EntityManager;
    int32 NetworkSends = 0;
    Packets.OnSendPacket.BindLambda([&](uint32, const TArray<uint8>&) { ++NetworkSends; });
    Packets.ActionButtons.SetNumZeroed(144);
    Packets.ActionButtons[0] = 133;
    Packets.ActionButtons[12] = 116;
    Packets.ActionButtons[60] = 172;
    if (!TestTrue(TEXT("Observe the actual event and retain exact slots on all pages"), Lua.ExecuteString(TEXT(R"lua(
        local events = CreateFrame('Frame', 'PageEvents', UIParent)
        events:RegisterEvent('ACTIONBAR_PAGE_CHANGED')
        pageSignals = 0
        function SecureButton_GetEffectiveButton() return 'LeftButton' end
        function SecureButton_GetModifiedAttribute(button, attr) return button:GetAttribute(attr) end
        ActionButton1 = CreateFrame('Button', 'ActionButton1', UIParent); ActionButton1:SetID(1)
        events:SetScript('OnEvent', function(_, event, ...)
            assert(event=='ACTIONBAR_PAGE_CHANGED' and select('#', ...)==0)
            pageSignals = pageSignals + 1
            observedSlot = ActionButton_CalculateAction(ActionButton1)
        end)
        assert(GetActionBarPage()==1)
        assert(select('#', ChangeActionBarPage(1))==0 and pageSignals==0)
        ActionBar_PageUp()
        assert(GetActionBarPage()==2 and GetCurrentActionBarPage()==2 and observedSlot==13 and pageSignals==1)
        assert(select(2, GetActionInfo(observedSlot))==116 and select(2, GetActionInfo(1))==133)
        ChangeActionBarPage('6')
        assert(GetActionBarPage()==6 and observedSlot==61 and select(2, GetActionInfo(observedSlot))==172 and pageSignals==2)
        assert(not pcall(ChangeActionBarPage, 0) and not pcall(ChangeActionBarPage, 7) and not pcall(ChangeActionBarPage))
        assert(GetActionBarPage()==6 and pageSignals==2)
        ActionBar_PageUp(); assert(GetActionBarPage()==1 and observedSlot==1 and pageSignals==3)
        VIEWABLE_ACTION_BAR_PAGES[6] = nil
        ActionBar_PageDown(); assert(GetActionBarPage()==5 and observedSlot==49 and pageSignals==4)
    )lua")))) return false;
    TestEqual(TEXT("Native number-key fallback addresses the same absolute slot"), Connection->GetVisibleActionSlot(0), 48);

    Packets.EntityManager.LocalPlayerGuid = 1;
    auto& Player = Packets.EntityManager.PromoteToTyped(1, WowTypeMask::PLAYER);
    Player.SetField(UnitField::BYTES_2, uint32(17) << 24); // Battle Stance.
    TestEqual(TEXT("A class stance does not replace selected manual pages"), Connection->GetVisibleActionSlot(0), 48);
    TestTrue(TEXT("Page one returns to the stance slots"),
        Lua.ExecuteString(TEXT("ChangeActionBarPage(1); assert(GetBonusBarOffset()==1)")) && Connection->GetVisibleActionSlot(0) == 72);

    constexpr uint64 VehicleGuid = 0xF130000000000069ull;
    auto& Vehicle = Packets.EntityManager.PromoteToTyped(VehicleGuid, WowTypeMask::UNIT);
    Vehicle.VehicleId = 509;
    Player.Movement.TransportGuid = VehicleGuid;
    Player.Movement.TransportSeat = 0;
    Player.SetField(UnitField::CHARM, uint32(VehicleGuid & 0xFFFFFFFFull));
    Player.SetField(UnitField::CHARM + 1, uint32(VehicleGuid >> 32));
    Packets.ActiveMoverOverride = VehicleGuid;
    Packets.PetActionBar.PetGuid = VehicleGuid;
    Packets.PetActionBar.Flags = 0x0800;
    TestTrue(TEXT("A controlled vehicle owns the effective page while preserving the manual selection"),
        Lua.ExecuteString(TEXT("ChangeActionBarPage(3); assert(GetActionBarPage()==1 and GetBonusBarOffset()==5)")) &&
        Connection->GetVisibleActionSlot(0) == UWowConnectionManager::VehicleActionStart);
    Packets.ActiveMoverOverride = 0;
    Player.Movement.TransportGuid = 0;
    TestTrue(TEXT("Leaving the vehicle restores the chosen page without changing stored assignments"),
        Lua.ExecuteString(TEXT("assert(GetActionBarPage()==3 and select(2, GetActionInfo(13))==116)")) &&
        Connection->GetVisibleActionSlot(0) == 24);

    TArray<uint8> Keys;
    if (!TestTrue(TEXT("Read keyboard defaults from 12340"), Mpq.ReadFile(TEXT("WTF\\DefaultBindings.wtf"), Keys))) return false;
    Keys.Add(0);
    const FString Bindings = UTF8_TO_TCHAR(reinterpret_cast<const char*>(Keys.GetData()));
    FRegexMatcher Match(FRegexPattern(TEXT("bind ([^\\s]+) ((?:NEXT|PREVIOUS)ACTIONPAGE|ACTIONPAGE[1-6])\\b")), Bindings);
    int32 BindingCount = 0;
    while (Match.FindNext())
    {
        ++BindingCount;
        TestEqual(TEXT("The original modified key resolves to the page command"),
            FWowKeyBindings::Action(Lua.GetState(), Match.GetCaptureGroup(1)), Match.GetCaptureGroup(2));
    }
    TestEqual(TEXT("Six direct pages and two previous/next chords each are covered"), BindingCount, 10);
    TestEqual(TEXT("Paging never sends a slot edit"), NetworkSends, 0);
    return true;
}
#endif
