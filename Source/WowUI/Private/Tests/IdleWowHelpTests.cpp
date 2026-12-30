#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
#include "../LuaApi/LuaApiRegistry.h"
#include "../LuaApi/LuaHelpApi.h"
#include "Components/CanvasPanel.h"
#include "Components/CapsuleComponent.h"
#include "Coord/WowCoordinate.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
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
    return TestTrue(TEXT("Unavailable lag reports keep Help open and show the localized message"),
        Lua.ExecuteString(TEXT(R"LUA(
            HelpReportLag("Loot")
            assert(QAHelpPopup == "IDLEWOW_LAG_REPORT_UNAVAILABLE" and not QAHelpHidden)
            assert(StaticPopupDialogs[QAHelpPopup].text == ERR_SYSTEM_DISABLED)
        )LUA")));
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowHelpLagReportTest, "WowUnreal.Hud.HelpLagReport",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowHelpLagReportTest::RunTest(const FString&)
{
    FString DataPath;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open 12340 UI data"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath) && Mpq.Initialize(DataPath))) return false;

    const TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    const auto Socket = MakeShared<FWowWorldSocket, ESPMode::ThreadSafe>();
    Connection->State = EWowSessionState::WorldInGame;
    Connection->WorldSocket = Socket;
    Socket->bRunning.Store(true);
    ON_SCOPE_EXIT { Socket->bRunning.Store(false); };

    auto& Handler = Connection->PacketHandler;
    auto& Entities = Handler.EntityManager;
    constexpr uint64 PlayerGuid = 1;
    Entities.LocalPlayerGuid = PlayerGuid;
    auto& Player = Entities.PromoteToTyped(PlayerGuid, WowTypeMask::PLAYER | WowTypeMask::UNIT);
    Player.SetField(UnitField::HEALTH, 100);

    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Initialize the production Lua bindings"), Lua.Initialize())) return false;
    FWowLuaContext Context;
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Entities;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); Lua.Shutdown(); };

    for (const TCHAR* File : {TEXT("Interface\\FrameXML\\GlobalStrings.lua"), TEXT("Interface\\FrameXML\\Constants.lua"),
        TEXT("Interface\\FrameXML\\HelpFrame.lua")})
    {
        TArray<uint8> Bytes;
        if (!TestTrue(File, Mpq.ReadFile(File, Bytes) && Lua.ExecuteBuffer(Bytes, File))) return false;
    }

    if (!Lua.ExecuteString(TEXT(R"LUA(
        HelpFrame = {}
        StaticPopupDialogs = {}
        function QAResetLagUi()
            QALagPopups = {}
            QALagHideCount = 0
        end
        function StaticPopup_Show(which)
            QALagPopups[#QALagPopups + 1] = which
        end
        function HideUIPanel(frame)
            assert(frame == HelpFrame)
            QALagHideCount = QALagHideCount + 1
        end
        function QAAssertLagUnavailable(kind)
            QAResetLagUi()
            HelpReportLag(kind)
            assert(#QALagPopups == 1 and QALagPopups[1] == "IDLEWOW_LAG_REPORT_UNAVAILABLE")
            assert(StaticPopupDialogs[QALagPopups[1]].text == ERR_SYSTEM_DISABLED)
            assert(QALagHideCount == 0)
        end
        local constants = { retained = 23 }
        assert(select("#", RegisterStaticConstants(constants)) == 0)
        assert(constants.retained == 23 and constants.STATIC_CONSTANTS == 0)
        assert(constants.Loot == 1 and constants.AuctionHouse == 2 and constants.Mail == 3)
        assert(constants.Chat == 4 and constants.Movement == 5 and constants.Spell == 6)
    )LUA"))) return false;
    WowLuaHelp::InstallLagReportGuard(Lua);

    const auto CheckPacket = [&](uint32 ExpectedKind, uint32 ExpectedMap, const FVector& ExpectedPosition)
    {
        constexpr uint32 ReportLagOpcode = 0x0502;
        FWowWorldSocket::FQueuedPacket Wire;
        if (!TestTrue(TEXT("Exactly one complete CMSG_GMREPORT_LAG is queued"),
            Socket->SendQueue.Dequeue(Wire) && Wire.Opcode == ReportLagOpcode &&
            Wire.Frame.Num() == 26 && Socket->SendQueue.IsEmpty())) return;

        TestTrue(TEXT("Client wire size is a big-endian 24"), Wire.Frame[0] == 0 && Wire.Frame[1] == 24);
        FPacketReader Reader(Wire.Frame.GetData() + 2, 24);
        TestEqual(TEXT("Little-endian wire opcode"), Reader.ReadU32(), ReportLagOpcode);
        TestEqual(TEXT("Zero-based lag type"), Reader.ReadU32(), ExpectedKind);
        TestEqual(TEXT("Map at the time of this report"), Reader.ReadU32(), ExpectedMap);
        // The live actor round-trips through float ADT coordinates.
        // At this location one horizontal step near 14,814 yards is 2^-10.
        const float MapTolerance = Context.ResolveActor ? 1.f / 1024.f : 0.f;
        TestEqual(TEXT("World X in yards"), Reader.ReadFloat(), static_cast<float>(ExpectedPosition.X), MapTolerance);
        TestEqual(TEXT("World Y in yards"), Reader.ReadFloat(), static_cast<float>(ExpectedPosition.Y), MapTolerance);
        TestEqual(TEXT("World Z at the player's feet"), Reader.ReadFloat(), static_cast<float>(ExpectedPosition.Z));
        TestEqual(TEXT("No trailing packet fields"), Reader.Remaining(), 0);
    };

    const auto CheckHelpReport = [&](const TCHAR* Category, uint32 WireKind, uint32 Map, const FVector& Position)
    {
        if (TestTrue(Category, Lua.ExecuteString(*FString::Printf(TEXT(R"LUA(
            QAResetLagUi()
            HelpReportLag("%s")
            assert(#QALagPopups == 1 and QALagPopups[1] == "LAG_SUCCESS" and QALagHideCount == 1)
        )LUA"), Category))))
        {
            CheckPacket(WireKind, Map, Position);
        }
    };

    const FVector Goldshire(-9463.28, 64.49, 56.50);
    Handler.CurrentMapId = 0;
    Player.Movement.Position = Goldshire;
    CheckHelpReport(TEXT("Loot"), 0, 0, Goldshire);
    CheckHelpReport(TEXT("AuctionHouse"), 1, 0, Goldshire);
    CheckHelpReport(TEXT("Mail"), 2, 0, Goldshire);

    auto* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Create an in-memory world for the local character"), World)) return false;
    ON_SCOPE_EXIT { World->DestroyWorld(false); };
    auto* Pawn = World->SpawnActor<ACharacter>();
    if (!TestNotNull(TEXT("Spawn a local character"), Pawn)) return false;
    const FVector Darnassus(10011.41, 2252.81, 1329.65);
    const FVector CapsuleCenter = FWowCoordinate::WowToUE(Darnassus) +
        FVector(0, 0, Pawn->GetCapsuleComponent()->GetScaledCapsuleHalfHeight());
    if (!TestTrue(TEXT("Move the local character while its network pose is still stale"),
        Pawn->SetActorLocation(CapsuleCenter))) return false;
    Context.ResolveActor = [Pawn](uint64 Guid) -> AActor* { return Guid == PlayerGuid ? Pawn : nullptr; };
    Handler.CurrentMapId = 1;
    CheckHelpReport(TEXT("Chat"), 3, 1, Darnassus);
    CheckHelpReport(TEXT("Movement"), 4, 1, Darnassus);
    CheckHelpReport(TEXT("Spell"), 5, 1, Darnassus);

    if (TestTrue(TEXT("The stock API sends one report and returns zero results without opening a popup"),
        Lua.ExecuteString(TEXT(R"LUA(
            QAResetLagUi()
            assert(select("#", GMReportLag(1)) == 0)
            assert(#QALagPopups == 0 and QALagHideCount == 0)
        )LUA"))))
    {
        CheckPacket(0, 1, Darnassus);
    }

    TestTrue(TEXT("Invalid categories fail before queueing or changing Help"),
        Lua.ExecuteString(TEXT(R"LUA(
            assert(not pcall(GMReportLag))
            for _, value in ipairs({0, 7, 2.5, 0/0, math.huge, "Loot", true}) do
                assert(not pcall(GMReportLag, value))
            end
            QAAssertLagUnavailable("NotALagCategory")
        )LUA")) && Socket->SendQueue.IsEmpty());

    const auto CheckUnavailable = [&](const TCHAR* Condition)
    {
        TestTrue(Condition, Lua.ExecuteString(TEXT(R"LUA(
            QAAssertLagUnavailable("Loot")
            QAResetLagUi()
            assert(select("#", GMReportLag(1)) == 0)
            assert(#QALagPopups == 0 and QALagHideCount == 0)
        )LUA")) && Socket->SendQueue.IsEmpty());
    };

    Entities.LocalPlayerGuid = 2;
    CheckUnavailable(TEXT("A missing local player does not enqueue a report or show success"));
    Entities.LocalPlayerGuid = PlayerGuid;
    Connection->State = EWowSessionState::WorldHaveCharList;
    CheckUnavailable(TEXT("Leaving the world disables reporting even with the cached player and socket"));
    Connection->State = EWowSessionState::WorldInGame;
    Socket->bRunning.Store(false);
    CheckUnavailable(TEXT("A stopped socket does not enqueue a report or show success"));
    Socket->bRunning.Store(true);
    Connection->WorldSocket.Reset();
    CheckUnavailable(TEXT("A missing socket does not enqueue a report or show success"));
    return true;
}
#endif
