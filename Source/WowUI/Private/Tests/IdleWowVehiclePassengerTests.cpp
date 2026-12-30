#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
#include "../LuaApi/LuaApiRegistry.h"
#include "Components/CanvasPanel.h"
#include "Formats/Dbc/DbcStore.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/ScopeExit.h"
#include "Mpq/MpqManager.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"
#include "WowFrameManager.h"
#include "WowLuaVM.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowVehiclePassengerUiTest, "WowUnreal.Hud.VehiclePassengerEject",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowVehiclePassengerUiTest::RunTest(const FString&)
{
    constexpr uint32 EjectPassengerOpcode = 0x04A9;
    constexpr uint32 ChopperKit = 318;
    constexpr uint32 MammothKit = 312;
    constexpr uint32 SalvagedChopperKit = 335;
    FString Path;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open original build-12340 vehicle tables and UI"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Path) && Mpq.Initialize(Path))) return false;
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
    if (!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);
    const auto* Chopper = Dbc.MapUi().Vehicle(ChopperKit);
    const auto* Salvaged = Dbc.MapUi().Vehicle(SalvagedChopperKit);
    const auto* ChopperSeat = Dbc.MapUi().Seat(ChopperKit, 1);
    const auto* MammothSeat = Dbc.MapUi().Seat(MammothKit, 2);
    const auto* SalvagedSeat = Dbc.MapUi().Seat(SalvagedChopperKit, 0);
    if (!TestTrue(TEXT("Real Chopper and Mammoth eject flags differ from a Salvaged Chopper seat"),
        Chopper && Chopper->Seats[1] == 2804 && ChopperSeat && (ChopperSeat->FlagsB & 0x20)
        && MammothSeat && (MammothSeat->FlagsB & 0x20)
        && Salvaged && Salvaged->Seats[0] == 3005 && SalvagedSeat && !(SalvagedSeat->FlagsB & 0x20))) return false;

    FWowLuaVM Lua;
    if (!Lua.Initialize()) return false;
    FWowFrameManager Frames;
    FWowEventSystem Events;
    FWowLuaContext Context;
    const TStrongObjectPtr<UCanvasPanel> Canvas(NewObject<UCanvasPanel>());
    const TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    Connection->State = EWowSessionState::WorldInGame;
    auto& Handler = Connection->PacketHandler;
    auto& Entities = Handler.EntityManager;
    constexpr uint64 OwnerGuid = 1;
    constexpr uint64 PassengerGuid = 0x0000000200000002ull;
    constexpr uint64 ReplacementGuid = 0x0000000300000003ull;
    Entities.LocalPlayerGuid = OwnerGuid;
    auto& Owner = Entities.PromoteToTyped(OwnerGuid, WowTypeMask::UNIT | WowTypeMask::PLAYER);
    auto& Passenger = Entities.PromoteToTyped(PassengerGuid, WowTypeMask::UNIT | WowTypeMask::PLAYER);
    auto& Replacement = Entities.PromoteToTyped(ReplacementGuid, WowTypeMask::UNIT | WowTypeMask::PLAYER);
    for (auto* Rider : {&Owner, &Passenger, &Replacement})
    {
        Rider->SetField(UnitField::HEALTH, 100);
        Rider->SetField(UnitField::MAXHEALTH, 100);
    }
    Handler.PlayerNameCache.Add(PassengerGuid, TEXT("OriginalPassenger"));
    Handler.PlayerNameCache.Add(ReplacementGuid, TEXT("ReplacementPassenger"));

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

    for (const TCHAR* Name : {TEXT("GlobalStrings.lua"), TEXT("Constants.lua"), TEXT("VehicleMenuBar.lua")})
    {
        const FString File = FString(TEXT("Interface\\FrameXML\\")) + Name;
        TArray<uint8> Bytes;
        if (!TestTrue(Name, Mpq.ReadFile(File, Bytes) && Lua.ExecuteBuffer(Bytes, File))) return false;
    }

    if (!Lua.ExecuteString(TEXT(R"LUA(
        QASwitches, QAOpen = 0, 0
        local listener = CreateFrame("Frame")
        listener:RegisterEvent("PLAYER_GAINS_VEHICLE_DATA")
        listener:SetScript("OnEvent", function(_, _, unit, indicator)
            assert(unit == "player")
            QAIndicator = indicator
        end)
        VehicleSeatIndicatorDropDown = CreateFrame("Frame", "VehicleSeatIndicatorDropDown", UIParent)
        local button = CreateFrame("Button", "VehicleSeatIndicatorButton1", UIParent)
        button:RegisterForClicks("LeftButtonUp", "RightButtonUp")
        button:SetScript("OnClick", function(self, mouse, down) VehicleSeatIndicatorButton_OnClick(self, mouse, down) end)
        button.virtualID = GetVehicleUIIndicatorSeat(224, 1)
        assert(button.virtualID == 1)

        -- Model only dropdown layout functions; run the loaded stock button
        -- handler and the production menu initializer/action.
        UIDropDownMenu_CreateInfo = function() return {} end
        UIDropDownMenu_AddButton = function(info)
            assert(info.text == EJECT_PASSENGER and type(info.func) == "function")
            QAAction = info.func
        end
        ToggleDropDownMenu = function(level, seat, menu, anchor, x, y, action)
            assert(level == 1 and seat == button.virtualID and menu == VehicleSeatIndicatorDropDown
                and anchor == button:GetName() and x == 0 and y == -5)
            QAOpen = QAOpen + 1
            UIDROPDOWNMENU_MENU_VALUE = seat
            menu.initialize(menu, level, action)
        end
        UnitSwitchToVehicleSeat = function(unit, seat)
            assert(unit == "player" and seat == button.virtualID)
            QASwitches = QASwitches + 1
        end
    )LUA"))) return false;

    WowLuaApi::InstallVehicleSeatMenu(Lua);
    struct FTraffic { uint32 Opcode; TArray<uint8> Data; };
    TArray<FTraffic> Sent;
    Handler.OnSendPacket.BindLambda([&](uint32 Op, const TArray<uint8>& Bytes) { Sent.Add({Op, Bytes}); });
    ON_SCOPE_EXIT { Handler.OnSendPacket.Unbind(); };
    const int64 Button = Frames.FindFrame(TEXT("VehicleSeatIndicatorButton1"));
    if (!TestTrue(TEXT("The stock seat button is registered"), Button >= 0)) return false;
    const auto Click = [&](const TCHAR* Mouse) { Frames.DispatchClick(Button, Mouse, false); };

    Owner.VehicleId = ChopperKit;
    Passenger.Movement.TransportGuid = OwnerGuid;
    Passenger.Movement.TransportSeat = 1;
    WowLuaApi::UpdateVehicleState(Lua.GetState());
    if (!TestTrue(TEXT("Owner vehicle data supplies the indicator and the first Lua seat maps to physical slot one"),
        Lua.ExecuteString(TEXT(R"LUA(
            assert(QAIndicator == 224 and CanEjectPassengerFromSeat(1) == true)
            local _, name, _, ejectable = UnitVehicleSeatInfo("player", 1)
            assert(name == "OriginalPassenger" and ejectable)
            assert(not CanEjectPassengerFromSeat(0) and not CanEjectPassengerFromSeat(2))
        )LUA")))) return false;

    Click(TEXT("LeftButton"));
    Click(TEXT("RightButton"));
    if (!TestTrue(TEXT("Right click opens the localized seat menu while left click keeps the stock seat-switch path"),
        Sent.IsEmpty() && Lua.ExecuteString(TEXT("assert(QASwitches == 1 and QAOpen == 1 and type(QAAction) == 'function')")))) return false;

    Passenger.Movement.TransportGuid = 0;
    Passenger.Movement.TransportSeat = -1;
    if (!TestTrue(TEXT("An open menu cannot send for an empty seat"), Lua.ExecuteString(TEXT("QAAction()")) && Sent.IsEmpty())) return false;
    Replacement.Movement.TransportGuid = OwnerGuid;
    Replacement.Movement.TransportSeat = 1;
    if (!TestTrue(TEXT("An open menu cannot send for a replacement passenger"),
        Lua.ExecuteString(TEXT("assert(CanEjectPassengerFromSeat(1)); QAAction()")) && Sent.IsEmpty())) return false;
    Click(TEXT("RightButton"));
    if (!Lua.ExecuteString(TEXT("assert(QAOpen == 2); QAAction(); QAAction()"))) return false;
    if (!TestTrue(TEXT("Opening a fresh menu submits one ejection with the replacement's eight-byte GUID"),
        Sent.Num() == 1 && Sent[0].Opcode == EjectPassengerOpcode && Sent[0].Data.Num() == 8)) return false;
    uint64 SentGuid = 0;
    FMemory::Memcpy(&SentGuid, Sent[0].Data.GetData(), sizeof(SentGuid));
    TestEqual(TEXT("The wire contains only the newly selected passenger"), SentGuid, ReplacementGuid);

    Owner.VehicleId = MammothKit;
    Replacement.Movement.TransportGuid = 0;
    Replacement.Movement.TransportSeat = -1;
    Passenger.Movement.TransportGuid = OwnerGuid;
    Passenger.Movement.TransportSeat = 2;
    if (!TestTrue(TEXT("The second virtual seat of a different owner kit is independently ejectable"),
        Lua.ExecuteString(TEXT("assert(not CanEjectPassengerFromSeat(1) and CanEjectPassengerFromSeat(2))")))) return false;

    Owner.VehicleId = 0;
    Replacement.VehicleId = MammothKit;
    Owner.Movement.TransportGuid = ReplacementGuid;
    Owner.Movement.TransportSeat = 1;
    Passenger.Movement.TransportGuid = ReplacementGuid;
    if (!Lua.ExecuteString(TEXT("VehicleSeatIndicatorButton1.virtualID = 2"))) return false;
    Click(TEXT("RightButton"));
    if (!TestTrue(TEXT("A rider can see the occupied Mammoth seat but cannot open the owner action or send it"),
        Lua.ExecuteString(TEXT(R"LUA(
            local _, name, _, ejectable = UnitVehicleSeatInfo("player", 2)
            assert(name == "OriginalPassenger" and ejectable and not CanEjectPassengerFromSeat(2))
            assert(QAOpen == 2 and QASwitches == 2)
            assert(select("#", EjectPassengerFromSeat(2)) == 0)
        )LUA")) && Sent.Num() == 1)) return false;

    Owner.Movement.TransportGuid = 0;
    Owner.Movement.TransportSeat = -1;
    Owner.VehicleId = SalvagedChopperKit;
    Passenger.Movement.TransportGuid = OwnerGuid;
    Passenger.Movement.TransportSeat = 0;
    return TestTrue(TEXT("Seat flags rule out the non-ejectable Salvaged Chopper seat even with an occupied kit"),
        Lua.ExecuteString(TEXT(R"LUA(
            local _, name, _, ejectable = UnitVehicleSeatInfo("player", 1)
            assert(name == "OriginalPassenger" and not ejectable and not CanEjectPassengerFromSeat(1))
            EjectPassengerFromSeat(1)
        )LUA")) && Sent.Num() == 1);
}
#endif
