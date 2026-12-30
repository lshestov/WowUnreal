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
#include "WowOpcodes.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowAreaSpiritHealerUiTest, "WowUnreal.Hud.AreaSpiritHealer",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowAreaSpiritHealerUiTest::RunTest(const FString&)
{
    FString DataPath;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open the local 12340 UI data"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath) && Mpq.Initialize(DataPath))) return false;
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);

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
    constexpr uint64 PlayerGuid = 1;
    constexpr uint64 GuideGuid = 0xF130000015001234ull;
    Entities.LocalPlayerGuid = PlayerGuid;
    Handler.CurrentMapId = 489;
    auto& Local = Entities.PromoteToTyped(PlayerGuid, WowTypeMask::PLAYER | WowTypeMask::UNIT);
    Local.SetField(UnitField::HEALTH, 100);
    Local.SetField(UnitField::MAXHEALTH, 100);
    Local.SetField(UnitField::FACTIONTEMPLATE, 1);
    Local.Movement.Position = FVector(100, 100, 100);
    auto& Guide = Entities.PromoteToTyped(GuideGuid, WowTypeMask::UNIT);
    Guide.SetField(UnitField::NPC_FLAGS, WowNpcFlags::SPIRIT_GUIDE);
    Guide.SetField(UnitField::HEALTH, 100);
    Guide.SetField(UnitField::MAXHEALTH, 100);
    Guide.SetField(UnitField::FACTIONTEMPLATE, 1);
    Guide.Movement.Position = FVector(119, 100, 100);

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

    for (const TCHAR* Name : {TEXT("GlobalStrings.lua"), TEXT("Constants.lua"), TEXT("UIParent.lua"),
        TEXT("AutoComplete.lua"), TEXT("StaticPopup.lua")})
    {
        const FString File = FString(TEXT("Interface\\FrameXML\\")) + Name;
        TArray<uint8> Bytes;
        if (!TestTrue(Name, Mpq.ReadFile(File, Bytes) && Lua.ExecuteBuffer(Bytes, File))) return false;
    }

    if (!Lua.ExecuteString(TEXT(R"LUA(
        QAOpenCount, QACloseCount = 0, 0
        local listener = CreateFrame("Frame")
        listener:RegisterEvent("AREA_SPIRIT_HEALER_IN_RANGE")
        listener:RegisterEvent("AREA_SPIRIT_HEALER_OUT_OF_RANGE")
        listener:SetScript("OnEvent", function(self, event, ...)
            assert(select("#", ...) == 0)
            if event == "AREA_SPIRIT_HEALER_IN_RANGE" then
                QAOpenCount = QAOpenCount + 1
            else
                QACloseCount = QACloseCount + 1
            end
            UIParent_OnEvent(self, event, ...)
        end)

        -- Supply only the popup's frame shell. UIParent dispatch, the stock
        -- dialog callbacks, its timer update, and the Cancel path remain native/stock.
        for i = 1, STATICPOPUP_NUMDIALOGS do
            local name = "StaticPopup" .. i
            local popup = CreateFrame("Frame", name, UIParent)
            local text = popup:CreateFontString(name .. "Text", "ARTWORK")
            text:SetFont("Fonts\\FRIZQT__.TTF", 12)
            popup:Hide()
        end
        StaticPopup_Show = function(which)
            assert(which == "AREA_SPIRIT_HEAL")
            local popup = StaticPopup1
            local info = StaticPopupDialogs[which]
            popup.which = which
            popup.timeleft = info.timeout
            StaticPopup1Text:SetText(" ")
            popup:Show()
            info.OnShow(popup)
            return popup
        end
        StaticPopup_Resize = function() end
    )LUA"))) return false;

    struct FSent { uint32 Opcode; TArray<uint8> Body; };
    TArray<FSent> Sent;
    Handler.OnSendPacket.BindLambda([&](uint32 Op, const TArray<uint8>& Body) { Sent.Add({Op, Body}); });
    ON_SCOPE_EXIT { Handler.OnSendPacket.Unbind(); };
    const auto Tick = [&] { WowLuaApi::UpdateDeathState(Lua.GetState()); };
    const auto TimePacket = [&](uint64 Guid, uint32 Millis)
    {
        TArray<uint8> Body;
        Body.Append(reinterpret_cast<const uint8*>(&Guid), sizeof(Guid));
        Body.Append(reinterpret_cast<const uint8*>(&Millis), sizeof(Millis));
        Handler.HandlePacket(WowOpcode::SMSG_AREA_SPIRIT_HEALER_TIME, Body);
    };
    const auto SentGuid = [&](int32 Index, uint32 Opcode)
    {
        if (!Sent.IsValidIndex(Index) || Sent[Index].Opcode != Opcode || Sent[Index].Body.Num() != 8) return false;
        uint64 Guid = 0;
        FMemory::Memcpy(&Guid, Sent[Index].Body.GetData(), sizeof(Guid));
        return Guid == GuideGuid;
    };

    Tick();
    if (!TestTrue(TEXT("A living player cannot enter the healer queue"), Sent.IsEmpty() &&
        Lua.ExecuteString(TEXT("assert(QAOpenCount == 0 and not StaticPopup1:IsShown() and GetAreaSpiritHealerTime() == 0)")))) return false;

    Local.SetField(PlayerField::FLAGS, 0x10);
    Tick();
    Tick();
    if (!TestTrue(TEXT("The guide initiates exactly one query and does not show a speculative timer"),
        Sent.Num() == 1 && SentGuid(0, WowOpcode::CMSG_AREA_SPIRIT_HEALER_QUERY) &&
        Lua.ExecuteString(TEXT("assert(not StaticPopup1:IsShown() and GetAreaSpiritHealerTime() == 0)")))) return false;

    TimePacket(GuideGuid + 1, 15000);
    Tick();
    if (!TestTrue(TEXT("A different healer cannot open the stock prompt"), Sent.Num() == 1 &&
        Lua.ExecuteString(TEXT("assert(QAOpenCount == 0 and not StaticPopup1:IsShown())")))) return false;
    TimePacket(GuideGuid, 11500);
    Tick();
    Tick();
    if (!TestTrue(TEXT("Stock UIParent sends one queue request before presenting the matching countdown"),
        Sent.Num() == 2 && SentGuid(1, WowOpcode::CMSG_AREA_SPIRIT_HEALER_QUEUE) &&
        Lua.ExecuteString(TEXT(R"LUA(
            assert(QAOpenCount == 1 and QACloseCount == 0 and StaticPopup_Visible("AREA_SPIRIT_HEAL"))
            local seconds = GetAreaSpiritHealerTime()
            assert(seconds > 0 and seconds <= 11 and seconds == floor(seconds))
            local original = StaticPopup1.timeleft
            StaticPopup_OnUpdate(StaticPopup1, 0.25)
            assert(StaticPopup1.timeleft < original and StaticPopup1Text:GetText() ~= " ")
            assert(select("#", AcceptAreaSpiritHeal()) == 0)
        )LUA")) && Sent.Num() == 2)) return false;

    TimePacket(GuideGuid, 30000);
    Tick();
    if (!TestTrue(TEXT("A duplicate reply sends no extra queue request or popup event"),
        Sent.Num() == 2 && Lua.ExecuteString(TEXT("assert(QAOpenCount == 1 and StaticPopup1:IsShown())")))) return false;

    if (!Lua.ExecuteString(TEXT("StaticPopup_OnClick(StaticPopup1, 1); CancelAreaSpiritHeal()"))) return false;
    Tick();
    if (!TestTrue(TEXT("Cancel before the aura acknowledgement sends one cancel spell and hides the dialog"),
        Sent.Num() == 3 && Sent[2].Opcode == WowOpcode::CMSG_CANCEL_AURA &&
        Sent[2].Body == TArray<uint8>{0x18, 0x0A, 0, 0} &&
        Lua.ExecuteString(TEXT("assert(QACloseCount == 1 and not StaticPopup1:IsShown() and GetAreaSpiritHealerTime() == 0)")))) return false;

    Local.Movement.Position.X = 98;
    Tick();
    if (!TestEqual(TEXT("Staying within the outer radius after Cancel does not requery"), Sent.Num(), 3)) return false;
    Local.Movement.Position.X = 96;
    Tick();
    Local.Movement.Position.X = 100;
    Tick();
    if (!TestTrue(TEXT("Leaving and returning can query the available healer again"),
        Sent.Num() == 4 && SentGuid(3, WowOpcode::CMSG_AREA_SPIRIT_HEALER_QUERY))) return false;

    TimePacket(GuideGuid, 900);
    Tick();
    if (!TestTrue(TEXT("A subsecond server timer still shows one second through stock formatting"),
        Sent.Num() == 5 && SentGuid(4, WowOpcode::CMSG_AREA_SPIRIT_HEALER_QUEUE) &&
        Lua.ExecuteString(TEXT(R"LUA(
            assert(QAOpenCount == 2 and StaticPopup1:IsShown() and GetAreaSpiritHealerTime() == 0)
            assert(StaticPopup1.timeleft > 0 and StaticPopup1.timeleft < 1)
            StaticPopup_OnUpdate(StaticPopup1, 0.01)
            assert(StaticPopup1Text:GetText() == format(AREA_SPIRIT_HEAL, 1, SECONDS))
            StaticPopup_OnUpdate(StaticPopup1, 1)
            assert(not StaticPopup1:IsShown())
        )LUA")) && Sent.Num() == 5)) return false;

    Local.SetField(PlayerField::FLAGS, 0);
    Tick();
    Connection->State = EWowSessionState::WorldHaveCharList;
    return TestTrue(TEXT("Resurrection/world departure clears the published healer state"),
        Lua.ExecuteString(TEXT("assert(QACloseCount == 2 and GetAreaSpiritHealerTime() == 0)")));
}
#endif
