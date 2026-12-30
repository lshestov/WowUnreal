#include "Misc/AutomationTest.h"
#include "Components/CanvasPanel.h"
#include "Engine/GameInstance.h"
#include "Misc/ScopeExit.h"
#include "Subsystems/SubsystemCollection.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowUIManager.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowServerMotdTest, "WowUnreal.Hud.ServerMotd",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FWowServerMotdTest::RunTest(const FString&)
{
    TStrongObjectPtr<UGameInstance> Instance(NewObject<UGameInstance>());
    TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>(Instance.Get()));
    TStrongObjectPtr<UWowUIManager> UI(NewObject<UWowUIManager>(Instance.Get()));
    TStrongObjectPtr<UCanvasPanel> Canvas(NewObject<UCanvasPanel>());
    FSubsystemCollection<UGameInstanceSubsystem> Subsystems;
    UI->Initialize(Subsystems);
    ON_SCOPE_EXIT { UI->Deinitialize(); };
    auto& Frames = *UI->GetFrameManager();
    Frames.Initialize(Canvas.Get());
    UI->GetEventSystem()->CreateFrameObject(Frames.FindFrame(TEXT("UIParent")), TEXT("UIParent"));
    UI->SetConnectionManager(Connection.Get());

    const auto CheckLua = [&](const TCHAR* Label, const TCHAR* Script)
    {
        return TestTrue(Label, UI->GetLuaVM()->ExecuteString(Script, TEXT("=ServerMotd")));
    };
    if (!CheckLua(TEXT("Register stock chat and Knowledge Base event names"), TEXT(R"lua(
        chat, notices = {}, 0
        firstLine = 'Welcome!'
        secondLine = '|cff00ff00Caf'..string.char(195,169)..'|r'
        local listener = CreateFrame('Frame', nil, UIParent)
        listener:RegisterEvent('CHAT_MSG_SYSTEM')
        listener:RegisterEvent('KNOWLEDGE_BASE_SYSTEM_MOTD_UPDATED')
        listener:RegisterEvent('KNOWLEDGE_BASE_SYSTEM_MOTD_UPDATE')
        listener:SetScript('OnEvent', function(_, event, message, sender, language, channel, target, flags)
            if event == 'CHAT_MSG_SYSTEM' then
                assert(sender == '' and language == '' and channel == '' and target == '' and flags == 'MOTD')
                chat[#chat + 1] = message
            elseif event == 'KNOWLEDGE_BASE_SYSTEM_MOTD_UPDATE' then
                frameXmlNotices = (frameXmlNotices or 0) + 1
                assert(frameXmlNotices == notices and cached == KBSystem_GetMOTD())
            else
                notices = notices + 1
                cached = KBSystem_GetMOTD()
                linesWhenNotified = #chat
            end
        end)
    )lua"))) return false;

    auto& Handler = Connection->PacketHandler;
    // AzerothCore writes a little-endian uint32 count and UTF-8 C strings, with no lengths.
    const TArray<uint8> Packet = {
        2, 0, 0, 0, 'W', 'e', 'l', 'c', 'o', 'm', 'e', '!', 0,
        '|', 'c', 'f', 'f', '0', '0', 'f', 'f', '0', '0', 'C', 'a', 'f', 0xc3, 0xa9, '|', 'r', 0
    };
    Connection->SetState(EWowSessionState::WorldEnteringWorld);
    Handler.HandlePacket(0x033d, Packet);
    CheckLua(TEXT("An early packet is retained before the chat becomes ready"), TEXT("assert(#chat == 0 and notices == 0)"));

    UI->bUILoaded = true;
    UI->DispatchPendingServerMotd();
    CheckLua(TEXT("Previously loaded UI cannot drain a packet while entering world"), TEXT("assert(#chat == 0 and notices == 0)"));
    Connection->SetState(EWowSessionState::WorldInGame);
    UI->DispatchPendingServerMotd();
    UI->DispatchPendingServerMotd();
    UI->SetConnectionManager(Connection.Get());
    CheckLua(TEXT("Ready chat gets two ordered lines once, and the Knowledge Base sees them joined"), TEXT(R"lua(
        assert(#chat == 2 and chat[1] == firstLine and chat[2] == secondLine)
        assert(notices == 1 and frameXmlNotices == 1 and linesWhenNotified == 2 and cached == firstLine..'\n'..secondLine)
    )lua"));

    TArray<uint8> Invalid = Packet;
    Invalid.Pop(); // The first line is complete, the second is missing its terminator.
    Handler.HandlePacket(0x033d, Invalid);
    Invalid = Packet;
    Invalid.Add(0); // Trailing data beyond the declared count.
    Handler.HandlePacket(0x033d, Invalid);
    Handler.HandlePacket(0x033d, {2, 0, 0, 0, 'x', 0, 0xc0, 0xaf, 0}); // Overlong UTF-8.
    Handler.HandlePacket(0x033d, {0xff, 0xff, 0xff, 0xff, 0});
    Handler.HandlePacket(0x033d, {0, 0, 0});
    CheckLua(TEXT("Malformed packets publish no partial lines and preserve the last valid value"), TEXT(R"lua(
        assert(#chat == 2 and notices == 1 and KBSystem_GetMOTD() == cached)
    )lua"));

    Handler.HandlePacket(0x033d, {0, 0, 0, 0});
    CheckLua(TEXT("An empty message updates the Knowledge Base without adding chat lines"), TEXT("assert(#chat == 2 and notices == 2 and cached == nil and KBSystem_GetMOTD() == nil)"));

    UI->bReloadRequested = true;
    Handler.HandlePacket(0x033d, {1, 0, 0, 0, 'o', 'l', 'd', 0});
    Connection->Disconnect();
    UI->bReloadRequested = false;
    Connection->SetState(EWowSessionState::WorldEnteringWorld);
    UI->bReloadRequested = true;
    Handler.HandlePacket(0x033d, Packet);
    Connection->SetState(EWowSessionState::WorldInGame);
    UI->DispatchPendingServerMotd();
    CheckLua(TEXT("Login waits for the replacement FrameXML after re-entry"), TEXT("assert(#chat == 2 and notices == 2)"));
    UI->bReloadRequested = false;
    UI->DispatchPendingServerMotd();
    UI->DispatchPendingServerMotd();
    CheckLua(TEXT("A new session gets the same welcome once and no text leaks from the previous session"), TEXT(R"lua(
        assert(#chat == 4 and chat[3] == firstLine and chat[4] == secondLine)
        assert(notices == 3 and frameXmlNotices == 3 and linesWhenNotified == 4 and cached == firstLine..'\n'..secondLine)
    )lua"));
    return true;
}
#endif
