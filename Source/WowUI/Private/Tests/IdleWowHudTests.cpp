#include "Misc/AutomationTest.h"
#include "WowFrameManager.h"
#include "WowTooltipTestFonts.h"
#include "WowFontManager.h"
#include "WowFrameXmlParser.h"
#include "WowEventSystem.h"
#include "WowLuaVM.h"
#include "WowRenderSettings.h"
#include "../LuaApi/LuaApiRegistry.h"
#include "WowEntityManager.h"
#include "WowVisibleEquipment.h"
#include "WowConnectionManager.h"
#include "WowOpcodes.h"
#include "WowMacros.h"
#include "WowKeyBindings.h"
#include "WowCombatLogUi.h"
#include "WowMultiLineEditBox.h"
#include "WowBackdropWidget.h"
#include "WowTextBlock.h"
#include "WowSavedVariables.h"
#include "WowAddonLoader.h"
#include "../WowUiCursorRenderer.h"
#include "../WowUiModelRenderer.h"
#include "../WowUiDressUpPreview.h"
#include "../WowModifiedClicks.h"
#include "../WowChatEditMarshaller.h"
#include "../WowEditColorMarshaller.h"
#include "../WowEditOffsets.h"
#include "Internationalization/Regex.h"
#include "ReferenceSkeleton.h"
#include "EngineUtils.h"
#include "Components/SkeletalMeshComponent.h"
#include "../WowMapUi.h"
#include "../WowMinimapUi.h"
#include "Formats/DbcParser.h"
#include "Misc/Paths.h"
#include "Misc/FileHelper.h"
#include "Misc/ScopeExit.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformTime.h"
#include "Components/BoxComponent.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/Image.h"
#include "Components/EditableTextBox.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Components/ProgressBar.h"
#include "Components/Slider.h"
#include "Components/TextBlock.h"
#include "Mpq/MpqManager.h"
#include "Formats/Dbc/DbcStore.h"
#include "WowAssetCache.h"
#include "UObject/StrongObjectPtr.h"
#include "Coord/WowCoordinate.h"
#include "Engine/World.h"
#include "Engine/Engine.h"
#include "Engine/Texture2D.h"
#include "GameFramework/GameUserSettings.h"
#include "HAL/IConsoleManager.h"
#include "Fonts/CompositeFont.h"
#include "Styling/CoreStyle.h"
#include "Layout/Children.h"
#include "Widgets/Text/STextBlock.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
extern "C" {
#include "lua.h"
#include "lauxlib.h"
}
namespace
{
struct FHudFixture
{
    FWowLuaVM Lua;
    FWowFrameManager Frames;
    FWowEventSystem Events;
    FWowLuaContext Context;
    TStrongObjectPtr<UCanvasPanel> Canvas{NewObject<UCanvasPanel>()};
    FHudFixture()
    {
        Lua.Initialize();
        Context.FrameManager = &Frames; Context.EventSystem = &Events;
        WowLuaApi::SetContext(Lua.GetState(), &Context);
        Events.SetLuaVM(&Lua); Events.SetFrameManager(&Frames);
        Frames.SetEventSystem(&Events); Frames.Initialize(Canvas.Get());
        Events.CreateFrameObject(Frames.FindFrame(TEXT("UIParent")), TEXT("UIParent"));
    }
    ~FHudFixture() { WowLuaApi::ClearContext(Lua.GetState()); Lua.Shutdown(); }
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudButtonCaptionAnchors, "WowUnreal.Hud.ButtonCaptionAnchors",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FHudButtonCaptionAnchors::RunTest(const FString&)
{
    FString DataPath;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Mount build 12340 FrameXML"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath) && Mpq.Initialize(DataPath))) return false;

    FWowFontManager Fonts;
    FWowAssetCache Assets;
    FHudFixture F;
    F.Frames.SetMpqManager(&Mpq);
    F.Frames.SetAssetCache(&Assets);
    if (!WowTooltipTest::LoadFonts(*this, F.Lua, Mpq, F.Frames, Fonts)) return false;

    const auto ReadScript = [&Mpq](const TCHAR* Name) -> FString
    {
        TArray<uint8> Bytes;
        if (!Mpq.ReadFile(FString(TEXT("Interface\\FrameXML\\")) + Name, Bytes)) return {};
        Bytes.Add(0);
        return UTF8_TO_TCHAR(reinterpret_cast<const char*>(Bytes.GetData()));
    };
    const FString UIMenuScript = ReadScript(TEXT("UIMenu.lua"));
    const FString ChatScript = ReadScript(TEXT("ChatFrame.lua"));
    const int32 ChatMenuStart = ChatScript.Find(TEXT("function ChatMenu_OnLoad("));
    const int32 ChatMenuEnd = ChatScript.Find(TEXT("function ChatMenu_OnShow("));
    if (!TestTrue(TEXT("Read stock menu and chat list setup"),
        !UIMenuScript.IsEmpty() && ChatMenuStart >= 0 && ChatMenuEnd > ChatMenuStart &&
        F.Lua.ExecuteString(UIMenuScript, TEXT("=StockUIMenu")) &&
        F.Lua.ExecuteString(ChatScript.Mid(ChatMenuStart, ChatMenuEnd - ChatMenuStart), TEXT("=StockChatMenu_OnLoad")))) return false;

    TArray<uint8> MenuXml;
    if (!TestTrue(TEXT("Read the stock UIMenu XML"), Mpq.ReadFile(TEXT("Interface\\FrameXML\\UIMenu.xml"), MenuXml))) return false;
    int32 Templates = 0;
    for (const auto& Definition : FWowFrameXmlParser::ParseXml(MenuXml, TEXT("StockUIMenu.xml")))
    {
        if (Definition.Type == FWowXmlDirective::EType::Frame && Definition.FrameDef.bVirtual)
        {
            F.Frames.CreateFrame(Definition.FrameDef);
            ++Templates;
        }
    }
    if (!TestTrue(TEXT("Load the two stock menu templates"), Templates >= 2)) return false;

    if (!TestTrue(TEXT("Populate and autosize the menu through its unmodified scripts"), F.Lua.ExecuteString(TEXT(R"lua(
        SAY_MESSAGE, PARTY_MESSAGE, RAID_MESSAGE = 'Say', 'Party Chat', 'Raid'
        BATTLEGROUND_MESSAGE, GUILD_MESSAGE, YELL_MESSAGE = 'Battleground', 'Guild Chat', 'Yell'
        WHISPER_MESSAGE, EMOTE_MESSAGE, REPLY_MESSAGE = 'Whisper', 'Emote', 'Reply'
        LANGUAGE, VOICEMACRO_LABEL, MACRO = 'Language', 'Voice Emote', 'Macro'
        SLASH_SAY1, SLASH_PARTY1, SLASH_RAID1 = '/s', '/p', '/raid'
        SLASH_BATTLEGROUND1, SLASH_GUILD1, SLASH_YELL1 = '/bg', '/g', '/y'
        SLASH_WHISPER1, SLASH_EMOTE1, SLASH_REPLY1, SLASH_MACRO1 = '/w', '/e', '/r', '/macro'
        TOOLTIP_DEFAULT_COLOR, TOOLTIP_DEFAULT_BACKGROUND_COLOR = {r=1,g=1,b=1}, {r=0,g=0,b=0}
        local menu=CreateFrame('Frame','QaCaptionMenu',UIParent,'UIMenuTemplate')
        menu:SetPoint('TOPLEFT',UIParent,'TOPLEFT',70,-80)
        ChatMenu_OnLoad(menu); menu:Show()
        assert(menu.numButtons==12 and QaCaptionMenuButton4:GetText()=='Battleground')
        assert(QaCaptionMenuButton12:GetText()=='Macro')
        assert(QaCaptionMenuButton4ShortcutText:GetText()=='/bg' and QaCaptionMenuButton12ShortcutText:GetText()=='/macro')
        assert(QaCaptionMenuButton4Text:GetJustifyH()=='LEFT' and QaCaptionMenuButton12Text:GetJustifyH()=='LEFT')
        assert(QaCaptionMenuButton4:GetTextWidth()>QaCaptionMenuButton12:GetTextWidth())
    )lua")))) return false;

    F.Frames.RefreshLayout();
    const auto CheckRow = [&](const TCHAR* RowName)
    {
        const FString Name(RowName);
        const auto Button = F.Frames.GetLayoutRect(F.Frames.FindFrame(Name));
        const auto Caption = F.Frames.GetRegionRect(Name + TEXT("Text"));
        const auto Shortcut = F.Frames.GetRegionRect(Name + TEXT("ShortcutText"));
        TestTrue(FString::Printf(TEXT("%s has separate, aligned caption and shortcut columns"), RowName),
            Caption.Z > 1 && Shortcut.Z > 1 && FMath::IsNearlyEqual(Caption.X, Button.X, .1) &&
            FMath::IsNearlyEqual(Shortcut.X + Shortcut.Z, Button.X + Button.Z, .1) &&
            Shortcut.X - (Caption.X + Caption.Z) >= 10);
    };
    CheckRow(TEXT("QaCaptionMenuButton4"));
    CheckRow(TEXT("QaCaptionMenuButton12"));

    const FString Xml = TEXT(R"xml(<Ui>
        <Button name="QaCaptionCenter" parent="UIParent" text="Centered"><Size x="140" y="20"/></Button>
        <Button name="QaCaptionRight" parent="UIParent" text="Right"><Size x="140" y="20"/>
            <NormalFont style="GameFontNormalRight"/><HighlightFont style="GameFontHighlightLeft"/>
        </Button>
        <Button name="QaCaptionUnanchored" parent="UIParent" text="Explicit region"><Size x="140" y="20"/>
            <ButtonText name="$parentText"/><NormalFont style="GameFontNormalLeft"/>
        </Button>
        <Button name="QaCaptionExplicit" parent="UIParent" text="Inlaid"><Size x="140" y="20"/>
            <NormalFont style="GameFontNormalLeft"/>
            <ButtonText name="$parentText"><Anchors><Anchor point="RIGHT" x="-7" y="0"/></Anchors></ButtonText>
        </Button>
    </Ui>)xml");
    const FTCHARToUTF8 XmlUtf8(*Xml);
    TArray<uint8> Definitions;
    Definitions.Append(reinterpret_cast<const uint8*>(XmlUtf8.Get()), XmlUtf8.Length());
    int32 Buttons = 0;
    for (const auto& Entry : FWowFrameXmlParser::ParseXml(Definitions, TEXT("CaptionAnchorControls.xml")))
    {
        if (Entry.Type != FWowXmlDirective::EType::Frame) continue;
        F.Frames.CreateFrame(Entry.FrameDef);
        ++Buttons;
    }
    if (!TestTrue(TEXT("Create centered, right-aligned and XML-authored button labels"), Buttons == 4)) return false;
    const auto RightOffset = [&](const TCHAR* ButtonName)
    {
        const auto Button = F.Frames.GetLayoutRect(F.Frames.FindFrame(ButtonName));
        const auto Caption = F.Frames.GetRegionRect(FString(ButtonName) + TEXT("Text"));
        return Button.X + Button.Z - Caption.X - Caption.Z;
    };
    const auto CheckCenter = [&]()
    {
        const auto Button = F.Frames.GetLayoutRect(F.Frames.FindFrame(TEXT("QaCaptionCenter")));
        const auto Caption = F.Frames.GetRegionRect(TEXT("QaCaptionCenterText"));
        return Caption.Z > 1 && FMath::IsNearlyEqual(Button.X + Button.Z * .5, Caption.X + Caption.Z * .5, .1);
    };
    TestTrue(TEXT("Default button text remains centered"), CheckCenter());
    TestTrue(TEXT("An implicit right caption follows resizing"),
        F.Lua.ExecuteString(TEXT("QaCaptionRight:SetWidth(200); assert(QaCaptionRightText:GetJustifyH()=='RIGHT')")) &&
        FMath::IsNearlyZero(RightOffset(TEXT("QaCaptionRight")), .1));
    TestTrue(TEXT("Changing the visual state does not move the default caption anchor"),
        F.Lua.ExecuteString(TEXT("QaCaptionRight:LockHighlight(); assert(QaCaptionRightText:GetJustifyH()=='LEFT')")) &&
        FMath::IsNearlyZero(RightOffset(TEXT("QaCaptionRight")), .1));
    const auto Button = F.Frames.GetLayoutRect(F.Frames.FindFrame(TEXT("QaCaptionUnanchored")));
    const auto Caption = F.Frames.GetRegionRect(TEXT("QaCaptionUnanchoredText"));
    TestTrue(TEXT("An XML caption without points follows its normal font"), Caption.Z > 1 && FMath::IsNearlyEqual(Caption.X, Button.X, .1));
    TestTrue(TEXT("An authored XML caption keeps its right anchor and inset"),
        FMath::IsNearlyEqual(RightOffset(TEXT("QaCaptionExplicit")), 7., .1));
    TestTrue(TEXT("A subsequent Lua anchor is preserved across state changes and resize"),
        F.Lua.ExecuteString(TEXT("QaCaptionRightText:ClearAllPoints(); QaCaptionRightText:SetPoint('RIGHT',QaCaptionRight,'RIGHT',-13,0); QaCaptionRight:UnlockHighlight(); QaCaptionRight:SetWidth(175)")) &&
        FMath::IsNearlyEqual(RightOffset(TEXT("QaCaptionRight")), 13., .1));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudMacroClick, "WowUnreal.Hud.MacroClick",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FHudMacroClick::RunTest(const FString&)
{
    FString DataPath;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open local build-12340 client archives"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath) && Mpq.Initialize(DataPath)))
    {
        return false;
    }

    TArray<uint8> Bytes;
    if (!TestTrue(TEXT("Read original ChatFrame"), Mpq.ReadFile(TEXT("Interface\\FrameXML\\ChatFrame.lua"), Bytes)))
    {
        return false;
    }
    Bytes.Add(0);
    const FString Source = UTF8_TO_TCHAR(reinterpret_cast<const char*>(Bytes.GetData()));
    const int32 Begin = Source.Find(TEXT("SecureCmdList[\"CLICK\"] = function(msg)"));
    const int32 End = Source.Find(TEXT("-- Pre-populate the secure command hash table"));
    if (!TestTrue(TEXT("Locate original secure /click handler"), Begin >= 0 && End > Begin))
    {
        return false;
    }

    FHudFixture F;
    const FString Handler = TEXT("local SecureCmdList={}\nlocal strmatch=string.match\n")
        + Source.Mid(Begin, End - Begin) + TEXT(R"LUA(
        local listener=CreateFrame('Frame',nil,UIParent)
        listener:RegisterEvent('EXECUTE_CHAT_LINE')
        listener:SetScript('OnEvent',function(_,_,line)
            local args=line:match('^/click%s+(.+)$')
            if args then SecureCmdList.CLICK(args) end
        end)
    )LUA");
    if (!TestTrue(TEXT("Connect actual macro runtime to the stock handler"), F.Lua.ExecuteString(Handler)))
    {
        return false;
    }

    TestTrue(TEXT("Registered objects, button phases, and refusal paths"), F.Lua.ExecuteString(TEXT(R"LUA(
        local button=CreateFrame('Button','QaNamedClickButton',UIParent)
        local panel=CreateFrame('Frame','QaNamedClickPanel',UIParent)
        local check=CreateFrame('CheckButton','QaNamedClickCheck',UIParent)
        local clicks={}
        button:SetScript('OnClick',function(_,mouse,down)
            clicks[#clicks+1]=mouse..':'..tostring(down)
        end)
        panel:SetScript('OnClick',function() clicks[#clicks+1]='frame' end)
        check:SetScript('OnClick',function() clicks[#clicks+1]='check' end)
        assert(GetClickFrame('QaNamedClickButton')==button and GetClickFrame('QaNamedClickPanel')==panel)
        assert(GetClickFrame('QaNamedClickCheck')==check and not pcall(GetClickFrame,{}))
        assert(coroutine.wrap(function() return GetClickFrame('QaNamedClickButton') end)()==button)

        QaClickAlias=button
        QaClickImposter={Click=function() clicks[#clicks+1]='imposter' end,
            IsObjectType=function() return true end}
        assert(GetClickFrame('QaClickAlias')==nil and GetClickFrame('QaClickImposter')==nil)
        assert(GetClickFrame('qanamedclickbutton')==nil and GetClickFrame('QaMissingButton')==nil)
        local lower=CreateFrame('Button','qanamedclickbutton',UIParent)
        assert(GetClickFrame('qanamedclickbutton')==lower and GetClickFrame('QaNamedClickButton')==button)
        QaClickImposter.__handle=button.__handle
        QaNamedClickButton=QaClickImposter
        assert(GetClickFrame('QaNamedClickButton')==nil)
        QaNamedClickButton=button

        RunMacroText('/click QaNamedClickButton')
        RunMacroText('/click QaNamedClickButton RightButton')
        RunMacroText('/click QaNamedClickButton MiddleButton 1')
        RunMacroText('/click QaNamedClickButton LeftButton false')
        RunMacroText('/click QaNamedClickButton RightButton 0')
        RunMacroText('/click QaNamedClickCheck')
        RunMacroText('/click [combat] QaNamedClickButton')
        RunMacroText('/click QaNamedClickPanel\n/click QaClickAlias\n/click QaClickImposter\n/click QaMissingButton')
        button:Disable()
        RunMacroText('/click QaNamedClickButton')
        button:Enable()
        button:Click('Button4',true)
        assert(table.concat(clicks,',')=='LeftButton:false,RightButton:false,MiddleButton:true,LeftButton:false,RightButton:false,check,Button4:true')
    )LUA"), TEXT("=MacroClick.LookupAndPhase")));

    TestTrue(TEXT("A cyclic button delegate is skipped and normal clicks resume"), F.Lua.ExecuteString(TEXT(R"LUA(
        local a=CreateFrame('Button','QaClickCycleA',UIParent)
        local b=CreateFrame('Button','QaClickCycleB',UIParent)
        local trace={}
        a:SetScript('PreClick',function() trace[#trace+1]='pre-a' end)
        a:SetScript('OnClick',function()
            trace[#trace+1]='a'
            RunMacroText('/click QaClickCycleB')
        end)
        a:SetScript('PostClick',function() trace[#trace+1]='post-a' end)
        b:SetScript('OnClick',function()
            trace[#trace+1]='b'
            RunMacroText('/click QaClickCycleA')
        end)
        RunMacroText('/click QaClickCycleA\n/click QaClickCycleA')
        assert(table.concat(trace,',')=='pre-a,a,b,post-a,pre-a,a,b,post-a')
    )LUA"), TEXT("=MacroClick.Cycle")));

    return TestTrue(TEXT("Distinct buttons still obey the macro stack limit"), F.Lua.ExecuteString(TEXT(R"LUA(
        local count,refused=0,0
        for index=1,10 do
            local nextName='QaClickChain'..(index+1)
            local button=CreateFrame('Button','QaClickChain'..index,UIParent)
            button:SetScript('OnClick',function()
                count=count+1
                local ok,message=pcall(RunMacroText,'/click '..nextName)
                if not ok and tostring(message):find('Macro recursion limit exceeded',1,true) then
                    refused=refused+1
                end
            end)
        end
        RunMacroText('/click QaClickChain1')
        assert(count==8 and refused==1)
        RunMacroText('/click QaClickChain10')
        assert(count==9 and refused==1)
    )LUA"), TEXT("=MacroClick.Depth")));
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudTooltipOwnerGeometry, "WowUnreal.Hud.TooltipOwnerGeometry",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FHudTooltipOwnerGeometry::RunTest(const FString&)
{
    FHudFixture F;
    if (!F.Lua.ExecuteString(TEXT(R"LUA(
        DayCell = CreateFrame("Button", "DayCell", UIParent)
        DayCell:SetSize(90, 75)
        DayCell:SetPoint("TOPLEFT", UIParent, "TOPLEFT", 375, -245)
        DayTip = CreateFrame("GameTooltip", "DayTip", UIParent)
    )LUA"))) return false;
    F.Frames.RefreshLayout();
    const auto Cell = F.Frames.GetLayoutRect(F.Frames.FindFrame(TEXT("DayCell")));
    const auto Tip = F.Frames.FindFrame(TEXT("DayTip"));
    const auto Measure = [&](const TCHAR* Code) {
        TestTrue(TEXT("Update the tip"), F.Lua.ExecuteString(Code));
        F.Frames.RefreshLayout();
        return F.Frames.GetLayoutRect(Tip);
    };
    const auto First = Measure(TEXT("DayTip:SetOwner(DayCell,'ANCHOR_RIGHT'); DayTip:AddLine('Friday'); DayTip:Show()"));
    const auto Second = Measure(TEXT("DayTip:AddDoubleLine('Event description','12 AM'); DayTip:Show()"));
    TestTrue(TEXT("Growing a right tooltip keeps its lower left above the day cell"), Second.W > First.W &&
        FMath::IsNearlyEqual(First.Y + First.W, Cell.Y, 0.1) &&
        FMath::IsNearlyEqual(Second.X, Cell.X + Cell.Z, 0.1) && FMath::IsNearlyEqual(Second.Y + Second.W, Cell.Y, 0.1));
    const auto Left = Measure(TEXT("DayTip:SetAnchorType('ANCHOR_LEFT',3,5)"));
    TestTrue(TEXT("Left placement offsets its bottom right from the owner's top left"),
        FMath::IsNearlyEqual(Left.X + Left.Z, Cell.X + 3, 0.1) && FMath::IsNearlyEqual(Left.Y + Left.W, Cell.Y - 5, 0.1));
    const auto Below = Measure(TEXT("DayTip:SetAnchorType('ANCHOR_BOTTOM')"));
    TestTrue(TEXT("A bottom tooltip is centered below its owner"),
        FMath::IsNearlyEqual(Below.X + Below.Z * 0.5, Cell.X + Cell.Z * 0.5, 0.1) &&
        FMath::IsNearlyEqual(Below.Y, Cell.Y + Cell.W, 0.1));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudQueuedWorldConfirmations, "WowUnreal.Hud.QueuedWorldConfirmations",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FHudQueuedWorldConfirmations::RunTest(const FString&)
{
    TStrongObjectPtr<UWowConnectionManager> Connection{NewObject<UWowConnectionManager>()};
    FHudFixture F;
    F.Context.ConnectionManager = Connection.Get();
    auto& Handler = Connection->PacketHandler;
    Handler.PlayerNameCache.Add(42, TEXT("Groupmate"));

    // Model the FrameXML popup slots and its fallback OnCancel() when no slot exists.
    if (!TestTrue(TEXT("Install a full popup stack and listen for the standard events"), F.Lua.ExecuteString(TEXT(R"LUA(
        function UnitIsDeadOrGhost() return false end
        function InCinematic() return false end
        STATICPOPUP_NUMDIALOGS = 4
        StaticPopupDialogs = {QUEST_ACCEPT = {}, QUEST_ACCEPT_LOG_FULL = {}, INSTANCE_LOCK = {}}
        RaidCancels, QuestEvents, RaidEvents = 0, 0, 0
        StaticPopupDialogs.INSTANCE_LOCK.OnCancel = function()
            RaidCancels = RaidCancels + 1
            RespondInstanceLock(false)
        end
        for i = 1, STATICPOPUP_NUMDIALOGS do
            _G['StaticPopup' .. i] = {shown = true, IsShown = function(self) return self.shown end}
        end
        function StaticPopup_FindVisible(which)
            for i = 1, STATICPOPUP_NUMDIALOGS do
                local frame = _G['StaticPopup' .. i]
                if frame:IsShown() and frame.which == which then return frame end
            end
        end
        function StaticPopup_Hide(which)
            local frame = StaticPopup_FindVisible(which)
            if frame then frame.shown = false end
        end
        local function show(which)
            local frame = StaticPopup_FindVisible(which)
            if frame then return frame end
            for i = 1, STATICPOPUP_NUMDIALOGS do
                frame = _G['StaticPopup' .. i]
                if not frame:IsShown() then
                    frame.shown, frame.which = true, which
                    return frame
                end
            end
            StaticPopupDialogs[which].OnCancel()
        end
        local observer = CreateFrame('Frame', nil, UIParent)
        observer:RegisterEvent('QUEST_ACCEPT_CONFIRM')
        observer:RegisterEvent('INSTANCE_LOCK_START')
        observer:SetScript('OnEvent', function(self, event, sharer, title)
            if event == 'QUEST_ACCEPT_CONFIRM' then
                assert(sharer == 'Groupmate')
                QuestEvents, QuestTitle = QuestEvents + 1, title
                show('QUEST_ACCEPT')
            elseif event == 'INSTANCE_LOCK_START' then
                RaidEvents = RaidEvents + 1
                show('INSTANCE_LOCK')
            end
        end)
    )LUA")))) return false;
    WowLuaApi::InstallQuestConfirmationDialog(F.Lua);
    const auto Tick = [&F] { WowLuaApi::UpdateWorldConfirmations(F.Lua.GetState()); };
    Handler.HandlePacket(WowOpcode::SMSG_QUEST_CONFIRM_ACCEPT, {1,0,0,0,'O','l','d',0,42,0,0,0,0,0,0,0});
    Handler.HandlePacket(WowOpcode::SMSG_INSTANCE_LOCK_WARNING_QUERY, {0x60,0xEA,0,0,1,0,0,0,0});
    Tick();
    TestTrue(TEXT("A busy stack neither announces nor discards either confirmation"),
        F.Lua.ExecuteString(TEXT("assert(QuestEvents == 0 and RaidEvents == 0 and RaidCancels == 0)")) &&
        Handler.QuestAcceptConfirmation.QuestId == 1 && Handler.InstanceLockWarning.Deadline > 0);
    TestTrue(TEXT("No-frame cancellations and an unseen quest do not consume pending state"),
        F.Lua.ExecuteString(TEXT("StaticPopupDialogs.QUEST_ACCEPT.OnCancel(); StaticPopupDialogs.INSTANCE_LOCK.OnCancel(); DeclineQuestConfirmation(); assert(RaidCancels == 0)")) &&
        Handler.QuestAcceptConfirmation.QuestId == 1);

    F.Lua.ExecuteString(TEXT("StaticPopup1.shown = false"));
    Tick();
    TestTrue(TEXT("The first free slot presents the existing quest once"), F.Lua.ExecuteString(TEXT(
        "assert(QuestEvents == 1 and QuestTitle == 'Old' and RaidEvents == 0 and StaticPopup_FindVisible('QUEST_ACCEPT'))")));
    F.Lua.ExecuteString(TEXT("StaticPopup2.shown = false"));
    Tick();
    Tick();
    TestTrue(TEXT("The next free slot presents the raid warning once"), F.Lua.ExecuteString(TEXT(
        "assert(QuestEvents == 1 and RaidEvents == 1 and RaidCancels == 0 and StaticPopup_FindVisible('INSTANCE_LOCK'))")));

    Handler.HandlePacket(WowOpcode::SMSG_QUEST_CONFIRM_ACCEPT, {2,0,0,0,'N','e','w',0,42,0,0,0,0,0,0,0});
    TestTrue(TEXT("A click on the preceding quest popup cannot cancel the replacement"),
        F.Lua.ExecuteString(TEXT("StaticPopupDialogs.QUEST_ACCEPT.OnCancel(assert(StaticPopup_FindVisible('QUEST_ACCEPT')), nil, 'clicked')")) &&
        Handler.QuestAcceptConfirmation.QuestId == 2);
    Tick();
    TestTrue(TEXT("The replacement is shown with its new title and its own cancel still works"),
        F.Lua.ExecuteString(TEXT("assert(QuestEvents == 2 and QuestTitle == 'New'); StaticPopupDialogs.QUEST_ACCEPT.OnCancel(assert(StaticPopup_FindVisible('QUEST_ACCEPT')), nil, 'clicked')")) &&
        Handler.QuestAcceptConfirmation.QuestId == 0);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudSecureFunctionHooks, "WowUnreal.Hud.SecureFunctionHooks",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FHudSecureFunctionHooks::RunTest(const FString&)
{
    FHudFixture F;
    return TestTrue(TEXT("Secure function hooks preserve calls and report hook errors"), F.Lua.ExecuteString(TEXT(R"LUA(
        local function pack(...) return {n=select('#', ...), ...} end
        local calls, notified = '', 0
        local hookError, originalError = {}, {}
        seterrorhandler(function(message)
            assert(message == hookError)
            notified = notified + 1
        end)
        function QASecureGlobal(...)
            local args = pack(...)
            assert(args.n == 4 and args[1] == 9 and args[2] == nil and args[3] == false and args[4] == nil)
            calls = calls .. 'original'
            return 7, nil, 42, nil
        end
        hooksecurefunc('QASecureGlobal', function(...)
            local args = pack(...)
            assert(args.n == 4 and args[1] == 9 and args[2] == nil and args[3] == false and args[4] == nil)
            assert(calls:sub(-8) == 'original')
            calls = calls .. '1'
            error(hookError, 0)
        end)
        local saved = QASecureGlobal
        hooksecurefunc('QASecureGlobal', function() calls = calls .. '2'; return 'ignored' end)
        local result = pack(QASecureGlobal(9, nil, false, nil))
        assert(result.n == 4 and result[1] == 7 and result[2] == nil and result[3] == 42 and result[4] == nil)
        assert(calls == 'original12' and notified == 1)
        saved(9, nil, false, nil)
        assert(calls == 'original12original1' and notified == 2)

        local tableTarget, methodCalls = nil, ''
        local base = {Method=function(self, ...)
            local args = pack(...)
            assert(self == tableTarget and args.n == 3 and args[1] == nil and args[2] == 5 and args[3] == nil)
            methodCalls = methodCalls .. 'original'
        end}
        tableTarget = setmetatable({}, {__index=base, __newindex=function() error('unexpected assignment') end})
        hooksecurefunc(tableTarget, 'Method', function(self, ...)
            local args = pack(...)
            assert(self == tableTarget and args.n == 3 and args[1] == nil and args[2] == 5 and args[3] == nil)
            methodCalls = methodCalls .. '1'
        end)
        assert(select('#', tableTarget:Method(nil, 5, nil)) == 0 and methodCalls == 'original1')
        assert(base.Method ~= tableTarget.Method and rawget(tableTarget, 'Method') == tableTarget.Method)

        function QAOriginalFailure() error(originalError, 0) end
        local failureHookCalled = false
        hooksecurefunc('QAOriginalFailure', function() failureHookCalled = true end)
        local ok, err = pcall(QAOriginalFailure)
        assert(not ok and err == originalError and not failureHookCalled and notified == 2)
        assert(not pcall(hooksecurefunc, 'QAMissingSecureFunction', function() end))
        assert(not pcall(hooksecurefunc, tableTarget, 'Method', false))
    )LUA")));
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudFrameHooks, "WowUnreal.Hud.FrameHooks",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FHudFrameHooks::RunTest(const FString&)
{
    FHudFixture F;
    if (!TestTrue(TEXT("Install hooks on the same frame"), F.Lua.ExecuteString(TEXT(R"LUA(
        HookTarget=CreateFrame('Frame','HookTarget',UIParent)
        HookCalls=''
        HookTarget:SetScript('OnEvent',function(self,event,...)
            assert(self==HookTarget and event=='QA_EVENT' and select('#',...)==3)
            HookCalls=HookCalls..'original'
            return 7,nil,42
        end)
        HookTarget:HookScript('OnEvent',function(self,event,a,b,c)
            assert(self==HookTarget and event=='QA_EVENT' and a==false and b==nil and c==123)
            HookCalls=HookCalls..'1'
        end)
        HookTarget:HookScript('OnEvent',function() HookCalls=HookCalls..'2' end)
        local a,b,c=HookTarget:GetScript('OnEvent')(HookTarget,'QA_EVENT',false,nil,123)
        assert(a==7 and b==nil and c==42 and HookCalls=='original12')
        local snapshot=HookTarget:GetScript('OnEvent')
        local seen=0
        local function count() seen=seen+1 end
        for i=1,240 do HookTarget:HookScript('OnEvent',count) end
        snapshot(HookTarget,'QA_EVENT',false,nil,123)
        assert(seen==0)
        HookTarget:GetScript('OnEvent')(HookTarget,'QA_EVENT',false,nil,123)
        assert(seen==240)
        assert(HookCalls=='original12original12original12')
    )LUA")))) return false;
    const int64 Handle = F.Frames.FindFrame(TEXT("HookTarget"));
    F.Events.SetFrameScript(Handle, TEXT("OnShow"), TEXT("HookCalls=HookCalls..'xml'"));
    TestTrue(TEXT("Attach to a compiled script"), F.Lua.ExecuteString(TEXT(
        "HookTarget:HookScript('OnShow',function(self) assert(self==HookTarget); HookCalls=HookCalls..'hook' end)")));
    TestTrue(TEXT("Dispatch through the frame registry"), F.Events.RunFrameScript(Handle, TEXT("OnShow")));
    TestTrue(TEXT("Clearing the script drops the chain and the next hook can stand alone"), F.Lua.ExecuteString(TEXT(R"LUA(
        assert(HookCalls=='original12original12original12xmlhook')
        HookTarget:SetScript('OnShow',nil)
        assert(HookTarget:GetScript('OnShow')==nil)
        HookTarget:HookScript('OnShow',function(self) HookCalls='new' end)
        HookTarget:GetScript('OnShow')(HookTarget)
        assert(HookCalls=='new')
    )LUA")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudWorldUiFeedback, "WowUnreal.Hud.WorldUiFeedback",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FHudWorldUiFeedback::RunTest(const FString&)
{
    FHudFixture F;
    const TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& Packets = Connection->PacketHandler;
    F.Context.ConnectionManager = Connection.Get();
    F.Context.EntityManager = &Packets.EntityManager;
    const TArray<uint8> Opponent{0x2A, 0, 0, 0, 0, 0, 0, 0};
    const TArray<uint8> Pet{0x90, 0, 0, 0, 0, 0, 0, 0xF1};
    TestTrue(TEXT("Set up the original localized resources and normal event subscriptions"), F.Lua.ExecuteString(TEXT(R"LUA(
        ERR_BG_PLAYER_JOINED_SS='|Hplayer:%1$s|h[%2$s]|h has joined the battle'
        ERR_BG_PLAYER_LEFT_S='%s has left the battle'
        SeenChat, ArenaChanges={},{}
        local watch=CreateFrame('Frame')
        watch:RegisterEvent('CHAT_MSG_SYSTEM')
        watch:RegisterEvent('ARENA_OPPONENT_UPDATE')
        watch:SetScript('OnEvent',function(_,event,value,status)
            if event=='CHAT_MSG_SYSTEM' then SeenChat[#SeenChat+1]=value
            else ArenaChanges[#ArenaChanges+1]=value..':'..status end
        end)
    )LUA")));
    Packets.HandlePacket(WowOpcode::SMSG_BATTLEGROUND_PLAYER_JOINED, Opponent);
    Packets.HandlePacket(WowOpcode::SMSG_BATTLEGROUND_PLAYER_LEFT, Opponent);
    WowLuaApi::UpdatePvpState(F.Lua.GetState());
    TestTrue(TEXT("A previously unknown participant produces no placeholder message"), F.Lua.ExecuteString(TEXT("assert(#SeenChat==0)")));
    Packets.PlayerNameCache.Add(42, TEXT("Fellow"));
    Packets.PlayerIdentities.Add(42, {1, 0, 1, TEXT("OtherRealm")});
    WowLuaApi::UpdatePvpState(F.Lua.GetState());
    WowLuaApi::UpdatePvpState(F.Lua.GetState());
    TestTrue(TEXT("Both names render exactly once, with a clickable join notice"), F.Lua.ExecuteString(TEXT(
        "assert(#SeenChat==2 and SeenChat[1]=='|Hplayer:Fellow-OtherRealm|h[Fellow-OtherRealm]|h has joined the battle' "
        "and SeenChat[2]=='Fellow-OtherRealm has left the battle')")));

    constexpr uint32 UnitType = WowTypeMask::OBJECT | WowTypeMask::UNIT;
    auto& Enemy = Packets.EntityManager.PromoteToTyped(42, UnitType | WowTypeMask::PLAYER);
    constexpr uint64 PetGuid = 0xF100000000000090ull;
    Enemy.SetField(UnitField::CHARM, uint32(PetGuid & 0xffffffffull));
    Enemy.SetField(UnitField::CHARM + 1, uint32(PetGuid >> 32));
    F.Context.ArenaOpponents = {42};
    Packets.OnArenaUnitDestroyed.AddLambda([&](uint64 Guid) { WowLuaApi::NotifyArenaUnitDestroyed(F.Lua.GetState(), Guid); });
    Packets.HandlePacket(WowOpcode::SMSG_ARENA_UNIT_DESTROYED, Opponent);
    TestTrue(TEXT("Outside the arena the destruction hint leaves the frame alone"), F.Lua.ExecuteString(TEXT("assert(#ArenaChanges==0)")));
    Packets.Pvp.Queues[0].Status = 3;
    Packets.Pvp.Queues[0].Arena = 2;
    Packets.HandlePacket(WowOpcode::SMSG_ARENA_UNIT_DESTROYED, Opponent);
    Packets.HandlePacket(WowOpcode::SMSG_ARENA_UNIT_DESTROYED, Opponent);
    Packets.HandlePacket(WowOpcode::SMSG_ARENA_UNIT_DESTROYED, Pet);
    TestTrue(TEXT("An opponent and its charmed pet notify their stock frame tokens in order without removing the unit"),
        Packets.EntityManager.Find(42) && F.Lua.ExecuteString(TEXT(
        "assert(#ArenaChanges==2 and ArenaChanges[1]=='arena1:destroyed' and ArenaChanges[2]=='arenapet1:destroyed')")));
    TestTrue(TEXT("Fresh characters do not see an instance reset option"), F.Lua.ExecuteString(TEXT("assert(CanShowResetInstances()==nil)")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudHighlightDrawLayer, "WowUnreal.Hud.HighlightDrawLayer",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FHudHighlightDrawLayer::RunTest(const FString&)
{
    FHudFixture F;
    if (!TestTrue(TEXT("Create ordinary highlight regions and a separate notification glow"),F.Lua.ExecuteString(TEXT(R"LUA(
        HoverTab=CreateFrame('Button','HoverTab',UIParent)
        HoverTab:SetSize(120,30); HoverTab:SetPoint('TOPLEFT',UIParent,'TOPLEFT',100,-100)
        HoverHighlight=HoverTab:CreateTexture('HoverHighlight','HIGHLIGHT')
        HoverHighlight:SetAllPoints(); HoverHighlight:SetTexture(1,1,0,1)
        HoverLabel=HoverTab:CreateFontString('HoverLabel','HIGHLIGHT','GameFontNormal')
        HoverLabel:SetAllPoints(); HoverLabel:SetText('Highlight')
        AlertGlow=HoverTab:CreateTexture('AlertGlow','BORDER')
        AlertGlow:SetAllPoints(); AlertGlow:SetTexture(1,.5,0,1)
    )LUA")))) return false;
    F.Frames.RefreshLayout();
    const auto CheckDrawing=[&](bool Highlight) {
        const auto Expected=Highlight ? ESlateVisibility::HitTestInvisible : ESlateVisibility::Hidden;
        TestEqual(TEXT("Highlight texture follows its draw layer"),F.Frames.GetNamedTexture(TEXT("HoverHighlight"))->GetVisibility(),Expected);
        TestEqual(TEXT("Highlight text follows its draw layer"),F.Frames.GetNamedFontString(TEXT("HoverLabel"))->GetVisibility(),Expected);
        TestEqual(TEXT("Notification glow has an independent layer"),F.Frames.GetNamedTexture(TEXT("AlertGlow"))->GetVisibility(),ESlateVisibility::HitTestInvisible);
    };
    TestTrue(TEXT("Draw-layer masking preserves the stock Lua shown and visible flags"),F.Lua.ExecuteString(TEXT(
        "assert(HoverHighlight:IsShown() and HoverHighlight:IsVisible() and HoverLabel:IsVisible())")));
    CheckDrawing(false);
    const auto Rect=F.Frames.GetLayoutRect(F.Frames.FindFrame(TEXT("HoverTab")));
    const float Scale=F.Frames.GetScreenScale();
    F.Frames.UpdateMouseHover((Rect.X+Rect.Z/2)*Scale,(Rect.Y+Rect.W/2)*Scale);
    CheckDrawing(true);
    TestTrue(TEXT("An explicit Hide survives layout and hover"),F.Lua.ExecuteString(TEXT("HoverHighlight:Hide()")));
    F.Frames.RefreshLayout();
    F.Frames.UpdateMouseHover(0,0);
    F.Frames.UpdateMouseHover((Rect.X+Rect.Z/2)*Scale,(Rect.Y+Rect.W/2)*Scale);
    TestTrue(TEXT("Hidden texture remains hidden"),F.Lua.ExecuteString(TEXT("assert(not HoverHighlight:IsShown()); HoverHighlight:Show(); HoverTab:LockHighlight()")));
    F.Frames.UpdateMouseHover(0,0);
    F.Frames.RefreshLayout();
    CheckDrawing(true);
    TestTrue(TEXT("Unlock and Show use the same draw layer"),F.Lua.ExecuteString(TEXT("HoverTab:UnlockHighlight(); HoverHighlight:Show()")));
    F.Frames.RefreshLayout();
    CheckDrawing(false);
    TestTrue(TEXT("A region can change layer dynamically"),F.Lua.ExecuteString(TEXT("HoverHighlight:SetDrawLayer('ARTWORK')")));
    TestEqual(TEXT("Moving out of HIGHLIGHT renders the texture"),F.Frames.GetNamedTexture(TEXT("HoverHighlight"))->GetVisibility(),ESlateVisibility::HitTestInvisible);
    TestTrue(TEXT("Disable suppresses a locked highlight"),F.Lua.ExecuteString(TEXT("HoverHighlight:SetDrawLayer('HIGHLIGHT'); HoverTab:LockHighlight(); HoverTab:Disable()")));
    CheckDrawing(false);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudAnonymousHierarchy, "WowUnreal.Hud.AnonymousHierarchy",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FHudAnonymousHierarchy::RunTest(const FString&)
{
    FHudFixture F;
    FWowFrameDef Parent; Parent.Name=TEXT("UnitPanel"); Parent.Parent=TEXT("UIParent"); Parent.Width=232; Parent.Height=100;
    Parent.Anchors.Add({EWowAnchorPoint::TOPLEFT,TEXT("UIParent"),EWowAnchorPoint::TOPLEFT,20,-10});
    // PlayerFrame.xml puts its portrait in ARTWORK on a BACKGROUND-strata button.
    // Its border and level label live in two nested anonymous groups.
    Parent.Strata=EWowFrameStrata::BACKGROUND;
    Parent.Type=EWowFrameType::Button;
    FWowLayer PortraitLayer; PortraitLayer.Level=EWowDrawLayer::ARTWORK;
    FWowTextureElement Portrait; Portrait.Name=TEXT("UnitPortrait"); PortraitLayer.Textures.Add(Portrait);
    Parent.Layers.Add(PortraitLayer);
    FWowFrameDef Inner; Inner.bSetAllPoints=true;
    FWowFrameDef Second; Second.bSetAllPoints=true;
    FWowLayer Layer; Layer.Level=EWowDrawLayer::BACKGROUND;
    FWowTextureElement Border; Border.Name=TEXT("UnitBorder"); Layer.Textures.Add(Border);
    FWowFontStringElement Label; Label.Name=TEXT("UnitLevel"); Layer.FontStrings.Add(Label);
    Second.Layers.Add(Layer);
    Inner.Children.Add(Second); Parent.Children.Add(Inner);
    const int64 H=F.Frames.CreateFrame(Parent);
    const auto Children=F.Frames.GetChildHandles(H);
    TestEqual(TEXT("Anonymous container stays attached to its parent"),Children.Num(),1);
    if (Children.Num()!=1) return false;
    const auto Grandchildren=F.Frames.GetChildHandles(Children[0]);
    TestEqual(TEXT("Second anonymous level does not escape to UIParent"),Grandchildren.Num(),1);
    if (Grandchildren.Num()!=1) return false;
    F.Frames.RefreshLayout();
    TestTrue(TEXT("Anonymous layout has the exact panel rectangle"),F.Frames.GetLayoutRect(H).Equals(F.Frames.GetLayoutRect(Grandchildren[0]),0.01));
    auto* Image=F.Frames.GetNamedTexture(TEXT("UnitBorder"));
    const auto* Slot=Image?Cast<UCanvasPanelSlot>(Image->Slot):nullptr;
    TestTrue(TEXT("Unspecified texture rectangle fills its owner instead of natural image size"),Slot && Slot->GetAnchors().Maximum==FVector2D(1,1));
    TestTrue(TEXT("Anonymous frame has no public Lua name"),F.Lua.ExecuteString(TEXT("assert(UnitPanel:GetChildren():GetName() == nil)")));
    FWowFrameDef Health; Health.Name=TEXT("PanelHealth"); Health.Parent=TEXT("UnitPanel"); Health.Type=EWowFrameType::StatusBar;
    Health.Width=100; Health.Height=12; Health.Anchors.Add({EWowAnchorPoint::CENTER,TEXT("UnitPanel"),EWowAnchorPoint::CENTER,0,0});
    const auto HealthHandle=F.Frames.CreateFrame(Health);
    F.Frames.RefreshLayout();
    const auto* TextGroupSlot=Cast<UCanvasPanelSlot>(F.Frames.GetWidgetForHandle(Children[0])->Slot);
    const auto* HealthSlot=Cast<UCanvasPanelSlot>(F.Frames.GetWidgetForHandle(HealthHandle)->Slot);
    TestTrue(TEXT("Anonymous text groups draw above sibling health fills"),TextGroupSlot && HealthSlot && TextGroupSlot->GetZOrder()>HealthSlot->GetZOrder());
    const auto* PortraitImage=F.Frames.GetNamedTexture(TEXT("UnitPortrait"));
    const auto* PortraitSlot=PortraitImage?Cast<UCanvasPanelSlot>(PortraitImage->Slot):nullptr;
    const auto* LevelText=F.Frames.GetNamedFontString(TEXT("UnitLevel"));
    const auto* LevelSlot=LevelText?Cast<UCanvasPanelSlot>(LevelText->Slot):nullptr;
    TestTrue(TEXT("The badge and its level text paint above the player's ARTWORK portrait"),
        TextGroupSlot && PortraitSlot && TextGroupSlot->GetZOrder()>PortraitSlot->GetZOrder() &&
        LevelSlot && Slot && LevelText->GetParent()==Image->GetParent() && LevelSlot->GetZOrder()>Slot->GetZOrder());
    F.Frames.SetFrameLevel(HealthHandle,0);
    TestTrue(TEXT("A deliberately lower-level child still paints behind the parent's regions"),
        HealthSlot && PortraitSlot && HealthSlot->GetZOrder()<PortraitSlot->GetZOrder());
    const char* Xml="<Ui><Frame name='Sized' virtual='true'><Size x='204' y='140'/></Frame></Ui>";
    TArray<uint8> Bytes; Bytes.Append(reinterpret_cast<const uint8*>(Xml),FCStringAnsi::Strlen(Xml));
    const auto Parsed=FWowFrameXmlParser::ParseXml(Bytes,TEXT("HudSizeFixture"));
    TestTrue(TEXT("Direct XML Size attributes retain layout dimensions"),Parsed.Num()==1 && Parsed[0].FrameDef.Width==204 && Parsed[0].FrameDef.Height==140);
    FWowFrameDef Menu; Menu.Name=TEXT("UnpositionedMenu"); Menu.Width=150; Menu.Height=30; Menu.Parent=TEXT("UIParent");
    const auto MenuHandle=F.Frames.CreateFrame(Menu);
    TestTrue(TEXT("Unpositioned menus do not appear in the center of the world"),F.Frames.GetWidgetForHandle(MenuHandle)->GetVisibility()==ESlateVisibility::Collapsed);
    FWowFrameDef Template; Template.Name=TEXT("OwnedTemplate"); Template.Parent=TEXT("UnitPanel"); Template.bVirtual=true;
    Template.Width=Template.Height=20; Template.Anchors.Add({EWowAnchorPoint::TOPLEFT,TEXT(""),EWowAnchorPoint::TOPLEFT,5,-5}); F.Frames.CreateFrame(Template);
    FWowFrameDef Child; Child.Name=TEXT("TemplateChild"); Child.Inherits=TEXT("OwnedTemplate"); const auto Inherited=F.Frames.CreateFrame(Child);
    TestEqual(TEXT("An XML template's explicit parent is inherited by a top-level instance"),F.Frames.GetParentHandle(Inherited),H);
    F.Frames.SetFrameVisible(H,false); TestFalse(TEXT("Inherited parent controls visibility of the instantiated group"),F.Frames.IsFrameDrawn(Inherited));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudInlineXmlScript,"WowUnreal.Hud.InlineXmlScript",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudXmlAnchorOffsets, "WowUnreal.Hud.XmlAnchorOffsets",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FHudXmlAnchorOffsets::RunTest(const FString&)
{
    FHudFixture F;
    // Use the mixed anchor forms and navigation sizes from TutorialFrame.xml.
    const char* Xml = R"XML(<Ui>
      <Frame name="AnchorPanel" parent="UIParent">
        <Size x="364" y="200"/>
        <Anchors><Anchor point="TOPLEFT" x="80" y="-30"/></Anchors>
        <Layers><Layer>
          <Texture name="AnchorBackground"><Color r="0" g="0" b="0"/>
            <Anchors><Anchor point="TOPLEFT" x="13" y="-35"/><Anchor point="BOTTOMRIGHT" x="-3" y="5"/></Anchors>
          </Texture>
          <Texture name="AnchorIcon"><Size x="12" y="12"/><Color r="1" g="1" b="1"/>
            <Anchors><Anchor point="TOPLEFT"><AbsDimension x="4" y="-8"/></Anchor></Anchors>
          </Texture>
          <FontString name="AnchorTitle" text="Title"><Size x="60" y="16"/>
            <Anchors><Anchor point="TOP" x="15" y="-17"/></Anchors>
          </FontString>
        </Layer></Layers>
        <Frames>
          <Button name="AnchorClose"><Size x="108" y="22"/>
            <Anchors><Anchor point="BOTTOMRIGHT"><Offset><AbsDimension x="-7" y="7"/></Offset></Anchor></Anchors>
          </Button>
          <Button name="AnchorPrev"><Size x="26" y="26"/>
            <Anchors><Anchor point="BOTTOMLEFT" x="100" y="3"><Offset x="30"/></Anchor></Anchors>
          </Button>
          <Button name="AnchorNext"><Size x="26" y="26"/>
            <Anchors><Anchor point="BOTTOMRIGHT" x="-132" y="3"/></Anchors>
          </Button>
        </Frames>
      </Frame>
    </Ui>)XML";
    TArray<uint8> Bytes;
    Bytes.Append(reinterpret_cast<const uint8*>(Xml), FCStringAnsi::Strlen(Xml));
    const auto Parsed = FWowFrameXmlParser::ParseXml(Bytes, TEXT("AnchorOffsetFixture"));
    if (!TestEqual(TEXT("Anchor panel parsed"), Parsed.Num(), 1)) return false;

    const auto PanelHandle = F.Frames.CreateFrame(Parsed[0].FrameDef);
    const auto CloseHandle = F.Frames.FindFrame(TEXT("AnchorClose"));
    const auto PrevHandle = F.Frames.FindFrame(TEXT("AnchorPrev"));
    const auto NextHandle = F.Frames.FindFrame(TEXT("AnchorNext"));
    F.Frames.RefreshLayout();
    const FVector4 Panel = F.Frames.GetLayoutRect(PanelHandle);
    TestTrue(TEXT("Direct attributes position the panel"), Panel.Equals(FVector4(80, 30, 364, 200), 0.01));
    const FVector4 Origin(Panel.X, Panel.Y, 0, 0);
    TestTrue(TEXT("Shorthand edge anchors inset the texture"), (F.Frames.GetRegionRect(TEXT("AnchorBackground")) - Origin).Equals(FVector4(13, 35, 348, 160), 0.01));
    TestTrue(TEXT("Direct AbsDimension still positions a region"), (F.Frames.GetRegionRect(TEXT("AnchorIcon")) - Origin).Equals(FVector4(4, 8, 12, 12), 0.01));
    TestTrue(TEXT("Shorthand offsets position the title"), (F.Frames.GetRegionRect(TEXT("AnchorTitle")) - Origin).Equals(FVector4(167, 17, 60, 16), 0.01));
    TestTrue(TEXT("Nested Offset retains the Close bounds"), (F.Frames.GetLayoutRect(CloseHandle) - Origin).Equals(FVector4(249, 171, 108, 22), 0.01));
    TestTrue(TEXT("Flat Offset overrides only its supplied axis"), (F.Frames.GetLayoutRect(PrevHandle) - Origin).Equals(FVector4(30, 171, 26, 26), 0.01));
    TestTrue(TEXT("Shorthand Offset restores the 17-unit gap before Close"), (F.Frames.GetLayoutRect(NextHandle) - Origin).Equals(FVector4(206, 171, 26, 26), 0.01));

    const float Scale = F.Frames.GetScreenScale();
    const float ButtonY = (Panel.Y + 184) * Scale;
    TestEqual(TEXT("Next receives clicks at its stock position"), F.Frames.HitTestFrames((Panel.X + 219) * Scale, ButtonY), NextHandle);
    TestEqual(TEXT("Close receives clicks in the former overlap"), F.Frames.HitTestFrames((Panel.X + 350) * Scale, ButtonY), CloseHandle);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudStructuralAnchors,"WowUnreal.Hud.StructuralAnchors",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudStructuralAnchors::RunTest(const FString&)
{
    FHudFixture F; const char* Xml="<Ui><Frame name='AnchoredPanel'><Size x='400' y='300'/><Anchors><Anchor point='CENTER'/></Anchors><Frames><Frame name='Structural'><Layers><Layer><Texture name='ExternalArt'><Size x='160' y='100'/><Anchors><Anchor point='TOPRIGHT' relativeTo='AnchoredPanel'/></Anchors></Texture></Layer></Layers><Frames><Button name='ExternalButton'><Size x='32' y='24'/><Anchors><Anchor point='CENTER' relativeTo='ExternalArt'/></Anchors></Button></Frames></Frame></Frames></Frame><Frame name='GhostMenu'><Size x='128' y='30'/><Layers><Layer><Texture name='GhostRight'><Size x='40' y='20'/><Anchors><Anchor point='RIGHT'/></Anchors></Texture><Texture name='GhostLeft'><Size x='40' y='20'/><Anchors><Anchor point='RIGHT' relativeTo='GhostRight' relativePoint='LEFT'/></Anchors></Texture></Layer></Layers></Frame></Ui>";
    TArray<uint8> Bytes; Bytes.Append(reinterpret_cast<const uint8*>(Xml),FCStringAnsi::Strlen(Xml)); const auto Parsed=FWowFrameXmlParser::ParseXml(Bytes,TEXT("StructuralFixture")); if(Parsed.Num()!=2) return false;
    for(const auto& D:Parsed) F.Frames.CreateFrame(D.FrameDef); F.Frames.RefreshLayout(); const int64 Button=F.Frames.FindFrame(TEXT("ExternalButton")); const auto R=F.Frames.GetLayoutRect(Button),Panel=F.Frames.GetLayoutRect(F.Frames.FindFrame(TEXT("AnchoredPanel")));
    TestTrue(TEXT("An external region paints through an unpositioned structural owner"),F.Frames.IsRegionOwnerDrawn(TEXT("ExternalArt")) && F.Frames.IsFrameDrawn(Button) && R.X>Panel.X+200 && R.Z==32);
    const float S=F.Frames.GetScreenScale(); TestEqual(TEXT("Its descendant has a real click rectangle"),F.Frames.HitTestFrames((R.X+16)*S,(R.Y+12)*S),Button);
    TestTrue(TEXT("References between a menu's own regions cannot position an unanchored menu"),F.Frames.GetWidgetForHandle(F.Frames.FindFrame(TEXT("GhostMenu")))->GetVisibility()==ESlateVisibility::Collapsed); F.Frames.SetFrameVisible(F.Frames.FindFrame(TEXT("Structural")),false); TestFalse(TEXT("Explicitly hiding the structural owner still hides its content"),F.Frames.IsFrameDrawn(Button)); return true;
}
bool FHudInlineXmlScript::RunTest(const FString&)
{
    FHudFixture F;
    const char* Xml="<Ui><Frame name='InlinePanel' id='3'/><Script><![CDATA[InlineValue=InlinePanel:GetID()+7; assert(InlineValue < 11)]]></Script><Script file='Other.lua'/></Ui>";
    TArray<uint8> Bytes; Bytes.Append(reinterpret_cast<const uint8*>(Xml),FCStringAnsi::Strlen(Xml));
    const auto Directives=FWowFrameXmlParser::ParseXml(Bytes,TEXT("InlineScriptFixture"));
    if(!TestEqual(TEXT("Inline and file scripts keep their document positions"),Directives.Num(),3)) return false;
    TestTrue(TEXT("Inline code is retained separately from file references"),Directives[1].Type==FWowXmlDirective::EType::Script && Directives[1].FilePath.IsEmpty() && Directives[1].ScriptCode.Contains(TEXT("InlineValue < 11")) && Directives[2].FilePath==TEXT("Other.lua"));
    F.Frames.CreateFrame(Directives[0].FrameDef);
    TestTrue(TEXT("An inline script can initialize the frames already created before it"),F.Lua.ExecuteString(Directives[1].ScriptCode) && F.Lua.ExecuteString(TEXT("assert(InlineValue==10)")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudMixedXmlScriptContent, "WowUnreal.Hud.MixedXmlScriptContent",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FHudMixedXmlScriptContent::RunTest(const FString&)
{
    FHudFixture F;
    const char* Xml = "<Ui><Frame name='MixedScriptFrame'><Scripts><OnLeave>"
        "if motion then <!-- Retain highlight during the motion. --> "
        "else MixedScriptLeft = true end -- End of inline script</OnLeave></Scripts></Frame>"
        "<Script>MixedScriptValue = 2 <!-- Continue the expression. --> <![CDATA[+ 3]]> + 4</Script></Ui>";
    TArray<uint8> Bytes;
    Bytes.Append(reinterpret_cast<const uint8*>(Xml), FCStringAnsi::Strlen(Xml));
    const auto Parsed = FWowFrameXmlParser::ParseXml(Bytes, TEXT("MixedScriptFixture"));
    if (!TestEqual(TEXT("Frame and inline script parse"), Parsed.Num(), 2)) return false;
    const auto Frame = F.Frames.CreateFrame(Parsed[0].FrameDef);
    TestTrue(TEXT("A frame handler preserves the branch after an XML comment"),
        F.Events.RunFrameScript(Frame, TEXT("OnLeave"), {TEXT("1")}) && F.Lua.ExecuteString(TEXT("assert(not MixedScriptLeft)")));
    TestTrue(TEXT("A trailing Lua line comment leaves the generated function terminator intact"),
        F.Events.RunFrameScript(Frame, TEXT("OnLeave"), {TEXT("0")}) && F.Lua.ExecuteString(TEXT("assert(MixedScriptLeft)")));
    TestTrue(TEXT("A top-level Lua script combines text and CDATA in document order"),
        F.Lua.ExecuteString(Parsed[1].ScriptCode) && F.Lua.ExecuteString(TEXT("assert(MixedScriptValue == 9)")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudEmptyXmlScriptOverrides, "WowUnreal.Hud.EmptyXmlScriptOverrides",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FHudEmptyXmlScriptOverrides::RunTest(const FString&)
{
    FHudFixture F;
    const char* Xml = "<Ui><StatusBar name='StatusBarTemplate' virtual='true'><Scripts>"
        "<OnUpdate>InheritedUpdateRan = true</OnUpdate><OnShow>InheritedShowRan = true</OnShow>"
        "<OnEvent>InheritedEventRan = true</OnEvent></Scripts></StatusBar>"
        "<StatusBar name='OrdinaryBar' inherits='StatusBarTemplate'/>"
        "<StatusBar name='ChainedBar' inherits='StatusBarTemplate'><Scripts>"
        "<OnUpdate inherit='prepend'/><OnShow inherit='append'/></Scripts></StatusBar>"
        "<StatusBar name='ProgressBar' inherits='StatusBarTemplate'><Scripts>"
        "<OnLoad>ProgressBarLoaded = true</OnLoad><OnUpdate></OnUpdate><OnShow/><OnEvent/>"
        "</Scripts></StatusBar></Ui>";
    TArray<uint8> Bytes;
    Bytes.Append(reinterpret_cast<const uint8*>(Xml), FCStringAnsi::Strlen(Xml));
    const auto Parsed = FWowFrameXmlParser::ParseXml(Bytes, TEXT("StatusBarScriptFixture"));
    if (!TestEqual(TEXT("Template and all three bars parse"), Parsed.Num(), 4)) return false;
    for (const auto& Entry : Parsed) F.Frames.CreateFrame(Entry.FrameDef);

    const int64 ProgressBar = F.Frames.FindFrame(TEXT("ProgressBar"));
    TestTrue(TEXT("The progress bar's own initialization runs"), F.Lua.ExecuteString(TEXT("assert(ProgressBarLoaded)")));
    TestFalse(TEXT("An empty OnUpdate clears the inherited handler"), F.Events.RunFrameScript(ProgressBar, TEXT("OnUpdate"), {TEXT("0.1")}));
    TestFalse(TEXT("A self-closing OnShow clears the inherited handler"), F.Events.RunFrameScript(ProgressBar, TEXT("OnShow")));
    TestFalse(TEXT("A self-closing OnEvent clears the inherited handler"), F.Events.RunFrameScript(ProgressBar, TEXT("OnEvent")));
    TestTrue(TEXT("A sibling without an override still runs its inherited handler"),
        F.Events.RunFrameScript(F.Frames.FindFrame(TEXT("OrdinaryBar")), TEXT("OnUpdate"), {TEXT("0.1")}) &&
        F.Lua.ExecuteString(TEXT("assert(InheritedUpdateRan)")));
    const int64 ChainedBar = F.Frames.FindFrame(TEXT("ChainedBar"));
    TestTrue(TEXT("An empty prepend preserves the inherited handler"),
        F.Events.RunFrameScript(ChainedBar, TEXT("OnUpdate"), {TEXT("0.1")}));
    TestTrue(TEXT("An empty append preserves the inherited handler"), F.Events.RunFrameScript(ChainedBar, TEXT("OnShow")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudUnitBarArt,"WowUnreal.Hud.StockUnitBarArt",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudUnitBarArt::RunTest(const FString&)
{
    FString DataPath; FMpqManager Mpq;
    if(!FParse::Value(FCommandLine::Get(),TEXT("wowdata="),DataPath) || !Mpq.Initialize(DataPath)) return false;
    FHudFixture F; FWowAssetCache Cache; F.Frames.SetMpqManager(&Mpq); F.Frames.SetAssetCache(&Cache);
    const FString File=TEXT("Interface\\FrameXML\\PlayerFrame.xml");
    TArray<uint8> Bytes; if(!Mpq.ReadFile(File,Bytes)) return false;
    for(const auto& Directive:FWowFrameXmlParser::ParseXml(Bytes,File))
    {
        if(Directive.FrameDef.Name!=TEXT("PlayerFrame")) continue;
        const auto* Mana=Directive.FrameDef.Children.FindByPredicate([](const FWowFrameDef& Child){return Child.Name==TEXT("PlayerFrameManaBar");});
        if(!TestNotNull(TEXT("Stock player mana-bar declaration"),Mana)) return false;
        auto Template=*Mana;
        Template.Name=TEXT("StockManaTemplate"); Template.bVirtual=true; Template.Scripts.Reset(); Template.Inherits.Empty();
        F.Frames.CreateFrame(Template);
        TestTrue(TEXT("Instance inherits the XML bar art and blue tint"),F.Lua.ExecuteString(TEXT("PreviewMana=CreateFrame('StatusBar','PreviewMana',UIParent,'StockManaTemplate'); local r,g,b=PreviewMana:GetStatusBarColor(); assert(r==0 and g==0 and b==1)")));
        auto* Bar=F.Frames.GetStatusBarWidget(F.Frames.FindFrame(TEXT("PreviewMana")));
        if(!TestNotNull(TEXT("UMG bar"),Bar)) return false;
        auto* Stock=F.Frames.LoadUITexture(TEXT("Interface\\TargetingFrame\\UI-StatusBar"));
        TestTrue(TEXT("MPQ bar texture is the fill brush without additional insets"),Stock && Stock==Bar->GetWidgetStyle().FillImage.GetResourceObject() && Bar->GetBorderPadding().IsZero());
        TestTrue(TEXT("Remove brush, then set its tint independently"),F.Lua.ExecuteString(TEXT("PreviewMana:SetStatusBarTexture(nil); PreviewMana:SetStatusBarColor(0,1,0)")));
        TestEqual(TEXT("Recoloring a cleared bar does not restore a white rectangle"),Bar->GetWidgetStyle().FillImage.DrawAs.GetValue(),ESlateBrushDrawType::NoDrawType);
        TestTrue(TEXT("Lua can restore the same native bar texture"),F.Lua.ExecuteString(TEXT("PreviewMana:SetStatusBarTexture([[Interface\\TargetingFrame\\UI-StatusBar]])")) && Bar->GetWidgetStyle().FillImage.GetResourceObject()==Stock);
        return true;
    }
    AddError(TEXT("Original PlayerFrame missing")); return false;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudFontResources, "WowUnreal.Hud.FontResources",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FHudFontResources::RunTest(const FString&)
{
    FString DataPath;
    FMpqManager Stock;
    if (!FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath) ||
        !TestTrue(TEXT("Open stock 12340 archives"), Stock.Initialize(DataPath))) return false;

    const FString Root = FPaths::ProjectSavedDir() / TEXT("Automation") / FGuid::NewGuid().ToString(EGuidFormats::Digits);
    auto& Files = IFileManager::Get();
    ON_SCOPE_EXIT { Files.DeleteDirectory(*Root, false, true); };
    const FString Data = Root / TEXT("Data");
    const FString CustomA = TEXT("Interface/AddOns/FontResources/A/Shared.ttf");
    const FString CustomB = TEXT("Interface/AddOns/FontResources/B/Shared.ttf");
    const FString Malformed = TEXT("Interface/AddOns/FontResources/Fonts.xml");
    const auto CopyResource = [&](const FString& From, const FString& To)
    {
        TArray<uint8> Bytes;
        const FString Target = Root / To;
        return Stock.ReadFile(From, Bytes) && Files.MakeDirectory(*FPaths::GetPath(Target), true) &&
            FFileHelper::SaveArrayToFile(Bytes, *Target);
    };
    if (!TestTrue(TEXT("Stage two distinct user-owned fonts with the same basename and a real XML file"),
        CopyResource(TEXT("Fonts/ARIALN.TTF"), TEXT("Data/") + CustomA) &&
        CopyResource(TEXT("Fonts/MORPHEUS.TTF"), CustomB) &&
        CopyResource(TEXT("Interface/FrameXML/Fonts.xml"), TEXT("Data/") + Malformed))) return false;
    FWowFontManager Fonts;
    if (!TestTrue(TEXT("Read loose fixture files alongside the original archives"), Fonts.Initialize(&Stock, Data)))
        return false;
    FHudFixture F;
    F.Frames.SetFontManager(&Fonts);
    F.Frames.SetMpqManager(&Stock);
    F.Frames.SetUIScale(1.f);

    const char* Xml = R"XML(<Ui>
        <Font name="FontProbeParent" font="Interface\AddOns\FontResources\A\Shared.ttf">
            <FontHeight><AbsValue val="16"/></FontHeight>
        </Font>
        <Font name="FontProbeChild" inherits="FontProbeParent"/>
        <Font name="FontProbeOverride" inherits="FontProbeParent" height="24" outline="THICK"/>
        <Font name="FontProbeAlias" font="FontProbeParent" height="18" outline="NORMAL"/>
        <Font name="FontProbeMalformed" inherits="FontProbeParent" font="Interface\AddOns\FontResources\Fonts.xml">
            <FontHeight><AbsValue val="33"/></FontHeight>
        </Font>
        <Frame name="FontProbeOwner" parent="UIParent">
            <Layers><Layer level="OVERLAY">
                <FontString name="FontProbeRegion" inherits="FontProbeParent" justifyH="RIGHT">
                    <FontHeight><AbsValue val="17"/></FontHeight>
                    <Color r="1" g="0" b="0"/>
                </FontString>
            </Layer></Layers>
        </Frame>
    </Ui>)XML";
    TArray<uint8> XmlBytes;
    XmlBytes.Append(reinterpret_cast<const uint8*>(Xml), FCStringAnsi::Strlen(Xml));
    for (const auto& Definition : FWowFrameXmlParser::ParseXml(XmlBytes, TEXT("FontResources")))
    {
        if (Definition.Type == FWowXmlDirective::EType::Font)
            FWowEventSystem::RegisterFontDefinition(&F.Lua, &Fonts, Definition);
        else if (Definition.Type == FWowXmlDirective::EType::Frame)
            F.Frames.CreateFrame(Definition.FrameDef);
    }

    const auto Verify = [&](const TCHAR* Label, const TCHAR* Code) { return TestTrue(Label, F.Lua.ExecuteString(Code)); };
    if (!Verify(TEXT("XML inheritance supports a custom face and preserves it when a non-font is declared"), TEXT(R"LUA(
        local face,height=FontProbeChild:GetFont()
        local invalidFace,invalidHeight=FontProbeMalformed:GetFont()
        local overrideFace,overrideHeight,overrideFlags=FontProbeOverride:GetFont()
        local aliasFace,aliasHeight,aliasFlags=FontProbeAlias:GetFont()
        assert(FontProbeChild:GetFontObject()==FontProbeParent and FontProbeMalformed:GetFontObject()==FontProbeParent)
        assert(face==[[Interface\AddOns\FontResources\A\Shared.ttf]] and height==16)
        assert(invalidFace==face and invalidHeight==height)
        assert(overrideFace==face and overrideHeight==24 and overrideFlags=='THICKOUTLINE')
        assert(aliasFace==face and aliasHeight==18 and aliasFlags=='OUTLINE')
        OverrideLabel=UIParent:CreateFontString('OverrideLabel','OVERLAY','FontProbeOverride')
        OverrideLabel:SetPoint('CENTER')
        OverrideLabel:SetText('WWWWiiii')
        ProbeLabel=UIParent:CreateFontString('ProbeLabel','OVERLAY','FontProbeChild')
        ProbeLabel:SetPoint('CENTER')
        ProbeLabel:SetText('WWWWiiii')
        ProbeWidth=ProbeLabel:GetStringWidth()
        LocalLabel=UIParent:CreateFontString('LocalLabel','OVERLAY','FontProbeChild')
        LocalLabel:SetFont([[Fonts\FRIZQT__.TTF]],12,'OUTLINE')
        DetachedLabel=UIParent:CreateFontString('DetachedLabel','OVERLAY','FontProbeChild')
        DetachedLabel:SetFontObject(nil)
    )LUA"))) return false;

    const auto* Label = F.Frames.GetNamedFontString(TEXT("ProbeLabel"));
    const auto* OverrideLabel = F.Frames.GetNamedFontString(TEXT("OverrideLabel"));
    if (!TestNotNull(TEXT("The inherited label has a native Slate widget"), Label)) return false;
    if (!TestNotNull(TEXT("The XML face override has a native Slate widget"), OverrideLabel)) return false;
    TestTrue(TEXT("XML height and outline reach Slate"), OverrideLabel->GetFont().Size == 18.f &&
        OverrideLabel->GetFont().OutlineSettings.OutlineSize == 2);
    const auto FontPath = [&]()
    {
        auto* Composite = Label->GetFont().GetCompositeFont();
        return Composite && Composite->DefaultTypeface.Fonts.Num() == 1
            ? Composite->DefaultTypeface.Fonts[0].Font.GetFontFilename() : FString();
    };
    const FString FirstPath = FontPath();
    TestTrue(TEXT("Slate receives the first custom face"), FirstPath.EndsWith(TEXT("Shared.ttf")) &&
        Label->GetFont().TypefaceFontName == FName(TEXT("Shared")));
    if (!Verify(TEXT("Face updates travel through XML and preserve detachment and a local face"), TEXT(R"LUA(
        local parent=FontProbeParent
        local bad=[[Interface\AddOns\FontResources\Fonts.xml]]
        local second=[[Interface/AddOns/FontResources/B/Shared.ttf]]
        local function rejected(...) return select('#',...)==1 and (...)==nil end
        assert(rejected(parent:SetFont(bad,31,'THICKOUTLINE')))
        assert(rejected(ProbeLabel:SetFont(bad,29,'THICKOUTLINE')))
        assert(ProbeLabel:GetStringWidth()==ProbeWidth)
        assert(parent:SetFont(second,26,'THICKOUTLINE')==1)
        local face,size,flags=ProbeLabel:GetFont()
        assert(face==second and size==26 and flags=='THICKOUTLINE' and ProbeLabel:GetStringWidth()>ProbeWidth)
        assert(LocalLabel:GetFont()==[[Fonts\FRIZQT__.TTF]])
        assert(DetachedLabel:GetFont()==[[Interface\AddOns\FontResources\A\Shared.ttf]])
        local overrideFace,overrideHeight,overrideFlags=OverrideLabel:GetFont()
        assert(overrideFace==[[Interface\AddOns\FontResources\A\Shared.ttf]] and
            overrideHeight==24 and overrideFlags=='THICKOUTLINE')
        parent:SetTextColor(0,1,0)
        parent:SetJustifyH('LEFT')
        local _,regionHeight=FontProbeRegion:GetFont()
        local red,green=FontProbeRegion:GetTextColor()
        assert(regionHeight==17 and red==1 and green==0 and FontProbeRegion:GetJustifyH()=='RIGHT')
        assert(not pcall(parent.SetFontObject,parent,FontProbeChild))
        assert(parent:GetFontObject()==nil)
    )LUA"))) return false;
    TestTrue(TEXT("The second same-named resource replaces the face on the live widget"), FontPath() != FirstPath &&
        FontPath().EndsWith(TEXT("Shared.ttf")));
    TestEqual(TEXT("The inherited size reaches the widget"), Label->GetFont().Size, 19.5f);
    TestEqual(TEXT("Native mapping retains the XML size override"), Fonts.GetFontSize(TEXT("FontProbeOverride")), 24);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudStockChatFont, "WowUnreal.Hud.StockChatFont",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FHudStockChatFont::RunTest(const FString&)
{
    FString DataPath;
    FMpqManager Mpq;
    FWowFontManager Fonts;
    if (!FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath) ||
        !TestTrue(TEXT("Open stock MPQ fonts"), Mpq.Initialize(DataPath) && Fonts.Initialize(&Mpq))) return false;
    FHudFixture F;
    F.Frames.SetFontManager(&Fonts);
    F.Frames.SetUIScale(1);
    for (const TCHAR* File : {TEXT("Fonts.xml"), TEXT("FontStyles.xml"), TEXT("ChatFrame.xml")})
    {
        const FString Path = FString(TEXT("Interface\\FrameXML\\")) + File;
        TArray<uint8> Bytes;
        if (!TestTrue(*Path, Mpq.ReadFile(Path, Bytes))) return false;
        for (const auto& Def : FWowFrameXmlParser::ParseXml(Bytes, Path))
        {
            if (Def.Type == FWowXmlDirective::EType::Font)
                FWowEventSystem::RegisterFontDefinition(&F.Lua, &Fonts, Def);
            if (Def.Type == FWowXmlDirective::EType::Frame && Def.FrameDef.Name == TEXT("ChatFrameTemplate"))
                F.Frames.CreateFrame(Def.FrameDef);
        }
    }
    TestEqual(TEXT("Other stock UI labels keep their own font"), Fonts.GetFont(TEXT("GameFontNormal")).TypefaceFontName, FName(TEXT("FRIZQT__")));
    TestEqual(TEXT("Native lookup inherits the chat face"), Fonts.GetFont(TEXT("ChatFontNormal")).TypefaceFontName, FName(TEXT("ARIALN")));
    if (!TestTrue(TEXT("Unit name, level and HP text inherit their stock TTF, height and effects"),F.Lua.ExecuteString(TEXT(R"LUA(
        local owner=CreateFrame('Frame','StockUnitTextProbe',UIParent)
        owner:SetSize(160,100); owner:SetPoint('CENTER')
        local empty=owner:CreateFontString()
        local face,height,flags=empty:GetFont()
        assert(face==nil and height==0 and flags=='' and empty:GetFontObject()==nil)
        local ok,reason=pcall(empty.SetText,empty,'Text')
        assert(not ok and reason:find('<unnamed>:SetText(): Font not set',1,true))
        ok,reason=pcall(empty.SetFormattedText,empty,'%s','Text')
        assert(not ok and reason:find('<unnamed>:SetFormattedText(): Font not set',1,true))
        empty:SetFontObject(GameFontNormal)
        empty:SetFormattedText('%s','Text')
        assert(empty:GetText()=='Text')
        empty:Hide()
        local name=owner:CreateFontString('StockUnitName',nil,'GameFontNormalSmall')
        name:SetPoint('CENTER'); name:SetSize(100,10); name:SetText('Diseased Timber Wolf')
        local file,size=name:GetFont(); assert(file:upper()=='FONTS\\FRIZQT__.TTF' and size==10)
        local x,y=name:GetShadowOffset(); assert(x==1 and y==-1)
        local hp=owner:CreateFontString('StockUnitHealthText',nil,'TextStatusBarText')
        local path,height,flags=hp:GetFont(); assert(path:upper()=='FONTS\\FRIZQT__.TTF' and height==10 and flags=='OUTLINE')
    )LUA")))) return false;
    F.Frames.RefreshLayout();
    const auto* Name=F.Frames.GetNamedFontString(TEXT("StockUnitName"));
    const auto* Hp=F.Frames.GetNamedFontString(TEXT("StockUnitHealthText"));
    TestTrue(TEXT("The unit name uses its native face and stays on a single line"), Name && Name->GetFont().TypefaceFontName==FName(TEXT("FRIZQT__")) &&
        Name->GetWrapTextAt()==0 && Name->GetTextOverflowPolicy()==ETextOverflowPolicy::Ellipsis);
    TestTrue(TEXT("The HP font has an actual rendered outline"),Hp && Hp->GetFont().OutlineSettings.OutlineSize==1);
    if (!TestTrue(TEXT("The chat frame inherits the MPQ face and height before its first message"), F.Lua.ExecuteString(TEXT(R"LUA(
        function ChatFrame_OnLoad() end
        local frame=CreateFrame("ScrollingMessageFrame","StockChatProbe",UIParent,"ChatFrameTemplate")
        frame:SetSize(400,110); frame:SetPoint("CENTER"); frame:Show()
        local path,size=frame:GetFont()
        assert(path:upper()=="FONTS\\ARIALN.TTF" and size==14)
        frame:AddMessage("A message sent before changing the chat size")
    )LUA")))) return false;
    const auto* State = F.Frames.MessageFrames.Find(F.Frames.FindFrame(TEXT("StockChatProbe")));
    if (!TestTrue(TEXT("An actual scrolling-message row is present"), State && !State->Widgets.IsEmpty() && State->Widgets[0].IsValid())) return false;
    const auto* Row=State->Widgets[0].Get();
    TestEqual(TEXT("The visible row uses the extracted narrow typeface"), Row->GetFont().TypefaceFontName, FName(TEXT("ARIALN")));
    TestTrue(TEXT("ChatFontNormal's one-pixel shadow reaches real chat rows"), Row->GetShadowOffset().Equals(FVector2D(1,1)) && Row->GetShadowColorAndOpacity()==FLinearColor::Black);
    TestTrue(TEXT("Fourteen native pixels keep their exact size in Slate points"), Row->GetFont().Size==10.5f);
    F.Lua.ExecuteString(TEXT("local file,_,flags=StockChatProbe:GetFont(); StockChatProbe:SetFont(file,20,flags)"));
    TestTrue(TEXT("Changing chat font size also updates a line already on screen"), Row->GetFont().TypefaceFontName==FName(TEXT("ARIALN")) && Row->GetFont().Size==15);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudScaledAnchors, "WowUnreal.Hud.ScaledAnchorsAndInput",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FHudScaledAnchors::RunTest(const FString&)
{
    FHudFixture F;
    TestTrue(TEXT("Construct nested scaled controls using Lua"),F.Lua.ExecuteString(TEXT(R"LUA(
        HudPanel=CreateFrame("Frame","HudPanel",UIParent)
        HudPanel:SetSize(200,100); HudPanel:SetPoint("TOPLEFT",UIParent,"TOPLEFT",100,-50)
        HudButton=CreateFrame("Button","HudButton",HudPanel)
        HudButton:SetSize(36,36); HudButton:SetPoint("TOPLEFT",HudPanel,"TOPLEFT",20,-10)
        HudPanel:SetScale(.75); HudButton:SetScale(.8)
        assert(HudPanel:GetScale()==.75)
        HudButton:ClearAllPoints(); HudButton:SetPoint('TOPLEFT',20,-10)
        HudFill=CreateFrame("Frame","HudFill",UIParent); HudFill:SetAllPoints(HudButton)
    )LUA")));
    F.Frames.RefreshLayout();
    const auto Button=F.Frames.FindFrame(TEXT("HudButton"));
    const auto Rect=F.Frames.GetLayoutRect(Button);
    TestTrue(TEXT("Numeric SetPoint overload keeps a parent-relative anchor"),F.Frames.GetFrameDef(Button)->Anchors[0].RelativeTo.IsEmpty());
    TestTrue(TEXT("Nested scale determines visible width"),FMath::IsNearlyEqual(Rect.Z,21.6,0.01));
    TestTrue(TEXT("SetAllPoints follows a different owner"),Rect.Equals(F.Frames.GetLayoutRect(F.Frames.FindFrame(TEXT("HudFill"))),0.01));
    const float Scale=F.Frames.GetScreenScale();
    TestEqual(TEXT("Click rectangle follows the drawn scaled control"),F.Frames.HitTestFrames((Rect.X+Rect.Z/2)*Scale,(Rect.Y+Rect.W/2)*Scale),Button);
    TestTrue(TEXT("Moving ancestor updates descendant anchors"),F.Lua.ExecuteString(TEXT("HudPanel:SetPoint('TOPLEFT',UIParent,'TOPLEFT',300,-70)")));
    F.Frames.RefreshLayout();
    const auto Moved=F.Frames.GetLayoutRect(Button);
    TestTrue(TEXT("Child moved with its parent"),Moved.X>Rect.X+100);
    F.Frames.SetFrameVisible(F.Frames.FindFrame(TEXT("HudPanel")),false);
    TestEqual(TEXT("Hidden ancestor prevents clicks on descendant"),F.Frames.HitTestFrames((Moved.X+5)*Scale,(Moved.Y+5)*Scale),int64(-1));
    TestTrue(TEXT("A hidden branch can change its geometry before being shown again"),F.Lua.ExecuteString(TEXT("HudPanel:SetPoint('TOPLEFT',UIParent,'TOPLEFT',500,-90); HudButton:SetSize(60,20)")));
    F.Frames.RefreshLayout();
    const auto HiddenRect=F.Frames.GetLayoutRect(Button);
    TestTrue(TEXT("Lazy geometry remains queryable on a hidden scaled child"),HiddenRect.X>Moved.X+100 && FMath::IsNearlyEqual(HiddenRect.Z,36,0.01));
    F.Frames.SetFrameVisible(F.Frames.FindFrame(TEXT("HudPanel")),true);
    TestEqual(TEXT("Showing the branch restores current painted and clickable geometry"),F.Frames.HitTestFrames((HiddenRect.X+HiddenRect.Z/2)*Scale,(HiddenRect.Y+HiddenRect.W/2)*Scale),Button);
    TestTrue(TEXT("A visible external anchor follows a lazily measured branch"),HiddenRect.Equals(F.Frames.GetLayoutRect(F.Frames.FindFrame(TEXT("HudFill"))),0.01));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudFontAlignment,"WowUnreal.Hud.FontAlignmentInheritance",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudFontAlignment::RunTest(const FString&)
{
    FHudFixture F;
    const char* Xml=R"XML(<Ui>
      <Font name="AlignedBase" justifyH="LEFT" justifyV="BOTTOM"/><Font name="AlignedDerived" inherits="AlignedBase"/>
      <FontString name="WatchFontTemplate" inherits="AlignedDerived" virtual="true" justifyH="LEFT" justifyV="MIDDLE"><Size><AbsDimension x="0" y="16"/></Size></FontString>
      <Frame name="AlignedPanel" parent="UIParent"><Size x="300" y="100"/><Anchors><Anchor point="CENTER"/></Anchors><Layers><Layer>
        <FontString name="AlignedDefault" text="Centered title"><Size x="280" y="20"/><Anchors><Anchor point="TOP"/></Anchors></FontString>
        <FontString name="AlignedInherited" inherits="AlignedDerived" text="Inherited"><Size x="280" y="20"/><Anchors><Anchor point="CENTER"/></Anchors></FontString>
        <FontString name="AlignedOverride" inherits="AlignedDerived" text="Override" justifyH="RIGHT" justifyV="TOP"><Size x="280" y="20"/><Anchors><Anchor point="BOTTOM"/></Anchors></FontString>
        <FontString name="WatchLine" inherits="WatchFontTemplate" text="- 0/8 Kobold Vermin"><Size x="160"/></FontString>
        <FontString name="WatchOverride" inherits="WatchFontTemplate" justifyH="RIGHT"><Size y="22"/></FontString>
      </Layer></Layers></Frame></Ui>)XML";
    TArray<uint8> Bytes; Bytes.Append(reinterpret_cast<const uint8*>(Xml),FCStringAnsi::Strlen(Xml));
    const auto Parsed=FWowFrameXmlParser::ParseXml(Bytes,TEXT("FontAlignmentFixture"));
    for (const auto& Dir : Parsed)
    {
        if (Dir.Type == FWowXmlDirective::EType::Font) FWowEventSystem::RegisterFontDefinition(&F.Lua,nullptr,Dir);
        else if (Dir.Type == FWowXmlDirective::EType::FontStringTemplate) F.Frames.RegisterFontStringTemplate(Dir.FontStringDef);
        else if (Dir.Type == FWowXmlDirective::EType::Frame) F.Frames.CreateFrame(Dir.FrameDef);
    }
    TestTrue(TEXT("Default, inherited and explicit XML alignment reach rendered labels"),F.Lua.ExecuteString(TEXT(R"LUA(
        assert(AlignedDefault:GetJustifyH()=='CENTER' and AlignedDefault:GetJustifyV()=='MIDDLE')
        assert(AlignedInherited:GetJustifyH()=='LEFT' and AlignedInherited:GetJustifyV()=='BOTTOM')
        assert(AlignedOverride:GetJustifyH()=='RIGHT' and AlignedOverride:GetJustifyV()=='TOP')
        assert(WatchLine:GetJustifyH()=='LEFT' and WatchLine:GetJustifyV()=='MIDDLE')
        assert(WatchLine:GetHeight()==16 and WatchLine:GetWidth()==160)
        WatchLine:SetTextColor(.75,.61,0,.5)
        local r,g,b,a=WatchLine:GetTextColor()
        assert(math.abs(r-.75)<.0001 and math.abs(g-.61)<.0001 and b==0 and a==.5)
        assert(WatchOverride:GetJustifyH()=='RIGHT' and WatchOverride:GetHeight()==22)
        local plain=AlignedPanel:CreateFontString('AlignedDynamic'); assert(plain:GetJustifyH()=='CENTER')
        local inherited=AlignedPanel:CreateFontString('AlignedDynamicInherited',nil,'AlignedDerived'); assert(inherited:GetJustifyH()=='LEFT' and inherited:GetJustifyV()=='BOTTOM')
        inherited:SetJustifyH('RIGHT'); assert(inherited:GetJustifyH()=='RIGHT')
        local watch=AlignedPanel:CreateFontString('WatchDynamic',nil,'WatchFontTemplate')
        assert(watch:GetJustifyH()=='LEFT' and watch:GetJustifyV()=='MIDDLE' and watch:GetHeight()==16)
        watch:SetPoint('LEFT', AlignedPanel); watch:SetShadowOffset(1,-1); watch:SetText(nil)
        assert(watch:GetWidth()==1 and watch:GetStringWidth()==0)
        watch:SetText('- '); assert(watch:GetWidth()>1 and watch:GetStringWidth()>0)
    )LUA")));
    const auto* WatchText = F.Frames.GetNamedFontString(TEXT("WatchLine"));
    TestTrue(TEXT("Watch title retains the stock display RGB in Slate"), WatchText && WatchText->GetColorAndOpacity().GetSpecifiedColor().ToFColorSRGB() == FColor(191,156,0,128));
    TestTrue(TEXT("A stock trainer header can restore unset subtext colors on hover leave"),
        F.Lua.ExecuteString(TEXT(R"LUA(
            local trainerHeader={}
            WatchLine:SetTextColor(trainerHeader.r,trainerHeader.g,trainerHeader.b)
            local r,g,b,a=WatchLine:GetTextColor()
            assert(r==0 and g==0 and b==0 and a==1)
            WatchLine:SetTextColor(2,-1,'0.5',2)
            r,g,b,a=WatchLine:GetTextColor()
            assert(r==1 and g==0 and b==.5 and a==1)
        )LUA")));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudAnonymousFontColor,"WowUnreal.Hud.AnonymousFontColor",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudAnonymousFontColor::RunTest(const FString&)
{
    FHudFixture F;
    const char* Xml = R"XML(<Ui>
        <Font name="BankColorBase"><Color r="1" g=".82" b="0" a="1"/></Font>
        <Font name="BankColorDerived" inherits="BankColorBase"/>
        <Frame name="BankColorPanel" parent="UIParent">
            <Size x="300" y="200"/><Anchors><Anchor point="CENTER"/></Anchors>
            <Layers><Layer>
                <FontString inherits="BankColorDerived" text="Item Slots"/>
                <FontString inherits="BankColorDerived" text="Bag Slots"/>
                <FontString inherits="BankColorDerived" text="Explicit Color"><Color r=".25" g=".5" b=".75" a="1"/></FontString>
            </Layer></Layers>
        </Frame>
    </Ui>)XML";
    TArray<uint8> Bytes;
    Bytes.Append(reinterpret_cast<const uint8*>(Xml), FCStringAnsi::Strlen(Xml));
    for (const auto& Directive : FWowFrameXmlParser::ParseXml(Bytes, TEXT("BankAnonymousFontFixture")))
    {
        if (Directive.Type == FWowXmlDirective::EType::Font)
            FWowEventSystem::RegisterFontDefinition(&F.Lua, nullptr, Directive);
        else if (Directive.Type == FWowXmlDirective::EType::Frame)
            F.Frames.CreateFrame(Directive.FrameDef);
    }
    const auto Handle = F.Frames.FindFrame(TEXT("BankColorPanel"));
    const auto* Panel = Cast<UCanvasPanel>(F.Frames.GetWidgetForHandle(Handle));
    if (!TestNotNull(TEXT("XML panel is rendered"), Panel)) return false;
    TMap<FString, FLinearColor> Colors;
    for (const auto* Child : Panel->GetAllChildren())
        if (const auto* Label = Cast<UTextBlock>(Child))
            Colors.Add(Label->GetText().ToString(), UWowTextBlock::GetWowTextColor(*Label));
    TestTrue(TEXT("Both anonymous bank-style labels inherit the gold font object color"),
        Colors.FindRef(TEXT("Item Slots")).Equals(FLinearColor(1, .82f, 0, 1)) &&
        Colors.FindRef(TEXT("Bag Slots")).Equals(FLinearColor(1, .82f, 0, 1)));
    TestTrue(TEXT("An explicit region color overrides the inherited anonymous font color"),
        Colors.FindRef(TEXT("Explicit Color")).Equals(FLinearColor(.25f, .5f, .75f, 1)));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudUnitReactions,"WowUnreal.Hud.UnitReactions",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudUnitReactions::RunTest(const FString&)
{
    FString Path; if(!FParse::Value(FCommandLine::Get(),TEXT("wowdata="),Path)) return false;
    FMpqManager Mpq; if(!Mpq.Initialize(Path)) return false; auto& D=FDbcStore::Get();
    if(!D.IsLoaded()) D.LoadAll(Mpq); if(!D.IsDeferredLoaded()) D.LoadDeferred(Mpq);
    FHudFixture F; TStrongObjectPtr<UWowConnectionManager> C(NewObject<UWowConnectionManager>());
    auto& H=C->PacketHandler; auto& E=H.EntityManager; E.LocalPlayerGuid=1;
    auto& P=E.PromoteToTyped(1,WowTypeMask::UNIT|WowTypeMask::PLAYER);
    auto& N=E.PromoteToTyped(0xf130000000000064,WowTypeMask::UNIT);
    auto& Other=E.PromoteToTyped(2,WowTypeMask::UNIT|WowTypeMask::PLAYER);
    P.SetField(UnitField::FACTIONTEMPLATE,1); P.SetField(UnitField::FLAGS,8); P.SetField(UnitField::BYTES_0,1|(1<<8));
    N.SetField(UnitField::FACTIONTEMPLATE,12); Other.SetField(UnitField::FACTIONTEMPLATE,2); Other.SetField(UnitField::FLAGS,8);
    F.Context.EntityManager=&E; F.Context.ConnectionManager=C.Get(); C->SendSetSelection(N.Guid);
    H.Reputations.SetNum(128); const FDbcStore::FFaction* Stormwind=nullptr;
    for(const auto& Row:D.Factions()) if(Row.Id==72) Stormwind=&Row;
    if(!TestNotNull(TEXT("Original Stormwind faction metadata exists"),Stormwind)) return false;
    auto& Rep=H.Reputations[Stormwind->Index]; Rep.Flags=1;
    N.SetField(UnitField::HEALTH,50); N.SetField(UnitField::NPC_FLAGS,2); H.QuestGiverStatuses.Add(N.Guid,8);
    TestEqual(TEXT("Friendly NPC retains its authoritative available quest"),WowMinimapUi::QuestStatus(&F.Context,N),uint8(8));
    Rep.Standing=-6000-Stormwind->BaseFor(1,1);
    TestEqual(TEXT("Hostile standing immediately suppresses a previously available quest"),WowMinimapUi::QuestStatus(&F.Context,N),uint8(0));
    Rep.Standing=0; Rep.Flags|=2;
    TestEqual(TEXT("At War alone does not fabricate hostile NPC standing"),WowMinimapUi::QuestStatus(&F.Context,N),uint8(8));
    Rep.Flags=1; H.ForcedReactions.Add(72,1);
    TestEqual(TEXT("A server-forced hostile faction suppresses a cached quest"),WowMinimapUi::QuestStatus(&F.Context,N),uint8(0));
    H.ForcedReactions.Reset(); H.QuestGiverStatuses.Remove(N.Guid); N.SetField(UnitField::NPC_FLAGS,0);
    TestTrue(TEXT("Original friendly NPC frame is green, self is Friendly, not fabricated Exalted"),F.Lua.ExecuteString(TEXT("assert(UnitReaction('target','player')==5 and UnitReaction('player','player')==5 and UnitIsFriend('player','target') and not UnitCanAttack('player','target'))")));
    TestTrue(TEXT("FrameXML selection colour is green for a friendly NPC"),F.Lua.ExecuteString(TEXT("local r,g,b=UnitSelectionColor('target'); assert(r==0 and g==1 and b==0); assert(UnitPlayerOrPetInParty('target')==nil and UnitPlayerOrPetInRaid('target')==nil)")));
    Rep.Standing=42000-Stormwind->BaseFor(1,1);
    TestTrue(TEXT("NPC standing and player attitude have distinct directions"),WowLuaApi::UnitReactionRank(&F.Context,&N,&P)==8 && WowLuaApi::UnitReactionRank(&F.Context,&P,&N)==5);
    Rep.Flags|=2;
    TestTrue(TEXT("At War changes the player's attitude without fabricating NPC standing"),WowLuaApi::UnitReactionRank(&F.Context,&P,&N)==2 && WowLuaApi::UnitReactionRank(&F.Context,&N,&P)==8 && WowLuaApi::CanUnitAttack(&F.Context,&P,&N));
    H.ForcedReactions.Add(72,1);
    TestTrue(TEXT("Server-forced faction reaction overrides both reputation directions"),WowLuaApi::UnitReactionRank(&F.Context,&N,&P)==1 && WowLuaApi::UnitReactionRank(&F.Context,&P,&N)==1);
    H.ForcedReactions.Reset(); Rep.Flags=1; P.SetField(UnitField::FLAGS_2,4);
    TestEqual(TEXT("Ignore-reputation units use faction-template masks"),WowLuaApi::UnitReactionRank(&F.Context,&N,&P),5);
    P.SetField(UnitField::FLAGS_2,0); Rep.Standing=0;
    N.SetField(UnitField::FACTIONTEMPLATE,121); P.SetField(PlayerField::FLAGS,0x100); H.ForcedReactions.Add(21,8);
    TestTrue(TEXT("Contested guard hostility precedes its forced attitude; player direction retains forced override"),WowLuaApi::UnitReactionRank(&F.Context,&N,&P)==2 && WowLuaApi::UnitReactionRank(&F.Context,&P,&N)==8);
    P.SetField(PlayerField::FLAGS,0); H.ForcedReactions.Reset();
    N.SetField(UnitField::FACTIONTEMPLATE,32);
    TestTrue(TEXT("Neutral Northshire wolves are yellow and remain attackable"),F.Lua.ExecuteString(TEXT("assert(UnitReaction('target','player')==4 and not UnitIsEnemy('player','target') and UnitCanAttack('player','target'))")));
    TestTrue(TEXT("FrameXML selection colour is yellow for a neutral wolf"),F.Lua.ExecuteString(TEXT("local r,g,b=UnitSelectionColor('target'); assert(r==1 and g==1 and b==0)")));
    N.SetField(UnitField::FLAGS,0x100);
    TestFalse(TEXT("PC immunity blocks attack independently from neutral reaction"),WowLuaApi::CanUnitAttack(&F.Context,&P,&N)); N.SetField(UnitField::FLAGS,0);
    N.SetField(UnitField::FACTIONTEMPLATE,14);
    TestEqual(TEXT("Hostile creature faction uses actual enemy mask"),WowLuaApi::UnitReactionRank(&F.Context,&N,&P),2);
    N.SetField(UnitField::FACTIONTEMPLATE,1630); P.SetField(UnitField::FACTIONTEMPLATE,35);
    TestEqual(TEXT("Default hostility applies without a matching group mask"),D.ItemUi().DefaultReaction(1630,35),2);
    P.SetField(UnitField::FACTIONTEMPLATE,1);
    TestTrue(TEXT("Opposing players need PvP eligibility in addition to hostility"),WowLuaApi::UnitReactionRank(&F.Context,&P,&Other)==2 && !WowLuaApi::CanUnitAttack(&F.Context,&P,&Other));
    TestTrue(TEXT("Unflagged opposing player uses the original blue selection colour"),WowLuaApi::UnitSelectionColor(&F.Context,&Other).Equals(FLinearColor(0,0,1,1)));
    Other.SetField(UnitField::BYTES_2,1<<8); TestTrue(TEXT("Flagged opposing player can be attacked"),WowLuaApi::CanUnitAttack(&F.Context,&P,&Other));
    TestTrue(TEXT("One-way PvP eligibility uses the original yellow selection colour"),WowLuaApi::UnitSelectionColor(&F.Context,&Other).Equals(FLinearColor(1,1,0,1)));
    P.SetField(UnitField::BYTES_2,1<<8);
    TestTrue(TEXT("Mutual PvP eligibility uses red"),WowLuaApi::UnitSelectionColor(&F.Context,&Other).Equals(FLinearColor(1,0,0,1)));
    P.SetField(UnitField::BYTES_2,0);
    Other.SetField(UnitField::BYTES_2,9<<8); TestFalse(TEXT("Sanctuary blocks a flagged opponent"),WowLuaApi::CanUnitAttack(&F.Context,&P,&Other));
    Other.SetField(UnitField::FACTIONTEMPLATE,1); Other.SetField(UnitField::BYTES_2,4<<8); P.SetField(UnitField::BYTES_2,4<<8);
    TestTrue(TEXT("FFA permits combat between same-faction players"),WowLuaApi::UnitReactionRank(&F.Context,&P,&Other)==2 && WowLuaApi::CanUnitAttack(&F.Context,&P,&Other));
    FWowGroupMember Member; Member.Guid=2; H.GroupInfo.Members.Add(Member); H.GroupInfo.MemberCount=2;
    TestTrue(TEXT("Player/pet membership APIs return the native numeric-or-nil shape"),F.Lua.ExecuteString(TEXT("assert(UnitPlayerOrPetInParty('party1')==1 and UnitPlayerOrPetInRaid('party1')==nil)")));
    TestEqual(TEXT("Party membership precedes FFA reaction"),WowLuaApi::UnitReactionRank(&F.Context,&P,&Other),5);
    P.SetField(PlayerField::BASE,99); Other.SetField(PlayerField::BASE,99); P.SetField(PlayerField::BASE+8,1); Other.SetField(PlayerField::BASE+8,2);
    TestTrue(TEXT("Opposing duel teams precede party friendship"),WowLuaApi::UnitReactionRank(&F.Context,&P,&Other)==2 && WowLuaApi::CanUnitAttack(&F.Context,&P,&Other));
    auto& Pet=E.PromoteToTyped(0xf140000000000008,WowTypeMask::UNIT); Pet.SetField(UnitField::FLAGS,8); Pet.SetField(UnitField::SUMMONEDBY,1);
    TestEqual(TEXT("Owner and controlled pet are friendly"),WowLuaApi::UnitReactionRank(&F.Context,&P,&Pet),5);
    C->SendSetSelection(N.Guid); N.SetField(UnitField::FACTIONTEMPLATE,12); P.SetField(UnitField::BYTES_2,0); P.SetField(PlayerField::BASE+8,0);
    TestTrue(TEXT("Reaction listener is registered"),F.Lua.ExecuteString(TEXT("ReactionProbe=CreateFrame('Frame'); ReactionProbe:RegisterEvent('UNIT_FACTION'); ReactionProbe:SetScript('OnEvent',function(self,event,unit) if unit=='target' then reactionEvents=(reactionEvents or 0)+1 end end)")));
    WowLuaApi::UpdateUnitReactions(F.Lua.GetState()); H.ForcedReactions.Add(72,2); WowLuaApi::UpdateUnitReactions(F.Lua.GetState()); WowLuaApi::UpdateUnitReactions(F.Lua.GetState());
    TestTrue(TEXT("Changed reputation/force refreshes an existing target once without retargeting"),F.Lua.ExecuteString(TEXT("assert(reactionEvents==1 and UnitReaction('target','player')==2)")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudForcedReactionPackets,"WowUnreal.UI.ForcedReactionPackets",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudForcedReactionPackets::RunTest(const FString&)
{
    FWowPacketHandler H; TArray<uint8> Data;
    const auto U32=[&](uint32 V) {Data.Append(reinterpret_cast<const uint8*>(&V),4);};
    U32(2); U32(72); U32(0); U32(76); U32(7); H.HandlePacket(0x02A5,Data);
    TestTrue(TEXT("Wire reputation ranks are zero-based; Lua reactions are one-based"),H.ForcedReactions.FindRef(72)==1 && H.ForcedReactions.FindRef(76)==8);
    for(int32 N=0;N<Data.Num();++N) {TArray<uint8> Cut(Data.GetData(),N); H.HandlePacket(0x02A5,Cut); TestEqual(TEXT("Every truncated packet preserves complete previous state"),H.ForcedReactions.Num(),2);}
    Data.Add(0); H.HandlePacket(0x02A5,Data); TestEqual(TEXT("Trailing data is rejected"),H.ForcedReactions.Num(),2);
    Data.Reset(); U32(1); U32(72); U32(8); H.HandlePacket(0x02A5,Data); TestEqual(TEXT("Out-of-range rank cannot overwrite reaction"),H.ForcedReactions.FindRef(72),uint8(1));
    Data.Reset(); U32(2); U32(72); U32(1); U32(72); U32(2); H.HandlePacket(0x02A5,Data); TestEqual(TEXT("Duplicate faction rejects the complete replacement"),H.ForcedReactions.Num(),2);
    Data.Reset(); U32(0); H.HandlePacket(0x02A5,Data); TestEqual(TEXT("Empty authoritative list clears overrides"),H.ForcedReactions.Num(),0);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudGroupState,"WowUnreal.Hud.GroupState",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudGroupState::RunTest(const FString&)
{
    FString Path; if(!FParse::Value(FCommandLine::Get(),TEXT("wowdata="),Path)) return false;
    FMpqManager Mpq; if(!Mpq.Initialize(Path)) return false; auto& D=FDbcStore::Get();
    if(!D.IsLoaded()) D.LoadAll(Mpq); if(!D.IsDeferredLoaded()) D.LoadDeferred(Mpq);
    FHudFixture F; TStrongObjectPtr<UWowConnectionManager> C(NewObject<UWowConnectionManager>());
    auto& H=C->PacketHandler; auto& E=H.EntityManager; E.LocalPlayerGuid=1;
    auto& P=E.PromoteToTyped(1,WowTypeMask::UNIT|WowTypeMask::PLAYER); P.SetField(UnitField::BYTES_0,1|(1<<8)); P.SetField(UnitField::LEVEL,20);
    P.SetField(UnitField::HEALTH,449); P.SetField(UnitField::MAXHEALTH,449); P.Movement.Position=FVector(-8895,-88,86);
    H.PlayerNameCache.Add(1,TEXT("Main")); H.PlayerNameCache.Add(2,TEXT("Alpha")); H.PlayerNameCache.Add(3,TEXT("Beta"));
    auto& G=H.GroupInfo; G.RawGroupType=2; G.GroupType=1; G.GroupGuid=123; G.MemberCount=3; G.LeaderGuid=1; G.SelfRoles=2; G.LootMethod=2; G.MasterLooter=2; G.LootThreshold=3;
    FWowGroupMember A; A.Guid=2; A.Name=TEXT("Alpha"); A.Group=0; A.Flags=1; A.Roles=4; A.Status=1; A.Class=8; A.Level=20;
    FWowGroupMember B; B.Guid=3; B.Name=TEXT("Beta"); B.Group=1; B.Flags=2; B.Roles=8; B.Status=1; B.Class=11; B.Level=20; G.Members={A,B};
    for(const auto& M:G.Members)
    {
        auto& S=H.RemoteGroupMembers.FindOrAdd(M.Guid); S.Player.Guid=M.Guid; S.Player.TypeMask=WowTypeMask::UNIT|WowTypeMask::PLAYER;
        S.Player.SetField(UnitField::BYTES_0,1|(uint32(M.Class)<<8)|(1u<<24)); S.Player.SetField(UnitField::LEVEL,20); S.Player.SetField(UnitField::FLAGS,8);
        S.Player.SetField(UnitField::HEALTH,100); S.Player.SetField(UnitField::MAXHEALTH,200); S.Player.SetField(UnitField::POWER2,150); S.Player.SetField(UnitField::MAXPOWER2,1000);
        S.Player.Movement.Position=P.Movement.Position+FVector(M.Guid==2?100:300,0,0); S.HasPosition=true; S.Map=0; S.Zone=12; S.Status=1;
    }
    F.Context.ConnectionManager=C.Get(); F.Context.EntityManager=&E; F.Context.ResolveArea=[]{return 12u;};
    TestTrue(TEXT("Remote party/raid APIs use real snapshots and subgroup identities"),F.Lua.ExecuteString(TEXT(R"LUA(
        assert(GetNumPartyMembers()==1 and GetNumRaidMembers()==3 and GetRealNumPartyMembers()==1)
        assert(GetPartyMember(1)==1 and GetPartyMember(2)==nil and UnitName('party1')=='Alpha')
        assert(select(2,UnitClassBase('party1'))=='MAGE' and UnitClassBase('party4')==nil)
        assert(UnitIsUnit('player','Main') and UnitIsUnit('raid3','Beta') and UnitIsUnit('party1','Alpha'))
        assert(not UnitIsUnit('player',nil) and not UnitIsUnit('missing','missing'))
        assert(UnitInParty('party1')==1 and UnitInParty('raid3')==nil and UnitInRaid('party1')==2)
        assert(UnitPlayerOrPetInParty('party1')==1 and UnitPlayerOrPetInParty('raid3')==nil and UnitPlayerOrPetInRaid('raid3')==1)
        assert(UnitExists('party1') and UnitIsConnected('party1') and not UnitIsVisible('party1') and UnitInRange('party1')==nil)
        assert(UnitHealth('party1')==100 and UnitHealthMax('party1')==200 and UnitPower('party1')==15 and UnitPowerMax('party1')==100 and UnitLevel('party1')==20)
        local tank,heal,dps=UnitGroupRolesAssigned('party1'); assert(tank==nil and heal==1 and dps==nil)
        local name,rank,subgroup,level,class,file,zone,online,dead,role,master,t,h,d=GetRaidRosterInfo(3)
        assert(name=='Beta' and rank==0 and subgroup==2 and level==20 and file=='DRUID' and zone and online==1 and dead==nil and role=='MAINTANK' and master==nil and t==nil and h==nil and d==1)
        assert(select('#',GetRaidRosterInfo(0))==14 and GetRaidRosterInfo(0)==nil)
        local method,party,raid=GetLootMethod(); assert(method=='master' and party==nil and raid==2 and GetLootThreshold()==3)
        assert(GetPartyAssignment('MAINTANK')=='raid3' and GetPartyAssignment('MAINTANK','raid3')==1)
        SetRaidRosterSelection(3); assert(GetRaidRosterSelection()==3)
        FocusObserver=CreateFrame('Frame'); FocusObserver:RegisterEvent('PLAYER_FOCUS_CHANGED'); focusEvents=0; FocusObserver:SetScript('OnEvent',function() focusEvents=focusEvents+1 end)
        FocusUnit('party1'); assert(UnitExists('focus') and UnitGUID('focus')==UnitGUID('party1') and UnitHealth('focus')==100); ClearFocus(); assert(not UnitExists('focus') and focusEvents==2)
        SetMapToCurrentZone(); local x,y=GetPlayerMapPosition('party1'); assert(x>0 and x<1 and y>0 and y<1)
        groupEvents={}; GroupObserver=CreateFrame('Frame'); GroupObserver:RegisterEvent('UNIT_HEALTH'); GroupObserver:RegisterEvent('UNIT_MANA')
        GroupObserver:SetScript('OnEvent',function(self,event,unit) local key=event..unit; groupEvents[key]=(groupEvents[key] or 0)+1 end)
    )LUA")));
    const auto Blips=WowMinimapUi::Blips(&F.Context); TestTrue(TEXT("Unstreamed online group member has a real remote minimap position"),Blips.ContainsByPredicate([](const auto& Dot){return Dot.Guid==2 && Dot.Icon==0;}));
    auto& Pet=H.RemoteGroupMembers[2]; Pet.Pet.Guid=0xf14000000000000a; Pet.Pet.TypeMask=WowTypeMask::UNIT;
    Pet.Pet.SetField(UnitField::HEALTH,7); Pet.Pet.SetField(UnitField::MAXHEALTH,10); Pet.Pet.SetField(UnitField::SUMMONEDBY,2); Pet.PetName=TEXT("RemotePet");
    Pet.Player.SetField(UnitField::SUMMON,uint32(Pet.Pet.Guid)); Pet.Player.SetField(UnitField::SUMMON+1,uint32(Pet.Pet.Guid>>32));
    TestTrue(TEXT("Both remote pet aliases retain the actual pet name and health"),F.Lua.ExecuteString(TEXT("assert(UnitGUID('raidpet2')==UnitGUID('partypet1') and UnitName('raidpet2')=='RemotePet' and UnitHealth('partypet1')==7)")));
    WowLuaApi::UpdateGroupState(F.Lua.GetState()); H.RemoteGroupMembers[2].Player.SetField(UnitField::HEALTH,80); WowLuaApi::UpdateGroupState(F.Lua.GetState()); WowLuaApi::UpdateGroupState(F.Lua.GetState());
    TestTrue(TEXT("Changed health updates both aliases once, and unchanged pulses do not repeat events"),F.Lua.ExecuteString(TEXT("assert(groupEvents.UNIT_HEALTHparty1==2 and groupEvents.UNIT_HEALTHraid2==2 and UnitHealth('party1')==80)")));
    TestTrue(TEXT("Ready-check observer loads"),F.Lua.ExecuteString(TEXT("ReadyObserver=CreateFrame('Frame'); ReadyObserver:RegisterEvent('READY_CHECK_CONFIRM'); ReadyObserver:RegisterEvent('READY_CHECK_FINISHED'); readyReplies={}; ReadyObserver:SetScript('OnEvent',function(self,event,unit,value) if event=='READY_CHECK_CONFIRM' then readyReplies[unit]=value else readyPreempted=unit end end)")));
    H.ReadyCheck.Begin(1); H.ReadyCheck.SetResponse(1,1); H.ReadyCheck.SetResponse(2,1); WowLuaApi::UpdateGroupState(F.Lua.GetState());
    TestTrue(TEXT("Ready-check replies preserve stock numeric flags for every member alias"),F.Lua.ExecuteString(TEXT("assert(readyReplies.party1==1 and readyReplies.raid2==1 and readyReplies.player==1 and GetReadyCheckStatus('Alpha')=='ready')")));
    H.ReadyCheck.EndTimeSeconds=FPlatformTime::Seconds()-1; WowLuaApi::UpdateGroupState(F.Lua.GetState());
    TestTrue(TEXT("Timeout finishes the check without pretending it was superseded"),F.Lua.ExecuteString(TEXT("assert(readyPreempted==false and GetReadyCheckTimeLeft()==0)")));
    H.RemoteGroupMembers[2].Status=0; WowLuaApi::UpdateGroupState(F.Lua.GetState());
    TestTrue(TEXT("Offline transition refreshes health-based connection art without changing identity"),F.Lua.ExecuteString(TEXT("assert(not UnitIsConnected('party1') and UnitName('party1')=='Alpha' and groupEvents.UNIT_HEALTHparty1==3)")));
    G.Members.RemoveAt(0); G.MemberCount=2; ++H.GroupRevision; WowLuaApi::UpdateGroupState(F.Lua.GetState());
    TestTrue(TEXT("Roster selection follows the GUID after preceding member removal"),F.Lua.ExecuteString(TEXT("assert(GetRaidRosterSelection()==2 and UnitName('raid2')=='Beta' and GetNumPartyMembers()==0)")));
    H.ResetGroupState(); WowLuaApi::UpdateGroupState(F.Lua.GetState());
    TestTrue(TEXT("Group destruction clears frame identities and raid selection"),F.Lua.ExecuteString(TEXT("assert(GetNumPartyMembers()==0 and GetNumRaidMembers()==0 and not UnitExists('party1') and GetRaidRosterSelection()==0)")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudQuestGreenRange,"WowUnreal.Hud.QuestGreenRange",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudQuestGreenRange::RunTest(const FString&)
{
    FHudFixture F;
    FWowEntityManager Entities;
    F.Context.EntityManager = &Entities;
    TestTrue(TEXT("No local player has a zero range"), F.Lua.ExecuteString(TEXT("assert(GetQuestGreenRange()==0)")));
    Entities.LocalPlayerGuid = 1;
    auto& Player = Entities.PromoteToTyped(1, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    const struct {int32 Level, Range;} Cases[] = {{4,4}, {9,4}, {10,5}, {39,7}, {40,8}, {50,8}, {59,8}, {80,8}, {100,8}};
    for (const auto& Case : Cases)
    {
        Player.SetField(UnitField::LEVEL, Case.Level);
        TestTrue(FString::Printf(TEXT("Original green range at level %d"), Case.Level),
            F.Lua.ExecuteString(FString::Printf(TEXT("assert(GetQuestGreenRange()==%d)"), Case.Range)));
    }
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudWintergraspInviteDeadline,"WowUnreal.Hud.WintergraspInviteDeadline",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudWintergraspInviteDeadline::RunTest(const FString&)
{
    FHudFixture F;
    TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    F.Context.ConnectionManager = Connection.Get();
    auto& Handler = Connection->PacketHandler;
    TestTrue(TEXT("Empty slot still has a numeric fourth result"), F.Lua.ExecuteString(TEXT(R"LUA(
        assert(select('#', GetWorldPVPQueueStatus(1)) == 4)
        local status, name, id, left = GetWorldPVPQueueStatus(1)
        assert(status == 'none' and name == nil and id == 0 and left == 0)
        assert(select('#', GetWorldPVPQueueStatus(2)) == 0)
    )LUA")));

    Handler.HandlePacket(0x04E4,{1,0,0,0, 101,16,0,0, 1,1,1});
    TestTrue(TEXT("Queued slot has no countdown"), F.Lua.ExecuteString(TEXT(R"LUA(
        local status, _, id, left = GetWorldPVPQueueStatus(1)
        assert(status == 'queued' and id == 1 and left == 0)
    )LUA")));

    Handler.HandlePacket(0x0209,{0,179,63,113, 1, 0,0,0,0}); // Server Unix time 1900000000
    Handler.HandlePacket(0x04DE,{1,0,0,0, 101,16,0,0, 25,179,63,113}); // Expiry 1900000025
    const double Received = Handler.AccountDataTimes.ReceivedAt;
    TestEqual(TEXT("Server clock advances from the packet's receipt"), Handler.AccountDataTimes.UnixTimeAt(Received + 3.5), int64(1900000003));
    Handler.HandlePacket(0x0209,{1,179,63,113, 1, 1,0,0,0}); // Invalid, timestamp for mask bit 0 missing
    TestEqual(TEXT("Truncated account data cannot replace the clock sample"), Handler.AccountDataTimes.ReceivedAt, Received);
    TestEqual(TEXT("Truncated account data preserves server seconds"), Handler.AccountDataTimes.ServerTime, 1900000000u);
    TestTrue(TEXT("Entry timer uses absolute expiry and synchronized server seconds"), F.Lua.ExecuteString(TEXT(R"LUA(
        local status, _, id, left = GetWorldPVPQueueStatus(1)
        assert(status == 'confirm' and id == 1 and left >= 24 and left <= 25, tostring(left))
    )LUA")));

    Handler.AccountDataTimes.ReceivedAt -= 3;
    TestTrue(TEXT("Timer decreases without another network packet"), F.Lua.ExecuteString(TEXT(R"LUA(
        local left = select(4, GetWorldPVPQueueStatus(1))
        assert(left >= 20 and left <= 22, tostring(left))
    )LUA")));
    Handler.AccountDataTimes.ReceivedAt -= 25;
    TestTrue(TEXT("Expired invitation returns a signed countdown"), F.Lua.ExecuteString(TEXT(R"LUA(
        local left = select(4, GetWorldPVPQueueStatus(1))
        assert(left <= -3, tostring(left))
    )LUA")));
    Handler.HandlePacket(0x04E0,{1,0,0,0, 1,1,0});
    TestTrue(TEXT("Entry clears the pending countdown"), F.Lua.ExecuteString(TEXT(R"LUA(
        local status, _, id, left = GetWorldPVPQueueStatus(1)
        assert(status == 'none' and id == 0 and left == 0)
    )LUA")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudZoneMinimapScale, "WowUnreal.Hud.ZoneMinimapScale",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FHudZoneMinimapScale::RunTest(const FString&)
{
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsLoaded())
    {
        FString Path;
        FMpqManager Mpq;
        if (!TestTrue(TEXT("Open the original Map.dbc archive"),
            FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Path) && Mpq.Initialize(Path))) return false;
        Dbc.LoadAll(Mpq);
    }
    FHudFixture F;
    TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    F.Context.ConnectionManager = Connection.Get();
    auto& Queue = Connection->PacketHandler.Pvp.Queues[0];
    Queue.Map = 529;
    Queue.Status = 2;
    TestTrue(TEXT("A pending Arathi Basin invite leaves the world minimap at the original 1.0 scale"),
        F.Lua.ExecuteString(TEXT("assert(GetBattlefieldMapIconScale()==1)")));
    Queue.Status = 3;
    TestTrue(TEXT("Active Arathi Basin derives its 1.25 scale from the original Map.dbc"),
        F.Lua.ExecuteString(TEXT("assert(GetBattlefieldMapIconScale()==1.25)")));
    Queue.Map = 489;
    TestTrue(TEXT("Active Warsong Gulch uses its independent 1.0 scale"),
        F.Lua.ExecuteString(TEXT("assert(GetBattlefieldMapIconScale()==1)")));
    Queue.Map = MAX_uint32;
    TestTrue(TEXT("An unknown active map uses the original fallback"),
        F.Lua.ExecuteString(TEXT("assert(GetBattlefieldMapIconScale()==1)")));
    Queue.Status = 0;
    return TestTrue(TEXT("Leaving the battlefield restores the outdoor scale"),
        F.Lua.ExecuteString(TEXT("assert(GetBattlefieldMapIconScale()==1)")));
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudPvpState,"WowUnreal.Hud.PvpState",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudPvpState::RunTest(const FString&)
{
    FHudFixture F; TStrongObjectPtr<UWowConnectionManager> C(NewObject<UWowConnectionManager>()); auto& H=C->PacketHandler;
    const FString Xml=TEXT("<Ui><Button name='PvpRow'><Size x='295' y='16'/><Frames><Frame parentKey='status'><Size x='16' y='16'/><Layers><Layer><Texture parentKey='texture'/></Layer></Layers></Frame></Frames><Scripts><OnLoad>assert(self.status and self.status.texture and self.status:GetName()==nil); PvpParentKeyReady=true</OnLoad></Scripts></Button></Ui>");
    const FTCHARToUTF8 Utf8(*Xml); TArray<uint8> Bytes; Bytes.Append(reinterpret_cast<const uint8*>(Utf8.Get()),Utf8.Length()); const auto Definitions=FWowFrameXmlParser::ParseXml(Bytes,TEXT("PvpRow"));
    if(!TestEqual(TEXT("Original anonymous status child parses"),Definitions.Num(),1)) return false;
    F.Frames.CreateFrame(Definitions[0].FrameDef); TestTrue(TEXT("Anonymous parentKey frames and their nested texture exist before the row OnLoad"),F.Lua.ExecuteString(TEXT("assert(PvpParentKeyReady and PvpRow.status.texture:GetParent()==PvpRow.status)")));
    TestTrue(TEXT("Secure unit buttons resolve wildcard action attributes and plain unit fallbacks"),F.Lua.ExecuteString(TEXT("PvpRow:SetAttribute('*type1','target'); PvpRow:SetAttribute('unit','arena1'); assert(PvpRow:GetAttribute('','type','1')=='target' and PvpRow:GetAttribute('','unit','1')=='arena1'); PvpRow:SetAttribute('shift-type1','focus'); assert(PvpRow:GetAttribute('shift-','type','1')=='focus'); PvpRow:SetAttribute('shift-type1',false); assert(PvpRow:GetAttribute('shift-','type','1')==false and PvpRow:GetAttribute('missing')==nil)")));
    TestTrue(TEXT("Create an original-style wheel-only overlay above a list button"),F.Lua.ExecuteString(TEXT("PvpClickable=CreateFrame('Button','PvpClickable',UIParent); PvpClickable:SetSize(200,60); PvpClickable:SetPoint('CENTER'); PvpClickable:SetFrameLevel(10); PvpWheelOverlay=CreateFrame('ScrollFrame','PvpWheelOverlay',UIParent); PvpWheelOverlay:SetSize(200,60); PvpWheelOverlay:SetPoint('CENTER'); PvpWheelOverlay:SetFrameLevel(11); PvpWheelOverlay:EnableMouseWheel(true); PvpWheelOverlay:SetScript('OnMouseWheel',function(self,delta) PvpWheelDelta=delta end)")));
    F.Frames.RefreshLayout(); const auto Rect=F.Frames.GetLayoutRect(F.Frames.FindFrame(TEXT("PvpClickable"))); const float X=(Rect.X+20)*F.Frames.GetScreenScale(),Y=(Rect.Y+20)*F.Frames.GetScreenScale();
    TestEqual(TEXT("Wheel-only overlays do not steal clicks from list buttons"),F.Frames.HitTestFrames(X,Y),F.Frames.FindFrame(TEXT("PvpClickable")));
    const int64 Wheel=F.Frames.HitTestFrames(X,Y,true); TestEqual(TEXT("The same rectangle still receives wheel input"),Wheel,F.Frames.FindFrame(TEXT("PvpWheelOverlay")));
    F.Frames.DispatchMouseWheel(Wheel,-1); TestTrue(TEXT("Wheel callback receives the real numeric delta"),F.Lua.ExecuteString(TEXT("assert(PvpWheelDelta==-1); PvpClickable:Hide(); PvpWheelOverlay:Hide()")));
    F.Context.ConnectionManager=C.Get(); F.Context.EntityManager=&H.EntityManager; H.EntityManager.LocalPlayerGuid=1;
    auto& P=H.EntityManager.PromoteToTyped(1,WowTypeMask::OBJECT|WowTypeMask::UNIT|WowTypeMask::PLAYER);
    P.SetField(UnitField::END+0x435,7|(3u<<16)); P.SetField(UnitField::END+0x436,123); P.SetField(UnitField::END+0x437,99); P.SetField(UnitField::END+0x438,444); P.SetField(UnitField::END+0x469,321); P.SetField(UnitField::END+0x46A,654);
    H.Pvp.Queues[0].Type=2; H.Pvp.Queues[0].Status=1; H.Pvp.Queues[0].Elapsed=1200; H.Pvp.Queues[0].At=FPlatformTime::Seconds(); H.Pvp.Queues[0].Wait=40000;
    TestTrue(TEXT("Honor tuples use actual player fields and queued time uses the receipt clock"),F.Lua.ExecuteString(TEXT(R"LUA(
        local hk,honor=GetPVPSessionStats(); assert(hk==7 and honor==123)
        hk,honor=GetPVPYesterdayStats(); assert(hk==3 and honor==99)
        assert(GetPVPLifetimeStats()==444 and GetHonorCurrency()==321 and GetArenaCurrency()==654)
        assert(GetBattlefieldStatus(1)=='queued' and GetBattlefieldStatus(2)=='none')
        assert(GetBattlefieldEstimatedWaitTime(1)==40000 and GetBattlefieldTimeWaited(1)>=1200)
        assert(GetBattlefieldWinner()==nil and GetWorldPVPQueueStatus(1)=='none')
    )LUA")));
    TestTrue(TEXT("Watch the stock queue-index event contract"),F.Lua.ExecuteString(TEXT("PvpQueueEvents={}; PvpQueueWatch=CreateFrame('Frame'); PvpQueueWatch:RegisterEvent('UPDATE_BATTLEFIELD_STATUS'); PvpQueueWatch:SetScript('OnEvent',function(self,event,index) assert(type(index)=='number' and index>=1 and index<=3); PvpQueueEvents[index]=true end)")));
    WowLuaApi::UpdatePvpState(F.Lua.GetState());
    TestTrue(TEXT("All queue status notifications carry a numeric one-based index for invitation popups"),F.Lua.ExecuteString(TEXT("assert(PvpQueueEvents[1] and PvpQueueEvents[2] and PvpQueueEvents[3]); PvpQueueWatch:UnregisterAllEvents()")));
    TestTrue(TEXT("Arena frame defaults and stock named CVar notifications are functional"),F.Lua.ExecuteString(TEXT("assert(GetCVarDefault('showArenaEnemyFrames')=='1' and GetCVarDefault('showArenaEnemyCastbar')=='1'); ArenaCvarWatch=CreateFrame('Frame'); ArenaCvarWatch:RegisterEvent('CVAR_UPDATE'); ArenaCvarWatch:SetScript('OnEvent',function(self,event,name,value) ArenaCvarEvent=name; ArenaCvarValue=value end); SetCVar('showArenaEnemyFrames',0,'SHOW_ARENA_ENEMY_FRAMES_TEXT'); assert(ArenaCvarEvent=='SHOW_ARENA_ENEMY_FRAMES_TEXT' and ArenaCvarValue=='0'); SetCVar('showArenaEnemyFrames',1,'SHOW_ARENA_ENEMY_FRAMES_TEXT'); assert(ArenaCvarValue=='1'); ArenaCvarWatch:UnregisterAllEvents()")));
    H.Pvp.Winner=0; H.Pvp.ScoreArena=true; H.Pvp.Scores.Add({42,3,0,0,0,456,789,1,{}}); H.PlayerNameCache.Add(42,TEXT("Enemy")); H.PlayerIdentities.Add(42,{2,0,1,TEXT("")});
    TestTrue(TEXT("Winner zero remains a winner, arena faction filtering preserves actual score rows"),F.Lua.ExecuteString(TEXT(R"LUA(
        LOCALIZED_CLASS_NAMES_MALE={WARRIOR='Warrior'}
        assert(GetBattlefieldWinner()==0 and GetNumBattlefieldScores()==1)
        local name,kb,hk,deaths,honor,faction,rank,race,class,token,damage,healing=GetBattlefieldScore(1)
        assert(name=='Enemy' and kb==3 and faction==1 and class=='Warrior' and token=='WARRIOR' and damage==456 and healing==789)
        SetBattlefieldScoreFaction(0); assert(GetNumBattlefieldScores()==0)
        SetBattlefieldScoreFaction(1); assert(GetNumBattlefieldScores()==1)
        SetBattlefieldScoreFaction(nil); assert(GetNumBattlefieldScores()==1)
    )LUA")));
    F.Context.ArenaOpponents={42}; auto& Enemy=H.EntityManager.PromoteToTyped(42,WowTypeMask::OBJECT|WowTypeMask::UNIT|WowTypeMask::PLAYER); Enemy.SetField(UnitField::BYTES_0,2|(1u<<8)|(1u<<24)); Enemy.SetField(UnitField::HEALTH,123); Enemy.SetField(UnitField::MAXHEALTH,456);
    TestTrue(TEXT("Absent arena slots and pets have nil GUIDs instead of a truthy zero string"),F.Lua.ExecuteString(TEXT("assert(UnitGUID('arena1')=='0x000000000000002A' and UnitGUID('arena2')==nil and UnitGUID('arenapet1')==nil)")));
    Enemy.SetField(UnitField::LEVEL,80);
    TestTrue(TEXT("Unit tooltips expose real names/tokens and replace old owner anchors"),F.Lua.ExecuteString(TEXT("ArenaTooltip=CreateFrame('GameTooltip','ArenaTooltip',UIParent); ArenaTooltip:SetOwner(PvpRow,'ANCHOR_RIGHT'); ArenaTooltip:SetOwner(UIParent,'ANCHOR_NONE'); ArenaTooltip:SetPoint('BOTTOMRIGHT',UIParent,'BOTTOMRIGHT',-13,13); assert(ArenaTooltip:SetUnit('arena1') and ArenaTooltip:IsVisible()); local name,unit=ArenaTooltip:GetUnit(); assert(name=='Enemy' and unit=='arena1' and ArenaTooltip:NumLines()>=2 and ArenaTooltip:GetWidth()<400); assert(ArenaTooltipTextLeft1:GetText()=='Enemy'); ArenaTooltip:FadeOut(); assert(not ArenaTooltip:IsVisible() and not ArenaTooltip:IsOwned(UIParent) and ArenaTooltip:GetOwner()==nil); ArenaTooltip:SetOwner(UIParent,'ANCHOR_NONE'); assert(not ArenaTooltip:SetUnit('arena5') and not ArenaTooltip:IsVisible() and ArenaTooltip:GetUnit()==nil and not ArenaTooltip:IsOwned(UIParent))")));
    TestTrue(TEXT("Tooltip unit identity uses the displayed GUID and clears with its content"),F.Lua.ExecuteString(TEXT("assert(ArenaTooltip:SetUnit('arena1') and ArenaTooltip:IsUnit('arena1') and not ArenaTooltip:IsUnit('player')); ArenaTooltip:ClearLines(); assert(not ArenaTooltip:IsUnit('arena1')); ArenaTooltip:Hide()")));
    TestTrue(TEXT("Arena tokens resolve real opponent health and identity"),F.Lua.ExecuteString(TEXT("assert(GetNumArenaOpponents()==1 and UnitName('arena1')=='Enemy' and UnitHealth('arena1')==123); ArenaHealthWatch=CreateFrame('Frame'); ArenaHealthWatch:RegisterEvent('UNIT_HEALTH'); ArenaHealthWatch:RegisterEvent('UNIT_RAGE'); ArenaHealthWatch:SetScript('OnEvent',function(self,event,unit) if unit=='arena1' then ArenaHealth=UnitHealth(unit) end end)")));
    WowLuaApi::UpdateGroupState(F.Lua.GetState()); TestTrue(TEXT("Arena frames receive initial unit health events"),F.Lua.ExecuteString(TEXT("assert(ArenaHealth==123)")));
    Enemy.SetField(UnitField::HEALTH,99); WowLuaApi::UpdateGroupState(F.Lua.GetState()); TestTrue(TEXT("Subsequent opponent damage updates the live arena frame"),F.Lua.ExecuteString(TEXT("assert(ArenaHealth==99)")));
    H.ResetPvpState(); TestTrue(TEXT("Session reset exposes no stale score or winner"),F.Lua.ExecuteString(TEXT("assert(GetNumBattlefieldScores()==0 and GetBattlefieldWinner()==nil and GetBattlefieldStatus(1)=='none')")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudPlayerFlagNotification, "WowUnreal.Hud.PlayerFlagNotification",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FHudPlayerFlagNotification::RunTest(const FString&)
{
    TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& Entities = Connection->PacketHandler.EntityManager;
    Entities.LocalPlayerGuid = 1;
    auto& Player = Entities.PromoteToTyped(1, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    FHudFixture F;
    F.Context.ConnectionManager = Connection.Get();
    F.Context.EntityManager = &Entities;
    constexpr uint32 Timer = 0x40000;
    Player.SetField(PlayerField::FLAGS, Timer);
    WowLuaApi::UpdatePvpState(F.Lua.GetState());
    if (!TestTrue(TEXT("Observe the original player unit signal"), F.Lua.ExecuteString(TEXT(R"LUA(
        QAPresenceEvents = {}
        local observer = CreateFrame("Frame")
        observer:RegisterEvent("PLAYER_FLAGS_CHANGED")
        observer:SetScript("OnEvent", function(_, _, unit, ...)
            assert(unit == "player" and select("#", ...) == 0)
            QAPresenceEvents[#QAPresenceEvents + 1] = {
                UnitIsAFK(unit) or false, UnitIsDND(unit) or false
            }
        end)
        QAPvpTimer = GetPVPTimer()
        assert(QAPvpTimer > 1000)
    )LUA")))) return false;

    Player.SetField(PlayerField::FLAGS, Timer | 0x02);
    WowLuaApi::UpdatePvpState(F.Lua.GetState());
    WowLuaApi::UpdatePvpState(F.Lua.GetState());
    TestTrue(TEXT("A single AFK transition emits one unit event without restarting the active PvP timer"),
        F.Lua.ExecuteString(TEXT("assert(#QAPresenceEvents == 1 and QAPresenceEvents[1][1] == 1 and not QAPresenceEvents[1][2] and GetPVPTimer() <= QAPvpTimer)")));

    Player.SetField(PlayerField::FLAGS, Timer | 0x04);
    WowLuaApi::UpdatePvpState(F.Lua.GetState());
    TestTrue(TEXT("A single snapshot switches directly from AFK to DND"),
        F.Lua.ExecuteString(TEXT("assert(#QAPresenceEvents == 2 and not QAPresenceEvents[2][1] and QAPresenceEvents[2][2] == 1 and GetPVPTimer() <= QAPvpTimer)")));

    Player.SetField(PlayerField::FLAGS, Timer);
    WowLuaApi::UpdatePvpState(F.Lua.GetState());
    return TestTrue(TEXT("Clearing DND emits one event without altering the PvP state"),
        F.Lua.ExecuteString(TEXT("assert(#QAPresenceEvents == 3 and not QAPresenceEvents[3][1] and not QAPresenceEvents[3][2] and GetPVPTimer() <= QAPvpTimer)")));
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudPvpSorting, "WowUnreal.Hud.PvpSorting",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FHudPvpSorting::RunTest(const FString&)
{
    FString DataPath;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open the original PvP scripts"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath) && Mpq.Initialize(DataPath))) return false;

    FHudFixture F;
    TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& Packets = Connection->PacketHandler;
    F.Context.ConnectionManager = Connection.Get();
    F.Context.EntityManager = &Packets.EntityManager;
    Packets.EntityManager.LocalPlayerGuid = 1;
    auto& Player = Packets.EntityManager.PromoteToTyped(1, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Player.SetField(UnitField::BYTES_0, 1u | (1u << 8));
    Player.SetField(UnitField::LEVEL, 80);
    Player.SetField(UnitField::END + 0x454, 101);
    const auto ReadStock = [&Mpq](const TCHAR* Path)
    {
        TArray<uint8> Bytes;
        if (!Mpq.ReadFile(Path, Bytes)) return FString();
        Bytes.Add(0);
        return FString(UTF8_TO_TCHAR(reinterpret_cast<const char*>(Bytes.GetData())));
    };
    const auto InstallHeaderClick = [&](const TCHAR* Path, const TCHAR* Call, const TCHAR* Callback)
    {
        const FString Xml = ReadStock(Path);
        const int32 At = Xml.Find(Call, ESearchCase::CaseSensitive);
        if (At == INDEX_NONE) return false;
        const int32 Begin = Xml.Find(TEXT("<OnClick>"), ESearchCase::CaseSensitive, ESearchDir::FromEnd, At);
        const int32 End = Xml.Find(TEXT("</OnClick>"), ESearchCase::CaseSensitive, ESearchDir::FromStart, At);
        return Begin != INDEX_NONE && End != INDEX_NONE && F.Lua.ExecuteString(FString::Printf(
            TEXT("function %s(self)\n%s\nend"), Callback, *Xml.Mid(Begin + 9, End - Begin - 9)));
    };
    const auto InstallSegment = [&](const TCHAR* Path, const TCHAR* First, const TCHAR* Last, bool bMenuBranch = false)
    {
        const FString Script = ReadStock(Path);
        const int32 Start = Script.Find(First, ESearchCase::CaseSensitive);
        if (Start == INDEX_NONE) return false;
        const int32 End = Script.Find(Last, ESearchCase::CaseSensitive, ESearchDir::FromStart, Start);
        if (End == INDEX_NONE || End <= Start) return false;
        const FString Segment = Script.Mid(Start, End - Start);
        return F.Lua.ExecuteString(bMenuBranch
            ? FString(TEXT("function QAArenaPopup(button, name)\n")) + Segment.Mid(4) + TEXT("\nend\nend")
            : Segment);
    };

    if (!TestTrue(TEXT("Load the actual XML column handlers and stock roster action code"),
        F.Lua.ExecuteString(TEXT("StaticPopupDialogs={}")) &&
        InstallHeaderClick(TEXT("Interface\\FrameXML\\WorldStateFrame.xml"), TEXT("SortBattlefieldScoreData(self.sortType);"), TEXT("QABattlefieldColumn")) &&
        InstallHeaderClick(TEXT("Interface\\FrameXML\\PVPFrameTemplates.xml"), TEXT("SortArenaTeamRoster(self.sortType);"), TEXT("QAArenaColumn")) &&
        InstallSegment(TEXT("Interface\\FrameXML\\PVPFrame.lua"), TEXT("function PVPTeamDetailsButton_OnClick("), TEXT("function PVPDropDown_Initialize(")) &&
        InstallSegment(TEXT("Interface\\FrameXML\\UnitPopup.lua"), TEXT("elseif ( button == \"TEAM_PROMOTE\" ) then"), TEXT("elseif ( button == \"TEAM_LEAVE\" ) then"), true) &&
        InstallSegment(TEXT("Interface\\FrameXML\\StaticPopup.lua"), TEXT("StaticPopupDialogs[\"CONFIRM_TEAM_PROMOTE\"] ="), TEXT("StaticPopupDialogs[\"HELP_TICKET_QUEUE_DISABLED\"] =")))) return false;

    const auto Append = [](TArray<uint8>& Data, auto Value)
    {
        Data.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value));
    };
    const auto WriteName = [](TArray<uint8>& Data, const TCHAR* Name)
    {
        const FTCHARToUTF8 Bytes(Name);
        Data.Append(reinterpret_cast<const uint8*>(Bytes.Get()), Bytes.Length() + 1);
    };
    const auto NameReply = [&](uint8 Guid, const TCHAR* Name, uint8 Race, uint8 Class)
    {
        TArray<uint8> Reply = {1, Guid, 0}; // One-byte packed GUID and a successful lookup.
        WriteName(Reply, Name);
        Reply.Append({0, Race, 0, Class, 0});
        Packets.HandlePacket(0x0051, Reply);
    };
    struct FScoreRow { uint64 Guid; uint32 Blows, Damage, Objective; };
    const auto DeliverScores = [&](const TArray<FScoreRow>& Rows)
    {
        TArray<uint8> Data = {0, 0}; // Battleground, no final winner.
        Append(Data, uint32(Rows.Num()));
        for (const auto& Row : Rows)
        {
            Append(Data, Row.Guid);
            Append(Data, Row.Blows);
            Append(Data, 4u); // Honorable kills.
            Append(Data, 2u); // Deaths.
            Append(Data, 20u); // Bonus honor.
            Append(Data, Row.Damage);
            Append(Data, 0u); // Healing.
            Append(Data, 1u); // One objective.
            Append(Data, Row.Objective);
        }
        Packets.HandlePacket(0x02E0, Data);
        WowLuaApi::UpdatePvpState(F.Lua.GetState());
    };
    struct FMember { uint64 Guid; const TCHAR* Name; uint32 Rating, Played, SeasonPlayed; bool bOnline; };
    const auto DeliverRoster = [&](uint32 Team, const TArray<FMember>& Members)
    {
        TArray<uint8> Data;
        Append(Data, Team);
        Append(Data, uint8(0)); // No extended member fields.
        Append(Data, uint32(Members.Num()));
        Append(Data, 2u); // 2v2.
        for (const auto& Member : Members)
        {
            Append(Data, Member.Guid);
            Append(Data, uint8(Member.bOnline));
            WriteName(Data, Member.Name);
            Append(Data, 1u); // Non-captain.
            Append(Data, uint8(80));
            Append(Data, uint8(1)); // Warrior.
            Append(Data, Member.Played);
            Append(Data, 1u);
            Append(Data, Member.SeasonPlayed);
            Append(Data, 1u);
            Append(Data, Member.Rating);
        }
        Packets.HandlePacket(0x034E, Data);
        WowLuaApi::UpdatePvpState(F.Lua.GetState());
    };
    if (!TestTrue(TEXT("Listen for the original notifications and capture the original arena dialog arguments"),
        F.Lua.ExecuteString(TEXT(R"LUA(
        QAScores, QARoster = 0, 0
        local listener=CreateFrame('Frame',nil,UIParent)
        listener:RegisterEvent('UPDATE_BATTLEFIELD_SCORE')
        listener:RegisterEvent('ARENA_TEAM_ROSTER_UPDATE')
        listener:SetScript('OnEvent',function(_,event)
            if event=='UPDATE_BATTLEFIELD_SCORE' then
                QAScores=QAScores+1
                if QAWatchScores then
                    QAPaintedScores={}
                    for i=1,GetNumBattlefieldScores() do
                        local name,_,_,_,_,faction,_,_,_,class=GetBattlefieldScore(i)
                        QAPaintedScores[i]={name,faction,class}
                    end
                end
            else
                QARoster=QARoster+1
            end
        end)
        PVPTeamDetails={team=1}
        PVPTeamDetails_Update=function() end
        GetArenaTeam=function() return 'QA Team' end
        StaticPopup_Show=function(token,name)
            QAConfirm={which=token,name=name}
            return QAConfirm
        end
        PVPFrame_ShowDropdown=function(name) QAArenaPopup('TEAM_KICK',name) end
        ArenaTeamUninviteByName=function(slot,name) QAAction={slot,name} end
    )LUA")))) return false;

    NameReply(41, TEXT("Zed"), 1, 1);
    NameReply(42, TEXT("Alba"), 1, 8);
    NameReply(43, TEXT("Grom"), 2, 1);
    DeliverScores({{41, 2, 50, 9}, {43, 9, 100, 1}, {42, 2, 50, 2}});
    TestTrue(TEXT("Battleground header clicks retain the tab and the prior comparator for tied damage"),
        F.Lua.ExecuteString(TEXT(R"LUA(
        assert(GetNumBattlefieldScores()==3 and GetBattlefieldScore(1)=='Grom' and GetBattlefieldScore(2)=='Alba')
        local before=QAScores
        SetBattlefieldScoreFaction(1)
        assert(QAScores==before+1 and GetNumBattlefieldScores()==2)
        QABattlefieldColumn({sortType='name'})
        assert(GetBattlefieldScore(1)=='Alba')
        QABattlefieldColumn({sortType='name'})
        assert(GetBattlefieldScore(1)=='Zed')
        QABattlefieldColumn({sortType='damage'})
        assert(QAScores==before+4 and GetBattlefieldScore(1)=='Zed' and GetBattlefieldStatData(1,1)==9)
    )LUA")));
    DeliverScores({{43, 12, 200, 1}, {42, 2, 75, 2}, {41, 2, 50, 9}});
    TestTrue(TEXT("Replacing the score packet retains faction and sort; objectives follow their sorted row"),
        F.Lua.ExecuteString(TEXT(R"LUA(
        assert(GetNumBattlefieldScores()==2 and GetBattlefieldScore(1)=='Alba' and GetBattlefieldStatData(1,1)==2)
        QABattlefieldColumn({sortType='stat1'})
        assert(GetBattlefieldScore(1)=='Zed' and GetBattlefieldStatData(1,1)==9)
        local before=QAScores
        QABattlefieldColumn({sortType='stat9'})
        assert(QAScores==before and GetBattlefieldScore(1)=='Zed')
        assert(GetBattlefieldScore(0)==nil and GetBattlefieldStatData(1,0)==nil and not pcall(SortBattlefieldScoreData))
    )LUA")));
    TestEqual(TEXT("UI sorting keeps the battleground packet order intact"), Packets.Pvp.Scores[0].Guid, uint64(43));

    auto& Opponent = Packets.EntityManager.PromoteToTyped(43, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Opponent.SetField(UnitField::BYTES_0, 2u | (1u << 8)); // Orc warrior, matching the cached identity.
    const uint32 ScoreRevision = Packets.Pvp.ScoreRevision;
    TestTrue(TEXT("Watch the stock score event with Name descending before the identity update"),
        F.Lua.ExecuteString(TEXT(R"LUA(
        SetBattlefieldScoreFaction()
        QABattlefieldColumn({sortType='name'})
        assert(GetNumBattlefieldScores()==3 and GetBattlefieldScore(1)=='Zed')
        QAWatchScores, QABefore = true, QAScores
    )LUA")));
    NameReply(42, TEXT("Zora"), 1, 8);
    WowLuaApi::UpdatePvpState(F.Lua.GetState());
    TestTrue(TEXT("A name reply for an existing GUID resorts rows and refreshes the UI without a score packet"),
        F.Lua.ExecuteString(TEXT(R"LUA(
        assert(QAScores==QABefore+1 and #QAPaintedScores==3)
        assert(QAPaintedScores[1][1]=='Zora' and QAPaintedScores[2][1]=='Zed' and GetBattlefieldScore(1)=='Zora')
        QABefore=QAScores
    )LUA")));
    NameReply(42, TEXT("Zora"), 1, 8);
    NameReply(44, TEXT("Other"), 1, 1);
    WowLuaApi::UpdatePvpState(F.Lua.GetState());
    TestTrue(TEXT("Repeated and unrelated name replies leave the scoreboard unchanged"),
        F.Lua.ExecuteString(TEXT(R"LUA(
        assert(QAScores==QABefore)
        SetBattlefieldScoreFaction(1)
        QABattlefieldColumn({sortType='class'})
        assert(GetNumBattlefieldScores()==2 and GetBattlefieldScore(1)=='Zora')
        QABefore=QAScores
    )LUA")));

    NameReply(42, TEXT("Zora"), 2, 8); // Cached race moves Zora out of the selected faction.
    Opponent.SetField(UnitField::BYTES_0, 1u | (9u << 8)); // Live fields move Grom in as a human warlock.
    WowLuaApi::UpdatePvpState(F.Lua.GetState());
    TestTrue(TEXT("A cached race and live player fields update the faction filter in the same score snapshot"),
        F.Lua.ExecuteString(TEXT(R"LUA(
        assert(QAScores==QABefore+1 and #QAPaintedScores==2)
        assert(QAPaintedScores[1][1]=='Grom' and QAPaintedScores[1][2]==1 and QAPaintedScores[1][3]=='WARLOCK')
        assert(QAPaintedScores[2][1]=='Zed' and GetNumBattlefieldScores()==2)
        QABefore=QAScores
    )LUA")));
    Opponent.SetField(UnitField::BYTES_0, 1u | (1u << 8));
    WowLuaApi::UpdatePvpState(F.Lua.GetState());
    WowLuaApi::UpdatePvpState(F.Lua.GetState());
    TestTrue(TEXT("A class-only update restores the previous Name key for tied classes and emits one event"),
        F.Lua.ExecuteString(TEXT(R"LUA(
        assert(QAScores==QABefore+1 and #QAPaintedScores==2)
        assert(QAPaintedScores[1][1]=='Zed' and QAPaintedScores[2][1]=='Grom' and QAPaintedScores[2][3]=='WARRIOR')
        QAWatchScores=false
    )LUA")));
    TestEqual(TEXT("Identity updates leave the server score revision unchanged"), Packets.Pvp.ScoreRevision, ScoreRevision);

    DeliverScores({});
    TestTrue(TEXT("An empty scoreboard clears the sorted view"),
        F.Lua.ExecuteString(TEXT("assert(GetNumBattlefieldScores()==0 and GetBattlefieldScore(1)==nil)")));

    DeliverRoster(101, {{41,TEXT("Zed"),1400,3,14,true}, {42,TEXT("Alba"),1500,5,20,false}, {43,TEXT("Grom"),1500,2,16,true}});
    TestTrue(TEXT("The stock Name click reverses the initial sort and the selected member retains identity"),
        F.Lua.ExecuteString(TEXT(R"LUA(
        assert(GetNumArenaTeamMembers(1)==3 and GetArenaTeamRosterInfo(1,1)=='Alba')
        PVPTeamDetailsButton_OnClick({teamIndex=1},'LeftButton')
        local before=QARoster
        QAArenaColumn({sortType='name'})
        assert(QARoster==before+1 and GetArenaTeamRosterInfo(1,1)=='Zed' and GetArenaTeamRosterSelection(1)==3)
        PVPTeamDetailsButton_OnClick({teamIndex=3},'RightButton')
        assert(QAConfirm.which=='CONFIRM_TEAM_KICK' and QAConfirm.data==1 and QAConfirm.data2=='Alba')
        QAArenaColumn({sortType='rating'})
        assert(GetArenaTeamRosterInfo(1,1)=='Grom' and GetArenaTeamRosterSelection(1)==2)
    )LUA")));
    DeliverRoster(101, {{43,TEXT("Grom"),1500,2,16,true}, {41,TEXT("Zed"),1400,3,14,true}, {42,TEXT("Alba"),1600,5,20,true}});
    TestTrue(TEXT("Refresh reorders by updated rating, and an open stock confirmation keeps its original name"),
        F.Lua.ExecuteString(TEXT(R"LUA(
        assert(GetArenaTeamRosterInfo(1,1)=='Alba' and GetArenaTeamRosterSelection(1)==1)
        QAArenaColumn({sortType='seasonplayed'})
        assert(GetArenaTeamRosterInfo(1,1)=='Alba')
        QAArenaColumn({sortType='seasonplayed'})
        assert(GetArenaTeamRosterInfo(1,1)=='Zed' and GetArenaTeamRosterSelection(1)==3)
        StaticPopupDialogs[QAConfirm.which].OnAccept(QAConfirm,QAConfirm.data,QAConfirm.data2)
        assert(QAAction[1]==1 and QAAction[2]=='Alba')
        PVPTeamDetailsButton_OnClick({teamIndex=1},'RightButton')
        assert(QAConfirm.data2=='Zed' and GetArenaTeamRosterSelection(1)==3)
        assert(GetArenaTeamRosterInfo(0,1)==nil and GetArenaTeamRosterInfo(1,0)==nil and GetArenaTeamRosterSelection(4)==0)
    )LUA")));
    TestEqual(TEXT("UI sorting keeps the arena roster packet order intact"), Packets.Pvp.ArenaTeams.FindChecked(101).Members[0].Guid, uint64(43));

    DeliverRoster(101, {{41,TEXT("Zed"),1400,3,14,true}});
    DeliverRoster(101, {{42,TEXT("Alba"),1600,5,20,true}, {41,TEXT("Zed"),1400,3,14,true}});
    TestTrue(TEXT("A removed member does not regain a stale selection after a later packet"),
        F.Lua.ExecuteString(TEXT("assert(GetArenaTeamRosterSelection(1)==0); SetArenaTeamRosterSelection(1,2); assert(GetArenaTeamRosterSelection(1)==2)")));
    Player.SetField(UnitField::END + 0x454, 202);
    DeliverRoster(202, {{42,TEXT("Alba"),1600,5,20,true}});
    return TestTrue(TEXT("A team change clears the old selection even when the new team contains the same GUID"),
        F.Lua.ExecuteString(TEXT("assert(GetArenaTeamRosterInfo(1,1)=='Alba' and GetArenaTeamRosterSelection(1)==0)")));
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudPvpObjectivesAndMenus,"WowUnreal.Hud.PvpObjectivesAndMenus",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudPvpObjectivesAndMenus::RunTest(const FString&)
{
    FString Path;
    FMpqManager Mpq;
    if(!FParse::Value(FCommandLine::Get(),TEXT("wowdata="),Path) || !Mpq.Initialize(Path)) return false;
    auto& Dbc=FDbcStore::Get();
    if(!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
    if(!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);

    FWowAssetCache Cache;
    FHudFixture F;
    F.Frames.SetMpqManager(&Mpq);
    F.Frames.SetAssetCache(&Cache);
    TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& H=Connection->PacketHandler;
    auto& E=H.EntityManager;
    F.Context.ConnectionManager=Connection.Get();
    F.Context.EntityManager=&E;
    E.LocalPlayerGuid=1;
    auto& Player=E.PromoteToTyped(1,WowTypeMask::OBJECT|WowTypeMask::UNIT|WowTypeMask::PLAYER);
    Player.SetField(UnitField::BYTES_0,1);
    Player.SetField(UnitField::FACTIONTEMPLATE,2);
    H.CurrentMapId=530;
    H.ServerZoneId=3521;
    uint32 Subzone=3653;
    F.Context.ResolveArea=[&Subzone]{return Subzone;};
    H.WorldStates={{2555,1},{2559,1},{2533,1},{2534,80},{2535,20}};

    const auto LoadScript=[&](const TCHAR* Name)
    {
        TArray<uint8> Bytes;
        if(!TestTrue(Name,Mpq.ReadFile(Name,Bytes))) return false;
        Bytes.Add(0);
        return TestTrue(Name,F.Lua.ExecuteString(UTF8_TO_TCHAR(reinterpret_cast<const char*>(Bytes.GetData()))));
    };
    if(!LoadScript(TEXT("Interface\\FrameXML\\GlobalStrings.lua")) ||
       !LoadScript(TEXT("Interface\\FrameXML\\WorldStateFrame.lua")) ||
       !LoadScript(TEXT("Interface\\FrameXML\\UnitPopup.lua"))) return false;
    if(!F.Lua.ExecuteString(TEXT("UIFrameFlashStop=function(frame) frame:Hide() end; WORLD_PVP_OBJECTIVES_DISPLAY='2'"))) return false;

    const FString XmlPath=TEXT("Interface\\FrameXML\\WorldStateFrame.xml");
    TArray<uint8> Xml;
    if(!TestTrue(TEXT("Read stock world objective frame templates"),Mpq.ReadFile(XmlPath,Xml))) return false;
    for(const auto& Directive:FWowFrameXmlParser::ParseXml(Xml,XmlPath))
    {
        const auto& Def=Directive.FrameDef;
        if(Def.Name==TEXT("WorldStateAlwaysUpTemplate") || Def.Name==TEXT("WorldStateCaptureBarTemplate") ||
           Def.Name==TEXT("WorldStateAlwaysUpFrame"))
        {
            F.Frames.CreateFrame(Def);
        }
    }

    TestTrue(TEXT("Stock subzone mode hides both beacons and their capture bar at Serpent Lake"),F.Lua.ExecuteString(TEXT(R"LUA(
        function QAPvpVisible(name)
            return _G[name] and _G[name]:IsShown()
        end
        assert(GetNumWorldStateUI()==3 and IsSubZonePVPPOI()==nil)
        assert(not QAPvpVisible('AlwaysUpFrame1') and not QAPvpVisible('WorldStateCaptureBar1'))
    )LUA")));
    Subzone=3720;
    F.Events.FireEvent(TEXT("ZONE_CHANGED"));
    TestTrue(TEXT("Stock zone event shows opposite beacon owners and an Alliance capture advantage"),F.Lua.ExecuteString(TEXT(R"LUA(
        assert(IsSubZonePVPPOI()==1 and WorldStateAlwaysUpFrame:IsShown())
        assert(AlwaysUpFrame1:IsShown() and AlwaysUpFrame1Text:GetText()=='West Beacon')
        assert(AlwaysUpFrame2:IsShown() and AlwaysUpFrame2Text:GetText()=='East Beacon')
        assert(AlwaysUpFrame1.tooltip=='Alliance Controlled Beacon' and AlwaysUpFrame2.tooltip=='Horde Controlled Beacon')
        assert(WorldStateCaptureBar1:IsShown() and WorldStateCaptureBar1LeftIconHighlight:IsShown())
    )LUA")));
    const auto* CaptureHighlight=F.Frames.GetNamedTexture(TEXT("WorldStateCaptureBar1LeftIconHighlight"));
    TestTrue(TEXT("Capture bars bind the world-state atlas to the visible highlight"),
        CaptureHighlight && CaptureHighlight->GetBrush().GetResourceObject());
    H.WorldStates[2534]=20;
    F.Events.FireEvent(TEXT("UPDATE_WORLD_STATES"));
    TestTrue(TEXT("Capture bar reacts to the opposing side's progress"),F.Lua.ExecuteString(TEXT(
        "assert(WorldStateCaptureBar1RightIconHighlight:IsShown() and not WorldStateCaptureBar1LeftIconHighlight:IsShown())")));
    Subzone=3653;
    F.Events.FireEvent(TEXT("ZONE_CHANGED"));
    TestTrue(TEXT("Beacon and capture frames hide again on exit and honor both explicit display modes"),F.Lua.ExecuteString(TEXT(R"LUA(
        assert(not AlwaysUpFrame1:IsShown() and not AlwaysUpFrame2:IsShown() and not WorldStateCaptureBar1:IsShown())
        WORLD_PVP_OBJECTIVES_DISPLAY='1'; WorldStateAlwaysUpFrame_Update(); assert(AlwaysUpFrame1:IsShown() and AlwaysUpFrame2:IsShown())
        WORLD_PVP_OBJECTIVES_DISPLAY='0'; WorldStateAlwaysUpFrame_Update(); assert(not AlwaysUpFrame1:IsShown() and not AlwaysUpFrame2:IsShown())
    )LUA")));

    H.CurrentMapId=489;
    H.GroupInfo.GroupType=1;
    H.GroupInfo.MemberCount=3;
    FWowGroupMember ActiveMember,InactiveMember;
    ActiveMember.Guid=2; ActiveMember.Name=TEXT("Active"); ActiveMember.Status=1;
    InactiveMember.Guid=3; InactiveMember.Name=TEXT("Inactive"); InactiveMember.Status=1;
    H.GroupInfo.Members={ActiveMember,InactiveMember};
    auto& Active=E.PromoteToTyped(2,WowTypeMask::OBJECT|WowTypeMask::UNIT|WowTypeMask::PLAYER);
    Active.SetField(UnitField::BYTES_0,2);
    Active.SetField(UnitField::FACTIONTEMPLATE,1);
    FAuraInfo IdleAura;
    IdleAura.SpellId=43680; IdleAura.bActive=true;
    Active.Auras.Add(IdleAura);
    auto& Remote=H.RemoteGroupMembers.FindOrAdd(3);
    Remote.Player.Guid=3; Remote.Status=1;
    Remote.Player.SetField(UnitField::BYTES_0,2);
    FAuraInfo InactiveAura;
    InactiveAura.SpellId=43681; InactiveAura.bActive=true;
    Remote.Player.Auras.Add(InactiveAura);
    TestTrue(TEXT("Faction labels follow local race, streamed template and unstreamed race"),F.Lua.ExecuteString(TEXT(R"LUA(
        FACTION_ALLIANCE='Localized Alliance'; FACTION_HORDE='Localized Horde'
        local key,label=UnitFactionGroup('player'); assert(key=='Alliance' and label==FACTION_ALLIANCE)
        key,label=UnitFactionGroup('raid2'); assert(key=='Alliance' and label==FACTION_ALLIANCE)
        key,label=UnitFactionGroup('raid3'); assert(key=='Horde' and label==FACTION_HORDE)
        assert(UnitFactionGroup('missing')==nil and select(2,UnitFactionGroup('missing'))==nil)
    )LUA")));
    Player.SetField(UnitField::BYTES_0,2);
    Player.SetField(UnitField::FACTIONTEMPLATE,1);
    TestTrue(TEXT("An Orc uses Horde art despite an Alliance battleground template"),F.Lua.ExecuteString(TEXT(
        "local key,label=UnitFactionGroup('player'); assert(key=='Horde' and label==FACTION_HORDE)")));
    TestTrue(TEXT("Stock report menu uses the selected member and only the inactive aura"),F.Lua.ExecuteString(TEXT(R"LUA(
        SetCVar('enablePVPNotifyAFK',1)
        assert(UnitInBattleground('player')==0 and UnitInBattleground('raid2')==1 and UnitInBattleground('Inactive')==2)
        assert(UnitInBattleground('missing')==nil and PlayerIsPVPInactive('missing')==false)
        assert(PlayerIsPVPInactive('raid2')==false and PlayerIsPVPInactive('raid3')==true)
        PvpReportMenu=CreateFrame('Frame','PvpReportMenu',UIParent)
        PvpReportMenu.which='QA_REPORT'
        UIDROPDOWNMENU_MENU_LEVEL=1; UIDROPDOWNMENU_INIT_MENU=PvpReportMenu
        UnitPopupMenus.QA_REPORT={'PVP_REPORT_AFK'}; UnitPopupShown[1]={}
        function QACanReport(unit)
            PvpReportMenu.unit=unit; UnitPopup_HideButtons()
            return UnitPopupShown[1][1]==1
        end
        assert(QACanReport('raid2') and not QACanReport('raid3') and not QACanReport('player'))
    )LUA")));
    Remote.Status=0;
    TestTrue(TEXT("Offline party snapshots do not contribute stale inactivity"),F.Lua.ExecuteString(TEXT(
        "assert(PlayerIsPVPInactive('raid3')==false)")));
    H.CurrentMapId=559;
    TestTrue(TEXT("Arena members retain the zero-based battleground roster indices"),F.Lua.ExecuteString(TEXT(
        "assert(UnitInBattleground('player')==0 and UnitInBattleground('raid3')==2)")));
    H.CurrentMapId=530;
    TestTrue(TEXT("The same raid has no battleground membership or report option outdoors"),F.Lua.ExecuteString(TEXT(
        "assert(UnitInBattleground('player')==nil and UnitInBattleground('raid2')==nil and not QACanReport('raid2'))")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudGuildState,"WowUnreal.Hud.GuildState",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudGuildState::RunTest(const FString&)
{
    FHudFixture F; TStrongObjectPtr<UWowConnectionManager> C(NewObject<UWowConnectionManager>()); auto& H=C->PacketHandler;
    F.Context.ConnectionManager=C.Get(); F.Context.EntityManager=&H.EntityManager; H.EntityManager.LocalPlayerGuid=1;
    auto& P=H.EntityManager.PromoteToTyped(1,WowTypeMask::OBJECT|WowTypeMask::UNIT|WowTypeMask::PLAYER); P.SetField(PlayerField::GUILD_ID,7); P.SetField(PlayerField::GUILD_RANK,0);
    FWowPacketHandler::FGuildMetadata G; G.Id=7; G.Name=TEXT("QA UI Guild"); G.Ranks={TEXT("Guild Master"),TEXT("Officer")}; H.Guilds.Add(7,G);
    H.GuildRankAccess.SetNum(2); H.GuildRankAccess[0].Rights=0x1DF1FF; H.GuildRankAccess[1].Rights=0x43;
    FWowGuildMember A; A.Guid=1; A.Name=TEXT("Uiqzeta"); A.Status=1; A.RankId=0; A.Level=80; A.Class=8; A.OfficerNote=TEXT("Secret");
    FWowGuildMember B=A; B.Guid=2; B.Name=TEXT("Uiqalpha"); B.Status=3; B.RankId=1; B.Class=1;
    FWowGuildMember D=B; D.Guid=3; D.Name=TEXT("Uiqoffline"); D.Status=0; D.DaysOffline=1.5; H.GuildRoster={A,B,D};
    TestTrue(TEXT("Stock roster exposes online flags, correct guild metadata, classes, notes and offline filtering"),F.Lua.ExecuteString(TEXT(R"LUA(
        LOCALIZED_CLASS_NAMES_MALE={MAGE='Mage',WARRIOR='Warrior'}; AFK='Away'; DND='Do Not Disturb'
        assert(IsInGuild() and IsGuildLeader() and CanEditOfficerNote())
        local guild,rank,index=GetGuildInfo('player'); assert(guild=='QA UI Guild' and rank=='Guild Master' and index==0)
        assert(GetNumGuildMembers()==2 and select(2,GetNumGuildMembers())==2 and GetNumGuildMembers(true)==3)
        local name,rank,index,level,class,zone,note,officer,online,status,file=GetGuildRosterInfo(1)
        assert(name=='Uiqalpha' and rank=='Officer' and index==1 and class=='Warrior' and online and status=='Away' and file=='WARRIOR')
        SetGuildRosterSelection(1); SortGuildRoster('name'); assert(GetGuildRosterInfo(GetGuildRosterSelection())=='Uiqalpha')
        SetGuildRosterShowOffline(true); assert(GetNumGuildMembers()==3 and GetGuildRosterShowOffline())
        GuildControlSetRank(2); assert(not select(5,GuildControlGetRankFlags())); GuildControlSetRankFlag(5,true); assert(select(5,GuildControlGetRankFlags()))
        GuildControlSetRank(2); assert(not select(5,GuildControlGetRankFlags()))
    )LUA")));
    P.SetField(PlayerField::GUILD_RANK,1);
    TestTrue(TEXT("Officer-only data and controls are denied when the server rank has no permission"),F.Lua.ExecuteString(TEXT("assert(not IsGuildLeader() and not CanEditOfficerNote() and not CanViewOfficerNote()); for i=1,GetNumGuildMembers() do assert(select(8,GetGuildRosterInfo(i))=='') end")));
    TestTrue(TEXT("Observe membership data availability"),F.Lua.ExecuteString(TEXT("GuildMembershipEvents=0; GuildMembershipWatch=CreateFrame('Frame'); GuildMembershipWatch:RegisterEvent('PLAYER_GUILD_UPDATE'); GuildMembershipWatch:SetScript('OnEvent',function(self,event,unit) assert(unit=='player'); GuildMembershipEvents=GuildMembershipEvents+1; if IsInGuild() then assert(GetGuildInfo('player')=='QA UI Guild') end end)")));
    H.Guilds.Remove(7); WowLuaApi::UpdateGuildState(F.Lua.GetState()); TestTrue(TEXT("Membership notification waits for actual guild/rank metadata"),F.Lua.ExecuteString(TEXT("assert(GuildMembershipEvents==0)")));
    H.Guilds.Add(7,G); WowLuaApi::UpdateGuildState(F.Lua.GetState()); TestTrue(TEXT("Available metadata publishes membership once"),F.Lua.ExecuteString(TEXT("assert(GuildMembershipEvents==1)")));
    P.SetField(PlayerField::GUILD_ID,0); WowLuaApi::UpdateGuildState(F.Lua.GetState()); TestTrue(TEXT("Leaving clears private bank metadata and publishes actual player membership"),H.GuildBankTabNames.IsEmpty() && F.Lua.ExecuteString(TEXT("assert(not IsInGuild() and GetGuildInfo('player')==nil and GuildMembershipEvents==2)")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudLootState,"WowUnreal.Hud.LootState",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudLootState::RunTest(const FString&)
{
    FHudFixture F; TStrongObjectPtr<UWowConnectionManager> C(NewObject<UWowConnectionManager>()); auto& H=C->PacketHandler;
    F.Context.ConnectionManager=C.Get(); F.Context.EntityManager=&H.EntityManager; H.EntityManager.LocalPlayerGuid=1;
    FWowItemTemplate T; T.Id=1206; T.Name=TEXT("Moss Agate"); T.Quality=2; T.RequiredDisenchantSkill=50; H.ItemTemplates.Add(T.Id,T);
    H.Loot.Guid=99; H.Loot.Open=true; H.Loot.Gold=19; H.Loot.HasMoneySlot=true;
    FWowLootItem A; A.Index=2; A.ItemId=1206; A.Count=3; A.RandomProperty=uint32(-9); A.RandomSuffix=33;
    FWowLootItem B=A; B.Index=7; B.SlotType=1; H.Loot.Items={A,B};
    TestTrue(TEXT("Original loot API preserves coin offset, real metadata and signed random-property links"),F.Lua.ExecuteString(TEXT(R"LUA(
        format=string.format; COPPER_AMOUNT='%d Copper'; RETRIEVING_ITEM_INFO='Retrieving item information...'
        local groups={GetChatWindowMessages(1)}; local found={}; for _,group in ipairs(groups) do found[group]=true end; assert(found.LOOT and found.MONEY and found.ACHIEVEMENT and found.GUILD_ACHIEVEMENT)
        assert(GetCVarDefault('lastTalkedToGM')==''); SetCVar('lastTalkedToGM','0'); assert(GetCVar('lastTalkedToGM')==''); SetCVar('lastTalkedToGM','')
        assert(GetNumLootItems()==3 and LootSlotIsCoin(1) and LootSlotIsItem(2) and GetLootSlotType(1)==2)
        local coin=GetLootSlotInfo(1); assert(coin==GetCoinIcon(19) and coin:find('INV_Misc_Coin_06',1,true))
        local icon,name,count,quality,locked=GetLootSlotInfo(2); assert(name=='Moss Agate' and count==3 and quality==2 and not locked)
        assert(select(5,GetLootSlotInfo(3)) and GetLootSlotInfo(4)==nil)
        assert(GetLootSlotLink(2):find(':-9:33:0|h',1,true))
        LootEvents={}; LootObserver=CreateFrame('Frame'); for _,event in ipairs({'LOOT_OPENED','LOOT_SLOT_CLEARED','LOOT_SLOT_CHANGED','LOOT_CLOSED','START_LOOT_ROLL','CANCEL_LOOT_ROLL'}) do LootObserver:RegisterEvent(event) end
        LootObserver:SetScript('OnEvent',function(self,event,a,b) LootEvents[#LootEvents+1]={event,a,b} end)
    )LUA")));
    WowLuaApi::UpdateLootState(F.Lua.GetState()); H.Loot.Items[0].bLooted=true; H.Loot.Gold=0;
    WowLuaApi::UpdateLootState(F.Lua.GetState()); WowLuaApi::UpdateLootState(F.Lua.GetState());
    TestTrue(TEXT("Typed clear notifications preserve remaining slots and do not repeat on an unchanged tick"),F.Lua.ExecuteString(TEXT("assert(#LootEvents==3 and LootEvents[1][1]=='LOOT_OPENED' and LootEvents[1][2]==0 and LootEvents[2][2]==1 and LootEvents[3][2]==2); assert(GetNumLootItems()==3 and not LootSlotIsItem(2) and not LootSlotIsCoin(1) and LootSlotIsItem(3))")));
    FWowLootRoll R; R.Id=1; R.Guid=0x4000000000000015ULL; R.ItemId=1206; R.Slot=7; R.Count=2; R.VoteMask=5; R.EndsAt=FPlatformTime::Seconds()+60; H.LootRolls.Add(1,R);
    WowLuaApi::UpdateLootState(F.Lua.GetState());
    TestTrue(TEXT("Roll API returns stock twelve-value signature and authoritative button eligibility"),F.Lua.ExecuteString(TEXT(R"LUA(
        assert(select('#',GetLootRollItemInfo(1))==12)
        local icon,name,count,quality,bop,need,greed,de,rn,rg,rd,skill=GetLootRollItemInfo(1)
        assert(name=='Moss Agate' and count==2 and quality==2 and not bop and not need and greed and not de and type(rn)=='number' and rd==4 and skill==50)
        assert(GetLootRollTimeLeft(1)>59000 and LootEvents[4][1]=='START_LOOT_ROLL' and LootEvents[4][2]==1 and type(LootEvents[4][3])=='number')
    )LUA")));
    H.LootRolls[1].Choice=2; WowLuaApi::UpdateLootState(F.Lua.GetState());
    TestTrue(TEXT("Acknowledged choice cancels only its own stock frame"),F.Lua.ExecuteString(TEXT("assert(LootEvents[5][1]=='CANCEL_LOOT_ROLL' and LootEvents[5][2]==1)")));
    TestTrue(TEXT("Stock chat notification observer loads"), F.Lua.ExecuteString(TEXT(R"lua(
        LOOT_ITEM_SELF_MULTIPLE='You receive loot: %sx%d.'
        YOU_LOOT_MONEY='You loot %s'
        ReceiptObserver=CreateFrame('Frame')
        ReceiptObserver:RegisterEvent('CHAT_MSG_LOOT')
        ReceiptObserver:RegisterEvent('CHAT_MSG_MONEY')
        Receipts={}
        ReceiptObserver:SetScript('OnEvent',function(self,event,...)
            assert(select('#',...)==13 and type(select(4,...))=='string')
            assert(type(select(7,...))=='number' and type(select(8,...))=='number')
            assert(select(10,...)==0 and type(select(11,...))=='number' and select(13,...)==0)
            Receipts[event]=(...)
        end)
    )lua")));
    FWowLootNotification Notice; Notice.Player=1; Notice.Item=1206; Notice.Count=3; H.RecordLootNotification(Notice);
    Notice.Money=true; Notice.Count=19; Notice.Sole=true; H.RecordLootNotification(Notice); WowLuaApi::UpdateLootState(F.Lua.GetState());
    TestTrue(TEXT("Item and currency messages have complete stock chat arguments and localized confirmed amounts"),F.Lua.ExecuteString(TEXT("assert(Receipts.CHAT_MSG_LOOT:find('Moss Agate',1,true) and Receipts.CHAT_MSG_LOOT:find('x3.',1,true) and Receipts.CHAT_MSG_MONEY=='You loot 19 Copper')")));
    H.MasterLootGuid=99; H.MasterLootCandidates={2}; H.PlayerNameCache.Add(2,TEXT("Recipient"));
    TestTrue(TEXT("Master candidate API takes one index and rejects out-of-range rows"),F.Lua.ExecuteString(TEXT("assert(GetMasterLootCandidate(1)=='Recipient' and GetMasterLootCandidate(0)==nil and GetMasterLootCandidate(2)==nil)")));
    H.ResetLootState(); WowLuaApi::UpdateLootState(F.Lua.GetState());
    TestTrue(TEXT("Closed loot exposes no stale rows or recipients"),F.Lua.ExecuteString(TEXT("assert(GetNumLootItems()==0 and GetMasterLootCandidate(1)==nil and LootEvents[#LootEvents][1]=='LOOT_CLOSED')")));
    H.Loot.Open=true; H.Loot.Guid=99; H.Loot.Items={A,B}; H.Loot.OpenSerial=1; WowLuaApi::UpdateLootState(F.Lua.GetState());
    H.Loot.OpenSerial=2; WowLuaApi::UpdateLootState(F.Lua.GetState());
    TestTrue(TEXT("A fresh response for the same GUID reopens/rebuilds stock slots even without an intervening UI tick"),F.Lua.ExecuteString(TEXT("assert(LootEvents[#LootEvents][1]=='LOOT_OPENED' and LootEvents[#LootEvents-1][1]=='LOOT_OPENED' and GetNumLootItems()==2)")));
    H.Loot.OpenSerial++;
    H.Loot.Items[1].ItemId = 4602;
    TestTrue(TEXT("Remember the loot event count before opening a cold item"), F.Lua.ExecuteString(TEXT("BeforeCold=#LootEvents")));
    WowLuaApi::UpdateLootState(F.Lua.GetState());
    TestTrue(TEXT("The open event waits for every item template"), F.Lua.ExecuteString(TEXT("assert(#LootEvents==BeforeCold)")));
    FWowItemTemplate Pumpkin;
    Pumpkin.Id = 4602;
    Pumpkin.Name = TEXT("Moon Harvest Pumpkin");
    H.ItemTemplates.Add(Pumpkin.Id, Pumpkin);
    WowLuaApi::UpdateLootState(F.Lua.GetState());
    WowLuaApi::UpdateLootState(F.Lua.GetState());
    TestTrue(TEXT("A single open event exposes the resolved names"), F.Lua.ExecuteString(TEXT("assert(#LootEvents==BeforeCold+1 and LootEvents[#LootEvents][1]=='LOOT_OPENED' and select(2,GetLootSlotInfo(2))=='Moon Harvest Pumpkin')")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudItemPush,"WowUnreal.Hud.ItemPush",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudItemPush::RunTest(const FString&)
{
    FHudFixture F;
    const TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& Packets=Connection->PacketHandler;
    Packets.EntityManager.LocalPlayerGuid=1;
    F.Context.ConnectionManager=Connection.Get();
    F.Context.EntityManager=&Packets.EntityManager;
    Packets.PlayerNameCache.Add(2,TEXT("Companion"));
    TestTrue(TEXT("Register for the two independent stock events"),F.Lua.ExecuteString(TEXT(R"LUA(
        LOOT_ITEM='%s receives loot: %s'
        Pushes={}; Received={}
        local watcher=CreateFrame('Frame')
        watcher:RegisterEvent('ITEM_PUSH'); watcher:RegisterEvent('CHAT_MSG_LOOT')
        watcher:SetScript('OnEvent',function(_,event,...)
            if event=='ITEM_PUSH' then
                assert(select('#',...)==2)
                local bag,icon=...
                assert(type(bag)=='number' and type(icon)=='string')
                Pushes[#Pushes+1]={bag,icon}
            else
                Received[#Received+1]=(...)
            end
        end)
    )LUA")));
    const auto PushPacket=[](uint8 Player,uint8 Bag,uint32 Slot,uint8 Show)
    {
        return TArray<uint8>{
            Player,0,0,0,0,0,0,0, 0,0,0,0, 0,0,0,0, Show,0,0,0, Bag,
            uint8(Slot),uint8(Slot>>8),uint8(Slot>>16),uint8(Slot>>24), 0xB6,4,0,0,
            0,0,0,0, 0,0,0,0, 1,0,0,0, 2,0,0,0};
    };
    Packets.HandlePacket(WowOpcode::SMSG_ITEM_PUSH_RESULT,PushPacket(1,255,23,0));
    WowLuaApi::UpdateLootState(F.Lua.GetState());
    TestTrue(TEXT("An uncached silent push waits for the real item icon"),F.Lua.ExecuteString(TEXT("assert(#Pushes==0 and #Received==0)")));
    FWowItemTemplate Item;
    Item.Id=1206;
    Item.Name=TEXT("Moss Agate");
    Packets.ItemTemplates.Add(Item.Id,Item);
    auto Truncated=PushPacket(1,255,23,0);
    Truncated.Pop();
    Packets.HandlePacket(WowOpcode::SMSG_ITEM_PUSH_RESULT,Truncated);
    Packets.HandlePacket(WowOpcode::SMSG_ITEM_PUSH_RESULT,PushPacket(1,255,MAX_uint32,0));
    Packets.HandlePacket(WowOpcode::SMSG_ITEM_PUSH_RESULT,PushPacket(1,19,0,0));
    Packets.HandlePacket(WowOpcode::SMSG_ITEM_PUSH_RESULT,PushPacket(1,255,86,0));
    Packets.HandlePacket(WowOpcode::SMSG_ITEM_PUSH_RESULT,PushPacket(1,255,117,0));
    Packets.HandlePacket(WowOpcode::SMSG_ITEM_PUSH_RESULT,PushPacket(1,255,118,0));
    Packets.HandlePacket(WowOpcode::SMSG_ITEM_PUSH_RESULT,PushPacket(2,255,23,1));
    WowLuaApi::UpdateLootState(F.Lua.GetState());
    WowLuaApi::UpdateLootState(F.Lua.GetState());
    TestTrue(TEXT("Only local pickups animate with stock frame IDs and current art, regardless of chat flags"),F.Lua.ExecuteString(TEXT(R"LUA(
        local bags={0,0,20,-2,-2,0}
        assert(#Pushes==#bags and #Received==1 and Received[1]:find('Moss Agate',1,true))
        for i,bag in ipairs(bags) do assert(Pushes[i][1]==bag and Pushes[i][2]==GetItemIcon(1206)) end
    )LUA")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudLootCursor,"WowUnreal.Hud.LootCursor",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudLootCursor::RunTest(const FString&)
{
    FString Path; if(!FParse::Value(FCommandLine::Get(),TEXT("wowdata="),Path)) return false;
    FMpqManager Mpq; if(!Mpq.Initialize(Path)) return false;
    FHudFixture F; FWowAssetCache Cache;
    F.Frames.SetMpqManager(&Mpq); F.Frames.SetAssetCache(&Cache);
    TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& H=Connection->PacketHandler; auto& Entities=H.EntityManager;
    F.Context.ConnectionManager=Connection.Get(); F.Context.EntityManager=&Entities;
    auto& Corpse=Entities.PromoteToTyped(2,WowTypeMask::OBJECT|WowTypeMask::UNIT);
    Corpse.SetField(UnitField::HEALTH,0); Corpse.SetField(UnitField::DYNAMIC_FLAGS,WowDynFlags::LOOTABLE);
    F.Context.WorldMouseoverGuid=2;
    TSet<FKey> Keys; F.Context.KeyDown=[&](const FKey& Key){return Keys.Contains(Key);};
    TStrongObjectPtr<UCanvasPanel> CursorCanvas(NewObject<UCanvasPanel>());
    FWowUiCursorRenderer Cursor(F.Frames,F.Context,*CursorCanvas);
    F.Frames.UpdateMouseHover(200,200);
    auto* Pickup=F.Frames.LoadUITexture(TEXT("Interface\\Cursor\\Pickup"));
    auto* LootAll=F.Frames.LoadUITexture(TEXT("Interface\\Cursor\\LootAll"));
    if(!TestTrue(TEXT("Original manual and automatic loot cursors are distinct assets"),Pickup && LootAll && Pickup!=LootAll)) return false;
    F.Lua.ExecuteString(TEXT("PreviousAutoLoot=GetCVar('autoLootDefault'); LastAutoLoot=nil; LootCursorObserver=CreateFrame('Frame'); LootCursorObserver:RegisterEvent('LOOT_OPENED'); LootCursorObserver:SetScript('OnEvent',function(self,event,automatic) LastAutoLoot=automatic end); SetModifiedClick('AUTOLOOTTOGGLE','SHIFT')"));
    ON_SCOPE_EXIT {F.Lua.ExecuteString(TEXT("SetCVar('autoLootDefault',PreviousAutoLoot)"));};
    H.Loot.Guid=2; H.Loot.Open=true;
    const auto Check=[&](const TCHAR* Name,bool Automatic)
    {
        auto* L=F.Lua.GetState(); const int32 Top=lua_gettop(L);
        TestEqual(Name,WowLuaApi::IsAutoLooting(L),Automatic);
        TestEqual(TEXT("The shared policy leaves the Lua stack unchanged"),lua_gettop(L),Top);
        Cursor.Tick(L);
        const auto* Image=F.Frames.GetNamedTexture(TEXT("IdleWowCursorIcon"));
        TestTrue(Name,Image && Image->GetBrush().GetResourceObject()==(Automatic?LootAll:Pickup));
        ++H.Loot.OpenSerial; WowLuaApi::UpdateLootState(L);
        TestTrue(TEXT("Cursor and LOOT_OPENED collection mode agree"),F.Lua.ExecuteString(FString::Printf(TEXT("assert(LastAutoLoot==%d)"),Automatic?1:0)));
    };
    F.Lua.ExecuteString(TEXT("SetCVar('autoLootDefault','0')"));
    Check(TEXT("Disabled autoloot shows the manual pickup glove"),false);
    Keys.Add(EKeys::LeftShift); Check(TEXT("Holding the toggle temporarily selects autoloot"),true);
    Keys.Reset(); F.Lua.ExecuteString(TEXT("SetCVar('autoLootDefault','1')"));
    Check(TEXT("Enabled autoloot shows LootAll without a modifier"),true);
    Keys.Add(EKeys::LeftShift); Check(TEXT("The modifier temporarily restores manual looting"),false);
    F.Lua.ExecuteString(TEXT("SetCVar('autoLootDefault','0'); SetModifiedClick('AUTOLOOTTOGGLE','CTRL')"));
    Check(TEXT("A reassigned toggle no longer responds to Shift"),false);
    Keys.Reset(); Keys.Add(EKeys::RightControl); Check(TEXT("The configured Ctrl toggle updates the stationary cursor"),true);
    Corpse.SetField(UnitField::DYNAMIC_FLAGS,0); Cursor.Tick(F.Lua.GetState());
    const auto* Image=F.Frames.GetNamedTexture(TEXT("IdleWowCursorIcon"));
    TestTrue(TEXT("An exhausted corpse is not advertised as lootable"),Image && Image->GetBrush().GetResourceObject()==F.Frames.LoadUITexture(TEXT("Interface\\Cursor\\Point")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudGroundSpellCursor, "WowUnreal.Hud.GroundSpellCursor",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FHudGroundSpellCursor::RunTest(const FString&)
{
    FString Path;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open the original cursor assets"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Path) && Mpq.Initialize(Path))) return false;

    FHudFixture F;
    FWowAssetCache Cache;
    F.Frames.SetMpqManager(&Mpq);
    F.Frames.SetAssetCache(&Cache);
    TStrongObjectPtr<UWowConnectionManager> Connection{NewObject<UWowConnectionManager>()};
    TStrongObjectPtr<UCanvasPanel> CursorCanvas{NewObject<UCanvasPanel>()};
    F.Context.ConnectionManager = Connection.Get();
    FWowUiCursorRenderer Cursor(F.Frames, F.Context, *CursorCanvas);
    F.Frames.UpdateMouseHover(200, 200);

    const auto* Point = F.Frames.LoadUITexture(TEXT("Interface\\Cursor\\Point"));
    const auto* Cast = F.Frames.LoadUITexture(TEXT("Interface\\Cursor\\Cast"));
    if (!TestTrue(TEXT("Point and Cast are distinct original cursor assets"), Point && Cast && Point != Cast)) return false;
    const auto CursorTexture = [&]()
    {
        Cursor.Tick(F.Lua.GetState());
        const auto* Image = F.Frames.GetNamedTexture(TEXT("IdleWowCursorIcon"));
        return Image ? Image->GetBrush().GetResourceObject() : nullptr;
    };
    TestTrue(TEXT("The idle pointer uses Point"), CursorTexture() == Point);
    Connection->PendingGroundSpell = 33395;
    TestTrue(TEXT("Waiting for the ground click uses Cast even when the pointer has not moved"), CursorTexture() == Cast);
    TestTrue(TEXT("The stock cancel API closes ground targeting"),
        F.Lua.ExecuteString(TEXT("assert(SpellIsTargeting()); SpellStopTargeting(); assert(not SpellIsTargeting())")));
    TestTrue(TEXT("Canceling restores Point without moving the pointer"), CursorTexture() == Point);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudLiveResources, "WowUnreal.Hud.LiveResourcesAndStance",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FHudLiveResources::RunTest(const FString&)
{
    FHudFixture F;
    TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& Entities=Connection->PacketHandler.EntityManager;
    Entities.LocalPlayerGuid=1;
    auto& Unit=Entities.PromoteToTyped(1,WowTypeMask::OBJECT|WowTypeMask::UNIT|WowTypeMask::PLAYER);
    Unit.SetField(UnitField::BYTES_0,(1u<<24)|(1u<<8)|1u);
    Unit.SetField(UnitField::BYTES_2,17u<<24);
    Unit.SetField(UnitField::HEALTH,125); Unit.SetField(UnitField::MAXHEALTH,200);
    Unit.SetField(UnitField::POWER1+1,900); Unit.SetField(UnitField::MAXPOWER1+1,1000);
    F.Context.EntityManager=&Entities; F.Context.ConnectionManager=Connection.Get();
    TestTrue(TEXT("Resource defaults and rage units match server fields"),F.Lua.ExecuteString(TEXT(R"LUA(
        assert(UnitHealth('player')==125 and UnitHealthMax('player')==200)
        assert(UnitPower('player')==90 and UnitPowerMax('player')==100)
        assert(UnitPower('player',1,true)==900 and GetBonusBarOffset()==1)
        local _,_,r,g,b,a,_,_,dock=GetChatWindowInfo(2)
        assert(r==0 and g==0 and b==0 and type(a)=='number' and type(dock)=='number')
        assert(type(GetChatWindowMessages(1))=='string' and select('#',GetChatWindowChannels(1))==0)
        SetChatWindowLocked(2,true); assert(select(8,GetChatWindowInfo(2))==true); SetChatWindowLocked(2,false)
        assert(GetChatWindowSavedPosition(1)==nil)
        SetChatWindowSavedPosition(2,'TOPRIGHT',.2,.4)
        local point,x,y=GetChatWindowSavedPosition(2); assert(point=='TOPRIGHT' and math.abs(x-.2)<.0001 and math.abs(y-.4)<.0001)
        LiveHealth=CreateFrame('StatusBar','LiveHealth',UIParent)
        LiveHealth:RegisterEvent('UNIT_HEALTH')
        LiveHealth:SetScript('OnEvent',function(self) self:SetMinMaxValues(0,UnitHealthMax('player')); self:SetValue(UnitHealth('player')) end)
    )LUA")));
    F.Events.FireEvent(TEXT("UNIT_HEALTH"),{TEXT("player")});
    auto* Bar=F.Frames.GetStatusBarWidget(F.Frames.FindFrame(TEXT("LiveHealth")));
    TestTrue(TEXT("Server event updates visible health fill"),Bar && FMath::IsNearlyEqual(Bar->GetPercent(),.625f));
    Unit.SetField(UnitField::HEALTH,50);
    F.Events.FireEvent(TEXT("UNIT_HEALTH"),{TEXT("player")});
    TestTrue(TEXT("Subsequent health change updates without a login timer"),Bar && FMath::IsNearlyEqual(Bar->GetPercent(),.25f));
    Unit.SetField(UnitField::BYTES_2,18u<<24);
    TestTrue(TEXT("Different stance selects its saved action page"),F.Lua.ExecuteString(TEXT("assert(GetBonusBarOffset()==2)")));
    TestTrue(TEXT("Chat receiver expects the WotLK event tuple"),F.Lua.ExecuteString(TEXT(R"LUA(
        ChatProbe=CreateFrame('Frame','ChatProbe',UIParent)
        ChatProbe:RegisterEvent('CHAT_MSG_SYSTEM'); ChatProbe:RegisterEvent('CHAT_MSG_SAY')
        ChatProbe:SetScript('OnEvent',function(self,event,...)
            local text,author,language,channel,_,_,zone,index,_,_,line,guid=...
            assert(type(text)=='string' and type(zone)=='number' and type(index)=='number' and type(line)=='number')
            self.lastEvent=event; self.lastText=text
        end)
    )LUA")));
    F.Events.FireChatMessage(0,0,0,TEXT(""),TEXT("Server welcome"),TEXT(""));
    TestTrue(TEXT("System message retains its type and text"),F.Lua.ExecuteString(TEXT("assert(ChatProbe.lastEvent=='CHAT_MSG_SYSTEM' and ChatProbe.lastText=='Server welcome')")));
    TestTrue(TEXT("Raw opcode does not emit a second empty message"),FWowEventSystem::OpcodeToEvent(0x0096).IsEmpty());
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudMpqIcons, "WowUnreal.Hud.MpqActionIcons",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FHudMpqIcons::RunTest(const FString&)
{
    FString DataPath;
    if (!FParse::Value(FCommandLine::Get(),TEXT("wowdata="),DataPath)) { AddError(TEXT("Supply -wowdata=<existing Data>")); return false; }
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Local MPQ opens"),Mpq.Initialize(DataPath))) return false;
    if (!FDbcStore::Get().IsLoaded()) FDbcStore::Get().LoadAll(Mpq);
    if (!FDbcStore::Get().IsDeferredLoaded()) FDbcStore::Get().LoadDeferred(Mpq);
    FHudFixture F;
    FWowAssetCache Cache;
    F.Frames.SetMpqManager(&Mpq); F.Frames.SetAssetCache(&Cache);
    TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    F.Context.ConnectionManager=Connection.Get();
    Connection->PacketHandler.ActionButtons.SetNumZeroed(144);
    Connection->PacketHandler.ActionButtons[72]=6603;
    Connection->PacketHandler.ActionButtons[73]=78;
    FWowFrameDef Button; Button.Name=TEXT("SavedAction"); Button.Type=EWowFrameType::Button;
    Button.Parent=TEXT("UIParent"); Button.Width=Button.Height=36;
    Button.Anchors.Add({EWowAnchorPoint::TOPLEFT,TEXT("UIParent"),EWowAnchorPoint::TOPLEFT,10,-10});
    FWowLayer Layer; FWowTextureElement Icon; Icon.Name=TEXT("SavedActionIcon"); Layer.Textures.Add(Icon); Button.Layers.Add(Layer);
    F.Frames.CreateFrame(Button);
    TestTrue(TEXT("Saved spell resolves its real MPQ icon"),F.Lua.ExecuteString(TEXT("SavedActionIcon:SetTexture(GetActionTexture(73))")));
    auto* Image=F.Frames.GetNamedTexture(TEXT("SavedActionIcon"));
    auto* First=Image?Image->GetBrush().GetResourceObject():nullptr;
    TestTrue(TEXT("Icon has an actual runtime texture"),First && Image->GetRenderOpacity()==1);
    TestTrue(TEXT("Changing action replaces the icon"),F.Lua.ExecuteString(TEXT("SavedActionIcon:SetTexture(GetActionTexture(74))")));
    TestTrue(TEXT("Different spell has different image"),Image && Image->GetBrush().GetResourceObject()!=First);
    TestTrue(TEXT("Empty action clears its previous image"),F.Lua.ExecuteString(TEXT("SavedActionIcon:SetTexture(GetActionTexture(75))")));
    TestTrue(TEXT("Old spell icon is no longer drawn"),Image && !Image->GetBrush().GetResourceObject() && Image->GetRenderOpacity()==0);
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGameplaySpellRange,"WowUnreal.Gameplay.SpellRangeAndResources",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FGameplaySpellRange::RunTest(const FString&)
{
    FString Path;
    if (!FParse::Value(FCommandLine::Get(),TEXT("wowdata="),Path)) { AddError(TEXT("Supply -wowdata")); return false; }
    FMpqManager Mpq; if (!Mpq.Initialize(Path)) return false;
    if (!FDbcStore::Get().IsLoaded()) FDbcStore::Get().LoadAll(Mpq);
    if (!FDbcStore::Get().IsDeferredLoaded()) FDbcStore::Get().LoadDeferred(Mpq);
    FHudFixture F;
    TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& Entities=Connection->PacketHandler.EntityManager; Entities.LocalPlayerGuid=1;
    auto& Player=Entities.PromoteToTyped(1,WowTypeMask::OBJECT|WowTypeMask::UNIT|WowTypeMask::PLAYER);
    Player.SetField(UnitField::BYTES_0,(1u<<24)|(1u<<8)|1u);
    auto& Target=Entities.PromoteToTyped(2,WowTypeMask::OBJECT|WowTypeMask::UNIT);
    FWowGroupMember Member; Member.Guid=2; Connection->PacketHandler.GroupInfo.Members.Add(Member);
    F.Context.EntityManager=&Entities; F.Context.ConnectionManager=Connection.Get();
    Connection->PacketHandler.KnownSpells.Append({6603,78});
    Connection->PacketHandler.ActionButtons.SetNumZeroed(144);
    Connection->PacketHandler.ActionButtons[72]=6603; Connection->PacketHandler.ActionButtons[73]=78;
    Target.Movement.Position=FVector(20,0,0);
    TestTrue(TEXT("A melee action and spell both report numeric out-of-range"),F.Lua.ExecuteString(TEXT("assert(IsActionInRange(73,'party1')==0 and IsSpellInRange('Heroic Strike','party1')==0)")));
    Target.Movement.Position=FVector(3,0,0);
    TestTrue(TEXT("Moving into melee range changes both APIs"),F.Lua.ExecuteString(TEXT("assert(IsActionInRange(73,'party1')==1 and IsSpellInRange('Heroic Strike','party1')==1)")));
    TestTrue(TEXT("Missing target is unknown rather than assumed in range"),F.Lua.ExecuteString(TEXT("assert(IsSpellInRange('Heroic Strike','missing')==nil)")));
    TestTrue(TEXT("Implicit action target does not default to the player"),F.Lua.ExecuteString(TEXT("assert(IsActionInRange(73)==nil)")));
    const auto* Spell=FDbcStore::Get().Spells().GetById(78);
    TestTrue(TEXT("Real spell cost and range exist"),Spell && Spell->ManaCost>0 && FDbcStore::Get().Spells().GetRange(Spell->RangeIndex));
    if (!Spell) return false;
    Player.SetField(UnitField::POWER1+1,0);
    TestTrue(TEXT("Rage ability is unavailable with zero rage"),F.Lua.ExecuteString(TEXT("local usable,noPower=IsUsableAction(74); assert(not usable and noPower)")));
    Player.SetField(UnitField::POWER1+1,Spell->ManaCost);
    TestTrue(TEXT("Rage ability becomes usable at actual DBC cost"),F.Lua.ExecuteString(TEXT("local usable,noPower=IsUsableAction(74); assert(usable and not noPower)")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudClassTalents,"WowUnreal.Hud.ClassTalents",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudClassTalents::RunTest(const FString&)
{
    FString DataPath; if(!FParse::Value(FCommandLine::Get(),TEXT("wowdata="),DataPath)) return false;
    FMpqManager Mpq; if(!Mpq.Initialize(DataPath)) return false;
    if(!FDbcStore::Get().IsLoaded()) FDbcStore::Get().LoadAll(Mpq);
    if(!FDbcStore::Get().IsDeferredLoaded()) FDbcStore::Get().LoadDeferred(Mpq);
    FHudFixture F; F.Frames.SetMpqManager(&Mpq); FWowAssetCache Cache; F.Frames.SetAssetCache(&Cache);
    TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& H=Connection->PacketHandler; auto& E=H.EntityManager; E.LocalPlayerGuid=1;
    auto& P=E.PromoteToTyped(1,WowTypeMask::OBJECT|WowTypeMask::UNIT|WowTypeMask::PLAYER); P.SetField(UnitField::BYTES_0,(1u<<8)|1u); P.SetField(UnitField::LEVEL,20);
    H.TalentGroups.SetNum(1); H.HasTalentInfo=true; H.FreeTalentPoints=11; H.KnownSpells.Append({6603,78,2457}); ++H.PlayerTalentRevision;
    F.Context.ConnectionManager=Connection.Get(); F.Context.EntityManager=&E;
    TestTrue(TEXT("Class tabs, real talent names/icons, rank views and preview events use the canonical API"),F.Lua.ExecuteString(TEXT(R"LUA(
        assert(GetNumTalentTabs()==3 and GetNumTalentGroups()==1 and GetActiveTalentGroup()==1 and GetUnspentTalentPoints()==11)
        assert(GetNumTalentTabs(false,true)==0)
        for tab=1,3 do
            local name,icon,spent,background,preview=GetTalentTabInfo(tab)
            assert(name and icon and icon:find('Interface') and spent==0 and background and preview==0)
            if name=='Arms' then ArmsTab=tab end
        end
        assert(ArmsTab)
        for i=1,GetNumTalents(ArmsTab) do
            local name,icon,tier,col,rank,maxRank,exceptional,available,previewRank=GetTalentInfo(ArmsTab,i)
            if name then assert(icon and tier>=1 and col>=1 and col<=4 and rank==0 and previewRank==0 and maxRank>=1 and maxRank<=5) end
            if name=='Improved Heroic Strike' then HeroicIndex=i end
        end
        assert(HeroicIndex and GetTalentLink(ArmsTab,HeroicIndex):find('talent:124:'))
        PreviewObserver=CreateFrame('Frame'); PreviewObserver:RegisterEvent('PREVIEW_TALENT_POINTS_CHANGED')
        PreviewObserver:SetScript('OnEvent',function(self,event,index,tab,group,delta) if index then assert(type(index)=='number' and type(tab)=='number' and group==1); LastPreviewDelta=delta end end)
        AddPreviewTalentPoints(ArmsTab,HeroicIndex,1); assert(LastPreviewDelta==1 and GetGroupPreviewTalentPointsSpent()==1)
        AddPreviewTalentPoints(ArmsTab,HeroicIndex,8)
        assert(select(5,GetTalentInfo(ArmsTab,HeroicIndex))==0 and select(9,GetTalentInfo(ArmsTab,HeroicIndex))==3)
        assert(GetUnspentTalentPoints()==11 and GetPreviewTalentPointsSpent(ArmsTab)==3 and GetGroupPreviewTalentPointsSpent()==3); assert(GetTalentLink(ArmsTab,HeroicIndex,false,false,1,true):find('talent:124:2'))
        AddPreviewTalentPoints(ArmsTab,HeroicIndex,-1); assert(GetGroupPreviewTalentPointsSpent()==2 and LastPreviewDelta==-1)
        for i=1,GetNumTalents(ArmsTab) do if select(3,GetTalentInfo(ArmsTab,i))>=5 then AddPreviewTalentPoints(ArmsTab,i,1); assert(select(9,GetTalentInfo(ArmsTab,i))==0); break end end
        ResetPreviewTalentPoints(ArmsTab); assert(GetGroupPreviewTalentPointsSpent()==0)
        for i=1,GetNumTalents(ArmsTab) do AddPreviewTalentPoints(ArmsTab,i,9) end
        assert(GetGroupPreviewTalentPointsSpent()>0 and GetGroupPreviewTalentPointsSpent()<=11)
        ResetGroupPreviewTalentPoints(); assert(GetGroupPreviewTalentPointsSpent()==0)
        AddPreviewTalentPoints(ArmsTab,HeroicIndex,3); LearnPreviewTalents()
        assert(select(5,GetTalentInfo(ArmsTab,HeroicIndex))==0 and GetGroupPreviewTalentPointsSpent()==3)
    )LUA")));
    TestTrue(TEXT("Preview submission never mutates authoritative talent state"),H.TalentGroups[0].Talents.IsEmpty() && H.FreeTalentPoints==11);
    H.TalentGroups[0].Talents.Add({124,2}); H.FreeTalentPoints=8; ++H.PlayerTalentRevision;
    TestTrue(TEXT("Server acknowledgement replaces the preview with the real rank"),F.Lua.ExecuteString(TEXT("assert(select(5,GetTalentInfo(ArmsTab,HeroicIndex))==3 and select(9,GetTalentInfo(ArmsTab,HeroicIndex))==3 and GetGroupPreviewTalentPointsSpent()==0 and GetUnspentTalentPoints()==8); TalentTip=CreateFrame('GameTooltip','TalentTip',UIParent); TalentTip:SetTalent(ArmsTab,HeroicIndex)")));
    const auto* Tip=F.Frames.GetTooltipState(F.Frames.FindFrame(TEXT("TalentTip")));
    TestTrue(TEXT("Talent tooltip resolves the real spell rather than a placeholder"),Tip && Tip->Lines.Num()>=2 && Tip->Lines[0].Text==TEXT("Improved Heroic Strike"));
    TestTrue(TEXT("Rage formulas are evaluated and talent tooltips show ranks without a cast-time line"),Tip && Tip->Lines.Num()>=3 && Tip->Lines[1].Text==TEXT("Rank 3/3") && !FDbcStore::Get().Spells().Description(12282).Contains(TEXT("$")) && FDbcStore::Get().Spells().Description(12282).Contains(TEXT("1 rage")));
    H.TalentGroups.SetNum(2); H.TalentGroups[1].Talents.Add({130,4}); ++H.PlayerTalentRevision;
    TestTrue(TEXT("Inactive spec points derive from the same total budget"),F.Lua.ExecuteString(TEXT("assert(GetNumTalentGroups()==2 and GetUnspentTalentPoints(false,false,2)==6); SetActiveTalentGroup(2); assert(GetActiveTalentGroup()==1)")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudSpellBookViews,"WowUnreal.Hud.SpellBookViews",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudSpellBookViews::RunTest(const FString&)
{
    FString DataPath; if(!FParse::Value(FCommandLine::Get(),TEXT("wowdata="),DataPath)) return false;
    FMpqManager Mpq; if(!Mpq.Initialize(DataPath)) return false;
    if(!FDbcStore::Get().IsLoaded()) FDbcStore::Get().LoadAll(Mpq);
    if(!FDbcStore::Get().IsDeferredLoaded()) FDbcStore::Get().LoadDeferred(Mpq);
    FHudFixture F; TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& E=Connection->PacketHandler.EntityManager; E.LocalPlayerGuid=1;
    auto& P=E.PromoteToTyped(1,WowTypeMask::OBJECT|WowTypeMask::UNIT|WowTypeMask::PLAYER);
    P.SetField(UnitField::BYTES_0,(8u<<8)|1u); // Human mage.
    F.Context.ConnectionManager=Connection.Get(); F.Context.EntityManager=&E;
    auto& Known=Connection->PacketHandler.KnownSpells; Known.Append({6603,2259,133,143,145,116,1449,470});
    uint32 Hidden=0,NotInBook=0,Recipe=0;
    for(const auto& S:FDbcStore::Get().Spells().GetAll())
    {
        if(Known.Contains(S.ID)) continue;
        if(!Hidden && (S.Attributes&0x80)) Hidden=S.ID;
        if(!NotInBook && (S.AttributesEx4&0x8000)) NotInBook=S.ID;
        if(!Recipe && (S.Attributes&0x20)) Recipe=S.ID;
        if(Hidden && NotInBook && Recipe) break;
    }
    if(!TestTrue(TEXT("Real DBC contains the three excluded spell families"),Hidden && NotInBook && Recipe)) return false;
    Known.Append({Hidden,NotInBook,Recipe});
    TestTrue(TEXT("Spellbook filters internal spells, recipes and mounts, sorts skill names and maps highest ranks"),F.Lua.ExecuteString(TEXT(R"LUA(
        assert(GetNumSpellTabs()==4)
        local expected={'General','Arcane','Fire','Frost'}; local count,highest=0,0
        for i=1,4 do
            local name,icon,offset,num,highOffset,highNum=GetSpellTabInfo(i)
            assert(name==expected[i] and icon and offset==count and highOffset==highest)
            count=count+num; highest=highest+highNum
            for j=1,highNum do assert(GetSpellName(GetKnownSlotFromHighestRankSlot(highOffset+j),'spell')) end
        end
        assert(count==7 and highest==5 and GetSpellName(8,'spell')==nil)
        assert(FindSpellBookSlotByID(2259) and not FindSpellBookSlotByID(470) and GetNumCompanions('MOUNT')==1)
        local _,_,offset,num,highOffset,highNum=GetSpellTabInfo(3)
        assert(num==3 and highNum==1)
        local name,rank=GetSpellName(GetKnownSlotFromHighestRankSlot(highOffset+1),'spell')
        assert(name=='Fireball' and rank=='Rank 3')
        assert(select(2,GetSpellBookItemInfo(offset+1,'spell'))==133)
        assert(select(2,GetSpellBookItemInfo(offset+3,'spell'))==145)
        assert(GetKnownSlotFromHighestRankSlot(6)==0)
    )LUA")));
    Known.Remove(145);
    TestTrue(TEXT("Learning/unlearning invalidates both views without stale rank slots"),F.Lua.ExecuteString(TEXT("local _,_,_,count,offset,highest=GetSpellTabInfo(3); assert(count==2 and highest==1); assert(select(2,GetSpellName(GetKnownSlotFromHighestRankSlot(offset+1),'spell'))=='Rank 2')")));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGameplaySecureAction,"WowUnreal.Gameplay.VisibleActionClick",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FGameplaySecureAction::RunTest(const FString&)
{
    FHudFixture F;
    TestTrue(TEXT("A stance button carries its live action slot"),F.Lua.ExecuteString(TEXT("PageButton=CreateFrame('CheckButton','BonusActionButton1',UIParent); PageButton:SetAttribute('type','action'); PageButton:SetAttribute('action',85)")));
    int32 Slot=INDEX_NONE;
    F.Frames.OnSecureActionDispatch.BindLambda([&Slot](int32 Value){Slot=Value;});
    F.Frames.DispatchClick(F.Frames.FindFrame(TEXT("BonusActionButton1")),TEXT("LeftButton"),false);
    TestEqual(TEXT("Mouse action uses current page, not a fixed battle slot"),Slot,84);
    Slot=INDEX_NONE;
    TestTrue(TEXT("A stock-style Lua click handler owns its dispatch"),F.Lua.ExecuteString(TEXT("SecureLuaClicks=0; PageButton:SetScript('OnClick',function() SecureLuaClicks=SecureLuaClicks+1 end)")));
    F.Frames.DispatchClick(F.Frames.FindFrame(TEXT("BonusActionButton1")),TEXT("LeftButton"),false);
    TestTrue(TEXT("One physical click invokes Lua once without an additional native action"),Slot==INDEX_NONE && F.Lua.ExecuteString(TEXT("assert(SecureLuaClicks==1)")));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudLifecycle,"WowUnreal.Hud.VisibilityAndInitialization",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudLifecycle::RunTest(const FString&)
{
    FHudFixture F;
    TestTrue(TEXT("Visibility transitions are idempotent and propagate to children"),F.Lua.ExecuteString(TEXT(R"LUA(
        LifeParent=CreateFrame('Frame','LifeParent',UIParent)
        LifeParent:SetSize(100,100); assert(LifeParent:GetHeight()==100 and LifeParent:GetWidth()==100)
        LifeParent:SetSize(100,100); LifeParent:SetPoint('CENTER',UIParent,'CENTER',0,0); LifeParent:Hide()
        LifeChild=CreateFrame('Frame','LifeChild',LifeParent); LifeChild:SetAllPoints(LifeParent)
        local ps,ph,cs,ch=0,0,0,0
        LifeParent:SetScript('OnShow',function(self) ps=ps+1; self:Show() end)
        LifeParent:SetScript('OnHide',function(self) ph=ph+1; self:Hide() end)
        LifeChild:SetScript('OnShow',function() cs=cs+1 end)
        LifeChild:SetScript('OnHide',function() ch=ch+1 end)
        LifeParent:Show(); LifeParent:Show(); assert(ps==1 and cs==1)
        LifeParent:Hide(); LifeParent:Hide(); assert(ph==1 and ch==1)
        LifeChild:Hide(); LifeParent:Show(); assert(ps==2 and cs==1 and ch==1)
        LifeChild:Show(); assert(cs==2)
        function UiAudit_OnLoad(self) self.initialized=true end
    )LUA")));
    const char* Xml="<Ui><Frame name='InitializedFrame'><Size x='40' y='40'/><Anchors><Anchor point='CENTER'/></Anchors><Scripts><OnLoad function='UiAudit_OnLoad'/></Scripts></Frame></Ui>";
    TArray<uint8> Bytes; Bytes.Append(reinterpret_cast<const uint8*>(Xml),FCStringAnsi::Strlen(Xml));
    const auto Parsed=FWowFrameXmlParser::ParseXml(Bytes,TEXT("InitializationFixture"));
    if(!TestEqual(TEXT("Fixture frame parsed"),Parsed.Num(),1)) return false;
    F.Frames.CreateFrame(Parsed[0].FrameDef);
    TestTrue(TEXT("Named OnLoad initializes its own persistent frame object"),F.Lua.ExecuteString(TEXT("assert(InitializedFrame.initialized==true)")));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudStockVisibility,"WowUnreal.Hud.StockFrameVisibility",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudStockVisibility::RunTest(const FString&)
{
    FHudFixture F;
    TestTrue(TEXT("Construct stock-named frames and a hidden intermediate ancestor"),F.Lua.ExecuteString(TEXT(R"LUA(
        VisibilityRoot=CreateFrame('Frame','VisibilityRoot',UIParent); VisibilityRoot:SetAllPoints(UIParent)
        VisibilityBranch=CreateFrame('Frame','VisibilityBranch',VisibilityRoot); VisibilityBranch:SetAllPoints(VisibilityRoot)
        VisibilityLeaf=CreateFrame('Button','VisibilityLeaf',VisibilityBranch); VisibilityLeaf:SetAllPoints(VisibilityBranch)
        VisibilityBranch:Hide(); VisibilityRoot:Hide(); VisibilityRoot:Show()
        VisibilityNewLeaf=CreateFrame('Button','VisibilityNewLeaf',VisibilityBranch); VisibilityNewLeaf:SetAllPoints(VisibilityBranch)
        assert(VisibilityLeaf:IsShown() and not VisibilityLeaf:IsVisible())
        ActionButton1=CreateFrame('CheckButton','ActionButton1',UIParent); ActionButton1:SetAllPoints(UIParent); ActionButton1:Hide()
        BonusActionButton1=CreateFrame('CheckButton','BonusActionButton1',UIParent); BonusActionButton1:SetAllPoints(UIParent); BonusActionButton1:Hide()
        ZoneTextFrame=CreateFrame('Frame','ZoneTextFrame',UIParent); ZoneTextFrame:SetAllPoints(UIParent)
        TestFlash=ZoneTextFrame:CreateTexture('TestFlash'); TestFlash:SetAllPoints(ZoneTextFrame); TestFlash:Show()
    )LUA")));
    const auto Leaf=F.Frames.FindFrame(TEXT("VisibilityLeaf"));
    TestTrue(TEXT("Creating and positioning a child respects its hidden parent"),F.Frames.GetWidgetForHandle(F.Frames.FindFrame(TEXT("VisibilityNewLeaf")))->GetVisibility()==ESlateVisibility::Collapsed);
    TestTrue(TEXT("Showing a grandparent cannot reveal a hidden branch"),F.Frames.GetWidgetForHandle(Leaf)->GetVisibility()==ESlateVisibility::Collapsed);
    F.Frames.RefreshLayout(); F.Frames.SyncChildVisibility();
    TestTrue(TEXT("Layout and bootstrap preserve the hidden branch"),F.Frames.GetWidgetForHandle(Leaf)->GetVisibility()==ESlateVisibility::Collapsed);
    TestTrue(TEXT("Stock names do not override FrameXML visibility"),F.Lua.ExecuteString(TEXT("assert(not ActionButton1:IsShown() and not BonusActionButton1:IsShown()); assert(ZoneTextFrame:IsShown() and TestFlash:IsShown())")));
    TestTrue(TEXT("Native action widgets remain collapsed"),F.Frames.GetWidgetForHandle(F.Frames.FindFrame(TEXT("BonusActionButton1")))->GetVisibility()==ESlateVisibility::Collapsed);
    TestTrue(TEXT("Showing the intermediate parent restores its shown descendants"),F.Lua.ExecuteString(TEXT("VisibilityBranch:Show(); assert(VisibilityLeaf:IsVisible())")));
    TestTrue(TEXT("Native descendant is restored"),F.Frames.GetWidgetForHandle(Leaf)->GetVisibility()!=ESlateVisibility::Collapsed);

    const char* Xml="<Ui><Frame name='HiddenTemplate' virtual='true' hidden='true'><Size x='40' y='40'/><Anchors><Anchor point='CENTER'/></Anchors></Frame><Frame name='ExplicitVisible' inherits='HiddenTemplate' hidden='false'/><Frame name='InheritedHidden' inherits='HiddenTemplate'/></Ui>";
    TArray<uint8> Bytes; Bytes.Append(reinterpret_cast<const uint8*>(Xml),FCStringAnsi::Strlen(Xml));
    const auto Parsed=FWowFrameXmlParser::ParseXml(Bytes,TEXT("StockVisibilityFixture"));
    if(!TestEqual(TEXT("Visibility fixture parsed"),Parsed.Num(),3)) return false;
    F.Frames.RegisterTemplate(Parsed[0].FrameDef.Name,Parsed[0].FrameDef);
    F.Frames.CreateFrame(Parsed[1].FrameDef); F.Frames.CreateFrame(Parsed[2].FrameDef);
    TestTrue(TEXT("Explicit XML visibility overrides a hidden template"),F.Lua.ExecuteString(TEXT("assert(ExplicitVisible:IsShown() and not InheritedHidden:IsShown())")));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudOptionAnchors,"WowUnreal.Hud.StockOptionsAnchors",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudOptionAnchors::RunTest(const FString&)
{
    FHudFixture F;
    F.Frames.SetUIScale(1.f);
    TestTrue(TEXT("Original options-list SetPoint overloads"),F.Lua.ExecuteString(TEXT(R"LUA(
        OptionPanel=CreateFrame('Frame','OptionPanel',UIParent); OptionPanel:SetSize(300,400); OptionPanel:SetPoint('TOPLEFT',UIParent,'TOPLEFT',100,-70)
        OptionRow=CreateFrame('Button','OptionRow',OptionPanel); OptionRow:SetSize(175,18); OptionRow:SetPoint('TOPLEFT',OptionPanel,0,-8)
        OptionRowText=OptionRow:CreateFontString('OptionRowText',nil,'GameFontNormal'); OptionRowText:SetText('Controls'); OptionRowText:SetPoint('LEFT',8,2)
        OptionRowToggle=CreateFrame('Button','OptionRowToggle',OptionRow); OptionRowToggle:SetSize(14,14); OptionRowToggle:SetPoint('TOPRIGHT',OptionRow,'TOPRIGHT',-6,-1)
        OptionRowText:SetPoint('RIGHT','$parentToggle','LEFT',-2,0)
        OptionNext=CreateFrame('Button','OptionNext',OptionPanel); OptionNext:SetSize(175,18); OptionNext:SetPoint('TOPLEFT','OptionRow',0,-18)
        OptionLabel=OptionPanel:CreateFontString('OptionLabel',nil,'GameFontNormal'); OptionLabel:SetSize(160,32); OptionLabel:SetPoint('TOPLEFT',OptionPanel,12,-60)
        OptionLabel:SetText('A long options description should wrap inside its explicitly sized text region instead of running beyond the window.')
    )LUA")));
    F.Frames.RefreshLayout();
    const auto Row=F.Frames.GetLayoutRect(F.Frames.FindFrame(TEXT("OptionRow")));
    const auto Next=F.Frames.GetLayoutRect(F.Frames.FindFrame(TEXT("OptionNext")));
    const auto Caption=F.Frames.GetRegionRect(TEXT("OptionRowText"));
    TestTrue(TEXT("Relative frame and numeric offsets retain TOPLEFT"),FMath::IsNearlyEqual(Row.X,100.) && FMath::IsNearlyEqual(Row.Y,78.));
    TestTrue(TEXT("Named relative frame accepts omitted relativePoint"),FMath::IsNearlyEqual(Next.X,100.) && FMath::IsNearlyEqual(Next.Y,96.));
    TestTrue(TEXT("Caption stays within its moving owner"),FMath::IsNearlyEqual(Caption.X,Row.X+8,0.1) && Caption.Y>=Row.Y-20 && Caption.Y<Row.Y+18);
    TestTrue(TEXT("Runtime $parent anchors resolve to the region's owner"),Caption.Z>100 && Caption.Z<175);
    const auto* Label=F.Frames.GetNamedFontString(TEXT("OptionLabel"));
    TestTrue(TEXT("The options description wraps at its declared width"),
        Label && FMath::IsNearlyEqual(Label->GetWrapTextAt(),160.f));
    TestTrue(TEXT("Wrapped text respects the description's fixed height"),
        FMath::IsNearlyEqual(F.Frames.GetRegionRect(TEXT("OptionLabel")).W,32.));
    TestTrue(TEXT("Clearing the fixed height reveals the full wrapped description"),
        F.Lua.ExecuteString(TEXT("OptionLabel:SetHeight(0)")) &&
        F.Frames.GetRegionRect(TEXT("OptionLabel")).W>32.);
    FWowFrameDef Title; Title.Name=TEXT("DecoratedTitleFrame"); Title.Parent=TEXT("UIParent"); Title.Width=200; Title.Height=40;
    Title.Anchors.Add({EWowAnchorPoint::CENTER,TEXT("UIParent"),EWowAnchorPoint::CENTER,0,0});
    FWowLayer Layer; FWowFontStringElement Text; Text.Name=TEXT("DecoratedTitle"); Text.Text=TEXT("Objectives|TInterface/OptionsFrame/Icon:0:0|t"); Layer.FontStrings.Add(Text); Title.Layers.Add(Layer);
    F.Frames.CreateFrame(Title);
    TestEqual(TEXT("XML icon markup does not print an asset path"),F.Frames.GetNamedFontString(TEXT("DecoratedTitle"))->GetText().ToString(),FString(TEXT("Objectives")));
    TestTrue(TEXT("Lua retains original inline markup"),F.Lua.ExecuteString(TEXT("assert(DecoratedTitle:GetText()=='Objectives|TInterface/OptionsFrame/Icon:0:0|t'); DecoratedTitle:SetText('|cffff0000Updated|r'); assert(DecoratedTitle:GetText()=='|cffff0000Updated|r')")));
    TestEqual(TEXT("Runtime markup also paints plain labels"),F.Frames.GetNamedFontString(TEXT("DecoratedTitle"))->GetText().ToString(),FString(TEXT("Updated")));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudBackdrop,"WowUnreal.Hud.StockBackdrops",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudBackdrop::RunTest(const FString&)
{
    FHudFixture F;
    const char* Xml="<Ui><Frame name='BackdropFixture' parent='UIParent'><Size x='300' y='200'/><Anchors><Anchor point='CENTER'/></Anchors><Backdrop bgFile='Background' edgeFile='Border' tile='true'><EdgeSize><AbsValue val='32'/></EdgeSize><TileSize><AbsValue val='16'/></TileSize><BackgroundInsets><AbsInset left='11' right='12' top='13' bottom='14'/></BackgroundInsets><Color r='0.2' g='0.3' b='0.4' a='0.8'/></Backdrop></Frame></Ui>";
    TArray<uint8> Bytes; Bytes.Append(reinterpret_cast<const uint8*>(Xml),FCStringAnsi::Strlen(Xml));
    const auto Parsed=FWowFrameXmlParser::ParseXml(Bytes,TEXT("BackdropFixture"));
    if(!TestTrue(TEXT("Stock XML backdrop parsed"),Parsed.Num()==1 && Parsed[0].FrameDef.Backdrop.IsSet())) return false;
    const auto& D=Parsed[0].FrameDef.Backdrop.GetValue();
    TestTrue(TEXT("Nested dimensions and all four insets retained"),D.EdgeSize==32 && D.TileSize==16 && D.InsetLeft==11 && D.InsetRight==12 && D.InsetTop==13 && D.InsetBottom==14);
    F.Frames.CreateFrame(Parsed[0].FrameDef);
    TestTrue(TEXT("Native XML backdrop and Lua mutations share state"),F.Lua.ExecuteString(TEXT(R"LUA(
        local d=BackdropFixture:GetBackdrop(); assert(d.edgeFile=='Border' and d.edgeSize==32 and d.insets.top==13)
        local r,g,b,a=BackdropFixture:GetBackdropColor(); assert(math.abs(r-.2)<.001 and math.abs(a-.8)<.001)
        BackdropFixture:SetBackdropBorderColor(.4,.5,.6,.7); r,g,b,a=BackdropFixture:GetBackdropBorderColor(); assert(math.abs(g-.5)<.001 and math.abs(a-.7)<.001)
        BackdropFixture:SetBackdrop(nil); assert(BackdropFixture:GetBackdrop()==nil)
        BackdropFixture:SetBackdrop({bgFile='Replacement',edgeFile='Edge',edgeSize=8.5,tile=true,tileSize=4,insets={left=2,right=3,top=4,bottom=5}})
        d=BackdropFixture:GetBackdrop(); assert(d.bgFile=='Replacement' and d.edgeSize==8.5 and d.insets.bottom==5)
    )LUA")));
    const auto Quads=UWowBackdropWidget::BuildQuads(D,FVector2f(300,200),1);
    int32 Background=0,Border=0;
    for(const auto& Q:Quads)
    {
        if(Q.Border) ++Border; else { ++Background; TestTrue(TEXT("Background honors XML insets"),Q.Rect.X>=11 && Q.Rect.Y>=13 && Q.Rect.X+Q.Rect.Z<=288.01f && Q.Rect.Y+Q.Rect.W<=186.01f); }
        TestTrue(TEXT("Backdrop atlas UVs do not cross neighboring strips"),Q.UV[0].X>=0 && Q.UV[3].X<=1 && Q.UV[0].Y>=0 && Q.UV[3].Y<=1);
    }
    TestTrue(TEXT("Background tiles and complete border geometry exist"),Background>1 && Border>8);
    TestTrue(TEXT("Tiny addon tile sizes have bounded geometry"),UWowBackdropWidget::BuildQuads(D,FVector2f(100000,100000),1).Num()<4500);
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudTextureTemplates,"WowUnreal.Hud.StockButtonTemplates",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudTextureTemplates::RunTest(const FString&)
{
    FString DataPath; if(!FParse::Value(FCommandLine::Get(),TEXT("wowdata="),DataPath)) return false;
    FMpqManager Mpq; if(!Mpq.Initialize(DataPath)) return false;
    FHudFixture F; F.Frames.SetMpqManager(&Mpq); FWowAssetCache Cache; F.Frames.SetAssetCache(&Cache);
    TestTrue(TEXT("Create font objects for stock button states"),F.Lua.ExecuteString(TEXT("GameFontNormal=CreateFont('GameFontNormal'); GameFontNormal:SetTextColor(1,.8,0); GameFontHighlight=CreateFont('GameFontHighlight'); GameFontHighlight:SetTextColor(1,1,1); GameFontDisable=CreateFont('GameFontDisable'); GameFontDisable:SetTextColor(.5,.5,.5)")));
    TArray<uint8> Bytes; if(!Mpq.ReadFile(TEXT("Interface\\FrameXML\\UIPanelTemplates.xml"),Bytes)) return false;
    for(const auto& Directive:FWowFrameXmlParser::ParseXml(Bytes,TEXT("OriginalButtonTemplates")))
    {
        if(Directive.Type==FWowXmlDirective::EType::Texture) F.Frames.LoadTextureDefinition(Directive.TextureDef,Directive.TextureParent);
        if(Directive.Type==FWowXmlDirective::EType::Frame && Directive.FrameDef.bVirtual) F.Frames.CreateFrame(Directive.FrameDef);
    }
    FWowFrameDef Button; Button.Name=TEXT("SkinButton"); Button.Parent=TEXT("UIParent"); Button.Inherits=TEXT("GameMenuButtonTemplate"); Button.Type=EWowFrameType::Button;
    Button.Width=144; Button.Height=21; Button.Anchors.Add({EWowAnchorPoint::CENTER,TEXT("UIParent"),EWowAnchorPoint::CENTER,0,0}); F.Frames.CreateFrame(Button);
    TestTrue(TEXT("Instantiate original game-menu button"),F.Lua.ExecuteString(TEXT("SkinButton:SetText('Stock button')")));
    const auto Handle=F.Frames.FindFrame(TEXT("SkinButton"));
    const auto* Normal=F.Frames.GetNamedTexture(F.Frames.EnsureButtonTexture(Handle,TEXT("Normal")));
    TestTrue(TEXT("Inherited texture resource loads from MPQ"),Normal && Normal->GetBrush().GetResourceObject());
    if(Normal) { const FBox2f UV=Normal->GetBrush().GetUVRegion(); TestTrue(TEXT("Inherited atlas crop retained"),UV.bIsValid && FMath::IsNearlyEqual(UV.Max.X,.625f) && FMath::IsNearlyEqual(UV.Max.Y,.6875f)); }
    TestTrue(TEXT("Font getters use inherited stock styles"),F.Lua.ExecuteString(TEXT("assert(SkinButton:GetNormalFontObject()==GameFontHighlight); SkinButton:SetDisabledFontObject(GameFontDisable); SkinButton:Disable()")));
    const auto* Text=F.Frames.GetPrimaryTextWidget(Handle);
    TestTrue(TEXT("Disabled caption receives the disabled font color"),Text && Text->GetColorAndOpacity().GetSpecifiedColor().ToFColorSRGB().R==128);
    TestTrue(TEXT("Normal font can change through original Lua API"),F.Lua.ExecuteString(TEXT("SkinButton:Enable(); SkinButton:SetNormalFontObject(GameFontNormal); assert(SkinButton:GetNormalFontObject()==GameFontNormal)")));
    TestTrue(TEXT("Updated normal caption color is visible"),Text && Text->GetColorAndOpacity().GetSpecifiedColor().ToFColorSRGB().G==204);
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudMinimapTracking,"WowUnreal.Hud.MinimapTracking",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudMinimapTracking::RunTest(const FString&)
{
    FString Path; if(!FParse::Value(FCommandLine::Get(),TEXT("wowdata="),Path)) return false; FMpqManager Mpq; if(!Mpq.Initialize(Path)) return false;
    auto& Dbc=FDbcStore::Get(); if(!Dbc.IsLoaded()) Dbc.LoadAll(Mpq); if(!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);
    FHudFixture F; TStrongObjectPtr<UWowConnectionManager> C(NewObject<UWowConnectionManager>()); auto& H=C->PacketHandler; H.EntityManager.LocalPlayerGuid=1;
    H.EntityManager.PromoteToTyped(1,WowTypeMask::PLAYER|WowTypeMask::UNIT); auto* P=H.EntityManager.GetLocalPlayer(); P->SetField(UnitField::HEALTH,449); P->SetField(UnitField::FACTIONTEMPLATE,12); P->SetField(UnitField::BYTES_0,1|(1<<8));
    F.Context.ConnectionManager=C.Get(); F.Context.EntityManager=&H.EntityManager;
    if(!TestTrue(TEXT("Stock single-selection menu, tuple types, saved common tracking, zoom and textures"),F.Lua.ExecuteString(TEXT(R"LUA(
        IdleWowUIState={}; Mini=CreateFrame('Minimap','Minimap',UIParent); Mini:SetSize(140,140); Mini:SetPoint('CENTER')
        assert(GetNumTrackingTypes()==13 and GetTrackingInfo(0)==nil and GetTrackingInfo(14)==nil)
        local name,icon,active,category=GetTrackingInfo(1); assert(name=='Repair' and icon=='Interface\\Minimap\\Tracking\\Repair' and active==nil and category=='other' and select('#',GetTrackingInfo(1))==4)
        SetTracking(1); assert(select(3,GetTrackingInfo(1))==1 and GetTrackingTexture()==icon and GetCVar('minimapTrackedInfo')=='MINIMAP_TRACKING_REPAIR')
        TrackTip=CreateFrame('GameTooltip','TrackTip',UIParent); TrackTip:SetOwner(Mini,'ANCHOR_RIGHT'); TrackTip:SetTracking(); assert(TrackTip:IsShown() and TrackTip:NumLines()==1 and TrackTip:GetSpell()==nil)
        SetTracking(2); assert(select(3,GetTrackingInfo(1))==nil and select(3,GetTrackingInfo(2))==1)
        SetTracking(999); assert(select(3,GetTrackingInfo(2))==1); SetTracking(nil); assert(GetTrackingTexture()=='Interface\\Minimap\\Tracking\\None')
        ZoomEvents=0; Mini:RegisterEvent('MINIMAP_UPDATE_ZOOM'); Mini:SetScript('OnEvent',function() ZoomEvents=ZoomEvents+1 end)
        Mini:SetZoom(5); Mini:SetZoom(5); assert(Mini:GetZoom()==5 and Mini:GetZoomLevels()==6 and ZoomEvents==1 and GetCVar('minimapZoom')=='5')
        Mini:SetZoom(9); assert(Mini:GetZoom()==5 and ZoomEvents==1); Mini:SetZoom(-1); assert(Mini:GetZoom()==0 and ZoomEvents==2)
        Mini:SetPlayerTexture('CustomArrow'); Mini:SetPlayerTextureWidth(18); Mini:SetPlayerTextureHeight(20); Mini:SetBlipTexture('CustomBlips'); Mini:SetStaticArrowTexture('CustomNorth')
    )LUA")))) return false;
    auto& V=WowMinimapUi::View(&F.Context); TestTrue(TEXT("Custom minimap assets retain their dimensions"),V.PlayerTexture==TEXT("CustomArrow") && V.PlayerSize.Equals(FVector2D(18,20)) && V.BlipTexture==TEXT("CustomBlips") && V.StaticArrowTexture==TEXT("CustomNorth"));
    P->SetField(UnitField::BYTES_0,1|(8<<8)); TestEqual(TEXT("Mage does not offer ammunition, poisons or stables"),WowMinimapUi::Tracking(&F.Context).Num(),12);
    H.KnownSpells.Add(1494); const auto Rows=WowMinimapUi::Tracking(&F.Context); TestTrue(TEXT("Only learned tracking auras enter the spell section"),Rows.Num()==13 && Rows[0].Spell==1494);
    P->Auras[0].bActive=true; P->Auras[0].SpellId=1494; WowLuaApi::UpdateMinimapState(F.Lua.GetState());
    TestTrue(TEXT("Server aura acknowledges the learned tracking spell"),F.Lua.ExecuteString(TEXT("local name,icon,active,category=GetTrackingInfo(1); assert(name=='Track Beasts' and active==1 and category=='spell' and GetTrackingTexture()==icon and GetCVar('minimapTrackedInfo')=='')")));
    P->Auras[0].bActive=false; WowLuaApi::UpdateMinimapState(F.Lua.GetState()); TestEqual(TEXT("Removed aura stops spell tracking"),WowMinimapUi::TrackingSpell(&F.Context),0u);
    auto& N=H.EntityManager.PromoteToTyped(2,WowTypeMask::UNIT); N.Entry=10; N.Movement.Position=FVector(10,0,0); N.SetField(UnitField::HEALTH,50); N.SetField(UnitField::FACTIONTEMPLATE,12); N.SetField(UnitField::NPC_FLAGS,0x1000); H.CreatureNameCache.Add(10,TEXT("Repair vendor"));
    V.CommonKey=TEXT("MINIMAP_TRACKING_REPAIR"); auto Blips=WowMinimapUi::Blips(&F.Context);
    TestTrue(TEXT("Only matching nearby friendly vendors appear"),Blips.Num()==1 && Blips[0].Guid==2 && Blips[0].Icon==8 && Blips[0].Name==TEXT("Repair vendor"));
    N.SetField(UnitField::FACTIONTEMPLATE,29); TestTrue(TEXT("Hostile vendor flags do not create friendly service dots"),WowMinimapUi::Blips(&F.Context).IsEmpty()); N.SetField(UnitField::FACTIONTEMPLATE,12);
    N.SetField(UnitField::NPC_FLAGS,0x1002);
    V.CommonKey.Empty(); H.QuestGiverStatuses.Add(2,10); Blips=WowMinimapUi::Blips(&F.Context); TestTrue(TEXT("Actual reward status is a completed quest dot"),Blips.Num()==1 && Blips[0].Icon==10);
    N.SetField(UnitField::FACTIONTEMPLATE,29);
    TestTrue(TEXT("A hostile faction change immediately hides stale reward signs in the minimap and world"),
        WowMinimapUi::QuestStatus(&F.Context,N)==0 && WowMinimapUi::Blips(&F.Context).IsEmpty());
    N.SetField(UnitField::FACTIONTEMPLATE,12);
    TestTrue(TEXT("A friendly questgiver recovers its still-valid status"), WowMinimapUi::QuestStatus(&F.Context,N)==10);
    N.SetField(UnitField::HEALTH,0);
    TestEqual(TEXT("A dead questgiver cannot retain a cached quest sign"), WowMinimapUi::QuestStatus(&F.Context,N),uint8(0));
    N.SetField(UnitField::HEALTH,50); N.SetField(UnitField::NPC_FLAGS,0x1000);
    TestTrue(TEXT("Removing the questgiver flag hides the cached sign"),
        WowMinimapUi::QuestStatus(&F.Context,N)==0 && WowMinimapUi::Blips(&F.Context).IsEmpty());
    N.SetField(UnitField::NPC_FLAGS,0x1002);
    H.QuestGiverStatuses.Add(2,2); TestTrue(TEXT("Trivial available quests require their tracking selection"),WowMinimapUi::Blips(&F.Context).IsEmpty()); V.CommonKey=TEXT("MINIMAP_TRACKING_TRIVIAL_QUESTS"); Blips=WowMinimapUi::Blips(&F.Context); TestTrue(TEXT("Low-level selection exposes the real quest status"),Blips.Num()==1 && Blips[0].Icon==9);
    H.QuestGiverStatuses.Empty(); V.CommonKey.Empty(); H.CreatureTypes.Add(10,1); P->SetField(PlayerField::BASE+0x36A,1); Blips=WowMinimapUi::Blips(&F.Context); TestTrue(TEXT("Tracking creature bitmasks uses DBC faction reaction"),Blips.Num()==1 && Blips[0].Icon==7);
    N.SetField(UnitField::BYTES_1,4<<16); TestTrue(TEXT("Untrackable units remain hidden"),WowMinimapUi::Blips(&F.Context).IsEmpty()); N.SetField(UnitField::BYTES_1,0); N.Movement.Position.X=200; TestTrue(TEXT("Dots outside the stock 0.8-radius bound are culled"),WowMinimapUi::Blips(&F.Context).IsEmpty()); H.EntityManager.Remove(2);
    auto& G=H.EntityManager.PromoteToTyped(3,WowTypeMask::GAMEOBJECT); G.Entry=100; G.SetField(GameObjectField::BYTES_1,19<<8); H.GameObjectTemplates.Add(100); H.GameObjectTemplates[100].Name=TEXT("Actual mailbox"); V.CommonKey=TEXT("MINIMAP_TRACKING_MAILBOX"); Blips=WowMinimapUi::Blips(&F.Context); TestTrue(TEXT("Mailboxes use the real gameobject type and query name"),Blips.Num()==1 && Blips[0].Guid==3 && Blips[0].Name==TEXT("Actual mailbox"));
    G.SetField(GameObjectField::FLAGS,0x10); TestTrue(TEXT("Not-selectable gameobjects do not leak tracking markers"),WowMinimapUi::Blips(&F.Context).IsEmpty());
    const auto East=WowMinimapUi::Offset(&F.Context,FVector::ZeroVector,FVector(0,-10,0),100,PI/2); V.Rotates=true; const auto Rotated=WowMinimapUi::Offset(&F.Context,FVector::ZeroVector,FVector(0,-10,0),100,PI/2); TestTrue(TEXT("Rotating minimap transforms markers into player-facing coordinates"),East.Equals(FVector2D(.05,0),.0001) && Rotated.Equals(FVector2D(0,.05),.0001));
    V.Rotates=false; F.Frames.MinimapZoom=0; TestTrue(TEXT("Stock outdoor and indoor radii differ"),FMath::IsNearlyEqual(WowMinimapUi::Radius(&F.Context),233.33333f,.001f) && WowMinimapUi::Radius(&F.Context,true)==150);
    TestTrue(TEXT("Local ping delivers numeric normalized coordinates through the original event"),F.Lua.ExecuteString(TEXT("Mini:RegisterEvent('MINIMAP_PING'); Mini:SetScript('OnEvent',function(self,event,unit,x,y) if event=='MINIMAP_PING' then assert(unit=='player' and type(x)=='number' and type(y)=='number'); PingSeen=true end end); Mini:PingLocation(14,7)"))); WowLuaApi::UpdateMinimapState(F.Lua.GetState());
    TestTrue(TEXT("Local ping is immediate without a group packet and responds to zoom"),F.Lua.ExecuteString(TEXT("assert(PingSeen); local x,y=Mini:GetPingPosition(); assert(math.abs(x-.1)<.001 and math.abs(y-.05)<.001); Mini:SetZoom(5); local xx,yy=Mini:GetPingPosition(); assert(xx>x and yy>y)")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudMinimapZoomProfiles, "WowUnreal.Hud.MinimapZoomProfiles",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FHudMinimapZoomProfiles::RunTest(const FString&)
{
    auto* World = UWorld::CreateWorld(EWorldType::Game, false);
    ON_SCOPE_EXIT { World->DestroyWorld(false); };
    auto* Player = World->SpawnActor<AActor>();
    auto* Room = World->SpawnActor<AActor>();
    if (!TestNotNull(TEXT("Local player actor"), Player) || !TestNotNull(TEXT("Room actor"), Room))
        return false;
    auto* PlayerRoot = NewObject<USceneComponent>(Player);
    Player->SetRootComponent(PlayerRoot);
    Player->AddInstanceComponent(PlayerRoot);
    PlayerRoot->RegisterComponent();

    // A solid floor inside a WMO group exercises the game's indoor atlas selection.
    auto* Floor = NewObject<UBoxComponent>(Room);
    Room->SetRootComponent(Floor);
    Room->AddInstanceComponent(Floor);
    Floor->SetBoxExtent(FVector(300, 300, 10));
    Floor->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
    Floor->SetCollisionObjectType(ECC_WorldStatic);
    Floor->SetCollisionResponseToAllChannels(ECR_Block);
    Floor->RegisterComponent();
    auto* Area = NewObject<UWowWmoAreaComponent>(Room);
    Room->AddInstanceComponent(Area);
    Area->RegisterComponent();
    auto& Group = Area->Groups.AddDefaulted_GetRef();
    Group.Collision = Floor;
    Group.Bounds = FBox(FVector(-8, -8, -2), FVector(8, 8, 8));

    TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& Entities = Connection->PacketHandler.EntityManager;
    constexpr uint64 First = 1, Second = 2;
    Entities.PromoteToTyped(First, WowTypeMask::PLAYER | WowTypeMask::UNIT);
    Entities.PromoteToTyped(Second, WowTypeMask::PLAYER | WowTypeMask::UNIT);

    const FString Account = TEXT("MinimapZoomProfiles-") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
    const FString OriginalCharacter = FWowSavedVariables::GetCharacterDirectory();
    const FString OriginalRealm = FPaths::GetPath(OriginalCharacter);
    const FString Sandbox = FPaths::Combine(FPaths::GetPath(FPaths::GetPath(OriginalRealm)), Account);
    ON_SCOPE_EXIT
    {
        FWowSavedVariables::SetIdentity(FPaths::GetCleanFilename(FPaths::GetPath(OriginalRealm)),
            FPaths::GetCleanFilename(OriginalRealm), FPaths::GetCleanFilename(OriginalCharacter));
        IFileManager::Get().DeleteDirectory(*Sandbox, false, true);
    };

    const FString AddonName = TEXT("IdleWowUI");
    FWowTocData Preferences;
    Preferences.SavedVariablesPerCharacter.Add(TEXT("IdleWowUIState"));
    const auto Load = [&](FHudFixture& Fixture, uint64 Guid, const TCHAR* Character)
    {
        Entities.LocalPlayerGuid = Guid;
        Fixture.Context.ConnectionManager = Connection.Get();
        Fixture.Context.EntityManager = &Entities;
        Fixture.Context.ResolveActor = [Player, Guid](uint64 Unit) -> AActor* { return Unit == Guid ? Player : nullptr; };
        FWowSavedVariables::SetIdentity(Account, TEXT("Offline"), Character);
        auto* Lua = Fixture.Lua.GetState();
        FWowSavedVariables::RegisterAddon(Lua, AddonName, Preferences);
        FWowSavedVariables::LoadForAddon(Lua, AddonName, Preferences);
        return Fixture.Lua.ExecuteString(TEXT("Mini=CreateFrame('Minimap','Minimap',UIParent)"));
    };
    const auto Update = [&](FHudFixture& Fixture, bool bIndoor)
    {
        Player->SetActorLocation(FVector(bIndoor ? 0 : 2000, 0, 120));
        WowLuaApi::UpdateMinimapState(Fixture.Lua.GetState());
        TestEqual(TEXT("Resolved atlas at the player's position"),
            WowMinimapUi::View(&Fixture.Context).Location.Minimap, bIndoor);
    };
    {
        FHudFixture Active;
        if (!Load(Active, First, TEXT("First"))) return false;
        TestTrue(TEXT("Fresh UI and both CVar defaults start at 3"), Active.Lua.ExecuteString(TEXT(
            "assert(Mini:GetZoom()==3 and GetCVarDefault('minimapZoom')=='3' and GetCVarDefault('MiniMapInsideZoom')=='3')")));
        Update(Active, false);
        TestTrue(TEXT("Fresh outdoor zoom and preferences"), Active.Lua.ExecuteString(TEXT(
            "assert(Mini:GetZoom()==3 and GetCVar('minimapZoom')=='3' and GetCVar('minimapInsideZoom')=='3')")));
        Update(Active, true);
        TestTrue(TEXT("Fresh indoor zoom"), Active.Lua.ExecuteString(TEXT("assert(Mini:GetZoom()==3); Mini:SetZoom(5)")));
        Update(Active, false);
        TestEqual(TEXT("Changing the room zoom keeps outdoor zoom 3"), Active.Frames.MinimapZoom, 3);
        if (!Active.Lua.ExecuteString(TEXT("Mini:SetZoom(1); Mini:SetZoom(0)"))) return false;
        Update(Active, true);
        TestTrue(TEXT("Room zoom returns to 5 and outdoor 0 stays saved separately"), Active.Lua.ExecuteString(TEXT(
            "assert(Mini:GetZoom()==5 and GetCVar('minimapZoom')=='0' and GetCVar('minimapInsideZoom')=='5')")));
        FWowSavedVariables::SaveAll(Active.Lua.GetState());
    }
    {
        FHudFixture Reloaded;
        if (!Load(Reloaded, First, TEXT("First"))) return false;
        Update(Reloaded, true);
        TestEqual(TEXT("Reloading the same character inside restores 5"), Reloaded.Frames.MinimapZoom, 5);
        Update(Reloaded, false);
        TestEqual(TEXT("The previously saved outdoor zoom 0 also survives"), Reloaded.Frames.MinimapZoom, 0);
    }
    {
        FHudFixture Other;
        if (!Load(Other, Second, TEXT("Second"))) return false;
        Update(Other, false);
        TestTrue(TEXT("A second character in the same process does not inherit the first profile"),
            Other.Lua.ExecuteString(TEXT("assert(Mini:GetZoom()==3 and GetCVar('minimaPZoom')=='3' and GetCVar('minimapInsideZoom')=='3')")));
        Update(Other, true);
        TestEqual(TEXT("The second character also starts at 3 indoors"), Other.Frames.MinimapZoom, 3);
    }
    {
        FHudFixture Returned;
        if (!Load(Returned, First, TEXT("First"))) return false;
        Update(Returned, false);
        TestTrue(TEXT("Returning to the first character restores its own two settings"),
            Returned.Lua.ExecuteString(TEXT("assert(Mini:GetZoom()==0 and GetCVar('minimapInsideZoom')=='5')")));
    }
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudMinimapPackets,"WowUnreal.Hud.MinimapPackets",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudMinimapPackets::RunTest(const FString&)
{
    FWowPacketHandler H; H.EntityManager.LocalPlayerGuid=1; TArray<uint8> Data;
    const auto U32=[&](uint32 V){Data.Append(reinterpret_cast<const uint8*>(&V),4);}; const auto U64=[&](uint64 V){Data.Append(reinterpret_cast<const uint8*>(&V),8);}; const auto Float=[&](float V){Data.Append(reinterpret_cast<const uint8*>(&V),4);};
    U32(2); U64(2); Data.Add(10); U64(3); Data.Add(8);
    H.QuestGiverStatuses.Add(9,5); for(int32 N=0;N<Data.Num();++N) {TArray<uint8> Prefix; Prefix.Append(Data.GetData(),N); H.HandlePacket(0x418,Prefix); TestTrue(TEXT("Partial status lists cannot publish earlier rows"),H.QuestGiverStatuses.Num()==1 && H.QuestGiverStatuses.FindRef(9)==5);}
    H.HandlePacket(0x418,Data); TestTrue(TEXT("Complete status list replaces stale rows atomically"),H.QuestGiverStatuses.Num()==2 && H.QuestGiverStatuses.FindRef(2)==10 && !H.QuestGiverStatuses.Contains(9));
    auto Invalid=Data; Invalid[12]=11; H.HandlePacket(0x418,Invalid); TestEqual(TEXT("Invalid status list does not publish"),H.QuestGiverStatuses.FindRef(2),uint8(10));
    Data.Reset(); U64(4); Data.Add(7); H.HandlePacket(0x183,Data); TestEqual(TEXT("Single questgiver updates use the same cache"),H.QuestGiverStatuses.FindRef(4),uint8(7));
    Data.Reset(); U32(0); H.HandlePacket(0x418,Data); TestTrue(TEXT("A valid empty status list clears markers"),H.QuestGiverStatuses.IsEmpty());
    Data.Reset(); U32(100); U32(19); U32(5); for(const char* S:{"Mailbox","","","","","",""}) {Data.Append(reinterpret_cast<const uint8*>(S),FCStringAnsi::Strlen(S)); Data.Add(0);} for(int32 I=0;I<24;++I) U32(I); Float(1); for(int32 I=0;I<6;++I) U32(0);
    H.GameObjectQueries.Add(100,1); for(int32 N=0;N<Data.Num();++N) {TArray<uint8> Prefix; Prefix.Append(Data.GetData(),N); H.HandlePacket(0x05F,Prefix); TestTrue(TEXT("Partial object queries retain pending state without publishing"),H.GameObjectTemplates.IsEmpty() && H.GameObjectQueries.Contains(100));}
    H.HandlePacket(0x05F,Data); TestTrue(TEXT("Original query layout supplies names, type and all lock data"),H.GameObjectTemplates.Contains(100) && H.GameObjectTemplates[100].Name==TEXT("Mailbox") && H.GameObjectTemplates[100].Type==19 && H.GameObjectTemplates[100].Data[23]==23 && !H.GameObjectQueries.Contains(100));
    H.GameObjectQueries.Add(101,1); Data.Reset(); U32(0x80000065); H.HandlePacket(0x05F,Data); TestTrue(TEXT("Missing query results are cached only for requested entries"),H.MissingGameObjects.Contains(101) && !H.GameObjectQueries.Contains(101));
    Data.Reset(); U64(1); Float(-8895); Float(-88); for(int32 N=0;N<Data.Num();++N) {TArray<uint8> Prefix; Prefix.Append(Data.GetData(),N); H.HandlePacket(0x1D5,Prefix); TestEqual(TEXT("Partial ping is atomic"),H.MinimapPingRevision,0u);} H.HandlePacket(0x1D5,Data); TestTrue(TEXT("Ping carries absolute world coordinates"),H.MinimapPingRevision==1 && H.MinimapPing.Position.Equals(FVector(-8895,-88,0)));
    Data[0]=9; H.HandlePacket(0x1D5,Data); TestEqual(TEXT("Non-group ping cannot spoof a marker"),H.MinimapPingRevision,1u);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudDeathState,"WowUnreal.Hud.DeathState",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudDeathState::RunTest(const FString&)
{
    FHudFixture F;
    TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& Handler = Connection->PacketHandler;
    F.Context.ConnectionManager = Connection.Get();
    F.Context.EntityManager = &Handler.EntityManager;
    Handler.EntityManager.LocalPlayerGuid = 1;
    auto& Player = Handler.EntityManager.PromoteToTyped(1, WowTypeMask::PLAYER | WowTypeMask::UNIT);
    Player.SetField(UnitField::MAXHEALTH, 100);
    Player.SetField(UnitField::HEALTH, 100);
    Player.SetField(PlayerField::FIELD_BYTES, 8);
    TestTrue(TEXT("Original FrameXML event listeners can observe transitions"),
        F.Lua.ExecuteString(TEXT(R"LUA(
            DeathEvents={}; DeathWatch=CreateFrame('Frame')
            for _,e in ipairs({'PLAYER_DEAD','PLAYER_ALIVE','PLAYER_UNGHOST','CORPSE_IN_RANGE','CORPSE_OUT_OF_RANGE'}) do
                DeathWatch:RegisterEvent(e)
            end
            DeathWatch:SetScript('OnEvent',function(self,event) table.insert(DeathEvents,event) end)
        )LUA")));
    WowLuaApi::UpdateDeathState(F.Lua.GetState());
    Player.SetField(UnitField::HEALTH, 0);
    WowLuaApi::UpdateDeathState(F.Lua.GetState());
    WowLuaApi::UpdateDeathState(F.Lua.GetState());
    TestTrue(TEXT("Repeated dead field updates produce one genuine death event"),
        F.Lua.ExecuteString(TEXT("assert(#DeathEvents==1 and DeathEvents[1]=='PLAYER_DEAD' and UnitIsDeadOrGhost('player') and not UnitIsGhost('player') and GetReleaseTimeRemaining()>350)")));

    Handler.HandlePacket(0x0269, {0x30, 0x75, 0x00, 0x00}); // 30,000 ms
    TestTrue(TEXT("The server's corpse delay is reported in seconds"),
        F.Lua.ExecuteString(TEXT("assert(GetCorpseRecoveryDelay()>28 and GetCorpseRecoveryDelay()<=30)")));
    Player.SetField(PlayerField::FLAGS, 0x10);
    Player.SetField(UnitField::HEALTH, 1);
    auto& Corpse = Handler.EntityManager.PromoteToTyped(2, WowTypeMask::CORPSE);
    Corpse.SetField(CorpseField::OWNER, 1);
    Corpse.Movement.Position = FVector(26, 0, 0);
    WowLuaApi::UpdateDeathState(F.Lua.GetState());
    TestTrue(TEXT("Ghost flag distinguishes released spirit from a living player"),
        F.Lua.ExecuteString(TEXT("assert(#DeathEvents==3 and DeathEvents[2]=='PLAYER_ALIVE' and DeathEvents[3]=='CORPSE_IN_RANGE' and UnitIsGhost('player') and UnitIsDeadOrGhost('player'))")));
    auto& Healer = Handler.EntityManager.PromoteToTyped(3, WowTypeMask::UNIT);
    Healer.SetField(UnitField::NPC_FLAGS, WowNpcFlags::SPIRIT_HEALER);
    Handler.GossipMenu.Guid = Healer.Guid;
    Handler.OfferSpiritHealer(Healer.Guid);
    TestTrue(TEXT("The stock cancel callback clears both the conversation and resurrection offer"),
        F.Lua.ExecuteString(TEXT("assert(CheckSpiritHealerDist()); CloseGossip(); assert(not CheckSpiritHealerDist())")) && !Handler.GossipMenu.Guid);
    Player.SetField(PlayerField::FLAGS, 0);
    Player.SetField(UnitField::HEALTH, 50);
    WowLuaApi::UpdateDeathState(F.Lua.GetState());
    TestTrue(TEXT("Returning to the body closes corpse interactions once"),
        F.Lua.ExecuteString(TEXT("assert(#DeathEvents==6 and DeathEvents[5]=='PLAYER_UNGHOST' and DeathEvents[6]=='CORPSE_OUT_OF_RANGE' and not UnitIsDeadOrGhost('player'))")));
    TestTrue(TEXT("Loot and Warden opcodes do not announce player death or resurrection"),
        FWowEventSystem::OpcodeToEvent(0x0163)!=TEXT("PLAYER_ALIVE") &&
        FWowEventSystem::OpcodeToEvent(0x02E7)!=TEXT("PLAYER_DEAD"));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudAreaZones,"WowUnreal.Hud.AreaZones",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudAreaZones::RunTest(const FString&)
{
    TestEqual(TEXT("World-state counters do not invent zone changes"),FWowEventSystem::OpcodeToEvent(0x2C3),FString(TEXT("UPDATE_WORLD_STATES")));
    FString Path; if(!FParse::Value(FCommandLine::Get(),TEXT("wowdata="),Path)) return false; FMpqManager Mpq; if(!Mpq.Initialize(Path)) return false;
    auto& Dbc=FDbcStore::Get(); if(!Dbc.IsLoaded()) Dbc.LoadAll(Mpq); if(!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);
    for(const auto Tile:{FIntPoint(10,9),FIntPoint(32,32),FIntPoint(31,48)}) for(int32 X:{0,5,15}) for(int32 Y:{0,11,15})
    {
        const auto Position=FWowCoordinate::AdtToUE(Tile.X*FWowCoordinate::TILE_SIZE+(X+.5f)*FWowCoordinate::CHUNK_SIZE,0,Tile.Y*FWowCoordinate::TILE_SIZE+(Y+.5f)*FWowCoordinate::CHUNK_SIZE);
        TestEqual(TEXT("Centered coordinates preserve the actual east/west chunk"),FWowCoordinate::WorldToChunk(Position).X,X);
        TestEqual(TEXT("Centered coordinates preserve the actual north/south chunk"),FWowCoordinate::WorldToChunk(Position).Y,Y);
    }
    FHudFixture F; TStrongObjectPtr<UWowConnectionManager> C(NewObject<UWowConnectionManager>()); auto& H=C->PacketHandler;
    F.Context.ConnectionManager=C.Get(); F.Context.EntityManager=&H.EntityManager; H.EntityManager.LocalPlayerGuid=1;
    auto& Player=H.EntityManager.PromoteToTyped(1,WowTypeMask::PLAYER|WowTypeMask::UNIT); Player.SetField(UnitField::BYTES_0,1|(1<<8));
    H.ServerAreaMapId=H.CurrentMapId=0; H.ServerZoneId=12; H.ServerAreaId=9;
    TestTrue(TEXT("Server area initializes the real Northshire subzone before terrain"),F.Lua.ExecuteString(TEXT("assert(GetZoneText()=='Elwynn Forest' and GetRealZoneText()=='Elwynn Forest' and GetSubZoneText()=='Northshire Valley' and GetMinimapZoneText()=='Northshire Valley' and not IsFlyableArea())")));
    uint32 Area=1519; F.Context.ResolveArea=[&]{return Area;};
    TestTrue(TEXT("Loaded terrain replaces the fallback with the actual city"),F.Lua.ExecuteString(TEXT("assert(GetZoneText()=='Stormwind City' and GetSubZoneText()=='' and GetMinimapZoneText()=='Stormwind City')")));
    TestTrue(TEXT("Stormwind is friendly territory for a human"),F.Lua.ExecuteString(TEXT("assert(GetZonePVPInfo()=='friendly')")));
    Player.SetField(UnitField::BYTES_0,2|(1<<8));
    TestTrue(TEXT("Stormwind is hostile territory for an orc"),F.Lua.ExecuteString(TEXT("assert(GetZonePVPInfo()=='hostile')")));
    H.CurrentMapId=1; Area=1637;
    TestTrue(TEXT("Orgrimmar is friendly territory for an orc"),F.Lua.ExecuteString(TEXT("assert(GetZonePVPInfo()=='friendly')")));
    Player.SetField(UnitField::BYTES_0,1|(1<<8));
    TestTrue(TEXT("Orgrimmar is hostile territory for a human"),F.Lua.ExecuteString(TEXT("assert(GetZonePVPInfo()=='hostile')")));
    H.CurrentMapId=0;
    Area=14;
    TestTrue(TEXT("An area from a different map cannot override current server state"),F.Lua.ExecuteString(TEXT("assert(GetMinimapZoneText()=='Northshire Valley')")));
    H.CurrentMapId=1;
    TestTrue(TEXT("Actual map changes select the correct zone rather than Elwynn"),F.Lua.ExecuteString(TEXT("assert(GetZoneText()=='Durotar' and GetSubZoneText()=='')")));
    H.CurrentMapId=530;
    TestTrue(TEXT("Unknown positions do not invent a zone"),F.Lua.ExecuteString(TEXT("assert(GetZoneText()=='' and GetMinimapZoneText()=='' and not IsFlyableArea())")));
    Area=3483;
    TestTrue(TEXT("Real Outland areas enable flight conditions"),F.Lua.ExecuteString(TEXT("assert(GetZoneText()=='Hellfire Peninsula' and IsFlyableArea())")));
    H.CurrentMapId=571; Area=4395;
    TestTrue(TEXT("Dalaran respects its actual no-fly area flag"),F.Lua.ExecuteString(TEXT("assert(GetZoneText()=='Dalaran' and not IsFlyableArea())")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudInteriorAreas,"WowUnreal.Hud.InteriorAreas",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudInteriorAreas::RunTest(const FString&)
{
    FString Path; if(!FParse::Value(FCommandLine::Get(),TEXT("wowdata="),Path)) return false; FMpqManager Mpq; if(!Mpq.Initialize(Path)) return false;
    auto& Dbc=FDbcStore::Get(); if(!Dbc.IsLoaded()) Dbc.LoadAll(Mpq); if(!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);
    FHudFixture F; TStrongObjectPtr<UWowConnectionManager> C(NewObject<UWowConnectionManager>()); auto& H=C->PacketHandler;
    H.EntityManager.LocalPlayerGuid=1; H.EntityManager.PromoteToTyped(1,WowTypeMask::PLAYER|WowTypeMask::UNIT); F.Context.ConnectionManager=C.Get(); F.Context.EntityManager=&H.EntityManager; F.Context.ResolveArea=[]{return 9u;};
    auto& W=WowMinimapUi::View(&F.Context).Location; W.ZoneName=TEXT("Northshire Abbey"); W.SubzoneName=TEXT("Main Hall"); W.Indoors=W.Minimap=true;
    TestTrue(TEXT("Original WMO names override display text while the real channel zone stays Elwynn"),F.Lua.ExecuteString(TEXT("assert(GetRealZoneText()=='Elwynn Forest' and GetZoneText()=='Northshire Abbey' and GetSubZoneText()=='Main Hall' and GetMinimapZoneText()=='Main Hall' and IsIndoors() and not IsOutdoors())")));
    F.Context.ResolveArea=[]{return 24u;}; TestTrue(TEXT("A root name already equal to the terrain subzone does not replace its parent zone"),F.Lua.ExecuteString(TEXT("assert(GetZoneText()=='Elwynn Forest' and GetSubZoneText()=='Main Hall')")));
    W=FWowWmoLocation(); F.Context.ResolveArea=[]{return 9u;}; TestTrue(TEXT("Leaving the building restores terrain text and outdoor state"),F.Lua.ExecuteString(TEXT("assert(GetZoneText()=='Elwynn Forest' and GetSubZoneText()=='Northshire Valley' and GetMinimapZoneText()=='Northshire Valley' and IsOutdoors() and not IsIndoors())")));
    H.CurrentMapId=571; F.Context.ResolveArea=[]{return 4395u;};
    const auto* Floor=Dbc.MapUi().Floors().FindByPredicate([](const auto& A){return A.MapId==571 && A.Index==2;}); if(!TestNotNull(TEXT("Actual Dalaran underground floor definition exists"),Floor)) return false;
    W.FloorId=Floor->Id; H.EntityManager.GetLocalPlayer()->Movement.Position=FVector((Floor->MinY+Floor->MaxY)/2,(Floor->MinX+Floor->MaxX)/2,600);
    TestTrue(TEXT("Current-zone map automatically follows the resolved WMO dungeon floor and player projection"),F.Lua.ExecuteString(TEXT("SetMapToCurrentZone(); assert(GetMapInfo()=='Dalaran' and GetCurrentMapDungeonLevel()==2); local x,y=GetPlayerMapPosition('player'); assert(math.abs(x-.5)<.001 and math.abs(y-.5)<.001)")));
    W.FloorId=0; return TestTrue(TEXT("Returning outside restores Dalaran's terrain floor"),F.Lua.ExecuteString(TEXT("SetMapToCurrentZone(); assert(GetCurrentMapDungeonLevel()==1)")));
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudFrameReparent,"WowUnreal.Hud.FrameReparentVisibility",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudFrameReparent::RunTest(const FString&)
{
    FHudFixture F;
    return TestTrue(TEXT("Reparenting updates child traversal, event visibility and descendant geometry without stale links"),F.Lua.ExecuteString(TEXT(R"LUA(
        TreeA=CreateFrame('Frame','TreeA',UIParent); TreeA:SetSize(200,200); TreeA:SetPoint('TOPLEFT',UIParent,'TOPLEFT',0,0)
        TreeB=CreateFrame('Frame','TreeB',UIParent); TreeB:SetSize(100,100); TreeB:SetPoint('TOPLEFT',UIParent,'TOPLEFT',300,0)
        TreeChild=CreateFrame('Frame','TreeChild',TreeA); TreeChild:SetSize(40,40); TreeChild:SetPoint('TOPLEFT',TreeB,'TOPLEFT',10,-10)
        TreeLeaf=CreateFrame('Frame','TreeLeaf',TreeChild); TreeLeaf:SetAllPoints(TreeChild)
        assert(TreeA:GetNumChildren()==1 and TreeB:GetNumChildren()==0 and TreeChild:GetNumChildren()==1)
        TreeShows=0; TreeHides=0; TreeLeaf:SetScript('OnShow',function() TreeShows=TreeShows+1 end); TreeLeaf:SetScript('OnHide',function() TreeHides=TreeHides+1 end)
        TreeChild:SetParent(TreeB); assert(TreeA:GetNumChildren()==0 and TreeB:GetNumChildren()==1 and TreeB:GetChildren()==TreeChild)
        TreeA:Hide(); assert(TreeLeaf:IsVisible() and TreeHides==0)
        TreeB:Hide(); assert(not TreeLeaf:IsVisible() and TreeHides==1); TreeB:Show(); assert(TreeLeaf:IsVisible() and TreeShows==1)
        TreeB:SetScale(.5); assert(math.abs(TreeChild:GetWidth()-40)<.001 and math.abs(TreeLeaf:GetWidth()-40)<.001)
    )LUA")));
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudWorldMap,"WowUnreal.Hud.WorldMapApi",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudWorldMap::RunTest(const FString&)
{
    FString Path; if(!FParse::Value(FCommandLine::Get(),TEXT("wowdata="),Path)) return false; FMpqManager Mpq; if(!Mpq.Initialize(Path)) return false;
    auto& Dbc=FDbcStore::Get(); if(!Dbc.IsLoaded()) Dbc.LoadAll(Mpq); if(!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);
    FWowAssetCache Cache; FHudFixture F; F.Frames.SetMpqManager(&Mpq); F.Frames.SetAssetCache(&Cache); TStrongObjectPtr<UWowConnectionManager> C(NewObject<UWowConnectionManager>()); auto& H=C->PacketHandler; H.EntityManager.LocalPlayerGuid=1;
    H.EntityManager.PromoteToTyped(1,WowTypeMask::PLAYER|WowTypeMask::UNIT); auto* P=H.EntityManager.GetLocalPlayer(); P->Movement.Position={-8895,-88,86}; P->SetField(UnitField::HEALTH,449);
    F.Context.ConnectionManager=C.Get(); F.Context.EntityManager=&H.EntityManager; F.Context.ResolveArea=[]{return 9u;};
    TestTrue(TEXT("Original map selection uses sorted localized zones and raw DBC IDs"),F.Lua.ExecuteString(TEXT(R"LUA(
        SetMapToCurrentZone(); assert(GetCurrentMapAreaID()==31 and GetCurrentMapContinent()==2 and GetCurrentMapZone()>0)
        assert(GetMapInfo()=='Elwynn' and select('#',GetMapInfo())==3)
        local x,y=GetPlayerMapPosition('player'); assert(x>0 and x<1 and y>0 and y<1); assert(GetPlayerMapPosition('target')==0)
        local zone=GetCurrentMapZone(); assert(select(zone,GetMapZones(2))=='Elwynn Forest')
        SetMapZoom(2); assert(GetMapInfo()=='Azeroth' and GetCurrentMapZone()==0 and GetCurrentMapAreaID()==15)
        local x,y=GetPlayerMapPosition('player'); assert(x>0 and x<1 and y>0 and y<1)
        assert(UpdateMapHighlight(x,y)=='Elwynn Forest','physical continent hit mask'); ProcessMapClick(x,y); assert(GetMapInfo()=='Elwynn'); SetMapZoom(2)
        ZoomOut(); assert(GetCurrentMapContinent()==0 and GetMapInfo()==nil); x,y=GetPlayerMapPosition('player'); assert(x>0 and x<1 and y>0 and y<1)
        ZoomOut(); assert(GetCurrentMapContinent()==-1 and GetPlayerMapPosition('player')==0)
        SetMapByID(504); assert(GetCurrentMapAreaID()==505 and GetMapInfo()=='Dalaran' and GetCurrentMapDungeonLevel()==1 and GetNumDungeonMapLevels()==2)
        SetDungeonMapLevel(2); assert(GetCurrentMapDungeonLevel()==2); SetMapToCurrentZone(); assert(GetCurrentMapAreaID()==31)
        local f=CreateFrame('QuestPOIFrame','MapBlobFixture',UIParent); assert(f:GetObjectType()=='QuestPOIFrame')
        f:SetFillTexture('Interface\\WorldMap\\UI-QuestBlob-Inside'); f:SetBorderTexture('Interface\\WorldMap\\UI-QuestBlob-Outside')
        f:SetAlpha(255); assert(f:GetAlpha()==1); f:SetFillAlpha(500); f:SetBorderAlpha(-4); f:SetMergeThreshold(1); f:SetNumSplinePoints(1)
        CreateWorldMapArrowFrame(UIParent); assert(PlayerArrowFrame and PlayerArrowEffectFrame)
        assert(GetCVarDefault('questPOI')=='1' and GetCVarBool('questPOI')); SetupFullscreenScale(MapBlobFixture); assert(MapBlobFixture:GetScale()>0 and MapBlobFixture:GetScale()<=1)
        assert(GetNumBattlefieldVehicles()==0 and GetBattlefieldVehicleInfo(1)==nil)
    )LUA")));
    TestTrue(TEXT("Empty battlefield positions return numeric map coordinates"),F.Lua.ExecuteString(TEXT(R"LUA(
        assert(GetNumBattlefieldPositions()==0 and GetNumBattlefieldFlagPositions()==0)
        for _,getPosition in ipairs({GetBattlefieldPosition,GetBattlefieldFlagPosition}) do
            local x,y,name=getPosition(1)
            assert(x==0 and y==0 and name==nil)
        end
    )LUA")));
    H.PlayerNameCache.Add(42,TEXT("Teammate"));
    H.PlayerIdentities.Add(42,{1,0,1,TEXT("")});
    H.Pvp.Positions.Add({42,{-8895,-88}});
    H.Pvp.Flags.Add({42,{-8895,-88}});
    TestTrue(TEXT("Populated battlefield positions keep their coordinates and tokens and return zeroes outside the list"),F.Lua.ExecuteString(TEXT(R"LUA(
        local x,y,name=GetBattlefieldPosition(1)
        local fx,fy,faction=GetBattlefieldFlagPosition(1)
        assert(x>0 and y>0 and name=='Teammate' and fx==x and fy==y and faction=='Alliance')
        for _,getPosition in ipairs({GetBattlefieldPosition,GetBattlefieldFlagPosition}) do
            for _,index in ipairs({0,2,40}) do
                local emptyX,emptyY,token=getPosition(index)
                assert(emptyX==0 and emptyY==0 and token==nil)
            end
        end
    )LUA")));
    FWowQuestLogEntry Q; Q.QuestId=783; H.QuestLog.Add(Q); FWowQuestTemplate T; T.Id=783; T.CreatureId[0]=1; T.CreatureCount[0]=5; T.CompletedText=TEXT("Return to Marshal McBride"); H.QuestTemplates.Add(783,T);
    TestTrue(TEXT("An uncached quest target requests its name without inventing an objective"),F.Lua.ExecuteString(TEXT("assert(GetQuestLogLeaderBoard(1,1)=='…')")) && WowMapUi::View(&F.Context).ObjectiveNameRequests.Contains(1));
    H.CreatureNameCache.Add(1,TEXT("Kobold Vermin"));
    H.QuestTemplates[783].CreatureId[1]=0x80000002u; H.QuestTemplates[783].CreatureCount[1]=1;
    H.GameObjectTemplates.FindOrAdd(2).Name=TEXT("Supply Crate");
    TestTrue(TEXT("Creature and gameobject objectives resolve their own template namespaces"),F.Lua.ExecuteString(TEXT("assert(GetQuestLogLeaderBoard(1,1)=='Kobold Vermin: 0/5'); local text,kind=GetQuestLogLeaderBoard(2,1); assert(text=='Supply Crate: 0/1' and kind=='object')")));
    FWowQuestLogEntry Exploration;
    Exploration.QuestId=62;
    H.QuestLog.Add(Exploration);
    auto& ExplorationTemplate=H.QuestTemplates.FindOrAdd(62);
    ExplorationTemplate.Id=62;
    ExplorationTemplate.AreaDescription=TEXT("Scout through the Fargodeep Mine");
    ExplorationTemplate.CompletedText=TEXT("Return to Marshal Dughan at Goldshire in Elwynn Forest.");
    TestTrue(TEXT("An incomplete exploration quest reports its event before the return text"),F.Lua.ExecuteString(TEXT(R"LUA(
        assert(GetNumQuestLeaderBoards(2)==1)
        local text,kind,done=GetQuestLogLeaderBoard(1,2)
        assert(text=='Scout through the Fargodeep Mine' and kind=='event' and done==nil)
        assert(GetQuestLogLeaderBoard(2,2)==nil)
    )LUA")));
    ExplorationTemplate.CreatureId[0]=1;
    ExplorationTemplate.CreatureCount[0]=5;
    H.QuestLog.Last().State=1;
    TestTrue(TEXT("A completed event still precedes regular objectives and reports numeric completion"),F.Lua.ExecuteString(TEXT(R"LUA(
        assert(GetNumQuestLeaderBoards(2)==2)
        local text,kind,done=GetQuestLogLeaderBoard(1,2)
        assert(text=='Scout through the Fargodeep Mine' and kind=='event' and done==1)
        assert(GetQuestLogLeaderBoard(2,2)=='Kobold Vermin: 0/5')
    )LUA")));
    H.QuestLog.Pop();
    H.QuestTemplates.Remove(62);
    FWowPacketHandler::FQuestPoi Poi; Poi.MapId=0; Poi.AreaId=30; Poi.Objective=0; Poi.Points={{-8900,-100},{-8880,-100},{-8880,-80},{-8900,-80}}; H.QuestPois.Add(783,{Poi});
    auto ReturnPoi=Poi; ReturnPoi.Objective=-1; ReturnPoi.AreaId=301; H.QuestPois[783].Insert(ReturnPoi,0);
    TestTrue(TEXT("Real quest polygons and objective indexes feed original map APIs"),F.Lua.ExecuteString(TEXT(R"LUA(
        assert(QuestMapUpdateAllQuests()==1); local q,i=QuestPOIGetQuestIDByVisibleIndex(1); assert(q==783 and i==1)
        SelectQuestLogEntry(2); assert(GetQuestLogCompletionText(1)=='Return to Marshal McBride' and GetQuestLogCompletionText()=='','explicit quest index must not read the selection')
        QuestPOIUpdateIcons(); local complete,x,y,objective=QuestPOIGetIconInfo(783); assert(not complete and x>0 and y>0 and objective==0)
        assert(GetQuestWorldMapAreaID(783)==30); MapBlobFixture:DrawQuestBlob(783,true)
        local log,n=MapBlobFixture:UpdateMouseOverTooltip(x,y); assert(log==1 and n==1 and MapBlobFixture:GetTooltipIndex(1)==0)
        MapBlobFixture:DrawQuestBlob(783,false); assert(MapBlobFixture:UpdateMouseOverTooltip(x,y)==nil)
        SetMapZoom(2); assert(QuestMapUpdateAllQuests()==0); SetMapToCurrentZone()
    )LUA")));
    const auto* Blob=WowMapUi::View(&F.Context).Blobs.Find(F.Frames.FindFrame(TEXT("MapBlobFixture")));
    H.QuestTemplates[783].Objectives=TEXT("Speak with Marshal McBride."); H.QuestTemplates[783].CompletedText.Empty();
    TestTrue(TEXT("An empty completion string falls back to actual quest objectives"),F.Lua.ExecuteString(TEXT("assert(GetQuestLogCompletionText(1)=='Speak with Marshal McBride.')")));
    H.QuestTemplates[783].CompletedText=TEXT("Other completion"); H.QuestTemplates[783].Flags|=0x40000;
    TestTrue(TEXT("Auto-complete quest flags use the objective summary"),F.Lua.ExecuteString(TEXT("assert(GetQuestLogCompletionText(1)=='Speak with Marshal McBride.')")));
    TestTrue(TEXT("Blob properties use the original bounded ranges"),Blob && Blob->FillAlpha==255 && Blob->BorderAlpha==0 && Blob->MergeThreshold==.5f && Blob->SplinePoints==8);
    TestTrue(TEXT("Original map art can be queued while retaining Lua texture state"),F.Lua.ExecuteString(TEXT("MapQueueTex=UIParent:CreateTexture('MapQueueTex'); MapQueueTex:SetTexture('Interface\\\\WorldMap\\\\Elwynn\\\\Elwynn1'); MapQueueTex:SetTexCoord(.2,.8,.1,.9); MapQueueTex:SetAlpha(.4); assert(MapQueueTex:GetTexture()=='Interface\\\\WorldMap\\\\Elwynn\\\\Elwynn1')")));
    TestEqual(TEXT("The map does not decode a new atlas in its Lua callback"),F.Context.Map->PendingArt.Num(),1);
    WowLuaApi::UpdateMapArt(F.Lua.GetState()); auto* Art=F.Frames.GetNamedTexture(TEXT("MapQueueTex"));
    TestTrue(TEXT("The deferred upload preserves opacity and cropped UVs"),Art && Art->GetBrush().GetResourceObject() && FMath::IsNearlyEqual(Art->GetRenderOpacity(),.4f) && FBox2f(Art->GetBrush().GetUVRegion()).Min.Equals(FVector2f(.2f,.1f)));
    F.Lua.ExecuteString(TEXT("MapQueueTex:SetTexture('Interface\\\\WorldMap\\\\Elwynn\\\\Elwynn2'); MapQueueTex:SetTexture(nil)")); WowLuaApi::UpdateMapArt(F.Lua.GetState());
    TestTrue(TEXT("Clearing pending art prevents a stale asynchronous result"),Art && Art->GetBrush().DrawAs==ESlateBrushDrawType::NoDrawType && F.Context.Map->PendingArt.IsEmpty());
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudZoneMinimapBaseTiles, "WowUnreal.Hud.ZoneMinimapBaseTiles",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FHudZoneMinimapBaseTiles::RunTest(const FString&)
{
    FString Path;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open original WorldMap art"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Path) && Mpq.Initialize(Path))) return false;

    FHudFixture F;
    FWowAssetCache Cache;
    F.Frames.SetMpqManager(&Mpq);
    F.Frames.SetAssetCache(&Cache);

    if (!TestTrue(TEXT("Set all twelve original Alterac base tiles through the normal texture method"),
        F.Lua.ExecuteString(TEXT(R"LUA(
            local zone = CreateFrame('Frame', 'BattlefieldMinimap', UIParent)
            local large = CreateFrame('Frame', 'QAFullMapForTiles', UIParent)
            for i = 1, 12 do
                local tile = zone:CreateTexture('BattlefieldMinimap'..i, 'BACKGROUND')
                tile:SetTexture('Interface\\WorldMap\\Alterac\\Alterac'..i)
            end
            QAFullMapTile = large:CreateTexture('QAFullMapTile', 'BACKGROUND')
            QAZoneMapOverlay = zone:CreateTexture('BattlefieldMinimapOverlay1', 'ARTWORK')
        )LUA")))) return false;

    TestTrue(TEXT("Zone Map base art does not enter the deferred queue"), WowMapUi::View(&F.Context).PendingArt.IsEmpty());
    for (int32 Index = 1; Index <= 12; ++Index)
    {
        const FString Name = FString::Printf(TEXT("BattlefieldMinimap%d"), Index);
        const auto* Tile = F.Frames.GetNamedTexture(Name);
        TestTrue(*FString::Printf(TEXT("%s has a brush before the first queue tick"), *Name),
            Tile && Tile->GetBrush().GetResourceObject());
    }
    TestTrue(TEXT("Other world-map art follows the ordinary deferred path"), F.Lua.ExecuteString(TEXT(R"LUA(
        QAFullMapTile:SetTexture('Interface\\WorldMap\\Elwynn\\Elwynn3')
        QAZoneMapOverlay:SetTexture('Interface\\WorldMap\\Elwynn\\Elwynn4')
    )LUA")));
    TestEqual(TEXT("The large map and Zone Map overlay are both deferred"), WowMapUi::View(&F.Context).PendingArt.Num(), 2);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudChannels,"WowUnreal.Hud.ChannelApi",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudChannels::RunTest(const FString&)
{
    FString Path; if(!FParse::Value(FCommandLine::Get(),TEXT("wowdata="),Path)) return false; FMpqManager Mpq; if(!Mpq.Initialize(Path)) return false;
    auto& Dbc=FDbcStore::Get(); if(!Dbc.IsLoaded()) Dbc.LoadAll(Mpq); if(!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);
    TestTrue(TEXT("Client channel definitions include localized shortcuts"),Dbc.ItemUi().ChatChannels().Num()>2);
    FHudFixture F; TStrongObjectPtr<UWowConnectionManager> C(NewObject<UWowConnectionManager>()); auto& H=C->PacketHandler; H.EntityManager.LocalPlayerGuid=1; H.PlayerNameCache.Add(1,TEXT("Main"));
    FWowChannel Channel; Channel.Name=TEXT("QaChannel"); Channel.Number=4; Channel.Flags=1; Channel.Count=1; Channel.RosterKnown=true; Channel.Members.Add({1,3}); H.Channels.Add(Channel);
    F.Context.ConnectionManager=C.Get(); F.Context.EntityManager=&H.EntityManager;
    F.Frames.UpdateMouseHover(100*F.Frames.GetScreenScale(),200*F.Frames.GetScreenScale());
    return TestTrue(TEXT("Original channel lists, member roles, selection, categories and window filters use real cache state"),F.Lua.ExecuteString(TEXT(R"LUA(
        local x,y=GetCursorPosition(); local scale=UIParent:GetEffectiveScale(); assert(math.abs(x/scale-100)<.001 and math.abs(y/scale-(UIParent:GetHeight()-200))<.001,'viewport-local bottom-left cursor')
        CursorMenu=CreateFrame('Frame','CursorMenu',UIParent); CursorMenu:SetSize(100,80); CursorMenu:SetPoint('TOPLEFT',nil,'BOTTOMLEFT',100,200)
        local _,_,relative=CursorMenu:GetPoint(); assert(relative=='BOTTOMLEFT' and math.abs(CursorMenu:GetTop()-200)<.001,'nil relative frame retains explicit anchor')
        local n,name,unknown=GetChannelName('qachannel'); assert(n==4 and name=='QaChannel' and unknown==0)
        assert(GetChannelName(4)==4 and GetChannelName(9)==0 and select('#',GetChannelList())==2)
        local number,channel=GetChannelList(); assert(number==4 and channel=='QaChannel')
        assert(GetChatWindowChannels(1)=='QaChannel' and GetChatWindowChannels(2)==nil)
        AddChatWindowChannel(2,'QaChannel'); assert(GetChatWindowChannels(2)=='QaChannel'); RemoveChatWindowChannel(2,'QaChannel'); assert(GetChatWindowChannels(2)==nil)
        local custom,selected
        for i=1,GetNumDisplayChannels() do local name,header,collapsed,num,count,active,category=GetChannelDisplayInfo(i); if header and category=='CHANNEL_CATEGORY_CUSTOM' then custom=i end; if not header and num==4 then assert(name=='QaChannel' and active==1 and count==1 and category=='CHANNEL_CATEGORY_CUSTOM'); selected=i end end
        assert(custom and selected); SetSelectedDisplayChannel(selected); assert(GetSelectedDisplayChannel()==selected and GetNumChannelMembers(selected)==1)
        local name,owner,moderator,muted=GetChannelRosterInfo(selected,1); assert(name=='Main' and owner==1 and moderator==1 and muted==nil and select('#',GetChannelRosterInfo(selected,1))==6)
        assert(IsDisplayChannelOwner(selected)==1,'owner indexed'); assert(IsDisplayChannelModerator(selected)==1,'moderator indexed'); assert(IsDisplayChannelOwner()==1,'owner selected'); assert(IsDisplayChannelModerator()==1,'moderator selected'); assert(GetActiveVoiceChannel()==nil,'voice disabled')
        CollapseChannelHeader(custom); assert(GetSelectedDisplayChannel()==nil,'collapsed selection '..tostring(GetSelectedDisplayChannel())); ExpandChannelHeader(custom); assert(GetSelectedDisplayChannel()==selected,'expanded selection '..tostring(GetSelectedDisplayChannel())..' expected '..selected)
    )LUA")));
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudChannelSlashLists, "WowUnreal.Hud.ChannelSlashLists",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FHudChannelSlashLists::RunTest(const FString&)
{
    FHudFixture F;
    TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& Handler = Connection->PacketHandler;
    F.Context.ConnectionManager = Connection.Get();
    F.Context.EntityManager = &Handler.EntityManager;
    auto& Second = Handler.Channels.AddDefaulted_GetRef();
    Second.Name = TEXT("QaRoster");
    Second.Number = 4;
    auto& First = Handler.Channels.AddDefaulted_GetRef();
    First.Name = TEXT("General - Goldshire");
    First.Id = 1;
    First.Number = 1;
    auto& Leaving = Handler.Channels.AddDefaulted_GetRef();
    Leaving.Name = TEXT("Departure");
    Leaving.Number = 5;
    Leaving.Leaving = true;
    Leaving.RequestAt = FPlatformTime::Seconds();

    if (!TestTrue(TEXT("The local list is ordered and has the stock positional event shape"),
        F.Lua.ExecuteString(TEXT(R"LUA(
            QaChannelLists={}
            local watcher=CreateFrame('Frame')
            watcher:RegisterEvent('CHAT_MSG_CHANNEL_LIST')
            watcher:SetScript('OnEvent',function(_,_,...) table.insert(QaChannelLists,{...}) end)
            assert(select('#',ListChannels())==0)
            assert(#QaChannelLists==1 and #QaChannelLists[1]==13)
            local event=QaChannelLists[1]
            assert(event[1]=='[1. General - Goldshire] [4. QaRoster] ' and event[4]=='' and event[8]==0)
        )LUA")))) return false;

    auto& Chat = Handler.Channels[0].ChatRoster;
    Chat.Emplace(FWowChannelChatRoster{{{10, 3}, {11, 2}, {12, 4}, {13, 0}}, FPlatformTime::Seconds() + 30.0});
    Handler.PlayerNameCache.Add(10, TEXT("Owner"));
    Handler.PlayerNameCache.Add(11, TEXT("Moderator"));
    Handler.PlayerNameCache.Add(13, TEXT("Member"));
    WowLuaApi::UpdateChannels(F.Lua.GetState());
    TestTrue(TEXT("Chat output waits for a missing member identity"), F.Lua.ExecuteString(TEXT("assert(#QaChannelLists==1)")));
    Handler.PlayerNameCache.Add(12, TEXT("Visitor"));
    Handler.PlayerIdentities.FindOrAdd(12).Realm = TEXT("OtherRealm");
    WowLuaApi::UpdateChannels(F.Lua.GetState());
    WowLuaApi::UpdateChannels(F.Lua.GetState());
    TestTrue(TEXT("Names, role markers, and channel arguments publish exactly once after resolution"),
        F.Lua.ExecuteString(TEXT(R"LUA(
            assert(#QaChannelLists==2 and #QaChannelLists[2]==13)
            local event=QaChannelLists[2]
            assert(event[1]=='*Owner, @Moderator, Visitor-OtherRealm, #Member')
            assert(event[4]=='4. QaRoster' and event[7]==0 and event[8]==4 and event[9]=='QaRoster')
        )LUA")));

    Chat.Emplace(FWowChannelChatRoster{{{10, 1}, {14, 0}}, FPlatformTime::Seconds() - 1.0});
    WowLuaApi::UpdateChannels(F.Lua.GetState());
    TestTrue(TEXT("An unresolved name expires without discarding the resolved members"),
        F.Lua.ExecuteString(TEXT("assert(#QaChannelLists==3 and QaChannelLists[3][1]=='*Owner')")));
    Chat.Emplace(FWowChannelChatRoster{{{10, 1}}, FPlatformTime::Seconds() + 30.0});
    Handler.ResetChannels();
    WowLuaApi::UpdateChannels(F.Lua.GetState());
    TestTrue(TEXT("Session reset drops a pending list without emitting it"),
        F.Lua.ExecuteString(TEXT("assert(#QaChannelLists==3)")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudLinkTooltips,"WowUnreal.Hud.LinkTooltips",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudLinkTooltips::RunTest(const FString&)
{
    FString Path; if(!FParse::Value(FCommandLine::Get(),TEXT("wowdata="),Path)) return false;
    FMpqManager Mpq; if(!Mpq.Initialize(Path)) return false;
    auto& Dbc=FDbcStore::Get(); if(!Dbc.IsLoaded()) Dbc.LoadAll(Mpq); if(!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);
    FHudFixture F;
    return TestTrue(TEXT("Spell links use original tooltip metadata and invalid links clear the previous context"),F.Lua.ExecuteString(TEXT(R"LUA(
        LinkTip=CreateFrame('GameTooltip','LinkTip',UIParent); LinkTip:SetOwner(UIParent,'ANCHOR_NONE'); LinkTip:SetHyperlink('|cff71d5ff|Hspell:6603|h[Attack]|h|r')
        local name,rank,id=LinkTip:GetSpell(); assert(name==GetSpellInfo(6603) and id==6603 and type(rank)=='string' and select('#',LinkTip:GetSpell())==3)
        LinkTip:SetHyperlink('unsupported:6603'); assert(not LinkTip:IsShown() and LinkTip:GetSpell()==nil)
        LinkTipClose=CreateFrame('Button','LinkTipClose',LinkTip); LinkTipClose:SetSize(32,32); LinkTipClose:SetPoint('TOPRIGHT',LinkTip,'TOPRIGHT',0,0)
        LinkTip:SetText('Long reference title'); local width=LinkTip:GetWidth(); LinkTipClose:Hide(); LinkTip:SetText('Long reference title'); assert(width>=LinkTip:GetWidth()+31)
        LinkColor=UIParent:CreateTexture('LinkColor'); LinkColor:SetVertexColor(.2,.3,.4,.6); LinkColor:SetVertexColor(nil,nil,nil)
        local r,g,b,a=LinkColor:GetVertexColor(); assert(r==0 and g==0 and b==0 and math.abs(a-.6)<.001)
        LinkColor:SetVertexColor(2,-1,.5); r,g,b,a=LinkColor:GetVertexColor(); assert(r==1 and g==0 and b==.5 and math.abs(a-.6)<.001)
    )LUA")));
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudHyperlinks,"WowUnreal.Hud.ChatHyperlinks",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudHyperlinks::RunTest(const FString&)
{
    const auto Parsed=UWowTextBlock::ParseMarkup(TEXT("|cff00ff00|Hitem:2589:0|h[Cloth <tag>]|h|r / |Hspell:6603|h[Attack]|h"));
    if(!TestEqual(TEXT("Hyperlinks retain independent data records"),Parsed.Links.Num(),2)) return false;
    TestTrue(TEXT("Link payloads and original colored text survive rendering"),Parsed.Links[0].Data==TEXT("item:2589:0") && Parsed.Links[0].Text.StartsWith(TEXT("|cff00ff00|Hitem:")) && Parsed.Plain==TEXT("[Cloth <tag>] / [Attack]") && Parsed.Rich.Contains(TEXT("&lt;tag&gt;")));
    FHudFixture F;
    if(!F.Lua.ExecuteString(TEXT(R"LUA(
        LinkFrame=CreateFrame('ScrollingMessageFrame','LinkFrame',UIParent); LinkFrame:SetSize(220,120); LinkFrame:SetPoint('TOPLEFT',UIParent,'TOPLEFT',40,-40); LinkFrame:EnableMouse(false); assert(LinkFrame:GetHyperlinksEnabled()); LinkFrame:SetHyperlinksEnabled(true)
        assert(LinkFrame:GetHyperlinksEnabled()); LinkClicks=0; LinkEnter=0; LinkLeave=0
        LinkFrame:SetScript('OnHyperlinkClick',function(self,data,text,button) assert(data=='item:2589:0' and text:find('%[Cloth%]') and button=='RightButton'); LinkClicks=LinkClicks+1 end)
        LinkFrame:SetScript('OnHyperlinkEnter',function(self,data,text) assert(data=='item:2589:0'); LinkEnter=LinkEnter+1 end)
        LinkFrame:SetScript('OnHyperlinkLeave',function() LinkLeave=LinkLeave+1 end)
        LinkFrame:AddMessage('hello |cff00ff00|Hitem:2589:0|h[Cloth]|h|r')
    )LUA"))) return false;
    const int64 Handle=F.Frames.FindFrame(TEXT("LinkFrame")); F.Frames.DrawMessages(Handle); F.Canvas->TakeWidget()->SlatePrepass();
    FVector2D Point;
    if(!TestTrue(TEXT("Real text-layout blocks supply a visible hyperlink point"),F.Frames.MessageHyperlinkPoint(Handle,TEXT("item:2589:0"),Point))) return false;
    F.Frames.UpdateMouseHover(Point.X,Point.Y); F.Frames.DispatchMouseDown(Handle,TEXT("RightButton")); F.Frames.DispatchMouseUp(Handle,TEXT("RightButton")); F.Frames.UpdateMouseHover(0,0);
    TestTrue(TEXT("Hover, leave and right-click deliver the original data/text/button tuple"),F.Lua.ExecuteString(TEXT("assert(LinkClicks==1 and LinkEnter==1 and LinkLeave==1); LinkFrame:SetHyperlinksEnabled(false); assert(not LinkFrame:GetHyperlinksEnabled())")));
    TestFalse(TEXT("Disabled hyperlinks cannot be selected"),F.Frames.MessageHyperlinkPoint(Handle,TEXT("item:2589:0"),Point));
    TestTrue(TEXT("Wrapped links retain their data and individual text blocks"),F.Lua.ExecuteString(TEXT("LinkFrame:SetHyperlinksEnabled(true); LinkFrame:Clear(); LinkFrame:SetSize(110,180); LinkFrame:AddMessage('|Hitem:2589:0|h[Cloth] multiple wrapped words|h')")));
    F.Frames.DrawMessages(Handle); F.Canvas->TakeWidget()->SlatePrepass(); int32 Blocks=0;
    for(const auto& Widget:F.Frames.MessageFrames[Handle].Widgets) if(const auto* Label=Cast<UWowTextBlock>(Widget.Get()); Label && Label->IsVisible()) Blocks+=Label->HyperlinkRects().Num();
    TestTrue(TEXT("A wrapped link has multiple physical hit areas"),Blocks>1 && F.Frames.MessageHyperlinkPoint(Handle,TEXT("item:2589:0"),Point));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudInlineLabels,"WowUnreal.Hud.StockInlineLabels",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudInlineLabels::RunTest(const FString&)
{
    const auto Parsed=UWowTextBlock::ParseMarkup(TEXT("Before |cffff0000red|r |TInterface/Icons/Example:16:24:2:-1:64:64:4:36:8:40|t |Hitem:123|h[item]|h || <text>"));
    TestEqual(TEXT("Markup preserves visible text and escaped pipes"),Parsed.Plain,FString(TEXT("Before red  [item] | <text>")));
    const auto Paragraphs=UWowTextBlock::ParseMarkup(TEXT("|cffffffffFirst line\n\nSecond line|r"));
    TestEqual(TEXT("Multiline colours preserve the visible paragraph breaks"),Paragraphs.Plain,FString(TEXT("First line\n\nSecond line")));
    TestEqual(TEXT("Each coloured line forms a separate Slate run, preventing literal markup in raid help text"),Paragraphs.Rich,FString(TEXT("<wowtext c=\"ffffffff\" l=\"-1\">First line</>\n\n<wowtext c=\"ffffffff\" l=\"-1\">Second line</>")));
    TestEqual(TEXT("Mail expiration grammar chooses visible plural forms"),UWowTextBlock::ParseMarkup(TEXT("|cff00ff001 |4Day:Days;|r / 20 |4Day:Days; / 22 |4день:дня:дней; / 11 |4день:дня:дней;")).Plain,FString(TEXT("1 Day / 20 Days / 22 дня / 11 дней")));
    TestEqual(TEXT("Malformed and escaped grammar remains literal"),UWowTextBlock::ParseMarkup(TEXT("||4Day:Days; |4bad")).Plain,FString(TEXT("|4Day:Days; |4bad")));
    if(!TestEqual(TEXT("Inline texture parsed"),Parsed.Icons.Num(),1)) return false;
    const auto& Icon=Parsed.Icons[0];
    TestTrue(TEXT("Icon dimensions, offsets and crop are retained"),Icon.Height==16 && Icon.Width==24 && Icon.OffsetX==2 && Icon.OffsetY==-1 && Icon.Crop.X==.0625f && Icon.Crop.Y==.125f);
    TestTrue(TEXT("Literal markup cannot become a decorator"),Parsed.Rich.Contains(TEXT("&lt;text&gt;")) && Parsed.Rich.Contains(TEXT("wowimage")));
    TestTrue(TEXT("Portrait-to-texture accepts a stock global name and missing item art"),FHudFixture().Lua.ExecuteString(TEXT("PortraitFixture=UIParent:CreateTexture('PortraitFixture'); SetPortraitToTexture('PortraitFixture',nil); assert(PortraitFixture:GetTexture()==nil); SetPortraitToTexture(PortraitFixture,nil)")));
    FString DataPath; if(!FParse::Value(FCommandLine::Get(),TEXT("wowdata="),DataPath)) return false;
    FMpqManager Mpq; if(!Mpq.Initialize(DataPath)) return false;
    FHudFixture F; F.Frames.SetMpqManager(&Mpq); FWowAssetCache Cache; F.Frames.SetAssetCache(&Cache);
    TestTrue(TEXT("Inline icons participate in measured width and wrapping"),F.Lua.ExecuteString(TEXT(R"LUA(
        InlineLabel=UIParent:CreateFontString('InlineLabel',nil,'GameFontNormal'); InlineLabel:SetPoint('CENTER',UIParent,'CENTER',0,0)
        InlineLabel:SetText('A'); local before=InlineLabel:GetStringWidth()
        local raw='A|TInterface\\Icons\\INV_Misc_QuestionMark:20:40|t'; InlineLabel:SetText(raw)
        assert(InlineLabel:GetText()==raw and InlineLabel:GetStringWidth()>=before+39)
        InlineLabel:SetWidth(60); InlineLabel:SetText(raw..' multiple wrapped words after the icon')
        assert(InlineLabel:GetHeight()>20)
        NaturalIcon=UIParent:CreateTexture('NaturalIcon'); assert(not NaturalIcon:IsVisible())
        NaturalIcon:SetTexture('Interface\\Icons\\INV_Misc_QuestionMark'); assert(NaturalIcon:GetWidth()>16)
        NaturalIcon:SetPoint('CENTER'); assert(NaturalIcon:IsVisible() and NaturalIcon:GetWidth()>16)
        InlineLabel:SetText('Anvil, |cffff0000Blacksmith Hammer|r')
    )LUA")));
    const auto* Tools = Cast<UWowTextBlock>(F.Frames.GetNamedFontString(TEXT("InlineLabel")));
    if (!TestNotNull(TEXT("The stock font string has a rendered label"), Tools)) return false;
    TestTrue(TEXT("The missing tool is drawn with inline color"), Tools->Markup().Formatted);
    TestTrue(TEXT("Clearing the color keeps the same visible letters"), F.Lua.ExecuteString(TEXT(
        "InlineLabel:SetText('Anvil, Blacksmith Hammer')")));
    TestFalse(TEXT("The old red run is removed from the native widget"), Tools->Markup().Formatted);
    TestTrue(TEXT("Case-only changes reach Slate"), F.Lua.ExecuteString(TEXT(
        "InlineLabel:SetText('Anvil, BLACKSMITH HAMMER')")) &&
        Tools->Markup().Plain.Equals(TEXT("Anvil, BLACKSMITH HAMMER"), ESearchCase::CaseSensitive));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudInventoryItems,"WowUnreal.Hud.InventoryItems",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudInventoryItems::RunTest(const FString&)
{
    FString DataPath;
    if(!FParse::Value(FCommandLine::Get(),TEXT("wowdata="),DataPath)) { AddError(TEXT("Supply -wowdata")); return false; }
    FMpqManager Mpq; if(!Mpq.Initialize(DataPath)) return false;
    if(!FDbcStore::Get().IsLoaded()) FDbcStore::Get().LoadAll(Mpq);
    if(!FDbcStore::Get().IsDeferredLoaded()) FDbcStore::Get().LoadDeferred(Mpq);
    FHudFixture F;
    F.Frames.SetMpqManager(&Mpq);
    FWowAssetCache Cache; F.Frames.SetAssetCache(&Cache);
    TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& Entities=Connection->PacketHandler.EntityManager; Entities.LocalPlayerGuid=1;
    auto& Player=Entities.PromoteToTyped(1,WowTypeMask::OBJECT|WowTypeMask::UNIT|WowTypeMask::PLAYER);
    const uint64 ItemGuid=0x4000000000000001ULL;
    auto& Item=Entities.PromoteToTyped(ItemGuid,WowTypeMask::OBJECT|WowTypeMask::ITEM);
    Item.Entry=1367; Item.SetField(ItemField::OWNER,1); Item.SetField(ItemField::STACK_COUNT,3); Item.SetField(ItemField::DURABILITY,18); Item.SetField(ItemField::MAX_DURABILITY,40);
    Player.SetField(PlayerField::PACK_SLOT_START,uint32(ItemGuid&0xffffffffULL)); Player.SetField(PlayerField::PACK_SLOT_START+1,uint32(ItemGuid>>32));
    Player.SetField(PlayerField::INV_SLOT_HEAD+7*2,uint32(ItemGuid&0xffffffffULL)); Player.SetField(PlayerField::INV_SLOT_HEAD+7*2+1,uint32(ItemGuid>>32));
    FWowItemTemplate T; T.Id=1367; T.Name=TEXT("Ragged Leather Boots"); T.DisplayId=14454; T.Quality=1; T.InventoryType=8; T.MaxStack=20; T.SellPrice=20;
    Connection->PacketHandler.ItemTemplates.Add(T.Id,T);
    Connection->PacketHandler.ActionButtons.SetNumZeroed(144); Connection->PacketHandler.ActionButtons[0]=(128u<<24)|1367;
    F.Context.ConnectionManager=Connection.Get(); F.Context.EntityManager=&Entities;
    Player.SetField(UnitField::BYTES_0,(1u<<24)|(1u<<8)|1u);
    Player.Auras[0].bActive=true; Player.Auras[0].SpellId=71764; Player.Auras[0].Flags=0x09; Player.Auras[0].CasterGuid=1;
    Player.Auras[5].bActive=true; Player.Auras[5].SpellId=6673; Player.Auras[5].Flags=0x39; Player.Auras[5].CasterGuid=1; Player.Auras[5].Charges=3;
    Player.Auras[5].DurationMs=120000; Player.Auras[5].RemainingMs=90000; Player.Auras[5].UpdatedAt=FPlatformTime::Seconds();
    Player.Auras[31].bActive=true; Player.Auras[31].SpellId=772; Player.Auras[31].Flags=0x81; Player.Auras[31].CasterGuid=2;
    Connection->PacketHandler.KnownSpells.Append({6603,78,6673,2457});
    Player.SetField(PlayerField::SKILL_INFO,95); Player.SetField(PlayerField::SKILL_INFO+1,(100u<<16)|80u); Player.SetField(PlayerField::SKILL_INFO+2,(2u<<16)|3u);
    TestTrue(TEXT("Sparse auras and spellbook pages use actual server spells and DBC icons"),F.Lua.ExecuteString(TEXT(R"LUA(
        assert(UnitBuff('player','Diseased')==nil and UnitAura('player','Diseased')==nil)
        assert(select(11,UnitBuff('player',1))==6673 and select(11,UnitDebuff('player',1))==772)
        assert(select(11,UnitAura('player',1,'HARMFUL'))==772 and UnitBuff('player',2)==nil)
        local _,_,icon,stacks,_,duration,expiration,caster=UnitBuff('player',1)
        assert(icon and stacks==3 and duration==120 and caster=='player' and expiration-GetTime()>89)
        local total=0
        assert(GetNumSpellTabs()>1 and GetNumSpellTabs()<=8)
        for tab=1,GetNumSpellTabs() do
            local name,tex,offset,count,highOffset,highCount=GetSpellTabInfo(tab)
            assert(name and tex and highCount<=count); total=total+count
            for index=1,count do assert(GetSpellName(offset+index,'spell') and GetSpellTexture(offset+index,'spell')) end
            for index=1,highCount do
                local high=highOffset+index; local slot=GetKnownSlotFromHighestRankSlot(high)
                assert(GetSpellName(high,'spell')==GetSpellName(slot,'spell'))
            end
        end
        assert(total==4)
        assert(GetNumSkillLines()==2 and select(2,GetSkillLineInfo(1))==1)
        local icon,name,active,castable,id=GetShapeshiftFormInfo(1); assert(GetNumShapeshiftForms()==1 and icon and #icon>0 and name=='Battle Stance' and id==2457)
        local _,_,_,rank,pending,modifier,maximum=GetSkillLineInfo(2); assert(rank==82 and pending==0 and modifier==3 and maximum==102)
        local defense,modifier=UnitDefense('player'); assert(defense==80 and modifier==5)
    )LUA")));
    TestTrue(TEXT("Inventory APIs expose actual cached values, links and empty slots"),F.Lua.ExecuteString(TEXT(R"LUA(
        local name,link,q,level,required,class,subclass,stack,equip,icon,price=GetItemInfo(1367)
        assert(name=='Ragged Leather Boots' and stack==20 and equip=='INVTYPE_FEET' and price==20)
        assert(GetItemInfo(link)==name and GetItemInfo(999999)==nil)
        assert(GetItemInfo(GetContainerItemLink(0,1))==name)
        assert(GetContainerNumSlots(0)==16 and GetContainerNumFreeSlots(0)==15)
        assert(GetContainerItemInfo(0,2)==nil and GetContainerItemID(0,1)==1367)
        assert(select(2,GetContainerItemInfo(0,1))==3)
        assert(GetInventoryItemID('player',8)==1367 and GetInventoryItemCount('player',8)==3)
        assert(GetActionTexture(1)==select(10,GetItemInfo(1367)))
        PickupContainerItem(0,1); PlaceAction(5)
        local kind,id=GetActionInfo(5); assert(kind=='item' and id==1367 and GetContainerItemID(0,1)==1367)
        assert(IsItemAction(5) and GetActionCount(5)==3)
        PickupSpell(78); PlaceAction(5)
        local kind,id=GetActionInfo(5); assert(kind=='spell' and id==78)
        local kind,id=GetCursorInfo(); assert(kind=='item' and id==1367)
        PlaceAction(6); assert(not CursorHasItem() and select(2,GetActionInfo(6))==1367)
        PickupAction(5); PlaceAction(6)
        assert(GetActionInfo(5)==nil and select(2,GetActionInfo(6))==78)
        PlaceAction(5); assert(select(2,GetActionInfo(5))==1367)
        local current,maximum=GetInventoryItemDurability(8); assert(current==18 and maximum==40)
        InvTooltip=CreateFrame('GameTooltip','InvTooltip',UIParent)
        InvOwner=CreateFrame('Frame','InvOwner',UIParent)
        InvTooltip:SetOwner(InvOwner,'ANCHOR_LEFT'); assert(InvTooltip:GetOwner()==InvOwner and InvTooltip:IsOwned(InvOwner))
        InvTooltip:SetBagItem(0,1); assert(InvTooltip:NumLines()>=2)
    )LUA")));
    const auto* Tooltip=F.Frames.GetTooltipState(F.Frames.FindFrame(TEXT("InvTooltip")));
    TestTrue(TEXT("Bag tooltip contains the real item name and durability"),Tooltip && Tooltip->Lines.Num()>=2 && Tooltip->Lines[0].Text==T.Name && Tooltip->Lines.Last().Text==TEXT("Durability 18 / 40"));
    TestTrue(TEXT("Listen for stock durability warnings"), F.Lua.ExecuteString(TEXT(R"LUA(
        QAAlerts=0
        QAAlertFrame=CreateFrame('Frame')
        QAAlertFrame:RegisterEvent('UPDATE_INVENTORY_ALERTS')
        QAAlertFrame:SetScript('OnEvent',function() QAAlerts=QAAlerts+1 end)
        assert(GetInventoryAlertStatus(0)==0 and GetInventoryAlertStatus(13)==0)
    )LUA")));
    const auto CheckAlerts = [&](int32 Boots, int32 Ammo, int32 Events)
    {
        WowLuaApi::UpdateInventoryAlerts(F.Lua.GetState());
        const FString Check = FString::Printf(TEXT("assert(GetInventoryAlertStatus(6)==%d and GetInventoryAlertStatus(12)==%d and QAAlerts==%d)"), Boots, Ammo, Events);
        TestTrue(Check, F.Lua.ExecuteString(Check));
    };
    Item.SetField(ItemField::DURABILITY, 6); CheckAlerts(0,0,0);
    Item.SetField(ItemField::DURABILITY, 5); CheckAlerts(1,0,1);
    Item.SetField(ItemField::DURABILITY, 1); CheckAlerts(1,0,1);
    Item.SetField(ItemField::DURABILITY, 0); CheckAlerts(2,0,2);
    Item.SetField(ItemField::DURABILITY, 40); CheckAlerts(0,0,3);
    Item.SetField(ItemField::FLAGS, 0x10); CheckAlerts(2,0,4);
    Item.SetField(ItemField::FLAGS, 8); Item.SetField(ItemField::DURABILITY, 0); CheckAlerts(0,0,5);
    Item.SetField(ItemField::FLAGS, 0); Item.SetField(ItemField::MAX_DURABILITY, 0); CheckAlerts(0,0,5);
    const uint64 AmmoGuid = ItemGuid + 1;
    auto& AmmoItem = Entities.PromoteToTyped(AmmoGuid, WowTypeMask::OBJECT | WowTypeMask::ITEM);
    AmmoItem.Entry = 2512;
    Player.SetField(PlayerField::PACK_SLOT_START + 2, uint32(AmmoGuid & 0xFFFFFFFFULL));
    Player.SetField(PlayerField::PACK_SLOT_START + 3, uint32(AmmoGuid >> 32));
    Player.SetField(PlayerField::AMMO_ID, AmmoItem.Entry);
    AmmoItem.SetField(ItemField::STACK_COUNT, 21); CheckAlerts(0,0,5);
    AmmoItem.SetField(ItemField::STACK_COUNT, 20); CheckAlerts(0,1,6);
    AmmoItem.SetField(ItemField::STACK_COUNT, 25); CheckAlerts(0,0,7);
    Player.SetField(PlayerField::AMMO_ID, 0); CheckAlerts(0,0,7);
    const auto* Display=FDbcStore::Get().ItemDisplayInfo().GetById(14454);
    TestTrue(TEXT("Server display resolves an existing MPQ icon"),Display && F.Frames.LoadUITexture(TEXT("Interface\\Icons\\")+Display->Icon1));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudNestedVirtualFrames,"WowUnreal.Hud.NestedVirtualFrames",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudNestedVirtualFrames::RunTest(const FString&)
{
    FHudFixture F;
    FWowFrameDef Parent; Parent.Name=TEXT("NestedVirtualParent"); Parent.Parent=TEXT("UIParent"); Parent.Width=300; Parent.Height=100;
    FWowFrameDef Child; Child.Name=TEXT("NestedVirtualPurchase"); Child.Type=EWowFrameType::Button; Child.bVirtual=true; Child.Width=120; Child.Height=20;
    Child.Scripts.Add({TEXT("OnLoad"),TEXT("self.ready=true"),TEXT("")}); Parent.Children.Add(Child);
    F.Frames.CreateFrame(Parent); const auto Handle=F.Frames.FindFrame(Child.Name);
    TestTrue(TEXT("A nested virtual attribute does not suppress the concrete widget"),Handle>=0 && F.Frames.GetWidgetForHandle(Handle)!=nullptr);
    TestTrue(TEXT("Nested child scripts run on its real Lua object"),F.Lua.ExecuteString(TEXT("assert(NestedVirtualPurchase.ready and NestedVirtualPurchase:GetParent()==NestedVirtualParent)")));
    FWowFrameDef Template; Template.Name=TEXT("TopLevelVirtualOnly"); Template.bVirtual=true;
    const auto TemplateHandle=F.Frames.CreateFrame(Template);
    TestTrue(TEXT("Top-level virtual frames remain templates without widgets"),F.Frames.GetWidgetForHandle(TemplateHandle)==nullptr);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudBankApi,"WowUnreal.Hud.BankApi",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudBankApi::RunTest(const FString&)
{
    FHudFixture F; TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& H=Connection->PacketHandler; H.EntityManager.LocalPlayerGuid=1; H.EntityManager.PromoteToTyped(1,WowTypeMask::OBJECT|WowTypeMask::UNIT|WowTypeMask::PLAYER);
    F.Context.ConnectionManager=Connection.Get(); F.Context.EntityManager=&H.EntityManager; H.CurrentBankerGuid=1;
    TestTrue(TEXT("Stock bank IDs distinguish generic, worn-bag and bank-bag slots"),F.Lua.ExecuteString(TEXT(R"LUA(
        assert(BankButtonIDToInvSlotID(1)==40 and BankButtonIDToInvSlotID(28)==67)
        assert(BankButtonIDToInvSlotID(5,1)==68 and BankButtonIDToInvSlotID(11,1)==74)
        assert(GetInventorySlotInfo('Bag0Slot')==20 and GetInventorySlotInfo('Bag3Slot')==23)
        assert(GetInventorySlotInfo('Bag1')==68 and GetInventorySlotInfo('Bag7')==74)
        assert(GetNumBankSlots()==0 and not select(2,GetNumBankSlots()))
        assert(not PutItemInBag(68)); CloseBankFrame(); CloseBankFrame()
    )LUA")));
    TestEqual(TEXT("Repeated close is idempotent"),H.CurrentBankerGuid,uint64(0));
    auto* Player=H.EntityManager.GetLocalPlayer(); Player->SetField(PlayerField::BYTES_2,1u<<16);
    TestTrue(TEXT("Original APIs expose purchased slots from server fields"),F.Lua.ExecuteString(TEXT("assert(GetNumBankSlots()==1 and not select(2,GetNumBankSlots()))")));
    Player->SetField(PlayerField::BYTES_2,7u<<16);
    TestTrue(TEXT("The server's seventh purchased slot hides further purchases"),F.Lua.ExecuteString(TEXT("assert(GetNumBankSlots()==7 and select(2,GetNumBankSlots()))")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudEditBoxFonts,"WowUnreal.Hud.EditBoxFonts",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudEditBoxFonts::RunTest(const FString&)
{
    FHudFixture F;
    // Dynamic addon frames inherit their font after joining an already live UI.
    const auto RootSlate=F.Canvas->TakeWidget();
    if(!F.Lua.ExecuteString(TEXT("EditorFont=CreateFont('EditorFont'); EditorFont:SetFont('Fonts\\\\FRIZQT__.TTF',14); EditorFont:SetTextColor(.18,.12,.06)"))) return false;
    const FString Xml=TEXT("<Ui><EditBox name='EditorTemplate' virtual='true'><FontString inherits='EditorFont'/></EditBox><EditBox name='SingleEditor' inherits='EditorTemplate'><Size x='220' y='20'/></EditBox><EditBox name='MultiEditor' multiLine='true'><Size x='220' y='180'/><FontString inherits='EditorFont'/></EditBox></Ui>");
    const FTCHARToUTF8 Utf8(*Xml); TArray<uint8> Bytes; Bytes.Append(reinterpret_cast<const uint8*>(Utf8.Get()),Utf8.Length());
    const auto Parsed=FWowFrameXmlParser::ParseXml(Bytes,TEXT("EditorFontFixture")); if(Parsed.Num()!=3) return false;
    for(const auto& Row:Parsed) F.Frames.CreateFrame(Row.FrameDef);
    auto* Single=F.Frames.GetEditBoxWidget(F.Frames.FindFrame(TEXT("SingleEditor"))); const auto* Multi=F.Frames.GetMultiLineEditBoxWidget(F.Frames.FindFrame(TEXT("MultiEditor")));
    TestTrue(TEXT("Root FontString style survives template inheritance and styles both editor types"),Single && Multi && Single->GetWidgetStyle().TextStyle.Font.Size==11 && Multi->WidgetStyle.Font.Size==11 && F.Lua.ExecuteString(TEXT("assert(SingleEditor:GetFontObject()==EditorFont and MultiEditor:GetFontObject()==EditorFont)")));
    if(!Single || !Multi) return false;
    Single->SetText(FText::FromString(TEXT("Ag")));
    RootSlate->SlatePrepass();
    const auto SingleSlate=Single->TakeWidget();
    const auto Measure=[&]() {SingleSlate->Invalidate(EInvalidateWidgetReason::Prepass); SingleSlate->SlatePrepass(); return SingleSlate->GetDesiredSize();};
    const auto InheritedSize=Measure();
    TestTrue(TEXT("Runtime SetFont changes native editor rendering"),F.Lua.ExecuteString(TEXT("SingleEditor:SetFont('Fonts\\\\FRIZQT__.TTF',20); MultiEditor:SetFont('Fonts\\\\FRIZQT__.TTF',16)")));
    TestTrue(TEXT("Single and multiline use WoW pixel-to-point sizing"),Single && Multi && Single->GetWidgetStyle().TextStyle.Font.Size==15 && Multi->WidgetStyle.Font.Size==12);
    const auto LargerFontSize=Measure();
    TestTrue(TEXT("A later Slate prepass uses the updated font after the Lua setter returns"),LargerFontSize.X>InheritedSize.X && LargerFontSize.Y>InheritedSize.Y);
    TestTrue(TEXT("Runtime text insets update the mounted editor"),F.Lua.ExecuteString(TEXT("SingleEditor:SetTextInsets(9,11,7,13)")));
    const auto PaddedSize=Measure();
    TestTrue(TEXT("A later Slate prepass retains the font and the new owned padding"),PaddedSize.X>LargerFontSize.X && PaddedSize.Y>LargerFontSize.Y && Single->GetWidgetStyle().Padding==FMargin(9,7,11,13));
    TestTrue(TEXT("Parchment editor colors inherit from the original font object"),Multi && FMath::IsNearlyEqual(Multi->WidgetStyle.ColorAndOpacity.GetSpecifiedColor().R,.18f));
    TestTrue(TEXT("Stock money editors retain numeric values and treat empty text as zero"),F.Lua.ExecuteString(TEXT("SingleEditor:SetNumber(123.5); assert(SingleEditor:GetText()=='123.5' and SingleEditor:GetNumber()==123.5); SingleEditor:SetText(''); assert(SingleEditor:GetNumber()==0); MultiEditor:SetNumber(99); assert(MultiEditor:GetNumber()==99)")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudTradeApi,"WowUnreal.Hud.TradeApi",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudTradeApi::RunTest(const FString&)
{
    FHudFixture F; TStrongObjectPtr<UWowConnectionManager> C(NewObject<UWowConnectionManager>());
    auto& H=C->PacketHandler; auto& E=H.EntityManager; E.LocalPlayerGuid=1;
    auto& P=E.PromoteToTyped(1,WowTypeMask::OBJECT|WowTypeMask::UNIT|WowTypeMask::PLAYER); P.SetField(PlayerField::COINAGE,1000); P.SetField(UnitField::BYTES_0,0x101); P.SetField(UnitField::LEVEL,20);
    E.PromoteToTyped(2,WowTypeMask::OBJECT|WowTypeMask::UNIT|WowTypeMask::PLAYER); H.PlayerNameCache.Add(2,TEXT("Trader"));
    F.Context.ConnectionManager=C.Get(); F.Context.EntityManager=&E;
    auto& T=H.CurrentTrade; T.TraderGuid=2; T.bTradeOpen=true; T.PlayerMoney=75; T.TargetMoney=125; T.PlayerItems.SetNum(7); T.TargetItems.SetNum(7);
    FWowItemTemplate Item; Item.Id=2589; Item.Name=TEXT("Trade cloth"); Item.Quality=1; H.ItemTemplates.Add(Item.Id,Item);
    T.PlayerItems[0].ItemId=T.TargetItems[6].ItemId=2589; T.PlayerItems[0].Count=5; T.TargetItems[6].Count=2; T.TargetItems[6].Slot=6;
    auto& Stack=E.PromoteToTyped(101,WowTypeMask::OBJECT|WowTypeMask::ITEM); Stack.Entry=2589; Stack.SetField(ItemField::STACK_COUNT,5); P.SetField(PlayerField::PACK_SLOT_START,101); T.LocalGuids[0]=101;
    TestTrue(TEXT("Stock trade tuples, counterpart unit and item locks are available"),F.Lua.ExecuteString(TEXT(R"LUA(
        assert(UnitName('NPC')=='Trader' and GetPlayerTradeMoney()==75 and GetTargetTradeMoney()==125)
        local name,icon,count,quality,enchant=GetTradePlayerItemInfo(1)
        assert(name=='Trade cloth' and icon and count==5 and quality==-1 and enchant==nil)
        assert(select('#',GetTradePlayerItemInfo(1))==5 and select('#',GetTradeTargetItemInfo(7))==6)
        local name,icon,count,quality,usable,enchant=GetTradeTargetItemInfo(7)
        assert(name=='Trade cloth' and icon and count==2 and quality==-1 and usable and not enchant)
        assert(GetTradePlayerItemLink(1):find('item:2589:') and GetTradeTargetItemLink(7):find('item:2589:'))
        assert(GetTradeTargetItemInfo(1)==nil and GetTradePlayerItemInfo(8)==nil)
        assert(select(3,GetContainerItemInfo(0,1)))
        PickupContainerItem(0,1); assert(not CursorHasItem())
        PickupPlayerMoney(50); assert(GetCursorMoney()==50 and select(1,GetCursorInfo())=='money'); ClearCursor(); assert(GetCursorMoney()==0)
        PickupPlayerMoney(50); DropCursorMoney(); DropCursorMoney(); assert(GetCursorMoney()==0 and not GetCursorInfo())
        TradeBindFixture=CreateFrame('Frame'); TradeBindFixture:RegisterEvent('TRADE_POTENTIAL_BIND_ENCHANT')
        TradeBindFixture:SetScript('OnEvent',function(self,event,bound) assert(type(bound)=='boolean'); self.bound=bound end)
    )LUA")));
    H.GuildBankOpen = true;
    H.GuildBankGuid = 77;
    H.GuildBankMoney = 321;
    TestTrue(TEXT("A guild money cursor cannot be spent as trade money or personal cash"), F.Lua.ExecuteString(TEXT(R"LUA(
        PickupGuildBankMoney(322); PickupGuildBankMoney(-1); PickupGuildBankMoney(1.5)
        assert(not GetCursorInfo() and GetCursorMoney()==0)
        PickupGuildBankMoney(321)
        local kind, amount = GetCursorInfo()
        assert(kind=='guildbankmoney' and amount==321 and GetCursorMoney()==321)
        AddTradeMoney(); DropCursorMoney()
        assert(GetPlayerTradeMoney()==75 and GetCursorMoney()==321)
    )LUA")));
    H.GuildBankMoney = 320;
    TestTrue(TEXT("A balance decrease invalidates a cursor that exceeds the new balance"),
        F.Lua.ExecuteString(TEXT("assert(not GetCursorInfo() and GetCursorMoney()==0); PickupGuildBankMoney(25)")));
    H.CloseGuildBank();
    TestTrue(TEXT("Bank money does not survive closing the vault"),
        F.Lua.ExecuteString(TEXT("assert(not GetCursorInfo() and GetCursorMoney()==0); ClearCursor()")));
    F.Events.FireEventBoolean(TEXT("TRADE_POTENTIAL_BIND_ENCHANT"),true); TestTrue(TEXT("Binding warning receives a real boolean"),F.Lua.ExecuteString(TEXT("assert(TradeBindFixture.bound==true)")));
    F.Events.FireEventBoolean(TEXT("TRADE_POTENTIAL_BIND_ENCHANT"),false); TestTrue(TEXT("A false binding warning is false in Lua"),F.Lua.ExecuteString(TEXT("assert(TradeBindFixture.bound==false)")));
    C->ResetTradeState(); TestTrue(TEXT("Closed APIs cannot show stale remote offers"),F.Lua.ExecuteString(TEXT("assert(GetTradeTargetItemInfo(7)==nil and GetTradeTargetItemLink(7)==nil and GetTargetTradeMoney()==0 and not select(3,GetContainerItemInfo(0,1)))")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudCurrencyLuaUnwind, "WowUnreal.Hud.LuaUnwind.Currency",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FHudCurrencyLuaUnwind::RunTest(const FString&)
{
    FString Path;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open local currency data"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Path) && Mpq.Initialize(Path))) return false;
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
    if (!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);
    const auto* Currency = Dbc.Currencies().FindByPredicate([](const auto& Row)
    {
        return Row.Item == 29434; // Badge of Justice, Miscellaneous.
    });
    if (!TestNotNull(TEXT("One authored currency"), Currency)) return false;

    FHudFixture F;
    TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& Handler = Connection->PacketHandler;
    auto& Entities = Handler.EntityManager;
    Entities.LocalPlayerGuid = 1;
    auto& Player = Entities.PromoteToTyped(1, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    const uint64 Known = uint64(1) << (Currency->Bit - 1);
    Player.SetField(PlayerField::BASE + 0x01E4, uint32(Known));
    Player.SetField(PlayerField::BASE + 0x01E5, uint32(Known >> 32));
    FWowItemTemplate Item;
    Item.Id = Currency->Item;
    Item.Name = TEXT("QA currency");
    Handler.ItemTemplates.Add(Item.Id, Item);
    F.Context.ConnectionManager = Connection.Get();
    F.Context.EntityManager = &Entities;

    return TestTrue(TEXT("Currency errors return to pcall without changing flags or dispatching an update"),
        F.Lua.ExecuteString(TEXT(R"LUA(
            assert(GetCurrencyListSize()==2 and GetCurrencyListInfo(2)=='QA currency')
            local frame=CreateFrame('Frame',nil,UIParent)
            local updates=0
            frame:RegisterEvent('CURRENCY_DISPLAY_UPDATE')
            frame:SetScript('OnEvent',function() updates=updates+1 end)
            for _,fn in ipairs({GetCurrencyListInfo,GetBackpackCurrencyInfo,SetCurrencyBackpack,SetCurrencyUnused,ExpandCurrencyList}) do
                local ok,msg=pcall(fn,{},true)
                assert(not ok and type(msg)=='string' and msg:find('number expected',1,true))
            end
            assert(not pcall(ExpandCurrencyList,1,{}))
            assert(not pcall(SetCurrencyUnused,2,{}) and not pcall(SetCurrencyBackpack,2,{}))
            assert(updates==0 and GetBackpackCurrencyInfo(1)==nil and not select(4,GetCurrencyListInfo(2)))
            assert(select('#',GetCurrencyListInfo(999))==9 and GetCurrencyListInfo(999)==nil)
            assert(GetCurrencyListInfo('2')=='QA currency')
            SetCurrencyBackpack(2,true)
            assert(updates==1 and GetBackpackCurrencyInfo(1)=='QA currency' and select(5,GetCurrencyListInfo(2)))
            assert(select('#',GetBackpackCurrencyInfo(0))==5 and GetBackpackCurrencyInfo(0)==nil)
            assert(GetBackpackCurrencyInfo(4294967297)==nil)
            SetCurrencyUnused(2,true)
            assert(updates==2 and GetCurrencyListInfo(3)=='QA currency' and select(4,GetCurrencyListInfo(3)))
        )LUA")));
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudMailLuaUnwind, "WowUnreal.Hud.LuaUnwind.Mail",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FHudMailLuaUnwind::RunTest(const FString&)
{
    FString Path;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open local stationery data"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Path) && Mpq.Initialize(Path))) return false;
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
    if (!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);
    if (!TestTrue(TEXT("Authored stationery supplies a populated result array"),
        Dbc.ItemUi().Stationeries().ContainsByPredicate([](const auto& Row) { return (Row.Flags & 1) != 0; })))
        return false;

    FHudFixture F;
    TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& Handler = Connection->PacketHandler;
    F.Context.ConnectionManager = Connection.Get();
    F.Context.EntityManager = &Handler.EntityManager;
    for (const auto& Row : Dbc.ItemUi().Stationeries())
    {
        FWowItemTemplate Item;
        Item.Id = Row.Item;
        Item.Name = TEXT("QA stationery");
        Handler.ItemTemplates.Add(Item.Id, Item);
    }

    const bool bPassed = TestTrue(TEXT("Mail errors return to pcall without changing the compose window"),
        F.Lua.ExecuteString(TEXT(R"LUA(
            assert(GetNumStationeries()>0 and GetStationeryInfo(1)=='QA stationery')
            SelectStationery(1)
            local paper=GetSelectedStationeryTexture()
            assert(type(paper)=='string')
            local frame=CreateFrame('Frame',nil,UIParent)
            local updates=0
            frame:RegisterEvent('MAIL_SEND_INFO_UPDATE')
            frame:SetScript('OnEvent',function() updates=updates+1 end)
            for _,fn in ipairs({GetStationeryInfo,SelectStationery}) do
                local ok,msg=pcall(fn,{})
                assert(not ok and type(msg)=='string' and msg:find('number expected',1,true))
            end
            local long=string.rep('x',4096)
            for _,args in ipairs({{{},long,long},{'QA',{},long},{'QA',long,{}}}) do
                local ok,msg=pcall(SendMail,unpack(args))
                assert(not ok and type(msg)=='string' and msg:find('string expected',1,true))
            end
            assert(updates==0 and GetSelectedStationeryTexture()==paper)
            assert(select('#',GetStationeryInfo(999))==3 and GetStationeryInfo(999)==nil)
            SelectStationery(999)
            assert(updates==1 and GetSelectedStationeryTexture()==nil)
        )LUA")));
    return TestFalse(TEXT("No send began in the offline compose fixture"), Handler.MailComposer.Sending) && bPassed;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudMailApi,"WowUnreal.Hud.MailApi",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudMailApi::RunTest(const FString&)
{
    FString Path; if(!FParse::Value(FCommandLine::Get(),TEXT("wowdata="),Path)) return false;
    FMpqManager Mpq; if(!Mpq.Initialize(Path)) return false;
    auto& Dbc=FDbcStore::Get(); if(!Dbc.IsLoaded()) Dbc.LoadAll(Mpq); if(!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);
    TArray<uint8> Bytes; FDbcParser MailTemplates;
    if(!Mpq.ReadFile(TEXT("DBFilesClient\\MailTemplate.dbc"),Bytes) || !MailTemplates.Parse(Bytes) || !MailTemplates.GetRecordCount()) return false;
    const auto* Body=Dbc.ItemUi().MailBody(MailTemplates.GetUInt(0,0));
    TestTrue(TEXT("Body templates use the second localized string block"),Body && *Body==MailTemplates.GetString(0,18));
    const auto* Title=Dbc.ItemUi().MailSubject(MailTemplates.GetUInt(0,0));
    TestTrue(TEXT("Mail subjects use the first localized block"),Title && *Title==MailTemplates.GetString(0,1));
    TestTrue(TEXT("Original stationery and package records load"),!Dbc.ItemUi().Stationeries().IsEmpty() && !Dbc.ItemUi().Packages().IsEmpty());
    FHudFixture F; TStrongObjectPtr<UWowConnectionManager> C(NewObject<UWowConnectionManager>());
    auto& H=C->PacketHandler; auto& E=H.EntityManager; E.LocalPlayerGuid=1;
    auto& P=E.PromoteToTyped(1,WowTypeMask::OBJECT|WowTypeMask::UNIT|WowTypeMask::PLAYER); P.SetField(PlayerField::COINAGE,10000); P.SetField(UnitField::BYTES_0,0x101);
    F.Context.ConnectionManager=C.Get(); F.Context.EntityManager=&E;
    H.CurrentMailboxGuid=1; H.MailComposer.Showing=true;
    FWowItemTemplate T; T.Id=2589; T.Name=TEXT("Cloth"); T.Quality=1; H.ItemTemplates.Add(T.Id,T);
    auto& Item=E.PromoteToTyped(101,WowTypeMask::OBJECT|WowTypeMask::ITEM); Item.Entry=T.Id; Item.SetField(ItemField::STACK_COUNT,3); P.SetField(PlayerField::PACK_SLOT_START,101);
    H.MailComposer.Items[3]=101;
    FWowMailMessage M; M.MessageId=77; M.SenderGuid=2; M.Subject=TEXT("A message"); M.Body=TEXT("Body"); M.Money=50; M.Stationery=41; M.DaysLeft=30;
    FWowMailAttachment A; A.AttachmentIndex=9; A.ItemGuidLow=88; A.ItemEntry=2589; A.Count=5;
    A.Enchantments[0].Id=139; A.Enchantments[2].Id=77; A.RandomPropertyId=-9; A.SuffixFactor=200;
    M.Attachments.Add(A); H.MailInbox.Add(M); H.MailInboxTotalCount=8; H.PlayerNameCache.Add(2,TEXT("Sender"));
    TestTrue(TEXT("Original mailbox tuples preserve sparse attachment slots and server counts"),F.Lua.ExecuteString(TEXT(R"LUA(
        local shown,total=GetInboxNumItems(); assert(shown==1 and total==8)
        local icon,stationery,sender,subject,money,cod,days,count,read,copied,returned,reply,gm,stack=GetInboxHeaderInfo(1)
        assert(icon and sender=='Sender' and subject=='A message' and money==50 and cod==0 and days==30 and count==1)
        assert(not read and not copied and not returned and reply and not gm and stack==5)
        local name,_,n,q,usable=GetInboxItem(1,10); assert(name=='Cloth' and n==5 and q==-1 and usable)
        assert(GetInboxItem(1,1)==nil and GetInboxItemLink(1,10):find('item:2589:139:77:0:0:0:-9:200:',1,true))
        assert(not InboxItemCanDelete(1)); assert(select('#',GetInboxHeaderInfo(99))==14)
        assert(GetCoinIcon(0):find('Coin_05') and GetCoinIcon(100):find('Coin_03') and GetCoinIcon(100000):find('Coin_02'))
        assert(GetCoinText(10203,' / ')=='1 Gold / 2 Silver / 3 Copper' and GetCoinText(0)=='')
        local coins=GetCoinTextureString(10203,12); assert(coins:find('GoldIcon:12:12') and coins:find('SilverIcon:12:12') and coins:find('CopperIcon:12:12'))
        MailTooltipFixture=CreateFrame('GameTooltip','MailTooltipFixture',UIParent)
        MailTooltipFixture:AddLine('Enclosed money','',1,1,1); assert(MailTooltipFixture:NumLines()==1)
        for i=1,20 do MailTooltipFixture:SetOwner(UIParent,'ANCHOR_RIGHT'); MailTooltipFixture:AddLine('Enclosed money','',1,1,1) end
        assert(MailTooltipFixture:NumLines()==1 and MailTooltipFixture:GetItem()==nil)
        local body,paper=GetInboxText(1); assert(body=='Body' and type(paper)=='string')
        local name,_,n,q=GetSendMailItem(4); assert(name=='Cloth' and n==3 and q==-1)
        assert(GetSendMailItemLink(4):find('item:2589:') and GetSendMailItem(1)==nil)
        SetSendMailMoney(100); assert(GetSendMailMoney()==100 and GetSendMailPrice()==130)
        SetSendMailMoney(0); SetSendMailCOD(42); assert(GetSendMailCOD()==42)
        assert(GetNumStationeries()>0 and GetNumPackages()>0)
        local name,texture,cost=GetPackageInfo(1); assert(name and texture and type(cost)=='number')
        SelectStationery(1); assert(GetSelectedStationeryTexture()); SelectStationery(999); assert(GetSelectedStationeryTexture()==nil)
        ClearSendMail(); assert(GetSendMailItem(4)==nil and GetSendMailCOD()==0 and GetSendMailMoney()==0)
    )LUA")));
    TestTrue(TEXT("Clearing attachments preserves the active tab"),H.MailComposer.Showing);
    H.MailInbox[0].MessageType=2; H.MailInbox[0].Subject=TEXT("2589:0:3"); H.MailInbox[0].Body=TEXT("2:100:200:1:2:3:0");
    TestTrue(TEXT("Expired-auction mail does not expose an invoice"),F.Lua.ExecuteString(TEXT("assert(select(4,GetInboxText(1))==nil and GetInboxInvoiceInfo(1)==nil)")));
    H.MailInbox[0].Subject=TEXT("2589:0:2");
    TestTrue(TEXT("Successful auction mail exposes the original invoice tuple"),F.Lua.ExecuteString(TEXT("local kind,item,who,bid,buyout,deposit,cut,delay,h,m=GetInboxInvoiceInfo(1); assert(kind=='seller' and item=='Cloth' and who=='Sender' and bid==100 and buyout==200 and deposit==1 and cut==2 and delay==3 and h==0 and m==0); assert(select(4,GetInboxText(1)))")));
    H.MailInbox[0].Attachments.Empty(); H.MailInbox[0].Money=0;
    TestTrue(TEXT("Empty mail can be deleted"),F.Lua.ExecuteString(TEXT("assert(InboxItemCanDelete(1)); CloseMail()")));
    TestTrue(TEXT("Close clears mailbox identity"),!H.CurrentMailboxGuid && !H.MailComposer.Showing);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudMerchantApi,"WowUnreal.Hud.MerchantApi",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudMerchantApi::RunTest(const FString&)
{
    FString Path; if(!FParse::Value(FCommandLine::Get(),TEXT("wowdata="),Path)) return false;
    FMpqManager Mpq; if(!Mpq.Initialize(Path)) return false;
    auto& Dbc=FDbcStore::Get(); if(!Dbc.IsLoaded()) Dbc.LoadAll(Mpq); if(!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);
    const auto& Ui=Dbc.ItemUi();
    TestTrue(TEXT("Original item class and subclass names load"),Ui.ClassName(2) && *Ui.ClassName(2)==TEXT("Weapon") && Ui.SubclassName(2,0) && !Ui.SubclassName(2,0)->IsEmpty());
    TArray<uint8> Bytes; FDbcParser Costs,Quality;
    if(!Mpq.ReadFile(TEXT("DBFilesClient\\DurabilityCosts.dbc"),Bytes) || !Costs.Parse(Bytes)) return false;
    if(!Mpq.ReadFile(TEXT("DBFilesClient\\DurabilityQuality.dbc"),Bytes) || !Quality.Parse(Bytes)) return false;
    uint32 Multiplier=0; float Modifier=0;
    for(uint32 I=0;I<Costs.GetRecordCount();++I) if(Costs.GetUInt(I,0)==20) Multiplier=Costs.GetUInt(I,8); // Weapon subclass 7.
    for(uint32 I=0;I<Quality.GetRecordCount();++I) if(Quality.GetUInt(I,0)==4) Modifier=Quality.GetFloat(I,1);
    const uint32 Expected=FMath::Max(1u,uint32(float(uint32(7*Multiplier*double(Modifier)))*.95f));
    TestEqual(TEXT("Repair price follows server integer and float rounding"),Ui.RepairCost(20,1,2,7,7,.95f),Expected);
    TestEqual(TEXT("Undamaged items cost nothing"),Ui.RepairCost(20,1,2,7,0),0u);
    FHudFixture F; F.Frames.SetMpqManager(&Mpq); FWowAssetCache Cache; F.Frames.SetAssetCache(&Cache);
    TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& H=Connection->PacketHandler; auto& E=H.EntityManager; E.LocalPlayerGuid=1;
    auto& P=E.PromoteToTyped(1,WowTypeMask::OBJECT|WowTypeMask::UNIT|WowTypeMask::PLAYER);
    P.SetField(UnitField::BYTES_0,0x101); P.SetField(UnitField::LEVEL,20); P.SetField(UnitField::HEALTH,100);
    auto& N=E.PromoteToTyped(2,WowTypeMask::OBJECT|WowTypeMask::UNIT); N.SetField(UnitField::NPC_FLAGS,WowNpcFlags::VENDOR|WowNpcFlags::REPAIR);
    F.Context.ConnectionManager=Connection.Get(); F.Context.EntityManager=&E;
    FWowItemTemplate T; T.Id=117; T.Name=TEXT("Vendor sword"); T.Class=2; T.Subclass=7; T.Quality=1; T.ItemLevel=20; T.MaxStack=20;
    H.ItemTemplates.Add(117,T); H.Merchant.Guid=2; H.Merchant.Open=true;
    FWowVendorItem V; V.Slot=7; V.ItemId=117; V.Price=25; V.MaxCount=MAX_uint32; V.BuyCount=1; H.Merchant.Items.Add(V);
    const auto Item=[&](uint64 Guid,int32 Slot,int32 Count,uint32 Damage)
    {
        auto& I=E.PromoteToTyped(Guid,WowTypeMask::OBJECT|WowTypeMask::ITEM); I.Entry=117; I.SetField(ItemField::STACK_COUNT,Count); I.SetField(ItemField::MAX_DURABILITY,100); I.SetField(ItemField::DURABILITY,100-Damage);
        if(Slot>=0) { P.SetField(PlayerField::INV_SLOT_HEAD+Slot*2,uint32(Guid)); P.SetField(PlayerField::INV_SLOT_HEAD+Slot*2+1,0); }
    };
    Item(101,15,1,7); Item(102,23,3,0); Item(103,39,5,50); Item(104,74,2,50); Item(105,75,4,50); Item(106,-1,100,50);
    P.SetField(PlayerField::BUYBACK_PRICE_START,20); P.SetField(PlayerField::BUYBACK_PRICE_START+1,40);
    P.SetField(PlayerField::BUYBACK_TIME_START,200); P.SetField(PlayerField::BUYBACK_TIME_START+1,100);
    TestTrue(TEXT("Usable inventory excludes bank, buyback and detached cached items"),E.GetInventoryItems().Num()==2 && E.GetInventoryItems(true).Num()==3);
    TestTrue(TEXT("Original merchant tuples, buyback ordering and real item counts"),F.Lua.ExecuteString(TEXT(R"LUA(
        assert(GetMerchantNumItems()==1 and CanMerchantRepair() and not CanGuildBankRepair())
        local name,icon,price,bundle,stock,usable,extended=GetMerchantItemInfo(1)
        assert(name=='Vendor sword' and icon and price==25 and bundle==1 and stock==-1 and usable and not extended)
        assert(GetMerchantItemMaxStack(1)==20 and GetMerchantItemLink(1):find('item:117:'))
        assert(GetItemCount(117)==4 and GetItemCount('Vendor sword',true)==9)
        assert(GetNumBuybackItems()==2)
        local n,_,p,c=GetBuybackItemInfo(1); assert(n=='Vendor sword' and p==40 and c==4)
        n,_,p,c=GetBuybackItemInfo(2); assert(p==20 and c==2)
        assert(GetBuybackItemLink(1):find('item:117:'))
    )LUA")));
    uint32 All=Ui.RepairCost(20,1,2,7,7);
    TestTrue(TEXT("Repair all sums carried inventory only"),F.Lua.ExecuteString(FString::Printf(TEXT("local cost,needed=GetRepairAllCost(); assert(cost==%u and needed)"),All)));
    H.HasWeaponProficiency=true; H.WeaponProficiency=0;
    TestFalse(TEXT("Unlearned weapon proficiency is unusable"),WowLuaApi::CanUseItem(&F.Context,T));
    H.WeaponProficiency=1u<<7; TestTrue(TEXT("Known proficiency restores usability"),WowLuaApi::CanUseItem(&F.Context,T));
    TestTrue(TEXT("Ordinary items do not open a refund confirmation"),F.Lua.ExecuteString(TEXT("assert(GetContainerItemPurchaseInfo(0,1)==nil and GetContainerItemPurchaseItem(0,1,1)==nil)")));
    auto* Refundable=E.FindItem(102); Refundable->SetField(ItemField::FLAGS,0x1000);
    FWowItemRefundInfo Refund; Refund.Money=50; Refund.Honor=10; Refund.Items[3]=117; Refund.Counts[3]=2; Refund.PurchasePlayedTime=990;
    H.ItemRefunds.Add(102,Refund); H.TotalPlayedTime=1000; H.PlayedTimeReceived=FPlatformTime::Seconds();
    TestTrue(TEXT("Refund metadata has the original tuple and sparse currency rows"),F.Lua.ExecuteString(TEXT(R"LUA(
        local money,honor,arena,count,left=GetContainerItemPurchaseInfo(0,1)
        assert(money==50 and honor==10 and arena==0 and count==1 and left>=7188 and left<=7190)
        local icon,n,link=GetContainerItemPurchaseItem(0,1,1); assert(icon and n==2 and link:find('item:117:'))
    )LUA")));
    Refundable->SetField(ItemField::ENCHANTMENT_1_1,1);
    TestTrue(TEXT("Permanent enchantments prevent a refundable quote"),F.Lua.ExecuteString(TEXT("assert(GetContainerItemPurchaseInfo(0,1)==nil)")));
    Refundable->SetField(ItemField::FLAGS,0); Refundable->SetField(ItemField::ENCHANTMENT_1_1,0);
    T.RequiredLevel=21; TestFalse(TEXT("Level requirement remains authoritative"),WowLuaApi::CanUseItem(&F.Context,T)); T.RequiredLevel=0;
    T.AllowableClass=2; TestFalse(TEXT("Wrong class is unusable"),WowLuaApi::CanUseItem(&F.Context,T)); T.AllowableClass=MAX_uint32;
    T.RequiredSpell=123; TestFalse(TEXT("Required learned spell is checked"),WowLuaApi::CanUseItem(&F.Context,T)); H.KnownSpells.Add(123); TestTrue(TEXT("Known required spell is accepted"),WowLuaApi::CanUseItem(&F.Context,T));
    TStrongObjectPtr<UCanvasPanel> CursorCanvas(NewObject<UCanvasPanel>());
    Connection->PickupMerchantCursor(1); FWowUiCursorRenderer Cursor(F.Frames,F.Context,*CursorCanvas); F.Frames.UpdateMouseHover(200,200); Cursor.Tick(F.Lua.GetState());
    const auto* CursorFrame = F.Frames.GetWidgetForHandle(F.Frames.FindFrame(TEXT("IdleWowCursor")));
    TestTrue(TEXT("Held items render on the separate viewport cursor layer"), CursorFrame && CursorFrame->GetParent() == CursorCanvas.Get());
    H.ItemTemplates[117].InventoryType=13;
    TestTrue(TEXT("Equipment highlighting accepts matching slots only"),F.Lua.ExecuteString(TEXT("assert(CursorCanGoInSlot(16) and CursorCanGoInSlot(17) and not CursorCanGoInSlot(1))")));
    TestTrue(TEXT("Merchant pickup renders a visible icon and retains source identity"),F.Context.SoftwareCursorVisible && Connection->GetCursorMerchantItemId()==117 && F.Frames.GetNamedTexture(TEXT("IdleWowCursorIcon")));
    const auto* CursorImage=F.Frames.GetNamedTexture(TEXT("IdleWowCursorIcon"));
    TestTrue(TEXT("An initially empty cursor texture becomes an opaque drawable brush"),CursorImage && CursorImage->GetRenderOpacity()==1 && CursorImage->GetBrush().DrawAs==ESlateBrushDrawType::Image && CursorImage->GetBrush().GetResourceObject());
    TestTrue(TEXT("Unpurchased goods cannot replace action-bar entries"),!Connection->PlaceCursorIntoActionSlot(0) && Connection->HasCursorMerchantPayload());
    Connection->CloseMerchant(); Cursor.Tick(F.Lua.GetState());
    TestTrue(TEXT("Releasing a held item restores the original pointing glove"),!Connection->HasCursorPayload() && F.Context.SoftwareCursorVisible &&
        CursorImage && CursorImage->GetBrush().GetResourceObject()==F.Frames.LoadUITexture(TEXT("Interface\\Cursor\\Point")));
    N.SetField(UnitField::HEALTH,10); N.SetField(UnitField::FLAGS,0x2); F.Context.WorldMouseoverGuid=2;
    Cursor.Tick(F.Lua.GetState());
    TestTrue(TEXT("The hovered vendor supplies the native unit and cursor"),F.Lua.ExecuteString(TEXT("assert(UnitExists('mouseover'))")) &&
        CursorImage && CursorImage->GetBrush().GetResourceObject()==F.Frames.LoadUITexture(TEXT("Interface\\Cursor\\Buy")));
    F.Frames.UpdateMouseHover(-1,-1); Cursor.Tick(F.Lua.GetState());
    TestFalse(TEXT("The software cursor leaves the viewport with the pointer"),F.Context.SoftwareCursorVisible);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudAmmoCursorSlots, "WowUnreal.Hud.AmmoCursorSlots",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FHudAmmoCursorSlots::RunTest(const FString&)
{
    FHudFixture F;
    TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& Packets = Connection->PacketHandler;
    auto& Entities = Packets.EntityManager;
    F.Context.ConnectionManager = Connection.Get();
    F.Context.EntityManager = &Entities;
    Entities.LocalPlayerGuid = 1;
    auto& Player = Entities.PromoteToTyped(1, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);

    FWowItemTemplate Arrows;
    Arrows.Id = 2512;
    Arrows.Class = 6;
    Packets.ItemTemplates.Add(Arrows.Id, Arrows);
    FWowItemTemplate Cloth;
    Cloth.Id = 2589;
    Cloth.Class = 7;
    Packets.ItemTemplates.Add(Cloth.Id, Cloth);

    auto& ArrowStack = Entities.PromoteToTyped(101, WowTypeMask::OBJECT | WowTypeMask::ITEM);
    ArrowStack.Entry = Arrows.Id;
    ArrowStack.SetField(ItemField::STACK_COUNT, 25);
    auto& ClothStack = Entities.PromoteToTyped(102, WowTypeMask::OBJECT | WowTypeMask::ITEM);
    ClothStack.Entry = Cloth.Id;
    ClothStack.SetField(ItemField::STACK_COUNT, 1);
    Player.SetField(PlayerField::PACK_SLOT_START, 101);
    Player.SetField(PlayerField::PACK_SLOT_START + 2, 102);

    TestTrue(TEXT("The stock highlight accepts held arrows only in the ammunition slot"), F.Lua.ExecuteString(TEXT(
        "assert(not CursorCanGoInSlot(0)); PickupContainerItem(0,1); "
        "assert(CursorCanGoInSlot(0) and not CursorCanGoInSlot(18)); ClearCursor(); "
        "PickupContainerItem(0,2); assert(not CursorCanGoInSlot(0)); ClearCursor()")));

    Connection->PickupAmmoCursor(Arrows.Id, {});
    TestTrue(TEXT("Ammunition lifted from the paper doll can highlight its own slot"), F.Lua.ExecuteString(TEXT(
        "assert(CursorCanGoInSlot(0) and not CursorCanGoInSlot(18)); ClearCursor(); assert(not CursorCanGoInSlot(0))")));

    FWowItemTemplate Bow;
    Bow.Id = 2506;
    Bow.Class = 2;
    Bow.Subclass = 2;
    Packets.ItemTemplates.Add(Bow.Id, Bow);
    FWowItemTemplate Wand;
    Wand.Id = 11287;
    Wand.Class = 2;
    Wand.Subclass = 19;
    Packets.ItemTemplates.Add(Wand.Id, Wand);
    auto& RangedItem = Entities.PromoteToTyped(103, WowTypeMask::OBJECT | WowTypeMask::ITEM);
    RangedItem.Entry = Wand.Id;
    Player.SetField(PlayerField::PACK_SLOT_START + 4, 103);
    TestTrue(TEXT("A wand in a bag does not count as equipped"), F.Lua.ExecuteString(TEXT("assert(HasWandEquipped()==nil)")));

    Player.SetField(PlayerField::PACK_SLOT_START + 4, 0);
    Player.SetField(PlayerField::INV_SLOT_HEAD + 17 * 2, 103);
    TestTrue(TEXT("The stock Lua API recognizes a wand in the ranged slot"), F.Lua.ExecuteString(TEXT("assert(HasWandEquipped()==1)")));
    RangedItem.Entry = Bow.Id;
    TestTrue(TEXT("A bow uses the ordinary ranged damage display"), F.Lua.ExecuteString(TEXT("assert(HasWandEquipped()==nil)")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudQuestItemTooltip,"WowUnreal.Hud.QuestItemTooltip",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudQuestItemTooltip::RunTest(const FString&)
{
    FString Path;
    FMpqManager Mpq;
    if (!FParse::Value(FCommandLine::Get(),TEXT("wowdata="),Path) || !Mpq.Initialize(Path)) return false;
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
    if (!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);
    FHudFixture F;
    TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& Handler = Connection->PacketHandler;
    F.Context.ConnectionManager = Connection.Get();
    F.Context.EntityManager = &Handler.EntityManager;
    FWowItemTemplate Gloves;
    Gloves.Id=6171; Gloves.Name=TEXT("Wolf Handler Gloves"); Gloves.Class=4; Gloves.Subclass=2;
    Gloves.InventoryType=10; Gloves.Armor=21; Gloves.MaxDurability=16; Gloves.Bonding=1;
    Handler.ItemTemplates.Add(Gloves.Id,Gloves);
    FWowItemTemplate Meat;
    Meat.Id=750; Meat.Name=TEXT("Tough Wolf Meat"); Meat.Class=12; Meat.Bonding=4;
    Handler.ItemTemplates.Add(Meat.Id,Meat);
    F.Lua.ExecuteString(TEXT("INVTYPE_HAND='Hands'; ARMOR_TEMPLATE='Armor: %d'; DURABILITY_TEMPLATE='%2$d max / %1$d current'; QuestTip=CreateFrame('GameTooltip','QuestTip',UIParent)"));
    const int64 Handle = F.Frames.FindFrame(TEXT("QuestTip"));
    auto* State = F.Frames.GetTooltipState(Handle);
    if (!TestNotNull(TEXT("FrameXML created the item tooltip"),State)) return false;
    auto HasLine = [&](const TCHAR* Text) { return State->Lines.ContainsByPredicate([Text](const auto& Line) { return Line.Text==Text; }); };
    WowLuaApi::ShowQuestItemTooltip(F.Lua.GetState(),Handle,Gloves.Id);
    TestTrue(TEXT("Preview uses the server bind rule, localized armor and mint durability"),HasLine(TEXT("Binds when picked up")) && HasLine(TEXT("Armor: 21")) && HasLine(TEXT("16 max / 16 current")));
    TestTrue(TEXT("Equipped slot and localized armor subclass share one row"),State->DoubleLines.Num()==1
        && State->DoubleLines[0].LeftText==TEXT("Hands") && State->DoubleLines[0].RightText==TEXT("Leather"));
    WowLuaApi::ShowQuestItemTooltip(F.Lua.GetState(),Handle,Meat.Id);
    TestTrue(TEXT("Quest reagent has its quest marker without equipment or durability"),State->GetTotalLines()==2 && HasLine(TEXT("Quest Item")) && State->ItemId==Meat.Id);
    Handler.EntityManager.LocalPlayerGuid=1;
    auto& Player = Handler.EntityManager.PromoteToTyped(1,WowTypeMask::OBJECT|WowTypeMask::UNIT|WowTypeMask::PLAYER);
    const uint64 Guid=0x4000000000000011ULL;
    auto& Item=Handler.EntityManager.PromoteToTyped(Guid,WowTypeMask::OBJECT|WowTypeMask::ITEM);
    Item.Entry=Gloves.Id; Item.SetField(ItemField::FLAGS,1); Item.SetField(ItemField::DURABILITY,3); Item.SetField(ItemField::MAX_DURABILITY,16);
    Player.SetField(PlayerField::INV_SLOT_HEAD+18,uint32(Guid & MAX_uint32)); Player.SetField(PlayerField::INV_SLOT_HEAD+19,uint32(Guid>>32));
    TestTrue(TEXT("Equipped gloves show binding and wear from the actual instance"),
        F.Lua.ExecuteString(TEXT("assert(QuestTip:SetInventoryItem('player',10))")) && HasLine(TEXT("Soulbound")) && HasLine(TEXT("16 max / 3 current")) && !HasLine(TEXT("Binds when picked up")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudItemComparison,"WowUnreal.Hud.ItemComparison",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudItemComparison::RunTest(const FString&)
{
    FHudFixture F; TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& Entities=Connection->PacketHandler.EntityManager; Entities.LocalPlayerGuid=1;
    auto& Player=Entities.PromoteToTyped(1,WowTypeMask::OBJECT|WowTypeMask::UNIT|WowTypeMask::PLAYER);
    F.Context.ConnectionManager=Connection.Get(); F.Context.EntityManager=&Entities;
    auto& Templates=Connection->PacketHandler.ItemTemplates;
    const auto AddTemplate=[&](uint32 Id,uint32 Type,const FString& Name,uint32 Armor,int32 Strength)
    {
        FWowItemTemplate T; T.Id=Id; T.Name=Name; T.InventoryType=Type; T.Armor=Armor; T.Stats.Add({4,Strength}); T.Quality=2;
        Templates.Add(Id,T);
    };
    AddTemplate(1001,13,TEXT("Incoming Sword"),0,4); Templates[1001].DamageMin=8; Templates[1001].DamageMax=12; Templates[1001].Delay=1000;
    AddTemplate(1002,13,TEXT("Main Sword"),0,7); Templates[1002].DamageMin=2; Templates[1002].DamageMax=4; Templates[1002].Delay=2000;
    AddTemplate(1003,14,TEXT("Offhand Shield"),20,2);
    AddTemplate(1004,11,TEXT("Incoming Ring"),0,10); AddTemplate(1005,11,TEXT("First Ring"),0,2); AddTemplate(1006,11,TEXT("Second Ring"),0,3);
    AddTemplate(1007,18,TEXT("Bag"),0,0);
    const auto Equip=[&](int32 Slot,uint32 Id)
    {
        const uint64 Guid=0x4000000000000000ull|Id;
        auto& Item=Entities.PromoteToTyped(Guid,WowTypeMask::OBJECT|WowTypeMask::ITEM); Item.Entry=Id; Item.SetField(ItemField::STACK_COUNT,1);
        Player.SetField(PlayerField::INV_SLOT_HEAD+Slot*2,uint32(Guid&0xffffffffull)); Player.SetField(PlayerField::INV_SLOT_HEAD+Slot*2+1,uint32(Guid>>32));
    };
    Equip(15,1002); Equip(16,1003); Equip(10,1005); Equip(11,1006);
    constexpr uint64 CopyGuid = 0x4000000000010002ULL;
    auto& Copy = Entities.PromoteToTyped(CopyGuid, WowTypeMask::OBJECT | WowTypeMask::ITEM);
    Copy.Entry = 1002;
    Copy.SetField(ItemField::STACK_COUNT, 1);
    Player.SetField(PlayerField::PACK_SLOT_START, uint32(CopyGuid & MAX_uint32));
    Player.SetField(PlayerField::PACK_SLOT_START + 1, uint32(CopyGuid >> 32));
    TestTrue(TEXT("Tooltip comparison distinguishes an equipment instance from the identical backpack item"),
        F.Lua.ExecuteString(TEXT(R"LUA(
            local oldTooltip, oldModified, oldCVar, oldCompare = GameTooltip, IsModifiedClick, GetCVar, GameTooltip_ShowCompareItem
            function QARestoreComparison()
                GameTooltip, IsModifiedClick, GetCVar, GameTooltip_ShowCompareItem = oldTooltip, oldModified, oldCVar, oldCompare
                QARestoreComparison, QAModified, QACompared = nil, nil, nil
            end
            GameTooltipText=GameTooltipText or CreateFont('GameTooltipText')
            GameTooltip=CreateFrame('GameTooltip','GameTooltip',UIParent)
            GameTooltip:SetOwner(UIParent,'ANCHOR_RIGHT')
            QAModified=false
            function IsModifiedClick() return QAModified end
            function GetCVar() return '1' end
            QACompared=0
            function GameTooltip_ShowCompareItem() QACompared=QACompared+1 end
            GameTooltip:SetInventoryItem('player',16)
            assert(GameTooltip:GetItem()=='Main Sword' and GameTooltip:IsEquippedItem()==1)
        )LUA")));
    WowLuaApi::UpdateItemComparisons(F.Lua.GetState());
    TestTrue(TEXT("Automatic comparison skips the same equipped instance"), F.Lua.ExecuteString(TEXT("assert(QACompared==0); QAModified=true")));
    WowLuaApi::UpdateItemComparisons(F.Lua.GetState());
    TestTrue(TEXT("Explicit comparison can still compare equipment"), F.Lua.ExecuteString(
        TEXT("assert(QACompared==1); QAModified=false; GameTooltip:SetBagItem(0,1); assert(GameTooltip:GetItem()=='Main Sword' and not GameTooltip:IsEquippedItem())")));
    WowLuaApi::UpdateItemComparisons(F.Lua.GetState());
    TestTrue(TEXT("Automatic comparison accepts a bag copy with the same template ID"), F.Lua.ExecuteString(TEXT(
        "assert(QACompared==2); GameTooltip:SetHyperlink('item:1002'); assert(not GameTooltip:IsEquippedItem()); "
        "GameTooltip:SetInventoryItem('player',16); GameTooltip:ClearLines(); assert(not GameTooltip:IsEquippedItem()); QARestoreComparison()")));
    TestTrue(TEXT("Original tooltip signatures, weapon priority and signed stat APIs"),F.Lua.ExecuteString(TEXT(R"LUA(
        Incoming=CreateFrame('GameTooltip','CompareIncoming',UIParent)
        Compare=CreateFrame('GameTooltip','CompareEquipped',UIParent)
        Incoming:SetOwner(UIParent,'ANCHOR_RIGHT'); Incoming:SetMinimumWidth(220)
        Incoming:SetHyperlink('item:1001'); local name,link=Incoming:GetItem()
        assert(name=='Incoming Sword' and link:find('item:1001:'))
        assert(Incoming:GetAnchorType()=='ANCHOR_RIGHT' and Incoming:GetMinimumWidth()==220)
        Incoming:SetAnchorType('ANCHOR_LEFT',25,4); assert(Incoming:GetAnchorType()=='ANCHOR_LEFT')
        assert(Compare:SetHyperlinkCompareItem(link,1,false,Incoming) and Compare:GetItem()=='Offhand Shield')
        assert(Compare:SetHyperlinkCompareItem(link,2,false,Incoming) and Compare:GetItem()=='Main Sword')
        local stat=GetItemStats(link); assert(stat.ITEM_MOD_STRENGTH_SHORT==4 and stat.ITEM_MOD_DAMAGE_PER_SECOND_SHORT==10)
        local supplied={keep=1}; assert(GetItemStatDelta(link,'item:1002',supplied)==supplied and supplied.keep==1)
        assert(supplied.ITEM_MOD_STRENGTH_SHORT==-3 and supplied.ITEM_MOD_DAMAGE_PER_SECOND_SHORT==8.5)
        assert(GetItemStats('item:1003').RESISTANCE0_NAME==20)
    )LUA")));
    const auto* Tip=F.Frames.GetTooltipState(F.Frames.FindFrame(TEXT("CompareEquipped")));
    TestTrue(TEXT("Compare keeps equipped context and header before the item title"),Tip && Tip->ItemId==1002 && Tip->Lines.Num()>4 && Tip->Lines[0].Text==TEXT("Currently Equipped") && Tip->Lines[1].Text==TEXT("Main Sword"));
    if(Tip)
    {
        bool Gain=false,Loss=false;
        for(const auto& Line:Tip->Lines) { if(Line.Text.StartsWith(TEXT("+8.5"))) Gain=Line.Color.G==1 && Line.Color.R==0; if(Line.Text.StartsWith(TEXT("-3"))) Loss=Line.Color.R==1 && Line.Color.G<.2f; }
        TestTrue(TEXT("Incoming minus equipped renders gains green and losses red"),Gain && Loss);
    }
    const auto* Left3=F.Frames.GetNamedFontString(TEXT("CompareEquippedTextLeft3")); const auto* Right3=F.Frames.GetNamedFontString(TEXT("CompareEquippedTextRight3"));
    const auto* Left4=F.Frames.GetNamedFontString(TEXT("CompareEquippedTextLeft4"));
    TestTrue(TEXT("Mixed rows render damage and speed together before DPS"),Left3 && Right3 && Left4 && Left3->GetText().ToString()==TEXT("2 - 4 Damage") && Right3->GetText().ToString()==TEXT("Speed 2.00") && Left4->GetText().ToString().Contains(TEXT("1.5 damage per second")));
    TestTrue(TEXT("Ring slots, unsupported indices and stale contexts follow stock behavior"),F.Lua.ExecuteString(TEXT(R"LUA(
        Incoming:SetHyperlink('item:1004'); local _,link=Incoming:GetItem()
        assert(Compare:SetHyperlinkCompareItem(link,1) and Compare:GetItem()=='First Ring')
        assert(Compare:SetHyperlinkCompareItem(link,2) and Compare:GetItem()=='Second Ring')
        assert(not Compare:SetHyperlinkCompareItem(link,3) and not Compare:IsShown() and Compare:GetItem()==nil)
        assert(not Compare:SetHyperlinkCompareItem('item:1007',1))
        Incoming:SetText('Different content'); assert(Incoming:GetItem()==nil)
        Incoming:AddDoubleLine('left','right'); Incoming:AppendText(' more')
    )LUA")));
    Tip=F.Frames.GetTooltipState(F.Frames.FindFrame(TEXT("CompareIncoming")));
    TestTrue(TEXT("AppendText follows the last inserted row"),Tip && Tip->DoubleLines.Last().LeftText==TEXT("left more"));
    // An offhand item also compares against a two-handed weapon when offhand is empty.
    Player.SetField(PlayerField::INV_SLOT_HEAD+16*2,0); Player.SetField(PlayerField::INV_SLOT_HEAD+16*2+1,0); Templates[1002].InventoryType=17;
    TestTrue(TEXT("Offhand comparison falls back to the equipped two-hander"),F.Lua.ExecuteString(TEXT("assert(Compare:SetHyperlinkCompareItem('item:1003',1) and Compare:GetItem()=='Main Sword'); assert(not Compare:SetHyperlinkCompareItem('item:1003',2))")));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudDressUpApi,"WowUnreal.Hud.DressUpPreviewApi",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudDressUpApi::RunTest(const FString&)
{
    FHudFixture F; TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& Entities=Connection->PacketHandler.EntityManager; Entities.LocalPlayerGuid=1;
    auto& Player=Entities.PromoteToTyped(1,WowTypeMask::OBJECT|WowTypeMask::UNIT|WowTypeMask::PLAYER);
    Player.SetField(PlayerField::INV_SLOT_HEAD+15*2,123);
    F.Context.ConnectionManager=Connection.Get(); F.Context.EntityManager=&Entities;
    FWowPlayerEntity Remote;
    Remote.SetField(PlayerField::VISIBLE_ITEM_BASE,21524);
    Remote.SetField(PlayerField::VISIBLE_ITEM_BASE+2*PlayerField::EQUIPMENT_SLOT_BACK,2316);
    TestEqual(TEXT("Remote helm uses the public visible slot"),WowVisibleEquipment::GetEntry(Remote,PlayerField::EQUIPMENT_SLOT_HEAD),21524u);
    Remote.SetField(PlayerField::FLAGS,0x400);
    TestEqual(TEXT("Remote hide-helm suppresses the equipped head item"),WowVisibleEquipment::GetEntry(Remote,PlayerField::EQUIPMENT_SLOT_HEAD),0u);
    TestEqual(TEXT("Remote cloak stays visible"),WowVisibleEquipment::GetEntry(Remote,PlayerField::EQUIPMENT_SLOT_BACK),2316u);
    TestTrue(TEXT("ShowingHelm reads the local player's setting"),F.Lua.ExecuteString(TEXT("assert(ShowingHelm() == 1 and ShowingCloak() == 1)")));
    Player.SetField(PlayerField::FLAGS,0xC00);
    TestTrue(TEXT("Hidden slots return nil to stock FrameXML"),F.Lua.ExecuteString(TEXT("assert(ShowingHelm() == nil and ShowingCloak() == nil)")));
    FWowItemTemplate Chest; Chest.Id=2370; Chest.InventoryType=5; Connection->PacketHandler.ItemTemplates.Add(Chest.Id,Chest);
    FWowItemTemplate Food; Food.Id=117; Connection->PacketHandler.ItemTemplates.Add(Food.Id,Food);
    uint64 Unit=0; float Facing=0,Scale=0; FVector Position=FVector::ZeroVector; TArray<uint32> Tried; TArray<bool> Dressed;
    F.Frames.OnUnitModel=[&](int64,uint64 Guid){Unit=Guid;}; F.Frames.OnModelFacing=[&](int64,float Value){Facing=Value;};
    F.Frames.OnModelScale=[&](int64,float Value){Scale=Value;}; F.Frames.OnModelPosition=[&](int64,const FVector& Value){Position=Value;};
    F.Frames.OnModelTryOn=[&](int64,uint32 Id,uint32 Type){ Tried.Add(Id); TestEqual(TEXT("Preview receives real inventory type"),Type,5u); };
    F.Frames.OnModelDress=[&](int64,bool Value){Dressed.Add(Value);};
    const char* Xml="<Ui><DressUpModel name='PreviewModel' parent='UIParent' scale='2'><Size x='316' y='331'/><Anchors><Anchor point='CENTER'/></Anchors></DressUpModel></Ui>";
    TArray<uint8> Bytes; Bytes.Append(reinterpret_cast<const uint8*>(Xml),FCStringAnsi::Strlen(Xml));
    const auto Parsed=FWowFrameXmlParser::ParseXml(Bytes,TEXT("DressUpScaleFixture")); if(!TestEqual(TEXT("Model XML parsed"),Parsed.Num(),1)) return false;
    const int64 H=F.Frames.CreateFrame(Parsed[0].FrameDef); F.Events.CreateFrameObject(H,TEXT("PreviewModel"));
    TestEqual(TEXT("XML model scale does not stretch the UI frame"),F.Frames.GetFrameDef(H)->Scale,1.f);
    TestEqual(TEXT("XML retains the independent model scale"),F.Frames.GetFrameDef(H)->ModelScale,2.f);
    TestTrue(TEXT("Stock model setters, getters, try-on, reset and refresh reach the renderer"),F.Lua.ExecuteString(TEXT(R"LUA(
        assert(PreviewModel:GetScale()==1 and PreviewModel:GetModelScale()==2)
        PreviewModel:SetUnit('player'); PreviewModel:SetRotation(.61); assert(math.abs(PreviewModel:GetFacing()-.61)<.001)
        PreviewModel:SetFacing(1.5); PreviewModel:SetModelScale(1.25); PreviewModel:SetPosition(.2,-.3,.4)
        assert(PreviewModel:GetFacing()==1.5 and PreviewModel:GetModelScale()==1.25)
        local x,y,z=PreviewModel:GetPosition(); assert(math.abs(x-.2)<.001 and math.abs(y+.3)<.001 and math.abs(z-.4)<.001)
        assert(IsDressableItem('item:2370') and not IsDressableItem('item:117'))
        PreviewModel:TryOn('item:2370'); PreviewModel:TryOn('item:117'); PreviewModel:Undress(); PreviewModel:Dress(); PreviewModel:RefreshUnit()
    )LUA")));
    TestEqual(TEXT("Refresh retains the source unit"),Unit,uint64(1)); TestEqual(TEXT("Facing request"),Facing,1.5f); TestEqual(TEXT("Scale request"),Scale,1.25f);
    TestTrue(TEXT("Position request"),Position.Equals(FVector(.2,-.3,.4),.001)); TestEqual(TEXT("Only wearable item is tried"),Tried.Num(),1);
    TestTrue(TEXT("Undress and reset have distinct requests"),Dressed.Num()==2 && !Dressed[0] && Dressed[1]);
    TestEqual(TEXT("Preview never mutates authoritative equipment"),Player.GetField(PlayerField::INV_SLOT_HEAD+15*2),123u);
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudDressUpWeaponPreview, "WowUnreal.Hud.DressUpWeaponPreview", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FHudDressUpWeaponPreview::RunTest(const FString&)
{
    constexpr uint8 MainHand = PlayerField::EQUIPMENT_SLOT_MAINHAND;
    constexpr uint8 OffHand = PlayerField::EQUIPMENT_SLOT_OFFHAND;
    constexpr uint8 Ranged = PlayerField::EQUIPMENT_SLOT_RANGED;
    constexpr uint8 Shirt = PlayerField::EQUIPMENT_SLOT_SHIRT;
    constexpr uint32 Axe = 12282, Gun = 2508, Bow = 2504, Sword = 25, Shield = 2212, TrapperShirt = 148;
    const auto Visible = [](uint8 Slot) { return PlayerField::VISIBLE_ITEM_BASE + 2 * Slot; };
    FWowPlayerEntity Player;
    Player.SetField(Visible(MainHand), Axe);
    Player.SetField(Visible(Ranged), Gun);
    Player.SetField(Visible(Shirt), TrapperShirt);
    FWowUiDressUpPreview Preview;
    Preview.SetUnit(1);
    const auto Check = [&](const TCHAR* Phase, uint32 Main, uint32 Off, uint32 WornShirt)
    {
        const auto Items = Preview.PreviewItems(Player);
        TestEqual(FString::Printf(TEXT("%s right hand"), Phase), Items.FindRef(MainHand), Main);
        TestEqual(FString::Printf(TEXT("%s left hand"), Phase), Items.FindRef(OffHand), Off);
        TestEqual(FString::Printf(TEXT("%s shirt"), Phase), Items.FindRef(Shirt), WornShirt);
        TestFalse(FString::Printf(TEXT("%s has no third weapon"), Phase), Items.Contains(Ranged));
    };

    Check(TEXT("Starting dwarf hunter"), Axe, 0, TrapperShirt);
    Preview.TryOn(Gun, 26);
    Check(TEXT("Explicit gun"), Gun, 0, TrapperShirt);
    Preview.Dress(true);
    Check(TEXT("Reset restores melee outfit"), Axe, 0, TrapperShirt);
    Preview.TryOn(Bow, 15);
    Check(TEXT("Explicit bow"), 0, Bow, TrapperShirt);
    Preview.TryOn(Sword, 21);
    Check(TEXT("Melee weapon replaces previewed bow"), Sword, 0, TrapperShirt);

    Player.SetField(Visible(MainHand), Sword);
    Player.SetField(Visible(OffHand), Shield);
    Preview.Dress(true);
    Check(TEXT("Reset restores sword and shield"), Sword, Shield, TrapperShirt);
    Preview.TryOn(Gun, 26);
    Check(TEXT("Gun clears the shield"), Gun, 0, TrapperShirt);
    Preview.TryOn(Shield, 14);
    Check(TEXT("Shield replaces previewed gun"), 0, Shield, TrapperShirt);
    Preview.Dress(false);
    Check(TEXT("Undress clears the outfit"), 0, 0, 0);
    Preview.TryOn(Gun, 26);
    Check(TEXT("Gun over an undressed preview"), Gun, 0, 0);
    Preview.Dress(true);
    Check(TEXT("Reset after undress restores equipment"), Sword, Shield, TrapperShirt);
    TestEqual(TEXT("World ranged slot never changed"), Player.GetField(Visible(Ranged)), Gun);
    TestEqual(TEXT("World main hand never changed"), Player.GetField(Visible(MainHand)), Sword);
    TestEqual(TEXT("World off hand never changed"), Player.GetField(Visible(OffHand)), Shield);
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudFrameSizeChanged, "WowUnreal.Hud.FrameSizeChanged", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FHudFrameSizeChanged::RunTest(const FString&)
{
    FHudFixture F;
    return TestTrue(TEXT("Direct resize reports both resolved dimensions once and preserves the hook chain"),
        F.Lua.ExecuteString(TEXT(R"LUA(
            ResizeFrame = CreateFrame('Frame', 'ResizeFrame', UIParent)
            ResizeFrame:SetSize(180, 90)
            ResizeFrame:SetScale(.75)
            ResizeFrame:SetPoint('CENTER')
            local calls, hooks = 0, 0
            ResizeFrame:SetScript('OnSizeChanged', function(self, width, height)
                assert(self == ResizeFrame and this == self)
                assert(type(width) == 'number' and type(height) == 'number')
                assert(math.abs(width - self:GetWidth()) < .01 and math.abs(height - self:GetHeight()) < .01)
                assert(arg1 == width and arg2 == height)
                calls = calls + 1
            end)
            ResizeFrame:HookScript('OnSizeChanged', function(_, width, height)
                assert(type(width) == 'number' and type(height) == 'number')
                hooks = hooks + 1
                assert(hooks == calls)
            end)
            ResizeFrame:SetWidth(240)
            assert(calls == 1 and hooks == 1, 'direct resize lost OnSizeChanged')
            ResizeFrame:SetWidth(240)
            assert(calls == 1 and hooks == 1, 'equal width fired OnSizeChanged')
            ResizeFrame:SetHeight(130)
            assert(calls == 2 and hooks == 2)
            ResizeFrame:ClearAllPoints()
            ResizeFrame:SetPoint('CENTER', UIParent, 'CENTER', 30, 0)
            assert(calls == 2 and hooks == 2, 'position-only change fired OnSizeChanged')

            local fixed = CreateFrame('Frame', 'FixedResizeFrame', UIParent)
            fixed:SetHeight(20)
            fixed:SetPoint('LEFT', ResizeFrame, 'LEFT', 10, 0)
            fixed:SetPoint('RIGHT', ResizeFrame, 'RIGHT', -10, 0)
            local fixedCalls = 0
            fixed:SetScript('OnSizeChanged', function(self, width, height)
                assert(math.abs(width - self:GetWidth()) < .01 and math.abs(height - 35) < .01)
                fixedCalls = fixedCalls + 1
            end)
            fixed:SetWidth(250)
            assert(fixedCalls == 0, 'anchor-constrained width stayed unchanged')
            fixed:SetHeight(35)
            assert(fixedCalls == 1)
        )LUA")));
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUiWindowMovement,"WowUnreal.Hud.WindowMovement",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FUiWindowMovement::RunTest(const FString&)
{
    FHudFixture F;
    TestTrue(TEXT("Movement setup uses the public APIs"),F.Lua.ExecuteString(TEXT(R"LUA(
        Move=CreateFrame('Frame','Move',UIParent); Move:SetSize(180,100); Move:SetScale(.8)
        Move:SetPoint('TOPLEFT',UIParent,'TOPLEFT',100,-100); Move:EnableMouse(true)
        assert(not Move:IsMovable() and not Move:IsResizable() and not Move:IsClampedToScreen())
        Move:SetMovable(true); Move:SetResizable(true); Move:SetClampedToScreen(true)
        Move:SetMinResize(120,80); Move:SetMaxResize(260,180)
        assert(Move:IsMovable()==1 and Move:IsResizable()==1 and Move:IsClampedToScreen()==1)
        assert(Move:GetMinResize()==120 and Move:GetMaxResize()==260)
        Move:RegisterForDrag('LeftButton')
        Move:SetScript('OnDragStart',function(self) assert(self:IsDragging()); self:StartMoving(); self:StartMoving() end)
        Move:SetScript('OnDragStop',function(self) self:StopMovingOrSizing() end)
    )LUA")));
    const int64 H=F.Frames.FindFrame(TEXT("Move")); const auto Before=F.Frames.GetLayoutRect(H);
    F.Frames.UpdateMouseHover(100,100); F.Frames.DispatchMouseDown(H,TEXT("LeftButton"));
    TestTrue(TEXT("Registered native drag starts the stock handler"),F.Frames.DispatchDragStart(H,TEXT("LeftButton")));
    F.Frames.UpdateMouseHover(220,150); F.Frames.DispatchDragStop(H,TEXT("LeftButton"));
    const auto After=F.Frames.GetLayoutRect(H);
    TestTrue(TEXT("Drag state ends with native release"),F.Lua.ExecuteString(TEXT("assert(not Move:IsDragging())")));
    TestTrue(TEXT("Movement follows physical pointer delta at non-unit scale"),FMath::IsNearlyEqual(After.X-Before.X,120/F.Frames.GetScreenScale(),.01) && FMath::IsNearlyEqual(After.Y-Before.Y,50/F.Frames.GetScreenScale(),.01));
    F.Frames.UpdateMouseHover(300,200);
    TestTrue(TEXT("Stop prevents later cursor movement from changing the frame"),After.Equals(F.Frames.GetLayoutRect(H),.01));
    TestTrue(TEXT("Resize starts"),F.Lua.ExecuteString(TEXT(R"LUA(
        SizeCalls=0
        Move:SetScript('OnSizeChanged', function(self,width,height)
            assert(math.abs(width-self:GetWidth())<.01 and math.abs(height-self:GetHeight())<.01)
            SizeCalls=SizeCalls+1
        end)
        Move:StartSizing('BOTTOMRIGHT')
    )LUA")));
    F.Frames.UpdateMouseHover(2000,2000); F.Lua.ExecuteString(TEXT("Move:StopMovingOrSizing()"));
    TestTrue(TEXT("Native resizing fires once at the final dimensions"),F.Lua.ExecuteString(TEXT("assert(SizeCalls==1)")));
    TestTrue(TEXT("Resize honors max bounds"),F.Lua.ExecuteString(TEXT("assert(math.abs(Move:GetWidth()-260)<.01 and math.abs(Move:GetHeight()-180)<.01); Move:StartMoving()")));
    F.Frames.UpdateMouseHover(-2000,-2000); F.Lua.ExecuteString(TEXT("Move:StopMovingOrSizing()"));
    const auto Clamped=F.Frames.GetLayoutRect(H);
    TestTrue(TEXT("Clamped dragging cannot lose the window off screen"),Clamped.X>=0 && Clamped.Y>=0);
    TestTrue(TEXT("Clamp insets persist and disabling clamp restores unrestricted placement"),F.Lua.ExecuteString(TEXT("Move:SetClampRectInsets(5,6,7,8); local l,r,t,b=Move:GetClampRectInsets(); assert(l==5 and r==6 and t==7 and b==8); Move:SetClampedToScreen(false); Move:ClearAllPoints(); Move:SetPoint('TOPLEFT',UIParent,'TOPLEFT',-500,500); assert(Move:GetLeft()<0)")));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowFrameArgumentUnwindTest, "WowUnreal.Hud.LuaUnwind.FrameArguments",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowFrameArgumentUnwindTest::RunTest(const FString&)
{
    FHudFixture F;
    const int32 StackTop = lua_gettop(F.Lua.GetState());
    const bool bPassed = TestTrue(TEXT("Invalid FrameXML arguments return through pcall and preserve widget state"),
        F.Lua.ExecuteString(TEXT(R"LUA(
        local function rejected(expected, fn, ...)
            local ok, message=pcall(fn,...)
            assert(not ok and type(message)=='string' and message:find(expected,1,true))
        end
        local parent=CreateFrame('Frame','QaLuaFrameParent',UIParent)
        local child=CreateFrame('Frame','QaLuaFrameChild',parent)
        parent:SetSize(160,100); parent:SetPoint('CENTER')
        child:SetSize(30,20)
        child:SetPoint('TOPLEFT',parent,'TOPLEFT',1,-2)
        rejected('number expected',child.SetPoint,child,'TOPLEFT','QaLuaFrameParent','TOPLEFT',5,{})
        rejected('number expected',child.SetPoint,child,'TOPLEFT',parent,5,{})
        rejected('number expected',child.SetPoint,child,'TOPLEFT','TOPLEFT',5,{})
        rejected('string expected',child.SetPoint,child,'TOPLEFT',nil,{},5,6)
        rejected('number expected',child.SetPoint,child,'TOPLEFT',5,{})
        local p,r,rp,x,y=child:GetPoint()
        assert(child:GetNumPoints()==1 and p=='TOPLEFT' and r==parent and rp=='TOPLEFT' and x==1 and y==-2)
        local function point(relative, x, y)
            local p,r,rp,actualX,actualY=child:GetPoint()
            assert(child:GetNumPoints()==1 and p=='TOPLEFT' and r==parent and rp==relative
                and actualX==x and actualY==y)
        end
        child:SetPoint('TOPLEFT','QaLuaFrameParent','BOTTOMLEFT',7,8); point('BOTTOMLEFT',7,8)
        child:SetPoint('TOPLEFT',parent,'9',10); point('TOPLEFT',9,10)
        child:SetPoint('TOPLEFT','QaLuaFrameParent',11,12); point('TOPLEFT',11,12)
        child:SetPoint('TOPLEFT','BOTTOMLEFT',13,14); point('BOTTOMLEFT',13,14)
        child:SetPoint('TOPLEFT',nil,'BOTTOMLEFT',15,16); point('BOTTOMLEFT',15,16)
        child:SetPoint('TOPLEFT','17',18); point('TOPLEFT',17,18)
        child:SetPoint('TOPLEFT','$PARENT','TOPLEFT',19,20); point('TOPLEFT',19,20)
        assert(not QaLuaFrameTexture and not QaLuaFrameGlobalTexture and not QaLuaFrameLabel)
        rejected('string expected',parent.CreateTexture,parent,'QaLuaFrameTexture','ARTWORK',{})
        rejected('string expected',parent.CreateFontString,parent,'QaLuaFrameLabel',{},nil)
        rejected('string expected',CreateTexture,'QaLuaFrameGlobalTexture',parent,'OVERLAY',{})
        assert(not QaLuaFrameTexture
            and not QaLuaFrameGlobalTexture and not QaLuaFrameLabel)
        local texture=parent:CreateTexture('QaLuaFrameTexture','ARTWORK')
        local label=parent:CreateFontString('QaLuaFrameLabel','OVERLAY')
        local globalTexture=CreateTexture('QaLuaFrameGlobalTexture',parent,'OVERLAY')
        assert(texture==QaLuaFrameTexture and texture:GetDrawLayer()=='ARTWORK')
        assert(label==QaLuaFrameLabel and label:GetDrawLayer()=='OVERLAY' and label:GetFontObject()==nil)
        assert(globalTexture==QaLuaFrameGlobalTexture and globalTexture:GetDrawLayer()=='OVERLAY')
        assert(texture:GetName()=='QaLuaFrameTexture' and label:GetName()=='QaLuaFrameLabel')
        local unnamed=parent:CreateTexture()
        assert(unnamed:GetName()==nil and unnamed:GetDrawLayer()=='ARTWORK')
        texture:SetPoint('CENTER','$parent','CENTER',2,3)
        rejected('number expected',texture.SetPoint,texture,'CENTER','$parent','CENTER',4,{})
        local p,r,rp,x,y=texture:GetPoint()
        assert(texture:GetNumPoints()==1 and p=='CENTER' and r==parent and rp=='CENTER' and x==2 and y==3)
        texture:SetPoint('CENTER',parent,'CENTER',4,5)
        local _,relative,_,x,y=texture:GetPoint()
        assert(texture:GetNumPoints()==1 and relative==parent and x==4 and y==5)
        rejected('string expected',parent.CreateAnimationGroup,parent,{})
        assert(select('#',parent:GetAnimationGroups())==0)
        local group=parent:CreateAnimationGroup('QaLuaFrameAnimation')
        assert(select('#',parent:GetAnimationGroups())==1 and parent:GetAnimationGroups()==group)
        local anim=group:CreateAnimation('Alpha')
        anim:SetDuration(.25)
        assert(group:GetAnimations()==anim and anim:GetDuration()==.25)
        local log=CreateFrame('ScrollingMessageFrame','QaLuaFrameScroll',UIParent)
        log:SetInsertMode('BOTTOM')
        rejected('TOP or BOTTOM expected',log.SetInsertMode,log,'SIDE')
        rejected('string expected',log.SetInsertMode,log,{})
        assert(log:GetInsertMode()=='BOTTOM')
        log:SetInsertMode('TOP'); assert(log:GetInsertMode()=='TOP')
        log:SetInsertMode('BOTTOM'); assert(log:GetInsertMode()=='BOTTOM')
        )LUA")));
    return TestEqual(TEXT("Frame argument handling preserves the Lua stack"), lua_gettop(F.Lua.GetState()), StackTop)
        && bPassed;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowBoundedFontString, "WowUnreal.Hud.BoundedFontString",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowBoundedFontString::RunTest(const FString&)
{
    FHudFixture F;
    TestTrue(TEXT("A fixed region and a free-height region keep the same complete text"), F.Lua.ExecuteString(TEXT(R"LUA(
        local owner=CreateFrame('Frame','FontBoundsOwner',UIParent)
        owner:SetSize(93,38); owner:SetPoint('CENTER')
        local text='Formula: Enchant Weapon - Minor Beastslayer\nRequires Enchanting (90)\nUse: Teaches you the enchantment.'
        BoundedLabel=owner:CreateFontString('BoundedLabel',nil,'GameFontNormal'); BoundedLabel:SetPoint('TOPLEFT')
        BoundedLabel:SetSize(93,38); BoundedLabel:SetText(text)
        FullHeightLabel=owner:CreateFontString('FullHeightLabel',nil,'GameFontNormal'); FullHeightLabel:SetPoint('TOPLEFT')
        FullHeightLabel:SetWidth(93); FullHeightLabel:SetText(text)
        RichBoundedLabel=owner:CreateFontString('RichBoundedLabel',nil,'GameFontNormal')
        RichBoundedLabel:SetPoint('TOPLEFT'); RichBoundedLabel:SetPoint('BOTTOMRIGHT')
        RichBoundedLabel:SetText('|cffffffff'..text..'|r')
        assert(BoundedLabel:GetText()==text and FullHeightLabel:GetText()==text)
        assert(RichBoundedLabel:GetText()=='|cffffffff'..text..'|r')
        assert(math.abs(BoundedLabel:GetHeight()-38)<.1 and FullHeightLabel:GetHeight()>38)
        assert(math.abs(RichBoundedLabel:GetHeight()-38)<.1)
    )LUA")));
    const auto* Bounded = F.Frames.GetNamedFontString(TEXT("BoundedLabel"));
    const auto* FreeHeight = F.Frames.GetNamedFontString(TEXT("FullHeightLabel"));
    const auto* Rich = F.Frames.GetNamedFontString(TEXT("RichBoundedLabel"));
    TestTrue(TEXT("Constrained plain and styled paragraphs use Slate's last-visible-line ellipsis"),
        Bounded && Rich && Bounded->GetTextOverflowPolicy() == ETextOverflowPolicy::MultilineEllipsis &&
        Rich->GetTextOverflowPolicy() == ETextOverflowPolicy::MultilineEllipsis);
    TestTrue(TEXT("Unconstrained height leaves text available to paint on every line"),
        FreeHeight && FreeHeight->GetTextOverflowPolicy() == ETextOverflowPolicy::Clip &&
        FreeHeight->GetClipping() == EWidgetClipping::Inherit);
    TestTrue(TEXT("Clearing the fixed height restores wrapping and natural height"), F.Lua.ExecuteString(TEXT(
        "BoundedLabel:SetHeight(0); assert(BoundedLabel:GetHeight()==FullHeightLabel:GetHeight())")));
    TestTrue(TEXT("A short nominal height leaves room for one line and preserves a short name"), F.Lua.ExecuteString(TEXT(
        "BoundedLabel:SetHeight(1); BoundedLabel:SetText('Boots'); "
        "assert(BoundedLabel:GetHeight()>1 and BoundedLabel:GetText()=='Boots')")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowUnitNameEllipsis, "WowUnreal.Hud.UnitNameEllipsis",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowUnitNameEllipsis::RunTest(const FString&)
{
    FHudFixture F;
    if (!TestTrue(TEXT("Unit names retain their complete Lua text and measured width"), F.Lua.ExecuteString(TEXT(R"LUA(
        local owner=CreateFrame('Frame','NameplateProbe',UIParent)
        owner:SetSize(250,100); owner:SetPoint('CENTER'); owner:SetScale(.75)
        local text='Salvaged Siege Engine with Thunderous Cannons'
        names={'FocusFrameTextureFrameName','TargetFrameTextureFrameName','PlayerName'}
        for i,name in ipairs(names) do
            local label=owner:CreateFontString(name,nil,'GameFontNormalSmall')
            label:SetPoint('CENTER'); label:SetSize(i==1 and 120 or 100,10)
            label:SetText(text)
            assert(label:GetText()==text and label:GetStringWidth()>label:GetWidth())
        end
    )LUA")))) return false;

    F.Frames.RefreshLayout();
    const auto DisplayText = [&F](const TCHAR* Name)
    {
        auto* Label = F.Frames.GetNamedFontString(Name);
        if (!Label) return FString();
        TSharedRef<SWidget> Widget = Label->TakeWidget();
        while (Widget->GetTypeAsString() != TEXT("STextBlock"))
        {
            FChildren* Children = Widget->GetChildren();
            if (!Children || Children->Num() != 1) return FString();
            Widget = Children->GetChildAt(0);
        }
        return StaticCastSharedRef<STextBlock>(Widget)->GetText().ToString();
    };

    for (const TCHAR* Name : {TEXT("FocusFrameTextureFrameName"), TEXT("TargetFrameTextureFrameName"), TEXT("PlayerName")})
    {
        const FString Visible = DisplayText(Name);
        TestTrue(Name, Visible.StartsWith(TEXT("Salvaged")) && Visible.EndsWith(TEXT("...")));
    }
    TestTrue(TEXT("A short name and a newly widened frame show the full name"), F.Lua.ExecuteString(TEXT(
        "PlayerName:SetText('Driver'); FocusFrameTextureFrameName:SetWidth(500)")));
    F.Frames.RefreshLayout();
    TestEqual(TEXT("Short name"), DisplayText(TEXT("PlayerName")), FString(TEXT("Driver")));
    TestEqual(TEXT("Widened focus"), DisplayText(TEXT("FocusFrameTextureFrameName")),
        FString(TEXT("Salvaged Siege Engine with Thunderous Cannons")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUiRegionControls,"WowUnreal.Hud.RegionControls",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FUiRegionControls::RunTest(const FString&)
{
    FHudFixture F;
    TestTrue(TEXT("Dynamic texture regions use canonical anchors, dimensions and visibility"),F.Lua.ExecuteString(TEXT(R"LUA(
        Owner=CreateFrame('Frame','Owner',UIParent); Owner:SetSize(300,180); Owner:SetPoint('CENTER'); Owner:SetScale(.8)
        Tex=Owner:CreateTexture('OwnerTexture','BACKGROUND'); Tex:SetTexture(1,0,0,.5)
        Tex:SetSize(60,40); Tex:SetPoint('TOPLEFT',Owner,'TOPLEFT',20,-30)
        assert(Tex:GetParent()==Owner and Tex:GetNumPoints()==1)
        local a,b,c,x,y=Tex:GetPoint(); assert(a=='TOPLEFT' and b==Owner and c=='TOPLEFT' and x==20 and y==-30)
        assert(math.abs(Tex:GetWidth()-60)<.1 and math.abs(Tex:GetHeight()-40)<.1)
        Tex:SetTexCoord(.1,.7,.2,.9); local ulx,uly,llx,lly,urx,ury,lrx,lry=Tex:GetTexCoord()
        assert(math.abs(ulx-.1)<.001 and math.abs(uly-.2)<.001 and math.abs(lrx-.7)<.001 and math.abs(lry-.9)<.001)
        Tex:SetDrawLayer('OVERLAY',3); local layer,sub=Tex:GetDrawLayer(); assert(layer=='OVERLAY' and sub==3)
        Tex:Hide(); assert(not Tex:IsShown()); Tex:Show(); assert(Tex:IsShown())
        Tex:ClearAllPoints(); assert(Tex:GetNumPoints()==0 and Tex:IsShown() and not Tex:IsVisible()); Tex:Show(); assert(not Tex:IsVisible()); Tex:SetAllPoints(Owner); assert(Tex:IsVisible())
        assert(Tex:GetNumPoints()==2 and math.abs(Tex:GetWidth()-Owner:GetWidth())<.1)
        Other=CreateTexture(nil,Owner,'BORDER'); Other:SetSize(30,20); Other:SetPoint('CENTER',Tex,'CENTER')
        assert(Other:GetName()==nil and Other:GetParent()==Owner and select(2,Other:GetPoint())==Tex)
        Label=Owner:CreateFontString('ControlLabel',nil,'GameFontNormal'); Label:SetSize(180,80); Label:SetPoint('CENTER'); Label:SetText('long words that should wrap onto more than one line')
        Label:SetJustifyH('RIGHT'); Label:SetJustifyV('BOTTOM'); assert(Label:GetJustifyH()=='RIGHT' and Label:GetJustifyV()=='BOTTOM')
        Label:SetWordWrap(false); assert(not Label:CanWordWrap()); Label:SetWordWrap(true); assert(Label:CanWordWrap()==1)
        Label:SetNonSpaceWrap(true); assert(Label:CanNonSpaceWrap()==1)
        Label:SetSpacing(3); assert(Label:GetSpacing()==3)
        Label:SetShadowOffset(2,-3); local x,y=Label:GetShadowOffset(); assert(math.abs(x-2)<.001 and math.abs(y+3)<.001)
        Label:SetShadowColor(.2,.3,.4,.5); local r,g,b,a=Label:GetShadowColor(); assert(math.abs(r-.2)<.001 and math.abs(a-.5)<.001)
        Label:SetTextHeight(20); assert(math.abs(Label:GetTextHeight()-20)<1.5)
        ControlFont=CreateFont('ControlFont'); ControlFont:SetFont('Fonts\\FRIZQT__.TTF',14)
        ControlFont:SetJustifyH('LEFT'); ControlFont:SetJustifyV('TOP'); ControlFont:SetSpacing(5); ControlFont:SetWordWrap(false)
        ControlFont:SetShadowOffset(1,-1); ControlFont:SetShadowColor(0,0,0,1)
        Label:SetFontObject(ControlFont)
        assert(Label:GetFontObject()==ControlFont and Label:GetJustifyH()=='RIGHT' and Label:GetJustifyV()=='BOTTOM'
            and Label:GetSpacing()==3 and Label:CanWordWrap()==1)
        local clean=Owner:CreateFontString()
        clean:SetFontObject(ControlFont)
        assert(clean:GetJustifyH()=='LEFT' and clean:GetJustifyV()=='TOP'
            and clean:GetSpacing()==5 and not clean:CanWordWrap())
    )LUA")));
    const auto* Image=F.Frames.GetNamedTexture(TEXT("OwnerTexture")); const auto* Slot=Image?Cast<UCanvasPanelSlot>(Image->Slot):nullptr;
    TestTrue(TEXT("Draw layer/sublevel changes reach the native image"),Slot && Slot->GetZOrder()==303);
    TestTrue(TEXT("Region definitions survive a full layout refresh"),F.Lua.ExecuteString(TEXT("Owner:SetSize(350,200); assert(math.abs(Tex:GetWidth()-350)<.1 and math.abs(Tex:GetHeight()-200)<.1)")));
    TestTrue(TEXT("Create a moving leaf texture and a separate referenced texture"),F.Lua.ExecuteString(TEXT("Leaf=Owner:CreateTexture('Leaf'); Leaf:SetSize(10,20); Leaf:SetPoint('TOPLEFT',Owner,'TOPLEFT',4,-5); Linked=CreateFrame('Button','Linked',Owner); Linked:SetSize(10,10); Linked:SetPoint('CENTER',Tex,'CENTER')")));
    F.Frames.RefreshLayout();
    TestTrue(TEXT("Moving a leaf updates its actual native slot immediately"),F.Lua.ExecuteString(TEXT("Leaf:ClearAllPoints(); Leaf:SetPoint('TOPLEFT',Owner,'TOPLEFT',24,-15); Leaf:SetSize(18,28)")));
    const auto* LeafSlot=Cast<UCanvasPanelSlot>(F.Frames.GetNamedTexture(TEXT("Leaf"))->Slot);
    TestTrue(TEXT("Leaf anchors and dimensions reach Slate without a full refresh"),LeafSlot && LeafSlot->GetPosition().Equals(FVector2D(24,15)*F.Frames.GetUIScale(),.1) && LeafSlot->GetSize().Equals(FVector2D(18,28)*F.Frames.GetUIScale(),.1));
    const auto Linked=F.Frames.FindFrame(TEXT("Linked")); const auto Before=F.Frames.GetLayoutRect(Linked);
    TestTrue(TEXT("Moving a referenced region invalidates its dependent frame"),F.Lua.ExecuteString(TEXT("Tex:ClearAllPoints(); Tex:SetSize(120,80); Tex:SetPoint('TOPLEFT',Owner,'TOPLEFT',40,-40)")));
    F.Frames.UpdateMouseHover(-1,-1); const auto After=F.Frames.GetLayoutRect(Linked);
    TestTrue(TEXT("A frame anchored to the texture follows its new rectangle"),!Before.Equals(After,.1) && FMath::IsNearlyEqual(After.X+After.Z/2,F.Frames.GetRegionRect(TEXT("OwnerTexture")).X+48,.1));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudMouseFocus,"WowUnreal.Hud.MouseFocus",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudMouseFocus::RunTest(const FString&)
{
    FHudFixture F;
    if (!TestTrue(TEXT("Create a named frame and an anonymous frame with real hit regions"), F.Lua.ExecuteString(TEXT(R"LUA(
        FocusA=CreateFrame('Frame','FocusA',UIParent)
        FocusA:SetSize(80,40); FocusA:SetPoint('TOPLEFT',UIParent,'TOPLEFT',40,-40); FocusA:EnableMouse(true)
        FocusB=CreateFrame('Frame',nil,UIParent)
        FocusB:SetSize(80,40); FocusB:SetPoint('TOPLEFT',UIParent,'TOPLEFT',160,-40); FocusB:EnableMouse(true)
        FocusA:SetScript('OnEnter',function() FocusOnEnter=GetMouseFocus() end)
        FocusA:SetScript('OnLeave',function() FocusOnLeave=GetMouseFocus() end)
        FocusB:SetScript('OnEnter',function() FocusOnEnter=GetMouseFocus() end)
        assert(GetMouseFocus()==nil)
    )LUA")))) return false;
    F.Frames.RefreshLayout();
    const float Scale = F.Frames.GetScreenScale();
    F.Frames.UpdateMouseHover(80*Scale,60*Scale);
    TestTrue(TEXT("Named focus returns the existing object before OnEnter"), F.Lua.ExecuteString(TEXT("assert(GetMouseFocus()==FocusA and FocusOnEnter==FocusA)")));
    F.Frames.UpdateMouseHover(200*Scale,60*Scale);
    TestTrue(TEXT("Anonymous focus is identical in Lua and installed before OnLeave"), F.Lua.ExecuteString(TEXT("assert(GetMouseFocus()==FocusB and FocusOnEnter==FocusB and FocusOnLeave==FocusB)")));
    TestTrue(TEXT("Hiding the focused frame invalidates its focus"), F.Lua.ExecuteString(TEXT("FocusB:Hide(); assert(GetMouseFocus()==nil)")));
    F.Frames.UpdateMouseHover(80*Scale,60*Scale,true);
    TestTrue(TEXT("A native Slate window excludes covered FrameXML focus"), F.Lua.ExecuteString(TEXT("assert(GetMouseFocus()==nil)")));
    F.Frames.UpdateMouseHover(-1,-1);
    return TestTrue(TEXT("No focus outside the game viewport"), F.Lua.ExecuteString(TEXT("assert(GetMouseFocus()==nil)")));
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUiButtonInputStates,"WowUnreal.Hud.ButtonInputStates",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FUiButtonInputStates::RunTest(const FString&)
{
    FHudFixture F;
    FWowFrameDef D; D.Name=TEXT("InputButton"); D.Parent=TEXT("UIParent"); D.Type=EWowFrameType::Button; D.Width=100; D.Height=40;
    D.Anchors.Add({EWowAnchorPoint::TOPLEFT,TEXT("UIParent"),EWowAnchorPoint::TOPLEFT,40,-40}); const auto H=F.Frames.CreateFrame(D);
    F.Frames.RefreshLayout(); const auto R=F.Frames.GetLayoutRect(H); const float S=F.Frames.GetScreenScale();
    TestTrue(TEXT("Button scripts initialize"),F.Lua.ExecuteString(TEXT("EnterCount=0; ClickCount=0; InputButton:SetScript('OnEnter',function() EnterCount=EnterCount+1 end); InputButton:SetScript('OnClick',function() ClickCount=ClickCount+1 end)")));
    F.Frames.UpdateMouseHover(-100,-100); F.Frames.UpdateMouseHover((R.X+50)*S,(R.Y+20)*S);
    TestTrue(TEXT("Enabled hover and locked pressed states work"),F.Lua.ExecuteString(TEXT("assert(EnterCount==1); InputButton:SetButtonState('PUSHED',true); assert(InputButton:GetButtonState()=='PUSHED'); InputButton:Disable(); assert(InputButton:GetButtonState()=='DISABLED' and not InputButton:GetMotionScriptsWhileDisabled())")));
    F.Frames.UpdateMouseHover(-100,-100); F.Frames.UpdateMouseHover((R.X+50)*S,(R.Y+20)*S); F.Frames.DispatchClick(H,TEXT("LeftButton"),false);
    TestTrue(TEXT("Disabled buttons suppress hover/click handlers unless requested"),F.Lua.ExecuteString(TEXT("assert(EnterCount==1 and ClickCount==0); InputButton:SetMotionScriptsWhileDisabled(true); assert(InputButton:GetMotionScriptsWhileDisabled())")));
    F.Frames.UpdateMouseHover(-100,-100); F.Frames.UpdateMouseHover((R.X+50)*S,(R.Y+20)*S);
    TestTrue(TEXT("Opted-in disabled tooltips receive hover, and re-enable releases pressed state"),F.Lua.ExecuteString(TEXT("assert(EnterCount==2); InputButton:Enable(); assert(InputButton:GetButtonState()=='NORMAL'); InputButton:SetHitRectInsets(20,0,0,0); local l,r,t,b=InputButton:GetHitRectInsets(); assert(l==20 and r==0 and t==0 and b==0)")));
    TestTrue(TEXT("Hit insets change actual native picking"),F.Frames.HitTestFrames((R.X+5)*S,(R.Y+20)*S)!=H && F.Frames.HitTestFrames((R.X+50)*S,(R.Y+20)*S)==H);
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUiStatefulControls,"WowUnreal.Hud.StatefulControls",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FUiStatefulControls::RunTest(const FString&)
{
    FHudFixture F;
    const char* Xml="<Ui><Button name='CaptionButton' text='Accept'><Size x='100' y='24'/><Anchors><Anchor point='CENTER'/></Anchors><ButtonText><FontString inherits='GameFontNormal'/></ButtonText></Button></Ui>";
    TArray<uint8> Bytes; Bytes.Append(reinterpret_cast<const uint8*>(Xml),FCStringAnsi::Strlen(Xml));
    const auto Parsed=FWowFrameXmlParser::ParseXml(Bytes,TEXT("ButtonCaption"));
    if(!TestEqual(TEXT("Caption fixture parses"),Parsed.Num(),1)) return false;
    const auto Caption=F.Frames.CreateFrame(Parsed[0].FrameDef);
    TestTrue(TEXT("XML text attributes render captions even with an inherited font definition"),F.Frames.GetNamedFontString(TEXT("CaptionButtonText")) && F.Frames.GetNamedFontString(TEXT("CaptionButtonText"))->GetText().ToString()==TEXT("Accept"));
    TestTrue(TEXT("Buttons support dynamic captions and disabled clicks"),F.Lua.ExecuteString(TEXT("CaptionButton:SetText('Changed'); CaptionClicks=0; CaptionButton:SetScript('OnClick',function() CaptionClicks=CaptionClicks+1 end); CaptionButton:Disable()")));
    F.Frames.DispatchClick(Caption,TEXT("LeftButton"),false);
    TestTrue(TEXT("A disabled button cannot execute its callback"),F.Lua.ExecuteString(TEXT("assert(CaptionClicks==0 and CaptionButton:GetText()=='Changed'); CaptionButton:Enable()")));
    F.Frames.DispatchClick(Caption,TEXT("LeftButton"),false);
    TestTrue(TEXT("An enabled button executes its callback"),F.Lua.ExecuteString(TEXT("assert(CaptionClicks==1)")));
    TestTrue(TEXT("Formatted text, parent-key regions and drag registrations load"),F.Lua.ExecuteString(TEXT(R"LUA(
        assert(math.abs(sin(90)-1)<0.00001 and math.abs(cos(180)+1)<0.00001 and math.abs(atan2(1,0)-90)<0.00001)
        assert(math.abs(math.sin(math.pi/2)-1)<0.00001)
        assert(format('%2$s / %1$d',42,'value')=='value / 42')
        assert(string.format('%2$s %1$04d %% %2$s',7,'x')=='x 0007 % x')
        SetGamma(-.25); assert(math.abs(tonumber(GetCVar('gamma'))-1.25)<.0001 and math.abs(GetGamma()+.25)<.0001)
        SetGamma(.25); assert(math.abs(tonumber(GetCVar('gamma'))-.75)<.0001 and math.abs(GetGamma()-.25)<.0001)
        SetGamma(0); assert(math.abs(tonumber(GetCVar('gamma'))-1)<.0001 and math.abs(GetGamma())<.0001)
        assert(GetBindingAction('W')=='MOVEFORWARD' and GetBindingKey('MOVEFORWARD')=='W')
        assert(tonumber(GetCVar('uiScale'))>0 and tonumber(GetCVarDefault('uiScale'))>0)
        assert(SetBinding('F8','TOGGLESPELLBOOK') and GetBindingAction('F8')=='TOGGLESPELLBOOK')
        assert(SetBinding('P') and GetBindingAction('P')=='')
        assert(not SetBinding('F9','UNSUPPORTED_COMMAND'))
        LoadBindings(0); assert(GetBindingAction('P')=='TOGGLESPELLBOOK' and GetBindingAction('F8')=='')
        Anonymous=CreateFrame('Frame'); Anonymous.saved='state'; Anonymous.received=false
        Anonymous:SetScript('OnEvent',function(self,event) assert(self==Anonymous and self.saved=='state'); self.received=true end)
        Anonymous:RegisterEvent('UI_FIXTURE')
        AnonymousChild=CreateFrame('Frame',nil,Anonymous); assert(AnonymousChild:GetParent()==Anonymous)
        assert(CombatLogGetCurrentEntry()==nil and CombatLogAdvanceEntry(-1)==nil)
        Control=CreateFrame('CHECKBUTTON','Control',UIParent)
        assert(Control:IsObjectType('frame') and Control:IsObjectType('Button') and Control:IsObjectType('CheckButton') and not Control:IsObjectType('EditBox'))
        FixtureFont=CreateFont('FixtureFont'); FixtureFont:SetFont('Fonts\\FRIZQT__.TTF',14); FixtureFont:SetTextColor(.2,.4,.6)
        CaptionButtonText:SetFontObject(FixtureFont); assert(CaptionButtonText:GetFontObject()==FixtureFont)
        local r,g,b=CaptionButtonText:GetTextColor(); assert(math.abs(r-.2)<.0001 and math.abs(g-.4)<.0001 and math.abs(b-.6)<.0001)
        Control:SetSize(24,24); Control:SetPoint('TOPLEFT',UIParent,'TOPLEFT',20,-20)
        Control:SetChecked(); assert(Control:GetChecked()==1)
        Control:SetChecked(nil); assert(Control:GetChecked()==nil)
        for _,value in ipairs({true,1,'1','ON','enabled'}) do
            Control:SetChecked(value); assert(Control:GetChecked()==1)
        end
        for _,value in ipairs({false,0,'0','False','no','OFF','disabled'}) do
            Control:SetChecked(value); assert(Control:GetChecked()==nil)
        end
        Control:RegisterForDrag('LeftButton')
        Dragged=0; Dropped=0
        Control:SetScript('OnDragStart',function(self,button) assert(button=='LeftButton'); Dragged=Dragged+1 end)
        Control:SetScript('OnReceiveDrag',function() Dropped=Dropped+1 end)
        Message=CreateFrame('ScrollingMessageFrame','Message',UIParent)
        Message:SetSize(200,64); Message:SetPoint('CENTER',UIParent,'CENTER',0,0)
        Message:AddMessage('first',1,0,0); Message:AddMessage('second',0,1,0); assert(Message:GetNumMessages()==2)
        Message:ScrollUp(); Message:ScrollToBottom()
    )LUA")));
    const auto H=F.Frames.FindFrame(TEXT("Control"));
    F.Events.FireEvent(TEXT("UI_FIXTURE"));
    TestTrue(TEXT("Unnamed event frames retain identity and custom state"),F.Lua.ExecuteString(TEXT("assert(Anonymous.received)")));
    F.Frames.DispatchClick(H,TEXT("LeftButton"),false);
    TestTrue(TEXT("A real check-button click changes its state"),F.Frames.GetChecked(H));
    TestTrue(TEXT("Only registered drag buttons start a drag"),!F.Frames.DispatchDragStart(H,TEXT("RightButton")) && F.Frames.DispatchDragStart(H,TEXT("LeftButton")));
    F.Frames.DispatchReceiveDrag(H); F.Frames.DispatchDragStop(H,TEXT("LeftButton"));
    TestTrue(TEXT("Drag callbacks retain typed arguments"),F.Lua.ExecuteString(TEXT("assert(Dragged==1 and Dropped==1)")));
    const auto* Messages=F.Frames.MessageFrames.Find(F.Frames.FindFrame(TEXT("Message")));
    TestTrue(TEXT("Chat history keeps message contents and per-message colors"),Messages && Messages->Lines.Num()==2 && Messages->Lines[1].Text==TEXT("second") && Messages->Lines[1].Color==FLinearColor(0,1,0));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FButtonStateRegions,"WowUnreal.Hud.ButtonStateRegions",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FButtonStateRegions::RunTest(const FString&)
{
    FHudFixture F;
    const FString Xml=TEXT("<Ui><Button name='MenuTest'><Size x='28' y='58'/><Anchors><Anchor point='CENTER'/></Anchors><Layers><Layer level='BACKGROUND'><Texture name='MenuBackground'/></Layer></Layers><NormalTexture name='$parentNormalTexture'><Size x='64' y='64'/><Anchors><Anchor point='CENTER'/></Anchors><TexCoords left='.1' right='.9' top='.2' bottom='.8'/></NormalTexture></Button></Ui>");
    const FTCHARToUTF8 Utf8(*Xml); TArray<uint8> Bytes; Bytes.Append(reinterpret_cast<const uint8*>(Utf8.Get()),Utf8.Length());
    const auto Parsed=FWowFrameXmlParser::ParseXml(Bytes,TEXT("ButtonStates"));
    if(!TestEqual(TEXT("Button state fixture parses"),Parsed.Num(),1)) return false;
    const auto* Region=Parsed[0].FrameDef.ButtonTextureRegions.Find(TEXT("Normal"));
    TestTrue(TEXT("Button textures retain their XML rectangle and UVs"),Region && Region->Width==64 && Region->Left==.1f && Region->Bottom==.8f);
    const int64 Handle=F.Frames.CreateFrame(Parsed[0].FrameDef);
    TestTrue(TEXT("State getters expose canonical editable texture regions"),F.Lua.ExecuteString(TEXT(R"LUA(
        assert(MenuTest:GetNormalTexture()==MenuTestNormalTexture and MenuTest:GetNormalTexture()==MenuTest:GetNormalTexture())
        MenuTest:GetNormalTexture():SetTexture(1,0,0,1)
        MenuTest:GetPushedTexture():SetTexture(0,1,0,1)
        MenuTest:GetDisabledTexture():SetTexture(0,0,1,1)
        MenuTest:GetHighlightTexture():SetTexture(1,1,1,.5)
        MenuTest:SetButtonState('NORMAL')
        MenuDisabled=0; MenuTest:SetScript('OnDisable',function() MenuDisabled=MenuDisabled+1 end)
    )LUA")));
    F.Frames.RefreshLayout();
    auto* Normal=F.Frames.GetNamedTexture(TEXT("MenuTestNormalTexture"));
    auto* Pushed=F.Frames.GetNamedTexture(TEXT("MenuTestPushedTexture"));
    auto* Disabled=F.Frames.GetNamedTexture(TEXT("MenuTestDisabledTexture"));
    TestTrue(TEXT("Normal state renders an opaque region with its explicit size"),Normal && Normal->GetRenderOpacity()==1 && Normal->GetVisibility()!=ESlateVisibility::Collapsed && Cast<UCanvasPanelSlot>(Normal->Slot)->GetSize().X>60);
    TestTrue(TEXT("Button icons draw above the empty-slot background"),Cast<UCanvasPanelSlot>(Normal->Slot)->GetZOrder()>Cast<UCanvasPanelSlot>(F.Frames.GetNamedTexture(TEXT("MenuBackground"))->Slot)->GetZOrder());
    TestTrue(TEXT("A button can use an artwork name label independently from its default caption"),F.Lua.ExecuteString(TEXT("MenuArtwork=MenuTest:CreateFontString('MenuArtwork','ARTWORK','GameFontNormal'); MenuArtwork:SetText('Member'); MenuArtwork:SetPoint('CENTER')")));
    const auto* Artwork=F.Frames.GetNamedFontString(TEXT("MenuArtwork"));
    TestTrue(TEXT("Opaque normal button art stays below artwork text"),Artwork && Cast<UCanvasPanelSlot>(Artwork->Slot)->GetZOrder()>Cast<UCanvasPanelSlot>(Normal->Slot)->GetZOrder());
    const auto Rect=F.Frames.GetLayoutRect(Handle);
    F.Frames.UpdateMouseHover((Rect.X+Rect.Z*.5f)*F.Frames.GetScreenScale(),(Rect.Y+Rect.W*.5f)*F.Frames.GetScreenScale());
    TestTrue(TEXT("Reanchoring a child during a mouse handler preserves mouse-over queries"),F.Lua.ExecuteString(TEXT("MenuTest:GetNormalTexture():SetPoint('CENTER',MenuTest,'CENTER',0,0); assert(MenuTest:IsMouseOver())")));
    F.Frames.DispatchMouseDown(Handle,TEXT("LeftButton"));
    TestTrue(TEXT("Custom mouse routing switches to the pushed texture"),F.Frames.GetButtonState(Handle)==TEXT("PUSHED") && Pushed && Pushed->GetVisibility()!=ESlateVisibility::Collapsed && Normal->GetVisibility()==ESlateVisibility::Collapsed);
    F.Frames.DispatchMouseUp(Handle,TEXT("LeftButton"));
    TestTrue(TEXT("Release restores the normal state"),F.Frames.GetButtonState(Handle)==TEXT("NORMAL") && Normal->GetVisibility()!=ESlateVisibility::Collapsed);
    TestTrue(TEXT("Locked pushed state survives release and disabled callbacks are idempotent"),F.Lua.ExecuteString(TEXT("MenuTest:SetButtonState('PUSHED',true); MenuTest:Disable(); MenuTest:Disable(); assert(MenuTest:IsEnabled()==0 and MenuDisabled==1)")));
    TestTrue(TEXT("Disabled texture replaces the normal texture"),Disabled && Disabled->GetVisibility()!=ESlateVisibility::Collapsed && Normal->GetVisibility()==ESlateVisibility::Collapsed);
    TestTrue(TEXT("Explicitly hidden button regions remain hidden on refresh"),F.Lua.ExecuteString(TEXT("MenuTest:Enable(); MenuTest:SetButtonState('NORMAL'); MenuTest:GetNormalTexture():Hide()")));
    F.Frames.RefreshButtonVisuals(Handle);
    TestTrue(TEXT("State refresh respects region visibility"),Normal->GetVisibility()==ESlateVisibility::Collapsed);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudIndependentAnchorAxes,"WowUnreal.Hud.IndependentAnchorAxes",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudIndependentAnchorAxes::RunTest(const FString&)
{
    FHudFixture F;
    TestTrue(TEXT("Three-edge anchors support a stock talent footer and texture"),F.Lua.ExecuteString(TEXT(R"LUA(
        local p=CreateFrame('Frame','AnchorPanel',UIParent)
        p:SetSize(400,500); p:SetPoint('TOPLEFT',UIParent,'TOPLEFT',20,-30)
        local b=CreateFrame('CheckButton','AnchorFooter',p)
        b:SetSize(300,26); b:SetPoint('LEFT',p,'LEFT',16,0); b:SetPoint('RIGHT',p,'RIGHT',-36,0); b:SetPoint('BOTTOM',p,'BOTTOM',0,81)
        local t=b:CreateTexture('AnchorFooterRegion','ARTWORK')
        t:SetTexture(1,1,1,1); t:SetSize(10,6); t:SetPoint('LEFT',b,'LEFT',4,0); t:SetPoint('RIGHT',b,'RIGHT',-4,0); t:SetPoint('BOTTOM',b,'BOTTOM',0,5)
        b:SetCheckedTexture(1,0,0,1); b:SetDisabledCheckedTexture(0,1,0,1)
        assert(b:GetCheckedTexture()==AnchorFooterCheckedTexture)
        b:GetCheckedTexture():SetSize(64,64); b:GetCheckedTexture():ClearAllPoints(); b:GetCheckedTexture():SetPoint('CENTER',b,'CENTER')
        b:SetChecked(true)
    )LUA")));
    F.Frames.RefreshLayout();
    const auto R=F.Frames.GetLayoutRect(F.Frames.FindFrame(TEXT("AnchorFooter")));
    TestTrue(TEXT("LEFT/RIGHT stretch width without overriding BOTTOM placement"),R.Equals(FVector4(36,423,348,26),.1));
    const auto T=F.Frames.GetRegionRect(TEXT("AnchorFooterRegion"));
    TestTrue(TEXT("Texture regions solve each anchored axis independently"),T.Equals(FVector4(40,438,340,6),.1));
    auto* Checked=F.Frames.GetNamedTexture(TEXT("AnchorFooterCheckedTexture"));
    auto* Disabled=F.Frames.GetNamedTexture(TEXT("AnchorFooterDisabledCheckedTexture"));
    TestTrue(TEXT("Checked texture is an editable visible state region"),Checked && Checked->GetVisibility()!=ESlateVisibility::Collapsed && F.Frames.GetRegionSize(TEXT("AnchorFooterCheckedTexture")).Equals(FVector2D(64,64),.1));
    TestTrue(TEXT("Disabled check marks replace the enabled mark"),F.Lua.ExecuteString(TEXT("AnchorFooter:Disable()")) && Checked->GetVisibility()==ESlateVisibility::Collapsed && Disabled && Disabled->GetVisibility()!=ESlateVisibility::Collapsed);
    TestTrue(TEXT("Unchecking hides both marks"),F.Lua.ExecuteString(TEXT("AnchorFooter:SetChecked(false)")) && Checked->GetVisibility()==ESlateVisibility::Collapsed && Disabled->GetVisibility()==ESlateVisibility::Collapsed);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudMacroSequence,"WowUnreal.Hud.MacroSequences",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudMacroSequence::RunTest(const FString&)
{
    FString Path; if(!FParse::Value(FCommandLine::Get(),TEXT("wowdata="),Path)) return false; FMpqManager Mpq; if(!Mpq.Initialize(Path)) return false;
    auto& Dbc=FDbcStore::Get(); if(!Dbc.IsLoaded()) Dbc.LoadAll(Mpq); if(!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);
    FHudFixture F; TStrongObjectPtr<UWowConnectionManager> C(NewObject<UWowConnectionManager>()); auto& H=C->PacketHandler; F.Context.ConnectionManager=C.Get(); F.Context.EntityManager=&H.EntityManager;
    H.EntityManager.LocalPlayerGuid=1; H.EntityManager.PromoteToTyped(1,WowTypeMask::PLAYER|WowTypeMask::UNIT); H.KnownSpells.Add(78); H.KnownSpells.Add(6673);
    TestTrue(TEXT("Prepare original FrameXML helpers and event listener"),F.Lua.ExecuteString(TEXT(R"LUA(
        strlower=string.lower; strtrim=function(s) return s:match('^%s*(.-)%s*$') end; strfind=string.find; strmatch=string.match; gsub=string.gsub; random=math.random
        MacroChanges=CreateFrame('Frame'); for _,event in ipairs({'ACTIONBAR_UPDATE_STATE','ACTIONBAR_SLOT_CHANGED','ACTIONBAR_UPDATE_COOLDOWN','UNIT_SPELLCAST_CHANNEL_START','UNIT_SPELLCAST_SENT','UNIT_SPELLCAST_SUCCEEDED','UNIT_SPELLCAST_FAILED'}) do MacroChanges:RegisterEvent(event) end
        MacroChanges:SetScript('OnEvent',function(self,event,...) if event=='UNIT_SPELLCAST_CHANNEL_START' then ChannelEvent={...} end end)
        Requests={}; QAShift=false; IsShiftKeyDown=function() return QAShift end
        CastSpellByName=function(name,target) local spell=_IdleWowResolveMacroSpell(name); if spell then table.insert(Requests,{spell,target}) end end
    )LUA")));
    TArray<uint8> Bytes; if(!TestTrue(TEXT("Read actual 12340 ChatFrame source from MPQ"),Mpq.ReadFile(TEXT("Interface\\FrameXML\\ChatFrame.lua"),Bytes))) return false;
    Bytes.Add(0); const FString Source=UTF8_TO_TCHAR(reinterpret_cast<const char*>(Bytes.GetData()));
    const int32 Begin=Source.Find(TEXT("local CastSequenceManager;")),End=Source.Find(TEXT("-- Slash commands that are protected"));
    const int32 ItemBegin=Source.Find(TEXT("function SecureCmdItemParse(item)")),ItemEnd=Source.Find(TEXT("SecureCmdList[\"STARTATTACK\"]"));
    if(!TestTrue(TEXT("Original sequence/random and item parser sections exist"),Begin>=0 && End>Begin && ItemBegin>=0 && ItemEnd>ItemBegin)) return false;
    const FString Stock=Source.Mid(Begin,End-Begin)+TEXT("\n")+Source.Mid(ItemBegin,ItemEnd-ItemBegin)+TEXT("\n_QAExecuteSequence=ExecuteCastSequence; _QAExecuteRandom=ExecuteCastRandom; _QASequenceTick=function(seconds) CastSequenceManager_OnUpdate(CastSequenceManager,seconds) end");
    if(!TestTrue(TEXT("Load original sequence/random implementation without replacing its logic"),F.Lua.ExecuteString(Stock))) return false;
    const auto Request=[&](uint32 Spell,uint8 Counter){H.LocalCastRequests.Add(Counter,Spell); FWowMacros::CastSent(F.Lua.GetState(),Spell,Counter);};
    TestTrue(TEXT("First stock sequence request"),F.Lua.ExecuteString(TEXT("_QAExecuteSequence('Heroic Strike,Battle Shout','player'); assert(#Requests==1 and Requests[1][1]==78)")));
    Request(78,10);
    TestTrue(TEXT("Stock pending entry prevents repeat dispatch"),F.Lua.ExecuteString(TEXT("_QAExecuteSequence('Heroic Strike,Battle Shout','player'); assert(#Requests==1 and QueryCastSequence('Heroic Strike,Battle Shout')==1)")));
    FWowMacros::CastResult(F.Lua.GetState(),78,9,true); FWowMacros::CastResult(F.Lua.GetState(),6673,10,true);
    TestTrue(TEXT("Unrelated results carry no local spell name and cannot advance"),F.Lua.ExecuteString(TEXT("assert(QueryCastSequence('Heroic Strike,Battle Shout')==1)")));
    FWowMacros::CastResult(F.Lua.GetState(),78,10,false);
    TestTrue(TEXT("Rejected step remains retryable"),F.Lua.ExecuteString(TEXT("_QAExecuteSequence('Heroic Strike,Battle Shout','player'); assert(#Requests==2 and QueryCastSequence('Heroic Strike,Battle Shout')==1)")));
    Request(78,11); FWowMacros::CastResult(F.Lua.GetState(),78,11,true);
    TestTrue(TEXT("Stock tuple is index,item,spell and macro icon follows it"),F.Lua.ExecuteString(TEXT("local i,item,spell=QueryCastSequence('Heroic Strike,Battle Shout'); assert(i==2 and item==nil and spell=='battle shout'); local macro=CreateMacro('Sequence',1,'/castsequence Heroic Strike,Battle Shout',false); assert(select(3,GetMacroSpell(macro))==6673); _QAExecuteSequence('Heroic Strike,Battle Shout','player')")));
    Request(6673,12); FWowMacros::CastResult(F.Lua.GetState(),6673,12,true);
    TestTrue(TEXT("Stock sequence cycles and null stays on its step"),F.Lua.ExecuteString(TEXT("assert(QueryCastSequence('Heroic Strike,Battle Shout')==1); _QAExecuteSequence('Heroic Strike,null','player')")));
    Request(78,13); FWowMacros::CastResult(F.Lua.GetState(),78,13,true);
    TestTrue(TEXT("Null does not dispatch a cast"),F.Lua.ExecuteString(TEXT("local count=#Requests; assert(QueryCastSequence('Heroic Strike,null')==2); _QAExecuteSequence('Heroic Strike,null','player'); assert(#Requests==count); _QAExecuteSequence('reset=target Heroic Strike,Battle Shout','player')")));
    Request(78,14); FWowMacros::CastResult(F.Lua.GetState(),78,14,true); F.Events.FireEvent(TEXT("PLAYER_TARGET_CHANGED"));
    TestTrue(TEXT("Original target reset event"),F.Lua.ExecuteString(TEXT("assert(QueryCastSequence('reset=target Heroic Strike,Battle Shout')==1); _QAExecuteSequence('reset=3 Heroic Strike,Battle Shout','player')")));
    Request(78,15); FWowMacros::CastResult(F.Lua.GetState(),78,15,true);
    TestTrue(TEXT("Original timeout update"),F.Lua.ExecuteString(TEXT("assert(QueryCastSequence('reset=3 Heroic Strike,Battle Shout')==2); _QASequenceTick(4); assert(QueryCastSequence('reset=3 Heroic Strike,Battle Shout')==1); _QAExecuteSequence('reset=combat Heroic Strike,Battle Shout','player')")));
    Request(78,16); FWowMacros::CastResult(F.Lua.GetState(),78,16,true); F.Events.FireEvent(TEXT("PLAYER_REGEN_ENABLED"));
    TestTrue(TEXT("Original combat reset and modifier reset"),F.Lua.ExecuteString(TEXT("assert(QueryCastSequence('reset=combat Heroic Strike,Battle Shout')==1); _QAExecuteSequence('reset=shift Heroic Strike,Battle Shout','player')")));
    Request(78,17); FWowMacros::CastResult(F.Lua.GetState(),78,17,true);
    TestTrue(TEXT("Modifier queries restart the stock entry"),F.Lua.ExecuteString(TEXT("assert(QueryCastSequence('reset=shift Heroic Strike,Battle Shout')==2); QAShift=true; assert(QueryCastSequence('reset=shift Heroic Strike,Battle Shout')==1); QAShift=false; FirstRandom=_QAExecuteRandom('Heroic Strike,Battle Shout'); assert(_QAExecuteRandom('Heroic Strike,Battle Shout')==FirstRandom)")));
    TestTrue(TEXT("Random choice remains stable until an acknowledged success"),F.Lua.ExecuteString(TEXT("local picked=_QAExecuteRandom('Heroic Strike'); assert(picked=='Heroic Strike' and _QAExecuteRandom('Heroic Strike')==picked)")));
    Request(78,18); FWowMacros::CastResult(F.Lua.GetState(),78,18,false);
    TestTrue(TEXT("Failure retains the original random choice"),F.Lua.ExecuteString(TEXT("assert(_QAExecuteRandom('Heroic Strike')=='Heroic Strike')")));
    Request(78,19); FWowMacros::CastResult(F.Lua.GetState(),78,19,true);
    F.Frames.CurrentMouseButton=TEXT("RightButton"); H.Casts.Add(1,{740,20,FPlatformTime::Seconds(),FPlatformTime::Seconds()+5,true}); WowLuaApi::NotifyCastState(F.Lua.GetState(),1,740,3);
    TestTrue(TEXT("Additional conditions and typed channel events"),F.Lua.ExecuteString(TEXT(R"LUA(
        assert(ChannelEvent and ChannelEvent[1]=='player' and ChannelEvent[2]==GetSpellInfo(740) and ChannelEvent[5]==740 and type(ChannelEvent[5])=='number')
        assert(SecureCmdOptionParse('[button:2] Right; Left')=='Right' and SecureCmdOptionParse('[bar:1,spec:1] Active; Other')=='Active')
        assert(SecureCmdOptionParse('[noflyable,noequipped:Shields,nocursor] Clear')=='Clear')
        assert(SecureCmdOptionParse('[channeling:'..GetSpellInfo(740)..'] Channel')=='Channel' and SecureCmdOptionParse('[vehicleui] Vehicle; Normal')=='Normal')
        assert(select('#',UnitChannelInfo('player'))==8 and UnitCastingInfo('player')==nil)
    )LUA")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudActionButtonHighlight,"WowUnreal.Hud.ActionButtonHighlight",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudActionButtonHighlight::RunTest(const FString&)
{
    FString Path;
    if(!FParse::Value(FCommandLine::Get(),TEXT("wowdata="),Path)) return false;
    FMpqManager Mpq;
    if(!Mpq.Initialize(Path)) return false;
    auto& Dbc=FDbcStore::Get();
    if(!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
    if(!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);
    FHudFixture F;
    TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& Handler=Connection->PacketHandler;
    F.Context.ConnectionManager=Connection.Get();
    F.Context.EntityManager=&Handler.EntityManager;
    Handler.EntityManager.LocalPlayerGuid=1;
    Handler.ActionButtons={133,6603,75,0x80000000u|75};

    TArray<uint8> Bytes;
    if(!Mpq.ReadFile(TEXT("Interface\\FrameXML\\ActionButton.lua"),Bytes)) return false;
    Bytes.Add(0);
    if(!TestTrue(TEXT("Load the original action button handlers"),F.Lua.ExecuteString(UTF8_TO_TCHAR(reinterpret_cast<const char*>(Bytes.GetData()))))) return false;
    const FString Xml=TEXT("<Ui><CheckButton name='ActionProbe'><Scripts><PreClick>sequence=button..tostring(down)</PreClick><OnClick>sequence=sequence..':click'</OnClick><PostClick>sequence=sequence..':'..button..tostring(down); ActionButton_UpdateState(self,button,down)</PostClick></Scripts></CheckButton></Ui>");
    FTCHARToUTF8 Utf8(*Xml);
    Bytes.Reset(); Bytes.Append(reinterpret_cast<const uint8*>(Utf8.Get()),Utf8.Length());
    const auto Parsed=FWowFrameXmlParser::ParseXml(Bytes,TEXT("ActionProbe"));
    if(Parsed.Num()!=1) return false;
    F.Frames.CreateFrame(Parsed[0].FrameDef);
    const auto Check=[&](const TCHAR* Label,const TCHAR* Code){return TestTrue(Label,F.Lua.ExecuteString(Code));};
    Check(TEXT("Ordinary spell stays unchecked at login and after a physical click"),TEXT("ActionProbe.action=1; ActionButton_UpdateState(ActionProbe); assert(not ActionProbe:GetChecked() and not IsAutoRepeatAction(1)); ActionProbe:Click(); assert(sequence=='LeftButtonfalse:click:LeftButtonfalse' and not ActionProbe:GetChecked())"));

    TArray<uint8> Attack;
    const uint64 Player=1,Victim=2;
    Attack.Append(reinterpret_cast<const uint8*>(&Player),8);
    Attack.Append(reinterpret_cast<const uint8*>(&Victim),8);
    Handler.HandlePacket(WowOpcode::SMSG_ATTACKSTART,Attack);
    Check(TEXT("Only the assigned melee action is current"),TEXT("assert(IsCurrentAction(2) and not IsCurrentAction(1) and not IsAutoRepeatAction(2)); ActionProbe.action=2; ActionButton_UpdateState(ActionProbe); assert(ActionProbe:GetChecked())"));
    Handler.HandlePacket(WowOpcode::SMSG_ATTACKSTOP,{1,1,1,2,0,0,0,0});
    Check(TEXT("Melee stop clears the checked texture"),TEXT("ActionButton_UpdateState(ActionProbe); assert(not ActionProbe:GetChecked())"));
    // Local Auto Shot launch, no hits/misses, no explicit target.
    TArray<uint8> Shot={1,1,1,1,0,75,0,0,0};
    Shot.AddZeroed(14);
    Handler.HandlePacket(WowOpcode::SMSG_SPELL_GO,Shot);
    Check(TEXT("Only the active ranged spell is repeating, even with an equal item ID"),TEXT("assert(IsAutoRepeatSpell(75) and IsAutoRepeatAction(3) and not IsAutoRepeatAction(4) and not IsAutoRepeatAction(1))"));
    Handler.HandlePacket(WowOpcode::SMSG_CANCEL_AUTO_REPEAT,{1,2});
    Check(TEXT("Another actor's cancel does not clear the local spell"),TEXT("assert(IsAutoRepeatAction(3))"));
    Handler.HandlePacket(WowOpcode::SMSG_CANCEL_AUTO_REPEAT,{1,1});
    Check(TEXT("Local server cancellation clears the ranged border"),TEXT("assert(not IsAutoRepeatAction(3) and not IsAutoRepeatSpell(75))"));

    const auto* Heroic=Dbc.Spells().GetById(78);
    if(!TestTrue(TEXT("Original Heroic Strike is an on-next-swing ability"),Heroic && Heroic->IsNextMeleeSwing())) return false;
    Handler.ActionButtons.Add(78);Handler.ActionButtons.Add(0x80000000u|78);
    Handler.KnownSpells.Add(78);
    int32 ActionEvents=0,Successes=0,CastStarts=0;
    Handler.OnActionStateChanged.BindLambda([&](){++ActionEvents;F.Events.FireEvent(TEXT("ACTIONBAR_UPDATE_STATE"));});
    Handler.OnCastResult.BindLambda([&](uint64,uint32,uint8,bool Success,uint8){Successes+=Success;});
    Handler.OnCastState.BindLambda([&](uint64,uint32,uint8 Kind,uint8){CastStarts+=Kind==0;});
    Check(TEXT("Queued ability listens to the stock action-state update"),TEXT("ActionProbe.action=5; ActionProbe:SetScript('OnEvent',function(self,event) ActionButton_UpdateState(self) end); ActionProbe:RegisterEvent('ACTIONBAR_UPDATE_STATE'); ActionButton_UpdateState(ActionProbe); assert(not ActionProbe:GetChecked() and not IsCurrentSpell(78))"));
    const auto SpellPacket=[](bool Go,uint8 Counter,uint8 Caster=1,uint32 Spell=78)
    {
        TArray<uint8> P={1,Caster,1,Caster,Counter};
        const auto Word=[&](uint32 Value){P.Append(reinterpret_cast<const uint8*>(&Value),4);};
        Word(Spell);Word(0);Word(0);if(Go){P.Add(0);P.Add(0);}Word(0);return P;
    };
    const auto Reject=[&](uint8 Counter,uint8 Reason)
    {
        TArray<uint8> P={Counter,78,0,0,0,Reason};Handler.HandlePacket(0x130,P); // SMSG_CAST_FAILED
    };
    Reject(31,85);
    Check(TEXT("Insufficient rage rejection never queues or checks the ability"),TEXT("assert(not IsCurrentAction(5) and not ActionProbe:GetChecked())"));
    TestEqual(TEXT("Rejected requests do not announce a queued action"),ActionEvents,0);
    auto Start=SpellPacket(false,32);auto Short=Start;Short.Pop();
    Handler.HandlePacket(WowOpcode::SMSG_SPELL_START,Short);
    TestEqual(TEXT("Truncated acceptance cannot create a queued action"),Handler.LocalQueuedMeleeSpell,0u);
    Handler.HandlePacket(WowOpcode::SMSG_SPELL_START,Start);
    Check(TEXT("Server-accepted zero-time Heroic Strike checks only its spell slot"),TEXT("assert(IsCurrentAction(5) and IsCurrentSpell(78) and IsCurrentSpell(GetSpellInfo(78)) and not IsCurrentAction(6) and not IsAutoRepeatAction(5) and ActionProbe:GetChecked() and UnitCastingInfo('player')==nil)"));
    TestTrue(TEXT("Acceptance queues the exact cast identity without cast bar or fabricated success"),
        Handler.LocalQueuedMeleeSpell==78 && Handler.LocalQueuedMeleeCounter==32 && !Handler.Casts.Contains(1) && Successes==0 && CastStarts==0 && ActionEvents==1);
    Handler.HandlePacket(WowOpcode::SMSG_SPELL_START,Start);
    TestEqual(TEXT("Duplicate acceptance does not republish unchanged action state"),ActionEvents,1);
    Handler.HandlePacket(WowOpcode::SMSG_SPELL_START,SpellPacket(false,33));
    Reject(32,85);
    Handler.HandlePacket(WowOpcode::SMSG_SPELL_GO,SpellPacket(true,32));
    Check(TEXT("Late failure and completion of the previous counter preserve the new queue"),TEXT("assert(ActionProbe:GetChecked() and IsCurrentSpell(78))"));
    TestEqual(TEXT("New queue retains its accepted counter"),Handler.LocalQueuedMeleeCounter,uint8(33));
    Handler.HandlePacket(WowOpcode::SMSG_SPELL_GO,SpellPacket(true,33,2));
    TestEqual(TEXT("Another caster cannot release the local queue"),Handler.LocalQueuedMeleeCounter,uint8(33));
    Handler.HandlePacket(WowOpcode::SMSG_SPELL_GO,SpellPacket(true,33));
    Check(TEXT("The actual matching swing clears the stock checked texture"),TEXT("assert(not ActionProbe:GetChecked() and not IsCurrentAction(5) and not IsCurrentSpell(78))"));
    Handler.HandlePacket(WowOpcode::SMSG_SPELL_START,SpellPacket(false,34));Reject(34,27);
    Check(TEXT("Matching cancellation clears the queue"),TEXT("assert(not ActionProbe:GetChecked() and not IsCurrentSpell(78))"));
    Handler.HandlePacket(WowOpcode::SMSG_SPELL_START,SpellPacket(false,35));
    Handler.HandlePacket(WowOpcode::SMSG_ATTACKSTOP,{1,2,1,1,0,0,0,0});
    TestEqual(TEXT("Another attacker's stop leaves the queue intact"),Handler.LocalQueuedMeleeSpell,78u);
    Handler.HandlePacket(WowOpcode::SMSG_ATTACKSTOP,{1,1,1,2,0,0,0,0});
    Check(TEXT("Stopping local melee cancels its queued strike"),TEXT("assert(not ActionProbe:GetChecked())"));
    Handler.HandlePacket(WowOpcode::SMSG_SPELL_START,SpellPacket(false,36));
    auto& Local=Handler.EntityManager.PromoteToTyped(1,WowTypeMask::OBJECT|WowTypeMask::UNIT|WowTypeMask::PLAYER);
    Local.SetField(UnitField::HEALTH,50);Local.SetField(UnitField::MAXHEALTH,50);
    TArray<uint8> Death={1,0,0,0,0,1,1,1};const uint32 HealthMask=1u<<UnitField::HEALTH;
    Death.Append(reinterpret_cast<const uint8*>(&HealthMask),4);Death.AddZeroed(4);
    Handler.HandlePacket(WowOpcode::SMSG_UPDATE_OBJECT,Death);
    TestEqual(TEXT("Death clears the local next-swing ability"),Handler.LocalQueuedMeleeSpell,0u);
    Handler.HandlePacket(WowOpcode::SMSG_SPELL_START,SpellPacket(false,37));
    Connection->Disconnect();
    TestTrue(TEXT("A new session cannot inherit the old queued identity"),Handler.LocalQueuedMeleeSpell==0 && Handler.LocalQueuedMeleeCounter==0);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudCastingFeedback,"WowUnreal.Hud.CastingFeedback",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudCastingFeedback::RunTest(const FString&)
{
    FString Path; if(!FParse::Value(FCommandLine::Get(),TEXT("wowdata="),Path)) return false;
    FMpqManager Mpq; if(!Mpq.Initialize(Path)) return false;
    auto& Dbc=FDbcStore::Get(); if(!Dbc.IsLoaded()) Dbc.LoadAll(Mpq); if(!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);
    FHudFixture F; TStrongObjectPtr<UWowConnectionManager> C(NewObject<UWowConnectionManager>()); auto& H=C->PacketHandler;
    F.Context.ConnectionManager=C.Get(); F.Context.EntityManager=&H.EntityManager;
    H.EntityManager.LocalPlayerGuid=1; H.EntityManager.PromoteToTyped(1,WowTypeMask::PLAYER|WowTypeMask::UNIT);
    H.OnCastResult.BindLambda([&](uint64 Caster,uint32 Spell,uint8 Counter,bool Success,uint8 Reason){if(Caster==1) FWowMacros::CastResult(F.Lua.GetState(),Spell,Counter,Success,Reason);});
    H.OnCastState.BindLambda([&](uint64 Caster,uint32 Spell,uint8 Kind,uint8 Counter){if(Caster!=1 || (Kind!=1 && Kind!=2 && Kind!=7)) WowLuaApi::NotifyCastState(F.Lua.GetState(),Caster,Spell,Kind,true,Counter);});
    H.OnCombatLog.BindLambda([&](const FWowCombatEntry& E){FWowCombatLogUi::Dispatch(F.Lua.GetState(),E);});
    const auto Check=[&](const TCHAR* Name,const TCHAR* Code){return TestTrue(Name,F.Lua.ExecuteString(Code));};
    FWowFrameDef Bar; Bar.Name=TEXT("CastProbe"); Bar.Parent=TEXT("UIParent"); Bar.Type=EWowFrameType::StatusBar; Bar.Width=200; Bar.Height=20; FWowLayer Layer; FWowFontStringElement Label; Label.Name=TEXT("CastProbeText"); Layer.FontStrings.Add(Label); Bar.Layers.Add(Layer); F.Frames.CreateFrame(Bar);
    TArray<uint8> Bytes; if(!Mpq.ReadFile(TEXT("Interface\\FrameXML\\CastingBarFrame.lua"),Bytes)) return false;
    Bytes.Add(0); if(!TestTrue(TEXT("Load original Wrath casting-bar handlers"),F.Lua.ExecuteString(UTF8_TO_TCHAR(reinterpret_cast<const char*>(Bytes.GetData()))))) return false;
    if(!Check(TEXT("Create a real status bar and typed observers"),TEXT(R"LUA(
        INTERRUPTED='Interrupted'; FAILED='Failed'; SPELL_FAILED_INTERRUPTED='Interrupted'; SPELL_FAILED_MOVING='Moving'
        CastingBarFrame_OnLoad(CastProbe,'player',true,false); CastProbe:SetScript('OnEvent',CastingBarFrame_OnEvent)
        CastRows={}; CastErrors=0; CastWatch=CreateFrame('Frame')
        CastActionWatch=CreateFrame('Frame'); CastActionWatch:RegisterEvent('ACTIONBAR_SLOT_CHANGED'); CastActionWatch:RegisterEvent('ACTIONBAR_UPDATE_STATE')
        for _,e in ipairs({'UNIT_SPELLCAST_START','UNIT_SPELLCAST_SUCCEEDED','UNIT_SPELLCAST_FAILED','UNIT_SPELLCAST_INTERRUPTED','UNIT_SPELLCAST_STOP','UI_ERROR_MESSAGE'}) do CastWatch:RegisterEvent(e) end
        CastWatch:SetScript('OnEvent',function(self,e,...) if e=='UI_ERROR_MESSAGE' then CastErrors=CastErrors+1 else table.insert(CastRows,{e,...}) end end)
    )LUA"))) return false;
    TArray<uint8> P;
    const auto U32=[&](uint32 V){P.Append(reinterpret_cast<const uint8*>(&V),4);};
    const auto Guid=[&](uint64 V){uint8 Mask=0; TArray<uint8> Values; for(int32 I=0;I<8;++I) if(uint8 B=V>>(8*I)) {Mask|=1<<I; Values.Add(B);} P.Add(Mask); P.Append(Values);};
    const auto Start=[&](uint8 Counter){P.Reset(); Guid(1); Guid(1); P.Add(Counter); U32(133); U32(0); U32(2000); U32(0); H.LocalCastRequests.Add(Counter,133); H.HandlePacket(WowOpcode::SMSG_SPELL_START,P);};
    const auto Fail=[&](uint8 Counter,uint8 Reason,bool Private){P.Reset(); if(!Private) Guid(1); P.Add(Counter); U32(133); P.Add(Reason); H.HandlePacket(Private?0x130:WowOpcode::SMSG_SPELL_FAILURE,P);};
    Start(10);
    Check(TEXT("Start event and UnitCastingInfo share nonzero cast identity"),TEXT("assert(#CastRows==1 and CastRows[1][1]=='UNIT_SPELLCAST_START' and CastRows[1][5]==10 and select(8,UnitCastingInfo('player'))==10 and CastProbe.castID==10 and CastProbe.casting)"));
    Fail(10,40,true); Fail(10,40,false);
    Check(TEXT("Complementary failure packets produce one interruption and one error"),TEXT("assert(#CastRows==2 and CastRows[2][1]=='UNIT_SPELLCAST_INTERRUPTED' and CastRows[2][5]==10 and CastErrors==1 and UnitCastingInfo('player')==nil); local r,g,b=CastProbe:GetStatusBarColor(); assert(r==1 and g==0 and b==0 and CastProbeText:GetText()==INTERRUPTED and not CastProbe.casting and CastProbe.fadeOut and CastProbe.holdTime>GetTime())"));
    TestEqual(TEXT("Cancellation has exactly one combat-log failure"),H.CombatHistory.Num(),2); // Start plus failure.
    Start(11); Fail(11,40,false); Fail(11,40,true);
    Check(TEXT("Reverse arrival order still completes exactly one cast"),TEXT("assert(#CastRows==4 and CastRows[4][1]=='UNIT_SPELLCAST_INTERRUPTED' and CastRows[4][5]==11 and CastErrors==2)"));
    Start(12); Fail(12,51,true); Fail(12,0,false);
    Check(TEXT("Private rejection wins over the broadcast's generic zero reason"),TEXT("assert(#CastRows==6 and CastRows[6][1]=='UNIT_SPELLCAST_FAILED' and CastRows[6][5]==12 and CastErrors==3 and CastProbeText:GetText()==FAILED)"));
    Start(13); Fail(12,40,false);
    TestTrue(TEXT("A late failure cannot clear a newer cast of the same spell"),H.Casts.Contains(1) && H.Casts[1].Counter==13);
    Check(TEXT("Stock bar ignores failure for an older cast ID"),TEXT("assert(CastProbe.casting and CastProbe.castID==13 and CastProbeText:GetText()==GetSpellInfo(133))"));
    // A successful cast emits SUCCEEDED for macros and STOP for the stock flash/fade.
    P.Reset(); Guid(1); Guid(1); P.Add(13); U32(133); U32(0); U32(0); P.Add(0); P.Add(0); U32(0); H.HandlePacket(WowOpcode::SMSG_SPELL_GO,P);
    Check(TEXT("Server completion stops the matching stock bar and preserves typed identity"),TEXT("assert(CastRows[#CastRows-1][1]=='UNIT_SPELLCAST_SUCCEEDED' and CastRows[#CastRows][1]=='UNIT_SPELLCAST_STOP' and CastRows[#CastRows][5]==13 and not CastProbe.casting and CastProbe.flash and CastProbe.fadeOut); local r,g,b=CastProbe:GetStatusBarColor(); assert(r==0 and g==1 and b==0)"));
    Start(255); Fail(255,40,true); Fail(255,40,false); Start(0); Fail(0,40,true); Fail(0,40,false);
    Check(TEXT("A wrapped counter zero remains a valid new cancellation"),TEXT("assert(CastRows[#CastRows][1]=='UNIT_SPELLCAST_INTERRUPTED' and CastRows[#CastRows][5]==0 and CastProbeText:GetText()==INTERRUPTED and UnitCastingInfo('player')==nil)"));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudPortraitArt,"WowUnreal.Hud.PortraitArt",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudPortraitArt::RunTest(const FString&)
{
    FString Path;
    if(!FParse::Value(FCommandLine::Get(),TEXT("wowdata="),Path)) return false;
    FMpqManager Mpq;
    if(!Mpq.Initialize(Path)) return false;
    auto& Dbc=FDbcStore::Get();
    if(!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
    FWowAssetCache Cache;
    FHudFixture F;
    F.Frames.SetMpqManager(&Mpq);
    F.Frames.SetAssetCache(&Cache);
    TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    F.Context.ConnectionManager=Connection.Get();
    int32 ModelLookups=0;
    F.Context.ResolveActor=[&ModelLookups](uint64) -> AActor* { ++ModelLookups; return nullptr; };
    auto* World=UWorld::CreateWorld(EWorldType::Game,false);
    FWowUiModelRenderer Renderer(F.Frames,F.Context);
    TStrongObjectPtr<UImage> Image(NewObject<UImage>());
    auto CheckIcon=[&](uint32 Display,const TCHAR* Icon)
    {
        auto& Unit=Connection->PacketHandler.EntityManager.PromoteToTyped(Display,WowTypeMask::UNIT);
        Unit.SetField(UnitField::DISPLAYID,Display);
        Renderer.Portrait(TEXT("IconPortrait"),Image.Get(),Display);
        Renderer.Tick(World);
        auto* Mat=Cast<UMaterialInstanceDynamic>(Image->GetBrush().GetResourceObject());
        UTexture* Bound=nullptr;
        if(Mat) Mat->GetTextureParameterValue(FMaterialParameterInfo(TEXT("Image")),Bound);
        auto* Expected=F.Frames.LoadUITexture(FString(TEXT("Interface\\Icons\\"))+Icon);
        TestTrue(FString::Printf(TEXT("Display %u uses its original circular icon %s"),Display,Icon),Expected && Bound==Expected);
    };
    CheckIcon(16213,TEXT("Spell_Nature_Web"));
    CheckIcon(18996,TEXT("Spell_Shadow_GatherShadows"));
    CheckIcon(16213,TEXT("Spell_Nature_Web"));
    TestEqual(TEXT("An explicit portrait icon takes precedence over the 3D model"),ModelLookups,0);
    World->DestroyWorld(false);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudPetModelRefresh, "WowUnreal.Hud.PetModelRefresh",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FHudPetModelRefresh::RunTest(const FString&)
{
    FString DataPath;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open local build-12340 client archives"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath) && Mpq.Initialize(DataPath))) return false;
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);

    FWowAssetCache Cache;
    FHudFixture F;
    TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& Entities = Connection->PacketHandler.EntityManager;
    F.Context.ConnectionManager = Connection.Get();
    F.Context.EntityManager = &Entities;
    F.Context.ResolveActor = [](uint64) -> AActor* { return nullptr; };

    UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Create an isolated world for the preview actors"), World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    ON_SCOPE_EXIT
    {
        World->DestroyWorld(false);
        GEngine->DestroyWorldContext(World);
    };
    FWowUiModelRenderer Renderer(F.Frames, F.Context);
    Renderer.SetAssets(&Mpq, &Cache);

    FWowFrameDef Frame;
    Frame.Name = TEXT("PetModelRefreshProbe");
    Frame.Parent = TEXT("UIParent");
    Frame.Type = EWowFrameType::PlayerModel;
    // An unanchored canvas is collapsed. Pin both edges to the same point so
    // Tick updates the actor but does not schedule a scene capture.
    Frame.Anchors.Add({EWowAnchorPoint::TOPLEFT, TEXT("UIParent"), EWowAnchorPoint::TOPLEFT, 0, 0});
    Frame.Anchors.Add({EWowAnchorPoint::BOTTOMRIGHT, TEXT("UIParent"), EWowAnchorPoint::TOPLEFT, 0, 0});
    const int64 Handle = F.Frames.CreateFrame(Frame);
    if (!TestTrue(TEXT("The model frame exists and has no capture rectangle"),
        F.Frames.IsFrameDrawn(Handle) && F.Frames.GetLayoutRect(Handle).Z == 0)) return false;

    const auto Refresh = [&](uint64 Guid) -> USkeletalMeshComponent*
    {
        Renderer.Model(Handle, Guid);
        Renderer.Tick(World);
        for (TActorIterator<AActor> Actor(World); Actor; ++Actor)
        {
            if (Actor->IsActorBeingDestroyed()) continue;
            if (auto* Mesh = Actor->FindComponentByClass<USkeletalMeshComponent>()) return Mesh;
        }
        return nullptr;
    };
    constexpr uint64 FirstGuid = 101, SecondGuid = 102;
    constexpr uint32 ImpDisplay = 4449, BoarDisplay = 503;
    auto& First = Entities.PromoteToTyped(FirstGuid, WowTypeMask::OBJECT | WowTypeMask::UNIT);
    First.SetField(UnitField::NATIVEDISPLAYID, ImpDisplay);
    auto* Imp = Refresh(FirstGuid);
    if (!TestNotNull(TEXT("A zero current display falls back to the imp's native display"), Imp)) return false;
    const auto* ImpAsset = Imp->GetSkeletalMeshAsset();
    TestTrue(TEXT("Refreshing the same pet keeps the existing animation instance"), Refresh(FirstGuid) == Imp);

    First.SetField(UnitField::DISPLAYID, BoarDisplay);
    auto* Boar = Refresh(FirstGuid);
    if (!TestNotNull(TEXT("A new current display updates the same unit's preview"), Boar)) return false;
    TestTrue(TEXT("The new display takes precedence over the native one"),
        Boar != Imp && Boar->GetSkeletalMeshAsset() != ImpAsset);

    auto& Second = Entities.PromoteToTyped(SecondGuid, WowTypeMask::OBJECT | WowTypeMask::UNIT);
    Second.SetField(UnitField::DISPLAYID, BoarDisplay);
    auto* Replacement = Refresh(SecondGuid);
    TestTrue(TEXT("Changing the pet GUID replaces the actor even for the same display"),
        Replacement && Replacement != Boar);
    TestNull(TEXT("Clearing the unit releases the preview"), Refresh(0));
    auto* Reopened = Refresh(SecondGuid);
    TestTrue(TEXT("Setting a unit after clearing creates a fresh preview"), Reopened && Reopened != Replacement);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudPortraitTracking,"WowUnreal.Hud.PortraitTracking",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudPortraitTracking::RunTest(const FString&)
{
    FReferenceSkeleton Skeleton;
    {
        FReferenceSkeletonModifier Modifier(Skeleton,nullptr);
        Modifier.Add(FMeshBoneInfo(TEXT("root"),TEXT("root"),INDEX_NONE),FTransform(FVector(10,20,0)));
        Modifier.Add(FMeshBoneInfo(TEXT("neck"),TEXT("neck"),0),FTransform(FVector(0,0,120)));
        Modifier.Add(FMeshBoneInfo(TEXT("head"),TEXT("head"),1),FTransform(FVector(0,0,50)));
    }
    const FVector AuthoredPosition(90,20,175),AuthoredTarget(10,20,175);
    FVector Position=AuthoredPosition,Target=AuthoredTarget;
    TestTrue(TEXT("A resting head retains the authored portrait view"),FWowUiModelRenderer::TrackPortraitHead(Skeleton,TEXT("head"),FTransform(FVector(10,20,170)),Position,Target) && Position.Equals(AuthoredPosition) && Target.Equals(AuthoredTarget));
    // Creature portrait cameras are authored against the standing animation.
    // Applying the bind-to-Stand offset a second time cuts off a wolf's ears.
    auto StandPose=Skeleton.GetRefBonePose();
    StandPose[1].AddToTranslation(FVector(0,0,-20));
    Position=AuthoredPosition; Target=AuthoredTarget;
    TestTrue(TEXT("A lowered standing head leaves the authored camera and target in place"),
        FWowUiModelRenderer::TrackPortraitHead(Skeleton,TEXT("head"),FTransform(FVector(10,20,150)),Position,Target,StandPose)
        && Position.Equals(AuthoredPosition) && Target.Equals(AuthoredTarget));
    Position=AuthoredPosition; Target=AuthoredTarget;
    const FTransform Bow(FRotator(0,90,0),FVector(-35,45,90),FVector(2));
    FWowUiModelRenderer::TrackPortraitHead(Skeleton,TEXT("head"),Bow,Position,Target);
    TestTrue(TEXT("The camera follows head translation, rotation and scale through its parent hierarchy"),Position.Equals(FVector(-35,205,100),.001) && Target.Equals(FVector(-35,45,100),.001));
    TestTrue(TEXT("The original framing distance scales with the head"),FMath::IsNearlyEqual(FVector::Distance(Position,Target),160.,.001));
    for(const FRotator Pose:{FRotator(65,25,0),FRotator(-30,100,90),FRotator(0,-90,180)})
    {
        Position=AuthoredPosition; Target=AuthoredTarget;
        const FTransform Head(Pose,FVector(80,-20,60));
        FWowUiModelRenderer::TrackPortraitHead(Skeleton,TEXT("head"),Head,Position,Target);
        const FVector Forward=(Target-Position).GetSafeNormal();
        TestTrue(TEXT("Casting and falling heads stay centred with unchanged portrait distance"),FMath::IsNearlyEqual(FVector::Distance(Position,Target),80.,.001) && FVector::DotProduct(Forward,(Head.GetTranslation()-Position).GetSafeNormal())>.99);
    }
    Position=AuthoredPosition; Target=AuthoredTarget;
    TestTrue(TEXT("Models without a head retain their authored camera"),!FWowUiModelRenderer::TrackPortraitHead(Skeleton,TEXT("absent"),FTransform::Identity,Position,Target) && Position.Equals(AuthoredPosition) && Target.Equals(AuthoredTarget));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudModifiedClicks,"WowUnreal.Hud.ModifiedClicks",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudModifiedClicks::RunTest(const FString&)
{
    FString Path; if(!FParse::Value(FCommandLine::Get(),TEXT("wowdata="),Path)) return false;
    FMpqManager Mpq; if(!Mpq.Initialize(Path)) return false;
    TArray<uint8> Bytes; if(!Mpq.ReadFile(TEXT("Interface\\FrameXML\\Bindings.xml"),Bytes)) return false; Bytes.Add(0);
    const FString Xml=UTF8_TO_TCHAR(reinterpret_cast<const char*>(Bytes.GetData()));
    FHudFixture F; TSet<FKey> Keys; F.Context.KeyDown=[&](const FKey& Key){return Keys.Contains(Key);};
    FWowEntityManager Entities; Entities.LocalPlayerGuid=1; F.Context.EntityManager=&Entities; F.Context.FocusGuid=2;
    const auto Check=[&](const TCHAR* Name,const TCHAR* Code){return TestTrue(Name,F.Lua.ExecuteString(Code));};
    FRegexMatcher Match(FRegexPattern(TEXT("<ModifiedClick\\s+action=\"([^\"]+)\"\\s+default=\"([^\"]+)\"")),Xml);
    int32 Count=0; auto* L=F.Lua.GetState();
    while(Match.FindNext())
    {
        ++Count; const FString Name=Match.GetCaptureGroup(1),Default=Match.GetCaptureGroup(2);
        lua_getglobal(L,"GetModifiedClick"); lua_pushstring(L,TCHAR_TO_UTF8(*Name));
        if(lua_pcall(L,1,1,0)) return false;
        TestEqual(TEXT("Each action uses the original MPQ default"),FString(UTF8_TO_TCHAR(lua_tostring(L,-1))),Default); lua_pop(L,1);
        lua_getglobal(L,"GetModifiedClickAction"); lua_pushinteger(L,Count); if(lua_pcall(L,1,1,0)) return false;
        TestEqual(TEXT("Original action enumeration order is retained"),FString(UTF8_TO_TCHAR(lua_tostring(L,-1))),Name); lua_pop(L,1);
    }
    TestEqual(TEXT("All sixteen original definitions were checked"),Count,16);
    Check(TEXT("Real enumeration and unknown-action contracts"),TEXT("assert(GetNumModifiedClickActions()==16 and GetModifiedClickAction(0)==nil and GetModifiedClickAction(17)==nil and GetModifiedClick('unknown')==nil and IsModifiedClick('unknown')==nil and IsModifiedClick('FOCUSCAST')==nil)"));
    Check(TEXT("Canonical modifiers and invalid requests"),TEXT("SetModifiedClick('chatlink','shift-ctrl-lalt-button2'); assert(GetModifiedClick('CHATLINK')=='LALT-CTRL-SHIFT-BUTTON2'); assert(not pcall(SetModifiedClick,'unknown','ALT') and not pcall(SetModifiedClick,'CHATLINK','SHIFT-BUTTON9') and not pcall(SetModifiedClick,'CHATLINK','CTRL--SHIFT')); SetModifiedClick('CHATLINK','SHIFT-BUTTON1')"));
    Keys.Add(EKeys::LeftShift); F.Frames.CurrentMouseButton=TEXT("LeftButton");
    Check(TEXT("A named click requires its modifier and matching event button"),TEXT("assert(IsModifiedClick('CHATLINK')==1 and IsModifiedClick('SHIFT')==1 and IsModifiedClick()==1 and IsModifiedClick('DRESSUP')==nil)"));
    F.Frames.CurrentMouseButton=TEXT("RightButton");
    Check(TEXT("Mouse-button restrictions distinguish chat links and sockets"),TEXT("assert(IsModifiedClick('CHATLINK')==nil and IsModifiedClick('SOCKETITEM')==1); SetModifiedClick('AUTOLOOTTOGGLE','RSHIFT'); assert(IsModifiedClick('AUTOLOOTTOGGLE')==nil)"));
    Keys.Reset(); Keys.Add(EKeys::RightShift);
    Check(TEXT("Right-specific and general modifiers use routed key state"),TEXT("assert(IsModifiedClick('AUTOLOOTTOGGLE')==1 and IsModifiedClick('SHIFT')==1 and IsModifiedClick('LSHIFT')==nil); SetModifiedClick('SELFCAST','CTRL'); SetModifiedClick('FOCUSCAST','SHIFT')"));
    TestEqual(TEXT("Focus assignment changes the actual action target"),WowModifiedClicks::ActionTarget(L,3),uint64(2));
    Keys.Add(EKeys::LeftControl);
    TestEqual(TEXT("Self-cast takes priority when both assignments are active"),WowModifiedClicks::ActionTarget(L,3),uint64(1));
    Check(TEXT("Direct modifier queries require each requested family"),TEXT("assert(IsModifiedClick('CTRL-SHIFT')==1 and IsModifiedClick('ALT-SHIFT')==nil)"));
    Keys.Reset(); TestEqual(TEXT("Unmodified actions retain the selected target"),WowModifiedClicks::ActionTarget(L,3),uint64(3));
    WowModifiedClicks::Save(L);
    Check(TEXT("Changed assignments remain editable before restoring the saved set"),TEXT("SetModifiedClick('SELFCAST','ALT'); SetModifiedClick('AUTOLOOTTOGGLE','NONE'); assert(GetModifiedClick('SELFCAST')=='ALT')"));
    WowModifiedClicks::Load(L,false);
    Check(TEXT("Saved assignments are restored independently of later edits"),TEXT("assert(GetModifiedClick('SELFCAST')=='CTRL' and GetModifiedClick('AUTOLOOTTOGGLE')=='RSHIFT'); LoadBindings(0); assert(GetModifiedClick('FOCUSCAST')=='NONE' and GetModifiedClick('SELFCAST')=='ALT'); LoadBindings(2); assert(GetModifiedClick('SELFCAST')=='CTRL')"));
    Check(TEXT("Corrupt old preferences fall back to original definitions"),TEXT("IdleWowUIState.modifiedClicks.SELFCAST='not-a-binding'; assert(GetModifiedClick('SELFCAST')=='ALT'); SetModifiedClick('SELFCAST'); assert(GetModifiedClick('SELFCAST')=='NONE' and IsModifiedClick('SELFCAST')==nil)"));
    TestEqual(TEXT("Unassigned modified hotkeys retain their base action"),FWowKeyBindings::Action(L,TEXT("ALT-CTRL-2"),true),FString(TEXT("ACTIONBUTTON2")));
    Check(TEXT("Binding queries still report only actual assignments"),TEXT("assert(GetBindingAction('ALT-CTRL-2')==''); SetBinding('CTRL-2','TOGGLEBACKPACK'); SetBinding('ALT-2')"));
    TestEqual(TEXT("Explicit chords take priority over base actions"),FWowKeyBindings::Action(L,TEXT("CTRL-2"),true),FString(TEXT("TOGGLEBACKPACK")));
    TestTrue(TEXT("An explicitly unbound chord cannot fall through"),FWowKeyBindings::Action(L,TEXT("ALT-2"),true).IsEmpty());
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudSingleLineInsert,"WowUnreal.Hud.SingleLineInsert",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudSingleLineInsert::RunTest(const FString&)
{
    FHudFixture F;
    FWowFrameDef Def; Def.Name=TEXT("SingleInput"); Def.Parent=TEXT("UIParent"); Def.Type=EWowFrameType::EditBox; Def.Width=240; Def.Height=30;
    F.Frames.CreateFrame(Def);
    return TestTrue(TEXT("Single-line insertion retains caret, replaces selection and cannot submit on newline"),F.Lua.ExecuteString(TEXT(R"LUA(
        assert(not SingleInput:IsMultiLine()); SingleInput:SetText('abcd'); SingleInput:SetCursorPosition(2); SingleInput:Insert('X'); assert(SingleInput:GetText()=='abXcd')
        SingleInput:Insert('YZ'); assert(SingleInput:GetText()=='abXYZcd')
        SingleInput:HighlightText(2,5); SingleInput:Insert('!'); assert(SingleInput:GetText()=='ab!cd')
        SingleInput:HighlightText(); SingleInput:Insert('Hello\r\nworld'); assert(SingleInput:GetText()=='Helloworld')
        SingleInput:SetText(''); SingleInput:Insert('|cffffffff|Hitem:123:0:0|h[Sample item]|h|r'); assert(SingleInput:GetText()=='|cffffffff|Hitem:123:0:0|h[Sample item]|h|r')
        SingleInput:SetText(''); SingleInput:Insert('Привет'); assert(SingleInput:GetText()=='Привет')
        SingleInput:SetCursorPosition(#'При'); assert(SingleInput:GetCursorPosition()==#'При' and SingleInput:GetUTF8CursorPosition()==3)
        SingleInput:HighlightText(#'При',#'П'); assert(SingleInput:GetCursorPosition()==#'П' and SingleInput:GetUTF8CursorPosition()==1)
        SingleInput:Insert('X'); assert(SingleInput:GetText()=='ПXвет')
        assert(not pcall(function() UIParent:Insert('invalid') end))
        assert(not pcall(function() UIParent:GetCursorPosition() end) and not pcall(function() UIParent:GetUTF8CursorPosition() end))
    )LUA")));
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudEditorOffsets,"WowUnreal.Hud.EditorOffsets",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudEditorOffsets::RunTest(const FString&)
{
    FHudFixture F;
    const FString Xml=TEXT("<Ui><EditBox name='Utf8InputEvents'><Size x='300' y='24'/><Scripts><OnTextChanged>assert(type(userInput)=='boolean'); InputUserFlag=userInput</OnTextChanged></Scripts></EditBox></Ui>");
    const FTCHARToUTF8 XmlUtf8(*Xml); TArray<uint8> XmlBytes; XmlBytes.Append(reinterpret_cast<const uint8*>(XmlUtf8.Get()),XmlUtf8.Length());
    const auto Parsed=FWowFrameXmlParser::ParseXml(XmlBytes,TEXT("InputEvents"));
    if(!TestEqual(TEXT("Original-style XML input handler parses"),Parsed.Num(),1)) return false;
    const int64 Events=F.Frames.CreateFrame(Parsed[0].FrameDef);
    TestTrue(TEXT("Compiled XML names the userInput argument for typed edits"),F.Events.RunFrameScript(Events,TEXT("OnTextChanged"),{TEXT("1")}));
    TestTrue(TEXT("Typed input reaches the original named parameter"),F.Lua.ExecuteString(TEXT("assert(InputUserFlag==true)")));
    TestTrue(TEXT("Compiled XML distinguishes programmatic text updates"),F.Events.RunFrameScript(Events,TEXT("OnTextChanged"),{TEXT("0")}));
    TestTrue(TEXT("Programmatic input reaches the same named parameter as false"),F.Lua.ExecuteString(TEXT("assert(InputUserFlag==false)")));
    FWowFrameDef Def; Def.Name=TEXT("Utf8Notes"); Def.Parent=TEXT("UIParent"); Def.Type=EWowFrameType::EditBox; Def.bMultiLine=true; Def.Width=300; Def.Height=80;
    F.Frames.CreateFrame(Def);
    Def.Name=TEXT("Utf8Single"); Def.bMultiLine=false; F.Frames.CreateFrame(Def);
#if PLATFORM_WINDOWS
    // This test exercises a supplementary character in actual Slate controls;
    // give its fixture an installed font containing that glyph.
    const FString GlyphFont=FPaths::Combine(FPlatformMisc::GetEnvironmentVariable(TEXT("WINDIR")),TEXT("Fonts/seguiemj.ttf"));
    if(FPaths::FileExists(GlyphFont))
    {
        const auto Composite=MakeShared<FCompositeFont>(); FTypefaceEntry Face(TEXT("Regular"));
        Face.Font=FFontData(GlyphFont,EFontHinting::Default,EFontLoadingPolicy::LazyLoad); Composite->DefaultTypeface.Fonts.Add(Face);
        Composite->FallbackTypeface.Typeface=FCoreStyle::GetDefaultFont()->DefaultTypeface;
        const FSlateFontInfo Font(Composite,12,TEXT("Regular"));
        auto* Notes=F.Frames.GetMultiLineEditBoxWidget(F.Frames.FindFrame(TEXT("Utf8Notes"))); auto Style=Notes->WidgetStyle; Style.SetFont(Font); Notes->SetWidgetStyle(Style);
        auto* Single=F.Frames.GetEditBoxWidget(F.Frames.FindFrame(TEXT("Utf8Single"))); auto& SingleStyle=Single->WidgetStyle; SingleStyle.SetFont(Font); Single->SetWidgetStyle(SingleStyle);
    }
#endif
    TestTrue(TEXT("Multiline byte offsets, code-point queries and selection survive line breaks and surrogate pairs"),F.Lua.ExecuteString(TEXT(R"LUA(
        local face=string.char(240,159,152,128)
        assert(strlenutf8('До'..face..'я')==4 and strlenutf8('')==0)
        Utf8Notes:SetText('До\n'..face..'я'); Utf8Notes:SetCursorPosition(#'До\n'+#face)
        assert(Utf8Notes:GetCursorPosition()==9 and Utf8Notes:GetUTF8CursorPosition()==4)
        Utf8Notes:Insert('X'); assert(Utf8Notes:GetText()=='До\n'..face..'Xя' and Utf8Notes:GetCursorPosition()==10)
        Utf8Notes:HighlightText(#'До\n',#'До\n'+#face); Utf8Notes:Insert('!')
        assert(Utf8Notes:GetText()=='До\n!Xя' and Utf8Notes:GetCursorPosition()==6 and Utf8Notes:GetUTF8CursorPosition()==4)
        Utf8Notes:HighlightText(); Utf8Notes:Insert('До\n'..face..'я'); Utf8Notes:SetCursorPosition(7)
        assert(Utf8Notes:GetCursorPosition()==5 and Utf8Notes:GetUTF8CursorPosition()==3)
        Utf8Single:SetText('До'..face..'я'); Utf8Single:SetCursorPosition(8)
        assert(Utf8Single:GetCursorPosition()==8 and Utf8Single:GetUTF8CursorPosition()==3)
        Utf8Single:HighlightText(8,4); assert(Utf8Single:GetCursorPosition()==4 and Utf8Single:GetUTF8CursorPosition()==2)
        Utf8Single:Insert('X'); assert(Utf8Single:GetText()=='ДоXя')
        Utf8Single:SetCursorPosition(1); assert(Utf8Single:GetCursorPosition()==0)
    )LUA")));
    const FString Text=TEXT("До\n")+FString::Chr(0xd83d)+FString::Chr(0xde00)+TEXT("я");
    TestEqual(TEXT("A byte offset inside a four-byte character snaps before it"),WowEditOffsets::CharacterIndex(Text,7),3);
    TestEqual(TEXT("A Slate offset inside a surrogate pair cannot produce a split UTF-8 sequence"),WowEditOffsets::ByteIndex(Text,4),5);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudEditorColors,"WowUnreal.Hud.EditorColors",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudEditorColors::RunTest(const FString&)
{
    FHudFixture F;
    FWowFrameDef Def; Def.Name=TEXT("DebugColorsProbe"); Def.Parent=TEXT("UIParent");
    Def.Type=EWowFrameType::EditBox; Def.bMultiLine=true; Def.Width=600; Def.Height=150;
    auto* Edit=F.Frames.GetMultiLineEditBoxWidget(F.Frames.CreateFrame(Def));
    if (!TestNotNull(TEXT("Ordinary FrameXML multiline editor"), Edit)) return false;

    if (!TestTrue(TEXT("The stock error text survives Lua byte offsets, highlighting and editing"),
        F.Lua.ExecuteString(TEXT(R"LUA(
            DebugColorsRaw='|cffffd200Message:|cffffffff Привет\n\n|C00AACC33Count:|R ||cffff0000 |c0oops'
            DebugColorsProbe:SetText(DebugColorsRaw)
            assert(DebugColorsProbe:GetText()==DebugColorsRaw)
            local pos=#'|cffffd200Message:|cffffffff '
            DebugColorsProbe:SetCursorPosition(pos+#'При'); assert(DebugColorsProbe:GetCursorPosition()==pos+#'При')
            DebugColorsProbe:HighlightText(pos,pos+#'При'); DebugColorsProbe:Insert('До')
            assert(DebugColorsProbe:GetText()==DebugColorsRaw:sub(1,pos)..'До'..DebugColorsRaw:sub(pos+#'При'+1))
            DebugColorsProbe:SetText(DebugColorsRaw)
        )LUA")))) return false;

    FVector4 StyledCursor, PlainCursor;
    float StyledHeight=0, PlainHeight=0;
    const FString Styled = Edit->LuaText();
    const FString Plain = FWowEditColorMarshaller::WithoutFormatting(Styled);
    TestEqual(TEXT("Color switches, reset and escaped pipes follow the stock visible text"),
        Plain, FString(TEXT("Message: Привет\n\nCount: |cffff0000 |c0oops")));
    const int32 StyledPrefix = FTCHARToUTF8(TEXT("|cffffd200Message:|cffffffff ")).Length();
    Edit->SetCursorOffset(StyledPrefix);
    if (!TestTrue(TEXT("Styled text has a Slate cursor and layout"), Edit->MeasureEditor(StyledCursor, StyledHeight))) return false;
    Edit->SetLuaText(Plain.Replace(TEXT("|cffff0000"), TEXT("||cffff0000")));
    Edit->SetCursorOffset(FTCHARToUTF8(TEXT("Message: ")).Length());
    if (!TestTrue(TEXT("Plain comparison has a Slate cursor and layout"), Edit->MeasureEditor(PlainCursor, PlainHeight))) return false;
    TestTrue(TEXT("Color bytes occupy zero horizontal layout space"),
        FMath::IsNearlyEqual(StyledCursor.X, PlainCursor.X, .5));
    TestTrue(TEXT("Styles preserve empty-line height"), FMath::IsNearlyEqual(StyledHeight, PlainHeight, .5f));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudChatEditCodec,"WowUnreal.Hud.ChatEditCodec",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudChatEditCodec::RunTest(const FString&)
{
    const FString Link=TEXT("|cffa335ee|Hitem:123:5:6:7:8:9:10:11|h[Sample item]|h|r");
    const auto D=FWowChatEditDocument::Parse(TEXT("Buy ")+Link+TEXT(" now"));
    TestEqual(TEXT("Wire IDs, label and quality colour survive parsing"),D.Raw,TEXT("Buy ")+Link+TEXT(" now"));
    TestEqual(TEXT("Only the label is displayed"),D.Display,FString(TEXT("Buy [Sample item] now")));
    TestEqual(TEXT("An entire hyperlink occupies one editable character"),D.Model.Len(),9);
    TestTrue(TEXT("The link is an atomic run with its actual quality colour"),D.Spans.Num()==3 && D.Spans[1].Atomic() && D.Spans[1].Color==TEXT("ffa335ee"));
    TestEqual(TEXT("The caret before a link precedes its hidden formatting"),D.RawOffset(4),4);
    TestEqual(TEXT("The caret after a link follows all its hidden formatting"),D.RawOffset(5),4+Link.Len());
    TestEqual(TEXT("Raw offsets inside a link snap to its end"),D.ModelOffset(16),5);
    TestEqual(TEXT("Raw cursor positions round trip outside atomic interiors"),D.ModelOffset(D.RawOffset(7)),7);
    const auto Escaped=FWowChatEditDocument::Parse(TEXT("a||b"));
    TestTrue(TEXT("Escaped pipes retain both wire identity and one visible character"),Escaped.Raw==TEXT("a||b") && Escaped.Display==TEXT("a|b") && Escaped.Model.Len()==3);
    const FString Broken=TEXT("hello |Hitem:123 incomplete");
    TestTrue(TEXT("Incomplete link syntax remains editable literal text"),FWowChatEditDocument::Parse(Broken).Display==Broken);
    const auto Color=FWowChatEditDocument::Parse(TEXT("|cff11aa55hello|r world"));
    TestTrue(TEXT("Ordinary colour spans retain their text and wire markup"),Color.Display==TEXT("hello world") && Color.Raw==TEXT("|cff11aa55hello|r world"));
    TestEqual(TEXT("Single-line input cannot acquire a carriage return"),FWowChatEditDocument::Parse(TEXT("a\r\nb")).Display,FString(TEXT("ab")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudItemLinkColors,"WowUnreal.Hud.ItemLinkColors",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudItemLinkColors::RunTest(const FString&)
{
    FHudFixture F;
    TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    F.Context.ConnectionManager=Connection.Get();
    for(uint32 Q=0;Q<8;++Q)
    {
        FWowItemTemplate Item; Item.Id=90000+Q; Item.Name=TEXT("Quality fixture"); Item.Quality=Q;
        Connection->PacketHandler.ItemTemplates.Add(Item.Id,Item);
    }
    return TestTrue(TEXT("All item links and quality APIs use the exact build-12340 wire colours"),F.Lua.ExecuteString(TEXT(R"LUA(
        local colors={'ff9d9d9d','ffffffff','ff1eff00','ff0070dd','ffa335ee','ffff8000','ffe6cc80','ffe6cc80'}
        for q=0,7 do
            local _,link=GetItemInfo(90000+q)
            local r,g,b,hex=GetItemQualityColor(q)
            assert(hex==colors[q+1] and link:sub(1,10)=='|c'..hex, 'quality '..q..': '..tostring(link))
            assert(link:match('|H(item:[^|]+)|h')=='item:'..(90000+q)..':0:0:0:0:0:0:0:0')
            assert(math.abs(r-tonumber(hex:sub(3,4),16)/255)<0.00001)
            assert(math.abs(g-tonumber(hex:sub(5,6),16)/255)<0.00001)
            assert(math.abs(b-tonumber(hex:sub(7,8),16)/255)<0.00001)
        end
    )LUA")));
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudRichChatEditing,"WowUnreal.Hud.RichChatEditing",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudRichChatEditing::RunTest(const FString&)
{
    FHudFixture F; FWowFrameDef Def; Def.Name=TEXT("ChatFrameProbeEditBox"); Def.Parent=TEXT("UIParent"); Def.Type=EWowFrameType::EditBox; Def.Width=400; Def.Height=24;
    const auto Handle=F.Frames.CreateFrame(Def); auto* Edit=F.Frames.GetMultiLineEditBoxWidget(Handle);
    if(!TestTrue(TEXT("Only the chat field opts into the rich editor"),Edit && Edit->IsChatEditor())) return false;
    const auto Check=[&](const TCHAR* Name,const TCHAR* Code){return TestTrue(Name,F.Lua.ExecuteString(Code));};
    Check(TEXT("Chat remains a single-line Lua edit box with raw link data"),TEXT(R"LUA(
        Link='|cffa335ee|Hitem:123:5:6:7:8:9:10:11|h[Sample item]|h|r'; Edit=ChatFrameProbeEditBox
        assert(not Edit:IsMultiLine()); EditChanges={}; Edit:SetScript('OnTextChanged',function(self,user) table.insert(EditChanges,user) end)
        Edit:SetText('Buy '..Link..' now'); assert(Edit:GetText()=='Buy '..Link..' now' and EditChanges[1]==false)
        Edit:SetCursorPosition(4); Edit:Insert('rare '); assert(Edit:GetText()=='Buy rare '..Link..' now' and Edit:GetCursorPosition()==9)
    )LUA"));
    TestEqual(TEXT("Actual editable layout displays the link label, not its code"),Edit->DisplayText(),FString(TEXT("Buy rare [Sample item] now")));
    Check(TEXT("Chat text insets reach the actual editor"),TEXT("Edit:SetTextInsets(40,10,0,0)"));
    TestTrue(TEXT("Header spacing and right padding use the UI scale"),FMath::IsNearlyEqual(Edit->EditorMargin().Left,40*F.Frames.GetUIScale()) && FMath::IsNearlyEqual(Edit->EditorMargin().Right,10*F.Frames.GetUIScale()));

    Check(TEXT("Selecting raw link boundaries replaces the complete link"),TEXT("Edit:HighlightText(9,9+#Link); Edit:Insert('a robe'); assert(Edit:GetText()=='Buy rare a robe now'); Edit:SetText(Link); Edit:SetCursorPosition(#Link)"));
    const auto Widget=Edit->TakeWidget();
    Widget->OnKeyDown(Widget->GetCachedGeometry(),FKeyEvent(EKeys::BackSpace,FModifierKeysState(),0,false,0,0));
    Check(TEXT("A single backspace removes the complete hyperlink"),TEXT("assert(Edit:GetText()=='', 'after backspace: '..Edit:GetText())"));
    Check(TEXT("Insert preserves a typed prefix and suffix"),TEXT("Edit:SetText('ab'); Edit:SetCursorPosition(1); Edit:Insert(Link); assert(Edit:GetText()=='a'..Link..'b'); assert(Edit:GetCursorPosition()==1+#Link)"));
    TestEqual(TEXT("Mixed raw text and link have the expected visible label"),Edit->DisplayText(),FString(TEXT("a[Sample item]b")));
    Check(TEXT("UTF-8 cursor positions stay correct with Cyrillic prefixes"),TEXT("Edit:SetText('До '..Link..' после'); Edit:SetCursorPosition(#'До '); assert(Edit:GetUTF8CursorPosition()==3); Edit:Insert('X'); assert(Edit:GetText()=='До X'..Link..' после' and Edit:GetCursorPosition()==#'До X' and Edit:GetUTF8CursorPosition()==4); Edit:HighlightText(#'До X',#'До X'+#Link)"));
    TestEqual(TEXT("Copying an atomic selection retains the full wire link"),Edit->SelectedRawText(),FString(TEXT("|cffa335ee|Hitem:123:5:6:7:8:9:10:11|h[Sample item]|h|r")));

    Check(TEXT("Enter and Escape use original frame handlers"),TEXT("Enters=0; Escapes=0; Edit:SetScript('OnEnterPressed',function() Enters=Enters+1 end); Edit:SetScript('OnEscapePressed',function() Escapes=Escapes+1 end); Edit:Insert('x\\ny'); assert(Enters==0, 'unexpected enter '..tostring(Enters)..' text '..Edit:GetText())"));
    Widget->OnKeyDown(Widget->GetCachedGeometry(),FKeyEvent(EKeys::Enter,FModifierKeysState(),0,false,0,0));
    Widget->OnKeyDown(Widget->GetCachedGeometry(),FKeyEvent(EKeys::Escape,FModifierKeysState(),0,false,0,0));
    Check(TEXT("Single-line control keys dispatch once rather than insert newlines"),TEXT("assert(Enters==1 and Escapes==1, tostring(Enters)..'/'..tostring(Escapes))"));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudMacroFlow,"WowUnreal.Hud.MacroFlow",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudMacroFlow::RunTest(const FString&)
{
    FString DataPath; if(!FParse::Value(FCommandLine::Get(),TEXT("wowdata="),DataPath)) return false;
    FMpqManager Mpq; if(!Mpq.Initialize(DataPath)) return false;
    if(!FDbcStore::Get().IsLoaded()) FDbcStore::Get().LoadAll(Mpq);
    if(!FDbcStore::Get().IsDeferredLoaded()) FDbcStore::Get().LoadDeferred(Mpq);
    FHudFixture F;
    bool ShiftDown=false;
    F.Context.KeyDown=[&](const FKey& Key) { return ShiftDown && Key==EKeys::LeftShift; };
    TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    F.Context.ConnectionManager=Connection.Get(); F.Context.EntityManager=&Connection->PacketHandler.EntityManager;
    auto& H=Connection->PacketHandler; H.KnownSpells.Append({78,6673}); H.ActionButtons.SetNumZeroed(144);
    H.ActionButtons[0]=78;
    H.EntityManager.LocalPlayerGuid = 1;
    auto& Player=H.EntityManager.PromoteToTyped(1, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    constexpr uint32 TrinketId=18854;
    constexpr uint64 TrinketGuid=0x4000000000000001ULL;
    const auto* TrinketModel=FDbcStore::Get().ItemUi().ItemModel(TrinketId);
    if(!TestNotNull(TEXT("Original item record for Insignia of the Alliance"),TrinketModel)) return false;
    FWowItemTemplate Trinket;
    Trinket.Id=TrinketId; Trinket.Name=TEXT("Insignia of the Alliance"); Trinket.Quality=3;
    Trinket.DisplayId=TrinketModel->DisplayId; Trinket.InventoryType=TrinketModel->InventoryType;
    H.ItemTemplates.Add(TrinketId,Trinket);
    auto& Item=H.EntityManager.PromoteToTyped(TrinketGuid,WowTypeMask::OBJECT|WowTypeMask::ITEM);
    Item.Entry=TrinketId; Item.SetField(ItemField::OWNER,1); Item.SetField(ItemField::STACK_COUNT,1);
    const uint16 TrinketField=PlayerField::INV_SLOT_HEAD+2*PlayerField::EQUIPMENT_SLOT_TRINKET1;
    Player.SetField(TrinketField,uint32(TrinketGuid & 0xffffffffu)); Player.SetField(TrinketField+1,uint32(TrinketGuid>>32));
    Connection->OnMacroUse.BindLambda([&F](uint32 Id) { return FWowMacros::RunWireMacro(F.Lua.GetState(),Id); });
    TestTrue(TEXT("Account and character macros support editing, display indices and action pickup"),F.Lua.ExecuteString(TEXT(R"LUA(
        assert(GetNumMacros()==0 and select(2,GetNumMacros())==0)
        MacroActionListener=CreateFrame('Frame'); MacroActionListener:RegisterEvent('ACTIONBAR_SLOT_CHANGED')
        assert(GetNumMacroIcons()>20)
        AccountMacro=CreateMacro('First',1,'/run MacroTrace=1',false)
        assert(AccountMacro==1 and CreateMacro('Second',2,'',false)==2)
        CharacterMacro=CreateMacro('Character',1,'#showtooltip '..GetSpellInfo(6603)..'\n/run MacroTrace=(MacroTrace or 0)+10',true)
        assert(CharacterMacro==37 and GetMacroIndexByName('Character')==37)
        assert(select(3,GetMacroSpell(CharacterMacro))==6603)
        PickupMacro(CharacterMacro); assert(GetCursorInfo()=='macro' and select(2,GetCursorInfo())==37)
        PlaceAction(84); assert(not GetCursorInfo())
        local kind,id=GetActionInfo(84); assert(kind=='macro' and id==37 and GetActionText(84)=='Character')
        assert(GetActionTexture(84)==select(3,GetSpellInfo(6603)))
        MacroLines={}; MacroRecorder=CreateFrame('Frame','MacroRecorder',UIParent)
        MacroRecorder:RegisterEvent('EXECUTE_CHAT_LINE')
        MacroRecorder:SetScript('OnEvent',function(self,event,line)
            MacroLines[#MacroLines+1]=line
            if line:sub(1,5)=='/run ' then RunScript(line:sub(6)) end
            if line=='/stopmacro' then StopMacro() end
        end)
    )LUA")));
    const uint32 Wire=H.ActionButtons[83]&0xffffff;
    TestTrue(TEXT("Network invocation resolves an opaque macro identity"),Wire>=4096 && Connection->UseActionSlot(83));
    TestTrue(TEXT("Macro icon, item and spell queries, and tooltips reflect the same display command"),F.Lua.ExecuteString(TEXT(R"LUA(
        local _,_,originalBody=GetMacroInfo(CharacterMacro)
        local shout,_,shoutIcon=GetSpellInfo(6673)
        local itemName,itemLink=GetItemInfo(18854)
        local itemIcon=select(10,GetItemInfo(18854))
        assert(shoutIcon and itemIcon and shoutIcon~=itemIcon and itemName=='Insignia of the Alliance')
        local tip=CreateFrame('GameTooltip','MacroPresentationTip',UIParent)
        tip:SetOwner(UIParent,'ANCHOR_RIGHT')

        assert(EditMacro(CharacterMacro,nil,1,'/cast '..shout)==CharacterMacro)
        assert(GetActionTexture(84)==shoutIcon and select(3,GetMacroSpell(CharacterMacro))==6673)
        assert(not tip:SetAction(84) and tip:IsVisible() and tip:NumLines()==1)
        assert(MacroPresentationTipTextLeft1:GetText()=='Character' and not tip:GetSpell() and not tip:GetItem())

        EditMacro(CharacterMacro,nil,1,'#showtooltip 13\n/use 13')
        local displayedItem,link=GetMacroItem(CharacterMacro)
        assert(displayedItem==itemName and link==itemLink and not GetMacroSpell(CharacterMacro))
        assert(GetActionTexture(84)==itemIcon and GetActionCount(84)==1)
        assert(tip:SetAction(84) and not tip:GetSpell() and tip:GetItem()==itemName)

        EditMacro(CharacterMacro,nil,2,'#show 13\n/cast '..shout)
        assert(GetActionTexture(84)==GetMacroIconInfo(2) and GetMacroItem(CharacterMacro)==itemName)
        assert(not tip:SetAction(84) and tip:NumLines()==1 and not tip:GetSpell() and not tip:GetItem())
        EditMacro(CharacterMacro,nil,1,'#show 13\n/cast '..shout)
        assert(GetActionTexture(84)==itemIcon)

        MacroBodyBeforeShift=originalBody
        assert(not IsModifiedClick('SHIFT'))
        EditMacro(CharacterMacro,nil,1,'#showtooltip [mod:shift] 13; '..shout..'\n/cast '..shout)
        assert(tip:SetAction(84) and select(3,tip:GetSpell())==6673 and not tip:GetItem())
    )LUA")));
    ShiftDown=true;
    TestTrue(TEXT("The input provider selects the same modified branch for the slot and tooltip"),F.Lua.ExecuteString(TEXT(R"LUA(
        local tip=MacroPresentationTip
        local itemName=GetItemInfo(18854)
        assert(IsModifiedClick('SHIFT') and IsShiftKeyDown())
        assert(tip:SetAction(84) and tip:GetItem()==itemName and not tip:GetSpell())

        local kind,id=GetActionInfo(84)
        assert(kind=='macro' and id==CharacterMacro and GetActionText(84)=='Character')
        local adjacentKind,adjacentId=GetActionInfo(1)
        assert(adjacentKind=='spell' and adjacentId==78)
        EditMacro(CharacterMacro,nil,1,MacroBodyBeforeShift)
        MacroBodyBeforeShift=nil
    )LUA")));
    ShiftDown=false;
    TestTrue(TEXT("A conditional macro can begin with only its name while the tooltip is open"),F.Lua.ExecuteString(TEXT(R"LUA(
        MacroOriginalBody=GetMacroBody(CharacterMacro)
        local shout=GetSpellInfo(6673)
        EditMacro(CharacterMacro,nil,1,'#showtooltip [mod:shift] 13; [@target,exists] '..shout)
        MacroConditionalIcon=GetActionTexture(84)
        MacroConditionalTip=CreateFrame('GameTooltip','MacroConditionalTip',UIParent)
        MacroConditionalTip:SetOwner(UIParent,'ANCHOR_RIGHT')
        assert(MacroConditionalIcon==GetMacroIconInfo(1) and not MacroConditionalTip:SetAction(84))
        assert(MacroConditionalTip:NumLines()==1 and MacroConditionalTipTextLeft1:GetText()=='Character')
        MacroConditionalChanges=0
        local listener=CreateFrame('Frame')
        listener:RegisterEvent('ACTIONBAR_SLOT_CHANGED')
        listener:SetScript('OnEvent',function(_,event,slot)
            if slot==84 then
                MacroConditionalChanges=MacroConditionalChanges+1
                MacroConditionalIcon=GetActionTexture(slot)
                MacroConditionalTip:SetAction(slot)
            end
        end)
    )LUA")));
    ShiftDown=true;
    F.Events.TickOnUpdate(.06f);
    F.Events.TickOnUpdate(.06f);
    TestTrue(TEXT("A held modifier refreshes the icon and the open tooltip exactly once"),F.Lua.ExecuteString(TEXT(
        "assert(MacroConditionalChanges==1 and MacroConditionalIcon==select(10,GetItemInfo(18854)) and MacroConditionalTip:GetItem()==GetItemInfo(18854))")));
    Connection->SendSetSelection(1);
    F.Events.FireEvent(TEXT("PLAYER_TARGET_CHANGED"));
    TestTrue(TEXT("A target change retains the higher-priority modifier branch"),F.Lua.ExecuteString(TEXT(
        "assert(MacroConditionalChanges==1 and MacroConditionalTip:GetItem()==GetItemInfo(18854))")));
    ShiftDown=false;
    F.Events.TickOnUpdate(.06f);
    TestTrue(TEXT("Releasing the modifier falls back to the selected target without moving the mouse"),F.Lua.ExecuteString(TEXT(
        "assert(MacroConditionalChanges==2 and MacroConditionalIcon==select(3,GetSpellInfo(6673)) and select(3,MacroConditionalTip:GetSpell())==6673 and not MacroConditionalTip:GetItem())")));
    Connection->SendSetSelection(0);
    F.Events.FireEvent(TEXT("PLAYER_TARGET_CHANGED"));
    TestTrue(TEXT("Clearing the target restores the question mark and name without stale tooltip data"),F.Lua.ExecuteString(TEXT(R"LUA(
        assert(MacroConditionalChanges==3 and MacroConditionalIcon==GetMacroIconInfo(1))
        assert(not MacroConditionalTip:GetItem() and not MacroConditionalTip:GetSpell() and MacroConditionalTip:NumLines()==1)
        assert(MacroConditionalTipTextLeft1:GetText()=='Character')
        EditMacro(CharacterMacro,nil,1,MacroOriginalBody)
    )LUA")));
    TestTrue(TEXT("Deleting another macro cannot retarget an existing action"),F.Lua.ExecuteString(TEXT(R"LUA(
        assert(MacroTrace==10 and #MacroLines==1)
        DeleteMacro(AccountMacro); assert(GetMacroInfo(1)=='Second' and select(2,GetActionInfo(84))==37)
        assert(EditMacro(37,'Renamed',nil,'/run MacroTrace=MacroTrace+4')==37)
        assert(GetActionText(84)=='Renamed')
        RunMacro(37); assert(MacroTrace==14)
        RunMacroText('/run MacroTrace=MacroTrace+1\n/stopmacro\n/run MacroTrace=999')
        assert(MacroTrace==15 and GetRunningMacro()==nil)
        UnitExists=function(unit) return unit=='player' end
        UnitCanAssist=function(a,b) return b=='player' end
        UnitCanAttack=function() return false end
        UnitIsDeadOrGhost=function() return false end
        assert(not IsModifiedClick('SHIFT') and not IsShiftKeyDown())
        local action,target=SecureCmdOptionParse('[mod:shift][@player,help,nodead] Heal; Fallback')
        assert(action=='Heal' and target=='player')
        action,target=SecureCmdOptionParse('[harm] Strike; [@player,help] Heal')
        assert(action=='Heal' and target=='player')
        assert(SecureCmdOptionParse('[unknown] Hidden')==nil and SecureCmdOptionParse('[nounknown] Hidden')==nil)
        for i=2,36 do CreateMacro('Slot'..i,1,'',false) end
        assert(GetNumMacros()==36 and not pcall(CreateMacro,'Overflow',1,'',false))
        DeleteMacro(37); assert(not HasAction(84) and GetActionInfo(84)==nil)
    )LUA")));
    TestTrue(TEXT("Deleting a macro clears only actions that reference its stable identity"),H.ActionButtons[83]==0);
    const auto Packet=UWowConnectionManager::BuildUseItemPacket(255,23,0x400000000000000aULL,8690,0x0102000000000003ULL);
    FPacketReader R(Packet);
    TestTrue(TEXT("Targeted item macros encode the full WotLK use-item layout"),R.ReadU8()==255 && R.ReadU8()==23 && R.ReadU8()==0 && R.ReadU32()==8690 && R.ReadU64()==0x400000000000000aULL && R.ReadU32()==0 && R.ReadU8()==0 && R.ReadU32()==2 && R.ReadPackedGuid()==0x0102000000000003ULL && R.Remaining()==0);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudCombatFamilies,"WowUnreal.Hud.CombatFamilies",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudCombatFamilies::RunTest(const FString&)
{
    FString Path; if(!FParse::Value(FCommandLine::Get(),TEXT("wowdata="),Path)) return false; FMpqManager Mpq; if(!Mpq.Initialize(Path)) return false;
    auto& Dbc=FDbcStore::Get(); if(!Dbc.IsLoaded()) Dbc.LoadAll(Mpq); if(!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);
    const FString Renew=Dbc.Spells().Description(139,20); TestTrue(TEXT("Named description variables resolve before numeric formulas"),Renew.Contains(TEXT("45")) && !Renew.Contains(TEXT("$<")));
    FSpellTextStats Paladin;
    Paladin.AttackPower=101; Paladin.HolyPower=50; Paladin.WeaponSpeed=2.5;
    Paladin.WeaponMin=45; Paladin.WeaponMax=65;
    const auto& Spells=Dbc.Spells();
    const auto* Seal=Spells.GetById(21084);
    if(!TestNotNull(TEXT("The 12340 seal exists"),Seal)) return false;
    TestEqual(TEXT("The 12340 Seal of Righteousness lasts 30 minutes"),Spells.Duration(Seal->DurationIndex),1800.f,.001f);
    const FString Book=Spells.Description(21084,20,false,Paladin);
    TestTrue(TEXT("Book resolves weapon speed, holy power, attack power and referenced duration"),Book.Contains(TEXT("30 min")) && Book.Contains(TEXT("11 additional Holy damage")) && Book.Contains(TEXT("37 Holy damage")) && !Book.Contains(TEXT("$")));
    TestTrue(TEXT("Aura uses its own description and the same combat stats"),Spells.Description(20154,20,true,Paladin).Contains(TEXT("11 Holy damage")));
    TestTrue(TEXT("Exorcism's low and high effects retain the real damage range"),Spells.Description(879,20,false,Paladin).Contains(TEXT("118 to 132 Holy damage")));
    TestFalse(TEXT("Judgement resolves nested weapon-hand conditionals"),Spells.Description(20187,20,false,Paladin).Contains(TEXT("$")));
    FSpellTextStats Unknown=Paladin; Unknown.bKnown=false;
    TestTrue(TEXT("An aura without the caster's attack stats does not display the local player's damage"),Spells.Description(20154,20,true,Unknown).Contains(TEXT("? Holy damage")));
    TestTrue(TEXT("Periodic Fireball aura uses the tick effect while the spell shows the rolled direct damage range"),Spells.Description(133,1,true).Contains(TEXT("1 Fire damage every 2 seconds")) && Spells.Description(133,1).Contains(TEXT("14 to 22 Fire damage")));
    TestTrue(TEXT("Duration inside Volley's arithmetic remains numeric"),Spells.Description(1510,40).Contains(TEXT("1.00 second")));
    const auto* Devotion=Spells.GetById(465);
    TestTrue(TEXT("Permanent Devotion Aura has a radius and no finite duration"),Devotion && Spells.Duration(Devotion->DurationIndex)<0 && Spells.Description(465,20).Contains(TEXT("40 yards")));
    FHudFixture F; TStrongObjectPtr<UWowConnectionManager> C(NewObject<UWowConnectionManager>()); auto& H=C->PacketHandler;
    F.Context.ConnectionManager=C.Get(); F.Context.EntityManager=&H.EntityManager; H.EntityManager.LocalPlayerGuid=1;
    H.EntityManager.PromoteToTyped(1,WowTypeMask::PLAYER|WowTypeMask::UNIT).SetField(UnitField::HEALTH,100);
    const uint64 Victim=0xf130000005000001ULL; H.EntityManager.PromoteToTyped(Victim,WowTypeMask::UNIT).SetField(UnitField::HEALTH,100);
    TestTrue(TEXT("Create the wrapped spell and aura-time rows of a GameTooltip"),F.Lua.ExecuteString(TEXT(R"LUA(
        CombatTip=CreateFrame('GameTooltip','CombatTip',UIParent)
        CombatTip:SetOwner(UIParent,'ANCHOR_NONE')
        CombatTip:SetPoint('CENTER')
        local icon=CombatTip:CreateTexture('CombatTipQuestBadge','OVERLAY')
        icon:SetTexture(1,1,1); icon:SetSize(9,9); icon:SetPoint('TOPRIGHT',CombatTip,'TOPRIGHT',-4,-4)
        CombatTip:AddLine('Seal of Righteousness')
        CombatTip:AddLine('Melee attacks cause an additional 7 Holy damage. '..string.rep('Spell description. ',12),1,.82,0,true)
        CombatTip:AddLine('30 minutes remaining')
        CombatTip:Show()
    )LUA")));
    F.Frames.RefreshLayout();
    const auto BodyRect=F.Frames.GetRegionRect(TEXT("CombatTipTextLeft2"));
    const auto TimeRect=F.Frames.GetRegionRect(TEXT("CombatTipTextLeft3"));
    const auto TipRect=F.Frames.GetLayoutRect(F.Frames.FindFrame(TEXT("CombatTip")));
    TestTrue(TEXT("Wrapped tooltip reserves more than one line before the aura timer"),
        TimeRect.W>0 && BodyRect.W>=2*TimeRect.W && BodyRect.Y+BodyRect.W<=TimeRect.Y+.01 &&
        TimeRect.Y+TimeRect.W+4<=TipRect.Y+TipRect.W);
    const auto BadgeRect=F.Frames.GetRegionRect(TEXT("CombatTipQuestBadge"));
    TestTrue(TEXT("A tooltip addon's own texture keeps its anchor after the native rows resize"),
        FMath::IsNearlyEqual(BadgeRect.X+BadgeRect.Z,TipRect.X+TipRect.Z-4,.01));
    H.PlayerNameCache.Add(1,TEXT("Main")); H.CreatureNameCache.Add(5,TEXT("Wolf"));
    H.OnResolveCombatFlags.BindLambda([&](uint64 Id){return WowLuaApi::CombatLogFlags(&F.Context,Id);});
    H.OnCombatLog.BindLambda([&](const FWowCombatEntry& E){FWowCombatLogUi::Dispatch(F.Lua.GetState(),E);});
    TestTrue(TEXT("Install typed event listener"),F.Lua.ExecuteString(TEXT(R"LUA(
        Rows={}; Listener=CreateFrame('Frame'); Listener:RegisterEvent('COMBAT_LOG_EVENT_UNFILTERED'); Listener:SetScript('OnEvent',function(self,event,...) table.insert(Rows,{...}) end)
        SPELL_FAILED_MOVING='Localized moving failure'
    )LUA")));
    TArray<uint8> P; const auto U32=[&](uint32 V){P.Append(reinterpret_cast<const uint8*>(&V),4);}; const auto U64=[&](uint64 V){P.Append(reinterpret_cast<const uint8*>(&V),8);}; const auto Float=[&](float V){P.Append(reinterpret_cast<const uint8*>(&V),4);};
    const auto Guid=[&](uint64 V){uint8 Mask=0; TArray<uint8> Bytes; for(int32 I=0;I<8;++I) if(uint8 B=V>>(8*I)) {Mask|=1<<I; Bytes.Add(B);} P.Add(Mask); P.Append(Bytes);};
    const auto Check=[&](const TCHAR* Name,const TCHAR* Lua){return TestTrue(Name,F.Lua.ExecuteString(Lua));};
    Guid(Victim); Guid(1); U32(139); U32(2); U32(3); U32(20); U32(0); U32(2); U32(3); U32(4); P.Add(1); U32(8); U32(40); U32(5); U32(2); P.Add(0);
    auto Truncated=P; Truncated.Pop(); H.HandlePacket(0x24E,Truncated); TestEqual(TEXT("Partial multi-effect periodic packet publishes no rows"),H.CombatHistory.Num(),0);
    H.HandlePacket(0x24E,P);
    Check(TEXT("Periodic damage and heal suffixes retain exact order/types"),TEXT("assert(#Rows==2 and Rows[1][2]=='SPELL_PERIODIC_DAMAGE' and Rows[1][12]==20 and Rows[1][15]==4 and Rows[1][17]==3 and Rows[1][18]==1); assert(Rows[2][2]=='SPELL_PERIODIC_HEAL' and Rows[2][12]==40 and Rows[2][13]==5 and Rows[2][14]==2 and Rows[2][15]==nil)"));
    P.Reset(); Guid(1); Guid(1); U32(78); U32(1); U32(150); H.HandlePacket(0x151,P);
    Check(TEXT("Rage uses client power display units"),TEXT("assert(Rows[3][2]=='SPELL_ENERGIZE' and Rows[3][12]==15 and Rows[3][13]==1)"));
    P.Reset(); Guid(1); U32(1766); U32(2); U32(68); U32(1); Guid(Victim); U32(133); U32(8); U32(1); Guid(Victim); U32(23); U32(0); Float(.5f);
    Truncated=P; Truncated.Pop(); H.HandlePacket(0x24C,Truncated); TestEqual(TEXT("Partial later execute effect does not publish an earlier interrupt"),H.CombatHistory.Num(),3);
    H.HandlePacket(0x24C,P);
    Check(TEXT("Interrupt carries the interrupted spell and leech carries integral gain"),TEXT("assert(Rows[4][2]=='SPELL_INTERRUPT' and Rows[4][12]==133 and type(Rows[4][13])=='string' and Rows[4][14]==4); assert(Rows[5][2]=='SPELL_LEECH' and Rows[5][12]==23 and Rows[5][13]==0 and Rows[5][14]==11)"));
    P.Reset(); Guid(Victim); Guid(1); U32(527); P.Add(0); U32(1); U32(139); P.Add(0); H.HandlePacket(0x27B,P); H.HandlePacket(0x333,P); H.HandlePacket(0x14F,P);
    Check(TEXT("Dispel/steal/break use different spell prefixes and original aura suffix"),TEXT("assert(Rows[6][2]=='SPELL_DISPEL' and Rows[6][9]==527 and Rows[6][12]==139 and Rows[6][15]=='BUFF'); assert(Rows[7][2]=='SPELL_STOLEN'); assert(Rows[8][2]=='SPELL_AURA_BROKEN_SPELL' and Rows[8][9]==139 and Rows[8][12]==527 and Rows[8][15]=='BUFF')"));
    P.Reset(); U64(1); U64(Victim); U32(527); U32(139); H.HandlePacket(0x262,P);
    P.Reset(); U32(78); U64(1); P.Add(0); U32(1); U64(Victim); P.Add(10); H.HandlePacket(0x24B,P);
    Check(TEXT("Failed dispels and shield misses have correct typed suffixes"),TEXT("assert(Rows[9][2]=='SPELL_DISPEL_FAILED' and Rows[9][12]==139); assert(Rows[10][2]=='DAMAGE_SHIELD_MISSED' and Rows[10][12]=='ABSORB' and Rows[10][13]==0)"));
    P.Reset(); U64(1); U64(Victim); U32(78); U32(25); U32(3); U32(1); H.HandlePacket(0x24F,P);
    P.Reset(); U64(1); U64(Victim); H.HandlePacket(0x1F5,P); U32(78); H.HandlePacket(0x32F,P);
    Check(TEXT("Shield, party kill and instant-kill preserve full GUIDs"),TEXT("assert(Rows[11][2]=='DAMAGE_SHIELD' and Rows[11][12]==25 and Rows[11][13]==3); assert(Rows[12][2]=='PARTY_KILL' and Rows[13][2]=='SPELL_INSTAKILL'); assert(Rows[13][6]=='0xF130000005000001')"));
    P.Reset(); Guid(1); Guid(1); P.Add(7); U32(133); U32(0); U32(2000); U32(2); Guid(Victim); H.HandlePacket(WowOpcode::SMSG_SPELL_START,P);
    Check(TEXT("Cast start has no fabricated destination"),TEXT("assert(Rows[14][2]=='SPELL_CAST_START' and Rows[14][6]=='0x0000000000000000')"));
    P.Reset(); Guid(1); Guid(1); P.Add(8); U32(78); U32(0); U32(123); P.Add(1); U64(Victim); P.Add(1); U64(Victim); P.Add(11); P.Add(2); U32(2); Guid(Victim);
    Truncated=P; Truncated.Pop(); H.HandlePacket(WowOpcode::SMSG_SPELL_GO,Truncated); TestEqual(TEXT("Truncated target block does not emit success/miss"),H.CombatHistory.Num(),14);
    H.HandlePacket(WowOpcode::SMSG_SPELL_GO,P);
    Check(TEXT("Spell-go hit/miss arrays contain full GUIDs, including the reflected result"),TEXT("assert(Rows[15][2]=='SPELL_CAST_SUCCESS' and Rows[15][6]=='0xF130000005000001'); assert(Rows[16][2]=='SPELL_MISSED' and Rows[16][12]=='REFLECT'); assert(Rows[17][2]=='SPELL_MISSED' and Rows[17][6]=='0x0000000000000001' and Rows[17][12]=='RESIST')"));
    P.Reset(); P.Add(8); U32(78); P.Add(51); H.HandlePacket(0x130,P);
    Check(TEXT("Local cast rejection localizes the original failure token"),TEXT("assert(Rows[18][2]=='SPELL_CAST_FAILED' and Rows[18][12]=='Localized moving failure')"));
    Check(TEXT("Spell filters, reverse indices and unfiltered traversal match original API"),TEXT("CombatLogResetFilter(); CombatLogAddFilter(nil,nil,nil,133); assert(CombatLogGetNumEntries()==1 and CombatLogGetNumEntries(0)==1); assert(CombatLogSetCurrentEntry(1)==1 and select(2,CombatLogGetCurrentEntry())=='SPELL_CAST_START'); assert(CombatLogSetCurrentEntry(-1,true)==1 and select(2,CombatLogGetCurrentEntry())=='SPELL_MISSED'); assert(CombatLogAdvanceEntry(1,true) and select(2,CombatLogGetCurrentEntry())=='SPELL_CAST_FAILED'); assert(not CombatLogAdvanceEntry(1,true)); CombatLogResetFilter(); CombatLogAddFilter(nil,nil,nil,GetSpellInfo(133)); assert(CombatLogGetNumEntries()==1); assert(not pcall(CombatLogAddFilter,nil,1,nil)); CombatLogResetFilter()"));
    const uint32 OldFlags=H.CombatHistory.Find(1)->DestinationFlags;
    H.EntityManager.Find(Victim)->SetField(UnitField::SUMMONEDBY,1);
    TestTrue(TEXT("Historical affiliation is captured at receipt"),H.CombatHistory.Find(1)->FlagsCaptured && H.CombatHistory.Find(1)->DestinationFlags==OldFlags && OldFlags!=WowLuaApi::CombatLogFlags(&F.Context,Victim));
    H.CombatHistory.Reset(); Check(TEXT("Reset listener for aura transactions"),TEXT("Rows={}"));
    const auto Aura=[&](uint8 Charges){P.Reset(); Guid(1); P.Add(0); U32(7386); P.Add(0xA8); P.Add(20); P.Add(Charges); U32(30000); U32(30000);};
    Aura(1); H.HandlePacket(WowOpcode::SMSG_AURA_UPDATE,P); Aura(3); H.HandlePacket(WowOpcode::SMSG_AURA_UPDATE,P); Aura(2); H.HandlePacket(WowOpcode::SMSG_AURA_UPDATE,P);
    Check(TEXT("Aura application and stack changes expose correct names and counts"),TEXT("assert(#Rows==3 and Rows[1][2]=='SPELL_AURA_APPLIED' and Rows[1][12]=='DEBUFF'); assert(Rows[2][2]=='SPELL_AURA_APPLIED_DOSE' and Rows[2][13]==3); assert(Rows[3][2]=='SPELL_AURA_REMOVED_DOSE' and Rows[3][13]==2)"));
    P.Reset(); Guid(1); P.Add(0); U32(0); P.Add(1); U32(139); P.Add(0x20); // complete removal followed by a partial second aura
    H.HandlePacket(WowOpcode::SMSG_AURA_UPDATE_ALL,P);
    TestTrue(TEXT("Partial all-aura snapshot preserves previous entries and history"),H.EntityManager.Find(1)->Auras[0].SpellId==7386 && H.CombatHistory.Num()==3);
    P.Reset(); Guid(1); P.Add(0); U32(0); H.HandlePacket(WowOpcode::SMSG_AURA_UPDATE,P);
    Check(TEXT("Aura removal references the old caster/spell"),TEXT("assert(Rows[4][2]=='SPELL_AURA_REMOVED' and Rows[4][9]==7386 and Rows[4][12]=='DEBUFF')"));
    P.Reset(); Guid(Victim); Guid(1); Guid(0); U32(30); U32(133); H.HandlePacket(0x32,P);
    P.Reset(); Guid(Victim); Guid(1); Guid(0); U32(uint32(-20)); U32(133); H.HandlePacket(0x32,P);
    Check(TEXT("Destructible-building damage and healing have distinct suffixes"),TEXT("assert(Rows[5][2]=='SPELL_BUILDING_DAMAGE' and Rows[5][12]==30 and Rows[5][14]==4); assert(Rows[6][2]=='SPELL_BUILDING_HEAL' and Rows[6][12]==20 and Rows[6][15]==nil)"));
    auto* Dying=H.EntityManager.Find(Victim); Dying->Entry=5; H.CreatureTypes.Add(5,13);
    P.Reset(); U32(1); P.Add(0); Guid(Victim); P.Add(1); U32(1u<<UnitField::HEALTH); U32(0); H.HandlePacket(WowOpcode::SMSG_UPDATE_OBJECT,P);
    Check(TEXT("Gas-cloud death uses the original dissipation event"),TEXT("assert(Rows[7][2]=='UNIT_DISSIPATES')"));
    H.CreatureTypes.Remove(5); Dying->SetField(UnitField::HEALTH,100); Dying->SetField(UnitField::CREATED_BY_SPELL,2484); H.HandlePacket(WowOpcode::SMSG_UPDATE_OBJECT,P);
    Check(TEXT("SummonProperties totem slots identify destroyed units"),TEXT("assert(Rows[8][2]=='UNIT_DESTROYED')"));
    uint32 Enchant=0; for(uint32 I=1;I<5000 && !Enchant;++I) if(const auto* E=Dbc.ItemUi().Enchant(I); E && !E->Name.IsEmpty() && !(E->Flags&2)) Enchant=I;
    TestTrue(TEXT("Client contains visible enchantment metadata"),Enchant!=0); FWowItemTemplate Template; Template.Name=TEXT("Shield"); H.ItemTemplates.Add(2211,Template);
    P.Reset(); Guid(1); Guid(0); U32(2211); U32(Enchant); H.HandlePacket(0x1D7,P);
    Check(TEXT("Enchantment removal uses names/item fields without a spell prefix"),TEXT("assert(Rows[9][2]=='ENCHANT_REMOVED' and type(Rows[9][9])=='string' and Rows[9][10]==2211 and Rows[9][11]=='Shield')"));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudCombatHistory,"WowUnreal.Hud.CombatHistory",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudCombatHistory::RunTest(const FString&)
{
    FHudFixture F;
    TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    F.Context.ConnectionManager=Connection.Get(); auto& H=Connection->PacketHandler;
    F.Context.EntityManager=&H.EntityManager; H.EntityManager.LocalPlayerGuid=1;
    H.EntityManager.PromoteToTyped(1,WowTypeMask::PLAYER|WowTypeMask::UNIT);
    const uint64 Victim=0xf130000005000001ULL;
    auto& Unit=H.EntityManager.PromoteToTyped(Victim,WowTypeMask::UNIT); Unit.Entry=5;
    H.PlayerNameCache.Add(1,TEXT("Player")); H.CreatureNameCache.Add(5,TEXT("Wolf"));
    H.OnCombatLog.BindLambda([&](const FWowCombatEntry& E) { FWowCombatLogUi::Dispatch(F.Lua.GetState(),E); });
    TestTrue(TEXT("Combat listeners initialize"),F.Lua.ExecuteString(TEXT(R"LUA(
        CombatRows={}; CombatFiltered=0; CombatListener=CreateFrame('Frame');
        CombatListener:RegisterEvent('COMBAT_LOG_EVENT'); CombatListener:RegisterEvent('COMBAT_LOG_EVENT_UNFILTERED')
        CombatListener:SetScript('OnEvent',function(self,event,...)
            if event=='COMBAT_LOG_EVENT' then CombatFiltered=CombatFiltered+1 else
                local row={...}; CombatRows[#CombatRows+1]=row
                assert(type(row[1])=='number' and type(row[5])=='number')
                assert(select(2,CombatLogGetCurrentEventInfo())==row[2])
            end
        end)
        CombatLogResetFilter()
    )LUA")));
    TArray<uint8> Packet;
    const auto U32=[&](uint32 Value) { Packet.Append(reinterpret_cast<const uint8*>(&Value),4); };
    const auto Float=[&](float Value) { Packet.Append(reinterpret_cast<const uint8*>(&Value),4); };
    const auto Guid=[&](uint64 Value) { uint8 Mask=0; TArray<uint8> Bytes; for(int I=0;I<8;++I) if(uint8 Byte=Value>>(8*I)) { Mask|=1<<I; Bytes.Add(Byte); } Packet.Add(Mask); Packet.Append(Bytes); };
    U32(0x2340); Guid(1); Guid(Victim); U32(75); U32(0); Packet.Add(2);
    U32(1); Float(50); U32(50); U32(4); Float(25); U32(25);
    U32(3); U32(2); U32(4); U32(1); Packet.Add(1); U32(0); U32(0); U32(8);
    H.HandlePacket(WowOpcode::SMSG_ATTACKERSTATEUPDATE,Packet);
    TestTrue(TEXT("Melee packet retains all WotLK damage schools and conditional fields"),F.Lua.ExecuteString(TEXT(R"LUA(
        local e=CombatRows[1]; assert(#CombatRows==1 and e[2]=='SWING_DAMAGE')
        assert(e[3]=='0x0000000000000001' and e[4]=='Player' and e[7]=='Wolf')
        assert(e[9]==75 and e[10]==0 and e[11]==5 and e[12]==5 and e[13]==8 and e[14]==5 and e[15]==1 and e[16]==nil)
    )LUA")));
    Packet.Pop(); H.HandlePacket(WowOpcode::SMSG_ATTACKERSTATEUPDATE,Packet);
    TestEqual(TEXT("Truncated conditional melee payload does not enter history"),H.CombatHistory.Num(),1);
    const uint64 NpcOwner=0xf130000006000001ULL;
    Unit.Fields.Add(UnitField::SUMMONEDBY,uint32(NpcOwner&0xffffffffULL)); Unit.Fields.Add(UnitField::SUMMONEDBY+1,uint32(NpcOwner>>32));
    TestEqual(TEXT("A creature controlled by another NPC retains NPC control flags"),WowLuaApi::CombatLogFlags(&F.Context,Victim)&0x300u,0x200u);
    Packet.Reset(); Guid(Victim); Guid(1); U32(78); U32(31); U32(0); Packet.Add(1); U32(4); U32(2); Packet.Add(0); Packet.Add(0); U32(3); U32(2); Packet.Add(0);
    H.HandlePacket(0x250,Packet);
    Packet.Reset(); Guid(1); Guid(1); U32(2050); U32(60); U32(17); U32(4); Packet.Add(1); Packet.Add(0);
    H.HandlePacket(0x150,Packet);
    TestTrue(TEXT("Spell events retain typed payloads and history filtering terminates"),F.Lua.ExecuteString(TEXT(R"LUA(
        assert(#CombatRows==3 and CombatFiltered==3)
        local d=CombatRows[2]; assert(d[2]=='SPELL_DAMAGE' and d[9]==78 and d[12]==31 and d[15]==2 and d[16]==3 and d[17]==4 and d[18]==1)
        local h=CombatRows[3]; assert(h[2]=='SPELL_HEAL' and h[9]==2050 and h[12]==60 and h[13]==17 and h[14]==4 and h[15]==1)
        CombatLogResetFilter(); CombatLogAddFilter('SPELL_HEAL','0x0000000000000001',nil)
        assert(CombatLogGetNumEntries()==1 and CombatLogGetNumEntries(true)==3)
        CombatLogSetCurrentEntry(0); assert(select(2,CombatLogGetCurrentEntry())=='SPELL_HEAL')
        assert(not CombatLogAdvanceEntry(-1) and CombatLogGetCurrentEntry()==nil)
        CombatLogResetFilter(); CombatLogAddFilter('',nil,nil); assert(CombatLogGetNumEntries()==0)
        CombatLogResetFilter(); CombatLogAddFilter(nil,nil,nil); CombatLogSetCurrentEntry(0)
        local count=0; while CombatLogGetCurrentEntry() do count=count+1; assert(count<=3); if not CombatLogAdvanceEntry(-1) then break end end
        assert(count==3)
        CombatLogClearEntries(); assert(CombatLogGetNumEntries()==0 and CombatLogGetCurrentEntry()==nil)
    )LUA")));
    FWowCombatHistory Ring;
    for(int I=0;I<FWowCombatHistory::Capacity+5;++I) { FWowCombatEntry E; E.Event=TEXT("SWING_DAMAGE"); Ring.Append(MoveTemp(E)); }
    TestTrue(TEXT("Bounded history evicts old serials without aliasing retained entries"),Ring.Num()==FWowCombatHistory::Capacity && !Ring.Find(1) && Ring.Find(Ring.First()) && Ring.Find(Ring.End()-1)->Serial==Ring.End()-1);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudMacroPersistence,"WowUnreal.Hud.MacroPersistence",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudMacroPersistence::RunTest(const FString&)
{
    FHudFixture F;
    FWowSavedVariables::SetIdentity(TEXT("IdleWowAutomation"),TEXT("Offline"),TEXT("MacroFixture"));
    FWowTocData Toc; Toc.SavedVariables.Add(TEXT("MacroRoundTrip"));
    const FString File=FPaths::Combine(FPaths::ProjectSavedDir(),TEXT("WTF/Account/IdleWowAutomation/SavedVariables/MacroRoundTripTest.lua"));
    TestTrue(TEXT("UTF-8 and binary macro data initialize"),F.Lua.ExecuteString(TEXT(R"LUA(
        MacroExpected='Проверка\n/run print("Привет")'..string.char(0,1,31)..'123'
        MacroKey='Имя'..string.char(0)..'0'
        MacroRoundTrip={body=MacroExpected,[MacroKey]=MacroExpected}
    )LUA")));
    FWowSavedVariables::SaveForAddon(F.Lua.GetState(),TEXT("MacroRoundTripTest"),Toc);
    F.Lua.ExecuteString(TEXT("MacroRoundTrip=nil"));
    FWowSavedVariables::LoadForAddon(F.Lua.GetState(),TEXT("MacroRoundTripTest"),Toc);
    TestTrue(TEXT("Macro text and keys retain exact bytes through disk persistence"),F.Lua.ExecuteString(TEXT("assert(MacroRoundTrip.body==MacroExpected and MacroRoundTrip[MacroKey]==MacroExpected)")));
    TestFalse(TEXT("Completed save leaves no temporary file"),IFileManager::Get().FileExists(*(File+TEXT(".tmp"))));
    IFileManager::Get().Delete(*File);
    FWowSavedVariables::SetIdentity(TEXT("WowTestUser"));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudMultiLineEditor,"WowUnreal.Hud.MultiLineEditor",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudMultiLineEditor::RunTest(const FString&)
{
    FHudFixture F;
    const FString Xml=TEXT("<Ui><EditBox name='MacroEditorTest' multiLine='true' letters='255'><Size x='180' y='64'/><Anchors><Anchor point='CENTER'/></Anchors><Scripts><OnCursorChanged>assert(type(x)=='number' and type(y)=='number' and w==width and h==height and h>0); self.cursorOffset=y-10; self.cursorHeight=h; CursorEvents=(CursorEvents or 0)+1</OnCursorChanged><OnTextChanged>assert(self.cursorOffset + self.cursorHeight); TextEvents=(TextEvents or 0)+1</OnTextChanged></Scripts></EditBox></Ui>");
    const FTCHARToUTF8 Utf8(*Xml); TArray<uint8> Bytes; Bytes.Append(reinterpret_cast<const uint8*>(Utf8.Get()),Utf8.Length());
    const auto Parsed=FWowFrameXmlParser::ParseXml(Bytes,TEXT("MacroEditor"));
    if(!TestEqual(TEXT("Multiline edit box parses"),Parsed.Num(),1)) return false;
    const int64 Handle=F.Frames.CreateFrame(Parsed[0].FrameDef);
    TestNotNull(TEXT("XML creates a native multiline editor"),F.Frames.GetMultiLineEditBoxWidget(Handle));
    TestTrue(TEXT("Lua text, cursor placement and insertion operate on real multiline text"),F.Lua.ExecuteString(TEXT(R"LUA(
        assert(MacroEditorTest:IsMultiLine())
        MacroEditorTest:SetText('one\ntwo'); MacroEditorTest:SetCursorPosition(4)
        MacroEditorTest:Insert('M\n')
        assert(MacroEditorTest:GetText()=='one\nM\ntwo' and MacroEditorTest:GetCursorPosition()==6 and MacroEditorTest:GetNumLetters()==9, string.format('text=%q position=%s letters=%s',MacroEditorTest:GetText(),MacroEditorTest:GetCursorPosition(),MacroEditorTest:GetNumLetters()))
    )LUA")));
    F.Frames.TickWidgetEvents();
    TestTrue(TEXT("Measured cursor notifications precede the text-change handler"),F.Lua.ExecuteString(TEXT("assert(CursorEvents>0 and TextEvents==1)")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUiIncrementalGc,"WowUnreal.Performance.UiTransientMemory",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FUiIncrementalGc::RunTest(const FString&)
{
    FHudFixture F;
    F.Lua.SetMemoryLimit(16*1024*1024);
    TestTrue(TEXT("Transient allocation handler loads"),F.Lua.ExecuteString(TEXT(R"LUA(
        BudgetTicks=0
        BudgetFrame=CreateFrame('Frame','BudgetFrame',UIParent)
        BudgetFrame:SetSize(32,32)
        BudgetFrame:SetPoint('CENTER',UIParent,'CENTER',0,0)
        BudgetFrame:SetScript('OnUpdate',function(self,elapsed)
            BudgetTicks=BudgetTicks+1
            local transient={}
            for i=1,1024 do transient[i]=string.rep('x',64)..i..':'..BudgetTicks end
            self.lastValue=transient[1024]
        end)
    )LUA")));
    F.Frames.RefreshLayout();
    TestTrue(TEXT("Allocation handler is attached to a drawn frame"),F.Frames.IsFrameDrawn(F.Frames.FindFrame(TEXT("BudgetFrame"))));
    SIZE_T Peak=0;
    for (int32 I=0; I<180; ++I)
    {
        F.Events.TickOnUpdate(1.f/60);
        Peak=FMath::Max(Peak,F.Lua.GetMemoryUsage());
    }
    TestTrue(TEXT("All callbacks run without dropping updates or exceeding the sandbox"),F.Lua.ExecuteString(TEXT("assert(BudgetTicks==180); assert(BudgetFrame.lastValue==string.rep('x',64)..'1024:180')")));
    TestTrue(TEXT("Incremental collection bounds transient memory"),Peak<F.Lua.GetMemoryLimit()*9/10);
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUiRetainedGc,"WowUnreal.Performance.UiRetainedHeap",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FUiRetainedGc::RunTest(const FString&)
{
    FHudFixture F; F.Lua.SetMemoryLimit(32*1024*1024);
    if(!TestTrue(TEXT("A large retained addon table fits inside the hard sandbox limit"),F.Lua.ExecuteString(TEXT("Retained={}; for i=1,22000 do Retained[i]=string.rep('x',1000)..i end")))) return false;
    TestTrue(TEXT("Crossing the soft threshold triggers a pressure collection"),F.Lua.CollectGarbageIfNeeded(.60));
    for(int32 I=0;I<32;++I) TestFalse(TEXT("An unchanged live heap does not trigger a full collection on every callback"),F.Lua.CollectGarbageIfNeeded(.60));
    TestTrue(TEXT("Retained addon state is preserved with hard-limit headroom"),F.Lua.ExecuteString(TEXT("assert(#Retained==22000 and #Retained[22000]==1005)")) && F.Lua.GetMemoryUsage()<F.Lua.GetMemoryLimit()*9/10);
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudXmlTextureDefaults,"WowUnreal.Hud.XmlTextureDefaults",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudXmlTextureDefaults::RunTest(const FString&)
{
    FHudFixture F;
    const char* Xml=R"XML(<Ui><Texture name="UnanchoredTextureTemplate" virtual="true"><Size x="32" y="16"/></Texture>
      <Texture name="SolidTextureTemplate" virtual="true"><Color r="0" g="0" b="0" a="0.93"/></Texture>
      <Frame name="DefaultTextureOwner"><Size x="172" y="96"/><Anchors><Anchor point="CENTER"/></Anchors><Layers><Layer>
       <Texture name="$parentFill" inherits="UnanchoredTextureTemplate"/>
       <Texture name="$parentAnchored" inherits="UnanchoredTextureTemplate"><Anchors><Anchor point="BOTTOMRIGHT"/></Anchors></Texture>
       <Texture name="$parentBlack" inherits="SolidTextureTemplate"/>
       <Texture name="$parentWhite" inherits="SolidTextureTemplate"><Color r="1" g="1" b="1" a="1"/></Texture>
       <Texture name="$parentDim" inherits="SolidTextureTemplate" alpha="0.25"/>
      </Layer></Layers></Frame></Ui>)XML";
    TArray<uint8> Bytes; Bytes.Append(reinterpret_cast<const uint8*>(Xml),FCStringAnsi::Strlen(Xml));
    const auto Parsed=FWowFrameXmlParser::ParseXml(Bytes,TEXT("XmlTextureDefaults"));
    for(const auto& D:Parsed) if(D.Type==FWowXmlDirective::EType::Texture) F.Frames.LoadTextureDefinition(D.TextureDef,D.TextureParent); else F.Frames.CreateFrame(D.FrameDef);
    F.Frames.RefreshLayout();
    const auto* Fill=Cast<UCanvasPanelSlot>(F.Frames.GetNamedTexture(TEXT("DefaultTextureOwnerFill"))->Slot);
    const auto* Anchored=Cast<UCanvasPanelSlot>(F.Frames.GetNamedTexture(TEXT("DefaultTextureOwnerAnchored"))->Slot);
    TestTrue(TEXT("XML PostLoad defaults stretch even explicitly sized unanchored textures"),Fill && Fill->GetAnchors().Maximum==FVector2D(1,1));
    TestTrue(TEXT("Explicit child anchors override the default of an inherited template"),Anchored && Anchored->GetAnchors().Maximum==FVector2D(0,0) && Anchored->GetSize()==FVector2D(32,16));
    const auto* Black=F.Frames.GetNamedTexture(TEXT("DefaultTextureOwnerBlack"));
    const auto* White=F.Frames.GetNamedTexture(TEXT("DefaultTextureOwnerWhite"));
    TestTrue(TEXT("A color-only XML texture renders its inherited opaque mask"),Black && Black->GetBrush().DrawAs==ESlateBrushDrawType::Box && Black->GetRenderOpacity()==1 && Black->GetColorAndOpacity().Equals(FLinearColor(0,0,0,.93f)));
    TestTrue(TEXT("An explicit white color overrides an inherited solid color"),White && White->GetColorAndOpacity()==FLinearColor::White);
    TestTrue(TEXT("An empty texture without Color remains invisible"),F.Frames.GetNamedTexture(TEXT("DefaultTextureOwnerFill"))->GetRenderOpacity()==0);
    TestTrue(TEXT("Region alpha is separate from the XML color's alpha"),F.Frames.GetNamedTexture(TEXT("DefaultTextureOwnerDim"))->GetRenderOpacity()==.25f && F.Frames.GetNamedTexture(TEXT("DefaultTextureOwnerDim"))->GetColorAndOpacity().A==.93f);
    TestTrue(TEXT("Hover handlers enable frames while an explicit mouse override is respected"),F.Lua.ExecuteString(TEXT("HoverFrame=CreateFrame('Frame','HoverFrame',UIParent); assert(not HoverFrame:IsMouseEnabled()); HoverFrame:SetScript('OnEnter',function() end); assert(HoverFrame:IsMouseEnabled()); HoverFrame:EnableMouse(false); assert(not HoverFrame:IsMouseEnabled()); HoverFrame:SetScript('OnLeave',function() end); assert(not HoverFrame:IsMouseEnabled()); DefaultTextureOwnerDim:SetAlpha(.4); DefaultTextureOwnerDim:SetTexture(1,1,1); assert(math.abs(DefaultTextureOwnerDim:GetAlpha()-.4)<.001)")));
    TestTrue(TEXT("Lua-created regions still require their own anchors"),F.Lua.ExecuteString(TEXT("LocalTexture=DefaultTextureOwner:CreateTexture('LocalTexture'); LocalTexture:SetSize(32,16); assert(not LocalTexture:IsVisible() and LocalTexture:GetNumPoints()==0)")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudFrameCharacterInput,"WowUnreal.Hud.FrameCharacterInput",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudFrameCharacterInput::RunTest(const FString&)
{
    FHudFixture F;
    TestTrue(TEXT("Create keyboard-enabled character handlers"),F.Lua.ExecuteString(TEXT(R"LUA(
        CharLow=CreateFrame('Frame','CharLow',UIParent); CharLow:SetSize(100,100); CharLow:SetPoint('CENTER'); CharLow:EnableKeyboard(true)
        CharLow:SetScript('OnChar',function(self,text) assert(type(text)=='string'); self.receivedChars=(self.receivedChars or '')..text end)
        CharHigh=CreateFrame('Frame','CharHigh',UIParent); CharHigh:SetSize(100,100); CharHigh:SetPoint('CENTER'); CharHigh:SetFrameStrata('DIALOG'); CharHigh:EnableKeyboard(true)
        CharHigh:SetScript('OnChar',function(self,text) assert(type(text)=='string'); self.receivedChars=(self.receivedChars or '')..text end); CharHigh:Hide()
    )LUA")));
    TestTrue(TEXT("Visible keyboard frames receive native digits and Unicode"),F.Frames.DispatchCharacter('3') && F.Frames.DispatchCharacter(TCHAR(0x416)));
    TestFalse(TEXT("Control characters remain key events"),F.Frames.DispatchCharacter(TCHAR(10)));
    TestTrue(TEXT("Hidden frames cannot intercept characters"),F.Lua.ExecuteString(TEXT("assert(CharLow.receivedChars=='3Ж' and CharHigh.receivedChars==nil); CharHigh:Show()")));
    TestTrue(TEXT("The top keyboard frame captures characters exclusively"),F.Frames.DispatchCharacter('7') && F.Lua.ExecuteString(TEXT("assert(CharHigh.receivedChars=='7' and CharLow.receivedChars=='3Ж'); CharHigh:EnableKeyboard(false); CharLow:Hide()")));
    TestFalse(TEXT("No character handler consumes input when disabled or hidden"),F.Frames.DispatchCharacter('1'));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudTextureAnimations,"WowUnreal.Hud.TextureAnimations",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudTextureAnimations::RunTest(const FString&)
{
    FHudFixture F;
    const char* Xml=R"XML(<Ui><Texture name="SparkleTemplate" virtual="true"><Size x="13" y="13"/>
      <Animations><AnimationGroup name="$parentMotion" parentKey="motion"><Translation name="$parentTranslate" parentKey="translate" duration="1"/></AnimationGroup></Animations></Texture>
      <Frame name="FrameAnimationTemplate" virtual="true"><Animations><AnimationGroup name="$parentAnimOut" parentKey="animOut"><Alpha parentKey="fade" duration="1" change="-1"><Scripts><OnFinished>self:GetRegionParent():Hide();</OnFinished></Scripts></Alpha></AnimationGroup></Animations></Frame>
      <Frame name="FrameAnimationOwner" inherits="FrameAnimationTemplate"><Size x="100" y="100"/><Anchors><Anchor point="CENTER"/></Anchors></Frame>
      <Frame name="AnimationOwner"><Size x="200" y="200"/><Anchors><Anchor point="CENTER"/></Anchors>
       <Layers><Layer><Texture name="$parentGlow" parentKey="glow" alpha="0"><Size x="50" y="50"/><Anchors><Anchor point="CENTER"/></Anchors><Color/>
        <Animations><AnimationGroup name="$parentPulse" parentKey="pulse"><Alpha duration="1" change="1"/><Scripts><OnFinished>self:GetParent():Hide(); self.finished=true;</OnFinished></Scripts></AnimationGroup></Animations>
       </Texture></Layer></Layers></Frame></Ui>)XML";
    TArray<uint8> Bytes; Bytes.Append(reinterpret_cast<const uint8*>(Xml),FCStringAnsi::Strlen(Xml));
    const auto Parsed=FWowFrameXmlParser::ParseXml(Bytes,TEXT("TextureAnimations"));
    for(const auto& D:Parsed) if(D.Type==FWowXmlDirective::EType::Texture) F.Frames.LoadTextureDefinition(D.TextureDef,D.TextureParent); else F.Frames.CreateFrame(D.FrameDef);
    TestTrue(TEXT("Animation groups retain canonical parents and XML keys"),F.Lua.ExecuteString(TEXT(R"LUA(
        assert(AnimationOwner.glow.pulse:GetParent()==AnimationOwner.glow)
        assert(AnimationOwnerGlowPulse==AnimationOwner.glow.pulse)
        assert(FrameAnimationOwner.animOut==FrameAnimationOwnerAnimOut and FrameAnimationOwner.animOut.fade:GetRegionParent()==FrameAnimationOwner)
        FrameAnimationOwner:Show(); FrameAnimationOwner.animOut:Play()
        AnimationOwner.glow:Show(); AnimationOwner.glow.pulse:Play()
        Particle=AnimationOwner:CreateTexture('Particle','OVERLAY','SparkleTemplate'); Particle:SetPoint('CENTER',AnimationOwner,'CENTER',10,20)
        assert(Particle.motion.translate:GetParent()==Particle.motion)
        Particle.motion.translate:SetOffset(40,60); Particle.motion.translate:Play()
        AnimationButton=CreateFrame('Button','AnimationButton',AnimationOwner); AnimationButton:SetSize(40,40); AnimationButton:SetPoint('CENTER')
        AnimationButton:SetScript('OnEnter',function(self) self.enters=(self.enters or 0)+1 end)
        AnimationButton:SetScript('OnLeave',function(self) self.leaves=(self.leaves or 0)+1 end)
    )LUA")));
    F.Frames.RefreshLayout(); const auto R=F.Frames.GetLayoutRect(F.Frames.FindFrame(TEXT("AnimationButton"))); const float S=F.Frames.GetScreenScale();
    F.Frames.UpdateMouseHover((R.X+R.Z*.5f)*S,(R.Y+R.W*.5f)*S);
    F.Events.TickOnUpdate(.5f);
    F.Frames.UpdateMouseHover((R.X+R.Z*.5f)*S,(R.Y+R.W*.5f)*S);
    TestTrue(TEXT("Alpha and translation progress using elapsed time"),F.Lua.ExecuteString(TEXT(R"LUA(
        assert(math.abs(AnimationOwner.glow:GetAlpha()-.5)<.001 and Particle.motion:IsPlaying())
        assert(math.abs(FrameAnimationOwner:GetAlpha()-.5)<.001 and FrameAnimationOwner.animOut:IsPlaying())
        assert(AnimationButton.enters==1 and not AnimationButton.leaves)
        local _,_,_,x,y=Particle:GetPoint(); assert(math.abs(x-30)<.001 and math.abs(y-50)<.001)
    )LUA")));
    F.Events.TickOnUpdate(.6f);
    TestTrue(TEXT("Completion restores base transform and invokes the texture handler"),F.Lua.ExecuteString(TEXT(R"LUA(
        assert(not AnimationOwner.glow:IsShown() and AnimationOwner.glow.pulse.finished)
        assert(not FrameAnimationOwner:IsShown() and FrameAnimationOwner.animOut:IsStopped())
        assert(not Particle.motion:IsPlaying()); local _,_,_,x,y=Particle:GetPoint(); assert(x==10 and y==20)
        local g=Particle:CreateAnimationGroup(); local a=g:CreateAnimation('Translation'); a:SetOffset(10,0); a:SetDuration(1)
        g:SetScript('OnStop',function(self) self.stopped=true end); g:Play(); g:Pause(); assert(g:IsPaused()); g:Play(); g:Stop(); assert(g.stopped and g:IsStopped()); g:Play(); Particle:StopAnimating(); assert(g:IsStopped() and select(2,Particle:GetAnimationGroups())==g)
    )LUA")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudRestedExperience,"WowUnreal.Hud.RestedExperience",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudRestedExperience::RunTest(const FString&)
{
    FString DataPath;
    if (!FParse::Value(FCommandLine::Get(),TEXT("wowdata="),DataPath)) { AddError(TEXT("Supply -wowdata=<existing Data>")); return false; }
    FMpqManager Mpq;
    if (!Mpq.Initialize(DataPath) || (!FDbcStore::Get().IsLoaded() && !FDbcStore::Get().LoadAll(Mpq))) return false;
    FHudFixture F;
    FWowEntityManager Entities;
    F.Context.EntityManager=&Entities;
    TArray<uint8> Source;
    if (!Mpq.ReadFile(TEXT("Interface\\FrameXML\\MainMenuBar.lua"),Source)) return false;
    Source.Add(0);
    if (!TestTrue(TEXT("Load the original Wrath exhaustion handler"),F.Lua.ExecuteString(UTF8_TO_TCHAR(reinterpret_cast<const char*>(Source.GetData()))))) return false;
    if (!TestTrue(TEXT("Install the XP bar and original world-entry handler"),F.Lua.ExecuteString(TEXT(R"LUA(
        MainMenuExpBar=CreateFrame('StatusBar','MainMenuExpBar',UIParent)
        MainMenuExpBar:SetSize(1024,13)
        MainMenuBarMaxLevelBar=CreateFrame('Frame','MainMenuBarMaxLevelBar',UIParent)
        MainMenuBarMaxLevelBar:Hide()
        ExhaustionTick=CreateFrame('Frame','ExhaustionTick',MainMenuExpBar)
        ExhaustionTickHighlight=ExhaustionTick:CreateTexture()
        ExhaustionLevelFillBar=MainMenuExpBar:CreateTexture()
        RestBarEvents=0
        ExhaustionTick:SetScript('OnEvent',function(self,event,...) ExhaustionTick_OnEvent(self,event,...); RestBarEvents=RestBarEvents+1 end)
        ExhaustionTick_OnLoad(ExhaustionTick)
        function AssertNormalRestBar(calls)
            local id,name,factor=GetRestState()
            local r,g,b=MainMenuExpBar:GetStatusBarColor()
            assert(id==2 and type(name)=='string' and name~='' and factor==1 and not GetXPExhaustion())
            assert(RestBarEvents==calls and not ExhaustionTick:IsShown() and math.abs(r-.58)<.001 and g==0 and math.abs(b-.55)<.001)
        end
    )LUA")))) return false;
    F.Events.FireEvent(TEXT("PLAYER_ENTERING_WORLD"));
    TestTrue(TEXT("Wrath initializes a normal bar before the player object arrives"),F.Lua.ExecuteString(TEXT("AssertNormalRestBar(1)")));

    Entities.LocalPlayerGuid=1;
    auto& Player=Entities.PromoteToTyped(1,WowTypeMask::OBJECT|WowTypeMask::UNIT|WowTypeMask::PLAYER);
    Player.SetField(PlayerField::NEXT_LEVEL_XP,400);
    F.Events.FireEvent(TEXT("PLAYER_ENTERING_WORLD"));
    TestTrue(TEXT("Wrath initializes the same bar while the rest-state byte is still zero"),F.Lua.ExecuteString(TEXT("AssertNormalRestBar(2)")));
    Player.SetField(PlayerField::BYTES_2,2u<<24);
    TestTrue(TEXT("Observe exhaustion changes from the player fields"),F.Lua.ExecuteString(TEXT("RestWatch=CreateFrame('Frame'); RestWatch.count=0; RestWatch:RegisterEvent('UPDATE_EXHAUSTION'); RestWatch:SetScript('OnEvent',function(self,event,unit) self.count=self.count+1; self.unit=unit end)")));
    WowLuaApi::UpdateCharacterStats(F.Lua.GetState());
    TestTrue(TEXT("Normal state uses the unbonused bar and no exhaustion tick"),F.Lua.ExecuteString(TEXT("local id,name,factor=GetRestState(); assert(id==2 and type(name)=='string' and name~='' and factor==1 and GetXPExhaustion()==nil and RestWatch.count==1 and RestWatch.unit==nil)")));
    Player.SetField(PlayerField::BYTES_2,1u<<24);
    Player.SetField(PlayerField::REST_STATE_EXPERIENCE,45);
    WowLuaApi::UpdateCharacterStats(F.Lua.GetState());
    TestTrue(TEXT("Rested pool uses the multiplier from Exhaustion.dbc"),F.Lua.ExecuteString(TEXT("local id,name,factor=GetRestState(); assert(id==1 and type(name)=='string' and name~='' and factor==2 and GetXPExhaustion()==90 and RestWatch.count==2 and RestWatch.unit==nil)")));
    Player.SetField(PlayerField::REST_STATE_EXPERIENCE,22);
    WowLuaApi::UpdateCharacterStats(F.Lua.GetState());
    Player.SetField(PlayerField::BYTES_2,(1u<<24)|(7u<<16));
    WowLuaApi::UpdateCharacterStats(F.Lua.GetState());
    TestTrue(TEXT("Rested pool updates carry player; unrelated bytes do not change rest"),F.Lua.ExecuteString(TEXT("assert(GetXPExhaustion()==44 and RestWatch.count==3 and RestWatch.unit=='player')")));
    Player.SetField(PlayerField::BYTES_2,6u<<24);
    WowLuaApi::UpdateCharacterStats(F.Lua.GetState());
    TestTrue(TEXT("Recruit-a-friend uses its own DBC row with no rested pool"),F.Lua.ExecuteString(TEXT("local id,_,factor=GetRestState(); assert(id==6 and factor==2 and GetXPExhaustion()==nil)")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudRestingState, "WowUnreal.Hud.RestingState",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FHudRestingState::RunTest(const FString&)
{
    FString DataPath;
    if (!FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath))
    {
        AddError(TEXT("Supply -wowdata=<existing Data>"));
        return false;
    }
    FMpqManager Mpq;
    if (!Mpq.Initialize(DataPath)) return false;
    FWowEntityManager Entities;
    FHudFixture F;
    F.Context.EntityManager = &Entities;
    for (const TCHAR* Path : {TEXT("Interface\\FrameXML\\UnitFrame.lua"), TEXT("Interface\\FrameXML\\PlayerFrame.lua")})
    {
        TArray<uint8> Script;
        if (!TestTrue(Path, Mpq.ReadFile(Path, Script))) return false;
        Script.Add(0);
        if (!TestTrue(Path, F.Lua.ExecuteString(UTF8_TO_TCHAR(
            reinterpret_cast<const char*>(Script.GetData()))))) return false;
    }
    if (!TestTrue(TEXT("Bind the original portrait handler to the resting event"), F.Lua.ExecuteString(TEXT(R"LUA(
        PlayerFrame = CreateFrame("Frame", "PlayerFrame", UIParent)
        PlayerFrame.unit = "player"
        for _, name in ipairs({"PlayerStatusTexture", "PlayerRestIcon", "PlayerAttackIcon",
            "PlayerRestGlow", "PlayerAttackGlow", "PlayerStatusGlow", "PlayerAttackBackground"}) do
            PlayerFrame:CreateTexture(name)
        end
        RestingValues = {}
        PlayerFrame:RegisterEvent("PLAYER_UPDATE_RESTING")
        PlayerFrame:SetScript("OnEvent", function(self, event, ...)
            assert(select("#", ...) == 0)
            RestingValues[#RestingValues+1] = IsResting() or false
            PlayerFrame_OnEvent(self, event, ...)
        end)
        PlayerFrame_UpdateStatus()
        assert(select("#", IsResting()) == 1 and IsResting() == nil)
        assert(select("#", GetTimeToWellRested()) == 1 and GetTimeToWellRested() == nil)
        assert(not PlayerRestIcon:IsShown())
    )LUA")))) return false;

    Entities.LocalPlayerGuid = 1;
    auto& Player = Entities.PromoteToTyped(1, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    WowLuaApi::UpdateCharacterStats(F.Lua.GetState());
    Player.SetField(PlayerField::FLAGS, 0x02);
    WowLuaApi::UpdateCharacterStats(F.Lua.GetState());
    TestTrue(TEXT("Being AFK outside an inn never activates the resting portrait"), F.Lua.ExecuteString(
        TEXT("assert(IsResting() == nil and not PlayerRestIcon:IsShown() and #RestingValues == 0)")));

    Player.SetField(PlayerField::FLAGS, 0x22);
    WowLuaApi::UpdateCharacterStats(F.Lua.GetState());
    TestTrue(TEXT("The resting bit enables the stock portrait and emits one event"), F.Lua.ExecuteString(
        TEXT("assert(IsResting() == 1 and PlayerRestIcon:IsShown() and #RestingValues == 1 and RestingValues[1] == 1)")));

    Player.SetField(PlayerField::FLAGS, 0x20);
    WowLuaApi::UpdateCharacterStats(F.Lua.GetState());
    WowLuaApi::UpdateCharacterStats(F.Lua.GetState());
    TestTrue(TEXT("Clearing AFK and reading the same snapshot do not replay the resting event"), F.Lua.ExecuteString(
        TEXT("assert(IsResting() == 1 and PlayerRestIcon:IsShown() and #RestingValues == 1)")));

    Player.SetField(PlayerField::FLAGS, 0x02);
    WowLuaApi::UpdateCharacterStats(F.Lua.GetState());
    TestTrue(TEXT("Leaving a rest area emits one event even if AFK is set"), F.Lua.ExecuteString(
        TEXT("assert(IsResting() == nil and not PlayerRestIcon:IsShown() and #RestingValues == 2 and RestingValues[2] == false)")));

    Player.SetField(PlayerField::FLAGS, 0);
    WowLuaApi::UpdateCharacterStats(F.Lua.GetState());
    TestTrue(TEXT("Clearing the remaining AFK flag does not affect rest"), F.Lua.ExecuteString(
        TEXT("assert(IsResting() == nil and not PlayerRestIcon:IsShown() and #RestingValues == 2 and GetTimeToWellRested() == nil)")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudExperienceLock, "WowUnreal.Hud.ExperienceLock",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FHudExperienceLock::RunTest(const FString&)
{
    FString DataPath;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open the original 12340 UI data"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath) && Mpq.Initialize(DataPath))) return false;
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
    if (!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);
    const auto* Faction = Dbc.Factions().FindByPredicate([](const auto& Entry) { return Entry.Id == 72; });
    if (!TestNotNull(TEXT("Find the original Stormwind faction"), Faction)) return false;

    const TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& Handler = Connection->PacketHandler;
    auto& Entities = Handler.EntityManager;
    FHudFixture F;
    F.Context.ConnectionManager = Connection.Get();
    F.Context.EntityManager = &Entities;
    for (const TCHAR* Name : {TEXT("MainMenuBar.lua"), TEXT("ReputationFrame.lua"), TEXT("TextStatusBar.lua")})
    {
        const FString File = FString(TEXT("Interface\\FrameXML\\")) + Name;
        TArray<uint8> Bytes;
        if (!TestTrue(Name, Mpq.ReadFile(File, Bytes) && F.Lua.ExecuteBuffer(Bytes, File))) return false;
    }
    if (!TestTrue(TEXT("Create the HUD frames and observe XP and resting events"), F.Lua.ExecuteString(TEXT(R"LUA(
        MainMenuBar = CreateFrame("Frame", "MainMenuBar", UIParent)
        MainMenuBarArtFrame = CreateFrame("Frame", "MainMenuBarArtFrame", MainMenuBar)
        MainMenuBarMaxLevelBar = CreateFrame("Frame", "MainMenuBarMaxLevelBar", MainMenuBar)
        MainMenuExpBar = CreateFrame("StatusBar", "MainMenuExpBar", MainMenuBar)
        MainMenuExpBar.lockShow = 0
        local xpText = MainMenuBar:CreateFontString("MainMenuBarExpText")
        -- TextStatusBarText inherits SystemFont_Outline_Small in Fonts.xml.
        xpText:SetFont("Fonts\\FRIZQT__.TTF",10,"OUTLINE")
        SetTextStatusBarText(MainMenuExpBar, xpText)
        ExhaustionTick = CreateFrame("Frame", "ExhaustionTick", MainMenuBar)
        ReputationWatchBar = CreateFrame("Frame", "ReputationWatchBar", MainMenuBar)
        ReputationWatchBar:Hide()
        ReputationWatchStatusBar = CreateFrame("StatusBar", "ReputationWatchStatusBar", ReputationWatchBar)
        ReputationWatchBarOverlayFrame = CreateFrame("Frame", "ReputationWatchBarOverlayFrame", ReputationWatchBar)
        ReputationWatchBarOverlayFrame:CreateFontString("ReputationWatchStatusBarText")
        ReputationWatchStatusBarText:SetFont("Fonts\\FRIZQT__.TTF",10,"OUTLINE")
        for i = 0, 3 do
            ReputationWatchBar:CreateTexture("ReputationWatchBarTexture"..i)
            ReputationWatchBar:CreateTexture("ReputationXPBarTexture"..i)
        end
        ReputationFrame_OnLoad(CreateFrame("Frame"))
        -- The watched bar calls into the full reputation list when visible.
        -- This fixture contains just the bars, without the 15 list rows.
        ReputationFrame_Update = function() end
        UIParent_ManageFramePositions = function() end
        updateContainerFrameAnchors = function() end
        ExperienceEvents, RestingEvents = {}, 0
        local listener = CreateFrame("Frame")
        listener:RegisterEvent("ENABLE_XP_GAIN")
        listener:RegisterEvent("DISABLE_XP_GAIN")
        listener:RegisterEvent("PLAYER_UPDATE_RESTING")
        listener:SetScript("OnEvent", function(_, event, ...)
            assert(select("#", ...) == 0)
            if event == "PLAYER_UPDATE_RESTING" then
                RestingEvents = RestingEvents + 1
            else
                assert(IsXPUserDisabled() == (event == "DISABLE_XP_GAIN"))
                ExperienceEvents[#ExperienceEvents + 1] = event
            end
        end)
        assert(select("#", IsXPUserDisabled()) == 0)
    )LUA")))) return false;

    for (const TCHAR* Name : {TEXT("MainMenuBar.xml"), TEXT("ReputationFrame.xml")})
    {
        const FString File = FString(TEXT("Interface\\FrameXML\\")) + Name;
        TArray<uint8> Bytes;
        if (!TestTrue(Name, Mpq.ReadFile(File, Bytes))) return false;
        for (const auto& Directive : FWowFrameXmlParser::ParseXml(Bytes, File))
        {
            const auto& Def = Directive.FrameDef;
            if (Def.Name == TEXT("ReputationWatchBar"))
                F.Events.CompileFrameScripts(F.Frames.FindFrame(Def.Name), Def);
            if (Def.Name == TEXT("MainMenuBar"))
            {
                if (const auto* ExpBar = Def.Children.FindByPredicate([](const auto& Child) { return Child.Name == TEXT("MainMenuExpBar"); }))
                    F.Events.CompileFrameScripts(F.Frames.FindFrame(ExpBar->Name), *ExpBar);
            }
        }
    }
    if (!TestTrue(TEXT("The stock XML subscribes to XP updates and both lock events"), F.Lua.ExecuteString(TEXT(R"LUA(
        assert(MainMenuExpBar:IsEventRegistered("PLAYER_XP_UPDATE"))
        assert(ReputationWatchBar:IsEventRegistered("ENABLE_XP_GAIN"))
        assert(ReputationWatchBar:IsEventRegistered("DISABLE_XP_GAIN"))
    )LUA")))) return false;

    const auto RefreshHud = [&]
    {
        WowLuaApi::UpdateWatchedFaction(F.Lua.GetState());
        WowLuaApi::UpdateCharacterStats(F.Lua.GetState());
    };
    const auto UpdateField = [&](uint8 Guid, uint16 Index, uint32 Value)
    {
        const uint8 Words = Index / 32 + 1;
        const uint32 Mask = 1u << (Index % 32);
        TArray<uint8> Packet{1, 0, 0, 0, 0, 1, Guid, Words};
        Packet.AddZeroed((Words - 1) * sizeof(uint32));
        Packet.Append(reinterpret_cast<const uint8*>(&Mask), sizeof(Mask));
        Packet.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value));
        Handler.HandlePacket(WowOpcode::SMSG_UPDATE_OBJECT, Packet);
    };

    constexpr uint32 PlayerType = WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER;
    constexpr uint32 Locked = 0x02000000;
    Entities.LocalPlayerGuid = 1;
    auto& Player = Entities.PromoteToTyped(1, PlayerType);
    Player.SetField(UnitField::LEVEL, 20);
    Player.SetField(PlayerField::FLAGS, Locked | WowPlayerFlags::RESTING);
    RefreshHud();
    TestTrue(TEXT("A locked character enters with the stock placeholder and preserves the initial resting event"),
        F.Lua.ExecuteString(TEXT("assert(IsXPUserDisabled() == true and UnitXPMax('player') == 0 and not MainMenuExpBar:IsShown() and MainMenuBarMaxLevelBar:IsShown() and #ExperienceEvents == 0 and RestingEvents == 1)")));

    UpdateField(1, PlayerField::NEXT_LEVEL_XP, 400);
    RefreshHud();
    TestTrue(TEXT("The late XP range reaches the stock bar even while XP is locked"),
        F.Lua.ExecuteString(TEXT("assert(select(2,MainMenuExpBar:GetMinMaxValues()) == 400 and not MainMenuExpBar:IsShown() and #ExperienceEvents == 0)")));

    UpdateField(1, PlayerField::FLAGS, WowPlayerFlags::RESTING);
    RefreshHud();
    TestTrue(TEXT("Unlock restores the normal XP bar and publishes the current flag once"),
        F.Lua.ExecuteString(TEXT("assert(IsXPUserDisabled() == false and MainMenuExpBar:IsShown() and not MainMenuBarMaxLevelBar:IsShown() and #ExperienceEvents == 1 and ExperienceEvents[1] == 'ENABLE_XP_GAIN' and RestingEvents == 1)")));

    Handler.Reputations.SetNum(128);
    UpdateField(1, PlayerField::WATCHED_FACTION_INDEX, Faction->Index);
    RefreshHud();
    Entities.PromoteToTyped(2, PlayerType);
    UpdateField(2, PlayerField::FLAGS, Locked);
    UpdateField(1, PlayerField::FLAGS, WowPlayerFlags::RESTING | WowPlayerFlags::AFK);
    RefreshHud();
    TestTrue(TEXT("A remote lock and a local AFK change leave both stock bars in place"),
        F.Lua.ExecuteString(TEXT("assert(GetWatchedFactionInfo() == 'Stormwind' and ReputationWatchBar:IsShown() and ReputationWatchStatusBar:GetHeight() == 8 and MainMenuExpBar:IsShown() and #ExperienceEvents == 1 and RestingEvents == 1)")));

    UpdateField(1, PlayerField::FLAGS, Locked);
    RefreshHud();
    UpdateField(1, PlayerField::FLAGS, Locked);
    RefreshHud();
    TestTrue(TEXT("A combined lock and leave-rest update replaces the XP bar once"),
        F.Lua.ExecuteString(TEXT("assert(IsXPUserDisabled() == true and not MainMenuExpBar:IsShown() and not MainMenuBarMaxLevelBar:IsShown() and not ExhaustionTick:IsShown() and ReputationWatchStatusBar:GetHeight() == 13 and #ExperienceEvents == 2 and ExperienceEvents[2] == 'DISABLE_XP_GAIN' and RestingEvents == 2)")));

    Entities.LocalPlayerGuid = 3;
    auto& NextPlayer = Entities.PromoteToTyped(3, PlayerType);
    NextPlayer.SetField(UnitField::LEVEL, 6);
    NextPlayer.SetField(PlayerField::NEXT_LEVEL_XP, 400);
    RefreshHud();
    TestTrue(TEXT("A new unlocked GUID gets the correct initial bar without replaying a toggle"),
        F.Lua.ExecuteString(TEXT("assert(IsXPUserDisabled() == false and MainMenuExpBar:IsShown() and not ReputationWatchBar:IsShown() and #ExperienceEvents == 2 and RestingEvents == 2)")));

    // Load the bar at 0/0. A real TextStatusBar hides itself at that point,
    // and changing only the maximum never produces OnValueChanged.
    Entities.LocalPlayerGuid = 4;
    auto& DelayedPlayer = Entities.PromoteToTyped(4, PlayerType);
    DelayedPlayer.SetField(UnitField::LEVEL, 79);
    RefreshHud();
    F.Events.FireEvent(TEXT("UPDATE_FACTION"));
    TestTrue(TEXT("Stock text layout hides the empty range"),
        F.Lua.ExecuteString(TEXT("assert(MainMenuExpBar.TextString and not MainMenuExpBar:IsShown() and UnitXPMax('player') == 0)")));
    UpdateField(4, PlayerField::NEXT_LEVEL_XP, 400);
    RefreshHud();
    TestTrue(TEXT("Late max alone restores an unlocked bar with no synthetic toggle"),
        F.Lua.ExecuteString(TEXT("assert(MainMenuExpBar:IsShown() and MainMenuExpBar:GetValue() == 0 and select(2,MainMenuExpBar:GetMinMaxValues()) == 400 and #ExperienceEvents == 2)")));
    // The controller dispatches the level-up packet separately from the
    // player fields. The stock bar uses its first argument for the cap.
    F.Events.FireEventNumbers(TEXT("PLAYER_LEVEL_UP"), {80., 0., 0., 1., 0., 0., 0., 0., 0.});
    TestTrue(TEXT("The stock bar switches to the cap before the player field update"),
        F.Lua.ExecuteString(TEXT("assert(not MainMenuExpBar:IsShown() and MainMenuBarMaxLevelBar:IsShown() and MainMenuExpBar.pauseUpdates)")));
    UpdateField(4, UnitField::LEVEL, 80);
    UpdateField(4, PlayerField::NEXT_LEVEL_XP, 0);
    RefreshHud();
    UpdateField(4, PlayerField::NEXT_LEVEL_XP, 900);
    RefreshHud();
    TestTrue(TEXT("The stock level cap still takes precedence over a delayed range"),
        F.Lua.ExecuteString(TEXT("assert(not MainMenuExpBar:IsShown() and MainMenuBarMaxLevelBar:IsShown() and #ExperienceEvents == 2)")));
    Entities.LocalPlayerGuid = 5;
    auto& Entering = Entities.PromoteToTyped(5, PlayerType);
    Entering.SetField(UnitField::LEVEL, 6);
    F.Events.FireEvent(TEXT("PLAYER_ENTERING_WORLD"));
    F.Events.FireEvent(TEXT("UPDATE_FACTION"));
    TestTrue(TEXT("The entering player has no XP range and no level cap"),
        F.Lua.ExecuteString(TEXT("assert(not MainMenuExpBar:IsShown() and not MainMenuExpBar.pauseUpdates and UnitXPMax('player') == 0)")));
    UpdateField(5, PlayerField::NEXT_LEVEL_XP, 400);
    RefreshHud();
    TestTrue(TEXT("An XP range arriving between world entry and the first stats poll also shows the bar"),
        F.Lua.ExecuteString(TEXT("assert(MainMenuExpBar:IsShown() and not MainMenuBarMaxLevelBar:IsShown() and #ExperienceEvents == 2)")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudPlayerPresenceFlags, "WowUnreal.Hud.PlayerPresenceFlags",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FHudPlayerPresenceFlags::RunTest(const FString&)
{
    TStrongObjectPtr<UWowConnectionManager> Connection{NewObject<UWowConnectionManager>()};
    auto& Handler = Connection->PacketHandler;
    auto& Entities = Handler.EntityManager;
    FHudFixture F;
    F.Context.ConnectionManager = Connection.Get();
    F.Context.EntityManager = &Entities;
    Entities.LocalPlayerGuid = 1;
    auto& Local = Entities.PromoteToTyped(1, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    auto& Peer = Entities.PromoteToTyped(2, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Connection->SendSetSelection(Peer.Guid);
    Local.SetField(UnitField::FACTIONTEMPLATE, 1);
    Peer.SetField(UnitField::FACTIONTEMPLATE, 1);
    auto& Member = Handler.GroupInfo.Members.Emplace_GetRef();
    Member.Guid = Peer.Guid;
    Handler.GroupInfo.MemberCount = 2;
    auto& Remote = Handler.RemoteGroupMembers.FindOrAdd(Peer.Guid);
    Remote.Status = 0xC1;

    Local.SetField(PlayerField::FLAGS, 0x01);
    Peer.SetField(PlayerField::FLAGS, 0x01);
    TestTrue(TEXT("Group leadership grants neither presence flag, even with cached group flags"), F.Lua.ExecuteString(
        TEXT("assert(UnitIsAFK('player') == nil and UnitIsDND('player') == nil and UnitIsAFK('target') == nil and UnitIsDND('party1') == nil)")));

    Local.SetField(PlayerField::FLAGS, 0x02);
    Peer.SetField(PlayerField::FLAGS, 0x04);
    TestTrue(TEXT("A single AFK or DND bit only sets its own Lua result"), F.Lua.ExecuteString(
        TEXT("assert(UnitIsAFK('player') == 1 and UnitIsDND('player') == nil and UnitIsAFK('target') == nil and UnitIsDND('target') == 1)")));

    Local.SetField(PlayerField::FLAGS, 0x04);
    Peer.SetField(PlayerField::FLAGS, 0x02);
    TestTrue(TEXT("The two bits use the same mapping for self and the nearby player"), F.Lua.ExecuteString(
        TEXT("assert(UnitIsAFK('player') == nil and UnitIsDND('player') == 1 and UnitIsAFK('party1') == 1 and UnitIsDND('party1') == nil)")));

    Local.SetField(PlayerField::FLAGS, 0x06);
    Peer.SetField(PlayerField::FLAGS, 0x06);
    TestTrue(TEXT("Both states can be read independently"), F.Lua.ExecuteString(
        TEXT("assert(UnitIsAFK('player') == 1 and UnitIsDND('player') == 1 and UnitIsAFK('party1') == 1 and UnitIsDND('target') == 1)")));

    Entities.Remove(2);
    Remote.Status = 0x41;
    TestTrue(TEXT("A remote party member uses the AFK bit from party stats"), F.Lua.ExecuteString(
        TEXT("assert(UnitIsAFK('party1') == 1 and UnitIsDND('party1') == nil)")));
    Remote.Status = 0x81;
    TestTrue(TEXT("A remote party member uses the DND bit from party stats"), F.Lua.ExecuteString(
        TEXT("assert(UnitIsAFK('party1') == nil and UnitIsDND('party1') == 1)")));
    Remote.Status = 0xC1;
    TestTrue(TEXT("Remote party stats can represent both and missing units return nil"), F.Lua.ExecuteString(
        TEXT("assert(UnitIsAFK('party1') == 1 and UnitIsDND('party1') == 1 and UnitIsAFK('focus') == nil and UnitIsDND('focus') == nil)")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudAuthoritativeSpellStats,"WowUnreal.Hud.AuthoritativeSpellStats",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudAuthoritativeSpellStats::RunTest(const FString&)
{
    FHudFixture F; TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& E=Connection->PacketHandler.EntityManager; E.LocalPlayerGuid=1;
    auto& P=E.PromoteToTyped(1,WowTypeMask::OBJECT|WowTypeMask::UNIT|WowTypeMask::PLAYER);
    P.SetField(UnitField::BYTES_0,1|(8u<<8)); P.SetField(UnitField::STAT3,999); P.SetField(UnitField::STAT4,888); P.SetField(UnitField::LEVEL,20);
    for(int32 I=0;I<7;++I) { P.SetField(PlayerField::BASE+0x03FF+I,100+I*10); P.SetField(PlayerField::BASE+0x0406+I,uint32(-I*3)); }
    P.SetField(PlayerField::BASE+0x03FF+4,5); P.SetField(PlayerField::BASE+0x0406+4,uint32(-25));
    P.SetField(PlayerField::BASE+0x0414,73);
    const auto FloatField=[&P](uint16 Index,float Value) {uint32 Bits=0; FMemory::Memcpy(&Bits,&Value,sizeof(Bits)); P.SetField(Index,Bits);};
    FloatField(UnitField::BASE+0x0022,3.25f); FloatField(UnitField::BASE+0x0029,.75f);
    F.Context.ConnectionManager=Connection.Get(); F.Context.EntityManager=&E;
    P.SetField(PlayerField::NEXT_LEVEL_XP,400);
    P.SetField(PlayerField::COMBAT_RATING_1, 11);
    P.SetField(PlayerField::COMBAT_RATING_1 + 2, 31);
    P.SetField(PlayerField::COMBAT_RATING_1 + 3, 41);
    P.SetField(PlayerField::COMBAT_RATING_1 + 24, 251);
    TestTrue(TEXT("The original one-based indices distinguish dodge and parry and include both bounds"), F.Lua.ExecuteString(TEXT(
        "assert(GetCombatRating(1)==11 and GetCombatRating(2)==0 and GetCombatRating(3)==31 and GetCombatRating(4)==41 and GetCombatRating(25)==251)")));
    TestTrue(TEXT("All rating functions reject indices outside the original one-based range"), F.Lua.ExecuteString(TEXT(
        "for _,query in ipairs({GetCombatRating,GetCombatRatingBonus,GetMaxCombatRatingBonus}) do for _,index in ipairs({0,26,math.huge}) do assert(not pcall(query,index)) end end")));
    TestTrue(TEXT("Only the three Wrath resilience ratings have a maximum bonus"), F.Lua.ExecuteString(TEXT(R"lua(
        for rating=1,25 do
            local cap=GetMaxCombatRatingBonus(rating)
            if rating>=15 and rating<=17 then assert(math.abs(cap-33)<0.00001)
            else assert(cap==-1) end
        end
    )lua")));
    TestTrue(TEXT("Register actual character-panel event contracts"),F.Lua.ExecuteString(TEXT("StatEvents={}; StatWatcher=CreateFrame('Frame'); for _,event in ipairs({'UNIT_STATS','PLAYER_DAMAGE_DONE_MODS','UNIT_RESISTANCES','COMBAT_RATING_UPDATE','UNIT_ATTACK_SPEED','UNIT_DAMAGE','UNIT_RANGED_ATTACK_POWER','UNIT_RANGEDDAMAGE','UNIT_LEVEL','PLAYER_XP_UPDATE'}) do StatWatcher:RegisterEvent(event) end; StatWatcher:SetScript('OnEvent',function(self,event,unit) assert(event=='COMBAT_RATING_UPDATE' and unit==nil or unit=='player'); StatEvents[event]=(StatEvents[event] or 0)+1 end)")));
    WowLuaApi::UpdateCharacterStats(F.Lua.GetState()); WowLuaApi::UpdateCharacterStats(F.Lua.GetState());
    TestTrue(TEXT("Initial changes publish once and unchanged polling is silent"),F.Lua.ExecuteString(TEXT("assert(StatEvents.UNIT_STATS==1 and StatEvents.PLAYER_DAMAGE_DONE_MODS==1 and StatEvents.UNIT_RESISTANCES==1 and StatEvents.COMBAT_RATING_UPDATE==1)")));
    TestTrue(TEXT("New character has one initial XP bar update"),F.Lua.ExecuteString(TEXT("assert(StatEvents.PLAYER_XP_UPDATE==1 and UnitXP('player')==0 and UnitXPMax('player')==400)")));
    P.SetField(PlayerField::XP,40);
    WowLuaApi::UpdateCharacterStats(F.Lua.GetState());
    TestTrue(TEXT("First XP gain refreshes FrameXML from zero"),F.Lua.ExecuteString(TEXT("assert(StatEvents.PLAYER_XP_UPDATE==2 and UnitXP('player')==40)")));
    P.SetField(PlayerField::XP,0);
    P.SetField(PlayerField::NEXT_LEVEL_XP,900);
    WowLuaApi::UpdateCharacterStats(F.Lua.GetState());
    WowLuaApi::UpdateCharacterStats(F.Lua.GetState());
    TestTrue(TEXT("Level rollover publishes the new XP and range together once"),F.Lua.ExecuteString(TEXT("assert(StatEvents.PLAYER_XP_UPDATE==3 and UnitXP('player')==0 and UnitXPMax('player')==900)")));
    TestTrue(TEXT("School-specific bonuses use signed authoritative fields rather than intellect"),F.Lua.ExecuteString(TEXT("for school=1,7 do local expected=100+(school-1)*7; if school==5 then expected=-20 end; assert(GetSpellBonusDamage(school)==expected) end; assert(GetSpellBonusHealing()==73)")));
    TestTrue(TEXT("Mana regeneration retains both server rates and Wrath rounding behavior"),F.Lua.ExecuteString(TEXT("local normal,casting=GetManaRegen(); assert(math.abs(normal-3.251)<.00001 and math.abs(casting-.751)<.00001)")));
    P.SetField(PlayerField::BASE+0x03FF+2,0); P.SetField(PlayerField::BASE+0x0406+2,0); P.SetField(PlayerField::BASE+0x0414,0);
    WowLuaApi::UpdateCharacterStats(F.Lua.GetState());
    TestTrue(TEXT("Spell changes invalidate the open panel without unrelated stat events"),F.Lua.ExecuteString(TEXT("assert(StatEvents.PLAYER_DAMAGE_DONE_MODS==2 and StatEvents.UNIT_STATS==1)")));
    TestTrue(TEXT("Live field changes and zero bonuses are not replaced by fabricated stat formulas"),F.Lua.ExecuteString(TEXT("assert(GetSpellBonusDamage(3)==0 and GetSpellBonusHealing()==0); assert(not pcall(GetSpellBonusDamage,0) and not pcall(GetSpellBonusDamage,8) and not pcall(GetSpellBonusDamage))")));
    P.SetField(UnitField::BYTES_0,1|(1u<<8)|(1u<<24));
    WowLuaApi::UpdateCharacterStats(F.Lua.GetState());
    TestTrue(TEXT("Non-mana resources do not display a mana-regeneration formula"),F.Lua.ExecuteString(TEXT("local a,b=GetManaRegen(); assert(a==0 and b==0)")));
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsDeferredLoaded())
    {
        FString Path;
        FMpqManager Mpq;
        if (!TestTrue(TEXT("Load the original combat rating game tables"),
            FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Path) && Mpq.Initialize(Path))) return false;
        if (!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
        Dbc.LoadDeferred(Mpq);
    }
    const FName Ratings(TEXT("gtCombatRatings"));
    const FName ClassScalars(TEXT("gtOCTClassCombatRatingScalar"));
    TestTrue(TEXT("Generated IDs are zero-based and explicit IDs preserve their table keys"),
        FMath::IsNearlyEqual(Dbc.StatRatio(Ratings, 0), 0.096154f, 0.000001f) && Dbc.StatRatio(Ratings, 3200) == 0.f
        && Dbc.StatRatio(ClassScalars, 0) == 0.f && Dbc.StatRatio(ClassScalars, 3) == 1.f);
    TestTrue(TEXT("Dodge at level 70 uses original row 269 of the one-float game table"),
        FMath::IsNearlyEqual(Dbc.StatRatio(Ratings, 269), 21.761539f, 0.0001f));
    P.SetField(UnitField::LEVEL, 70);
    P.SetField(PlayerField::COMBAT_RATING_1 + 2, 4);
    TestTrue(TEXT("Four dodge rating converts using the authentic level and class tables"), F.Lua.ExecuteString(TEXT(
        "assert(GetCombatRating(3)==4 and math.abs(GetCombatRatingBonus(3)-0.1838105)<0.00001)")));
    E.LocalPlayerGuid=0;
    WowLuaApi::UpdateCharacterStats(F.Lua.GetState());
    TestTrue(TEXT("Changing identity clears the previous character snapshot"),F.Context.CharacterStatGuid==0 && F.Context.CharacterStatFields.IsEmpty());
    TestTrue(TEXT("No active player has a complete zero-valued API contract"),F.Lua.ExecuteString(TEXT("assert(GetSpellBonusDamage(3)==0 and GetSpellBonusHealing()==0); local a,b=GetManaRegen(); assert(a==0 and b==0)")));
    TestTrue(TEXT("Without a local player valid combat rating queries return zero"), F.Lua.ExecuteString(TEXT(
        "assert(GetCombatRating(1)==0 and GetCombatRating(25)==0 and GetCombatRatingBonus(1)==0 and GetCombatRatingBonus(25)==0)")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudRenderSettings,"WowUnreal.Hud.RenderSettings",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudRenderSettings::RunTest(const FString&)
{
    FHudFixture F;
    auto* Settings=UGameUserSettings::GetGameUserSettings();
    auto* Bloom=IConsoleManager::Get().FindConsoleVariable(TEXT("r.BloomQuality"));
    auto* Shadow=IConsoleManager::Get().FindConsoleVariable(TEXT("r.ShadowQuality"));
    if(!Settings || !Bloom || !Shadow) { AddError(TEXT("Native render settings unavailable")); return false; }
    const int32 PreviousShadow=Settings->GetShadowQuality(),PreviousBloom=Bloom->GetInt();
    auto* World=UWorld::CreateWorld(EWorldType::Game,false);
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    auto* Actor=World->SpawnActor<AActor>();
    TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    F.Context.ConnectionManager=Connection.Get(); F.Context.ResolveActor=[Actor](uint64) { return Actor; };
    TestTrue(TEXT("Shadow settings span all five levels"), F.Lua.ExecuteString(TEXT(
        "assert(tonumber(GetCVarMin('extShadowQuality'))==0 and tonumber(GetCVarMax('extShadowQuality'))==4)")));
    TestTrue(TEXT("Far clip reports the original view-distance slider range"), F.Lua.ExecuteString(TEXT(
        "assert(GetCVarMin('farclip')==177 and GetCVarMax('farclip')==1277)")));
    TestTrue(TEXT("Unknown addon CVars keep their own XML bounds"), F.Lua.ExecuteString(TEXT(
        "assert(GetCVarMin('unknownAddonCvar')==nil and GetCVarMax('unknownAddonCvar')==nil)")));
    TestTrue(TEXT("Effect defaults and legacy out-of-range preferences stay inside the original XML ranges"),F.Lua.ExecuteString(TEXT("assert(GetCVarDefault('componentTextureLevel')=='9' and tonumber(GetCVar('farclip'))>=177); SetCVar('componentTextureLevel',0); SetCVar('groundEffectDensity',0); assert(GetCVar('componentTextureLevel')=='8' and GetCVar('groundEffectDensity')=='16')")));
    TestTrue(TEXT("Original shadow/glow CVars apply to a live renderer"),F.Lua.ExecuteString(TEXT("SetCVar('extShadowQuality',0); SetCVar('ffxGlow',0); assert(GetCVar('extShadowQuality')=='0' and GetCVar('ffxGlow')=='0')")));
    TestEqual(TEXT("Disabling shadows reaches the engine setting"),Settings->GetShadowQuality(),0);
    TestEqual(TEXT("Disabling shadows reaches the actual render CVar"),Shadow->GetInt(),0);
    TestEqual(TEXT("Disabling glow reaches the actual render CVar"),Bloom->GetInt(),0);
    TestTrue(TEXT("Inputs clamp and original defaults remain available"),F.Lua.ExecuteString(TEXT("SetCVar('extShadowQuality',99); SetCVar('ffxGlow',true); assert(GetCVar('extShadowQuality')=='4' and GetCVarBool('ffxGlow')); assert(GetCVarDefault('extShadowQuality')=='3' and GetCVarDefault('ffxGlow')=='1')")));
    TestEqual(TEXT("Maximum shadow quality reaches scalability"),Settings->GetShadowQuality(),4);
    TestTrue(TEXT("Enabled shadows and glow reach the renderer"),Shadow->GetInt()>0 && Bloom->GetInt()>0);
    TestTrue(TEXT("Applying scalability does not undo the independent glow switch"),F.Lua.ExecuteString(TEXT("SetCVar('ffxGlow',0); SetCVar('extShadowQuality',2); assert(GetCVar('ffxGlow')=='0')")));
    TestEqual(TEXT("Glow remains disabled after a quality change"),Bloom->GetInt(),0);
    auto* Render = World->GetSubsystem<UWowRenderSettings>();
    if (TestNotNull(TEXT("Find the world render preferences"), Render))
    {
        TestTrue(TEXT("Master and Nether CVars default to on and can be set independently"), F.Lua.ExecuteString(TEXT(
            "assert(GetCVarDefault('ffx')=='1' and GetCVarDefault('ffxNetherWorld')=='1'); "
            "SetCVar('ffx',false); assert(GetCVar('ffx')=='0' and GetCVar('ffxNetherWorld')=='1')")) &&
            !Render->bFullScreenEffects && Render->bNetherEffect);
        TestTrue(TEXT("A saved Nether restriction does not overwrite the master switch"), F.Lua.ExecuteString(TEXT(
            "SetCVar('ffx',1); SetCVar('ffxNetherWorld',0)")));
        Render->bFullScreenEffects = false;
        Render->bNetherEffect = true;
        WowLuaApi::ApplySavedUiSettings(F.Lua.GetState(), World);
        TestTrue(TEXT("Loading a profile restores both FFX settings"), Render->bFullScreenEffects && !Render->bNetherEffect);
    }
    TestTrue(TEXT("Stock defaults restore the implemented effect settings"),F.Lua.ExecuteString(TEXT("RestoreVideoEffectsDefaults(); assert(GetCVar('extShadowQuality')=='3' and GetCVar('ffxGlow')=='1' and GetCVar('ffx')=='1' and GetCVar('ffxNetherWorld')=='1')")));
    Settings->SetShadowQuality(PreviousShadow); Settings->ApplyNonResolutionSettings(); Settings->SaveSettings();
    Bloom->Set(PreviousBloom,ECVF_SetByScalability);
    World->DestroyWorld(false); GEngine->DestroyWorldContext(World);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudAnimationTimers,"WowUnreal.Hud.AnimationTimers",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudAnimationTimers::RunTest(const FString&)
{
    FHudFixture F;
    const char* Xml=R"XML(<Ui><Frame name="TimerOwner"><Animations>
      <!-- Wrath uses commented generic animations as nonvisual timers. -->
      <AnimationGroup name="$parentCountdown" parentKey="countdown">
       <!-- A comment must never become an animation object. -->
       <Animation name="$parentDelay" parentKey="delay" duration="0.5" startDelay="0.25" endDelay="0.25">
        <Scripts><!-- Handler comment --><OnLoad>self.loaded=true;</OnLoad>
         <OnPlay>self.starts=(self.starts or 0)+1;</OnPlay><OnPause>self.pauses=(self.pauses or 0)+1;</OnPause>
         <OnFinished>self.finishes=(self.finishes or 0)+1;</OnFinished></Scripts>
       </Animation>
       <Scripts><OnLoad>assert(self.delay.loaded and self:GetDuration()==1); self:Play();</OnLoad>
        <OnFinished>self.finishes=(self.finishes or 0)+1; self.requested=requested;</OnFinished></Scripts>
      </AnimationGroup></Animations></Frame></Ui>)XML";
    TArray<uint8> Bytes; Bytes.Append(reinterpret_cast<const uint8*>(Xml),FCStringAnsi::Strlen(Xml));
    const auto Parsed=FWowFrameXmlParser::ParseXml(Bytes,TEXT("AnimationTimers"));
    if(!TestEqual(TEXT("Only the owner frame is parsed"),Parsed.Num(),1)) return false;
    const auto& Def=Parsed[0].FrameDef;
    if(!TestEqual(TEXT("Comments do not create animation groups"),Def.Animations.Num(),1)) return false;
    TestEqual(TEXT("Comments do not create animation children"),Def.Animations[0].Children.Num(),1);
    F.Frames.CreateFrame(Def);
    TestTrue(TEXT("XML timer OnLoad starts the complete group exactly once"),F.Lua.ExecuteString(TEXT(R"LUA(
        assert(TimerOwner.countdown==TimerOwnerCountdown and TimerOwner.countdown:IsPlaying())
        assert(TimerOwner.countdown.delay==TimerOwnerCountdownDelay)
        assert(TimerOwner.countdown:IsObjectType('AnimationGroup') and not TimerOwner.countdown:IsObjectType('Animation'))
        assert(TimerOwner.countdown.delay:IsObjectType('Animation') and not TimerOwner.countdown.delay:IsObjectType('AnimationGroup'))
    )LUA")));
    F.Events.TickOnUpdate(.125f);
    TestTrue(TEXT("The current child has started, but its start delay holds progress at zero"),F.Lua.ExecuteString(TEXT("assert(TimerOwner.countdown.delay.starts==1 and TimerOwner.countdown.delay:GetProgress()==0)")));
    F.Events.TickOnUpdate(.375f);
    TestTrue(TEXT("Nonvisual timers advance and pause like visual animations"),F.Lua.ExecuteString(TEXT("local g=TimerOwner.countdown; assert(g.delay.starts==1 and g.delay:GetProgress()==.5); g:Pause(); assert(g:IsPaused() and g.delay.pauses==1)")));
    F.Events.TickOnUpdate(1.f);
    TestTrue(TEXT("Paused timer progress is retained on resume"),F.Lua.ExecuteString(TEXT("assert(TimerOwner.countdown.delay:GetProgress()==.5); TimerOwner.countdown:Play()")));
    F.Events.TickOnUpdate(.25f);
    TestTrue(TEXT("Active progress reaches one before the child finishes its end delay"),F.Lua.ExecuteString(TEXT("local g=TimerOwner.countdown; assert(g:IsPlaying() and g.delay:GetProgress()==1 and not g.delay.finishes and not g.finishes)")));
    F.Events.TickOnUpdate(.25f);
    TestTrue(TEXT("The group completes once after its end delay"),F.Lua.ExecuteString(TEXT(R"LUA(
        local g=TimerOwner.countdown; assert(g:IsStopped() and g.finishes==1 and g.delay.finishes==1 and g.requested==false)
        Ordered=TimerOwner:CreateAnimationGroup(); local a=Ordered:CreateAnimation(); a:SetDuration(.25); a:SetOrder(1)
        local b=Ordered:CreateAnimation('Animation'); b:SetDuration(.5); b:SetOrder(3); b:SetStartDelay(.25)
        assert(a:GetObjectType()=='Animation' and Ordered:GetDuration()==1); b:SetDuration(1); assert(Ordered:GetDuration()==1.5)
        Reentrant=TimerOwner:CreateAnimationGroup(); local r=Reentrant:CreateAnimation(); r:SetDuration(.125)
        r:SetScript('OnFinished',function(self) self.calls=(self.calls or 0)+1; if self.calls==1 then self:GetParent():Stop(); self:GetParent():Play() end end)
        Reentrant:Play()
        Stopped=TimerOwner:CreateAnimationGroup(); local first=Stopped:CreateAnimation(); first:SetDuration(1)
        local second=Stopped:CreateAnimation(); second:SetDuration(1); second:SetScript('OnPlay',function() error('Stopped group advanced another child') end)
        first:SetScript('OnPlay',function(self) self:GetParent():Stop() end); Stopped:Play()
    )LUA")));
    F.Events.TickOnUpdate(.125f);
    TestTrue(TEXT("Callbacks can stop or restart without stale updates completing the new play"),F.Lua.ExecuteString(TEXT("assert(Stopped:IsStopped() and Reentrant:IsPlaying() and Reentrant:GetAnimations().calls==1)")));
    F.Events.TickOnUpdate(.125f);
    TestTrue(TEXT("Restarted timers finish on their own timeline"),F.Lua.ExecuteString(TEXT("assert(Reentrant:IsStopped() and Reentrant:GetAnimations().calls==2 and TimerOwner.countdown.finishes==1)")));
    TestTrue(TEXT("Start calendar-style animation callbacks"), F.Lua.ExecuteString(TEXT(R"LUA(
        EaseGroup=TimerOwner:CreateAnimationGroup()
        for _,mode in ipairs({'IN','OUT','IN_OUT','NONE'}) do
            local a=EaseGroup:CreateAnimation()
            a:SetSmoothing(mode)
            a:SetDuration(1)
            a:SetScript('OnUpdate',function(self) self.sample=self:GetSmoothProgress() end)
        end
        EaseGroup:Play()
    )LUA")));
    F.Events.TickOnUpdate(.25f);
    TestTrue(TEXT("Raw time stays linear while the stock UI reads the S-curve"), F.Lua.ExecuteString(TEXT(R"LUA(
        local a,b,c,d=EaseGroup:GetAnimations()
        assert(a:GetProgress()==.25 and b:GetProgress()==.25 and c:GetProgress()==.25)
        assert(math.abs(a.sample-.07612047)<.00001 and math.abs(b.sample-.38268343)<.00001)
        assert(math.abs(c.sample-.14644661)<.00001 and d.sample==.25)
        a:SetSmoothProgress(.75)
        assert(a:GetSmoothProgress()==.75 and a:GetProgress()==.25)
        EaseGroup:Stop()
    )LUA")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudAnimationClock,"WowUnreal.Hud.AnimationClock",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudAnimationClock::RunTest(const FString&)
{
    FHudFixture F;
    TestTrue(TEXT("Set up ordered BOUNCE with unequal delays and a simple REPEAT"),F.Lua.ExecuteString(TEXT(R"LUA(
        ClockOwner=CreateFrame('Frame','ClockOwner')
        Bounce=ClockOwner:CreateAnimationGroup(); Bounce:SetLooping('BOUNCE')
        Sequence={}
        local function log(value) Sequence[#Sequence+1]=value end
        local function add(name,order,startDelay,duration,endDelay)
            local a=Bounce:CreateAnimation('Animation')
            a:SetOrder(order); a:SetStartDelay(startDelay); a:SetDuration(duration); a:SetEndDelay(endDelay)
            a:SetScript('OnPlay',function() log(name..'+') end)
            a:SetScript('OnFinished',function() log(name..'-') end)
            return a
        end
        First=add('first',1,.25,.5,.125)
        Last=add('last',3,.125,.25,.25)
        Bounce:SetScript('OnLoop',function(_,direction) log(direction) end)
        Bounce:Play(); assert(table.concat(Sequence,',')=='first+')
        Repeat=ClockOwner:CreateAnimationGroup(); Repeat:SetLooping('REPEAT')
        Pulse=Repeat:CreateAnimation('Animation'); Pulse:SetDuration(.25)
        Repeat:SetScript('OnLoop',function(self,direction) assert(direction=='FORWARD'); self.loops=(self.loops or 0)+1 end)
        Repeat:SetScript('OnFinished',function(self,requested) assert(requested==true); self.finishes=(self.finishes or 0)+1 end)
    )LUA")));
    F.Events.TickOnUpdate(1.875f);
    TestTrue(TEXT("One frame reaches the reverse order and uses its former end delay"),F.Lua.ExecuteString(TEXT(R"LUA(
        assert(table.concat(Sequence,',')=='first+,first-,last+,last-,last+,REVERSE')
        assert(First:GetProgress()==0 and Last:GetProgress()==.5 and Last:GetSmoothProgress()==.5)
    )LUA")));
    F.Events.TickOnUpdate(1.875f);
    TestTrue(TEXT("Reverse completion runs in reverse order and keeps the remaining forward time"),F.Lua.ExecuteString(TEXT(R"LUA(
        assert(table.concat(Sequence,',')=='first+,first-,last+,last-,last+,REVERSE,last-,first+,first-,first+,FORWARD')
        assert(First:GetProgress()==1 and Last:GetProgress()==0)
        Bounce:Stop(); Repeat:Play()
    )LUA")));
    F.Events.TickOnUpdate(1.125f);
    TestTrue(TEXT("Every elapsed repeat fires OnLoop and the remaining fraction is applied within the tick"),F.Lua.ExecuteString(TEXT(R"LUA(
        assert(Repeat.loops==4 and Pulse:GetProgress()==.5 and Pulse:GetSmoothProgress()==.5)
        Repeat:Finish()
    )LUA")));
    F.Events.TickOnUpdate(.125f);
    return TestTrue(TEXT("An explicit finish stops at the pass boundary with requested=true"),F.Lua.ExecuteString(TEXT(R"LUA(
        assert(Repeat:IsStopped() and Repeat.loops==4 and Repeat.finishes==1)
    )LUA")));
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudGlyphSockets,"WowUnreal.Hud.GlyphSockets",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudGlyphSockets::RunTest(const FString&)
{
    FString Path; if(!FParse::Value(FCommandLine::Get(),TEXT("wowdata="),Path)) return false; FMpqManager Mpq; if(!Mpq.Initialize(Path)) return false;
    auto& D=FDbcStore::Get(); if(!D.IsLoaded()) D.LoadAll(Mpq); if(!D.IsDeferredLoaded()) D.LoadDeferred(Mpq);
    const auto* Use=D.Spells().GetById(58403); if(!TestNotNull(TEXT("Warrior glyph item use spell exists"),Use)) return false;
    uint32 Id=0; for(int32 I=0;I<3;++I) if(Use->Effect[I]==74) Id=Use->EffectMiscValue[I];
    const auto* Glyph=D.Glyph(Id); if(!TestNotNull(TEXT("Use spell resolves real glyph metadata"),Glyph)) return false;
    TestTrue(TEXT("Glyph formulas resolve after spell tokens"),!D.Spells().Description(Glyph->Spell,20).Contains(TEXT("$")));
    TestTrue(TEXT("Canonical major and minor slot metadata is loaded"),D.GlyphSlot(21) && D.GlyphSlot(21)->Type==0 && D.GlyphSlot(22) && D.GlyphSlot(22)->Type==1 && Glyph->Type==0);
    FHudFixture F; TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>()); auto& H=Connection->PacketHandler; auto& E=H.EntityManager; E.LocalPlayerGuid=1;
    auto& P=E.PromoteToTyped(1,WowTypeMask::OBJECT|WowTypeMask::UNIT|WowTypeMask::PLAYER); P.SetField(UnitField::BYTES_0,(1u<<8)|1u); P.SetField(UnitField::LEVEL,20); P.SetField(PlayerField::GLYPHS_ENABLED,3);
    for(int32 I=0;I<6;++I) P.SetField(PlayerField::GLYPH_SLOTS_1+I,21+I);
    H.TalentGroups.SetNum(2); H.HasTalentInfo=true; H.TalentGroups[0].Glyphs[0]=Id;
    F.Context.ConnectionManager=Connection.Get(); F.Context.EntityManager=&E;
    TestTrue(TEXT("Socket tuples use authoritative group glyphs and player unlock bits"),F.Lua.ExecuteString(TEXT(R"LUA(
        assert(GetNumGlyphSockets()==6)
        local enabled,kind,spell,icon=GetGlyphSocketInfo(1); assert(enabled==1 and kind==1 and spell and icon)
        local enabled2,kind2,spell2=GetGlyphSocketInfo(2); assert(enabled2==1 and kind2==2 and spell2==nil)
        local enabled3,kind3=GetGlyphSocketInfo(3); assert(enabled3==nil and kind3==2)
        assert(select(3,GetGlyphSocketInfo(1,2))==nil and GetGlyphLink(1):find('glyph:21:') and GetGlyphLink(2)=='')
        assert(GetGlyphSocketInfo(0)==nil and GetGlyphSocketInfo(7)==nil and not SpellIsTargeting() and not GlyphMatchesSocket(1))
        assert(not PlaceGlyphInSocket(1)); SpellStopTargeting(); RemoveGlyphFromSocket(1)
        GlyphTip=CreateFrame('GameTooltip','GlyphTip',UIParent); GlyphTip:SetOwner(UIParent,'ANCHOR_RIGHT'); GlyphTip:SetGlyph(1)
    )LUA")));
    const auto* Tip=F.Frames.GetTooltipState(F.Frames.FindFrame(TEXT("GlyphTip")));
    TestTrue(TEXT("Glyph tooltip uses the actual glyph spell"),Tip && Tip->SpellId==Glyph->Spell && Tip->Lines.Num()>=3);
    TestEqual(TEXT("Removal requests wait for the server rather than clearing cache"),H.TalentGroups[0].Glyphs[0],uint16(Id));
    TestTrue(TEXT("Locked glyph slots have a complete multiline tooltip"),F.Lua.ExecuteString(TEXT("GlyphTip:SetGlyph(4)")));
    F.Frames.RefreshLayout(); const auto Rect=F.Frames.GetLayoutRect(F.Frames.FindFrame(TEXT("GlyphTip")));
    const auto* Last=F.Frames.GetNamedFontString(TEXT("GlyphTipTextLeft3"));
    const auto* Slot=Last?Cast<UCanvasPanelSlot>(Last->Slot):nullptr;
    TestTrue(TEXT("The final wrapped line fits inside the tooltip border"),Last && Slot && Slot->GetPosition().Y+Last->GetDesiredSize().Y<=(Rect.W-4)*F.Frames.GetUIScale());
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudTextureStyles,"WowUnreal.Hud.TextureStyles",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudTextureStyles::RunTest(const FString&)
{
    FString Path; if(!FParse::Value(FCommandLine::Get(),TEXT("wowdata="),Path)) return false;
    FMpqManager Mpq; if(!Mpq.Initialize(Path)) return false;
    FHudFixture F; F.Frames.SetMpqManager(&Mpq); FWowAssetCache Cache; F.Frames.SetAssetCache(&Cache);
    TestTrue(TEXT("Stretched and naturally sized texture fixtures use public APIs"),F.Lua.ExecuteString(TEXT(R"LUA(
        StretchOwner=CreateFrame('Frame','StretchOwner',UIParent); StretchOwner:SetSize(37,37); StretchOwner:SetPoint('CENTER')
        StretchIcon=StretchOwner:CreateTexture('StretchIcon'); StretchIcon:SetAllPoints(StretchOwner)
        NaturalIconFixture=StretchOwner:CreateTexture('NaturalIconFixture'); NaturalIconFixture:SetPoint('CENTER')
    )LUA")));
    F.Frames.RefreshLayout(); const auto* Stretch=F.Frames.GetNamedTexture(TEXT("StretchIcon"));
    const auto* StretchSlot=Stretch?Cast<UCanvasPanelSlot>(Stretch->Slot):nullptr;
    if(!TestNotNull(TEXT("Stretch region has a canvas slot"),StretchSlot)) return false;
    const auto Offsets=StretchSlot->GetOffsets(); const auto Anchors=StretchSlot->GetAnchors();
    TestTrue(TEXT("Changing an image does not replace edge offsets with its file dimensions"),F.Lua.ExecuteString(TEXT(R"LUA(
        StretchIcon:SetTexture('Interface\\Icons\\Ability_Kick'); NaturalIconFixture:SetTexture('Interface\\Icons\\Ability_Kick')
    )LUA")));
    TestTrue(TEXT("Stretched slot margins and anchor fractions survive texture assignment"),StretchSlot->GetOffsets()==Offsets && StretchSlot->GetAnchors()==Anchors);
    F.Frames.RefreshLayout();
    TestTrue(TEXT("Natural images still take their file size and stretched images keep their owner size"),F.Lua.ExecuteString(TEXT("assert(StretchIcon:GetWidth()==37 and StretchIcon:GetHeight()==37 and NaturalIconFixture:GetWidth()==64 and NaturalIconFixture:GetHeight()==64)")));
    TestTrue(TEXT("Desaturation keeps the editable region and crop state"),F.Lua.ExecuteString(TEXT(R"LUA(
        StyleOwner=CreateFrame('Frame','StyleOwner',UIParent); StyleOwner:SetSize(100,100); StyleOwner:SetPoint('CENTER')
        StyledIcon=StyleOwner:CreateTexture('StyledIcon','ARTWORK'); StyledIcon:SetSize(64,64); StyledIcon:SetPoint('CENTER')
        StyledIcon:SetTexture('Interface\\Icons\\Ability_Kick'); StyledIcon:SetTexCoord(.1,.9,.2,.8); StyledIcon:SetAlpha(.4)
        assert(StyledIcon:SetDesaturated(true) and StyledIcon:IsDesaturated())
    )LUA")));
    auto* Image=F.Frames.GetNamedTexture(TEXT("StyledIcon")); auto* Material=Image?Cast<UMaterialInstanceDynamic>(Image->GetBrush().GetResourceObject()):nullptr;
    if(!TestNotNull(TEXT("Desaturation uses a real UI shader"),Material)) return false;
    float Gray=0; FLinearColor Corner;
    TestTrue(TEXT("Shader retains crop coordinates and desaturation"),Material->GetScalarParameterValue(FMaterialParameterInfo(TEXT("Desaturation")),Gray) && Gray==1 && Material->GetVectorParameterValue(FMaterialParameterInfo(TEXT("UVTL")),Corner) && Corner.Equals(FLinearColor(.1,.2,0,0),.001));
    TestTrue(TEXT("Texture replacement retains style and eight-coordinate UVs round-trip"),F.Lua.ExecuteString(TEXT(R"LUA(
        StyledIcon:SetTexture('Interface\\Icons\\INV_Misc_QuestionMark'); assert(StyledIcon:IsDesaturated() and math.abs(StyledIcon:GetAlpha()-.4)<.00001)
        StyledIcon:SetTexCoord(0,1,1,1,0,0,1,0); local a,b,c,d,e,f,g,h=StyledIcon:GetTexCoord(); assert(a==0 and b==1 and c==1 and d==1 and e==0 and f==0 and g==1 and h==0)
        StyledIcon:SetDesaturated(false); assert(not StyledIcon:IsDesaturated())
    )LUA")));
    Material=Cast<UMaterialInstanceDynamic>(Image->GetBrush().GetResourceObject());
    TestTrue(TEXT("Arbitrary UVs stay active when desaturation is disabled"),Material && Material->GetScalarParameterValue(FMaterialParameterInfo(TEXT("Desaturation")),Gray) && Gray==0 && Material->GetVectorParameterValue(FMaterialParameterInfo(TEXT("UVTL")),Corner) && Corner==FLinearColor(0,1,0,0));
    TestTrue(TEXT("Returning to rectangular coordinates restores direct texture rendering"),F.Lua.ExecuteString(TEXT("StyledIcon:SetTexCoord(1,0,0,1); assert(select(1,StyledIcon:GetTexCoord())==1)")) && Cast<UTexture2D>(Image->GetBrush().GetResourceObject()) && Image->GetRenderTransform().Scale.X==-1);
    TestTrue(TEXT("Additive mode survives texture replacement"),F.Lua.ExecuteString(TEXT("StyledIcon:SetBlendMode('ADD'); StyledIcon:SetTexture('Interface\\\\Icons\\\\Ability_Kick'); assert(StyledIcon:GetBlendMode()=='ADD')")));
    Material=Cast<UMaterialInstanceDynamic>(Image->GetBrush().GetResourceObject());
    TestTrue(TEXT("Additive regions use the additive material without losing alpha"),Material && Material->Parent->GetName()==TEXT("M_WowUiRegionAdd") && FMath::IsNearlyEqual(Image->GetRenderOpacity(),.4f));
    F.Lua.ExecuteString(TEXT("StyledIcon:SetBlendMode('BLEND')"));
    auto* PortraitBase=LoadObject<UMaterialInterface>(nullptr,TEXT("/Game/Materials/M_WowUiImage.M_WowUiImage"));
    auto* Portrait=UMaterialInstanceDynamic::Create(PortraitBase,Image); Portrait->SetTextureParameterValue(TEXT("Image"),F.Frames.LoadUITexture(TEXT("Interface\\Icons\\Ability_Kick"))); Portrait->SetScalarParameterValue(TEXT("Circle"),1);
    auto Brush=Image->GetBrush(); Brush.SetResourceObject(Portrait); Image->SetBrush(Brush);
    TestTrue(TEXT("Ordinary crop changes preserve existing portrait materials"),F.Lua.ExecuteString(TEXT("StyledIcon:SetTexCoord(0,1,0,1)")) && Image->GetBrush().GetResourceObject()==Portrait);
    TestTrue(TEXT("A desaturated portrait preserves its circle and opaque render target"),F.Lua.ExecuteString(TEXT("StyledIcon:SetDesaturated(true)")));
    Material=Cast<UMaterialInstanceDynamic>(Image->GetBrush().GetResourceObject()); float Circle=0,Opaque=0;
    TestTrue(TEXT("Portrait mask remains in the shared material"),Material && Material->GetScalarParameterValue(FMaterialParameterInfo(TEXT("Circle")),Circle) && Circle==1 && Material->GetScalarParameterValue(FMaterialParameterInfo(TEXT("OpaqueImage")),Opaque) && Opaque==1);
    TestTrue(TEXT("Button highlight blending remains editable after hover refresh"),F.Lua.ExecuteString(TEXT(R"LUA(
        StyleButton=CreateFrame('Button','StyleButton',UIParent); StyleButton:SetSize(64,64); StyleButton:SetPoint('CENTER')
        StyleButton:SetHighlightTexture('Interface\\Icons\\Ability_Kick'); StyleButton:GetHighlightTexture():SetBlendMode('BLEND'); StyleButton:LockHighlight()
    )LUA")));
    F.Frames.RefreshButtonVisuals(F.Frames.FindFrame(TEXT("StyleButton")));
    TestTrue(TEXT("Hover state does not force an explicitly normal highlight back to additive"),Cast<UTexture2D>(F.Frames.GetNamedTexture(TEXT("StyleButtonHighlightTexture"))->GetBrush().GetResourceObject())!=nullptr);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudSliderControls,"WowUnreal.Hud.SliderControls",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudSliderControls::RunTest(const FString&)
{
    FHudFixture F;
    const FString Xml=TEXT("<Ui><Slider name='RangeSlider' minValue='10' maxValue='30' defaultValue='15' valueStep='2' orientation='VERTICAL'><Size x='32' y='200'/><Anchors><Anchor point='TOPLEFT' relativeTo='UIParent' relativePoint='TOPLEFT' x='20' y='-30'/></Anchors><ThumbTexture name='$parentThumb'><Size x='12' y='24'/><Color r='1' g='1' b='1' a='1'/></ThumbTexture><Scripts><OnMinMaxChanged>MinEvent=min; MaxEvent=max</OnMinMaxChanged></Scripts></Slider></Ui>");
    const FTCHARToUTF8 Utf8(*Xml); TArray<uint8> Bytes; Bytes.Append(reinterpret_cast<const uint8*>(Utf8.Get()),Utf8.Length());
    const auto Parsed=FWowFrameXmlParser::ParseXml(Bytes,TEXT("SliderFixture")); if(Parsed.Num()!=1) return false;
    const int64 Handle=F.Frames.CreateFrame(Parsed[0].FrameDef); F.Frames.RefreshLayout();
    TestTrue(TEXT("XML range, default, orientation and step reach the canonical slider"),F.Lua.ExecuteString(TEXT("assert(RangeSlider:GetValue()==16 and RangeSlider:GetValueStep()==2 and RangeSlider:GetOrientation()=='VERTICAL'); assert(RangeSlider:GetThumbTexture()==RangeSliderThumb); assert(select(1,RangeSlider:GetMinMaxValues())==10)")));
    TestTrue(TEXT("Min/max changes preserve typed arguments and clamp the current value"),F.Lua.ExecuteString(TEXT("RangeSlider:SetMinMaxValues(20,40); assert(MinEvent==20 and MaxEvent==40 and RangeSlider:GetValue()==20); RangeSlider:SetMinMaxValues(10,30); RangeSlider:SetValue(30)")));
    F.Frames.RefreshLayout(); const auto End=F.Frames.GetRegionRect(TEXT("RangeSliderThumb")); const auto Track=F.Frames.GetLayoutRect(Handle);
    TestTrue(TEXT("Maximum vertical value places the thumb at the bottom"),FMath::IsNearlyEqual(End.Y+End.W,Track.Y+Track.W,.1));
    TestTrue(TEXT("Orientation changes retain the same semantic value"),F.Lua.ExecuteString(TEXT("RangeSlider:SetOrientation('HORIZONTAL'); assert(RangeSlider:GetValue()==30); RangeSlider:SetSize(200,32); RangeSlider:SetValue(10)")));
    F.Frames.RefreshLayout(); const auto Start=F.Frames.GetRegionRect(TEXT("RangeSliderThumb"));
    TestTrue(TEXT("Minimum horizontal value places the thumb at the left"),FMath::IsNearlyEqual(Start.X,Track.X,.1));
    const auto R=F.Frames.GetLayoutRect(Handle); const float Scale=F.Frames.GetScreenScale();
    F.Frames.UpdateMouseHover((R.X+6)*Scale,(R.Y+16)*Scale); F.Frames.DispatchMouseDown(Handle,TEXT("LeftButton"));
    F.Frames.UpdateMouseHover((R.X+R.Z-6)*Scale,(R.Y+16)*Scale); F.Frames.DispatchMouseUp(Handle,TEXT("LeftButton"));
    TestTrue(TEXT("Pointer dragging updates the value over the full thumb travel"),F.Frames.GetSliderValue(Handle)==30);
    TestTrue(TEXT("Disabled sliders keep their value during pointer input"),F.Lua.ExecuteString(TEXT("RangeSlider:Disable(); RangeSlider:SetValue(20)")));
    F.Frames.UpdateMouseHover((R.X+6)*Scale,(R.Y+16)*Scale); F.Frames.DispatchMouseDown(Handle,TEXT("LeftButton")); F.Frames.UpdateMouseHover((R.X+R.Z)*Scale,(R.Y+16)*Scale); F.Frames.DispatchMouseUp(Handle,TEXT("LeftButton"));
    TestEqual(TEXT("Disabled input is ignored"),F.Frames.GetSliderValue(Handle),20.f);
    TestTrue(TEXT("Fractional callbacks preserve the exact value returned by GetValue"),F.Lua.ExecuteString(TEXT("RangeSlider:Enable(); RangeSlider:SetValueStep(.001); FloatEvents=0; RangeSlider:SetScript('OnValueChanged',function(self,value) assert(self:GetValue()==value); FloatEvents=FloatEvents+1 end); RangeSlider:SetValue(24.123); assert(FloatEvents==1)")));
    for(int32 Tick=0;Tick<20;++Tick) F.Frames.TickWidgetEvents();
    TestTrue(TEXT("Polling does not repeat a fractional change"),F.Lua.ExecuteString(TEXT("assert(FloatEvents==1)")));
    TestTrue(TEXT("Existing texture regions keep their identity when assigned as a thumb"),F.Lua.ExecuteString(TEXT("OtherThumb=UIParent:CreateTexture('OtherThumb','ARTWORK'); OtherThumb:SetSize(20,20); OtherThumb:SetTexture(1,1,1,1); RangeSlider:SetThumbTexture(OtherThumb); assert(RangeSlider:GetThumbTexture()==OtherThumb and OtherThumb:GetParent()==RangeSlider); RangeSlider:SetThumbTexture(nil); assert(RangeSlider:GetThumbTexture()==nil)")));
    TestTrue(TEXT("A dynamically created thumb can be restored after removal"),F.Lua.ExecuteString(TEXT("RangeSlider:SetThumbTexture(1,.5,0,1); RangeSlider:GetThumbTexture():SetSize(18,30)")));
    F.Frames.RefreshLayout(); const auto* Dynamic=F.Frames.GetNamedTexture(F.Frames.SliderThumbRegions.FindRef(Handle));
    TestTrue(TEXT("Anchoring a dynamic thumb restores its painted visibility"),Dynamic && Dynamic->GetVisibility()!=ESlateVisibility::Hidden && Dynamic->GetVisibility()!=ESlateVisibility::Collapsed);
    const char* HorizontalXml=R"XML(<Ui>
      <Slider name="HorizontalOptionTemplate" virtual="true" orientation="HORIZONTAL" minValue="0" maxValue="4" valueStep="1">
       <Size x="112" y="17"/><ThumbTexture name="$parentThumb"><Size x="32" y="32"/><Color/></ThumbTexture>
      </Slider>
      <Slider name="InheritedHorizontalOption" inherits="HorizontalOptionTemplate"><Anchors><Anchor point="CENTER"/></Anchors></Slider>
      <Slider name="OverriddenVerticalOption" inherits="HorizontalOptionTemplate" orientation="VERTICAL"><Size x="17" y="112"/></Slider>
      </Ui>)XML";
    Bytes.Reset(); Bytes.Append(reinterpret_cast<const uint8*>(HorizontalXml),FCStringAnsi::Strlen(HorizontalXml));
    const auto Options=FWowFrameXmlParser::ParseXml(Bytes,TEXT("InheritedOptionSliders"));
    for(const auto& D:Options) F.Frames.CreateFrame(D.FrameDef);
    const auto Horizontal=F.Frames.FindFrame(TEXT("InheritedHorizontalOption"));
    TestTrue(TEXT("The original XML horizontal orientation survives template inheritance"),F.Lua.ExecuteString(TEXT("assert(InheritedHorizontalOption:GetOrientation()=='HORIZONTAL' and OverriddenVerticalOption:GetOrientation()=='VERTICAL')")));
    F.Frames.RefreshLayout(); const auto OptionRect=F.Frames.GetLayoutRect(Horizontal);
    F.Frames.UpdateMouseHover((OptionRect.X+16)*Scale,(OptionRect.Y+OptionRect.W*.5f)*Scale); F.Frames.DispatchMouseDown(Horizontal,TEXT("LeftButton"));
    F.Frames.UpdateMouseHover((OptionRect.X+OptionRect.Z-16)*Scale,(OptionRect.Y+OptionRect.W*.5f)*Scale); F.Frames.DispatchMouseUp(Horizontal,TEXT("LeftButton"));
    TestEqual(TEXT("A real horizontal options template reaches its maximum with horizontal pointer movement"),F.Frames.GetSliderValue(Horizontal),4.f);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudScrollContent,"WowUnreal.Hud.ScrollContent",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudScrollContent::RunTest(const FString&)
{
    FHudFixture F;
    const char* Xml="<Ui><ScrollFrame name='Journal'><Size x='220' y='100'/><Anchors><Anchor point='CENTER'/></Anchors><ScrollChild><Frame name='JournalChild'><Size x='220' y='300'/></Frame></ScrollChild><Scripts><OnMouseWheel>WheelValue=delta</OnMouseWheel><OnVerticalScroll>OffsetValue=offset</OnVerticalScroll></Scripts></ScrollFrame></Ui>";
    // A real XML ScrollChild has no anchors; the engine supplies its origin.
    const FString Source=UTF8_TO_TCHAR(Xml);
    const FTCHARToUTF8 Utf8(*Source); TArray<uint8> Bytes; Bytes.Append(reinterpret_cast<const uint8*>(Utf8.Get()),Utf8.Length());
    const auto Parsed=FWowFrameXmlParser::ParseXml(Bytes,TEXT("JournalScroll"));
    if(!TestEqual(TEXT("Scroll fixture parses"),Parsed.Num(),1)) return false;
    const int64 Scroll=F.Frames.CreateFrame(Parsed[0].FrameDef),Child=F.Frames.FindFrame(TEXT("JournalChild"));
    TestTrue(TEXT("XML wheel handlers enable scrolling and receive numeric deltas"),F.Frames.IsFrameMouseWheelEnabled(Scroll) && F.Frames.DispatchMouseWheel(Scroll,-1) && F.Lua.ExecuteString(TEXT("assert(WheelValue==-1)")));
    F.Frames.RefreshLayout(); const auto Before=F.Frames.GetLayoutRect(Child);
    TestTrue(TEXT("XML registers and anchors a visible scroll child"),F.Frames.GetScrollChild(Scroll)==Child && Before.Z==220 && Before.W==300 && F.Frames.IsFrameDrawn(Child));
    TestTrue(TEXT("Scroll clipping preserves external scroll-bar clicks"),F.Lua.ExecuteString(TEXT(R"LUA(
        Journal:EnableMouse(true)
        ExternalBar=CreateFrame('Button','ExternalBar',Journal); ExternalBar:SetSize(20,100); ExternalBar:SetPoint('TOPLEFT',Journal,'TOPRIGHT',2,0)
        ClippedButton=CreateFrame('Button','ClippedButton',JournalChild); ClippedButton:SetSize(20,20); ClippedButton:SetPoint('TOPLEFT',JournalChild,'TOPRIGHT',2,0)
    )LUA")));
    F.Frames.RefreshLayout(); const auto Bar=F.Frames.GetLayoutRect(F.Frames.FindFrame(TEXT("ExternalBar")));
    const int64 Hit=F.Frames.HitTestFrames((Bar.X+10)*F.Frames.GetScreenScale(),(Bar.Y+10)*F.Frames.GetScreenScale());
    TestEqual(TEXT("Only scroll content is clipped, not sibling scroll bars"),Hit,F.Frames.FindFrame(TEXT("ExternalBar")));
    TestTrue(TEXT("A dedicated viewport clips the scroll child"),F.Frames.GetWidgetForHandle(Child)->GetParent()->GetClipping()==EWidgetClipping::ClipToBoundsAlways && F.Frames.GetWidgetForHandle(Scroll)->GetClipping()==EWidgetClipping::Inherit);
    F.Frames.SetVerticalScroll(Scroll,45); F.Frames.RefreshLayout(); const auto After=F.Frames.GetLayoutRect(Child);
    TestTrue(TEXT("Scroll position notifications carry numeric offsets"),F.Lua.ExecuteString(TEXT("assert(OffsetValue==45)")));
    TestTrue(TEXT("A layout refresh preserves scroll offsets and hit rectangles"),FMath::IsNearlyEqual(After.Y,Before.Y-45));
    TestTrue(TEXT("Text can move out of a hidden source panel into the journal"),F.Lua.ExecuteString(TEXT(R"LUA(
        Source=CreateFrame('Frame','Source',UIParent); Source:Hide()
        Note=Source:CreateFontString('JournalText','OVERLAY','GameFontNormal')
        Note:SetText('A quest paragraph that is visible in its new parent')
        Note:SetParent(JournalChild); Note:SetPoint('TOPLEFT',JournalChild,'TOPLEFT',0,0); Note:SetWidth(200)
        assert(Note:GetParent()==JournalChild and Note:IsVisible() and Note:GetHeight()>0)
        Note:SetText(string.rep('A wrapped quest paragraph with several words. ',35))
        Follower=CreateFrame('Frame','Follower',JournalChild); Follower:SetSize(100,20); Follower:SetPoint('CENTER'); Follower:SetPoint('TOPLEFT',Note,'BOTTOMLEFT',0,-10)
        CaptureKey=CreateFrame('Frame','CaptureKey',UIParent); CaptureKey:SetSize(100,100); CaptureKey:SetPoint('CENTER'); CaptureKey:EnableKeyboard(true)
        CaptureKey:SetScript('OnKeyDown',function(self,key) assert(key=='F8'); SetBinding(key,'TOGGLESPELLBOOK') end)
    )LUA")));
    F.Frames.RefreshLayout();
    TestTrue(TEXT("Frames below wrapped text use its final measured height"),F.Lua.ExecuteString(TEXT("assert(Follower:GetTop()<=Note:GetBottom()-9.5)")));
    TestTrue(TEXT("Scrolling includes content extending beyond the nominal child size"),F.Frames.GetVerticalScrollRange(Scroll)>200);
    TestTrue(TEXT("A ranged slider drives a scroll frame in WoW units"),F.Lua.ExecuteString(TEXT(R"LUA(
        ScrollSlider=CreateFrame('Slider','ScrollSlider',UIParent)
        ScrollSlider:SetMinMaxValues(0,200)
        SliderEvents=0
        ScrollSlider:SetScript('OnValueChanged',function(self,value)
            assert(self:GetValue()==value)
            SliderEvents=SliderEvents+1
            Journal:SetVerticalScroll(value)
        end)
        ScrollSlider:SetValue(75)
    )LUA")));
    for(int32 Tick=0;Tick<20;++Tick) F.Frames.TickWidgetEvents();
    TestTrue(TEXT("Polling cannot decay a programmatic scroll position"),F.Lua.ExecuteString(TEXT("assert(ScrollSlider:GetValue()==75 and Journal:GetVerticalScroll()==75 and SliderEvents==1)")));
    auto* Slider=F.Frames.GetSliderWidget(F.Frames.FindFrame(TEXT("ScrollSlider")));
    if(!TestNotNull(TEXT("Scroll slider has a native thumb"),Slider)) return false;
    Slider->SetValue(80); // Native vertical slider increases upward; WoW scroll offsets increase downward.
    for(int32 Tick=0;Tick<20;++Tick) F.Frames.TickWidgetEvents();
    TestTrue(TEXT("Native slider movement reports a stable raw offset exactly once"),F.Lua.ExecuteString(TEXT("assert(ScrollSlider:GetValue()==120 and Journal:GetVerticalScroll()==120 and SliderEvents==2)")));
    TestTrue(TEXT("Negative scroll resets the offset and reports zero once"), F.Lua.ExecuteString(TEXT(R"LUA(
        ScrollResetEvents=0
        Journal:SetScript('OnVerticalScroll',function(_,offset) assert(offset==0); ScrollResetEvents=ScrollResetEvents+1 end)
        Journal:SetVerticalScroll(-20)
        Journal:SetVerticalScroll(0)
        assert(Journal:GetVerticalScroll()==0 and ScrollResetEvents==1)
    )LUA")));
    TestTrue(TEXT("Visible keyboard capture reaches the binding handler"),F.Frames.DispatchKeyboard(TEXT("F8"),true));
    TestTrue(TEXT("Capturing a key updates its real binding"),F.Lua.ExecuteString(TEXT("assert(GetBindingAction('F8')=='TOGGLESPELLBOOK'); LoadBindings(2); assert(GetBindingAction('F8')=='')")));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudRegionLookup, "WowUnreal.Performance.RegionLayoutLookup", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FHudRegionLookup::RunTest(const FString&)
{
    FHudFixture F;
    const int64 Parent = F.Frames.FindFrame(TEXT("UIParent"));
    const FString First = TEXT("LookupRegion0");
    constexpr int32 RegionCount = 2048;
    const FString Last = FString::Printf(TEXT("LookupRegion%d"), RegionCount - 1);
    FWowAnchor Point;
    Point.Point = EWowAnchorPoint::TOPLEFT;
    Point.RelativePoint = EWowAnchorPoint::TOPLEFT;
    Point.OffsetX = 17;
    for (int32 Index = 0; Index < RegionCount; ++Index)
        F.Frames.CreateTextureRegion(Parent, FString::Printf(TEXT("LookupRegion%d"), Index), TEXT("ARTWORK"), {});
    F.Frames.SetRegionPoint(First, Point, false);
    F.Frames.SetRegionPoint(Last, Point, false);

    constexpr int32 Lookups = 10000;
    const auto Measure = [&](const FString& Name)
    {
        int32 AnchorCount = 0;
        const double Started = FPlatformTime::Seconds();
        for (int32 Index = 0; Index < Lookups; ++Index)
            AnchorCount += F.Frames.GetRegionPoints(Name).Num();
        const double Elapsed = (FPlatformTime::Seconds() - Started) * 1000.;
        TestEqual(TEXT("Each region lookup finds its anchor"), AnchorCount, Lookups);
        return Elapsed;
    };
    const double FirstMs = Measure(First);
    const double LastMs = Measure(Last);
    AddInfo(FString::Printf(TEXT("Region lookup count=%d regions=%d first_ms=%.3f last_ms=%.3f"), Lookups, RegionCount, FirstMs, LastMs));

    const auto* Original = F.Frames.GetNamedTexture(Last);
    F.Frames.CreateTextureRegion(Parent, Last, TEXT("ARTWORK"), {});
    TestTrue(TEXT("A duplicate name uses the current widget and its independent layout"),
        Original && F.Frames.GetNamedTexture(Last) != Original && F.Frames.GetRegionPoints(Last).IsEmpty());
    if (!TestTrue(TEXT("Create a named owner"), F.Lua.ExecuteString(TEXT("LookupOwner=CreateFrame('Frame','LookupOwner',UIParent)")))) return false;
    const int64 Owner = F.Frames.FindFrame(TEXT("LookupOwner"));
    TestTrue(TEXT("Reparent the indexed region"), F.Frames.ReparentRegion(Last, Owner));
    Point.OffsetX = 36;
    F.Frames.SetRegionPoint(Last, Point, false);
    const auto Points = F.Frames.GetRegionPoints(Last);
    TestTrue(TEXT("The same region layout can be changed after reparenting"), Points.Num() == 1 && Points[0].OffsetX == 36);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudEditFocus,"WowUnreal.Hud.EditBoxFocusEvents",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudEditFocus::RunTest(const FString&)
{
    FHudFixture F;
    TestTrue(TEXT("Observe the original edit-focus callbacks"),F.Lua.ExecuteString(TEXT(R"LUA(
        FocusEvents={}; FocusA=CreateFrame('EditBox','FocusA',UIParent); FocusB=CreateFrame('EditBox','FocusB',UIParent)
        for _,f in ipairs({FocusA,FocusB}) do
            f:SetScript('OnEditFocusGained',function(self) table.insert(FocusEvents,self:GetName()..'+') end)
            f:SetScript('OnEditFocusLost',function(self) table.insert(FocusEvents,self:GetName()..'-') end)
        end
    )LUA")));
    const int64 A=F.Frames.FindFrame(TEXT("FocusA")),B=F.Frames.FindFrame(TEXT("FocusB"));
    F.Frames.NotifyEditFocus(A); F.Frames.NotifyEditFocus(A); F.Frames.NotifyEditFocus(B); F.Frames.NotifyEditFocus(-1);
    TestTrue(TEXT("Focus changes emit loss before gain and never duplicate unchanged focus"),F.Lua.ExecuteString(TEXT("assert(table.concat(FocusEvents,',')=='FocusA+,FocusA-,FocusB+,FocusB-')")));
    F.Frames.NotifyEditFocus(999999);
    TestTrue(TEXT("Unknown controls cannot invent a focus event"),F.Lua.ExecuteString(TEXT("assert(#FocusEvents==4)")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudUnitCombatFeedback, "WowUnreal.Hud.UnitCombatFeedback",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FHudUnitCombatFeedback::RunTest(const FString&)
{
    FString Path;
    if (!FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Path)) return false;
    FMpqManager Mpq;
    if (!Mpq.Initialize(Path)) return false;
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
    if (!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);
    TArray<uint8> Feedback;
    if (!TestTrue(TEXT("Load original CombatFeedback from MPQ"),
        Mpq.ReadFile(TEXT("Interface\\FrameXML\\CombatFeedback.lua"), Feedback))) return false;
    Feedback.Add(0);
    FHudFixture F;
    TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& Handler = Connection->PacketHandler;
    F.Context.ConnectionManager = Connection.Get();
    F.Context.EntityManager = &Handler.EntityManager;
    Handler.EntityManager.LocalPlayerGuid = 1;
    auto& Player = Handler.EntityManager.PromoteToTyped(1, WowTypeMask::PLAYER | WowTypeMask::UNIT);
    Player.SetField(UnitField::SUMMON, 3);
    Handler.EntityManager.PromoteToTyped(3, WowTypeMask::UNIT);
    Handler.OnCombatLog.BindLambda([&F](const FWowCombatEntry& Entry) { FWowCombatLogUi::Dispatch(F.Lua.GetState(), Entry); });
    if (!F.Lua.ExecuteString(TEXT("MISS='Miss'; SCHOOL_MASK_PHYSICAL=1"))) return false;
    if (!F.Lua.ExecuteString(UTF8_TO_TCHAR(reinterpret_cast<const char*>(Feedback.GetData())))) return false;
    if (!TestTrue(TEXT("Original portrait feedback with a real font string and a typed event listener"),
        F.Lua.ExecuteString(TEXT(R"LUA(
        PortraitRows={}
        Portrait=CreateFrame('Frame','QAPortrait',UIParent)
        PortraitInk=Portrait:CreateFontString('QAPortraitInk','OVERLAY','GameFontNormal')
        CombatFeedback_Initialize(Portrait,PortraitInk,30)
        Portrait:RegisterEvent('UNIT_COMBAT')
        Portrait:SetScript('OnEvent',function(self,event,...)
            assert(select('#',...)==5)
            local unit,action,modifier,amount,school=...
            assert(type(unit)=='string' and type(action)=='string' and type(modifier)=='string' and
                type(amount)=='number' and type(school)=='number')
            table.insert(PortraitRows,{unit,action,modifier,amount,school})
            if unit=='player' then CombatFeedback_OnCombatEvent(self,action,modifier,amount,school) end
        end)
        CombatLogResetFilter()
        CombatLogAddFilter('SPELL_AURA_APPLIED')
    )LUA")))) return false;

    const auto U32 = [](TArray<uint8>& Data, uint32 Value)
    {
        for (int32 Byte = 0; Byte < 4; ++Byte) Data.Add(uint8(Value >> (Byte * 8)));
    };
    const auto Swing = [&U32](uint8 Victim, uint8 State, uint32 Amount, uint32 Flags)
    {
        TArray<uint8> Packet;
        U32(Packet, Flags);
        Packet.Append({1, 2, 1, Victim});
        U32(Packet, Amount); U32(Packet, 0); Packet.Add(2);
        U32(Packet, 1); U32(Packet, 0); U32(Packet, Amount); // Primary physical school.
        U32(Packet, 4); U32(Packet, 0); U32(Packet, 0); // Secondary fire school.
        Packet.Add(State); U32(Packet, 0); U32(Packet, 0);
        return Packet;
    };
    const auto Wound = Swing(1, 1, 17, 0);
    auto Truncated = Wound;
    Truncated.Pop();
    Handler.HandlePacket(0x014A, Truncated);
    Handler.HandlePacket(0x014A, Wound);
    Handler.HandlePacket(0x014A, Wound);
    TestTrue(TEXT("Each complete melee hit gives one wound using its first school"), F.Lua.ExecuteString(TEXT(R"LUA(
        assert(#PortraitRows==2 and #PortraitRows[1]==5)
        local r=PortraitRows[1]
        assert(r[1]=='player' and r[2]=='WOUND' and r[3]=='' and r[4]==17 and r[5]==1)
        assert(tonumber(PortraitInk:GetText())==17)
        local r,g,b=PortraitInk:GetTextColor(); assert(r==1 and g==1 and b==1)
    )LUA")));
    Handler.HandlePacket(0x014A, Swing(4, 1, 10, 0));
    Handler.HandlePacket(0x014A, Swing(3, 1, 9, 0));
    Handler.HandlePacket(0x014A, Swing(1, 0, 0, 0x10));
    TestTrue(TEXT("Only player and pet portraits receive their valid hits and the native miss state"), F.Lua.ExecuteString(TEXT(R"LUA(
        assert(#PortraitRows==4 and PortraitRows[3][1]=='pet' and PortraitRows[3][4]==9)
        local r=PortraitRows[4]
        assert(r[1]=='player' and r[2]=='MISS' and r[3]=='' and r[4]==0 and r[5]==1)
        assert(PortraitInk:GetText()=='Miss')
    )LUA")));

    TArray<uint8> Heal{1,1,1,1};
    U32(Heal,2050); U32(Heal,21); U32(Heal,2); U32(Heal,0); Heal.Append({1,0});
    Handler.HandlePacket(0x0150, Heal);
    TestTrue(TEXT("A heal uses the packet amount, critical flag and physical mask"), F.Lua.ExecuteString(TEXT(R"LUA(
        local r=PortraitRows[5]
        assert(#PortraitRows==5 and r[1]=='player' and r[2]=='HEAL' and r[3]=='CRITICAL' and r[4]==21 and r[5]==1)
        assert(tonumber(PortraitInk:GetText())==21)
        local r,g,b=PortraitInk:GetTextColor(); assert(r==0 and g==1 and b==0)
    )LUA")));

    TArray<uint8> Spell{1,1,1,2};
    U32(Spell,133); U32(Spell,29); U32(Spell,0); Spell.Add(4);
    U32(Spell,0); U32(Spell,0); Spell.Append({0,0}); U32(Spell,0); U32(Spell,0); Spell.Add(0);
    Handler.HandlePacket(0x0250, Spell);
    TestTrue(TEXT("A spell wound retains its damage school, and the history cursor does not replay feedback"), F.Lua.ExecuteString(TEXT(R"LUA(
        local r=PortraitRows[6]
        assert(#PortraitRows==6 and r[1]=='player' and r[2]=='WOUND' and r[3]=='' and r[4]==29 and r[5]==4)
        local r,g,b=PortraitInk:GetTextColor(); assert(r==1 and g==1 and b==0)
        assert(CombatLogSetCurrentEntry(0,true) and CombatLogGetCurrentEntry() and #PortraitRows==6)
    )LUA")));
    return true;
}
#endif
