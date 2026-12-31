#include "WowKeyBindings.h"
#include "LuaApi/LuaApiRegistry.h"
#include "WowEventSystem.h"
#include "WowSavedVariables.h"
#include "WowModifiedClicks.h"
#include "WowFrameManager.h"

#if __has_include("lua.h")
extern "C" {
#include "lua.h"
#include "lauxlib.h"
}
DEFINE_LOG_CATEGORY_STATIC(LogWowKeyBindings, Log, All);

namespace
{
struct FBinding
{
    const char* Action;
    const char* Key;
    FKey Native;
    const TCHAR* PanelScript = nullptr;
    const char* SecondaryKey = "";
};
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
        {"PREVIOUSACTIONPAGE","SHIFT-UP",{},nullptr,"SHIFT-MOUSEWHEELUP"},
        {"NEXTACTIONPAGE","SHIFT-DOWN",{},nullptr,"SHIFT-MOUSEWHEELDOWN"},
        // WTF/DefaultBindings.wtf. FrameXML dispatches these on both press and release.
        {"BONUSACTIONBUTTON1","CTRL-1",{}},{"BONUSACTIONBUTTON2","CTRL-2",{}},{"BONUSACTIONBUTTON3","CTRL-3",{}},
        {"BONUSACTIONBUTTON4","CTRL-4",{}},{"BONUSACTIONBUTTON5","CTRL-5",{}},{"BONUSACTIONBUTTON6","CTRL-6",{}},
        {"BONUSACTIONBUTTON7","CTRL-7",{}},{"BONUSACTIONBUTTON8","CTRL-8",{}},{"BONUSACTIONBUTTON9","CTRL-9",{}},
        {"BONUSACTIONBUTTON10","CTRL-0",{}},
        {"HEADER_INTERFACE","",{}},{"TOGGLEBACKPACK","B",EKeys::B},{"TOGGLECHARACTER0","C",EKeys::C},{"TOGGLEQUESTLOG","L",EKeys::L},
        {"TOGGLESPELLBOOK","P",EKeys::P},{"TOGGLETALENTS","N",EKeys::N},{"TOGGLEWORLDMAP","M",EKeys::M},{"TOGGLEGUILDTAB","J",EKeys::J},
        // Panel commands from FrameXML/Bindings.xml and keys from WTF/DefaultBindings.wtf, build 12340.
        {"TOGGLEPETBOOK", "SHIFT-I", {}, TEXT("ToggleSpellBook(BOOKTYPE_PET)")},
        {"TOGGLEINSCRIPTION", "", {}, TEXT("ToggleGlyphFrame()")},
        {"TOGGLECHARACTER4", "H", EKeys::H, TEXT("TogglePVPFrame()")},
        {"TOGGLECHARACTER3", "SHIFT-P", {}, TEXT("ToggleCharacter('PetPaperDollFrame')")},
        {"TOGGLECHARACTER2", "U", EKeys::U, TEXT("ToggleCharacter('ReputationFrame')")},
        {"TOGGLECHARACTER1", "K", EKeys::K, TEXT("ToggleCharacter('SkillFrame')")},
        {"TOGGLESOCIAL", "O", EKeys::O, TEXT("ToggleFriendsFrame()")},
        {"TOGGLEFRIENDSTAB", "", {}, TEXT("ToggleFriendsFrame(1)")},
        {"TOGGLEWHOTAB", "", {}, TEXT("ToggleFriendsFrame(2)")},
        {"TOGGLECHATTAB", "", {}, TEXT("ToggleFriendsFrame(4)")},
        {"TOGGLERAIDTAB", "", {}, TEXT("ToggleFriendsFrame(5)")},
        {"TOGGLELFGPARENT", "I", EKeys::I, TEXT("ToggleLFDParentFrame()")},
        {"TOGGLELFRPARENT", "", {}, TEXT("ToggleLFRParentFrame()")},
        {"TOGGLEACHIEVEMENT", "Y", EKeys::Y, TEXT("ToggleAchievementFrame()")},
        {"TOGGLESTATISTICS", "SHIFT-Y", {}, TEXT("ToggleAchievementFrame(1)")},
        {"TOGGLECURRENCY", "", {}, TEXT("ToggleCharacter('TokenFrame')")},
        {"TOGGLEBATTLEFIELDMINIMAP", "SHIFT-M", {}, TEXT("ToggleBattlefieldMinimap()")},
        {"OPENCHAT","ENTER",EKeys::Enter},{"TOGGLEGAMEMENU","ESCAPE",EKeys::Escape},{"TARGETNEARESTENEMY","TAB",EKeys::Tab},
        {"TARGETLASTHOSTILE","G",EKeys::G},{"ASSISTTARGET","F",EKeys::F},{"TARGETLASTTARGET","",{}},
        {"TARGETPREVIOUSENEMY","SHIFT-TAB",{}},{"TARGETNEARESTFRIEND","CTRL-TAB",{}},
        {"TARGETPREVIOUSFRIEND","CTRL-SHIFT-TAB",{}},{"TARGETNEARESTENEMYPLAYER","",{}},
        {"TARGETPREVIOUSENEMYPLAYER","",{}},{"TARGETNEARESTFRIENDPLAYER","",{}},
        {"TARGETPREVIOUSFRIENDPLAYER","",{}},
        {"SCREENSHOT","PRINTSCREEN",{},TEXT("Screenshot()")},
        {"HEADER_VEHICLE","",{}},{"VEHICLEPREVSEAT","",{}},{"VEHICLENEXTSEAT","",{}}
    }; return Values;
}
enum class ESpecialBinding : uint8 { None, Click, Item, Macro, Spell };
struct FSpecialBindingType
{
    const TCHAR* Prefix;
    const char* LuaFunction;
    ESpecialBinding Kind;
};

const FSpecialBindingType* SpecialType(const FString& Command)
{
    static constexpr FSpecialBindingType Types[] = {
        {TEXT("CLICK "), nullptr, ESpecialBinding::Click},
        {TEXT("ITEM "), "UseItemByName", ESpecialBinding::Item},
        {TEXT("MACRO "), "RunMacro", ESpecialBinding::Macro},
        {TEXT("SPELL "), "CastSpellByName", ESpecialBinding::Spell},
    };
    for (const auto& Type : Types)
        if (Command.StartsWith(Type.Prefix)) return &Type;
    return nullptr;
}

const FBinding* FindBindingCommand(const FString& Command)
{
    for (const auto& Default : Defaults())
        if (!FCStringAnsi::Strstr(Default.Action, "HEADER_") && Command == UTF8_TO_TCHAR(Default.Action))
            return &Default;
    return nullptr;
}

bool IsRegisteredCommand(const FString& Command)
{
    return SpecialType(Command) || Command == TEXT("TOGGLEWORLDMAPSIZE") ||
        FindBindingCommand(Command);
}

struct FOverrideBinding
{
    int64 Owner;
    bool bPriority;
    FString Command;
};
using FOverrideBindings = TMap<FString, TArray<FOverrideBinding>>;
constexpr char OverrideBindingsKey[] = "IdleWowOverrideBindings";

FOverrideBindings* OverrideBindings(lua_State* L)
{
    lua_getfield(L, LUA_REGISTRYINDEX, OverrideBindingsKey);
    auto* Result = static_cast<FOverrideBindings*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return Result;
}

void RegisterOverrideStorage(lua_State* L)
{
    if (OverrideBindings(L)) return;
    new (lua_newuserdata(L, sizeof(FOverrideBindings))) FOverrideBindings();
    lua_newtable(L);
    lua_pushcfunction(L, [](lua_State* S) -> int
    {
        static_cast<FOverrideBindings*>(lua_touserdata(S, 1))->~FOverrideBindings();
        return 0;
    });
    lua_setfield(L, -2, "__gc");
    lua_setmetatable(L, -2);
    lua_setfield(L, LUA_REGISTRYINDEX, OverrideBindingsKey);
}

const FString* OverrideAction(lua_State* L, const FString& Key)
{
    const auto* Overrides = OverrideBindings(L);
    const auto* Entries = Overrides ? Overrides->Find(Key) : nullptr;
    if (!Entries || Entries->IsEmpty()) return nullptr;
    for (const auto& Entry : *Entries)
        if (Entry.bPriority) return &Entry.Command;
    return &(*Entries)[0].Command;
}

int64 CanonicalFrameHandle(lua_State* L, int32 Table)
{
    const auto* Context = WowLuaApi::GetContext(L);
    if (!lua_istable(L, Table) || !Context || !Context->FrameManager || !Context->EventSystem)
        return INDEX_NONE;
    Table = Table > 0 ? Table : lua_gettop(L) + Table + 1;
    lua_pushliteral(L, "__handle");
    lua_rawget(L, Table);
    const int64 Handle = lua_type(L, -1) == LUA_TNUMBER ? lua_tointeger(L, -1) : INDEX_NONE;
    lua_pop(L, 1);
    if (!Context->FrameManager->GetFrameDef(Handle) || !Context->EventSystem->PushFrameObject(Handle, L))
        return INDEX_NONE;
    const bool bCanonical = lua_rawequal(L, Table, -1) != 0;
    lua_pop(L, 1);
    return bCanonical ? Handle : INDEX_NONE;
}

int64 OverrideOwner(lua_State* L)
{
    const int64 Direct = CanonicalFrameHandle(L, 1);
    if (Direct != INDEX_NONE || !lua_istable(L, 1)) return Direct;

    // RestrictedFrames passes a surrogate with the real frame at index one.
    // Use the canonical handle so both representations update the same entry.
    const int32 Top = lua_gettop(L);
    lua_rawgeti(L, 1, 1);
    int64 Owner = CanonicalFrameHandle(L, -1);
    if (Owner != INDEX_NONE &&
        (!lua_getmetatable(L, -1) || !lua_getmetatable(L, 1) || !lua_rawequal(L, -1, -2)))
        Owner = INDEX_NONE;
    lua_settop(L, Top);
    return Owner;
}

bool BindingBool(lua_State* L, int32 Index)
{
    switch (lua_type(L, Index))
    {
        case LUA_TBOOLEAN: return lua_toboolean(L, Index) != 0;
        case LUA_TNUMBER: return lua_tointeger(L, Index) != 0;
        case LUA_TSTRING:
        {
            const char* Text = lua_tostring(L, Index);
            return (*Text >= '1' && *Text <= '9') || *Text == 't' || *Text == 'T' ||
                *Text == 'y' || *Text == 'Y' || FCStringAnsi::Stricmp(Text, "on") == 0 ||
                FCStringAnsi::Stricmp(Text, "enabled") == 0;
        }
        default: return false;
    }
}

int SetOverrideBinding(lua_State* L, const TCHAR* Prefix = TEXT(""), bool bClick = false)
{
    const int64 Owner = OverrideOwner(L);
    if (Owner == INDEX_NONE) return luaL_argerror(L, 1, "frame owner expected");
    const char* RawKey = luaL_checkstring(L, 3);
    const char* RawCommand = *Prefix ? luaL_checkstring(L, 4) : lua_tostring(L, 4);
    FString Key = FString(UTF8_TO_TCHAR(RawKey)).ToUpper();
    if (Key.IsEmpty()) return 0;
    FString Command;
    if (RawCommand) Command = FString(Prefix) + UTF8_TO_TCHAR(RawCommand);
    if (bClick)
    {
        const char* Button = lua_tostring(L, 5);
        Command += TEXT(":");
        Command += Button ? UTF8_TO_TCHAR(Button) : TEXT("LeftButton");
    }

    auto* Overrides = OverrideBindings(L);
    auto* Entries = Command.IsEmpty() ? Overrides->Find(Key) : &Overrides->FindOrAdd(Key);
    if (!Entries) return 0;
    Entries->RemoveAll([Owner](const auto& Entry) { return Entry.Owner == Owner; });
    if (!Command.IsEmpty())
        Entries->Insert(FOverrideBinding{Owner, BindingBool(L, 2), MoveTemp(Command)}, 0);
    else if (Entries->IsEmpty())
        Overrides->Remove(Key);
    return 0;
}

int ClearOverrideBindings(lua_State* L)
{
    const int64 Owner = OverrideOwner(L);
    if (Owner == INDEX_NONE) return luaL_argerror(L, 1, "frame owner expected");
    for (auto It = OverrideBindings(L)->CreateIterator(); It; ++It)
    {
        It.Value().RemoveAll([Owner](const auto& Entry) { return Entry.Owner == Owner; });
        if (It.Value().IsEmpty()) It.RemoveCurrent();
    }
    return 0;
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
FString FWowKeyBindings::Action(lua_State* L, const FString& Key, bool bAllowModifierFallback, bool bIncludeOverrides,
    FString* MatchedChord)
{
    if (MatchedChord) MatchedChord->Reset();
    if (!L) return {};
    const auto Values = Bindings(L);
    FString Name = Key.ToUpper();
    const auto Select = [&Name, MatchedChord](const FString& Command)
    {
        if (MatchedChord) *MatchedChord = Name;
        return Command;
    };
    const auto* Override = bIncludeOverrides ? OverrideAction(L, Name) : nullptr;
    if (Override)
    {
        if (IsRegisteredCommand(*Override)) return Select(*Override);
        if (!bAllowModifierFallback) return {};
    }
    // An exact saved assignment, including an explicitly unbound chord, takes priority over fallback.
    else if (const auto* Exact = Values.Find(Name)) return Select(*Exact);
    if (!bAllowModifierFallback) return {};
    for(bool Removed=true; Removed;)
    {
        Removed=false;
        for(const TCHAR* Prefix:{TEXT("ALT-"),TEXT("CTRL-"),TEXT("SHIFT-"),TEXT("LALT-"),TEXT("RALT-"),TEXT("LCTRL-"),TEXT("RCTRL-"),TEXT("LSHIFT-"),TEXT("RSHIFT-")})
            if(Name.StartsWith(Prefix)) {Name.RightChopInline(FCString::Strlen(Prefix)); Removed=true; break;}
    }
    if (const auto* BaseOverride = bIncludeOverrides ? OverrideAction(L, Name) : nullptr)
        return IsRegisteredCommand(*BaseOverride) ? Select(*BaseOverride) : FString();
    return Select(Values.FindRef(Name));
}

bool FWowKeyBindings::IsSpecialAction(const FString& Command)
{
    return SpecialType(Command) != nullptr;
}

FWowKeyBindings::FSpecialBinding FWowKeyBindings::ResolveSpecialAction(
    lua_State* L, const FString& Chord, const FString& Command)
{
    FSpecialBinding Binding;
    Binding.Chord = Chord;
    Binding.Command = Command;
    const auto* Type = SpecialType(Command);
    if (!L || !Type) return Binding;
    Binding.ModifiersAtPress = WowModifiedClicks::PhysicalModifiers(L);
    if (Type->Kind != ESpecialBinding::Click) return Binding;

    FString FrameName;
    if (!Command.Mid(FCString::Strlen(Type->Prefix)).Split(TEXT(":"), &FrameName, &Binding.Button))
        return Binding;
    const auto* Context = WowLuaApi::GetContext(L);
    if (!Context || !Context->FrameManager) return Binding;

    lua_pushstring(L, TCHAR_TO_UTF8(*FrameName));
    lua_rawget(L, LUA_GLOBALSINDEX);
    const int64 Handle = CanonicalFrameHandle(L, -1);
    lua_pop(L, 1);
    const auto* Frame = Context->FrameManager->GetFrameDef(Handle);
    if (Frame && !Frame->bAnonymous && Frame->Type != EWowFrameType::WorldFrame &&
        Frame->Name.Equals(FrameName, ESearchCase::CaseSensitive))
        Binding.ClickFrame = Handle;
    return Binding;
}

bool FWowKeyBindings::DismissPopups(lua_State* L)
{
    if (!L) return false;
    lua_getglobal(L, "StaticPopup_EscapePressed");
    if (!lua_isfunction(L, -1)) { lua_pop(L, 1); return false; }
    const bool bHandled = lua_pcall(L, 0, 1, 0) == 0 && lua_toboolean(L, -1);
    lua_pop(L, 1);
    return bHandled;
}

void FWowKeyBindings::DispatchSpecialAction(lua_State* L, const FSpecialBinding& Binding, bool bDown)
{
    if (!L) return;
    const auto* Type = SpecialType(Binding.Command);
    if (!Type) return;
    const auto* Context = WowLuaApi::GetContext(L);
    auto* Frames = Context ? Context->FrameManager : nullptr;
    if (Type->Kind == ESpecialBinding::Click)
    {
        if (Frames && Binding.ClickFrame != INDEX_NONE)
            Frames->DispatchBindingClick(Binding.ClickFrame, Binding.Button, Binding.SourceKey, bDown);
        return;
    }
    if (bDown) return;

    const FString Argument = Binding.Command.Mid(FCString::Strlen(Type->Prefix));
    lua_getglobal(L, Type->LuaFunction);
    if (!lua_isfunction(L, -1))
    {
        lua_pop(L, 1);
        return;
    }
    // The macro API treats strings as names. The binding syntax also accepts a numeric slot.
    bool bMacroIndex = Type->Kind == ESpecialBinding::Macro && !Argument.IsEmpty();
    for (const TCHAR Char : Argument) bMacroIndex &= Char >= TEXT('0') && Char <= TEXT('9');
    if (bMacroIndex) lua_pushnumber(L, FCString::Atod(*Argument));
    else lua_pushstring(L, TCHAR_TO_UTF8(*Argument));

    FString UnusedButton;
    TGuardValue<FString> MacroButton(Frames && Type->Kind == ESpecialBinding::Macro
        ? Frames->CurrentMouseButton : UnusedButton, TEXT("LeftButton"));
    if (lua_pcall(L, 1, 0, 0) != 0)
    {
        const char* Error = lua_tostring(L, -1);
        UE_LOG(LogWowKeyBindings, Error, TEXT("%s: %hs"), *Binding.Command, Error ? Error : "Lua error");
        lua_pop(L, 1);
    }
}

void FWowKeyBindings::ReleaseSpecialAction(lua_State* L, const FSpecialBinding& Pressed)
{
    // Resolve the original chord again, even if its modifiers were released first.
    FString MatchedChord;
    auto Released = ResolveSpecialAction(L, Pressed.Chord, Action(L, Pressed.Chord, true, true, &MatchedChord));
    Released.SourceKey = Pressed.SourceKey;
    if (Pressed.ClickFrame != Released.ClickFrame)
    {
        CancelSpecialAction(L, Pressed);
        // An assignment to a new click target cannot complete a press on that target.
        if (Released.ClickFrame != INDEX_NONE) return;
    }
    const auto* Type = SpecialType(Released.Command);
    const FKey& Key = Pressed.SourceKey;
    auto* Context = L ? WowLuaApi::GetContext(L) : nullptr;
    if (Context && Type && Type->Kind != ESpecialBinding::Click && !Key.IsMouseButton() &&
        Key != EKeys::MouseScrollUp && Key != EKeys::MouseScrollDown)
    {
        // Keep modifiers held during either edge, except those consumed by the resolved binding.
        const uint8 Mask = (Pressed.ModifiersAtPress | Released.ModifiersAtPress) &
            ~WowModifiedClicks::ChordModifiers(MatchedChord);
        TGuardValue<TOptional<uint8>> Modifiers(Context->BindingModifiers, TOptional<uint8>(Mask));
        DispatchSpecialAction(L, Released, false);
    }
    else
    {
        DispatchSpecialAction(L, Released, false);
    }
}

void FWowKeyBindings::CancelSpecialAction(lua_State* L, const FSpecialBinding& Binding)
{
    const auto* Context = L ? WowLuaApi::GetContext(L) : nullptr;
    if (Context && Context->FrameManager && Binding.ClickFrame != INDEX_NONE)
        Context->FrameManager->DispatchBindingClick(Binding.ClickFrame, Binding.Button, Binding.SourceKey, false, true);
}

void FWowKeyBindings::RegisterApi(lua_State* L)
{
    WowModifiedClicks::RegisterApi(L);
    RegisterOverrideStorage(L);
    Register(L,"GetNumBindings",[](lua_State* S)->int { lua_pushinteger(S,Defaults().Num()); return 1; });
    Register(L,"GetBinding",[](lua_State* S)->int { const int32 I=luaL_checkinteger(S,1)-1; if(!Defaults().IsValidIndex(I)) { lua_pushnil(S); return 1; } const auto& D=Defaults()[I]; lua_pushstring(S,D.Action); const auto Bound=Keys(S,UTF8_TO_TCHAR(D.Action)); for(int32 N=0;N<2;++N) { if(Bound.IsValidIndex(N)) lua_pushstring(S,TCHAR_TO_UTF8(*Bound[N])); else lua_pushnil(S); } return 3; });
    Register(L,"GetBindingKey",[](lua_State* S)->int { const auto Bound=Keys(S,UTF8_TO_TCHAR(luaL_checkstring(S,1))); for(const auto& Key:Bound) lua_pushstring(S,TCHAR_TO_UTF8(*Key)); return Bound.Num(); });
    Register(L, "GetBindingAction", [](lua_State* S) -> int
    {
        const FString Value = Action(S, UTF8_TO_TCHAR(luaL_checkstring(S, 1)), false, BindingBool(S, 2));
        lua_pushstring(S, TCHAR_TO_UTF8(*Value));
        return 1;
    });
    Register(L, "GetBindingByKey", [](lua_State* S) -> int
    {
        const FString Value = Action(S, UTF8_TO_TCHAR(luaL_checkstring(S, 1)), true, true);
        if (Value.IsEmpty()) return 0;
        lua_pushstring(S, TCHAR_TO_UTF8(*Value));
        return 1;
    });
    lua_getglobal(L, "GetBindingByKey"); lua_setglobal(L, "GetBindingFromClick");
    Register(L, "SetOverrideBinding", [](lua_State* S) -> int { return SetOverrideBinding(S); });
    Register(L, "SetOverrideBindingClick", [](lua_State* S) -> int { return SetOverrideBinding(S, TEXT("CLICK "), true); });
    Register(L, "SetOverrideBindingItem", [](lua_State* S) -> int { return SetOverrideBinding(S, TEXT("ITEM ")); });
    Register(L, "SetOverrideBindingMacro", [](lua_State* S) -> int { return SetOverrideBinding(S, TEXT("MACRO ")); });
    Register(L, "SetOverrideBindingSpell", [](lua_State* S) -> int { return SetOverrideBinding(S, TEXT("SPELL ")); });
    Register(L, "ClearOverrideBindings", ClearOverrideBindings);
    Register(L, "RunBinding", [](lua_State* S)->int {
        const FString Command = UTF8_TO_TCHAR(luaL_checkstring(S, 1));
        const bool bDown = !lua_isstring(S, 2) || FCStringAnsi::Stricmp(lua_tostring(S, 2), "up") != 0;
        if (const auto* Context = WowLuaApi::GetContext(S); !Command.IsEmpty() && Context && Context->RunBindingCommand)
            Context->RunBindingCommand(Command, bDown);
        return 0;
    });
    Register(L,"SetBinding",[](lua_State* S)->int {
        const FString Key=FString(UTF8_TO_TCHAR(luaL_checkstring(S,1))).ToUpper(),Command=UTF8_TO_TCHAR(luaL_optstring(S,2,""));
        const bool Valid = Command.IsEmpty() || FindBindingCommand(Command);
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
FString FWowKeyBindings::Action(lua_State*, const FString&, bool, bool, FString*) { return {}; }
bool FWowKeyBindings::IsSpecialAction(const FString&) { return false; }
FWowKeyBindings::FSpecialBinding FWowKeyBindings::ResolveSpecialAction(lua_State*, const FString&, const FString&) { return {}; }
bool FWowKeyBindings::DismissPopups(lua_State*) { return false; }
void FWowKeyBindings::DispatchSpecialAction(lua_State*, const FSpecialBinding&, bool) {}
void FWowKeyBindings::ReleaseSpecialAction(lua_State*, const FSpecialBinding&) {}
void FWowKeyBindings::CancelSpecialAction(lua_State*, const FSpecialBinding&) {}
void FWowKeyBindings::RegisterApi(lua_State*) {}
#endif
const TCHAR* FWowKeyBindings::PanelScript(const FString& Action)
{
#if __has_include("lua.h")
    if (Action.StartsWith(TEXT("TOGGLE")))
        if (const auto* Binding = FindBindingCommand(Action)) return Binding->PanelScript;
#endif
    return nullptr;
}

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
