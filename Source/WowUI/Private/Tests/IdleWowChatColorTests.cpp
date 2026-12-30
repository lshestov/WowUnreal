#include "Misc/AutomationTest.h"
#include "Components/CanvasPanel.h"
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
#include "WowTextBlock.h"
#include "WowUpdateFields.h"
#include "../LuaApi/LuaApiRegistry.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowHudChatColors, "WowUnreal.Hud.ChatColors",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowHudChatColors::RunTest(const FString&)
{
    FString DataPath;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Read original chat settings handler from the Wrath MPQ"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath) && Mpq.Initialize(DataPath))) return false;
    TArray<uint8> ScriptBytes;
    if (!TestTrue(TEXT("Load original ChatFrame.lua"), Mpq.ReadFile(TEXT("Interface\\FrameXML\\ChatFrame.lua"), ScriptBytes))) return false;
    ScriptBytes.Add(0);
    const FString Source = UTF8_TO_TCHAR(reinterpret_cast<const char*>(ScriptBytes.GetData()));
    const int32 Begin = Source.Find(TEXT("function ChatFrame_ConfigEventHandler(self, event, ...)"));
    const int32 End = Source.Find(TEXT("function ChatFrame_SystemEventHandler(self, event, ...)"));
    if (!TestTrue(TEXT("Find the original configuration event handler"), Begin >= 0 && End > Begin)) return false;

    const int32 NamesBegin = Source.Find(TEXT("function GetColoredName("));
    const int32 NamesEnd = Source.Find(TEXT("function ChatFrame_MessageEventHandler("));
    if (!TestTrue(TEXT("Find the original colored-name helper"), NamesBegin >= 0 && NamesEnd > NamesBegin)) return false;

    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Initialize the isolated Lua VM"), Lua.Initialize(false))) return false;
    WowLuaApi::RegisterAll(Lua.GetState());
    FWowFrameManager Frames;
    FWowEventSystem Events;
    FWowLuaContext Context;
    TStrongObjectPtr<UCanvasPanel> Root(NewObject<UCanvasPanel>());
    TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    Context.FrameManager = &Frames;
    Context.EventSystem = &Events;
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Connection->PacketHandler.EntityManager;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); Lua.Shutdown(); };
    Events.SetLuaVM(&Lua);
    Events.SetFrameManager(&Frames);
    Frames.SetEventSystem(&Events);
    Frames.Initialize(Root.Get());
    Events.CreateFrameObject(Frames.FindFrame(TEXT("UIParent")), TEXT("UIParent"));

    if (!TestTrue(TEXT("Run the stock chat color event logic"), Lua.ExecuteString(Source.Mid(Begin, End - Begin))) ||
        !TestTrue(TEXT("Run the stock colored-name helper"), Lua.ExecuteString(Source.Mid(NamesBegin, NamesEnd - NamesBegin))) ||
        !TestTrue(TEXT("Create a scrolling chat frame with stock message IDs"), Lua.ExecuteString(TEXT(R"lua(
        assert(GetChatTypeIndex('whisper') == 8 and GetChatTypeIndex('WHISPER_FOREIGN') == 9)
        assert(GetChatTypeIndex('WHISPER_INFORM') == 10 and GetChatTypeIndex('SYSTEM') == 1)
        assert(GetChatTypeIndex('CHANNEL1') == 63 and GetChatTypeIndex('CHANNEL10') == 72)
        assert(GetChatTypeIndex('CHANNEL11') == 0 and GetChatTypeIndex('REPLY') == 0)
        local names = {'WHISPER', 'WHISPER_INFORM', 'REPLY', 'SYSTEM', 'SAY', 'YELL', 'PARTY_LEADER', 'CHANNEL10'}
        ChatTypeInfo = {}
        ComplaintLines = {}
        for _, name in ipairs(names) do ChatTypeInfo[name] = {id=GetChatTypeIndex(name), r=1, g=1, b=1} end
        local chat = CreateFrame('ScrollingMessageFrame', 'PaletteChat', UIParent)
        chat:SetPoint('CENTER'); chat:SetSize(450, 160); chat:SetFading(false)
        chat:RegisterEvent('UPDATE_CHAT_COLOR')
        chat:RegisterEvent('UPDATE_CHAT_COLOR_NAME_BY_CLASS')
        for _, name in ipairs(names) do chat:RegisterEvent('CHAT_MSG_'..name) end
        chat:SetScript('OnEvent', function(self, event, message, ...)
            if event == 'UPDATE_CHAT_COLOR' then
                assert(type(select(1, ...)) == 'number')
                return ChatFrame_ConfigEventHandler(self, event, message, ...)
            end
            if event == 'UPDATE_CHAT_COLOR_NAME_BY_CLASS' then
                assert(type(select(1, ...)) == 'boolean')
                return ChatFrame_ConfigEventHandler(self, event, message, ...)
            end
            local info = ChatTypeInfo[event:sub(10)]
            ComplaintLines[message] = tonumber((select(10, ...)))
            self:AddMessage(message, info.r, info.g, info.b, info.id, false, 17, 91)
        end)
    )lua")))) return false;

    WowChatColors::Publish(Lua.GetState(), Events);
    TestTrue(TEXT("Initial palette updates the shared chat table"), Lua.ExecuteString(TEXT(R"lua(
        assert(math.abs(ChatTypeInfo.WHISPER.g - 128/255) < 1e-6 and ChatTypeInfo.REPLY.g == ChatTypeInfo.WHISPER.g)
        assert(ChatTypeInfo.SAY.b == 1 and ChatTypeInfo.SYSTEM.b == 0)
        assert(math.abs(ChatTypeInfo.CHANNEL10.g - 192/255) < 1e-6)
        assert(IdleWowUIState == nil)
    )lua")));

    const FString Marked = TEXT("incoming |cff00ff00|Hitem:2589|h[Cloth]|h|r");
    Events.FireChatMessage(7, 0, 1, TEXT("Peer"), Marked, FString());
    Events.FireChatMessage(9, 0, 1, TEXT("Peer"), TEXT("outgoing"), FString());
    Events.FireChatMessage(0, 0, 0, FString(), TEXT("system"), FString());
    Events.FireChatMessage(1, 0, 1, TEXT("Peer"), TEXT("say"), FString());
    Events.FireChatMessage(51, 0, 1, TEXT("Peer"), TEXT("party leader"), FString());
    Events.FireChatMessage(8, 0, 1, TEXT("Peer"), TEXT("foreign"), FString());
    Frames.RefreshLayout();
    const int64 Handle = Frames.FindFrame(TEXT("PaletteChat"));
    const auto HasColor = [&](int32 Index, FColor Expected)
    {
        const auto* Line = Frames.FindMessage(Handle, Index);
        return Line && Line->Color.ToFColor(false) == Expected;
    };
    TestTrue(TEXT("Incoming, outgoing and foreign whispers default to #FF80FF"),
        HasColor(1, FColor(255, 128, 255)) && HasColor(2, FColor(255, 128, 255)) && HasColor(6, FColor(255, 128, 255)));
    TestTrue(TEXT("System, say and party leader keep their distinct palette values"),
        HasColor(3, FColor(255, 255, 0)) && HasColor(4, FColor::White) && HasColor(5, FColor(118, 200, 255)));

    TestTrue(TEXT("The stock color API records the per-character preference"), Lua.ExecuteString(TEXT(R"lua(
        ChangeChatColor('wHiSpEr', 0, 1, 1)
        ChangeChatColor('unsupported', 1, 0, 0)
        assert(IdleWowUIState.chat_color_WHISPER == 65535 and IdleWowUIState.chat_color_UNSUPPORTED == nil)
        assert(ChatTypeInfo.WHISPER.r == 0 and ChatTypeInfo.REPLY.r == 0 and ChatTypeInfo.WHISPER_INFORM.r == 1)
        local text, access, typeID, extra = PaletteChat:GetMessageInfo(1)
        assert(access == 17 and typeID == 8 and extra == 91 and text:find('|Hitem:2589', 1, true))
    )lua")));
    TestTrue(TEXT("Chat without a complaint record leaves the report action unavailable"), Lua.ExecuteString(TEXT(R"lua(
        assert(CanComplainChat(0) == nil and CanComplainChat(91) == nil)
        assert(CanComplainChat('Peer') == nil and CanComplainChat('Peer', 'incoming') == nil)
        assert(not pcall(CanComplainChat, nil))
    )lua")));
    TestTrue(TEXT("Existing matching lines are recolored, outgoing and ordinary chat retain their colors"),
        HasColor(1, FColor::Cyan) && HasColor(6, FColor::Cyan) && HasColor(2, FColor(255, 128, 255)) && HasColor(4, FColor::White));
    const auto* State = Frames.MessageFrames.Find(Handle);
    bool bRenderedMarkedLine = false;
    if (State) for (const auto& Widget : State->Widgets)
    {
        const auto* Label = Cast<UWowTextBlock>(Widget.Get());
        if (!Label || !Label->Markup().Plain.StartsWith(TEXT("incoming"))) continue;
        bRenderedMarkedLine = Label->GetColorAndOpacity().GetSpecifiedColor().ToFColorSRGB() == FColor::Cyan &&
            Label->Markup().Rich.Contains(TEXT("ff00ff00")) && Label->Markup().Links.Num() == 1 &&
            Label->Markup().Links[0].Data == TEXT("item:2589");
    }
    TestTrue(TEXT("Slate uses the recolored base RGB while inline color and link survive"), bRenderedMarkedLine);

    TestTrue(TEXT("Prepare a fresh default chat table as FrameXML does on reload"), Lua.ExecuteString(TEXT("ChatTypeInfo.WHISPER.r = 1")));
    WowChatColors::Publish(Lua.GetState(), Events);
    TestTrue(TEXT("Startup reapplies the stored whisper color"), Lua.ExecuteString(TEXT("assert(ChatTypeInfo.WHISPER.r == 0)")));

    auto& Packets = Connection->PacketHandler;
    Packets.PlayerNameCache.Add(31, TEXT("ClassColorPeer"));
    Packets.PlayerIdentities.Add(31, {3, 1, 8, TEXT("OtherRealm"), {}});
    TestTrue(TEXT("Known GUIDs and the stock class-color event"), Lua.ExecuteString(TEXT(R"LUA(
        assert(not pcall(GetPlayerInfoByGUID,{}))
        assert(not pcall(GetPlayerInfoByGUID,'invalid'))
        assert(not pcall(SetChatColorNameByClass,{},true))
        local class,token,race,raceToken,sex,name,realm=GetPlayerInfoByGUID('0x000000000000001f')
        assert(class=='Mage' and token=='MAGE' and sex==3 and name=='ClassColorPeer' and realm=='OtherRealm')
        assert(select('#',GetPlayerInfoByGUID('0x0000000000000020'))==0)
        assert(select('#',GetPlayerInfoByGUID('0xF13000000000001F'))==0)
        RAID_CLASS_COLORS={MAGE={r=.25,g=.78,b=.92}}
        QAClassNames={}
        PaletteChat:HookScript('OnEvent',function(_,event,...)
            if event=='CHAT_MSG_SAY' or event=='CHAT_MSG_YELL' then
                QAClassNames[#QAClassNames+1]=GetColoredName(event,...)
            end
        end)
        SetChatColorNameByClass('SAY',true)
        assert(ChatTypeInfo.SAY.colorNameByClass and not ChatTypeInfo.YELL.colorNameByClass)
    )LUA")));
    Events.FireChatMessage(1, 0, 31, TEXT("ClassColorPeer"), TEXT("Say body"), FString());
    Events.FireChatMessage(6, 0, 31, TEXT("ClassColorPeer"), TEXT("Yell body"), FString());
    Events.FireChatMessage(1, 0, 0, TEXT("Server"), TEXT("No player identity"), FString());
    TestTrue(TEXT("Two next messages keep their base colors and only Say colors the sender name"), Lua.ExecuteString(TEXT(R"LUA(
        assert(QAClassNames[1]:find('^|cff%x%x%x%x%x%xClassColorPeer|r$') and QAClassNames[2]=='ClassColorPeer' and QAClassNames[3]=='Server')
        assert(ChatTypeInfo.SAY.r==1 and ChatTypeInfo.SAY.g==1 and ChatTypeInfo.SAY.b==1)
        ChatTypeInfo.SAY.colorNameByClass=nil
    )LUA")));
    WowChatColors::Publish(Lua.GetState(), Events);
    TestTrue(TEXT("The class setting is restored independently of RGB on reload"), Lua.ExecuteString(TEXT(R"LUA(
        assert(ChatTypeInfo.SAY.colorNameByClass==true)
        SetChatColorNameByClass('SAY',false)
        assert(ChatTypeInfo.SAY.colorNameByClass==false)
    )LUA")));
    Packets.EntityManager.LocalPlayerGuid = 77;
    auto& Listener = Packets.EntityManager.PromoteToTyped(77, WowTypeMask::PLAYER | WowTypeMask::UNIT);
    Listener.SetField(UnitField::BYTES_0, 1u | (1u << 8)); // Human warrior.
    Listener.SetField(PlayerField::SKILL_INFO, 98); // Common.
    Listener.SetField(PlayerField::SKILL_INFO + 1, 300u | (300u << 16));
    Packets.KnownSpells.Add(668);
    Packets.ChatComplaintMode = 2;
    Events.FireChatMessage(7, 7, 2, TEXT("Other"), TEXT("reportable text"), FString());
    Events.FireChatMessage(1, 7, 77, TEXT("Self"), TEXT("self echo"), FString());
    TestTrue(TEXT("Known chat lines may be reported by ID or matching author and text"), Lua.ExecuteString(TEXT(R"lua(
        assert(ComplaintLines['reportable text'] > 0 and CanComplainChat(ComplaintLines['reportable text']) == 1)
        assert(CanComplainChat('oThEr', 'REPORTABLE TEXT') == 1 and CanComplainChat('OTHER') == 1)
        assert(CanComplainChat(ComplaintLines['self echo']) == nil and CanComplainChat('Other', 'different text') == nil)
        assert(CanComplainChat(0) == nil)
        ComplainChat(ComplaintLines['reportable text'])
    )lua")));
    TestFalse(TEXT("A complaint attempted without a socket is not recorded as sent"), Packets.HasComplainedAboutChatSender(2));
    FWowFriendInfo Friend;
    Friend.Guid = 2;
    Packets.FriendsList.Add(Friend);
    TestTrue(TEXT("A sender already on the friends list is ineligible"), Lua.ExecuteString(TEXT("assert(CanComplainChat(ComplaintLines['reportable text']) == nil)")));
    Packets.FriendsList.Reset();
    Packets.ChatComplaintMode = 0;
    TestTrue(TEXT("Disabling the server complaint feature gates known chat records"), Lua.ExecuteString(TEXT("assert(CanComplainChat('Other') == nil)")));
    return true;
}
#endif
