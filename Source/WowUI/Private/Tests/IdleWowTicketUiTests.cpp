#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
#include "../LuaApi/LuaApiRegistry.h"
#include "../LuaApi/LuaTicketApi.h"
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

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowTicketUiTest, "WowUnreal.Hud.TicketUi",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowTicketUiTest::RunTest(const FString&)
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

    for (const TCHAR* File : {TEXT("Interface\\FrameXML\\GlobalStrings.lua"), TEXT("Interface\\FrameXML\\Constants.lua"),
        TEXT("Interface\\FrameXML\\HelpFrame.lua")})
    {
        TArray<uint8> Bytes;
        if (!TestTrue(File, Mpq.ReadFile(File, Bytes) && Lua.ExecuteBuffer(Bytes, File))) return false;
    }
    Handler.EntityManager.LocalPlayerGuid = 1;
    Handler.EntityManager.PromoteToTyped(1, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    TArray<uint32> Sent;
    Handler.OnSendPacket.BindLambda([&](uint32 Op, const TArray<uint8>&) { Sent.Add(Op); });
    if (!Lua.ExecuteString(TEXT(R"LUA(
        HelpFrame=CreateFrame('Frame','HelpFrame',UIParent)
        HelpFrame:Hide()
        HelpFrame_OnLoad(HelpFrame)
        HelpFrame:SetScript('OnEvent',HelpFrame_OnEvent)
        for _, name in ipairs({'HelpFrameStuckOpenTicket','HelpFrameOpenTicketSubmit','KnowledgeBaseFrameGMTalk',
            'KnowledgeBaseFrameReportIssue','KnowledgeBaseFrameEditTicket','KnowledgeBaseFrameAbandonTicket'}) do
            CreateFrame('Button',name,HelpFrame)
        end
        HelpFrameOpenTicket=CreateFrame('Frame','HelpFrameOpenTicket',HelpFrame)
        HelpFrameOpenTicket:Hide()
        HelpFrameOpenTicketEditBox=CreateFrame('EditBox','HelpFrameOpenTicketEditBox',HelpFrameOpenTicket)
        HelpFrameOpenTicketLabel=HelpFrame:CreateFontString('HelpFrameOpenTicketLabel','OVERLAY')
        TicketStatusTitleText=HelpFrame:CreateFontString('TicketStatusTitleText','OVERLAY')
        TicketStatusTime=HelpFrame:CreateFontString('TicketStatusTime','OVERLAY')
        for _,label in ipairs({HelpFrameOpenTicketLabel,TicketStatusTitleText,TicketStatusTime}) do
            label:SetFont("Fonts\\FRIZQT__.TTF",12)
        end
        TicketStatusFrame=CreateFrame('Frame','TicketStatusFrame',UIParent)
        StaticPopupDialogs={}
        function StaticPopup_Show(name) QAPopup=name end
        function ShowUIPanel(f) f:Show() end
        function HideUIPanel(f) f:Hide() end
        local listener=CreateFrame('Frame',nil,UIParent)
        listener:RegisterEvent('UPDATE_TICKET')
        listener:SetScript('OnEvent',function(_,event,...) QATicket={n=select('#',...),...} end)
    )LUA"))) return false;
    WowLuaTickets::InstallGuards(Lua);
    Events.FireEvent(TEXT("PLAYER_ENTERING_WORLD"));
    if (!TestTrue(TEXT("No changes while waiting for server status"), Lua.ExecuteString(TEXT(R"LUA(
        GetGMStatus()
        assert(not HelpFrame_IsGMTicketQueueActive())
        HelpFrame_ShowFrame('NeedMoreHelp')
        assert(QAPopup=='HELP_TICKET_QUEUE_DISABLED' and not HelpFrameOpenTicket:IsShown())
        NewGMTicket('ignored',true)
    )LUA")) && Sent == TArray<uint32>{0x211,0x21a})) return false;
    Handler.HandlePacket(0x212, {10,0,0,0});
    Handler.HandlePacket(0x21b, {1,0,0,0});
    WowLuaTickets::Update(Lua.GetState());
    if (!TestTrue(TEXT("No ticket means no event arguments, submit rejects blank text"),
        Lua.ExecuteString(TEXT(R"LUA(
            assert(QATicket.n==0 and HelpFrame_IsGMTicketQueueActive())
            assert(KnowledgeBaseFrameGMTalk:IsEnabled()==1)
            HelpFrame_ShowFrame('OpenTicket')
            HelpFrameOpenTicketEditBox:SetText('   ')
            HelpFrameOpenTicketSubmit_OnClick()
            assert(HelpFrameOpenTicket:IsVisible())
            HelpFrameOpenTicketEditBox:SetText('draft')
        )LUA")) && Sent.Num()==2)) return false;
    Handler.HandlePacket(0x21b, {0,0,0,0});
    WowLuaTickets::Update(Lua.GetState());
    if (!TestTrue(TEXT("Disabling a queue preserves the draft and blocks submission"),
        Lua.ExecuteString(TEXT(R"LUA(
            assert(HelpFrameOpenTicketSubmit:IsEnabled()~=1)
            HelpFrameOpenTicketSubmit_OnClick()
            assert(HelpFrameOpenTicket:IsVisible() and HelpFrameOpenTicketEditBox:GetText()=='draft')
        )LUA")) && Sent.Num()==2)) return false;
    Handler.HandlePacket(0x21b, {1,0,0,0});
    WowLuaTickets::Update(Lua.GetState());
    if (!TestTrue(TEXT("Only a sent request closes the window"),
        Lua.ExecuteString(TEXT("HelpFrameOpenTicketSubmit_OnClick(); assert(not HelpFrame:IsVisible())")) &&
        Sent.Num()==3 && Sent.Last()==0x205)) return false;
    Handler.HandlePacket(0x206, {2,0,0,0});
    Handler.HandlePacket(0x212, {6,0,0,0, 7,0,0,0, 'd','r','a','f','t',0, 0,
        0,0,0,0, 0,0,0,0, 0,0,0,0, 0,1});
    WowLuaTickets::Update(Lua.GetState());
    return TestTrue(TEXT("The stock ticket handler receives typed fields even with category zero"),
        Sent.Num()==4 && Sent.Last()==0x211 && Lua.ExecuteString(TEXT(R"LUA(
            assert(QATicket.n==7 and QATicket[1]==0 and QATicket[2]=='draft')
            for i=3,7 do assert(type(QATicket[i])=='number') end
            assert(HelpFrame_HaveGMTicket() and TicketStatusTime:GetText()==GM_TICKET_SERVICE_SOON)
        )LUA")));
}
#endif
