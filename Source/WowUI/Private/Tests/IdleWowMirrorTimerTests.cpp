#include "Misc/AutomationTest.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/Image.h"
#include "Components/TextBlock.h"
#include "Engine/GameInstance.h"
#include "Misc/ScopeExit.h"
#include "Subsystems/SubsystemCollection.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"
#include "WowUIManager.h"
#include "../WowMirrorTimerUi.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowMirrorTimerTest, "WowUnreal.Hud.MirrorTimer",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowMirrorTimerTest::RunTest(const FString&)
{
    TStrongObjectPtr<UGameInstance> Instance(NewObject<UGameInstance>());
    TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>(Instance.Get()));
    TStrongObjectPtr<UWowUIManager> UI(NewObject<UWowUIManager>(Instance.Get()));
    TStrongObjectPtr<UCanvasPanel> Canvas(NewObject<UCanvasPanel>());
    FSubsystemCollection<UGameInstanceSubsystem> Subsystems;
    UI->Initialize(Subsystems);
    ON_SCOPE_EXIT { UI->Deinitialize(); };

    auto& Lua = *UI->GetLuaVM();
    auto& Frames = *UI->GetFrameManager();
    auto& Events = *UI->GetEventSystem();
    Frames.Initialize(Canvas.Get());
    Events.CreateFrameObject(Frames.FindFrame(TEXT("UIParent")), TEXT("UIParent"));
    UI->SetConnectionManager(Connection.Get());

    const auto CheckLua = [&](const TCHAR* Label, const TCHAR* Script)
    {
        return TestTrue(Label, Lua.ExecuteString(Script, TEXT("=MirrorTimerTest")));
    };
    if (!CheckLua(TEXT("Create mirrors using the FrameXML event and progress interfaces"), TEXT(R"lua(
        BREATH_LABEL = 'Localized breath'
        EXHAUSTION_LABEL = 'Localized fatigue'
        MIRRORTIMER_NUMTIMERS = 3
        starts, pauses, stops = 0, 0, 0

        function MirrorTimer_Show(token, value, maximum, scale, paused, label)
            local spare, match
            for index = 1, MIRRORTIMER_NUMTIMERS do
                local frame = _G['MirrorTimer'..index]
                if frame:IsShown() and frame.timer == token then match = frame end
                if not frame:IsShown() and not spare then spare = frame end
            end
            local frame = match or spare
            assert(frame)
            frame.timer = token
            frame.caption:SetText(label)
            frame.paused = paused == 1 and 1 or nil
            frame.bar:SetMinMaxValues(0, maximum / 1000)
            frame.bar:SetValue(value / 1000)
            frame:Show()
        end

        function MirrorTimerFrame_OnEvent(frame, event, token)
            assert(event == 'MIRROR_TIMER_STOP')
            if frame.timer == token then
                frame.timer = nil
                frame:Hide()
            end
        end

        for index = 1, MIRRORTIMER_NUMTIMERS do
            local name = 'MirrorTimer'..index
            local frame = CreateFrame('Frame', name, UIParent)
            frame:SetSize(200, 26)
            frame:SetPoint('TOP', UIParent, 'TOP', 0, -96)
            frame:Hide()
            frame:CreateTexture(name..'Background', 'BACKGROUND'):SetAllPoints()
            frame.caption = frame:CreateFontString(name..'Text', 'OVERLAY','TextStatusBarText')
            frame.caption:SetPoint('TOP')
            frame.bar = CreateFrame('StatusBar', name..'StatusBar', frame)
            frame.bar:SetAllPoints()
            frame.bar:SetFrameLevel(frame.bar:GetFrameLevel() - 1)
            frame:RegisterEvent('MIRROR_TIMER_PAUSE')
            frame:RegisterEvent('MIRROR_TIMER_STOP')
            frame:RegisterEvent('PLAYER_ENTERING_WORLD')
            frame:SetScript('OnEvent', function(...) MirrorTimerFrame_OnEvent(...) end)
        end

        local listener = CreateFrame('Frame', nil, UIParent)
        listener:RegisterEvent('MIRROR_TIMER_START')
        listener:RegisterEvent('MIRROR_TIMER_PAUSE')
        listener:RegisterEvent('MIRROR_TIMER_STOP')
        listener:SetScript('OnEvent', function(_, event, ...)
            local token, value, maximum, scale, paused, label = ...
            if event == 'MIRROR_TIMER_START' then
                assert(arg1 == token and arg5 == paused)
                assert(type(scale) == 'number' and type(paused) == 'number')
                local slot = token == 'BREATH' and 2 or 1
                local current, stored, cap, rate, frozen, text = GetMirrorTimerInfo(slot)
                assert(current == token and stored == value and cap == maximum and rate == scale)
                assert(paused == frozen and label == text)
                starts = starts + 1
                MirrorTimer_Show(...)
            elseif event == 'MIRROR_TIMER_PAUSE' then
                assert(token == 'BREATH' and (value == 0 or value == 1))
                assert(select(5, GetMirrorTimerInfo(2)) == value)
                pauses = pauses + 1
            else
                local slot = token == 'BREATH' and 2 or 1
                assert(GetMirrorTimerInfo(slot) == 'UNKNOWN')
                stops = stops + 1
            end
        end)
        assert(GetMirrorTimerInfo(2) == 'UNKNOWN')
        assert(GetMirrorTimerProgress('breath') == 0)
        assert(not pcall(GetMirrorTimerInfo, 0) and not pcall(GetMirrorTimerProgress, 'invalid'))
    )lua"))) return false;
    WowMirrorTimerUi::FixFrameHandlers(Lua);

    auto& Handler = Connection->PacketHandler;
    // Wire payloads are little-endian 12340 values. Breath starts at 180000 ms.
    const TArray<uint8> Start = {1,0,0,0, 0x20,0xbf,2,0, 0x20,0xbf,2,0, 0xff,0xff,0xff,0xff, 0, 0,0,0,0};
    const TArray<uint8> Refill = {1,0,0,0, 0xc0,0xd4,1,0, 0x20,0xbf,2,0, 10,0,0,0, 0, 0,0,0,0};
    const TArray<uint8> Pause = {1,0,0,0,1};
    const TArray<uint8> Resume = {1,0,0,0,0};
    const TArray<uint8> Stop = {1,0,0,0};
    Handler.HandlePacket(0x01d9, Start);
    CheckLua(TEXT("Early packet populates Lua state without firing an event into the loading UI"), TEXT(
        "assert(starts == 0 and GetMirrorTimerInfo(2) == 'BREATH' and not MirrorTimer1:IsShown())"));
    UI->bUILoaded = true;
    Events.FireEvent(TEXT("PLAYER_ENTERING_WORLD"));
    CheckLua(TEXT("The active timer restores through world entry even with inactive neighbors"), TEXT(
        "assert(MirrorTimer1:IsShown() and MirrorTimer1.timer == 'BREATH' and MirrorTimer1Text:GetText() == BREATH_LABEL)"));

    const int64 BarHandle = Frames.FindFrame(TEXT("MirrorTimer1StatusBar"));
    const int64 OwnerHandle = Frames.FindFrame(TEXT("MirrorTimer1"));
    const auto* Bar = Frames.GetWidgetForHandle(BarHandle);
    const auto* Background = Frames.GetNamedTexture(TEXT("MirrorTimer1Background"));
    const auto* Caption = Frames.GetNamedFontString(TEXT("MirrorTimer1Text"));
    if (!TestNotNull(TEXT("FrameXML created the breath status bar"), Bar) ||
        !TestNotNull(TEXT("FrameXML created the breath background"), Background) ||
        !TestNotNull(TEXT("FrameXML created the breath caption"), Caption)) return false;
    const auto* BarSlot = Cast<UCanvasPanelSlot>(Bar->Slot);
    const auto* BackgroundSlot = Cast<UCanvasPanelSlot>(Background->Slot);
    const auto* CaptionSlot = Cast<UCanvasPanelSlot>(Caption->Slot);
    if (!TestNotNull(TEXT("Status bar shares its owner's canvas"), BarSlot) ||
        !TestNotNull(TEXT("Background has a paint slot"), BackgroundSlot) ||
        !TestNotNull(TEXT("Caption has a paint slot"), CaptionSlot)) return false;
    const FVector2D CaptionSize = Frames.GetRegionSize(TEXT("MirrorTimer1Text"));
    TestTrue(TEXT("The localized caption has a visible text region"), Caption->IsVisible() && CaptionSize.X > 1 && CaptionSize.Y > 1);
    TestTrue(TEXT("Same-level bar paints over the background and under the caption"),
        BackgroundSlot->GetZOrder() < BarSlot->GetZOrder() && BarSlot->GetZOrder() < CaptionSlot->GetZOrder());
    const int32 OwnerLevel = Frames.GetFrameDef(OwnerHandle)->FrameLevel;
    Frames.SetFrameLevel(BarHandle, OwnerLevel + 1);
    TestTrue(TEXT("A higher-level status bar still paints over its parent's overlay"), BarSlot->GetZOrder() > CaptionSlot->GetZOrder());
    Frames.SetFrameLevel(BarHandle, OwnerLevel);

    const auto* Timer = Handler.GetMirrorTimer(1);
    if (!TestNotNull(TEXT("Breath packet populated slot 1"), Timer)) return false;
    TestEqual(TEXT("One second of breathing consumes one second from the bar"), Timer->ProgressAt(Timer->UpdatedAt + 1.0005), 179000.0);

    Handler.HandlePacket(0x01da, Pause);
    CheckLua(TEXT("Pause freezes the native timer and updates the shown status bar"), TEXT(R"lua(
        frozenProgress = GetMirrorTimerProgress("BREATH")
        assert(pauses == 1 and MirrorTimer1.paused == 1 and MirrorTimer1:IsShown())
        assert(math.abs(MirrorTimer1.bar:GetValue() - frozenProgress / 1000) < 0.0001)
    )lua"));
    Timer = Handler.GetMirrorTimer(1);
    if (!TestNotNull(TEXT("Pause retains the timer"), Timer)) return false;
    TestEqual(TEXT("Pause preserves progress over elapsed wall time"), Timer->ProgressAt(Timer->UpdatedAt + 600.0), Timer->ValueMilliseconds);
    Handler.HandlePacket(0x01da, Resume);
    CheckLua(TEXT("Resume releases the visible pause and begins from frozen progress"), TEXT(
        "assert(pauses == 2 and MirrorTimer1.paused == nil and select(2, GetMirrorTimerInfo(2)) == frozenProgress)"));

    Handler.HandlePacket(0x01d9, Refill);
    CheckLua(TEXT("Refill replaces the first timer and publishes the new scale"), TEXT(R"lua(
        local name, value, max, scale, paused = GetMirrorTimerInfo(2)
        assert(starts == 1 and name == 'BREATH' and value == 120000 and max == 180000 and scale == 10 and paused == 0)
        assert(MirrorTimer1:IsShown() and not MirrorTimer2:IsShown() and MirrorTimer1.bar:GetValue() == 120)
    )lua"));
    Timer = Handler.GetMirrorTimer(1);
    if (!TestNotNull(TEXT("Refill retains the timer"), Timer)) return false;
    TestEqual(TEXT("One second above water restores ten seconds of air"), Timer->ProgressAt(Timer->UpdatedAt + 1.0005), 130000.0);

    TArray<uint8> Invalid = Refill;
    Invalid.Pop();
    Handler.HandlePacket(0x01d9, Invalid);
    Invalid = Refill;
    Invalid[0] = 3;
    Handler.HandlePacket(0x01d9, Invalid);
    Handler.HandlePacket(0x01da, {1,0,0,0,2});
    Handler.HandlePacket(0x01db, {1,0,0,0,0});
    CheckLua(TEXT("Malformed packets change neither state nor events"), TEXT(
        "assert(starts == 1 and pauses == 2 and stops == 0 and select(4, GetMirrorTimerInfo(2)) == 10)"));

    TArray<uint8> Fatigue = Start;
    Fatigue[0] = 0;
    Fatigue[16] = 1;
    Handler.HandlePacket(0x01d9, Fatigue);
    Handler.HandlePacket(0x01db, Stop);
    CheckLua(TEXT("Stopping breath hides its frame with the separate, initially paused mirror still shown"), TEXT(R"lua(
        assert(stops == 1 and GetMirrorTimerInfo(2) == 'UNKNOWN' and GetMirrorTimerProgress('BREATH') == 0)
        assert(not MirrorTimer1:IsShown() and MirrorTimer2:IsShown() and MirrorTimer2.paused == 1)
        assert(MirrorTimer2.timer == 'EXHAUSTION' and MirrorTimer2Text:GetText() == EXHAUSTION_LABEL)
    )lua"));
    Connection->Disconnect();
    CheckLua(TEXT("Disconnect clears the remaining timer and its frame"), TEXT(
        "assert(stops == 2 and not MirrorTimer2:IsShown() and GetMirrorTimerInfo(1) == 'UNKNOWN')"));
    return true;
}
#endif
