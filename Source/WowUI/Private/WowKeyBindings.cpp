#include "WowKeyBindings.h"
#include "LuaApi/LuaApiRegistry.h"
#include "WowEventSystem.h"
#include "WowSavedVariables.h"
#include "WowModifiedClicks.h"

#if __has_include("lua.h")
extern "C" {
#include "lua.h"
#include "lauxlib.h"
}
namespace
{
struct FBinding { const char* Action; const char* Key; FKey Native; const char* SecondaryKey = ""; };
const TArray<FBinding>& Defaults()
{
    static const TArray<FBinding> Values={
        {"HEADER_MOVEMENT","",{}},{"MOVEFORWARD","W",EKeys::W},{"MOVEBACKWARD","S",EKeys::S},{"STRAFELEFT","A",EKeys::A},{"STRAFERIGHT","D",EKeys::D},
        {"JUMP","SPACE",EKeys::SpaceBar},{"SITORSTAND","X",EKeys::X},{"TOGGLESHEATH","Z",EKeys::Z},{"TOGGLEAUTORUN","NUMLOCK",EKeys::NumLock},{"TOGGLERUN","/",EKeys::Slash},
        {"HEADER_ACTIONBAR","",{}},{"ACTIONBUTTON1","1",EKeys::One},{"ACTIONBUTTON2","2",EKeys::Two},{"ACTIONBUTTON3","3",EKeys::Three},
        {"ACTIONBUTTON4","4",EKeys::Four},{"ACTIONBUTTON5","5",EKeys::Five},{"ACTIONBUTTON6","6",EKeys::Six},{"ACTIONBUTTON7","7",EKeys::Seven},
        {"ACTIONBUTTON8","8",EKeys::Eight},{"ACTIONBUTTON9","9",EKeys::Nine},{"ACTIONBUTTON10","0",EKeys::Zero},{"ACTIONBUTTON11","-",EKeys::Hyphen},{"ACTIONBUTTON12","=",EKeys::Equals},
        {"ACTIONPAGE1","SHIFT-1",{}},{"ACTIONPAGE2","SHIFT-2",{}},{"ACTIONPAGE3","SHIFT-3",{}},
        {"ACTIONPAGE4","SHIFT-4",{}},{"ACTIONPAGE5","SHIFT-5",{}},{"ACTIONPAGE6","SHIFT-6",{}},
        {"PREVIOUSACTIONPAGE","SHIFT-UP",{},"SHIFT-MOUSEWHEELUP"},
        {"NEXTACTIONPAGE","SHIFT-DOWN",{},"SHIFT-MOUSEWHEELDOWN"},
        // WTF/DefaultBindings.wtf. FrameXML dispatches these on both press and release.
        {"BONUSACTIONBUTTON1","CTRL-1",{}},{"BONUSACTIONBUTTON2","CTRL-2",{}},{"BONUSACTIONBUTTON3","CTRL-3",{}},
        {"BONUSACTIONBUTTON4","CTRL-4",{}},{"BONUSACTIONBUTTON5","CTRL-5",{}},{"BONUSACTIONBUTTON6","CTRL-6",{}},
        {"BONUSACTIONBUTTON7","CTRL-7",{}},{"BONUSACTIONBUTTON8","CTRL-8",{}},{"BONUSACTIONBUTTON9","CTRL-9",{}},
        {"BONUSACTIONBUTTON10","CTRL-0",{}},
        {"HEADER_INTERFACE","",{}},{"TOGGLEBACKPACK","B",EKeys::B},{"TOGGLECHARACTER0","C",EKeys::C},{"TOGGLEQUESTLOG","L",EKeys::L},
        {"TOGGLESPELLBOOK","P",EKeys::P},{"TOGGLETALENTS","N",EKeys::N},{"TOGGLEWORLDMAP","M",EKeys::M},{"TOGGLEGUILDTAB","J",EKeys::J},
        {"OPENCHAT","ENTER",EKeys::Enter},{"TOGGLEGAMEMENU","ESCAPE",EKeys::Escape},{"TARGETNEARESTENEMY","TAB",EKeys::Tab},
        {"TARGETLASTHOSTILE","G",EKeys::G},{"ASSISTTARGET","F",EKeys::F},{"TARGETLASTTARGET","",{}},
        {"TARGETPREVIOUSENEMY","SHIFT-TAB",{}},{"TARGETNEARESTFRIEND","CTRL-TAB",{}},
        {"TARGETPREVIOUSFRIEND","CTRL-SHIFT-TAB",{}},{"TARGETNEARESTENEMYPLAYER","",{}},
        {"TARGETPREVIOUSENEMYPLAYER","",{}},{"TARGETNEARESTFRIENDPLAYER","",{}},
        {"TARGETPREVIOUSFRIENDPLAYER","",{}},
        {"HEADER_VEHICLE","",{}},{"VEHICLEPREVSEAT","",{}},{"VEHICLENEXTSEAT","",{}}
    }; return Values;
}
void Preferences(lua_State* L)
{
    lua_getglobal(L,"IdleWowUIState");
    if(!lua_istable(L,-1)) { lua_pop(L,1); lua_newtable(L); lua_pushvalue(L,-1); lua_setglobal(L,"IdleWowUIState"); }
    lua_getfield(L,-1,"bindings");
    if(!lua_istable(L,-1)) { lua_pop(L,1); lua_newtable(L); lua_pushvalue(L,-1); lua_setfield(L,-3,"bindings"); }
    lua_remove(L,-2);
    lua_getfield(L,LUA_REGISTRYINDEX,"IdleWowBindingsSaved");
    if(lua_isnil(L,-1))
    {
        lua_pop(L,1); lua_newtable(L); lua_pushnil(L);
        while(lua_next(L,-3)) { lua_pushvalue(L,-2); lua_pushvalue(L,-2); lua_settable(L,-5); lua_pop(L,1); }
        lua_setfield(L,LUA_REGISTRYINDEX,"IdleWowBindingsSaved");
    }
    else lua_pop(L,1);
}
TMap<FString,FString> Bindings(lua_State* L)
{
    TMap<FString,FString> Result;
    for (const auto& D : Defaults())
    {
        if (*D.Key) Result.Add(UTF8_TO_TCHAR(D.Key), UTF8_TO_TCHAR(D.Action));
        if (*D.SecondaryKey) Result.Add(UTF8_TO_TCHAR(D.SecondaryKey), UTF8_TO_TCHAR(D.Action));
    }
    Preferences(L); lua_pushnil(L);
    while(lua_next(L,-2)) { if(lua_type(L,-2)==LUA_TSTRING && lua_type(L,-1)==LUA_TSTRING) Result.Add(UTF8_TO_TCHAR(lua_tostring(L,-2)),UTF8_TO_TCHAR(lua_tostring(L,-1))); lua_pop(L,1); } lua_pop(L,1);
    return Result;
}
TArray<FString> Keys(lua_State* L,const FString& Action)
{
    TArray<FString> Result; for(const auto& Pair:Bindings(L)) if(Pair.Value==Action) Result.Add(Pair.Key); Result.Sort(); return Result;
}
void Register(lua_State* L,const char* Name,lua_CFunction Fn) { lua_pushcfunction(L,Fn); lua_setglobal(L,Name); }
}
FString FWowKeyBindings::Action(lua_State* L,const FString& Key,bool AllowModifierFallback)
{
    if(!L) return {};
    const auto Values=Bindings(L); FString Name=Key.ToUpper();
    // An exact assignment, including an explicitly unbound chord, takes priority.
    if(const auto* Exact=Values.Find(Name)) return *Exact;
    if(!AllowModifierFallback) return {};
    for(bool Removed=true; Removed;)
    {
        Removed=false;
        for(const TCHAR* Prefix:{TEXT("ALT-"),TEXT("CTRL-"),TEXT("SHIFT-"),TEXT("LALT-"),TEXT("RALT-"),TEXT("LCTRL-"),TEXT("RCTRL-"),TEXT("LSHIFT-"),TEXT("RSHIFT-")})
            if(Name.StartsWith(Prefix)) {Name.RightChopInline(FCString::Strlen(Prefix)); Removed=true; break;}
    }
    return Values.FindRef(Name);
}
void FWowKeyBindings::RegisterApi(lua_State* L)
{
    WowModifiedClicks::RegisterApi(L);
    Register(L,"GetNumBindings",[](lua_State* S)->int { lua_pushinteger(S,Defaults().Num()); return 1; });
    Register(L,"GetBinding",[](lua_State* S)->int { const int32 I=luaL_checkinteger(S,1)-1; if(!Defaults().IsValidIndex(I)) { lua_pushnil(S); return 1; } const auto& D=Defaults()[I]; lua_pushstring(S,D.Action); const auto Bound=Keys(S,UTF8_TO_TCHAR(D.Action)); for(int32 N=0;N<2;++N) { if(Bound.IsValidIndex(N)) lua_pushstring(S,TCHAR_TO_UTF8(*Bound[N])); else lua_pushnil(S); } return 3; });
    Register(L,"GetBindingKey",[](lua_State* S)->int { const auto Bound=Keys(S,UTF8_TO_TCHAR(luaL_checkstring(S,1))); for(const auto& Key:Bound) lua_pushstring(S,TCHAR_TO_UTF8(*Key)); return Bound.Num(); });
    Register(L,"GetBindingAction",[](lua_State* S)->int { const FString Value=Action(S,UTF8_TO_TCHAR(luaL_checkstring(S,1))); lua_pushstring(S,TCHAR_TO_UTF8(*Value)); return 1; });
    lua_getglobal(L,"GetBindingAction"); lua_setglobal(L,"GetBindingByKey");
    lua_getglobal(L,"GetBindingAction"); lua_setglobal(L,"GetBindingFromClick");
    Register(L, "RunBinding", [](lua_State* S)->int {
        const FString Command = UTF8_TO_TCHAR(luaL_checkstring(S, 1));
        const bool bDown = !lua_isstring(S, 2) || FCStringAnsi::Stricmp(lua_tostring(S, 2), "up") != 0;
        if (const auto* Context = WowLuaApi::GetContext(S); !Command.IsEmpty() && Context && Context->RunBindingCommand)
            Context->RunBindingCommand(Command, bDown);
        return 0;
    });
    Register(L,"SetBinding",[](lua_State* S)->int {
        const FString Key=FString(UTF8_TO_TCHAR(luaL_checkstring(S,1))).ToUpper(),Command=UTF8_TO_TCHAR(luaL_optstring(S,2,"")); bool Valid=Command.IsEmpty();
        Valid |= Command == TEXT("VEHICLEPREVSEAT") || Command == TEXT("VEHICLENEXTSEAT")
            || Command == TEXT("TARGETLASTTARGET");
        for(const auto& D:Defaults())
        {
            const bool bUnboundTargetAction = FCStringAnsi::Strstr(D.Action, "PLAYER") &&
                (FCStringAnsi::Strncmp(D.Action, "TARGETNEAREST", 13) == 0 ||
                    FCStringAnsi::Strncmp(D.Action, "TARGETPREVIOUS", 14) == 0);
            Valid |= Command == UTF8_TO_TCHAR(D.Action) && (*D.Key || bUnboundTargetAction);
        }
        if(Key.IsEmpty() || Key.Len()>64 || !Valid) { lua_pushboolean(S,0); return 1; }
        Preferences(S); lua_pushstring(S,TCHAR_TO_UTF8(*Command)); lua_setfield(S,-2,TCHAR_TO_UTF8(*Key)); lua_pop(S,1);
        if(auto* C=WowLuaApi::GetContext(S); C && C->EventSystem) C->EventSystem->FireEvent(TEXT("UPDATE_BINDINGS")); lua_pushboolean(S,1); return 1;
    });
    Register(L,"SaveBindings",[](lua_State* S)->int {
        Preferences(S); lua_newtable(S); lua_pushnil(S);
        while(lua_next(S,-3)) { lua_pushvalue(S,-2); lua_pushvalue(S,-2); lua_settable(S,-5); lua_pop(S,1); }
        lua_setfield(S,LUA_REGISTRYINDEX,"IdleWowBindingsSaved"); lua_pop(S,1); WowModifiedClicks::Save(S); FWowSavedVariables::SaveAll(S); return 0;
    });
    Register(L,"GetCurrentBindingSet",[](lua_State* S)->int { lua_pushinteger(S,2); return 1; });
    Register(L,"LoadBindings",[](lua_State* S)->int {
        const bool Reset=luaL_optinteger(S,1,0)==0; Preferences(S); lua_pop(S,1); lua_getglobal(S,"IdleWowUIState"); lua_newtable(S);
        if(!Reset) { lua_getfield(S,LUA_REGISTRYINDEX,"IdleWowBindingsSaved"); lua_pushnil(S); while(lua_next(S,-2)) { lua_pushvalue(S,-2); lua_pushvalue(S,-2); lua_settable(S,-6); lua_pop(S,1); } lua_pop(S,1); }
        lua_setfield(S,-2,"bindings"); lua_pop(S,1); WowModifiedClicks::Load(S,Reset); if(auto* C=WowLuaApi::GetContext(S); C && C->EventSystem) C->EventSystem->FireEvent(TEXT("UPDATE_BINDINGS")); return 0;
    });
}
#else
FString FWowKeyBindings::Action(lua_State*,const FString&,bool) { return {}; }
void FWowKeyBindings::RegisterApi(lua_State*) {}
#endif
FString FWowKeyBindings::KeyName(const FKey& Key)
{
#if __has_include("lua.h")
    for(const auto& D:Defaults()) if(D.Native==Key) return UTF8_TO_TCHAR(D.Key);
#endif
    if(Key==EKeys::BackSpace) return TEXT("BACKSPACE");
    if(Key==EKeys::Delete) return TEXT("DELETE");
    if(Key==EKeys::LeftMouseButton) return TEXT("BUTTON1"); if(Key==EKeys::RightMouseButton) return TEXT("BUTTON2");
    if(Key==EKeys::MiddleMouseButton) return TEXT("BUTTON3");
    if(Key==EKeys::ThumbMouseButton) return TEXT("BUTTON4"); if(Key==EKeys::ThumbMouseButton2) return TEXT("BUTTON5");
    if(Key==EKeys::MouseScrollUp) return TEXT("MOUSEWHEELUP"); if(Key==EKeys::MouseScrollDown) return TEXT("MOUSEWHEELDOWN");
    if(Key==EKeys::Comma) return TEXT(","); if(Key==EKeys::Period) return TEXT(".");
    if(Key==EKeys::Semicolon) return TEXT(";"); if(Key==EKeys::Apostrophe) return TEXT("'");
    if(Key==EKeys::LeftBracket) return TEXT("["); if(Key==EKeys::RightBracket) return TEXT("]");
    if(Key==EKeys::Backslash) return TEXT("\\"); if(Key==EKeys::Tilde) return TEXT("`");
    const FKey Numpad[]={EKeys::NumPadZero,EKeys::NumPadOne,EKeys::NumPadTwo,EKeys::NumPadThree,EKeys::NumPadFour,EKeys::NumPadFive,EKeys::NumPadSix,EKeys::NumPadSeven,EKeys::NumPadEight,EKeys::NumPadNine};
    for(int32 I=0;I<UE_ARRAY_COUNT(Numpad);++I) if(Key==Numpad[I]) return FString::Printf(TEXT("NUMPAD%d"),I);
    if(Key==EKeys::Add) return TEXT("NUMPADPLUS"); if(Key==EKeys::Subtract) return TEXT("NUMPADMINUS");
    if(Key==EKeys::Multiply) return TEXT("NUMPADMULTIPLY"); if(Key==EKeys::Divide) return TEXT("NUMPADDIVIDE");
    if(Key==EKeys::Decimal) return TEXT("NUMPADDECIMAL");
    if(Key==EKeys::LeftShift) return TEXT("LSHIFT"); if(Key==EKeys::RightShift) return TEXT("RSHIFT");
    if(Key==EKeys::LeftControl) return TEXT("LCTRL"); if(Key==EKeys::RightControl) return TEXT("RCTRL");
    if(Key==EKeys::LeftAlt) return TEXT("LALT"); if(Key==EKeys::RightAlt) return TEXT("RALT");
    return Key.ToString().ToUpper();
}
FKey FWowKeyBindings::GameplayKey(const FString& Action)
{
#if __has_include("lua.h")
    for(const auto& D:Defaults()) if(Action==UTF8_TO_TCHAR(D.Action)) return D.Native;
#endif
    return EKeys::Invalid;
}
bool FWowKeyBindings::IsDefaultGameplayKey(const FKey& Key)
{
#if __has_include("lua.h")
    for(const auto& D:Defaults()) if(D.Native==Key) return true;
#endif
    return false;
}
