#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/Image.h"
#include "UObject/StrongObjectPtr.h"
#include "WowEventSystem.h"
#include "WowFrameManager.h"
#include "WowFrameXmlParser.h"
#include "WowLuaVM.h"
#include "../LuaApi/LuaApiRegistry.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowHiddenRegionAnchorTest, "WowUnreal.Hud.HiddenRegionAnchor",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowHiddenRegionAnchorTest::RunTest(const FString&)
{
    FWowLuaVM Lua;
    Lua.Initialize();
    FWowFrameManager Frames;
    FWowEventSystem Events;
    FWowLuaContext Context;
    Context.FrameManager = &Frames;
    Context.EventSystem = &Events;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    Events.SetLuaVM(&Lua);
    Events.SetFrameManager(&Frames);
    Frames.SetEventSystem(&Events);
    const TStrongObjectPtr<UCanvasPanel> Canvas{NewObject<UCanvasPanel>()};
    Frames.Initialize(Canvas.Get());
    Events.CreateFrameObject(Frames.FindFrame(TEXT("UIParent")), TEXT("UIParent"));
    ON_SCOPE_EXIT
    {
        WowLuaApi::ClearContext(Lua.GetState());
        Lua.Shutdown();
    };

    const char* Xml = R"XML(<Ui>
      <Frame name="AnchorOwner" parent="UIParent">
        <Size x="232" y="100"/>
        <Anchors><Anchor point="TOPLEFT" relativeTo="UIParent" x="250" y="-4"/></Anchors>
        <Frames>
          <Frame name="$parentTextureFrame" setAllPoints="true">
            <Layers>
              <Layer level="BACKGROUND">
                <FontString name="$parentLabel" justifyH="LEFT" text="Name">
                  <Size x="90" y="16"/>
                  <Anchors><Anchor point="TOPLEFT"/></Anchors>
                </FontString>
              </Layer>
              <Layer level="ARTWORK">
                <Texture name="$parentRaidTargetIcon" hidden="true">
                  <Size x="26" y="26"/>
                  <Anchors><Anchor point="CENTER" relativePoint="TOPRIGHT" x="-73" y="-14"/></Anchors>
                </Texture>
              </Layer>
            </Layers>
          </Frame>
        </Frames>
      </Frame>
    </Ui>)XML";
    TArray<uint8> Bytes;
    Bytes.Append(reinterpret_cast<const uint8*>(Xml), FCStringAnsi::Strlen(Xml));
    const auto Parsed = FWowFrameXmlParser::ParseXml(Bytes, TEXT("HiddenRegionAnchorFixture"));
    if (!TestEqual(TEXT("One frame definition"), Parsed.Num(), 1)) return false;
    Frames.CreateFrame(Parsed[0].FrameDef);

    const UImage* Icon = Frames.GetNamedTexture(TEXT("AnchorOwnerTextureFrameRaidTargetIcon"));
    if (!TestNotNull(TEXT("Named marker texture"), Icon)) return false;
    const UCanvasPanelSlot* Slot = Cast<UCanvasPanelSlot>(Icon->Slot);
    if (!TestNotNull(TEXT("Marker canvas slot"), Slot)) return false;
    TestTrue(TEXT("Marker belongs to the stretch child"),
        Icon->GetParent() == Frames.GetWidgetForHandle(Frames.FindFrame(TEXT("AnchorOwnerTextureFrame"))));
    TestTrue(TEXT("Authored marker starts collapsed"), Icon->GetVisibility() == ESlateVisibility::Collapsed);

    // Reading the Lua region rect re-anchors it and would hide a stale paint slot.
    const auto CheckSlot = [&](const TCHAR* Message, double Width)
    {
        const FVector2D Expected(Width - 73 - 13, 14 - 13);
        TestTrue(Message, Slot->GetPosition().Equals(Expected * Frames.GetUIScale(), 0.01));
    };
    CheckSlot(TEXT("Font setup during construction preserves the owner width"), 232);
    if (!TestTrue(TEXT("Resize while the marker is collapsed"), Lua.ExecuteString(TEXT("AnchorOwner:SetWidth(332)"))))
        return false;
    Frames.RefreshLayout();
    CheckSlot(TEXT("The visible layout pass skips the collapsed marker"), 232);
    if (!TestTrue(TEXT("Reveal the resized owner's marker"),
        Lua.ExecuteString(TEXT("AnchorOwnerTextureFrameRaidTargetIcon:Show()")))) return false;
    TestTrue(TEXT("Revealed region uses noninteractive paint visibility"),
        Icon->GetVisibility() == ESlateVisibility::HitTestInvisible);
    CheckSlot(TEXT("Reveal places the marker using the new right edge"), 332);
    return true;
}
#endif
