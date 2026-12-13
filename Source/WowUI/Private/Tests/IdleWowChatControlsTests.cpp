#include "Misc/AutomationTest.h"
#include "WowFrameManager.h"
#include "WowEventSystem.h"
#include "WowLuaVM.h"
#include "../LuaApi/LuaApiRegistry.h"
#include "Components/CanvasPanel.h"
#include "Components/TextBlock.h"
#include "Mpq/MpqManager.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "UObject/StrongObjectPtr.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudChatControls, "WowUnreal.Hud.ChatControls",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FHudChatControls::RunTest(const FString&)
{
    FWowLuaVM Lua;
    Lua.Initialize();
    FWowFrameManager Frames;
    FWowEventSystem Events;
    FWowLuaContext Context;
    TStrongObjectPtr<UCanvasPanel> Root(NewObject<UCanvasPanel>());
    Context.FrameManager = &Frames;
    Context.EventSystem = &Events;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    Events.SetLuaVM(&Lua);
    Events.SetFrameManager(&Frames);
    Frames.SetEventSystem(&Events);
    Frames.Initialize(Root.Get());
    Events.CreateFrameObject(Frames.FindFrame(TEXT("UIParent")), TEXT("UIParent"));

    TestTrue(TEXT("A chat frame has an adjacent child button and multiple pages of messages"), Lua.ExecuteString(TEXT(R"LUA(
        History=CreateFrame('ScrollingMessageFrame','History',UIParent)
        History:SetSize(200,90); History:SetPoint('CENTER')
        Controls=CreateFrame('Button','Controls',History)
        Controls:SetSize(32,32); Controls:SetPoint('RIGHT',History,'LEFT',-4,0)
        History:SetFading(false)
        for i=1,24 do History:AddMessage('History row '..i) end
    )LUA")));
    Frames.RefreshLayout();
    Frames.TickMessages(FPlatformTime::Seconds());
    const int64 Handle = Frames.FindFrame(TEXT("History"));
    auto& State = Frames.MessageFrames.FindOrAdd(Handle);
    auto* History = Cast<UCanvasPanel>(Frames.GetWidgetForHandle(Handle));
    TestTrue(TEXT("The parent permits stock controls outside the chat rectangle"),
        History && History->GetClipping() == EWidgetClipping::Inherit);
    TestTrue(TEXT("Only message content has viewport clipping"),
        State.Content.IsValid() && State.Content->GetClipping() == EWidgetClipping::ClipToBounds);
    TestTrue(TEXT("Message rows are inside the clipped content"),
        !State.Widgets.IsEmpty() && State.Widgets[0].IsValid() && State.Widgets[0]->GetParent() == State.Content.Get());
    const auto ButtonRect = Frames.GetLayoutRect(Frames.FindFrame(TEXT("Controls")));
    const auto HistoryRect = Frames.GetLayoutRect(Handle);
    TestTrue(TEXT("The actual control remains outside the left edge"),
        ButtonRect.X + ButtonRect.Z < HistoryRect.X && Frames.IsFrameDrawn(Frames.FindFrame(TEXT("Controls"))));
    TestTrue(TEXT("Scroll status reflects the displayed history"), Lua.ExecuteString(TEXT(R"LUA(
        assert(History:AtBottom()==1 and History:AtTop()==nil and History:GetCurrentScroll()==0)
        assert(History:GetNumLinesDisplayed()>0 and History:GetNumLinesDisplayed()<24)
        History:ScrollUp()
        assert(History:AtBottom()==nil and History:GetCurrentScroll()==1)
        History:AddMessage('New arrival while reading older messages')
        assert(History:GetCurrentScroll()==2 and History:AtBottom()==nil)
        History:ScrollDown()
        assert(History:GetCurrentScroll()==1)
        History:ScrollToTop()
        assert(History:AtTop()==1 and History:AtBottom()==nil)
        local top=History:GetCurrentScroll()
        History:ScrollUp()
        assert(History:GetCurrentScroll()==top)
        History:SetScrollOffset(3)
        History:SetScrollOffset(3)
        assert(History:GetCurrentScroll()==3)
        History:SetScrollOffset(1000)
        assert(History:AtTop()==1 and History:GetCurrentScroll()==top)
        History:SetScrollOffset(-1)
        assert(History:AtBottom()==1 and History:GetCurrentScroll()==0)
        History:SetScrollOffset(1)
        History:ScrollToBottom()
        assert(History:AtBottom()==1 and History:AtTop()==nil and History:GetCurrentScroll()==0)
        History:Clear()
        assert(History:GetNumMessages()==0 and History:GetNumLinesDisplayed()==0 and History:AtBottom()==1)
    )LUA")));

    // Keep the real FrameXML VARIABLES_LOADED gate in this test: enabling a
    // synthetic wheel callback directly missed the absent chatMouseScroll CVar.
    FString DataPath;
    FMpqManager Mpq;
    if (!FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath) ||
        !TestTrue(TEXT("Open stock chat source"), Mpq.Initialize(DataPath))) return false;
    const auto LoadFunction = [&](const TCHAR* File, const TCHAR* Begin, const TCHAR* End)
    {
        TArray<uint8> Bytes;
        if (!Mpq.ReadFile(FString(TEXT("Interface\\FrameXML\\")) + File, Bytes)) return false;
        Bytes.Add(0);
        const FString Source = UTF8_TO_TCHAR(reinterpret_cast<const char*>(Bytes.GetData()));
        const int32 First = Source.Find(Begin), Last = Source.Find(End);
        return First >= 0 && Last > First && Lua.ExecuteString(Source.Mid(First, Last-First));
    };
    TestTrue(TEXT("Load original chat wheel handler"), LoadFunction(TEXT("FloatingChatFrame.lua"),
        TEXT("function FloatingChatFrame_OnMouseScroll(self, delta)"), TEXT("function FCF_GetChatWindowInfo(id)")));
    TestTrue(TEXT("Load original chat preference event handler"), LoadFunction(TEXT("ChatFrame.lua"),
        TEXT("function ChatFrame_ConfigEventHandler(self, event, ...)"), TEXT("function ChatFrame_SystemEventHandler(self, event, ...)")));
    TestTrue(TEXT("Fresh stock chat enables wheel scrolling through its real CVar gate"), Lua.ExecuteString(TEXT(R"LUA(
        assert(GetCVarDefault('chatMouseScroll')=='1' and GetCVarBool('chatMouseScroll'))
        History:RegisterEvent('VARIABLES_LOADED')
        History:SetScript('OnEvent',ChatFrame_ConfigEventHandler)
        for i=1,24 do History:AddMessage('Wheel history row '..i) end
    )LUA")));
    Events.FireEvent(TEXT("VARIABLES_LOADED"));
    TestTrue(TEXT("VARIABLES_LOADED enables wheel input on the stock chat frame"), Frames.IsFrameMouseWheelEnabled(Handle));
    const float Scale = Frames.GetScreenScale();
    const FVector2D Point((HistoryRect.X+HistoryRect.Z/2)*Scale, (HistoryRect.Y+HistoryRect.W/2)*Scale);
    const auto WheelHit = Frames.HitTestFrames(Point.X, Point.Y, true);
    TestEqual(TEXT("Plain text inside chat is a wheel target"), WheelHit, Handle);
    TestTrue(TEXT("Wheel-up reaches the original callback"), Frames.DispatchMouseWheel(WheelHit, 1));
    TestTrue(TEXT("One wheel tick scrolls one historical message"), Lua.ExecuteString(TEXT("assert(History:GetCurrentScroll()==1 and not History:AtBottom())")));
    TestTrue(TEXT("Wheel-down reaches the original callback"), Frames.DispatchMouseWheel(WheelHit, -1));
    TestTrue(TEXT("Wheel-down returns to the newest message"), Lua.ExecuteString(TEXT("assert(History:GetCurrentScroll()==0 and History:AtBottom()); History:EnableMouseWheel(false)")));
    TestTrue(TEXT("Disabling the preference's wheel capture permits normal world input"),
        Frames.HitTestFrames(Point.X, Point.Y, true) != Handle && !Frames.DispatchMouseWheel(Handle, 1));
    WowLuaApi::ClearContext(Lua.GetState());
    Lua.Shutdown();
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudChatHistory, "WowUnreal.Hud.ChatHistoryByConversation",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FHudChatHistory::RunTest(const FString&)
{
    FWowLuaVM Lua;
    Lua.Initialize();
    FWowFrameManager Frames;
    FWowEventSystem Events;
    FWowLuaContext Context;
    TStrongObjectPtr<UCanvasPanel> Root(NewObject<UCanvasPanel>());
    Context.FrameManager = &Frames;
    Context.EventSystem = &Events;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    Events.SetLuaVM(&Lua);
    Events.SetFrameManager(&Frames);
    Frames.SetEventSystem(&Events);
    Frames.Initialize(Root.Get());
    Events.CreateFrameObject(Frames.FindFrame(TEXT("UIParent")), TEXT("UIParent"));
    TestTrue(TEXT("History separates interleaved conversations and retains Wrath metadata"), Lua.ExecuteString(TEXT(R"LUA(
        local s = CreateFrame("ScrollingMessageFrame","HistoryTransferSource",UIParent)
        local d = CreateFrame("ScrollingMessageFrame","HistoryTransferDest",UIParent,nil,11)
        assert(d:GetID()==11 and CreateFrame("Frame",nil,UIParent,nil,"12"):GetID()==12)
        d:SetMaxLines(3)
        s:AddMessage("welcome")
        s:AddMessage("first", 1,.5,1, 17,false, 31,101)
        s:AddMessage("other sender", 1,.5,1, 17,false, 32,105)
        s:AddMessage("|Hitem:2589|h[Cloth]|h", 18,false, 31,102)
        s:AddMessage("older", 8,true, 31,100)
        assert(s:GetNumMessages()==5 and s:GetNumMessages(0)==5 and s:GetNumMessages(31)==3)
        for i=1,s:GetNumMessages(31) do
            local text,access,id,extra=s:GetMessageInfo(i,31)
            assert(access==31 and extra==99+i)
            d:AddMessage(text,1,.5,1,id,false,access,extra)
        end
        s:RemoveMessagesByAccessID(31)
        assert(s:GetNumMessages(31)==0 and s:GetNumMessages()==2 and s:GetMessageInfo(1)=="welcome")
        local text,access,id,extra=d:GetMessageInfo(3)
        assert(text=="|Hitem:2589|h[Cloth]|h" and access==31 and id==18 and extra==102)
        assert(d:GetMessageInfo(1)=="older" and d:GetMessageInfo(2)=="first")
        assert(not pcall(d.GetMessageInfo,d,4) and not pcall(d.GetMessageInfo,d,0,31))
        s:RemoveMessagesByAccessID(0)
        assert(s:GetNumMessages()==1 and s:GetMessageInfo(1)=="other sender")
        d:AddMessage("fourth", 19,false,32,110)
        d:AddMessage("backfill",20,true,32,111)
        assert(d:GetNumMessages()==3 and d:GetMessageInfo(1)=="backfill" and d:GetMessageInfo(3)=="fourth")
    )LUA")));
    const auto* Line = Frames.FindMessage(Frames.FindFrame(TEXT("HistoryTransferDest")), 2);
    TestTrue(TEXT("The color of the retained whisper is unchanged"), Line && Line->Color.Equals(FLinearColor(1,.5f,1)));
    WowLuaApi::ClearContext(Lua.GetState());
    Lua.Shutdown();
    return true;
}
#endif
