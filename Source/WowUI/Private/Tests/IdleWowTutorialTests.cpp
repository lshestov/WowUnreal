#include "Misc/AutomationTest.h"
#include "Components/CanvasPanel.h"
#include "Components/Image.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/ScopeExit.h"
#include "Mpq/MpqManager.h"
#include "UObject/StrongObjectPtr.h"
#include "Widgets/SWidget.h"
#include "WowAssetCache.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"
#include "WowFrameManager.h"
#include "WowFrameXmlParser.h"
#include "WowLuaVM.h"
#include "../LuaApi/LuaApiRegistry.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowHudTutorials, "WowUnreal.Hud.Tutorials",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowHudTutorials::RunTest(const FString&)
{
    FString DataPath;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Use the installed Wrath FrameXML"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath) && Mpq.Initialize(DataPath))) return false;

    FWowLuaVM Lua;
    if (!TestTrue(TEXT("Initialize an isolated Lua VM"), Lua.Initialize(false))) return false;
    WowLuaApi::RegisterAll(Lua.GetState());
    FWowAssetCache Cache;
    FWowFrameManager Frames;
    FWowEventSystem Events;
    FWowLuaContext Context;
    TStrongObjectPtr<UCanvasPanel> Root(NewObject<UCanvasPanel>());
    TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    Context.FrameManager = &Frames;
    Context.EventSystem = &Events;
    Context.ConnectionManager = Connection.Get();
    Context.EntityManager = &Connection->PacketHandler.EntityManager;
    WowLuaApi::SetContext(Lua.GetState(), &Context);
    ON_SCOPE_EXIT { WowLuaApi::ClearContext(Lua.GetState()); Lua.Shutdown(); };
    Events.SetLuaVM(&Lua);
    Events.SetFrameManager(&Frames);
    Frames.SetEventSystem(&Events);
    Frames.SetMpqManager(&Mpq);
    Frames.SetAssetCache(&Cache);
    Frames.Initialize(Root.Get());
    Events.CreateFrameObject(Frames.FindFrame(TEXT("UIParent")), TEXT("UIParent"));

    TArray<uint8> Bytes;
    for (const FString& Path : {FString(TEXT("Interface\\FrameXML\\GlobalStrings.lua")),
        FString(TEXT("Interface\\FrameXML\\UIPanelTemplates.lua")),
        FString(TEXT("Interface\\FrameXML\\TutorialFrame.lua")),
        FString(TEXT("Interface\\FrameXML\\MainMenuBarBagButtons.lua"))})
    {
        if (!TestTrue(Path, Mpq.ReadFile(Path, Bytes) && Lua.ExecuteBuffer(Bytes, Path))) return false;
    }

    const FString PanelTemplatesPath = TEXT("Interface\\FrameXML\\UIPanelTemplates.xml");
    if (!TestTrue(TEXT("Load the Wrath panel templates"), Mpq.ReadFile(PanelTemplatesPath, Bytes))) return false;
    const TSet<FString> TutorialTemplates = {TEXT("UIPanelCloseButton"), TEXT("UIPanelScrollUpButtonTemplate"),
        TEXT("UIPanelScrollDownButtonTemplate"), TEXT("UIPanelScrollBarTemplate"), TEXT("UIPanelScrollFrameTemplate")};
    for (const auto& Definition : FWowFrameXmlParser::ParseXml(Bytes, PanelTemplatesPath))
    {
        if (Definition.Type == FWowXmlDirective::EType::Texture && Definition.TextureDef.Name == TEXT("UIPanelScrollBarButton"))
            Frames.LoadTextureDefinition(Definition.TextureDef, Definition.TextureParent);
        if (Definition.Type == FWowXmlDirective::EType::Frame && Definition.FrameDef.bVirtual
            && TutorialTemplates.Contains(Definition.FrameDef.Name))
            Frames.CreateFrame(Definition.FrameDef);
    }

    if (!TestTrue(TEXT("Supply the UIParent and player dependencies of the isolated panel"),
        Lua.ExecuteString(TEXT(R"lua(
        function UIParent_ManageFramePositions() end
        function UnitLevel() return 1 end
        function HideUIPanel(frame) frame:Hide() end
        Minimap = CreateFrame('Frame', 'Minimap', UIParent)
        Minimap:SetPoint('TOPRIGHT'); Minimap:SetSize(140,140)
        Seen = {}
        local listener = CreateFrame('Frame', 'TutorialListener', UIParent)
        listener:RegisterEvent('TUTORIAL_TRIGGER')
        listener:SetScript('OnEvent', function(self, event, id)
            Seen[#Seen+1] = id
            TriggerTutorial(id)
        end)
    )lua")))) return false;
    Bytes.Reset();
    const FString XmlPath = TEXT("Interface\\FrameXML\\TutorialFrame.xml");
    if (!TestTrue(TEXT("Load TutorialFrame.xml"), Mpq.ReadFile(XmlPath, Bytes))) return false;
    const auto Definitions = FWowFrameXmlParser::ParseXml(Bytes, XmlPath);
    for (const auto& Definition : Definitions)
        if (Definition.Type == FWowXmlDirective::EType::Frame) Frames.CreateFrame(Definition.FrameDef);
    TStrongObjectPtr<UCanvasPanel> RaisedCanvas(NewObject<UCanvasPanel>());
    RaisedCanvas->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
    // The viewport keeps the Slate root alive in game. The isolated fixture owns it here.
    const TSharedRef<SWidget> RaisedSlate = RaisedCanvas->TakeWidget();
    TestTrue(TEXT("The raised viewport canvas is visible to Slate"), RaisedSlate->GetVisibility().IsVisible());
    const int64 Tutorial = Frames.FindFrame(TEXT("TutorialFrame"));
    const int64 Close = Frames.FindFrame(TEXT("TutorialFrameOkayButton"));
    if (!TestTrue(TEXT("Raise the stock tutorial without changing its Lua parent"),
        Frames.PlaceFrameAboveNativeWindows(Tutorial, *RaisedCanvas.Get())
        && Frames.GetWidgetForHandle(Tutorial)->GetParent() == RaisedCanvas.Get()
        && Frames.GetParentHandle(Tutorial) == Frames.FindFrame(TEXT("UIParent")))) return false;

    TestTrue(TEXT("The unmodified FrameXML resolves the pulser through an anonymous animation group"),
        Lua.ExecuteString(TEXT("assert(TutorialFrameCallOutPulser:GetRegionParent()==TutorialFrameCallOut and not TutorialFrame:IsShown())")));
    TestTrue(TEXT("The tutorial inherits and initializes the stock scrollbar and its buttons"),
        Lua.ExecuteString(TEXT(R"lua(
        local scroll = TutorialFrameTextScrollFrame
        local bar = TutorialFrameTextScrollFrameScrollBar
        assert(bar:GetParent()==scroll and scroll:GetScrollChild()==TutorialFrameTextScrollChildFrame)
        assert(scroll.offset==0 and not bar:IsShown())
        assert(TutorialFrameTextScrollFrameScrollBarScrollUpButton:IsEnabled()==0)
        assert(TutorialFrameTextScrollFrameScrollBarScrollDownButton:IsEnabled()==0)
    )lua")));
    const TArray<int64> TutorialChildren = Frames.GetChildHandles(Tutorial);
    const int64* HeaderClose = TutorialChildren.FindByPredicate([&Frames](int64 Handle)
    {
        const auto* Definition = Frames.GetFrameDef(Handle);
        return Definition && Definition->bAnonymous && Definition->Type == EWowFrameType::Button;
    });
    if (!TestNotNull(TEXT("Find the anonymous title-bar close button"), HeaderClose)) return false;
    const auto* HeaderCloseDef = Frames.GetFrameDef(*HeaderClose);
    const auto* HeaderCloseTexture = Frames.GetNamedTexture(Frames.EnsureButtonTexture(*HeaderClose, TEXT("Normal")));
    TestTrue(TEXT("The title-bar close button inherits the stock size and texture"), HeaderCloseDef->Width == 32.f
        && HeaderCloseDef->Height == 32.f && HeaderCloseTexture && HeaderCloseTexture->GetBrush().GetResourceObject());

    TestTrue(TEXT("No tutorial is dispatched before the authenticated account flags arrive"),
        Lua.ExecuteString(TEXT("assert(GetTutorialsEnabled() and GetCVarDefault('showTutorials')=='1'); TriggerTutorial(34); assert(#Seen==0 and not CanResetTutorials())")));

    TArray<uint8> AccountFlags;
    AccountFlags.SetNumZeroed(32);
    Connection->PacketHandler.HandlePacket(0x00FD, AccountFlags);
    WowLuaApi::TriggerTutorial(Lua.GetState(), 34);
    WowLuaApi::TriggerTutorial(Lua.GetState(), 34);
    TestTrue(TEXT("The quest tutorial opens once with the original illustration and localized text"),
        Lua.ExecuteString(TEXT(R"lua(
        assert(#Seen==1 and Seen[1]==34 and TutorialFrame:IsVisible() and TutorialFrame.id==34)
        assert(TutorialFrameTitle:GetText()==TUTORIAL_TITLE34 and TutorialFrameText:GetText()==TUTORIAL34)
        assert(TutorialFrameImage1:IsShown() and TutorialFrameImage2:IsShown() and TutorialFrameMouseRightClick:IsShown())
        assert(CanResetTutorials())
    )lua")));
    const auto* Illustration = Frames.GetNamedTexture(TEXT("TutorialFrameImage2"));
    const auto* CursorIllustration = Frames.GetNamedTexture(TEXT("TutorialFrameImage1"));
    TestTrue(TEXT("The quest illustration has a loaded texture resource"),
        Illustration && Illustration->GetBrush().GetResourceObject());
    TestTrue(TEXT("The quest cursor illustration has a loaded texture resource"),
        CursorIllustration && CursorIllustration->GetBrush().GetResourceObject());
    Frames.RefreshLayout();
    const auto CloseRect = Frames.GetLayoutRect(Close);
    const FVector2D CloseScreen = FVector2D(CloseRect.X + CloseRect.Z / 2, CloseRect.Y + CloseRect.W / 2) * Frames.GetScreenScale();
    TestTrue(TEXT("The raised panel occupies its Slate hit path"),
        Frames.GetWidgetForHandle(Tutorial)->GetVisibility() == ESlateVisibility::Visible);
    const int64 Hit = Frames.HitTestFrames(CloseScreen.X, CloseScreen.Y);
    TestEqual(FString::Printf(TEXT("The stock Close button is picked (rect %s, hit %s)"), *CloseRect.ToString(), *Frames.GetFrameName(Hit)), Hit, Close);
    TestTrue(TEXT("The child button takes input priority over native windows"),
        Frames.IsPointerOverFrameAboveNativeWindows(CloseScreen.X, CloseScreen.Y));
    TestFalse(TEXT("The raised panel does not block native controls outside its rectangle"),
        Frames.IsPointerOverFrameAboveNativeWindows(0, 0));
    Frames.DispatchClick(*HeaderClose, TEXT("LeftButton"), false);
    TestTrue(TEXT("The title-bar close button runs the original tutorial close script"),
        Lua.ExecuteString(TEXT("assert(not TutorialFrame:IsShown())")));
    TestFalse(TEXT("Closing the tutorial restores native input beneath its former buttons"),
        Frames.IsPointerOverFrameAboveNativeWindows(CloseScreen.X, CloseScreen.Y));

    // Model a new UI session with the flag the server persisted for tutorial 34.
    Context.TutorialsShown = 0;
    AccountFlags[4] = 2;
    Connection->PacketHandler.HandlePacket(0x00FD, AccountFlags);
    TestTrue(TEXT("The server flag stops the quest tutorial on relog and respects the saved Help setting"),
        Lua.ExecuteString(TEXT(R"lua(
        assert(IsTutorialFlagged(34)==1 and not IsTutorialFlagged(35))
        TriggerTutorial(34); assert(#Seen==1 and not TutorialFrame:IsShown())
        SetTutorialsEnabled(false)
        assert(GetCVar('showTutorials')=='0' and IdleWowUIState.cvar_showtutorials=='0')
        TriggerTutorial(35); assert(#Seen==1 and not TutorialFrame:IsShown())
        SetCVar('showTutorials','1')
        TriggerTutorial(0); TriggerTutorial(34.5); TriggerTutorial(61); assert(#Seen==1)
        TriggerTutorial(35); assert(#Seen==2 and Seen[2]==35 and TutorialFrame.id==35 and TutorialFrame:IsShown())
    )lua")));

    TestTrue(TEXT("An unavailable player has no slot list or bag-family value"),
        Lua.ExecuteString(TEXT("assert(GetContainerNumFreeSlots(0)==0 and select('#',GetContainerNumFreeSlots(0))==1 and select('#',GetContainerFreeSlots(0))==0)")));
    auto& Handler = Connection->PacketHandler;
    auto& Entities = Handler.EntityManager;
    Entities.LocalPlayerGuid = 1;
    auto& Player = Entities.PromoteToTyped(1, WowTypeMask::PLAYER | WowTypeMask::UNIT);
    Player.SetField(PlayerField::PACK_SLOT_START, 100); // A referenced item is occupied before its object arrives.
    auto& SpecialtyBag = Entities.PromoteToTyped(2, WowTypeMask::CONTAINER | WowTypeMask::ITEM);
    SpecialtyBag.Entry = 3;
    SpecialtyBag.SetField(ContainerField::NUM_SLOTS, 8);
    SpecialtyBag.SetField(ContainerField::SLOT_1, 101);
    Player.SetField(PlayerField::INV_SLOT_BAG_1, 2);
    Handler.ItemTemplates.FindOrAdd(3).BagFamily = 32;

    TestTrue(TEXT("Stock bag FrameXML counts backpack space and excludes specialty bags"),
        Lua.ExecuteString(TEXT(R"lua(
        BACKPACK_CONTAINER = 0
        MainMenuBarBackpackButton = CreateFrame('Button', 'MainMenuBarBackpackButton', UIParent)
        MainMenuBarBackpackButtonCount = MainMenuBarBackpackButton:CreateFontString('MainMenuBarBackpackButtonCount','OVERLAY','NumberFontNormal')
        local count, family = GetContainerNumFreeSlots(0)
        assert(count==15 and family==0)
        count, family = GetContainerNumFreeSlots(1)
        assert(count==7 and family==32)
        assert(select('#',GetContainerNumFreeSlots(2))==1 and select('#',GetContainerNumFreeSlots(-1))==1)
        MainMenuBarBackpackButton_UpdateFreeSlots()
        assert(MainMenuBarBackpackButton.freeSlots==15 and #Seen==2)
    )lua")));
    TestTrue(TEXT("Original free-slot lists use 1-based indices and reuse an optional output table"),
        Lua.ExecuteString(TEXT(R"lua(
        local backpack = GetContainerFreeSlots(0)
        assert(#backpack==15 and backpack[1]==2 and backpack[15]==16)
        local slots = { [1]=99, [8]=42, tag='preserved' }
        assert(GetContainerFreeSlots(1,slots)==slots)
        assert(slots[1]==2 and slots[7]==8 and slots[8]==42 and slots.tag=='preserved')
        assert(select('#',GetContainerFreeSlots(2,slots))==0 and select('#',GetContainerFreeSlots(-1))==0)
    )lua")));
    for (int32 Slot = 1; Slot < 13; ++Slot)
        Player.SetField(PlayerField::PACK_SLOT_START + Slot * 2, 200 + Slot);
    TestTrue(TEXT("Three universal slots trigger the original low-space tutorial"),
        Lua.ExecuteString(TEXT("MainMenuBarBackpackButton_UpdateFreeSlots(); assert(MainMenuBarBackpackButton.freeSlots==3 and Seen[3]==59)")));
    for (int32 Slot = 13; Slot < 16; ++Slot)
        Player.SetField(PlayerField::PACK_SLOT_START + Slot * 2, 200 + Slot);
    TestTrue(TEXT("A full backpack triggers the original full-bags tutorial"),
        Lua.ExecuteString(TEXT("MainMenuBarBackpackButton_UpdateFreeSlots(); assert(MainMenuBarBackpackButton.freeSlots==0 and #Seen==4 and Seen[4]==58); local slots=GetContainerFreeSlots(0); assert(type(slots)=='table' and next(slots)==nil)")));
    return true;
}
#endif
