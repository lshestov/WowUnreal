#include "Misc/AutomationTest.h"
#include "Engine/World.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "GameFramework/PlayerInput.h"
#include "Components/InputComponent.h"
#include "Components/CanvasPanel.h"
#include "WowGameplayController.h"
#include "WowUIManager.h"
#include "WowKeyBindings.h"
#include "WowConnectionManager.h"
#include "Net/WowWorldSocket.h"
#include "WowOpcodes.h"
#include "../WowUI/Private/LuaApi/LuaApiRegistry.h"
#include "UObject/StrongObjectPtr.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowNativeBindingsTest,"WowUnreal.Input.NativeKeyBindings",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FIdleWowNativeBindingsTest::RunTest(const FString&)
{
    UWorld* World=UWorld::CreateWorld(EWorldType::Game,false);
    if(!TestNotNull(TEXT("Input test world"),World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    TStrongObjectPtr<UGameInstance> Instance(NewObject<UGameInstance>());
    TStrongObjectPtr<UWowUIManager> UI(NewObject<UWowUIManager>(Instance.Get()));
    auto* Controller=World->SpawnActor<AWowGameplayController>();
    // This fixture has no viewport/local player. Engine ActorOnClicked tracing
    // is separate from the tested native BindKey and FrameXML mouse callbacks.
    Controller->bEnableClickEvents=false;
    Controller->UIManager=UI.Get();
    Controller->PlayerInput=NewObject<UPlayerInput>(Controller);
    Controller->SetupInputComponent();
    Controller->ConnectionManager=NewObject<UWowConnectionManager>(Controller);
    auto& Connection=*Controller->ConnectionManager;
    // Data-only VM plus real APIs: this fixture never saves shared preferences.
    UI->LuaVM=MakeUnique<FWowLuaVM>(); UI->LuaVM->Initialize(false);
    WowLuaApi::RegisterAll(UI->LuaVM->GetState());
    UI->FrameManager=MakeUnique<FWowFrameManager>(); UI->EventSystem=MakeUnique<FWowEventSystem>();
    UI->UIContext=new FWowLuaContext();
    UI->UIContext->ConnectionManager=&Connection; UI->UIContext->EntityManager=&Connection.PacketHandler.EntityManager;
    UI->UIContext->FrameManager=UI->FrameManager.Get(); UI->UIContext->EventSystem=UI->EventSystem.Get();
    UI->UIContext->KeyDown=[Controller](const FKey& Key){return Controller->PressedBindingKeys.Contains(Key) || (!Key.IsModifierKey() && Controller->IsInputKeyDown(Key));};
    WowLuaApi::SetContext(UI->LuaVM->GetState(),UI->UIContext);
    UI->EventSystem->SetLuaVM(UI->LuaVM.Get()); UI->EventSystem->SetFrameManager(UI->FrameManager.Get());
    UI->FrameManager->SetEventSystem(UI->EventSystem.Get());
    TStrongObjectPtr<UCanvasPanel> Canvas(NewObject<UCanvasPanel>()); UI->FrameManager->Initialize(Canvas.Get());
    UI->EventSystem->CreateFrameObject(UI->FrameManager->FindFrame(TEXT("UIParent")),TEXT("UIParent"));
    auto& Lua=*UI->LuaVM;
    const auto Check=[&](const TCHAR* Label,const TCHAR* Code){return TestTrue(Label,Lua.ExecuteString(Code,TEXT("=NativeBindingsTest")));};
    const auto Input=[&](const FKey& Key,EInputEvent Event=IE_Pressed,float Value=1.f)
    {
        Controller->InputKey(FInputKeyEventArgs::CreateSimulated(Key,Event,Value,1));
        Controller->ProcessPlayerInput(1.f/60,false);
    };
    const auto Tap=[&](const FKey& Key){Input(Key);Input(Key,IE_Released,0);};
    Check(TEXT("Create an observable UI command"),TEXT("BookToggles=0; BOOKTYPE_SPELL='spell'; function ToggleSpellBook(book) assert(book=='spell'); BookToggles=BookToggles+1 end"));
    Tap(EKeys::P);
    Check(TEXT("The default native P binding executes exactly once"),TEXT("assert(BookToggles==1); assert(SetBinding('CTRL-F8','TOGGLESPELLBOOK'))"));
    Input(EKeys::LeftControl); Input(EKeys::F8); Input(EKeys::F8,IE_Repeat);
    Input(EKeys::LeftControl,IE_Released,0); Input(EKeys::F8,IE_Released,0);
    Check(TEXT("Routed Ctrl chord executes once and survives modifier-first release"),TEXT("assert(BookToggles==2); assert(SetBinding('ALT-CTRL-SHIFT-F9','TOGGLESPELLBOOK'))"));
    Input(EKeys::RightAlt); Input(EKeys::RightControl); Input(EKeys::RightShift); Tap(EKeys::F9);
    Input(EKeys::RightShift,IE_Released,0); Input(EKeys::RightControl,IE_Released,0); Input(EKeys::RightAlt,IE_Released,0);
    Check(TEXT("All three modifiers use the original canonical chord order"),TEXT("assert(BookToggles==3); assert(SetBinding('CTRL-P'))"));
    Input(EKeys::LeftControl); Tap(EKeys::P); Input(EKeys::LeftControl,IE_Released,0);
    Check(TEXT("An explicitly unbound chord does not execute its base key"),TEXT("assert(BookToggles==3); assert(SetBinding('BUTTON4','TOGGLESPELLBOOK')); assert(SetBinding('MOUSEWHEELUP','TOGGLESPELLBOOK'))"));
    Tap(EKeys::ThumbMouseButton); Input(EKeys::MouseScrollUp); Input(EKeys::MouseScrollUp);
    Input(EKeys::MouseWheelAxis,IE_Axis,1);
    Check(TEXT("Side button and successive wheel ticks execute supported bindings"),TEXT("assert(BookToggles==6)"));
    TestEqual(TEXT("A bound mouse wheel does not also reach camera zoom"),Controller->GetInputAnalogKeyState(EKeys::MouseWheelAxis),0.f);
    TestEqual(TEXT("Second side button uses the stock API name"),FWowKeyBindings::KeyName(EKeys::ThumbMouseButton2),FString(TEXT("BUTTON5")));
    TestEqual(TEXT("OEM punctuation keeps its assignable WoW key name"),FWowKeyBindings::KeyName(EKeys::Semicolon),FString(TEXT(";")));
    Check(TEXT("Create a UI mouse capture with bound primary buttons"),TEXT(R"LUA(
        MouseUps=0; MouseClicks=0
        MouseCapture=CreateFrame('Button','MouseCapture',UIParent)
        MouseCapture:SetScript('OnMouseDown',function(self,button) self.pressed=button end)
        MouseCapture:SetScript('OnMouseUp',function(self,button) assert(self.pressed==button); self.pressed=nil; MouseUps=MouseUps+1 end)
        MouseCapture:SetScript('OnClick',function() MouseClicks=MouseClicks+1 end)
        SetBinding('BUTTON1','TOGGLESPELLBOOK'); SetBinding('BUTTON2','TOGGLESPELLBOOK')
    )LUA"));
    const int64 MouseCapture=UI->FrameManager->FindFrame(TEXT("MouseCapture"));
    for(const bool Right:{false,true})
    {
        const FKey Button=Right?EKeys::RightMouseButton:EKeys::LeftMouseButton;
        // Seed the already-recorded UI down without requiring a viewport in
        // this unit fixture; the release uses the real native controller path.
        Controller->APlayerController::InputKey(FInputKeyEventArgs::CreateSimulated(Button,IE_Pressed,1.f));
        Controller->PlayerInput->ProcessInputStack({},1.f/60,false);
        UI->FrameManager->DispatchMouseDown(MouseCapture,Right?TEXT("RightButton"):TEXT("LeftButton"));
        auto& Captured=Right?Controller->PressedRightMouseFrameHandle:Controller->PressedLeftMouseFrameHandle;
        Captured=MouseCapture;
        Controller->GameplayProbePointer=FVector2D(-1,-1);
        Input(Button,IE_Released,0);
        TestEqual(TEXT("Leaving a UI frame releases its original primary-button capture"),Captured,int64(-1));
    }
    Check(TEXT("UI-origin releases neither click the frame nor execute its world binding"),TEXT("assert(MouseUps==2 and MouseClicks==0 and BookToggles==6); SetBinding('BUTTON1'); SetBinding('BUTTON2'); MouseCapture:Hide()"));
    Controller->GameplayProbePointer.Reset();
    Check(TEXT("Bind two physical keys to the same movement action"),TEXT("SetBinding('F6','MOVEFORWARD'); SetBinding('F7','MOVEFORWARD')"));
    Input(EKeys::F6); Input(EKeys::F7); Input(EKeys::F6,IE_Released,0);
    TestTrue(TEXT("Releasing one alias cannot release another held movement key"),Controller->IsInputKeyDown(EKeys::W));
    Check(TEXT("Open a positioned keyboard capture while a remapped movement key is held"),TEXT(
        "BindingCapture=CreateFrame('Frame','BindingCapture',UIParent); BindingCapture:SetSize(160,60); BindingCapture:SetPoint('CENTER'); "
        "BindingCapture:EnableKeyboard(true); BindingCapture:SetScript('OnKeyDown',function() end); BindingCapture:Show(); SetBinding('F7','MOVEBACKWARD')"));
    Tap(EKeys::W);
    TestTrue(TEXT("Key-up from captured text cannot release another held movement alias"),Controller->IsInputKeyDown(EKeys::W));
    Input(EKeys::F7,IE_Released,0);
    TestFalse(TEXT("Release reaches the original movement action after focus and binding changes"),Controller->IsInputKeyDown(EKeys::W));
    Input(EKeys::F7); Input(EKeys::F7,IE_Released,0);
    TestFalse(TEXT("Keyboard capture prevents new movement bindings"),Controller->IsInputKeyDown(EKeys::S));
    Check(TEXT("Dismiss the synthetic capture"),TEXT("BindingCapture:Hide()"));
    Input(EKeys::F6); Controller->FlushPressedKeys();
    TestTrue(TEXT("Focus-loss flush clears physical and remapped input together"),!Controller->IsInputKeyDown(EKeys::W) && Controller->HeldBindingKeys.IsEmpty() && Controller->PressedBindingKeys.IsEmpty());
    Check(TEXT("A wheel can pulse a movement binding without latching it"),TEXT("SetBinding('MOUSEWHEELDOWN','MOVEFORWARD')"));
    Input(EKeys::MouseScrollDown);
    Controller->ProcessPlayerInput(1.f/60,false);
    TestTrue(TEXT("The wheel's virtual movement key is released after one input frame"),!Controller->IsInputKeyDown(EKeys::W) && Controller->PulsedBindingKeys.IsEmpty());

    UI->bUILoaded = true;
    UI->SetBindingCommandDispatcher([Controller](const FString& Command, bool bDown) { Controller->RunBindingCommand(Command, bDown); },
        [Controller] { Controller->CancelScriptBindings(); });
    Check(TEXT("RunBinding defaults to down, ignores empty commands, and returns no values"),TEXT(R"LUA(
        assert(select('#',RunBinding(''))==0 and select('#',RunBinding('UNKNOWN'))==0);
        assert(select('#',RunBinding('TOGGLESPELLBOOK'))==0);
        RunBinding('TOGGLESPELLBOOK','UP'); assert(BookToggles==7);
    )LUA"));
    Input(EKeys::F6);
    Check(TEXT("Start a Lua hold while a remapped hardware key already owns the same movement"),TEXT("RunBinding('MOVEFORWARD'); RunBinding('MOVEFORWARD')"));
    Input(EKeys::F6, IE_Released, 0);
    TestTrue(TEXT("Hardware release preserves independent Lua movement"), Controller->IsInputKeyDown(EKeys::W));
    Input(EKeys::F6);
    Check(TEXT("The Lua up flag is case insensitive and repeated release is safe"),TEXT("RunBinding('MOVEFORWARD','uP'); RunBinding('MOVEFORWARD','up')"));
    Controller->ProcessPlayerInput(1.f/60, false);
    TestTrue(TEXT("Lua release preserves another held hardware source"), Controller->IsInputKeyDown(EKeys::W));
    Input(EKeys::F6, IE_Released, 0);
    TestFalse(TEXT("The last owner releases the virtual movement key"), Controller->IsInputKeyDown(EKeys::W));

    Check(TEXT("Install a keyboard handler that forwards down, up and hide like StackSplitFrame"),TEXT(R"LUA(
        BindingCapture:SetScript('OnKeyDown',function(self,key) if key=='W' then self.held=true; RunBinding(GetBindingAction(key)) end end);
        BindingCapture:SetScript('OnKeyUp',function(self,key) if key=='W' then self.held=false; RunBinding(GetBindingAction(key),'up') end end);
        BindingCapture:SetScript('OnHide',function(self) if self.held then self.held=false; RunBinding('MOVEFORWARD','up') end end);
        BindingCapture:Show();
    )LUA"));
    TestTrue(TEXT("The reopened keyboard capture is drawn"), UI->FrameManager->IsFrameDrawn(UI->FrameManager->FindFrame(TEXT("BindingCapture"))));
    Input(EKeys::W);
    TestTrue(TEXT("Captured W is held by RunBinding through FrameXML"), Controller->IsInputKeyDown(EKeys::W) &&
        Controller->ScriptBindingKeys.Contains(EKeys::W) && !Controller->HeldBindingKeys.Contains(EKeys::W));
    Input(EKeys::W, IE_Released, 0);
    TestTrue(TEXT("Captured W up releases movement through RunBinding"), !Controller->IsInputKeyDown(EKeys::W) &&
        !Controller->ScriptBindingKeys.Contains(EKeys::W));
    Input(EKeys::W);
    Check(TEXT("OnHide releases the key while its hardware source is still down"),TEXT(
        "assert(BindingCapture.held); BindingCapture:Hide(); assert(not BindingCapture.held)"));
    Controller->ProcessPlayerInput(1.f/60, false);
    TestTrue(TEXT("The dialog releases Lua movement before hardware key-up"), !Controller->IsInputKeyDown(EKeys::W) &&
        !Controller->ScriptBindingKeys.Contains(EKeys::W) && Controller->PressedBindingKeys.Contains(EKeys::W));
    Input(EKeys::W, IE_Released, 0);
    Check(TEXT("Start a scripted move before focus loss"),TEXT("RunBinding('MOVEFORWARD')"));
    Controller->FlushPressedKeys();
    TestTrue(TEXT("Focus-loss flush clears held script movement"), !Controller->IsInputKeyDown(EKeys::W) && Controller->ScriptBindingKeys.IsEmpty());
    Check(TEXT("Overrides accept a canonical frame or its RestrictedFrames surrogate and never become saved keys"), TEXT(R"LUA(
        OverrideA = CreateFrame('Frame', nil, UIParent)
        OverrideB = CreateFrame('Frame', nil, UIParent)
        local surrogate = setmetatable({[0] = OverrideA[0], [1] = OverrideA}, getmetatable(OverrideA))
        assert(not pcall(SetOverrideBinding, {__handle = OverrideA.__handle}, true, 'F8', 'TOGGLEBACKPACK'))
        assert(not pcall(ClearOverrideBindings, {OverrideA}))
        assert(not pcall(SetOverrideBindingMacro, OverrideA, true, 'F8'))
        assert(select('#', SetOverrideBinding(OverrideA, false, 'f8', 'TOGGLESPELLBOOK')) == 0)
        SetOverrideBinding(OverrideB, 0, 'F8', 'TOGGLEBACKPACK')
        assert(GetBindingAction('F8', true) == 'TOGGLEBACKPACK')
        SetOverrideBinding(surrogate, true, 'F8', 'TOGGLESPELLBOOK')
        SetOverrideBinding(OverrideB, 'false', 'F8', 'TOGGLEBACKPACK')
        assert(GetBindingAction('F8', 0) == '' and GetBindingAction('F8', 1) == 'TOGGLESPELLBOOK')
        for _,key in ipairs({GetBindingKey('TOGGLESPELLBOOK')}) do assert(key ~= 'F8') end
        assert(GetBindingByKey('F8') == 'TOGGLESPELLBOOK')
        SetOverrideBinding(OverrideB, true, 'F8', 'TOGGLEBACKPACK')
        assert(GetBindingAction('F8', true) == 'TOGGLEBACKPACK')
        SetOverrideBinding(surrogate, true, 'F8', 'TOGGLESPELLBOOK')
        assert(GetBindingAction('F8', true) == 'TOGGLESPELLBOOK')
        SetOverrideBinding(OverrideA, false, 'F8', 'TOGGLESPELLBOOK')
        assert(GetBindingAction('F8', true) == 'TOGGLEBACKPACK')
        SetOverrideBinding(OverrideB, nil, 'F8', '')
        assert(GetBindingAction('F8', true) == 'TOGGLESPELLBOOK')
        SetOverrideBinding(surrogate, true, 'F8', nil)
        assert(GetBindingAction('F8', true) == '')
    )LUA"));
    Check(TEXT("Install one override on a saved key and another via the same owner"), TEXT(R"LUA(
        assert(SetBinding('F8','TOGGLEBACKPACK'))
        SetOverrideBinding(OverrideA, true, 'F8', 'TOGGLESPELLBOOK')
        SetOverrideBinding(OverrideA, false, 'F7', 'MOVEFORWARD')
        SetOverrideBinding(OverrideB, false, 'F7', 'MOVEBACKWARD')
        assert(GetBindingAction('F8')=='TOGGLEBACKPACK')
    )LUA"));
    Tap(EKeys::F8);
    Check(TEXT("The native command uses the override and clearing its owner preserves another owner"), TEXT(R"LUA(
        assert(BookToggles == 8)
        assert(select('#', ClearOverrideBindings(OverrideA)) == 0)
        assert(GetBindingAction('F8', true) == 'TOGGLEBACKPACK')
        assert(GetBindingAction('F7', true) == 'MOVEBACKWARD')
        ClearOverrideBindings(OverrideB)
    )LUA"));

    Check(TEXT("Set up named click and typed release actions"), TEXT(R"LUA(
        BindingTrace = {}
        local function trace(value) table.insert(BindingTrace, value) end
        local button=CreateFrame('Button','OverrideClickTarget',UIParent)
        button:SetScript('OnMouseDown', function(_, b) trace(b .. ':down') end)
        button:SetScript('OnMouseUp', function(_, b) trace(b .. ':up') end)
        button:SetScript('OnClick', function(_, b, down) trace(b .. ':' .. (down and 'clickDown' or 'clickUp')) end)
        SetOverrideBindingClick(OverrideA, false, 'F8', button:GetName())
        assert(GetBindingAction('F8', true) == 'CLICK OverrideClickTarget:LeftButton')
        SetOverrideBindingClick(OverrideA, true, 'CTRL-F8', button:GetName(), 'RightButton')
        SetOverrideBindingMacro(OverrideA, false, 'F9', 37)
        SetOverrideBindingItem(OverrideA, false, 'F10', 'Item with spaces')
        SetOverrideBindingSpell(OverrideA, false, 'F11', 'Spell(Rank 2)')
        assert(GetBindingAction('F9', true) == 'MACRO 37')
        assert(GetBindingAction('F10', true) == 'ITEM Item with spaces')
        assert(GetBindingAction('F11', true) == 'SPELL Spell(Rank 2)')
        OriginalCastSpellByName, OriginalUseItemByName, OriginalRunMacro = CastSpellByName, UseItemByName, RunMacro
        function RunMacro(value) trace(type(value) .. ':' .. tostring(value)) end
        function UseItemByName(value) trace('item:' .. value) end
        function CastSpellByName(value) trace('spell:' .. value) end
    )LUA"));
    Input(EKeys::LeftControl); Input(EKeys::F8); Input(EKeys::F8, IE_Repeat);
    Check(TEXT("The named button receives mouse-down once and displays its pressed state"), TEXT(
        "assert(table.concat(BindingTrace,',') == 'RightButton:down' and OverrideClickTarget:GetButtonState() == 'PUSHED')"));
    Input(EKeys::LeftControl, IE_Released, 0); Input(EKeys::F8, IE_Released, 0);
    Check(TEXT("A named virtual right button uses the default up click phase after Ctrl is released"), TEXT(
        "assert(table.concat(BindingTrace,',') == 'RightButton:down,RightButton:up,RightButton:clickUp')"));
    Check(TEXT("Register a down-only phase and exercise the default named button"), TEXT(
        "OverrideClickTarget:RegisterForClicks('AnyDown'); BindingTrace = {}"));
    Tap(EKeys::F8);
    Check(TEXT("Only the registered click phase invokes OnClick"), TEXT(
        "assert(table.concat(BindingTrace,',') == 'LeftButton:down,LeftButton:clickDown,LeftButton:up'); BindingTrace = {}"));
    Input(EKeys::F9); Input(EKeys::F10); Input(EKeys::F11); Input(EKeys::F11, IE_Repeat);
    Check(TEXT("Neither press nor repeat runs macro, item or spell actions"), TEXT("assert(#BindingTrace == 0)"));
    Check(TEXT("Reassign one held override before release"), TEXT(
        "SetOverrideBindingSpell(OverrideA, false, 'F11', 'Replacement spell')"));
    Input(EKeys::F9, IE_Released, 0); Input(EKeys::F10, IE_Released, 0); Input(EKeys::F11, IE_Released, 0);
    Check(TEXT("Release runs each typed action once, using the active command for the original chord"), TEXT(
        "assert(table.concat(BindingTrace,',') == 'number:37,item:Item with spaces,spell:Replacement spell'); BindingTrace = {}"));
    Check(TEXT("Observe the effective modifiers inside the key-bound spell action"), TEXT(R"LUA(
        local original = CastSpellByName
        function CastSpellByName(value)
            if value == 'Visible ALT' or value == 'Consumed ALT' then
                table.insert(BindingTrace, value .. ':' .. tostring(IsAltKeyDown()))
            else
                original(value)
            end
        end
        SetOverrideBindingSpell(OverrideA, false, 'F12', 'Visible ALT')
    )LUA"));
    Input(EKeys::LeftAlt); Input(EKeys::F12); Input(EKeys::LeftAlt, IE_Released, 0); Input(EKeys::F12, IE_Released, 0);
    Check(TEXT("An unconsumed modifier survives an earlier physical release"), TEXT(R"LUA(
        assert(table.concat(BindingTrace, ',') == 'Visible ALT:true' and not IsAltKeyDown())
        SetOverrideBindingSpell(OverrideA, false, 'ALT-F12', 'Consumed ALT')
        BindingTrace = {}
    )LUA"));
    Input(EKeys::LeftAlt); Tap(EKeys::F12); Input(EKeys::LeftAlt, IE_Released, 0);
    Check(TEXT("A modifier used by the selected chord does not reach the spell"), TEXT(
        "assert(table.concat(BindingTrace, ',') == 'Consumed ALT:false'); BindingTrace = {}"));
    Input(EKeys::F8); Input(EKeys::F9); Controller->FlushPressedKeys();
    Check(TEXT("Focus loss returns the virtual button to normal without activating a release binding"), TEXT(
        "assert(OverrideClickTarget:GetButtonState() == 'NORMAL' and #BindingTrace == 2)"));
    Input(EKeys::F8, IE_Released, 0); Input(EKeys::F9, IE_Released, 0);
    Check(TEXT("Late hardware releases cannot activate already cancelled bindings"), TEXT(R"LUA(
        assert(#BindingTrace == 2 and GetBindingAction('F9',true) == 'MACRO 37')
    )LUA"));
    Check(TEXT("Set up keyboard capture that can receive an outstanding release"), TEXT(R"LUA(
        BindingTrace = {}
        BindingCapture:SetScript('OnKeyUp', function(_, key) table.insert(BindingTrace, 'keyUp:' .. key) end)
        OverrideClickTarget:RegisterForClicks('AnyUp')
    )LUA"));
    Input(EKeys::F11);
    Check(TEXT("Open the capture after pressing the spell binding"), TEXT("BindingCapture:Show()"));
    Input(EKeys::F11, IE_Released, 0);
    Check(TEXT("The keyboard capture gets key-up instead of casting the spell"), TEXT(
        "assert(table.concat(BindingTrace, ',') == 'keyUp:F11'); BindingCapture:Hide(); BindingTrace = {}"));
    Input(EKeys::F8);
    Check(TEXT("Open the capture while a virtual click is held"), TEXT(
        "assert(OverrideClickTarget:GetButtonState() == 'PUSHED'); BindingCapture:Show()"));
    Input(EKeys::F8, IE_Released, 0);
    Check(TEXT("The capture cancels the pressed visual and prevents the virtual click"), TEXT(R"LUA(
        assert(table.concat(BindingTrace, ',') == 'LeftButton:down,keyUp:F8')
        assert(OverrideClickTarget:GetButtonState() == 'NORMAL')
        BindingCapture:Hide()
        BindingTrace = {}
    )LUA"));
    Tap(EKeys::F9);
    Check(TEXT("The next macro still activates after the keyboard capture closes"), TEXT(R"LUA(
        assert(table.concat(BindingTrace, ',') == 'number:37')
        SetOverrideBindingClick(OverrideA, false, 'F9', 'OverrideClickTarget', 'RightButton')
        BindingTrace = {}
    )LUA"));

    Input(EKeys::F8);
    Check(TEXT("Disabling a button cancels its original key"), TEXT("OverrideClickTarget:Disable(); OverrideClickTarget:Enable()"));
    Input(EKeys::F9);
    Input(EKeys::F8, IE_Released, 0);
    Check(TEXT("The old release leaves the new press held"), TEXT(R"LUA(
        assert(table.concat(BindingTrace, ',') == 'LeftButton:down,RightButton:down')
        assert(OverrideClickTarget:GetButtonState() == 'PUSHED')
    )LUA"));
    Input(EKeys::F9, IE_Released, 0);
    Check(TEXT("Only the physical key that owns the new press completes the click"), TEXT(R"LUA(
        assert(table.concat(BindingTrace, ',') == 'LeftButton:down,RightButton:down,RightButton:up,RightButton:clickUp')
        assert(OverrideClickTarget:GetButtonState() == 'NORMAL')
        BindingTrace = {}
    )LUA"));
    Input(EKeys::F8);
    Check(TEXT("Change the click registration from the mouse-up script"), TEXT(R"LUA(
        OverrideClickTarget:SetScript('OnMouseUp', function(self, button)
            table.insert(BindingTrace, button .. ':up')
            self:RegisterForClicks('AnyDown')
        end)
    )LUA"));
    Input(EKeys::F8, IE_Released, 0);
    Check(TEXT("Mouse-up registration changes take effect on that edge"), TEXT(R"LUA(
        assert(table.concat(BindingTrace, ',') == 'LeftButton:down,LeftButton:up')
        assert(OverrideClickTarget:GetButtonState() == 'NORMAL')
        LoadBindings(0)
        assert(GetBindingAction('F8') == '' and GetBindingAction('F8',true) == 'CLICK OverrideClickTarget:LeftButton')
        ClearOverrideBindings(OverrideA)
        CastSpellByName, UseItemByName, RunMacro = OriginalCastSpellByName, OriginalUseItemByName, OriginalRunMacro
    )LUA"));

    Check(TEXT("Build 12340 distinguishes a panel default from a manually assignable command"), TEXT(R"LUA(
        local defaults = {Y='TOGGLEACHIEVEMENT', ['SHIFT-Y']='TOGGLESTATISTICS', H='TOGGLECHARACTER4',
            ['SHIFT-I']='TOGGLEPETBOOK', ['SHIFT-P']='TOGGLECHARACTER3', K='TOGGLECHARACTER1',
            U='TOGGLECHARACTER2', O='TOGGLESOCIAL', I='TOGGLELFGPARENT'}
        for key, command in pairs(defaults) do
            assert(GetBindingAction(key) == command and GetBindingKey(command) == key)
        end
        local listed = {}
        for row = 1, GetNumBindings() do listed[GetBinding(row)] = true end
        for _, command in ipairs({'TOGGLECURRENCY','TOGGLEINSCRIPTION','TOGGLELFRPARENT','TOGGLEFRIENDSTAB',
            'TOGGLEWHOTAB','TOGGLECHATTAB','TOGGLERAIDTAB'}) do
            assert(listed[command] and not GetBindingKey(command) and SetBinding('F6',command))
        end
        assert(not SetBinding('F6','HEADER_INTERFACE') and not SetBinding('F6','UNKNOWN_PANEL'))
        assert(SetBinding('F6','TOGGLECURRENCY') and GetBindingKey('TOGGLECURRENCY') == 'F6')
        PanelTrace = {}
        local function trace(value) table.insert(PanelTrace, value) end
        function ToggleAchievementFrame(stats) trace(stats == 1 and 'statistics' or 'achievements') end
        function TogglePVPFrame() trace('pvp') end
        function ToggleSpellBook(book) trace(book) end
        function ToggleLFDParentFrame() trace('dungeon-finder') end
        function ToggleCharacter(tab) trace(tab) end
        BOOKTYPE_PET = 'pet'
    )LUA"));
    Input(EKeys::Y); Input(EKeys::Y, IE_Repeat); Input(EKeys::Y, IE_Released, 0);
    Input(EKeys::LeftShift); Tap(EKeys::Y); Tap(EKeys::I); Input(EKeys::LeftShift, IE_Released, 0);
    Tap(EKeys::H); Tap(EKeys::I); Tap(EKeys::F6);
    Check(TEXT("Native down edges call the matching stock panel exactly once"), TEXT(R"LUA(
        assert(table.concat(PanelTrace, ',') == 'achievements,statistics,pet,pvp,dungeon-finder,TokenFrame')
        PanelTrace = {}
        SetOverrideBinding(OverrideA, true, 'Y', 'TOGGLECURRENCY')
        assert(GetBindingAction('Y') == 'TOGGLEACHIEVEMENT' and GetBindingAction('Y',true) == 'TOGGLECURRENCY')
        RunBinding('TOGGLECHARACTER3')
        RunBinding('TOGGLESTATISTICS','up')
    )LUA"));
    Tap(EKeys::Y);
    Check(TEXT("Script, physical override and explicit unbind share panel dispatch"), TEXT(R"LUA(
        assert(table.concat(PanelTrace, ',') == 'PetPaperDollFrame,TokenFrame')
        ClearOverrideBindings(OverrideA)
        assert(SetBinding('Y') and GetBindingAction('Y') == '')
    )LUA"));
    Tap(EKeys::Y);
    Check(TEXT("Existing profile choices still shadow a newly added default"), TEXT(R"LUA(
        assert(#PanelTrace == 2)
        IdleWowUIState.bindings.H = 'VEHICLENEXTSEAT'
        IdleWowUIState.bindings.I = 'TOGGLEBACKPACK'
        assert(GetBindingAction('H') == 'VEHICLENEXTSEAT' and GetBindingAction('I') == 'TOGGLEBACKPACK')
        function ToggleBackpack() table.insert(PanelTrace, 'backpack') end
    )LUA"));
    Tap(EKeys::H); Tap(EKeys::I);
    Check(TEXT("Reset restores stock defaults and removes temporary currency assignment"), TEXT(R"LUA(
        assert(table.concat(PanelTrace, ',') == 'PetPaperDollFrame,TokenFrame,backpack')
        LoadBindings(0)
        assert(GetBindingAction('Y') == 'TOGGLEACHIEVEMENT' and not GetBindingKey('TOGGLECURRENCY'))
        assert(GetBindingAction('H') == 'TOGGLECHARACTER4' and GetBindingAction('I') == 'TOGGLELFGPARENT')
    )LUA"));
    UI->bUILoaded = false;

    // Real native key 2 -> stance bar button 2 -> spell 78 -> wire packet.
    // A queue-only socket never calls Connect and has no socket/thread.
    Connection.State=EWowSessionState::WorldInGame; Connection.TargetGuid=2;
    Connection.WorldSocket=MakeShared<FWowWorldSocket,ESPMode::ThreadSafe>();
    auto& Handler=Connection.PacketHandler; Handler.EntityManager.LocalPlayerGuid=1;
    auto& Player=Handler.EntityManager.PromoteToTyped(1,WowTypeMask::OBJECT|WowTypeMask::UNIT|WowTypeMask::PLAYER);
    Player.SetField(UnitField::BYTES_0,3|(1<<8)|(1<<24)); Player.SetField(UnitField::BYTES_2,17u<<24);
    Player.SetField(UnitField::HEALTH,70); Player.SetField(UnitField::POWER2,200);
    Handler.ActionButtons.SetNumZeroed(144); Handler.ActionButtons[73]=78;
    uint32 SentSpell=0; Connection.OnLocalCastSent.BindLambda([&](uint32 Spell,uint8){SentSpell=Spell;});
    Check(TEXT("Subscribe to action-bar state updates"),TEXT(R"LUA(
        ActionStateUpdates=0
        local listener=CreateFrame('Frame',nil,UIParent)
        listener:SetScript('OnEvent',function() ActionStateUpdates=ActionStateUpdates+1 end)
        listener:RegisterEvent('ACTIONBAR_UPDATE_STATE')
    )LUA"));
    Tap(EKeys::Two);
    Check(TEXT("Native action 2 refreshes action-bar state once"),TEXT("assert(ActionStateUpdates==1)"));
    FWowWorldSocket::FQueuedPacket Queued;
    if(TestTrue(TEXT("Native action 2 submits the Heroic Strike request"),Connection.WorldSocket->SendQueue.Dequeue(Queued) && Queued.Frame.Num()>=16))
    {
        const TArray<uint8>& Packet=Queued.Frame;
        uint32 Opcode=0; FMemory::Memcpy(&Opcode,Packet.GetData()+2,4);
        FPacketReader Reader(Packet.GetData()+6,Packet.Num()-6); Reader.ReadU8(); const uint32 Spell=Reader.ReadU32(); Reader.ReadU8();
        TestTrue(TEXT("Heroic Strike keeps its actual opcode, spell and unit target"),Opcode==WowOpcode::CMSG_CAST_SPELL && Spell==78 && SentSpell==78 && Reader.ReadU32()==2 && Reader.ReadPackedGuid()==2);
        TestTrue(TEXT("One key activation creates one cast request"),Connection.WorldSocket->SendQueue.IsEmpty());
    }
    Connection.State=EWowSessionState::Disconnected; Controller->FlushPressedKeys(); UI->Deinitialize();
    Controller->Destroy(); World->DestroyWorld(false); GEngine->DestroyWorldContext(World);
    return true;
}
#endif
