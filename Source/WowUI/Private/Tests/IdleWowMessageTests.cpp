#include "Misc/AutomationTest.h"
#include "WowFrameManager.h"
#include "WowFrameXmlParser.h"
#include "WowEventSystem.h"
#include "WowLuaVM.h"
#include "WowOpcodes.h"
#include "WowPacketHandler.h"
#include "WowTextBlock.h"
#include "../LuaApi/LuaApiRegistry.h"
#include "Components/CanvasPanel.h"
#include "Components/TextBlock.h"
#include "Components/CanvasPanelSlot.h"
#include "UObject/StrongObjectPtr.h"
#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudExperienceMessages,"WowUnreal.Hud.ExperienceMessages",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudExperienceMessages::RunTest(const FString&)
{
    FWowLuaVM Lua;
    Lua.Initialize();
    FWowFrameManager Frames;
    FWowEventSystem Events;
    TStrongObjectPtr<UCanvasPanel> Canvas(NewObject<UCanvasPanel>());
    FWowLuaContext Context;
    Context.FrameManager=&Frames;
    Context.EventSystem=&Events;
    WowLuaApi::SetContext(Lua.GetState(),&Context);
    Events.SetLuaVM(&Lua); Events.SetFrameManager(&Frames);
    Frames.SetEventSystem(&Events); Frames.Initialize(Canvas.Get());
    Lua.ExecuteString(TEXT("COMBATLOG_XPGAIN_FIRSTPERSON='%s dies, you gain %d experience.'; COMBATLOG_XPGAIN_FIRSTPERSON_GROUP='%s dies, you gain %d experience. (+%d group bonus)'; COMBATLOG_XPGAIN_FIRSTPERSON_UNNAMED='You gain %d experience.'; XP={}; local f=CreateFrame('Frame'); f:RegisterEvent('CHAT_MSG_COMBAT_XP_GAIN'); f:SetScript('OnEvent', function(_,ev,body) table.insert(XP,body) end)"));
    FWowPacketHandler Handler;
    auto& Mob=Handler.EntityManager.PromoteToTyped(3,WowTypeMask::OBJECT|WowTypeMask::UNIT);
    Mob.Entry=38;
    Handler.CreatureNameCache.Add(38,TEXT("Defias Thug"));
    Handler.OnExperienceGain.AddLambda([&](const FWowExperienceGain& Gain){ Events.FireExperienceGain(Handler,Gain); });
    TArray<uint8> Kill={3,0,0,0,0,0,0,0,90,0,0,0,0,90,0,0,0,0,0,0xC0,0x3F,0};
    Handler.HandlePacket(WowOpcode::SMSG_LOG_XPGAIN,Kill);
    Kill.Pop();
    Handler.HandlePacket(WowOpcode::SMSG_LOG_XPGAIN,Kill);
    Handler.HandlePacket(WowOpcode::SMSG_LOG_XPGAIN,{0,0,0,0,0,0,0,0,70,0,0,0,1,0});
    TestTrue(TEXT("The actual chat event includes the kill name, group bonus and non-kill total once each"),
        Lua.ExecuteString(TEXT("assert(#XP==2 and XP[1]=='Defias Thug dies, you gain 90 experience. (+30 group bonus)' and XP[2]=='You gain 70 experience.')")));
    WowLuaApi::ClearContext(Lua.GetState());
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudExplorationNotifications, "WowUnreal.Hud.ExplorationNotifications", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FHudExplorationNotifications::RunTest(const FString&)
{
    FWowLuaVM Lua;
    Lua.Initialize();
    FWowFrameManager Frames;
    FWowEventSystem Events;
    FWowLuaContext Context;
    TStrongObjectPtr<UCanvasPanel> Canvas(NewObject<UCanvasPanel>());
    Context.FrameManager = &Frames;
    Context.EventSystem = &Events;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    Events.SetLuaVM(&Lua);
    Events.SetFrameManager(&Frames);
    Frames.SetEventSystem(&Events);
    Frames.Initialize(Canvas.Get());
    Events.CreateFrameObject(Frames.FindFrame(TEXT("UIParent")), TEXT("UIParent"));
    TestTrue(TEXT("Frame listeners capture discovery, XP and attack events"), Lua.ExecuteString(TEXT(R"lua(
        ERR_ZONE_EXPLORED = 'Discovered: %s'
        ERR_ZONE_EXPLORED_XP = 'Discovered %s: %d experience gained'
        discoveries, experience, attacks = {}, {}, 0
        local frame = CreateFrame('Frame', nil, UIParent)
        frame:RegisterEvent('UI_INFO_MESSAGE')
        frame:RegisterEvent('CHAT_MSG_SYSTEM')
        frame:RegisterEvent('ZONE_UNDER_ATTACK')
        frame:SetScript('OnEvent', function(_, event, message)
            if event == 'UI_INFO_MESSAGE' then table.insert(discoveries, message) end
            if event == 'CHAT_MSG_SYSTEM' then table.insert(experience, message) end
            if event == 'ZONE_UNDER_ATTACK' then attacks = attacks + 1 end
        end)
    )lua")));

    FWowPacketHandler Handler;
    bool bExperienceEnabled = true;
    int32 Notifications = 0;
    Handler.OnExplorationExperience.AddLambda([&](uint32 AreaId, uint32 Experience)
    {
        ++Notifications;
        Events.FireExplorationExperience(AreaId == 107 ? TEXT("Saldean's Farm") : TEXT(""), Experience, bExperienceEnabled);
    });

    const uint16 Opcode = WowOpcode::SMSG_EXPLORATION_EXPERIENCE;
    TestTrue(TEXT("Exploration has no untyped opcode event"), FWowEventSystem::OpcodeToEvent(Opcode).IsEmpty());
    Handler.HandlePacket(Opcode, {107, 0, 0, 0, 100, 0, 0, 0});
    TestTrue(TEXT("Discovery appears in the HUD and earned XP appears once in system chat"), Lua.ExecuteString(TEXT(
        "assert(#discoveries == 1 and discoveries[1] == \"Discovered: Saldean's Farm\"); "
        "assert(#experience == 1 and experience[1] == \"Discovered Saldean's Farm: 100 experience gained\"); assert(attacks == 0)")));

    Handler.HandlePacket(Opcode, {107, 0, 0, 0, 0, 0, 0, 0});
    bExperienceEnabled = false;
    Handler.HandlePacket(Opcode, {107, 0, 0, 0, 100, 0, 0, 0});
    TestTrue(TEXT("Zero and disabled XP still announce the discovery without adding a chat reward"), Lua.ExecuteString(TEXT(
        "assert(#discoveries == 3 and discoveries[2] == discoveries[1] and discoveries[3] == discoveries[1]); assert(#experience == 1 and attacks == 0)")));

    bExperienceEnabled = true;
    Handler.HandlePacket(Opcode, {255, 255, 0, 0, 100, 0, 0, 0});
    AddExpectedError(TEXT("EXPLORATION_EXPERIENCE: invalid packet length"), EAutomationExpectedErrorFlags::Contains, 2);
    Handler.HandlePacket(Opcode, {107, 0, 0, 0, 100, 0, 0});
    Handler.HandlePacket(Opcode, {107, 0, 0, 0, 100, 0, 0, 0, 0});
    TestEqual(TEXT("Malformed packets publish no exploration notification"), Notifications, 4);
    TestTrue(TEXT("An unknown area and malformed packets produce no UI messages"), Lua.ExecuteString(TEXT(
        "assert(#discoveries == 3 and #experience == 1 and attacks == 0)")));

    WowLuaApi::ClearContext(Lua.GetState());
    Lua.Shutdown();
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudTimedMessages,"WowUnreal.Hud.TimedMessages",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudTimedMessages::RunTest(const FString&)
{
    FWowLuaVM Lua; Lua.Initialize(); FWowFrameManager Frames; FWowEventSystem Events; FWowLuaContext Context;
    TStrongObjectPtr<UCanvasPanel> Canvas(NewObject<UCanvasPanel>()); Context.FrameManager=&Frames; Context.EventSystem=&Events;
    WowLuaApi::SetContext(Lua.GetState(),&Context); Events.SetLuaVM(&Lua); Events.SetFrameManager(&Frames); Frames.SetEventSystem(&Events); Frames.Initialize(Canvas.Get());
    Events.CreateFrameObject(Frames.FindFrame(TEXT("UIParent")),TEXT("UIParent"));
    const FString Xml=TEXT("<Ui><MessageFrame name='NoticeTemplate' virtual='true' displayDuration='2' fadeDuration='2' insertMode='TOP'><Size x='400' y='100'/><FontString inherits='NoticeFont' justifyH='CENTER'/></MessageFrame><MessageFrame name='Notice' inherits='NoticeTemplate' parent='UIParent'><Anchors><Anchor point='CENTER'/></Anchors></MessageFrame></Ui>");
    const FTCHARToUTF8 Utf8(*Xml); TArray<uint8> Bytes; Bytes.Append(reinterpret_cast<const uint8*>(Utf8.Get()),Utf8.Length()); const auto Definitions=FWowFrameXmlParser::ParseXml(Bytes,TEXT("TimedMessages")); if(!TestEqual(TEXT("Message template and instance parse"),Definitions.Num(),2)) return false;
    Frames.CreateFrame(Definitions[0].FrameDef); const int64 Notice=Frames.CreateFrame(Definitions[1].FrameDef); Frames.RefreshLayout();
    TestTrue(TEXT("Stock message XML settings survive template inheritance"),Lua.ExecuteString(TEXT("assert(Notice:GetFading() and Notice:GetTimeVisible()==2 and Notice:GetFadeDuration()==2 and Notice:GetInsertMode()=='TOP'); Notice:AddMessage('first',1,1,0); Notice:AddMessage('second',1,0,0)")));
    auto& State=Frames.MessageFrames[Notice]; const double At=State.Lines.Last().At;
    if(!TestTrue(TEXT("The message canvas has room for two visible rows"),State.Widgets.Num()>=2)) {const auto R=Frames.GetLayoutRect(Notice); AddError(FString::Printf(TEXT("Notice layout %.1f %.1f %.1f %.1f, definition %.1f %.1f"),R.X,R.Y,R.Z,R.W,Frames.GetFrameDef(Notice)->Width,Frames.GetFrameDef(Notice)->Height)); WowLuaApi::ClearContext(Lua.GetState()); Lua.Shutdown(); return false;}
    const auto* Label=Cast<UWowTextBlock>(State.Widgets[0].Get());
    TestTrue(TEXT("Message text keeps its XML font and centered alignment"),Frames.GetFrameDef(Notice)->MessageFont==TEXT("NoticeFont") && Label && Label->GetHorizontalJustification()==ETextJustify::Center);
    const auto* Top=Cast<UCanvasPanelSlot>(State.Widgets[0]->Slot); const auto* Below=Cast<UCanvasPanelSlot>(State.Widgets[1]->Slot);
    TestTrue(TEXT("TOP insertion puts the newest message above the previous one"),Top && Below && Top->GetPosition().Y==0 && Below->GetPosition().Y>0);
    Frames.TickMessages(At+1); TestEqual(TEXT("Messages remain opaque for their visible duration"),State.Widgets[0]->GetRenderOpacity(),1.f);
    Frames.TickMessages(At+3); TestTrue(TEXT("Fade duration produces intermediate opacity"),FMath::IsNearlyEqual(State.Widgets[0]->GetRenderOpacity(),.5f,.01f));
    Frames.TickMessages(At+4.1); TestTrue(TEXT("Expired transient messages are removed and their widgets hidden"),State.Lines.IsEmpty() && State.Widgets[0]->GetVisibility()==ESlateVisibility::Collapsed);
    TestTrue(TEXT("Duration and fading APIs accept normal WoW numeric/boolean arguments"),Lua.ExecuteString(TEXT("Notice:SetTimeVisible(1); Notice:SetFadeDuration(0); Notice:SetFading(false); Notice:AddMessage('persistent'); assert(not Notice:GetFading() and Notice:GetTimeVisible()==1 and Notice:GetFadeDuration()==0)")));
    Frames.TickMessages(FPlatformTime::Seconds()+100); TestEqual(TEXT("Disabling fading preserves messages"),State.Lines.Num(),1);
    TestTrue(TEXT("Create a fading scrolling history"),Lua.ExecuteString(TEXT("History=CreateFrame('ScrollingMessageFrame','History',UIParent); History:SetSize(400,100); History:SetPoint('CENTER'); History:SetTimeVisible(1); History:SetFadeDuration(1); History:SetFading(true); History:AddMessage('older'); History:AddMessage('newer')")));
    const int64 History=Frames.FindFrame(TEXT("History")); auto& Chat=Frames.MessageFrames[History]; const double ChatAt=Chat.Lines.Last().At;
    Frames.TickMessages(ChatAt+5); TestTrue(TEXT("Faded chat keeps its scrollable history"),Chat.Lines.Num()==2 && Chat.Widgets[0]->GetRenderOpacity()==0);
    Frames.ScrollMessages(History,1,true); Frames.TickMessages(ChatAt+5); TestEqual(TEXT("Scrolling back reveals old messages"),Chat.Widgets[0]->GetRenderOpacity(),1.f);
    TestTrue(TEXT("Clearing history resets the scroll offset for future messages"),Lua.ExecuteString(TEXT("History:Clear(); History:AddMessage('after clear'); assert(History:GetNumMessages()==1)")) && Chat.Offset==0);
    TestTrue(TEXT("Indented word wrap can be toggled on existing chat history"),Lua.ExecuteString(TEXT(
        "History:Clear(); History:SetFading(false); "
        "History:AddMessage('|cff00ff00|Hitem:1|hfirst|h|r|n|Hitem:2|hsecond|h'); "
        "assert(not History:GetIndentedWordWrap()); History:SetIndentedWordWrap(1); assert(History:GetIndentedWordWrap()==1)")));
    const auto* Wrapped=Cast<UWowTextBlock>(Chat.Widgets[0].Get());
    const auto Indented=Wrapped->HyperlinkRects();
    TestTrue(TEXT("Only the continuation link is inset"),Indented.Num()==2 &&
        FMath::IsNearlyZero(Indented[0].Rect.X,.1) && FMath::IsNearlyEqual(Indented[1].Rect.X,24*Frames.GetUIScale(),.1));
    TestTrue(TEXT("Disabling the indent leaves the continuation link at the left edge"),Lua.ExecuteString(TEXT(
        "History:SetIndentedWordWrap(false); assert(not History:GetIndentedWordWrap())")));
    const auto FlushLeft=Wrapped->HyperlinkRects();
    TestTrue(TEXT("Visible link rectangles reflow when toggling the indent"),FlushLeft.Num()==2 &&
        FMath::IsNearlyZero(FlushLeft[1].Rect.X,.1));
    WowLuaApi::ClearContext(Lua.GetState()); Lua.Shutdown(); return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudMessageReflow,"WowUnreal.Hud.MessageResizeAndWrapping",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FHudMessageReflow::RunTest(const FString&)
{
    FWowFrameManager Frames;
    TStrongObjectPtr<UCanvasPanel> Canvas(NewObject<UCanvasPanel>());
    Frames.Initialize(Canvas.Get());
    FWowFrameDef Def; Def.Name=TEXT("ResizeChat"); Def.Parent=TEXT("UIParent");
    Def.Type=EWowFrameType::ScrollingMessageFrame; Def.Width=440; Def.Height=180;
    Def.Anchors.Add({EWowAnchorPoint::BOTTOMLEFT,TEXT("UIParent"),EWowAnchorPoint::BOTTOMLEFT,10,40});
    const int64 Handle=Frames.CreateFrame(Def); Frames.RefreshLayout();
    Frames.AddMessage(Handle,TEXT("Older message remains immediately above the next wrapped message."),FLinearColor::White);
    Frames.AddMessage(Handle,TEXT("Meet me at Northshire Abbey near the front door. Bring |cffffff00a friend|r and wait by the entrance before entering the building together."),FLinearColor::White);
    auto& State=Frames.MessageFrames[Handle];
    if(!TestTrue(TEXT("Two chat rows were created"),State.Widgets.Num()>=2)) return false;
    auto* Newest=Cast<UCanvasPanelSlot>(State.Widgets[0]->Slot);
    auto* Older=Cast<UCanvasPanelSlot>(State.Widgets[1]->Slot);
    const float WideHeight=Newest->GetSize().Y;
    Frames.SetFrameSize(Handle,180,220); Frames.RefreshLayout();
    Frames.TickMessages(FPlatformTime::Seconds());
    TestEqual(TEXT("Resizing with fading disabled reflows existing history without a new message"),float(Newest->GetSize().X),180*Frames.GetUIScale());
    TestTrue(TEXT("Narrow rich text takes more lines"),Newest->GetSize().Y>WideHeight);
    TestTrue(TEXT("Newest message stays attached to the bottom after resizing"),FMath::IsNearlyEqual(Newest->GetPosition().Y+Newest->GetSize().Y,220*Frames.GetUIScale(),.1));
    TestTrue(TEXT("Wrapped chat rows do not overlap"),FMath::IsNearlyEqual(Older->GetPosition().Y+Older->GetSize().Y,Newest->GetPosition().Y,.1));
    Frames.SetFrameScale(Handle,.75f); Frames.RefreshLayout(); Frames.TickMessages(FPlatformTime::Seconds());
    TestEqual(TEXT("Frame scale is inherited once, not multiplied into local row width"),float(Newest->GetSize().X),180*Frames.GetUIScale());
    TestTrue(TEXT("Scaled chat keeps its local bottom edge"),FMath::IsNearlyEqual(Newest->GetPosition().Y+Newest->GetSize().Y,220*Frames.GetUIScale(),.1));
    const float Dpi=Frames.GetScreenScale()/Frames.GetUIScale();
    const auto Root=Canvas->TakeWidget(); Root->SlatePrepass(Dpi);
    for(const auto& Row:State.Widgets) if(Row.IsValid() && Row->IsVisible())
    {
        const auto* Slot=Cast<UCanvasPanelSlot>(Row->Slot);
        const float TextHeight=CastChecked<UWowTextBlock>(Row.Get())->MeasureRenderedText(Dpi).Y;
        TestTrue(TEXT("Actual Slate text fits the row after its parent's render transform"),Slot && Slot->GetSize().Y+.1f>=TextHeight);
    }
    Frames.SetFrameSize(Handle,440,180); Frames.RefreshLayout(); Frames.TickMessages(FPlatformTime::Seconds());
    TestTrue(TEXT("Expanding the frame removes cached narrow wrapping"),Newest->GetSize().Y<WideHeight+1);
    TestEqual(TEXT("Reflow preserves message history"),State.Lines.Num(),2);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudChatMessageViewport, "WowUnreal.Hud.ChatMessageViewport",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FHudChatMessageViewport::RunTest(const FString&)
{
    FWowFrameManager Frames;
    TStrongObjectPtr<UCanvasPanel> Canvas(NewObject<UCanvasPanel>());
    Frames.Initialize(Canvas.Get());

    FWowFrameDef Def;
    Def.Name = TEXT("ChatViewport");
    Def.Parent = TEXT("UIParent");
    Def.Type = EWowFrameType::ScrollingMessageFrame;
    Def.Width = 200;
    Def.Height = 300;
    Def.Anchors.Add({EWowAnchorPoint::BOTTOMLEFT, TEXT("UIParent"), EWowAnchorPoint::BOTTOMLEFT, 10, 40});
    const int64 Handle = Frames.CreateFrame(Def);
    Frames.RefreshLayout();
    const FString Older = TEXT("Walk past the Northshire stables and follow the road along the river until you reach the old wooden bridge.");
    Frames.AddMessage(Handle, Older, FLinearColor::Yellow);
    Frames.AddMessage(Handle, TEXT("Newest message"), FLinearColor::White);

    auto& State = Frames.MessageFrames[Handle];
    if (!TestEqual(TEXT("The full viewport fits both messages"), State.Displayed, 2)) return false;
    auto* NewestSlot = CastChecked<UCanvasPanelSlot>(State.Widgets[0]->Slot);
    auto* OlderSlot = CastChecked<UCanvasPanelSlot>(State.Widgets[1]->Slot);
    const float NewestHeight = NewestSlot->GetSize().Y;
    const float OlderHeight = OlderSlot->GetSize().Y;
    if (!TestTrue(TEXT("The older message wraps onto multiple lines"), OlderHeight > NewestHeight)) return false;

    const float CompactHeight = (OlderHeight + NewestHeight * .5f) / Frames.GetUIScale();
    Frames.SetFrameScale(Frames.FindFrame(TEXT("UIParent")), .75f);
    Frames.SetFrameSize(Handle, Def.Width, CompactHeight);
    Frames.RefreshLayout();
    Frames.TickMessages(FPlatformTime::Seconds());
    TestEqual(TEXT("The scaled viewport counts only the newest complete message"), State.Displayed, 1);
    TestFalse(TEXT("The overflowing message widget is hidden"), State.Widgets[1]->IsVisible());
    TestFalse(TEXT("The oldest message is still available by scrolling up"), State.AtTop);
    TestTrue(TEXT("The newest message stays at the bottom of the viewport"),
        FMath::IsNearlyEqual(NewestSlot->GetPosition().Y + NewestSlot->GetSize().Y, CompactHeight * Frames.GetUIScale(), .1));

    Frames.ScrollMessages(Handle, 1);
    TestEqual(TEXT("One normal scroll step reaches the older message"), State.Offset, 1);
    TestTrue(TEXT("The older message now fits entirely and reaches the top of history"), State.AtTop &&
        State.Displayed == 1 && State.Widgets[0]->GetText().ToString() == Older && NewestSlot->GetPosition().Y >= 0);

    Frames.SetFrameSize(Handle, Def.Width, OlderHeight * .5f / Frames.GetUIScale());
    Frames.RefreshLayout();
    Frames.TickMessages(FPlatformTime::Seconds());
    TestTrue(TEXT("An oversized first message still occupies the viewport"), State.AtTop &&
        State.Displayed == 1 && State.Widgets[0]->IsVisible() && NewestSlot->GetPosition().Y < 0);
    return true;
}
#endif
