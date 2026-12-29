#include "Misc/AutomationTest.h"
#include "Components/CanvasPanel.h"
#include "Formats/Dbc/DbcStore.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/ScopeExit.h"
#include "Mpq/MpqManager.h"
#include "UObject/StrongObjectPtr.h"
#include "WowChatColors.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"
#include "WowFrameManager.h"
#include "WowLuaVM.h"
#include "../LuaApi/LuaApiRegistry.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
extern "C" {
#include "lua.h"
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowHudChatReset, "WowUnreal.Hud.ChatReset",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowHudChatReset::RunTest(const FString&)
{
    FString DataPath;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open the original chat FrameXML and channel records"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath) && Mpq.Initialize(DataPath))) return false;
    TArray<uint8> ScriptBytes;
    if (!TestTrue(TEXT("Read stock ChatFrame.lua"), Mpq.ReadFile(TEXT("Interface\\FrameXML\\ChatFrame.lua"), ScriptBytes))) return false;
    ScriptBytes.Add(0);
    const FString Script = UTF8_TO_TCHAR(reinterpret_cast<const char*>(ScriptBytes.GetData()));

    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
    if (!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);
    const auto* DefaultChannel = Dbc.ItemUi().ChatChannels().FindByPredicate([](const auto& Row) { return (Row.Flags & 1) != 0; });
    if (!TestNotNull(TEXT("Find an original default channel in ChatChannels.dbc"), DefaultChannel)) return false;

    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Initialize an isolated Lua VM"), Lua.Initialize(false))) return false;
    WowLuaApi::RegisterAll(Lua.GetState());
    FWowFrameManager Frames;
    FWowEventSystem Events;
    FWowLuaContext Context;
    TStrongObjectPtr<UCanvasPanel> Root(NewObject<UCanvasPanel>());
    TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    Context.FrameManager = &Frames;
    Context.EventSystem = &Events;
    Context.ConnectionManager = Connection.Get();
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); Lua.Shutdown(); };
    Events.SetLuaVM(&Lua);
    Events.SetFrameManager(&Frames);
    Frames.SetEventSystem(&Events);
    Frames.Initialize(Root.Get());
    Events.CreateFrameObject(Frames.FindFrame(TEXT("UIParent")), TEXT("UIParent"));

    const auto InstallStock = [&](const TCHAR* Begin, const TCHAR* End)
    {
        const int32 Start = Script.Find(Begin);
        const int32 Stop = Script.Find(End);
        return Start >= 0 && Stop > Start && Lua.ExecuteString(Script.Mid(Start, Stop - Start));
    };
    if (!TestTrue(TEXT("Install stock chat group and settings handlers"),
        InstallStock(TEXT("ChatTypeGroup = {};"), TEXT("ChatTypeGroupInverted = {};")) &&
        InstallStock(TEXT("SlashCmdList[\"JOIN\"]"), TEXT("SlashCmdList[\"LEAVE\"]")) &&
        InstallStock(TEXT("function ChatFrame_RegisterForMessages("), TEXT("function ChatFrame_AddChannel(")) &&
        InstallStock(TEXT("function ChatFrame_ConfigEventHandler("), TEXT("function ChatFrame_SystemEventHandler(")))) return false;

    auto& Channels = Connection->PacketHandler.Channels;
    FWowChannel& Builtin = Channels.AddDefaulted_GetRef();
    Builtin.Id = DefaultChannel->Id;
    Builtin.Number = 1;
    Builtin.Name = DefaultChannel->Name;
    FWowChannel& Custom = Channels.AddDefaulted_GetRef();
    Custom.Number = 2;
    Custom.Name = TEXT("QAChatResetCustom");
    lua_pushstring(Lua.GetState(), TCHAR_TO_UTF8(*DefaultChannel->Name));
    lua_setglobal(Lua.GetState(), "QADefaultChannel");

    if (!TestTrue(TEXT("Prepare customized windows, channel filters and existing message subscriptions"), Lua.ExecuteString(TEXT(R"lua(
        function FCF_GetChatWindowInfo(id) return GetChatWindowInfo(id) end
        ChatTypeInfo = {SAY={id=GetChatTypeIndex('SAY')}, YELL={id=GetChatTypeIndex('YELL')}, CHANNEL={r=1,g=1,b=1,id=0}}
        QAGeneral = CreateFrame('ScrollingMessageFrame', 'QAGeneral', UIParent)
        QACombat = CreateFrame('ScrollingMessageFrame', 'QACombat', UIParent)
        local function Configure(frame, id)
            frame:SetID(id)
            frame.messageTypeList,frame.channelList,frame.zoneChannelList = {},{},{}
            ChatFrame_RegisterForMessages(frame, GetChatWindowMessages(id))
            ChatFrame_RegisterForChannels(frame, GetChatWindowChannels(id))
        end
        IdleWowUIState = {unrelated=123, channelFilter_10_old=1, chat_color_YELL=0, chat_class_color_SAY=1}
        RemoveChatWindowChannel(1, QADefaultChannel)
        AddChatWindowChannel(2, 'QAChatResetCustom')
        Configure(QAGeneral,1)
        Configure(QACombat,2)
        assert(QAGeneral:IsEventRegistered('CHAT_MSG_SAY'))
        assert(select(1,GetChatWindowChannels(2))=='QAChatResetCustom')
        SetChatWindowName(3,'Custom tab')
        SetChatWindowDocked(3,3)
        SetChatWindowShown(3,true)
        SetChatWindowSavedDimensions(3,620,240)
        SetChatWindowSavedPosition(3,'TOP',.2,.3)
        AddChatWindowMessages(3,'YELL')
        ChangeChatColor('SAY',0,.5,1)
        ChangeChatColor('CHANNEL4',1,0,0)
        SetChatColorNameByClass('SAY',true)
        ChatFrame_RemoveAllMessageGroups(QAGeneral)
        ChatFrame_RemoveAllMessageGroups(QACombat)
        QAGeneral.channelList,QAGeneral.zoneChannelList={},{}
        QACombat.channelList,QACombat.zoneChannelList={},{}
        assert(not QAGeneral:IsEventRegistered('CHAT_MSG_SAY'))
        QAMessages={}
        for _,frame in ipairs({QAGeneral,QACombat}) do
            frame:RegisterEvent('UPDATE_CHAT_WINDOWS')
            frame:RegisterEvent('UPDATE_CHAT_COLOR')
            frame:RegisterEvent('UPDATE_CHAT_COLOR_NAME_BY_CLASS')
            frame:SetScript('OnEvent', function(self,event,...)
                if not ChatFrame_ConfigEventHandler(self,event,...) then
                    table.insert(QAMessages,{self:GetID(),event,(...)})
                end
            end)
        end
        QAEvents={}
        local observer=CreateFrame('Frame',nil,UIParent)
        observer:RegisterEvent('UPDATE_CHAT_WINDOWS')
        observer:RegisterEvent('UPDATE_CHAT_COLOR')
        observer:RegisterEvent('UPDATE_CHAT_COLOR_NAME_BY_CLASS')
        observer:SetScript('OnEvent',function(_,event,kind,...)
            if event=='UPDATE_CHAT_WINDOWS' then
                table.insert(QAEvents,event)
            elseif kind=='SAY' or kind=='CHANNEL4' then
                table.insert(QAEvents,{event,kind,...})
            end
        end)
    )lua")))) return false;

    if (!TestTrue(TEXT("Native reset restores defaults and publishes a complete settings update"), Lua.ExecuteString(TEXT(R"lua(
        ResetChatWindows()
        assert(select('#',GetChatWindowMessages(1))==39 and select('#',GetChatWindowMessages(2))==6)
        assert(select('#',GetChatWindowMessages(3))==0)
        local name, font, _, _, _, _, shown, locked, dock=GetChatWindowInfo(3)
        assert(name=='' and font==0 and not shown and locked and dock==nil)
        assert(GetChatWindowSavedPosition(3)==nil)
        local w,h=GetChatWindowSavedDimensions(3)
        assert(w==430 and h==120)
        assert(QAGeneral:IsEventRegistered('CHAT_MSG_SAY') and QAGeneral:IsEventRegistered('CHAT_MSG_SYSTEM'))
        assert(QACombat:IsEventRegistered('CHAT_MSG_COMBAT_XP_GAIN') and not QACombat:IsEventRegistered('CHAT_MSG_SAY'))
        assert(QAGeneral.channelList[1]==QADefaultChannel and QAGeneral.channelList[2]==nil and #QACombat.channelList==0)
        assert(QAEvents[1]=='UPDATE_CHAT_WINDOWS' and #QAEvents==5)
        assert(QAEvents[2][1]=='UPDATE_CHAT_COLOR' and QAEvents[2][2]=='SAY' and QAEvents[2][3]==1)
        assert(QAEvents[3][1]=='UPDATE_CHAT_COLOR_NAME_BY_CLASS' and QAEvents[3][2]=='SAY' and QAEvents[3][3]==false)
        assert(QAEvents[4][1]=='UPDATE_CHAT_COLOR' and QAEvents[4][2]=='CHANNEL4' and math.abs(QAEvents[4][4]-192/255)<1e-6)
        assert(ChatTypeInfo.SAY.r==1 and ChatTypeInfo.SAY.colorNameByClass==false and math.abs(ChatTypeInfo.YELL.g-64/255)<1e-6)
        assert(IdleWowUIState.chat_color_SAY==nil and IdleWowUIState.chat_color_YELL==nil and IdleWowUIState.chat_class_color_SAY==nil)
        assert(IdleWowUIState.channelFilter_10_old==nil and IdleWowUIState.unrelated==123)
    )lua")))) return false;
    TestEqual(TEXT("Reset preserves both network channel memberships"), Channels.Num(), 2);
    const uint32 ChannelRevision = Connection->PacketHandler.ChannelRevision;
    Custom.Leaving = true;
    TestTrue(TEXT("A pending leave cannot restore a window subscription"), Lua.ExecuteString(TEXT(R"lua(
        assert(select('#',JoinPermanentChannel('QAChatResetCustom',nil,1,1))==0)
        assert(select('#',GetChatWindowChannels(1))==2)
    )lua")));
    Custom.Leaving = false;
    if (!TestTrue(TEXT("Joining an existing channel restores only the requested window without joining again"), Lua.ExecuteString(TEXT(R"lua(
        local id,name=JoinPermanentChannel('qachatresetcustom',nil,10,1)
        assert(id==0 and name=='QAChatResetCustom')
        assert(select('#',GetChatWindowChannels(10))==2)
        assert(GetChatWindowChannels(10)=='QAChatResetCustom')
        assert(select('#',GetChatWindowChannels(1))==2 and #QAGeneral.channelList==1)
        for _,window in ipairs({0,11}) do
            assert(JoinPermanentChannel('qachatresetcustom',nil,window,1)==0)
            assert(IdleWowUIState['channelFilter_'..window..'_qachatresetcustom']==nil)
        end
        id,name=JoinPermanentChannel(QADefaultChannel,nil,2,1)
        assert(id>0 and name==QADefaultChannel and GetChatWindowChannels(2)==QADefaultChannel)
        DEFAULT_CHAT_FRAME=QAGeneral
        SlashCmdList.JOIN('qachatresetcustom')
        assert(#QAGeneral.channelList==2 and QAGeneral.channelList[2]=='QAChatResetCustom')
        assert(QAGeneral.zoneChannelList[2]==0 and select('#',GetChatWindowChannels(1))==4)
        assert(GetChatWindowChannels(10)=='QAChatResetCustom' and GetChatWindowChannels(2)==QADefaultChannel)
    )lua")))) return false;
    TestEqual(TEXT("Rejoining through Lua keeps the existing memberships"), Channels.Num(), 2);
    TestEqual(TEXT("Rejoining does not change the network channel revision"), Connection->PacketHandler.ChannelRevision, ChannelRevision);
    TestTrue(TEXT("Rejoining does not queue a fresh network join"), Connection->PacketHandler.ChannelJoins.IsEmpty());
    Events.FireChatMessage(1, 0, 3, TEXT("Peer"), TEXT("say after reset"), FString());
    Events.FireChatMessage(0, 0, 0, FString(), TEXT("system after reset"), FString());
    TestTrue(TEXT("The restored subscriptions receive actual incoming chat events"), Lua.ExecuteString(TEXT(R"lua(
        assert(#QAMessages==2 and QAMessages[1][1]==1 and QAMessages[1][2]=='CHAT_MSG_SAY')
        assert(QAMessages[1][3]=='say after reset' and QAMessages[2][2]=='CHAT_MSG_SYSTEM' and QAMessages[2][3]=='system after reset')
        ChatTypeInfo.SAY.r=0
    )lua")));
    WowChatColors::Publish(Lua.GetState(), Events);
    TestTrue(TEXT("Loading the saved preferences leaves the restored palette in place"), Lua.ExecuteString(TEXT("assert(ChatTypeInfo.SAY.r==1)")));
    if (!TestTrue(TEXT("Listen for channel notifications on the restored chat window"), Lua.ExecuteString(TEXT(R"lua(
        assert(QAGeneral:IsEventRegistered('CHAT_MSG_CHANNEL_NOTICE'))
        QAGeneral:SetScript('OnEvent',function(_,event,...)
            if event=='CHAT_MSG_CHANNEL_NOTICE' then QAJoin={...} end
        end)
    )lua")))) return false;
    auto& Notice = Connection->PacketHandler.ChannelNotices.AddDefaulted_GetRef();
    Notice.Type = 2;
    Notice.Number = 1;
    Notice.Id = DefaultChannel->Id;
    Notice.Channel = DefaultChannel->Name;
    WowLuaApi::UpdateChannels(Lua.GetState());
    TestTrue(TEXT("Channel suffix and line number are numeric in 12340"), Lua.ExecuteString(TEXT(R"lua(
        assert(QAJoin and QAJoin[1]=='YOU_JOINED' and QAJoin[8]==1 and QAJoin[9]==QADefaultChannel)
        assert(type(QAJoin[7])=='number' and QAJoin[10]==0 and QAJoin[11]==0 and QAJoin[13]==0)
        assert(not (QAJoin[10]>0))
    )lua")));
    return true;
}
#endif
