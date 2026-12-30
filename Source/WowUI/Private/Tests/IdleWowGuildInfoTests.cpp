#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
#include "../LuaApi/LuaApiRegistry.h"
#include "Components/CanvasPanel.h"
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

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowGuildInfoTest, "WowUnreal.Hud.GuildInfo",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowGuildInfoTest::RunTest(const FString&)
{
    FString Path;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open the original 12340 UI data"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Path) && Mpq.Initialize(Path))) return false;

    FWowLuaVM Lua;
    if (!Lua.Initialize()) return false;
    FWowLuaContext Context;
    FWowEventSystem Events;
    FWowFrameManager Frames;
    const TStrongObjectPtr<UCanvasPanel> Canvas(NewObject<UCanvasPanel>());
    const TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& Handler = Connection->PacketHandler;
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Handler.EntityManager;
    Context.EventSystem = &Events;
    Context.FrameManager = &Frames;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); Lua.Shutdown(); };
    Events.SetLuaVM(&Lua);
    Events.SetFrameManager(&Frames);
    Frames.SetEventSystem(&Events);
    Frames.Initialize(Canvas.Get());
    Events.CreateFrameObject(Frames.FindFrame(TEXT("UIParent")), TEXT("UIParent"));

    TArray<uint8> Strings, ChatFrame;
    if (!TestTrue(TEXT("Read the stock strings and the slash handler"),
        Mpq.ReadFile(TEXT("Interface\\FrameXML\\GlobalStrings.lua"), Strings) &&
        Mpq.ReadFile(TEXT("Interface\\FrameXML\\ChatFrame.lua"), ChatFrame) &&
        Lua.ExecuteBuffer(Strings, TEXT("GlobalStrings.lua")))) return false;
    ChatFrame.Add(0);
    const FString Script = UTF8_TO_TCHAR(reinterpret_cast<const char*>(ChatFrame.GetData()));
    const int32 Begin = Script.Find(TEXT("SlashCmdList[\"GUILD_INFO\"] = function(msg)"));
    const int32 End = Script.Find(TEXT("\nend"), ESearchCase::CaseSensitive, ESearchDir::FromStart, Begin);
    if (!TestTrue(TEXT("Install the original slash handler and listen to system chat"),
        Begin != INDEX_NONE && End > Begin && Lua.ExecuteString(TEXT("SlashCmdList={}")) &&
        Lua.ExecuteString(Script.Mid(Begin, End - Begin + 4)) && Lua.ExecuteString(TEXT(R"LUA(
            QAGuildInfoLines={}
            local watcher=CreateFrame('Frame',nil,UIParent)
            watcher:RegisterEvent('CHAT_MSG_SYSTEM')
            watcher:SetScript('OnEvent',function(_,event,message,sender)
                assert(event=='CHAT_MSG_SYSTEM' and sender=='')
                table.insert(QAGuildInfoLines,message)
            end)
            function QAGuildInfoSlash(alias)
                for i=1,4 do
                    if _G['SLASH_GUILD_INFO'..i]==alias then return SlashCmdList.GUILD_INFO('') end
                end
                error('Missing stock guild alias '..alias)
            end
        )LUA")))) return false;

    Handler.EntityManager.LocalPlayerGuid = 1;
    auto& Player = Handler.EntityManager.PromoteToTyped(1, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    TArray<uint32> Requests;
    Handler.OnSendPacket.BindLambda([&](uint32 Opcode, const TArray<uint8>& Body)
    {
        Requests.Add(Opcode);
        TestTrue(TEXT("Guild info request must have an empty body"), Body.IsEmpty());
    });
    TestTrue(TEXT("Both stock aliases send the request even for an unguilded player"),
        Lua.ExecuteString(TEXT("QAGuildInfoSlash('/ginfo'); QAGuildInfoSlash('/guildinfo')")) &&
        Requests == TArray<uint32>{WowOpcode::CMSG_GUILD_INFO, WowOpcode::CMSG_GUILD_INFO});
    WowLuaApi::UpdateGuildState(Lua.GetState());
    TestTrue(TEXT("No lines are invented when the realm has not answered"),
        Lua.ExecuteString(TEXT("assert(#QAGuildInfoLines==0)")));

    Player.SetField(PlayerField::GUILD_ID, 7);
    const auto Packet = [](const char* Name, uint32 PackedDate, uint32 Members, uint32 Accounts)
    {
        TArray<uint8> Body;
        Body.Append(reinterpret_cast<const uint8*>(Name), FCStringAnsi::Strlen(Name) + 1);
        for (const uint32 Field : {PackedDate, Members, Accounts})
            Body.Append(reinterpret_cast<const uint8*>(&Field), sizeof(Field));
        return Body;
    };
    constexpr uint32 LeapDay = (24u << 24) | (1u << 20) | (28u << 14) | (4u << 11) | (19u << 6) | 6u;
    const auto SendReply = [&Handler](const TArray<uint8>& Body) { Handler.HandlePacket(WowOpcode::SMSG_GUILD_INFO, Body); };
    const TArray<uint8> Reply = Packet("QA 100% Guild", LeapDay, 9, 5);
    for (int32 Length = 0; Length < Reply.Num(); ++Length)
    {
        auto Truncated = Reply;
        Truncated.SetNum(Length);
        SendReply(Truncated);
    }
    TArray<uint8> Extra = Reply;
    Extra.Add(0);
    SendReply(Extra);
    SendReply(Packet("", LeapDay, 9, 5));
    SendReply(Packet("Bad\xFF", LeapDay, 9, 5));
    SendReply(Packet("Bad|cffffffff", LeapDay, 9, 5));
    SendReply(Packet("QA 100% Guild", (LeapDay & ~(31u << 24)) | (23u << 24), 9, 5));
    SendReply(Packet("QA 100% Guild", LeapDay, 0xFFFFFFFFu, 5));
    SendReply(Packet("QA 100% Guild", LeapDay, 9, 10));
    WowLuaApi::UpdateGuildState(Lua.GetState());
    TestTrue(TEXT("Malformed replies publish no partial system message"),
        Lua.ExecuteString(TEXT("assert(#QAGuildInfoLines==0)")));

    SendReply(Reply);
    SendReply(Packet("QA Next Guild", LeapDay, 10, 6));
    WowLuaApi::UpdateGuildState(Lua.GetState());
    WowLuaApi::UpdateGuildState(Lua.GetState());
    TestTrue(TEXT("Each reply produces the two localized system lines in order exactly once"),
        Lua.ExecuteString(TEXT(R"LUA(
            assert(#QAGuildInfoLines==4)
            assert(QAGuildInfoLines[1]=='Guild: QA 100% Guild')
            assert(QAGuildInfoLines[2]=='Guild created 2-29-2024, 9 players, 5 accounts')
            assert(QAGuildInfoLines[3]=='Guild: QA Next Guild')
            assert(QAGuildInfoLines[4]=='Guild created 2-29-2024, 10 players, 6 accounts')
        )LUA")));

    SendReply(Reply);
    Handler.ResetGuildState();
    WowLuaApi::UpdateGuildState(Lua.GetState());
    TestTrue(TEXT("A session reset discards undelivered guild info lines"),
        Lua.ExecuteString(TEXT("assert(#QAGuildInfoLines==4)")));
    return true;
}
#endif
