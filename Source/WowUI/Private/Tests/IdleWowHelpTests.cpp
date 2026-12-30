#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
#include "../LuaApi/LuaApiRegistry.h"
#include "../LuaApi/LuaHelpApi.h"
#include "Components/CanvasPanel.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/ScopeExit.h"
#include "Mpq/MpqManager.h"
#include "UObject/StrongObjectPtr.h"
#include "WowEventSystem.h"
#include "WowFrameManager.h"
#include "WowLuaVM.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowHelpOfflineTest, "WowUnreal.Hud.HelpOffline",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowHelpOfflineTest::RunTest(const FString&)
{
    FString DataPath;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open 12340 UI data"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath) && Mpq.Initialize(DataPath))) return false;

    FWowLuaVM Lua;
    if (!Lua.Initialize()) return false;
    FWowFrameManager Frames;
    FWowEventSystem Events;
    FWowLuaContext Context;
    const TStrongObjectPtr<UCanvasPanel> Canvas(NewObject<UCanvasPanel>());
    Context.FrameManager = &Frames;
    Context.EventSystem = &Events;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); Lua.Shutdown(); };
    Events.SetLuaVM(&Lua);
    Events.SetFrameManager(&Frames);
    Frames.SetEventSystem(&Events);
    Frames.SetMpqManager(&Mpq);
    Frames.Initialize(Canvas.Get());
    Events.CreateFrameObject(Frames.FindFrame(TEXT("UIParent")), TEXT("UIParent"));

    for (const TCHAR* File : {TEXT("Interface\\FrameXML\\GlobalStrings.lua"), TEXT("Interface\\FrameXML\\Constants.lua"),
        TEXT("Interface\\FrameXML\\UIDropDownMenu.lua"), TEXT("Interface\\FrameXML\\KnowledgeBaseFrame.lua"),
        TEXT("Interface\\FrameXML\\HelpFrame.lua")})
    {
        TArray<uint8> Bytes;
        if (!TestTrue(File, Mpq.ReadFile(File, Bytes) && Lua.ExecuteBuffer(Bytes, File))) return false;
    }

    if (!Lua.ExecuteString(TEXT(R"LUA(
        HelpFrame = CreateFrame("Frame", "HelpFrame", UIParent)
        KnowledgeBaseFrame = CreateFrame("Frame", "KnowledgeBaseFrame", HelpFrame)
        local kb = KnowledgeBaseFrame
        for _, suffix in ipairs({"ErrorFrame", "ArticleListFrame", "ArticleScrollFrame"}) do
            CreateFrame("Frame", "KnowledgeBase" .. suffix, kb)
        end
        for _, name in ipairs({"KnowledgeBaseFrameTopIssuesButton", "KnowledgeBaseFrameSearchButton",
            "KnowledgeBaseArticleListFrameNextButton", "KnowledgeBaseArticleListFramePreviousButton"}) do
            local button = CreateFrame("Button", name, kb)
            button:CreateFontString(name .. "Text", "ARTWORK"):SetFont("Fonts\\FRIZQT__.TTF", 12)
        end
        for _, name in ipairs({"KnowledgeBaseFrameCategoryDropDown", "KnowledgeBaseFrameSubCategoryDropDown"}) do
            local dropdown = CreateFrame("Frame", name, kb)
            CreateFrame("Button", name .. "Button", dropdown)
            dropdown:CreateFontString(name .. "Text", "ARTWORK"):SetFont("Fonts\\FRIZQT__.TTF", 12)
        end
        KnowledgeBaseErrorFrameText = KnowledgeBaseErrorFrame:CreateFontString("KnowledgeBaseErrorFrameText", "ARTWORK")
        KnowledgeBaseErrorFrameText:SetFont("Fonts\\FRIZQT__.TTF", 12)
        KnowledgeBaseErrorFrame:Hide()
        QAHelpEvents = {}
        local events = {"KNOWLEDGE_BASE_SETUP_LOAD_FAILURE", "KNOWLEDGE_BASE_QUERY_LOAD_FAILURE",
            "KNOWLEDGE_BASE_ARTICLE_LOAD_FAILURE", "KNOWLEDGE_BASE_SETUP_LOAD_SUCCESS"}
        for _, event in ipairs(events) do kb:RegisterEvent(event) end
        kb:SetScript("OnEvent", function(self, event, ...)
            assert(select("#", ...) == 0)
            QAHelpEvents[#QAHelpEvents + 1] = event
            KnowledgeBaseFrame_OnEvent(self, event, ...)
        end)

        assert(not KBSetup_IsLoaded() and not KBQuery_IsLoaded() and not KBArticle_IsLoaded())
        assert(KBSystem_GetServerNotice() == nil)
        KnowledgeBaseErrorFrameText:SetText(nil)
        assert(KnowledgeBaseErrorFrameText:GetText() == nil)
        KnowledgeBaseErrorFrameText:SetText("")
        assert(KnowledgeBaseErrorFrameText:GetText() == nil)
        local edit = CreateFrame("EditBox", nil, kb)
        edit:SetText("")
        assert(edit:GetText() == "")
        KBSetup_BeginLoading(20, 1)
        KBSetup_BeginLoading(20, 1)
        assert(#QAHelpEvents == 0 and not KnowledgeBaseErrorFrame:IsShown())
    )LUA"))) return false;

    WowLuaHelp::DispatchKnowledgeBaseEvents(Lua.GetState());
    if (!TestTrue(TEXT("Stock failure shows the localized error, keeps retry enabled, and leaves search disabled"),
        Lua.ExecuteString(TEXT(R"LUA(
            assert(#QAHelpEvents == 1 and QAHelpEvents[1] == "KNOWLEDGE_BASE_SETUP_LOAD_FAILURE")
            assert(KnowledgeBaseErrorFrame:IsShown() and KnowledgeBaseErrorFrameText:GetText() == KBASE_ERROR_LOAD_FAILURE)
            assert(not KnowledgeBaseArticleListFrame:IsShown() and not KnowledgeBaseArticleScrollFrame:IsShown())
            assert(KnowledgeBaseFrameTopIssuesButton:IsEnabled() == 1 and KnowledgeBaseFrameSearchButton:IsEnabled() ~= 1)
            assert(KnowledgeBaseFrameCategoryDropDown.isDisabled == 1 and KBASE_SETUP_LOADED == 0)
            KnowledgeBaseFrame_LoadTopIssues()
            assert(#QAHelpEvents == 1 and KnowledgeBaseFrameTopIssuesButton:IsEnabled() ~= 1)
        )LUA")))) return false;

    WowLuaHelp::DispatchKnowledgeBaseEvents(Lua.GetState());
    WowLuaHelp::DispatchKnowledgeBaseEvents(Lua.GetState());
    if (!TestTrue(TEXT("Retry gets exactly one notification and other request types complete independently"),
        Lua.ExecuteString(TEXT(R"LUA(
            assert(#QAHelpEvents == 2 and QAHelpEvents[2] == QAHelpEvents[1])
            assert(KnowledgeBaseFrameTopIssuesButton:IsEnabled() == 1)
            KBQuery_BeginLoading("support", 0, 0, 20, 1)
            KBArticle_BeginLoading(1, 0)
            assert(#QAHelpEvents == 2)
        )LUA")))) return false;

    WowLuaHelp::DispatchKnowledgeBaseEvents(Lua.GetState());
    if (!Lua.ExecuteString(TEXT(R"LUA(
        assert(#QAHelpEvents == 4 and QAHelpEvents[3] == "KNOWLEDGE_BASE_QUERY_LOAD_FAILURE"
            and QAHelpEvents[4] == "KNOWLEDGE_BASE_ARTICLE_LOAD_FAILURE")
        StaticPopupDialogs = {}
        StaticPopup_Show = function(which) QAHelpPopup = which end
        HideUIPanel = function() QAHelpHidden = true end
    )LUA"))) return false;

    WowLuaHelp::InstallLagReportGuard(Lua);
    return TestTrue(TEXT("Unavailable lag reports do not send or show success; an available implementation keeps the stock route"),
        Lua.ExecuteString(TEXT(R"LUA(
            HelpReportLag("Loot")
            assert(QAHelpPopup == "IDLEWOW_LAG_REPORT_UNAVAILABLE" and not QAHelpHidden)
            assert(StaticPopupDialogs[QAHelpPopup].text == ERR_SYSTEM_DISABLED)
            STATIC_CONSTANTS = { Loot = 1 }
            GMReportLag = function(kind) QAHelpReport = kind end
            HelpReportLag("Loot")
            assert(QAHelpPopup == "LAG_SUCCESS" and QAHelpHidden and QAHelpReport == 1)
        )LUA")));
}
#endif
