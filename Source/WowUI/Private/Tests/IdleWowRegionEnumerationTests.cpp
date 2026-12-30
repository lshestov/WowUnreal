#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
#include "../LuaApi/LuaApiRegistry.h"
#include "Components/CanvasPanel.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Mpq/MpqManager.h"
#include "UObject/StrongObjectPtr.h"
#include "WowAssetCache.h"
#include "WowEventSystem.h"
#include "WowFrameManager.h"
#include "WowFrameXmlParser.h"
#include "WowLuaVM.h"

namespace
{
struct FRegionFixture
{
    FWowLuaVM Lua;
    FWowFrameManager Frames;
    FWowEventSystem Events;
    FWowLuaContext Context;
    TStrongObjectPtr<UCanvasPanel> Canvas{NewObject<UCanvasPanel>()};

    bool Initialize()
    {
        if (!Lua.Initialize()) return false;
        Context.FrameManager = &Frames;
        Context.EventSystem = &Events;
        WowLuaApi::SetContext(Lua.GetState(), &Context);
        Events.SetLuaVM(&Lua);
        Events.SetFrameManager(&Frames);
        Frames.SetEventSystem(&Events);
        Frames.Initialize(Canvas.Get());
        Events.CreateFrameObject(Frames.FindFrame(TEXT("UIParent")), TEXT("UIParent"));
        return true;
    }

    ~FRegionFixture()
    {
        if (Lua.GetState()) WowLuaApi::ClearContext(Lua.GetState());
        Lua.Shutdown();
    }
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowRegionSequenceTest, "WowUnreal.Hud.GetRegions.Sequence",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowRegionSequenceTest::RunTest(const FString&)
{
    FRegionFixture F;
    if (!TestTrue(TEXT("Initialize FrameXML Lua"), F.Initialize())) return false;

    const char* Xml = R"XML(<Ui>
      <Frame name="QaRegionBase" virtual="true">
        <Layers>
          <Layer level="OVERLAY">
            <FontString name="$parentBaseText" text="Base"/>
            <Texture parentKey="baseTexture" hidden="true"/>
          </Layer>
          <Layer level="BACKGROUND"><Texture name="$parentBackground"/></Layer>
        </Layers>
      </Frame>
      <Frame name="QaRegionNested" virtual="true" inherits="QaRegionBase">
        <Layers><Layer level="OVERLAY"><FontString parentKey="nestedText" text="Nested"/></Layer></Layers>
      </Frame>
      <Frame name="QaRegionSecond" virtual="true">
        <Layers><Layer level="BACKGROUND"><Texture name="$parentSecondTexture"/></Layer></Layers>
      </Frame>
      <Frame name="QaRegions" parent="UIParent" inherits="QaRegionNested,QaRegionSecond">
        <Layers>
          <Layer level="OVERLAY">
            <FontString parentKey="ownText"/>
            <Texture name="$parentOwnTexture"/>
          </Layer>
        </Layers>
        <Frames>
          <Frame parentKey="child"><Layers><Layer><Texture/></Layer></Layers></Frame>
        </Frames>
        <Scripts><OnLoad>
          local first, second = self:GetRegions()
          self.loadedRegions = first == QaRegionsBaseText and second == self.baseTexture
        </OnLoad></Scripts>
      </Frame>
    </Ui>)XML";
    TArray<uint8> Bytes;
    Bytes.Append(reinterpret_cast<const uint8*>(Xml), FCStringAnsi::Strlen(Xml));
    const auto Definitions = FWowFrameXmlParser::ParseXml(Bytes, TEXT("RegionsFixture.xml"));
    if (!TestEqual(TEXT("Three virtual templates and one concrete frame"), Definitions.Num(), 4)) return false;
    for (const FWowXmlDirective& Definition : Definitions) F.Frames.CreateFrame(Definition.FrameDef);

    TestTrue(TEXT("Return direct, canonical objects in registration order"), F.Lua.ExecuteString(TEXT(R"LUA(
        local frame=QaRegions
        assert(frame.loadedRegions, 'OnLoad saw the ordered objects')
        local function check(f,...)
            assert(f:GetNumRegions()==select('#',...))
            assert(select('#',f:GetRegions())==select('#',...))
            local actual={f:GetRegions()}
            for i=1,select('#',...) do assert(actual[i]==select(i,...), 'region '..i) end
        end
        local first, hidden, background, nested, extra, ownText, ownTexture=frame:GetRegions()
        check(frame,QaRegionsBaseText,frame.baseTexture,QaRegionsBackground,frame.nestedText,
            QaRegionsSecondTexture,frame.ownText,QaRegionsOwnTexture)
        assert(first:GetObjectType()=='FontString' and hidden:GetObjectType()=='Texture')
        assert(hidden:GetName()==nil and nested:GetName()==nil and ownText:GetName()==nil)
        assert(not hidden:IsShown() and hidden:GetParent()==frame)
        local child=frame.child
        assert(frame:GetNumChildren()==1 and frame:GetChildren()==child and child:GetNumRegions()==1)
        local childRegion=child:GetRegions()
        assert(childRegion~=hidden and childRegion:GetParent()==child)

        local other=CreateFrame('Frame','QaRegionOther',UIParent)
        check(other)
        local anchor=other:CreateTexture('QaRegionAnchor','OVERLAY')
        local newText=frame:CreateFontString(nil,'BACKGROUND')
        local newTexture=frame:CreateTexture(nil,'BORDER')
        check(frame,first,hidden,background,nested,extra,ownText,ownTexture,newText,newTexture)
        assert(newText:GetName()==nil and newTexture:GetName()==nil)

        hidden:SetParent(frame)
        hidden:SetDrawLayer('HIGHLIGHT')
        newText:Hide()
        check(frame,first,hidden,background,nested,extra,ownText,ownTexture,newText,newTexture)
        hidden:SetParent(other)
        ownText:SetParent('QaRegionOther')
        check(frame,first,background,nested,extra,ownTexture,newText,newTexture)
        check(other,anchor,hidden,ownText)
        assert(hidden:GetParent()==other and ownText:GetParent()==other)
        assert(not pcall(hidden.SetParent,hidden,nil) and not pcall(hidden.SetParent,hidden,{}))
        check(other,anchor,hidden,ownText)
        hidden:SetParent(frame)
        check(frame,first,background,nested,extra,ownTexture,newText,newTexture,hidden)
        check(child,childRegion)

        local recorded=QaRegionsOwnTexture
        QaRegionsOwnTexture={}
        assert(select(5,frame:GetRegions())==recorded)
        QaRegionsOwnTexture=recorded
        assert(not pcall(frame.GetRegions,hidden))

        local many=CreateFrame('Frame',nil,UIParent)
        local large={}
        for i=1,80 do large[i]=many:CreateTexture(nil,'OVERLAY') end
        check(many,unpack(large))
        assert(coroutine.wrap(function() return many:GetRegions() end)()==large[1])
    )LUA")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowRegionWorldMapTest, "WowUnreal.Hud.GetRegions.WorldMap12340",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowRegionWorldMapTest::RunTest(const FString&)
{
    FString DataPath;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open local build-12340 archives"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath) && Mpq.Initialize(DataPath))) return false;

    const FString File = TEXT("Interface\\FrameXML\\WorldMapFrameTemplates.xml");
    TArray<uint8> Bytes;
    if (!TestTrue(TEXT("Read the original world-map XML"), Mpq.ReadFile(File, Bytes))) return false;
    FWowAssetCache Cache;

    FRegionFixture F;
    if (!TestTrue(TEXT("Initialize FrameXML Lua"), F.Initialize())) return false;
    F.Frames.SetMpqManager(&Mpq);
    F.Frames.SetAssetCache(&Cache);
    bool bFound = false;
    for (const FWowXmlDirective& Definition : FWowFrameXmlParser::ParseXml(Bytes, File))
    {
        if (Definition.Type == FWowXmlDirective::EType::Frame &&
            Definition.FrameDef.Name == TEXT("WorldMapDebugObjectTemplate") && Definition.FrameDef.bVirtual)
        {
            F.Frames.CreateFrame(Definition.FrameDef);
            bFound = true;
            break;
        }
    }
    if (!TestTrue(TEXT("Original virtual map marker template exists"), bFound)) return false;
    TestTrue(TEXT("The stock OnLoad can capture its unnamed texture as the first return"),
        F.Lua.ExecuteString(TEXT(R"LUA(
            local map=CreateFrame('Button','QaRegionWorldMap',UIParent)
            local marker=CreateFrame('Frame',nil,map,'WorldMapDebugObjectTemplate')
            assert(marker:GetNumRegions()==1 and select('#',marker:GetRegions())==1)
            local texture=marker:GetRegions()
            assert(texture==marker.texture and texture:GetObjectType()=='Texture')
            assert(texture:GetName()==nil and texture:GetParent()==marker)
            assert(texture:GetTexture():find('UI%-RaidFrame%-Threat'))
            local label=marker:CreateFontString(nil,'BACKGROUND')
            local first, second=marker:GetRegions()
            assert(first==texture and second==label and marker:GetNumRegions()==2)
            assert(map:GetNumRegions()==0 and map:GetChildren()==marker)
        )LUA")));
    return true;
}
#endif
