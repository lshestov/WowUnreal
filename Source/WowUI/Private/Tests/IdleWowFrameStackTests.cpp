#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
#include "../LuaApi/LuaApiRegistry.h"
#include "Components/CanvasPanel.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/ScopeExit.h"
#include "Mpq/MpqManager.h"
#include "UObject/StrongObjectPtr.h"
#include "WowAssetCache.h"
#include "WowEventSystem.h"
#include "WowFrameManager.h"
#include "WowFrameXmlParser.h"
#include "WowLuaVM.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowFrameStackTest, "WowUnreal.Hud.FrameStack",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowFrameStackTest::RunTest(const FString&)
{
    FString Path;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open the local 12340 UI data"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Path) && Mpq.Initialize(Path))) return false;
    FWowLuaVM Lua;
    if (!Lua.Initialize()) return false;
    FWowFrameManager Frames;
    FWowEventSystem Events;
    FWowAssetCache Cache;
    FWowLuaContext Context;
    const TStrongObjectPtr<UCanvasPanel> Canvas(NewObject<UCanvasPanel>());
    Context.EventSystem = &Events;
    Context.FrameManager = &Frames;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); Lua.Shutdown(); };
    Events.SetLuaVM(&Lua);
    Events.SetFrameManager(&Frames);
    Frames.SetEventSystem(&Events);
    Frames.SetMpqManager(&Mpq);
    Frames.SetAssetCache(&Cache);
    Frames.Initialize(Canvas.Get());
    Events.CreateFrameObject(Frames.FindFrame(TEXT("UIParent")), TEXT("UIParent"));

    // Load the real diagnostic's handlers and tooltip template. Other DebugTools panels
    // have unrelated dependencies and are covered by the stock slash command route.
    for (const TCHAR* File : {TEXT("Interface\\FrameXML\\GlobalStrings.lua"), TEXT("Interface\\FrameXML\\Constants.lua"),
        TEXT("Interface\\FrameXML\\GameTooltip.lua"),
        TEXT("Interface\\AddOns\\Blizzard_DebugTools\\Blizzard_DebugTools.lua")})
    {
        TArray<uint8> Bytes;
        if (!TestTrue(File, Mpq.ReadFile(File, Bytes) && Lua.ExecuteBuffer(Bytes, File))) return false;
    }

    if (!Lua.ExecuteString(TEXT(R"LUA(
        CONTAINER_OFFSET_X, CONTAINER_OFFSET_Y = 0, 0
        WorldFrame = CreateFrame('Frame','WorldFrame',UIParent)
        WorldFrame:SetAllPoints(UIParent)
        local function row(name, strata, level, x, parent)
            local f = CreateFrame('Frame', name, parent or UIParent)
            f:SetSize(85, 40)
            f:SetPoint('TOPLEFT', parent or UIParent, 'TOPLEFT', x or 40, -44)
            f:SetFrameStrata(strata)
            f:SetFrameLevel(level)
            return f
        end
        local top = row('QAStackTop','DIALOG',2)
        top:EnableMouse(false)
        local alpha = row('QAStackAlpha','HIGH',30)
        local zulu = row('QAStackZulu','HIGH',30)
        alpha:EnableMouse(true)
        zulu:EnableMouse(true)
        row('QAStackLow','LOW',70)
        local parent = row('QAStackHiddenParent','MEDIUM',10)
        parent:Hide()
        local child = CreateFrame('Frame','QAStackHiddenChild',parent)
        child:SetAllPoints(parent)
        local scroll = CreateFrame('ScrollFrame','QAStackScroll',UIParent)
        scroll:SetSize(20,40)
        scroll:SetPoint('TOPLEFT',UIParent,'TOPLEFT',220,-44)
        local content = CreateFrame('Frame','QAStackClipped',scroll)
        content:SetSize(85,40)
        content:SetPoint('TOPLEFT',scroll,'TOPLEFT')
        scroll:SetScrollChild(content)
        row('QAStackSecond','MEDIUM',20,250)
        assert(not pcall(top.SetFrameStack,top))
    )LUA"))) return false;

    const TCHAR* XmlPaths[] = {
        TEXT("Interface\\FrameXML\\GameTooltipTemplate.xml"),
        TEXT("Interface\\AddOns\\Blizzard_DebugTools\\Blizzard_DebugTools.xml")
    };
    for (int32 Index = 0; Index < UE_ARRAY_COUNT(XmlPaths); ++Index)
    {
        TArray<uint8> Bytes;
        if (!TestTrue(XmlPaths[Index], Mpq.ReadFile(XmlPaths[Index], Bytes))) return false;
        const FString Required = Index == 0 ? TEXT("GameTooltipTemplate") : TEXT("FrameStackTooltip");
        const auto Definitions = FWowFrameXmlParser::ParseXml(Bytes, XmlPaths[Index]);
        const auto* Definition = Definitions.FindByPredicate([&](const FWowXmlDirective& Entry)
        {
            return Entry.Type == FWowXmlDirective::EType::Frame && Entry.FrameDef.Name == Required;
        });
        if (!TestNotNull(*Required, Definition)) return false;
        Frames.CreateFrame(Definition->FrameDef);
    }

    const float Scale = Frames.GetScreenScale();
    Frames.UpdateMouseHover(64 * Scale, 64 * Scale);
    TestEqual(TEXT("Normal hit testing passes through the top passive frame and uses paint order for ties"),
        Frames.GetMouseFocusHandle(), Frames.FindFrame(TEXT("QAStackZulu")));
    if (!TestTrue(TEXT("Stock show handler gets localized title, coordinates, strata and stable order"),
        Lua.ExecuteString(TEXT(R"LUA(
            QAStackUpdates = 0
            FrameStackTooltip:SetScript('OnTooltipSetFrameStack',function(self)
                assert(self:NumLines()>0)
                QAStackUpdates=QAStackUpdates+1
                if QAStackUpdates==1 then self:SetFrameStack(true) end
            end)
            function QAStackLines()
                local rows = {}
                for i=1,FrameStackTooltip:NumLines() do
                    rows[_G['FrameStackTooltipTextLeft'..i]:GetText()]=i
                end
                return rows
            end
            FrameStackTooltip_Toggle(false)
            assert(FrameStackTooltip:IsShown() and QAStackUpdates==1)
            assert(FrameStackTooltipTextLeft1:GetText()==DEBUG_FRAMESTACK)
            assert(FrameStackTooltipTextRight1:GetText()==string.format('(%.2f, %.2f)',GetCursorPosition()))
            local r=QAStackLines()
            assert(r.DIALOG < r[' <2> QAStackTop'] and r[' <2> QAStackTop'] < r.HIGH)
            assert(r.HIGH < r[' <30> QAStackAlpha'] and r[' <30> QAStackAlpha'] < r[' <30> QAStackZulu'])
            assert(r[' <30> QAStackZulu'] < r.LOW and r.LOW < r[' <70> QAStackLow'])
            assert(not r[' <10> QAStackHiddenParent'] and not r[' <11> QAStackHiddenChild'])
        )LUA")))) return false;

    if (!TestTrue(TEXT("Stock hidden mode includes the hidden branch with its own color"),
        Lua.ExecuteString(TEXT(R"LUA(
            FrameStackTooltip_Toggle(false)
            FrameStackTooltip_Toggle(true)
            local r=QAStackLines()
            assert(r[' <10> QAStackHiddenParent'] and r[' <11> QAStackHiddenChild'])
            local red,green,blue=_G['FrameStackTooltipTextLeft'..r[' <11> QAStackHiddenChild']]:GetTextColor()
            assert(math.abs(red-.4)<.01 and red==green and green==blue)
        )LUA")))) return false;

    Frames.UpdateMouseHover(270 * Scale, 64 * Scale);
    Events.TickOnUpdate(.11f);
    return TestTrue(TEXT("Stock timer replaces rows after pointer movement, respects the scroll clip and stops on hide"),
        Lua.ExecuteString(TEXT(R"LUA(
            local r=QAStackLines()
            assert(r[' <20> QAStackSecond'] and not r[' <2> QAStackTop'])
            for label in pairs(r) do assert(not label:find('QAStackClipped',1,true)) end
            assert(FrameStackTooltipTextRight1:GetText()==string.format('(%.2f, %.2f)',GetCursorPosition()))
            assert(QAStackUpdates==3)
            FrameStackTooltip_Toggle(false)
            assert(not FrameStackTooltip:IsShown())
        )LUA")));
}
#endif
