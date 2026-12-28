#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/ScopeExit.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/Image.h"
#include "Components/ProgressBar.h"
#include "Mpq/MpqManager.h"
#include "UObject/StrongObjectPtr.h"
#include "WowAssetCache.h"
#include "WowEventSystem.h"
#include "WowFrameManager.h"
#include "WowFrameXmlParser.h"
#include "WowLuaVM.h"
#include "../LuaApi/LuaApiRegistry.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowHudStatusBarTexture, "WowUnreal.Hud.StatusBarTexture",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowHudStatusBarTexture::RunTest(const FString&)
{
    FString DataPath;
    FMpqManager Mpq;
    if (!FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath) || !Mpq.Initialize(DataPath)) return false;
    TArray<uint8> Bytes;
    const FString File = TEXT("Interface\\AddOns\\Blizzard_AchievementUI\\Blizzard_AchievementUI.xml");
    if (!Mpq.ReadFile(File, Bytes)) return false;
    const auto Definitions = FWowFrameXmlParser::ParseXml(Bytes, File);
    const auto* Progress = Definitions.FindByPredicate([](const auto& Entry)
        { return Entry.FrameDef.Name == TEXT("AchievementProgressBarTemplate"); });
    const auto* Summary = Definitions.FindByPredicate([](const auto& Entry)
        { return Entry.FrameDef.Name == TEXT("AchievementFrameSummaryCategoryTemplate"); });
    if (!TestTrue(TEXT("Load both original status bar templates"), Progress && Summary)) return false;

    FWowLuaVM Lua;
    if (!Lua.Initialize(false)) return false;
    WowLuaApi::RegisterAll(Lua.GetState());
    FWowFrameManager Frames;
    FWowEventSystem Events;
    FWowLuaContext Context;
    FWowAssetCache Cache;
    TStrongObjectPtr<UCanvasPanel> Root(NewObject<UCanvasPanel>());
    Context.FrameManager = &Frames;
    Context.EventSystem = &Events;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); Lua.Shutdown(); };
    Events.SetLuaVM(&Lua);
    Events.SetFrameManager(&Frames);
    Frames.SetEventSystem(&Events);
    Frames.SetMpqManager(&Mpq);
    Frames.SetAssetCache(&Cache);
    Frames.Initialize(Root.Get());
    Events.CreateFrameObject(Frames.FindFrame(TEXT("UIParent")), TEXT("UIParent"));

    Frames.CreateFrame(Progress->FrameDef);
    auto NamedTemplate = Summary->FrameDef;
    NamedTemplate.Scripts.Reset();
    NamedTemplate.Children.Reset();
    Frames.CreateFrame(NamedTemplate);
    auto LegacyTemplate = Progress->FrameDef;
    LegacyTemplate.Name = TEXT("LegacyStatusBarTemplate");
    LegacyTemplate.Scripts.Reset();
    Frames.CreateFrame(LegacyTemplate);
    if (!TestTrue(TEXT("Run real Achievement progress OnLoad and expose the named summary region"), Lua.ExecuteString(TEXT(R"LUA(
        QABar=CreateFrame('StatusBar','QABar',UIParent,'AchievementProgressBarTemplate')
        QAFill=assert(QABar:GetStatusBarTexture())
        assert(QAFill:IsObjectType('Texture') and QAFill:GetParent()==QABar and QAFill:GetName()==nil)
        assert(QABar:GetStatusBarTexture()==QAFill and QAFill:GetDrawLayer()=='BORDER')
        assert(QABar:GetValue()==0 and not QAFill:IsShown())
        QABar:SetValue(37)
        QANamed=CreateFrame('StatusBar','QANamed',UIParent,'AchievementFrameSummaryCategoryTemplate')
        assert(QANamed:GetStatusBarTexture()==QANamedBar and QANamedBar:GetDrawLayer()=='BORDER')
        QALegacy=CreateFrame('StatusBar','QALegacy',UIParent,'LegacyStatusBarTemplate')
        QALegacy:SetMinMaxValues(0,100); QALegacy:SetValue(37)
    )LUA")))) return false;

    const auto Handle = Frames.FindFrame(TEXT("QABar"));
    const auto FillName = Frames.GetStatusBarTextureName(Handle);
    auto* Image = Frames.GetNamedTexture(FillName);
    const auto* Slot = Image ? Cast<UCanvasPanelSlot>(Image->Slot) : nullptr;
    auto* OldWidget = Frames.GetStatusBarWidget(Handle);
    auto* LegacyWidget = Frames.GetStatusBarWidget(Frames.FindFrame(TEXT("QALegacy")));
    if (!TestTrue(TEXT("Promotion leaves exactly one real fill and preserves the unrequested bar path"),
        Slot && OldWidget && LegacyWidget && Image->GetBrush().GetResourceObject()
        && OldWidget->GetWidgetStyle().FillImage.DrawAs == ESlateBrushDrawType::NoDrawType
        && LegacyWidget->GetWidgetStyle().FillImage.GetResourceObject()
        && Frames.GetStatusBarTextureName(Frames.FindFrame(TEXT("QALegacy"))).IsEmpty()
        && FMath::IsNearlyEqual(LegacyWidget->GetPercent(), .37f))) return false;
    Frames.RefreshLayout();
    TestEqual(TEXT("Actual image draws below the artwork border"), Slot->GetZOrder(), 100);
    TestTrue(TEXT("Actual image width follows rendered progress"), Lua.ExecuteString(TEXT(R"LUA(
        assert(QAFill:IsShown() and math.abs(QAFill:GetWidth()/QABar:GetWidth()-.37)<.005)
        QABar:SetWidth(300); QABar:SetHeight(22); QABar:SetValue(65)
        QAFill:SetVertexColor(.1,.2,.9)
        local r,g,b=QABar:GetStatusBarColor()
        assert(math.abs(r-.1)<.01 and math.abs(g-.2)<.01 and math.abs(b-.9)<.01)
        QAFill:SetDrawLayer('OVERLAY',2)
    )LUA")));
    Frames.RefreshLayout();
    TestEqual(TEXT("The Lua texture changes the canvas slot layer"), Slot->GetZOrder(), 302);
    TestTrue(TEXT("Resize, orientation, and zero progress preserve the canonical object"), Lua.ExecuteString(TEXT(R"LUA(
        assert(math.abs(QAFill:GetWidth()-195)<.05 and math.abs(QAFill:GetHeight()-22)<.05)
        QABar:SetOrientation('VERTICAL'); QABar:SetValue(25)
        assert(math.abs(QAFill:GetWidth()-300)<.05 and math.abs(QAFill:GetHeight()-5.5)<.05)
        QABar:SetValue(-20)
        assert(not QAFill:IsShown() and QABar:GetStatusBarTexture()==QAFill)
        QABar:SetValue(50); assert(QAFill:IsShown())
        QABar:SetStatusBarTexture([[Interface\PaperDollInfoFrame\UI-Character-Skills-Bar]])
        assert(QABar:GetStatusBarTexture()==QAFill and QAFill:GetDrawLayer()=='OVERLAY')
        QAReplacement=UIParent:CreateTexture('QAStatusReplacement','ARTWORK')
        QAReplacement:SetTexture(0,1,1); QAReplacement:SetVertexColor(.2,.3,.4)
        QABar:SetStatusBarTexture(QAReplacement,'BACKGROUND')
        assert(QABar:GetStatusBarTexture()==QAReplacement and QAReplacement:GetParent()==QABar)
        assert(QAReplacement:GetDrawLayer()=='BACKGROUND')
    )LUA")));
    TestNull(TEXT("The old texture no longer has a widget after replacement"), Frames.GetNamedTexture(FillName));
    return TestTrue(TEXT("A clear stays empty during progress changes and recoloring"), Lua.ExecuteString(TEXT(R"LUA(
        QABar:SetStatusBarTexture(nil); QABar:SetStatusBarColor(1,0,0); QABar:SetValue(80)
        assert(QABar:GetStatusBarTexture()==nil)
        QABar:SetStatusBarTexture([[Interface\TargetingFrame\UI-StatusBar]],'BORDER')
        assert(QABar:GetStatusBarTexture()~=QAFill and QABar:GetStatusBarTexture():GetDrawLayer()=='BORDER')
    )LUA")));
}
#endif
