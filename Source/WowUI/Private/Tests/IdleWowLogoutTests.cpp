#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
#include "../LuaApi/LuaApiRegistry.h"
#include "Components/CanvasPanel.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/ScopeExit.h"
#include "Mpq/MpqManager.h"
#include "Net/WowWorldSocket.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"
#include "WowFrameManager.h"
#include "WowLuaVM.h"
#include "WowOpcodes.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowLogoutLifecycleTest, "WowUnreal.Hud.LogoutLifecycle",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowLogoutLifecycleTest::RunTest(const FString&)
{
    FString Path;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open original 12340 UI data"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Path) && Mpq.Initialize(Path))) return false;

    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Register the production Lua bindings"), Lua.Initialize())) return false;
    FWowFrameManager Frames;
    FWowEventSystem Events;
    FWowLuaContext Context;
    const TStrongObjectPtr<UCanvasPanel> Canvas(NewObject<UCanvasPanel>());
    TStrongObjectPtr<UWowConnectionManager> Connection;
    TSharedPtr<FWowWorldSocket, ESPMode::ThreadSafe> Socket;
    Context.FrameManager = &Frames;
    Context.EventSystem = &Events;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT
    {
        if (Socket) Socket->bRunning.Store(false);
        WowLuaApi::ClearContext(Lua.GetState());
        Lua.Shutdown();
    };
    Events.SetLuaVM(&Lua);
    Events.SetFrameManager(&Frames);
    Frames.SetEventSystem(&Events);
    Frames.Initialize(Canvas.Get());
    Events.CreateFrameObject(Frames.FindFrame(TEXT("UIParent")), TEXT("UIParent"));

    for (const TCHAR* File : {TEXT("Interface\\FrameXML\\GlobalStrings.lua"), TEXT("Interface\\FrameXML\\Constants.lua"),
        TEXT("Interface\\FrameXML\\AutoComplete.lua"), TEXT("Interface\\FrameXML\\StaticPopup.lua"),
        TEXT("Interface\\FrameXML\\UIParent.lua")})
    {
        TArray<uint8> Bytes;
        if (!TestTrue(File, Mpq.ReadFile(File, Bytes) && Lua.ExecuteBuffer(Bytes, File))) return false;
    }

    // Use real stock OnEvent, click, Escape, OnHide and timer callbacks without a renderer.
    if (!TestTrue(TEXT("Install a popup frame fixture for the stock Lua handlers"), Lua.ExecuteString(TEXT(R"LUA(
        QALogoutPopups, QALogoutErrors, QALogoutAcks = {}, {}, 0
        assert(StaticPopupDialogs.CAMP.timeout == 20 and StaticPopupDialogs.QUIT.timeout == 20)
        for i = 1, STATICPOPUP_NUMDIALOGS do
            local frame = { extraFrame = { Hide = function() end } }
            function frame:IsShown() return self.shown end
            function frame:Hide()
                if not self.shown then return end
                self.shown = false
                StaticPopup_OnHide(self)
            end
            _G['StaticPopup'..i] = frame
        end
        function StaticPopup_Show(which)
            local frame = StaticPopup1
            assert(not frame:IsShown())
            local info = assert(StaticPopupDialogs[which])
            frame.which, frame.timeleft, frame.hideOnEscape, frame.shown = which, info.timeout, info.hideOnEscape, true
            StaticPopup_DisplayedFrames[1] = frame
            table.insert(QALogoutPopups, which)
            return frame
        end
        local listener = CreateFrame('Frame')
        listener:RegisterEvent('PLAYER_CAMPING')
        listener:RegisterEvent('PLAYER_QUITING')
        listener:RegisterEvent('LOGOUT_CANCEL')
        listener:RegisterEvent('UI_ERROR_MESSAGE')
        listener:SetScript('OnEvent', function(_, event, ...)
            if event == 'UI_ERROR_MESSAGE' then
                table.insert(QALogoutErrors, (...))
                return
            end
            if event == 'LOGOUT_CANCEL' then QALogoutAcks = QALogoutAcks + 1 end
            UIParent_OnEvent(UIParent, event, ...)
        end)
    )LUA")))) return false;

    int32 Completed = 0;
    int32 Exits = 0;
    bool bWorldLogoutCompleted = false;
    const auto StartWorld = [&]
    {
        if (Socket) Socket->bRunning.Store(false);
        Connection.Reset(NewObject<UWowConnectionManager>());
        Socket = MakeShared<FWowWorldSocket, ESPMode::ThreadSafe>();
        Connection->State = EWowSessionState::WorldInGame;
        Connection->WorldSocket = Socket;
        Socket->bRunning.Store(true);
        Context.ConnectionManager = Connection.Get();
        Context.EntityManager = &Connection->PacketHandler.EntityManager;

        Connection->OnLogoutResponse.AddLambda([&](EWowLogoutMode Mode, uint32 Reason, bool bInstant)
        {
            if (Reason != 0)
                Events.FireEvent(TEXT("UI_ERROR_MESSAGE"), {Events.ResolveText(TEXT("ERR_LOGOUT_FAILED"))});
            else if (!bInstant)
                Events.FireEvent(Mode == EWowLogoutMode::ExitGame ? TEXT("PLAYER_QUITING") : TEXT("PLAYER_CAMPING"));
        });
        Connection->OnLogoutCancelAcknowledged.AddLambda([&]
        {
            Events.FireEvent(TEXT("LOGOUT_CANCEL"));
            Connection->CancelLogout();
        });
        Connection->OnLogoutComplete.AddLambda([&]
        {
            ++Completed;
            // Logout cleanup can trigger the popup's OnHide while still in the world.
            Lua.ExecuteString(TEXT("StaticPopup_Hide('QUIT'); StaticPopup_Hide('CAMP')"));
            Connection->CancelLogout();
        });
        Connection->OnExitGame.AddLambda([&](bool bCompleted)
        {
            ++Exits;
            bWorldLogoutCompleted = bCompleted;
            Connection->ForceQuit();
        });
    };
    StartWorld();

    const auto SentOnly = [&](uint16 Opcode)
    {
        FWowWorldSocket::FQueuedPacket Packet;
        const TArray<uint8> Expected{0, 4, uint8(Opcode), uint8(Opcode >> 8), 0, 0};
        return Socket->SendQueue.Dequeue(Packet) && Packet.Opcode == Opcode && Packet.Frame == Expected
            && Socket->SendQueue.IsEmpty();
    };
    const auto Receive = [&](uint16 Opcode, const TArray<uint8>& Body = {})
    {
        return Connection->HandleLogoutPacket(Opcode, Body);
    };
    const auto LuaOk = [&](const TCHAR* Chunk) { return Lua.ExecuteString(Chunk, TEXT("=logout_lifecycle")); };
    const TArray<uint8> Delayed{0, 0, 0, 0, 0};
    const TArray<uint8> Instant{0, 0, 0, 0, 1};

    Receive(WowOpcode::SMSG_LOGOUT_RESPONSE, Delayed);
    if (!TestTrue(TEXT("Only the first pending request emits an empty 004B"),
        LuaOk(TEXT("assert(#QALogoutPopups==0); Quit(); Quit(); Logout(); assert(#QALogoutPopups==0)")) &&
        SentOnly(WowOpcode::CMSG_LOGOUT_REQUEST))) return false;
    Receive(WowOpcode::SMSG_LOGOUT_RESPONSE, {0, 0, 0, 0});
    Receive(WowOpcode::SMSG_LOGOUT_RESPONSE, {0, 0, 0, 0, 2});
    Receive(WowOpcode::SMSG_LOGOUT_COMPLETE, {0});
    if (!TestTrue(TEXT("Malformed response and completion leave the request pending"),
        Completed == 0 && Exits == 0 && LuaOk(TEXT("assert(#QALogoutPopups==0)")))) return false;
    Receive(WowOpcode::SMSG_LOGOUT_RESPONSE, Delayed);
    Receive(WowOpcode::SMSG_LOGOUT_RESPONSE, Delayed);
    if (!TestTrue(TEXT("A delayed Quit opens one QUIT and stock Escape sends one empty 004E"),
        LuaOk(TEXT("assert(#QALogoutPopups==1 and QALogoutPopups[1]=='QUIT' and StaticPopup1:IsShown()); "
            "assert(StaticPopup_EscapePressed()); CancelLogout(); Quit(); Logout(); assert(not StaticPopup1:IsShown())")) &&
        SentOnly(WowOpcode::CMSG_LOGOUT_CANCEL))) return false;
    Receive(WowOpcode::SMSG_LOGOUT_CANCEL_ACK, {0});
    if (!LuaOk(TEXT("assert(QALogoutAcks==0); Quit()")) || !Socket->SendQueue.IsEmpty()) return false;
    Receive(WowOpcode::SMSG_LOGOUT_CANCEL_ACK);
    Receive(WowOpcode::SMSG_LOGOUT_CANCEL_ACK);
    if (!TestTrue(TEXT("One valid 004F acknowledges cancel and allows a new CAMP request"),
        LuaOk(TEXT("assert(QALogoutAcks==1); Logout()")) && SentOnly(WowOpcode::CMSG_LOGOUT_REQUEST))) return false;
    Receive(WowOpcode::SMSG_LOGOUT_RESPONSE, Delayed);
    if (!TestTrue(TEXT("CAMP cancel calls both native callbacks but sends one cancel"),
        LuaOk(TEXT("assert(QALogoutPopups[2]=='CAMP'); StaticPopup_OnClick(StaticPopup1, 1); "
            "assert(not StaticPopup1:IsShown())")) && SentOnly(WowOpcode::CMSG_LOGOUT_CANCEL))) return false;
    Receive(WowOpcode::SMSG_LOGOUT_CANCEL_ACK);
    if (!LuaOk(TEXT("assert(QALogoutAcks==2); Logout()")) || !SentOnly(WowOpcode::CMSG_LOGOUT_REQUEST)) return false;
    Receive(WowOpcode::SMSG_LOGOUT_RESPONSE, Delayed);
    if (!TestTrue(TEXT("Stock CAMP timer expiry hides the popup and neither cancels nor exits"),
        LuaOk(TEXT("assert(QALogoutPopups[3]=='CAMP'); StaticPopup_OnUpdate(StaticPopup1, 20.25); "
            "assert(StaticPopup1.timeleft==0 and not StaticPopup1:IsShown()); Logout()")) &&
        Completed == 0 && Exits == 0 && Socket->SendQueue.IsEmpty())) return false;
    Receive(WowOpcode::SMSG_LOGOUT_COMPLETE);
    Receive(WowOpcode::SMSG_LOGOUT_COMPLETE);
    if (!TestTrue(TEXT("Normal completion requests character enumeration on the same socket exactly once"),
        Completed == 1 && Exits == 0 && Connection->WorldSocket == Socket &&
        Connection->GetState() == EWowSessionState::WorldRequestingCharList && SentOnly(WowOpcode::CMSG_CHAR_ENUM))) return false;

    Connection->SetState(EWowSessionState::WorldInGame);
    if (!LuaOk(TEXT("Quit()")) || !SentOnly(WowOpcode::CMSG_LOGOUT_REQUEST)) return false;
    Receive(WowOpcode::SMSG_LOGOUT_RESPONSE, {3, 0, 0, 0, 0});
    if (!TestTrue(TEXT("A rejected Quit reports the stock localized error and allows retry"),
        LuaOk(TEXT("assert(#QALogoutErrors==1 and QALogoutErrors[1]==ERR_LOGOUT_FAILED and #QALogoutPopups==3); Quit()")) &&
        SentOnly(WowOpcode::CMSG_LOGOUT_REQUEST))) return false;
    Receive(WowOpcode::SMSG_LOGOUT_RESPONSE, Instant);
    if (!TestTrue(TEXT("An instant Quit waits for server completion and skips the countdown"),
        Completed == 1 && Exits == 0 && LuaOk(TEXT("assert(#QALogoutPopups==3); CancelLogout(); Quit()")) &&
        Socket->SendQueue.IsEmpty())) return false;
    Receive(WowOpcode::SMSG_LOGOUT_COMPLETE);
    Receive(WowOpcode::SMSG_LOGOUT_COMPLETE);
    if (!TestTrue(TEXT("Instant Quit completes once and exits without requesting the roster"),
        Completed == 2 && Exits == 1 && bWorldLogoutCompleted && Socket->SendQueue.IsEmpty())) return false;

    StartWorld();
    if (!LuaOk(TEXT("Quit()")) || !SentOnly(WowOpcode::CMSG_LOGOUT_REQUEST)) return false;
    Receive(WowOpcode::SMSG_LOGOUT_RESPONSE, Delayed);
    if (!TestTrue(TEXT("Stock Exit Now closes immediately without a logout or cancel packet"),
        LuaOk(TEXT("assert(QALogoutPopups[4]=='QUIT'); StaticPopup_OnClick(StaticPopup1, 1); "
            "assert(StaticPopup1.timeleft==0 and not StaticPopup1:IsShown()); ForceQuit(); CancelLogout(); Logout()")) &&
        Completed == 2 && Exits == 2 && !bWorldLogoutCompleted && Socket->SendQueue.IsEmpty())) return false;
    Receive(WowOpcode::SMSG_LOGOUT_COMPLETE);
    if (!TestTrue(TEXT("A late server completion cannot repeat a forced exit"),
        Completed == 2 && Exits == 2 && Socket->SendQueue.IsEmpty())) return false;

    StartWorld();
    if (!LuaOk(TEXT("Quit()")) || !SentOnly(WowOpcode::CMSG_LOGOUT_REQUEST)) return false;
    Receive(WowOpcode::SMSG_LOGOUT_RESPONSE, Delayed);
    if (!TestTrue(TEXT("A cancel requested outside the popup leaves its OnHide pending"),
        LuaOk(TEXT("assert(QALogoutPopups[5]=='QUIT' and StaticPopup1:IsShown()); CancelLogout()")) &&
        SentOnly(WowOpcode::CMSG_LOGOUT_CANCEL))) return false;
    Receive(WowOpcode::SMSG_LOGOUT_COMPLETE);
    Receive(WowOpcode::SMSG_LOGOUT_CANCEL_ACK);
    if (!TestTrue(TEXT("A server completion that beats cancel preserves the original Quit intent"),
        Completed == 3 && Exits == 3 && bWorldLogoutCompleted && Socket->SendQueue.IsEmpty() &&
        LuaOk(TEXT("assert(QALogoutAcks==2 and not StaticPopup1:IsShown())")))) return false;

    StartWorld();
    if (!LuaOk(TEXT("Quit()")) || !SentOnly(WowOpcode::CMSG_LOGOUT_REQUEST)) return false;
    Receive(WowOpcode::SMSG_LOGOUT_RESPONSE, Delayed);
    if (!TestTrue(TEXT("The stock Cancel button dismisses QUIT and sends exactly one cancel"),
        LuaOk(TEXT("assert(QALogoutPopups[6]=='QUIT'); StaticPopup_OnClick(StaticPopup1, 2); "
            "assert(not StaticPopup1:IsShown())")) && SentOnly(WowOpcode::CMSG_LOGOUT_CANCEL))) return false;
    Receive(WowOpcode::SMSG_LOGOUT_CANCEL_ACK);
    if (!LuaOk(TEXT("Logout()")) || !SentOnly(WowOpcode::CMSG_LOGOUT_REQUEST)) return false;
    Receive(WowOpcode::SMSG_LOGOUT_RESPONSE, Delayed);
    if (!LuaOk(TEXT("assert(QALogoutPopups[7]=='CAMP'); CancelLogout(); assert(StaticPopup1:IsShown())")) ||
        !SentOnly(WowOpcode::CMSG_LOGOUT_CANCEL)) return false;
    Receive(WowOpcode::SMSG_LOGOUT_CANCEL_ACK);
    if (!TestTrue(TEXT("004F closes a still-visible popup without reentrant sends"),
        LuaOk(TEXT("assert(QALogoutAcks==4 and not StaticPopup1:IsShown())")) && Socket->SendQueue.IsEmpty())) return false;

    if (!LuaOk(TEXT("Quit()")) || !SentOnly(WowOpcode::CMSG_LOGOUT_REQUEST)) return false;
    Receive(WowOpcode::SMSG_LOGOUT_RESPONSE, Delayed);
    if (!TestTrue(TEXT("Stock QUIT timer expiry waits for the server without an exit or cancel packet"),
        LuaOk(TEXT("assert(QALogoutPopups[8]=='QUIT'); StaticPopup_OnUpdate(StaticPopup1, 20.25); "
            "assert(StaticPopup1.timeleft==0 and not StaticPopup1:IsShown())")) &&
        Completed == 3 && Exits == 3 && Socket->SendQueue.IsEmpty())) return false;
    Receive(WowOpcode::SMSG_LOGOUT_COMPLETE);
    if (!TestTrue(TEXT("Delayed Quit after expiry exits only on 004D"),
        Completed == 4 && Exits == 4 && bWorldLogoutCompleted && Socket->SendQueue.IsEmpty())) return false;

    StartWorld();
    if (!LuaOk(TEXT("Quit()")) || !SentOnly(WowOpcode::CMSG_LOGOUT_REQUEST)) return false;
    Receive(WowOpcode::SMSG_LOGOUT_RESPONSE, Delayed);
    const auto ClosedSocket = Socket;
    Connection->Disconnect();
    Receive(WowOpcode::SMSG_LOGOUT_CANCEL_ACK);
    Receive(WowOpcode::SMSG_LOGOUT_COMPLETE);
    if (!TestTrue(TEXT("A lost connection retires the pending exit intent"),
        LuaOk(TEXT("assert(QALogoutPopups[9]=='QUIT'); StaticPopup_Hide('QUIT')")) &&
        Connection->GetState() == EWowSessionState::Disconnected && !Connection->WorldSocket &&
        ClosedSocket->SendQueue.IsEmpty() && Completed == 4 && Exits == 4)) return false;
    // Re-enter using the same manager. A normal Logout must still return to the roster.
    Socket = MakeShared<FWowWorldSocket, ESPMode::ThreadSafe>();
    Connection->WorldSocket = Socket;
    Socket->bRunning.Store(true);
    Connection->SetState(EWowSessionState::WorldInGame);
    if (!LuaOk(TEXT("Logout()")) || !SentOnly(WowOpcode::CMSG_LOGOUT_REQUEST)) return false;
    Receive(WowOpcode::SMSG_LOGOUT_COMPLETE);
    return TestTrue(TEXT("Recovery preserves legacy completion without a separate 004C"),
        Completed == 5 && Exits == 4 && Connection->GetState() == EWowSessionState::WorldRequestingCharList &&
        SentOnly(WowOpcode::CMSG_CHAR_ENUM));
}
#endif
