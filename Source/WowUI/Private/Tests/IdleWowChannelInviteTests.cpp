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

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowChannelInviteTest, "WowUnreal.Hud.ChannelInvites",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

namespace
{
void AppendWireText(TArray<uint8>& Bytes, const char* Text)
{
    Bytes.Append(reinterpret_cast<const uint8*>(Text), FCStringAnsi::Strlen(Text) + 1);
}

TArray<uint8> Invite(uint64 Inviter, const char* Channel)
{
    TArray<uint8> Bytes{0x18};
    AppendWireText(Bytes, Channel);
    Bytes.Append(reinterpret_cast<const uint8*>(&Inviter), sizeof(Inviter));
    return Bytes;
}

TArray<uint8> NameReply(uint8 Guid, const char* Name)
{
    TArray<uint8> Bytes{1, Guid, 0}; // Packed low-byte GUID, then success.
    AppendWireText(Bytes, Name);
    Bytes.Append({0, 1, 0, 1, 0}); // Empty realm, race, gender, class, no declined names.
    return Bytes;
}
}

bool FWowChannelInviteTest::RunTest(const FString&)
{
    FString Path;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open the local 12340 UI data"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Path) && Mpq.Initialize(Path))) return false;
    FWowLuaVM Lua;
    if (!Lua.Initialize()) return false;
    FWowFrameManager Frames;
    FWowEventSystem Events;
    FWowLuaContext Context;
    const TStrongObjectPtr<UCanvasPanel> Canvas(NewObject<UCanvasPanel>());
    const TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& Handler = Connection->PacketHandler;
    Handler.EntityManager.LocalPlayerGuid = 1;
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

    for (const TCHAR* File : {TEXT("Interface\\FrameXML\\GlobalStrings.lua"), TEXT("Interface\\FrameXML\\Constants.lua"),
        TEXT("Interface\\FrameXML\\AutoComplete.lua"), TEXT("Interface\\FrameXML\\StaticPopup.lua")})
    {
        TArray<uint8> Bytes;
        if (!TestTrue(File, Mpq.ReadFile(File, Bytes) && Lua.ExecuteBuffer(Bytes, File))) return false;
    }

    struct FTraffic { uint32 Opcode; TArray<uint8> Body; };
    TArray<FTraffic> Sent;
    Handler.OnSendPacket.BindLambda([&](uint32 Op, const TArray<uint8>& Body) { Sent.Add({Op, Body}); });
    const auto Update = [&] { WowLuaApi::UpdateChannels(Lua.GetState()); };
    const auto SendInvite = [&](uint64 Guid, const char* Channel)
    {
        Handler.HandlePacket(WowOpcode::SMSG_CHANNEL_NOTIFY, Invite(Guid, Channel));
    };
    const auto Resolve = [&](uint8 Guid, const char* Name)
    {
        Handler.HandlePacket(WowOpcode::SMSG_NAME_QUERY_RESPONSE, NameReply(Guid, Name));
    };
    if (!TestTrue(TEXT("Watch event order and both native chat paths"), Lua.ExecuteString(TEXT(R"LUA(
        QAChannelEvents={}
        local watcher=CreateFrame('Frame')
        for _, name in ipairs({'CHANNEL_INVITE_REQUEST','CHAT_MSG_CHANNEL_NOTICE_USER','CHAT_MSG_CHANNEL_NOTICE','CHAT_MSG_SYSTEM'}) do
            watcher:RegisterEvent(name)
        end
        watcher:SetScript('OnEvent',function(_,event,...)
            table.insert(QAChannelEvents,{event,...})
        end)
        function QAAssertInvite(index,channel,inviter)
            local popup,chat=QAChannelEvents[index],QAChannelEvents[index+1]
            assert(popup[1]=='CHANNEL_INVITE_REQUEST' and #popup==3 and popup[2]==channel and popup[3]==inviter)
            assert(chat[1]=='CHAT_MSG_CHANNEL_NOTICE_USER' and chat[2]=='INVITE' and chat[3]==inviter)
            assert(chat[5]==channel and chat[6]=='' and chat[8]==0 and chat[9]==0 and chat[10]==channel)
        end
    )LUA")))) return false;

    Handler.PlayerNameCache.Add(21, TEXT("Coral"));
    SendInvite(21, "QAInstant");
    Update();
    if (!TestTrue(TEXT("Cached sender delivers one popup then one chat notice without sending a query"),
        Sent.IsEmpty() && Lua.ExecuteString(TEXT("assert(#QAChannelEvents==2); QAAssertInvite(1,'QAInstant','Coral')")))) return false;

    SendInvite(42, "QAFirst");
    SendInvite(43, "QASecond");
    Update();
    Update();
    if (!TestTrue(TEXT("Wait for each unresolved sender and request its GUID once"), Sent.Num() == 2 &&
        Sent[0].Opcode == WowOpcode::CMSG_NAME_QUERY && Sent[0].Body == TArray<uint8>{42,0,0,0,0,0,0,0} &&
        Sent[1].Opcode == WowOpcode::CMSG_NAME_QUERY && Sent[1].Body == TArray<uint8>{43,0,0,0,0,0,0,0} &&
        Lua.ExecuteString(TEXT("assert(#QAChannelEvents==2)")))) return false;
    Resolve(43, "Lagoon");
    Update();
    Resolve(42, "Shoal");
    Update();
    Update();
    if (!TestTrue(TEXT("Reverse name response order keeps each invite paired with its own channel"),
        Lua.ExecuteString(TEXT("assert(#QAChannelEvents==6); QAAssertInvite(3,'QASecond','Lagoon'); QAAssertInvite(5,'QAFirst','Shoal')")))) return false;

    Handler.IgnoreList.AddDefaulted_GetRef().Guid = 61;
    SendInvite(61, "QAIgnoredBefore");
    SendInvite(0xf130000000000022ull, "QAInvalidSender");
    SendInvite(0, "QAMissingSender");
    auto Bad = Invite(62, "QATrailing");
    Bad.Add(0);
    Handler.HandlePacket(WowOpcode::SMSG_CHANNEL_NOTIFY, Bad);
    Update();
    if (!TestTrue(TEXT("Ignored, invalid and malformed invites send no name query and reach no Lua event"),
        Sent.Num() == 2 && Lua.ExecuteString(TEXT("assert(#QAChannelEvents==6)")))) return false;

    SendInvite(63, "QAIgnoredWhileWaiting");
    Handler.IgnoreList.AddDefaulted_GetRef().Guid = 63;
    Resolve(63, "Quiet");
    Update();
    if (!TestTrue(TEXT("An ignore established while the name is in flight also suppresses chat and popups"),
        Sent.Num() == 3 && Sent.Last().Opcode == WowOpcode::CMSG_NAME_QUERY &&
        Lua.ExecuteString(TEXT("assert(#QAChannelEvents==6)")))) return false;

    SendInvite(65, "QAExpired");
    if (!TestTrue(TEXT("An unresolved invite enters the bounded notice queue"), Handler.ChannelNotices.Num() == 1)) return false;
    Handler.ChannelNotices.Last().ReceivedAt -= 6;
    Update();
    Resolve(65, "Late");
    Update();
    SendInvite(66, "QAPreviousWorld");
    Handler.ResetChannels();
    Resolve(66, "Previous");
    Update();
    if (!TestTrue(TEXT("Late name responses after expiry or reset cannot reopen an invite"),
        Handler.ChannelNotices.IsEmpty() && Lua.ExecuteString(TEXT("assert(#QAChannelEvents==6)")))) return false;

    TArray<uint8> Acknowledgment{29};
    AppendWireText(Acknowledgment, "QAFirst");
    AppendWireText(Acknowledgment, "Shoal");
    Handler.HandlePacket(WowOpcode::SMSG_CHANNEL_NOTIFY, Acknowledgment);
    Update();
    if (!TestTrue(TEXT("The inviter still receives the stock chat-only acknowledgment"), Lua.ExecuteString(TEXT(R"LUA(
        local ack=QAChannelEvents[7]
        assert(#QAChannelEvents==7 and ack[1]=='CHAT_MSG_CHANNEL_NOTICE_USER' and ack[2]=='PLAYER_INVITED' and ack[3]=='Shoal')
    )LUA")))) return false;

    Sent.Reset();
    if (!TestTrue(TEXT("The stock close and accept handlers both reach DeclineInvite with the channel name"),
        Lua.ExecuteString(TEXT(R"LUA(
            assert(not pcall(DeclineInvite,nil))
            local function popup(channel)
                local dialog={which='CHAT_CHANNEL_INVITE',data=channel,shown=true,extraFrame={Hide=function() end}}
                function dialog:IsShown() return self.shown end
                function dialog:Hide() self.shown=false; StaticPopup_OnHide(self) end
                return dialog
            end
            local declined=popup('QASecond')
            StaticPopup_OnClick(declined,2)
            assert(not declined:IsShown())
            DEFAULT_CHAT_FRAME={channelList={},zoneChannelList={},GetID=function() return 1 end}
            JoinPermanentChannel=function(name,password,window,display)
                assert(name=='QAFirst' and password==nil and window==1 and display==1)
                QAJoinBeforeHide=true
                return 0,name
            end
            local decline=DeclineInvite
            DeclineInvite=function(channel)
                if channel=='QAFirst' then assert(QAJoinBeforeHide) end
                return decline(channel)
            end
            local accepted=popup('QAFirst')
            StaticPopup_OnClick(accepted,1)
            assert(QAJoinBeforeHide and not accepted:IsShown() and DEFAULT_CHAT_FRAME.channelList[1]=='QAFirst')
            DeclineInvite('MissingSlot')
            DeclineInvite(9)
            DeclineInvite('QA\000Tail')
        )LUA")))) return false;
    FWowChannel& Joined = Handler.Channels.AddDefaulted_GetRef();
    Joined.Name = TEXT("QAJoined");
    Joined.Number = 4;
    if (!Lua.ExecuteString(TEXT("DeclineInvite(4)"))) return false;
    TArray<uint8> Declined, Accepted, Named, Numeric;
    AppendWireText(Declined, "QASecond");
    AppendWireText(Accepted, "QAFirst");
    AppendWireText(Named, "MissingSlot");
    AppendWireText(Numeric, "QAJoined");
    return TestTrue(TEXT("0410 carries only one terminated channel string and does not require membership"),
        Sent.Num() == 4 && Sent[0].Opcode == WowOpcode::CMSG_DECLINE_CHANNEL_INVITE && Sent[0].Body == Declined &&
        Sent[1].Opcode == WowOpcode::CMSG_DECLINE_CHANNEL_INVITE && Sent[1].Body == Accepted &&
        Sent[2].Opcode == WowOpcode::CMSG_DECLINE_CHANNEL_INVITE && Sent[2].Body == Named &&
        Sent[3].Opcode == WowOpcode::CMSG_DECLINE_CHANNEL_INVITE && Sent[3].Body == Numeric);
}
#endif
