#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "Components/CanvasPanel.h"
#include "Components/Image.h"
#include "UObject/StrongObjectPtr.h"
#include "WowEventSystem.h"
#include "WowFrameManager.h"
#include "WowFrameXmlParser.h"
#include "WowLuaVM.h"
#include "../LuaApi/LuaApiRegistry.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowHudColorSelect, "WowUnreal.Hud.ColorSelect",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowHudColorSelect::RunTest(const FString&)
{
    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Initialize the isolated Lua state"), Lua.Initialize(false))) return false;
    WowLuaApi::RegisterAll(Lua.GetState());
    FWowFrameManager Frames;
    FWowEventSystem Events;
    FWowLuaContext Context;
    TStrongObjectPtr<UCanvasPanel> Root(NewObject<UCanvasPanel>());
    Context.FrameManager = &Frames;
    Context.EventSystem = &Events;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); Lua.Shutdown(); };
    Events.SetLuaVM(&Lua);
    Events.SetFrameManager(&Frames);
    Frames.SetEventSystem(&Events);
    Frames.Initialize(Root.Get());
    Events.CreateFrameObject(Frames.FindFrame(TEXT("UIParent")), TEXT("UIParent"));

    const char* Xml = R"XML(<Ui>
      <ColorSelect name="TestPicker" parent="UIParent" enableMouse="true">
        <Size x="220" y="160"/><Anchors><Anchor point="CENTER"/></Anchors>
        <ColorWheelTexture name="TestPickerWheel">
          <Size x="128" y="128"/><Anchors><Anchor point="TOPLEFT" x="10" y="-10"/></Anchors>
        </ColorWheelTexture>
        <ColorWheelThumbTexture><Size x="10" y="10"/></ColorWheelThumbTexture>
        <ColorValueTexture name="TestPickerRamp">
          <Size x="32" y="128"/><Anchors><Anchor point="LEFT" relativeTo="TestPickerWheel" relativePoint="RIGHT" x="14"/></Anchors>
        </ColorValueTexture>
        <ColorValueThumbTexture><Size x="48" y="14"/></ColorValueThumbTexture>
        <Scripts><OnColorSelect>
          assert(type(r)=='number' and type(g)=='number' and type(b)=='number');
          self.calls=(self.calls or 0)+1; self.rgb={r,g,b};
        </OnColorSelect></Scripts>
      </ColorSelect>
    </Ui>)XML";
    TArray<uint8> Bytes;
    Bytes.Append(reinterpret_cast<const uint8*>(Xml), FCStringAnsi::Strlen(Xml));
    const auto Definitions = FWowFrameXmlParser::ParseXml(Bytes, TEXT("ColorSelectFixture"));
    if (!TestEqual(TEXT("Parse the color-select fixture"), Definitions.Num(), 1)) return false;
    const auto Handle = Frames.CreateFrame(Definitions[0].FrameDef);
    Frames.RefreshLayout();

    const auto* WheelArt = Frames.GetNamedTexture(TEXT("TestPickerWheel"));
    const auto* RampArt = Frames.GetNamedTexture(TEXT("TestPickerRamp"));
    if (!TestTrue(TEXT("The stock texture elements have visible procedural brushes"),
        WheelArt && RampArt && WheelArt->GetBrush().DrawAs == ESlateBrushDrawType::Image
        && RampArt->GetBrush().DrawAs == ESlateBrushDrawType::Image
        && WheelArt->GetRenderOpacity() == 1 && RampArt->GetRenderOpacity() == 1)) return false;
    TestTrue(TEXT("The ColorSelect metatable is typed and dispatches numeric XML parameters"), Lua.ExecuteString(TEXT(R"LUA(
        assert(TestPicker:IsObjectType('ColorSelect') and TestPicker:IsObjectType('Frame'))
        assert(CreateFrame('Frame').SetColorRGB==nil)
        local anonymous=CreateFrame('ColorSelect'); assert(anonymous:IsObjectType('ColorSelect'))
        TestPicker:SetColorRGB(1.5,-1,.5)
        local r,g,b=TestPicker:GetColorRGB()
        assert(TestPicker.calls==1 and TestPicker.rgb[1]==r and TestPicker.rgb[2]==g and TestPicker.rgb[3]==b)
        assert(r==1 and g==0 and math.abs(b-.5)<1/255)
        TestPicker:SetColorRGB(1,1,1)
    )LUA")));

    const auto Wheel = Frames.GetRegionRect(TEXT("TestPickerWheel"));
    const auto Ramp = Frames.GetRegionRect(TEXT("TestPickerRamp"));
    const float Scale = Frames.GetScreenScale();
    const auto Point = [&](double X, double Y) { Frames.UpdateMouseHover(X * Scale, Y * Scale); };
    const double WheelMiddle = Wheel.Y + Wheel.W * .5;
    Point(Wheel.X + Wheel.Z * .25, WheelMiddle);
    Frames.DispatchMouseDown(Handle, TEXT("LeftButton"));
    Point(Wheel.X - 30, WheelMiddle);
    TestEqual(TEXT("A drag past the left edge clamps to saturated red"), Frames.GetColorSelectRgb(Handle), FColor::Red);
    Frames.DispatchMouseUp(-1, TEXT("LeftButton"));
    Point(Wheel.X + Wheel.Z * .95, WheelMiddle);
    TestEqual(TEXT("Pointer movement after release keeps the selected color"), Frames.GetColorSelectRgb(Handle), FColor::Red);
    Point(Ramp.X + Ramp.Z * .5, Ramp.Y + Ramp.W * .5);
    Frames.DispatchMouseDown(Handle, TEXT("LeftButton"));
    const auto Dim = Frames.GetColorSelectRgb(Handle);
    TestTrue(TEXT("The value ramp preserves hue and saturation"), Dim.R >= 127 && Dim.R <= 128 && Dim.G == 0 && Dim.B == 0);
    Frames.SetFrameVisible(Handle, false);
    Frames.SetFrameVisible(Handle, true);
    Point(Ramp.X + Ramp.Z * .5, Ramp.Y + Ramp.W);
    TestEqual(TEXT("Hiding the picker releases its tracking"), Frames.GetColorSelectRgb(Handle), Dim);
    return true;
}
#endif
