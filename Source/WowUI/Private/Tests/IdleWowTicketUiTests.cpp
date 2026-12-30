#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
#include "../LuaApi/LuaApiRegistry.h"
#include "../LuaApi/LuaTicketApi.h"
#include "Components/CanvasPanel.h"
#include "Formats/Dbc/DbcStore.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/ScopeExit.h"
#include "Mpq/MpqManager.h"
#include "UObject/StrongObjectPtr.h"
#include "WowAddonLoader.h"
#include "WowAssetCache.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"
#include "WowFrameManager.h"
#include "WowFrameXmlParser.h"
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

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowGMSurveyUiTest, "WowUnreal.Hud.GMSurvey",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowGMSurveyUiTest::RunTest(const FString&)
{
    FString Path;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open the original DBC and AddOn archives"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Path) && Mpq.Initialize(Path))) return false;
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsLoaded() && !Dbc.LoadAll(Mpq)) return false;
    const auto* Survey = Dbc.GMSurveys().ForLocale(0);
    if (!TestTrue(TEXT("The enUS current survey is form 9 with seven questions"),
        Survey && Survey->Id == 9 && Survey->Questions.Num() == 7)) return false;
    const int32 AnswerCounts[] = {12, 3, 6, 6, 6, 6, 6};
    for (int32 Index = 0; Index < Survey->Questions.Num(); ++Index)
    {
        TestEqual(TEXT("Original question ID"), Survey->Questions[Index].Id, uint32(35 + Index));
        TestEqual(TEXT("Original number of answers"), Survey->Questions[Index].Answers.Num(), AnswerCounts[Index]);
    }
    TestTrue(TEXT("The enUS representative question retains its authored curly apostrophe"),
        Survey->Questions[4].Text.Contains(FString::Chr(TCHAR(0x2019))));

    FWowLuaVM Lua;
    if (!Lua.Initialize()) return false;
    FWowAssetCache Cache;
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
    WowLuaApi::SetAddonLoaderContext(&Mpq, Lua);
    Events.SetLuaVM(&Lua);
    Events.SetFrameManager(&Frames);
    Frames.SetEventSystem(&Events);
    Frames.SetMpqManager(&Mpq);
    Frames.SetAssetCache(&Cache);
    Frames.Initialize(Canvas.Get());
    Events.CreateFrameObject(Frames.FindFrame(TEXT("UIParent")), TEXT("UIParent"));

    for (const TCHAR* File : {TEXT("Interface\\FrameXML\\GlobalStrings.lua"), TEXT("Interface\\FrameXML\\Constants.lua"),
        TEXT("Interface\\FrameXML\\UIPanelTemplates.lua"), TEXT("Interface\\FrameXML\\HelpFrame.lua")})
    {
        TArray<uint8> Bytes;
        if (!TestTrue(File, Mpq.ReadFile(File, Bytes) && Lua.ExecuteBuffer(Bytes, File))) return false;
    }
    TArray<uint8> Templates;
    const TCHAR* TemplateFile = TEXT("Interface\\FrameXML\\UIPanelTemplates.xml");
    if (!TestTrue(TEXT("Read the stock survey control templates"), Mpq.ReadFile(TemplateFile, Templates))) return false;
    for (const auto& Directive : FWowFrameXmlParser::ParseXml(Templates, TemplateFile))
        if (Directive.Type == FWowXmlDirective::EType::Frame && Directive.FrameDef.bVirtual)
            Frames.CreateFrame(Directive.FrameDef);
    FWowTocData Toc;
    if (!TestTrue(TEXT("The survey is a stock load-on-demand AddOn"),
        FWowAddonLoader::ReadAddonToc(&Mpq, TEXT("Blizzard_GMSurveyUI"), Toc) && Toc.bLoadOnDemand)) return false;

    if (!Lua.ExecuteString(TEXT(R"LUA(
        TOOLTIP_DEFAULT_BACKGROUND_COLOR={r=0.09,g=0.09,b=0.19}
        TicketStatusFrame=CreateFrame('Frame','TicketStatusFrame',UIParent)
        TicketStatusFrame:Hide()
        TicketStatusTitleText=TicketStatusFrame:CreateFontString('TicketStatusTitleText','OVERLAY')
        TicketStatusTitleText:SetFont('Fonts\\FRIZQT__.TTF',12)
        TicketStatusTime=TicketStatusFrame:CreateFontString('TicketStatusTime','OVERLAY')
        TicketStatusFrameIcon=TicketStatusFrame:CreateTexture('TicketStatusFrameIcon')
        TicketStatusFrameButton=CreateFrame('Button','TicketStatusFrameButton',TicketStatusFrame)
        function UIFrameFlash() end
        function ShowUIPanel(frame) frame:Show() end
        function HideUIPanel(frame) frame:Hide() end
        function GMSurveyFrame_LoadUI() assert(LoadAddOn('Blizzard_GMSurveyUI')) end
        UIErrorsFrame={AddMessage=function(_,text) SurveyNotice=text end}
        local listener=CreateFrame('Frame',nil,UIParent)
        SurveysShown=0
        listener:RegisterEvent('GMSURVEY_DISPLAY')
        listener:RegisterEvent('GMRESPONSE_RECEIVED')
        listener:SetScript('OnEvent',function(_,event,...)
            if event=='GMSURVEY_DISPLAY' then
                SurveysShown=SurveysShown+1
                HelpFrame_OnEvent(TicketStatusFrame,event,...)
            else
                TicketText,ResponseText=...
            end
        end)
        assert(GMSurveyQuestion(1) and not GMSurveyQuestion(8) and GMSurveyNumAnswers(8)==0)
        assert(GMSurveyNumAnswers(1)==12 and GMSurveyAnswer(1,1)=='N/A' and GMSurveyAnswer(1,12)=='10')
        assert(GMSurveyNumAnswers(2)==3 and GMSurveyAnswer(2,3)=='No' and not GMSurveyAnswer(2,4))
        assert(not IsAddOnLoaded('Blizzard_GMSurveyUI'))
    )LUA"))) return false;
    WowLuaTickets::InstallGuards(Lua);

    Handler.EntityManager.LocalPlayerGuid = 1;
    Handler.EntityManager.PromoteToTyped(1, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    TArray<uint32> Sent;
    TArray<uint8> SurveyBody;
    int32 SurveySends = 0;
    Handler.OnSendPacket.BindLambda([&](uint32 Op, const TArray<uint8>& Body)
    {
        Sent.Add(Op);
        if (Op == WowOpcode::CMSG_GMSURVEY_SUBMIT)
        {
            ++SurveySends;
            SurveyBody = Body;
        }
    });
    auto Resolve = [&](uint8 Id, uint8 Offer)
    {
        if (!Handler.RequestTicket()) return false;
        Handler.HandlePacket(WowOpcode::SMSG_GMRESPONSE_RECEIVED,
            {1,0,0,0, Id,0,0,0, 'Q',0, 'A',0, 0,0,0});
        WowLuaTickets::Update(Lua.GetState());
        if (!Lua.ExecuteString(TEXT("assert(TicketText=='Q' and ResponseText=='A'); GMResponseResolve()"))) return false;
        if (!TestEqual(TEXT("Resolving the response queues 04F0"), Sent.Last(), uint32(WowOpcode::CMSG_GMRESPONSE_RESOLVE)))
            return false;
        Handler.HandlePacket(WowOpcode::SMSG_GMRESPONSE_STATUS_UPDATE, {Offer,0});
        WowLuaTickets::Update(Lua.GetState());
        Handler.HandlePacket(WowOpcode::SMSG_GMRESPONSE_STATUS_UPDATE, {Offer});
        Handler.HandlePacket(WowOpcode::SMSG_GMTICKET_DELETETICKET, {9,0,0,0});
        Handler.HandlePacket(WowOpcode::SMSG_GMTICKET_GETTICKET, {10,0,0,0});
        WowLuaTickets::Update(Lua.GetState());
        return true;
    };
    if (!Resolve(1, 0)) return false;
    TestTrue(TEXT("No invitation means the stock AddOn stays unloaded and Submit is silent"),
        Lua.ExecuteString(TEXT("assert(SurveysShown==0 and not IsAddOnLoaded('Blizzard_GMSurveyUI')); GMSurveySubmit()"))
        && !Sent.Contains(WowOpcode::CMSG_GMSURVEY_SUBMIT));
    if (!Resolve(2, 1)) return false;
    if (!TestTrue(TEXT("The next invitation loads the stock AddOn only when the status button opens it"),
        Lua.ExecuteString(TEXT(R"LUA(
            assert(SurveysShown==1 and TicketStatusFrame.hasGMSurvey and not IsAddOnLoaded('Blizzard_GMSurveyUI'))
            TicketStatusFrameButton_OnClick(TicketStatusFrameButton)
            assert(IsAddOnLoaded('Blizzard_GMSurveyUI') and GMSurveyFrame:IsShown() and GMSurveyFrame.numQuestions==7)
            assert(GMSurveyQuestion1RadioButton11Score:GetText()=='10')
            GMSurveyRadioButton_OnClick(GMSurveyQuestion1RadioButton11)
            GMSurveyRadioButton_OnClick(GMSurveyQuestion2RadioButton2)
            GMSurveyFrameComment:SetText('qa '..string.char(195,169))
            GMSurveySubmitButton:Click()
            assert(not GMSurveyFrame:IsShown() and SurveyNotice==GMSURVEY_SUBMITTED)
            assert(select('#',GMSurveySubmit())==0)
        )LUA")))) return false;
    TestEqual(TEXT("The one-time UI submit sends 032A exactly once"), SurveySends, 1);
    if (!TestEqual(TEXT("The packed body has seven answers, zero terminator and a UTF-8 comment"), SurveyBody.Num(), 56))
        return false;
    FPacketReader Reader(SurveyBody.GetData(), SurveyBody.Num());
    TestEqual(TEXT("Survey ID"), Reader.ReadU32(), 9u);
    for (uint32 Question = 35; Question <= 41; ++Question)
    {
        TestEqual(TEXT("Wire question ID"), Reader.ReadU32(), Question);
        TestEqual(TEXT("Wire rank is the radio-button ID"), uint32(Reader.ReadU8()), Question == 35 ? 11u : Question == 36 ? 2u : 0u);
        TestTrue(TEXT("The stock form emits empty per-answer comments"), Reader.ReadCString().IsEmpty());
    }
    TestEqual(TEXT("Zero question terminates the answers"), Reader.ReadU32(), 0u);
    TestEqual(TEXT("The exact Unicode overall comment is preserved"), Reader.ReadCString(), FString(TEXT("qa \u00E9")));
    TestEqual(TEXT("There are no extra bytes"), Reader.Remaining(), 0);

    if (!Resolve(3, 1)) return false;
    TestTrue(TEXT("A temporarily displaced survey is still available and starts with a fresh comment"),
        Lua.ExecuteString(TEXT(R"LUA(
            TicketStatusFrameButton_OnClick(TicketStatusFrameButton)
            assert(GMSurveyFrame:IsShown() and GMSurveyFrameComment:GetText()=="")
            HideUIPanel(GMSurveyFrame)
            assert(TicketStatusFrame:IsShown() and TicketStatusFrame.hasGMSurvey and IdleWowCanSubmitSurvey())
        )LUA")));
    TestTrue(TEXT("Canceling the stock panel retires the second invitation without a packet"),
        Lua.ExecuteString(TEXT(R"LUA(
            TicketStatusFrameButton_OnClick(TicketStatusFrameButton)
            assert(GMSurveyFrame:IsShown())
            GMSurveyCancelButton:Click()
            assert(not GMSurveyFrame:IsShown() and not IdleWowCanSubmitSurvey())
            GMSurveySubmit()
        )LUA")) && SurveySends == 1);
    if (!Resolve(4, 1)) return false;
    TestTrue(TEXT("Open another invitation before the realm withdraws it"),
        Lua.ExecuteString(TEXT("TicketStatusFrameButton_OnClick(TicketStatusFrameButton); assert(GMSurveyFrame:IsShown())")));
    Handler.HandlePacket(WowOpcode::SMSG_GM_TICKET_STATUS_UPDATE, {2,0,0,0});
    WowLuaTickets::Update(Lua.GetState());
    TestTrue(TEXT("A withdrawn invitation leaves no stale panel or submission"),
        Lua.ExecuteString(TEXT(R"LUA(
            assert(not TicketStatusFrame.hasGMSurvey and not GMSurveyFrame:IsShown())
            assert(not IdleWowCanSubmitSurvey())
            GMSurveySubmit()
        )LUA")) && SurveySends == 1);
    return true;
}
#endif
