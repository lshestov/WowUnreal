#include "LuaApiRegistry.h"
#include "WowConnectionManager.h"
#include "WowVisibleEquipment.h"
#include "WowEventSystem.h"
#include "WowFrameManager.h"
#include "WowAudioManager.h"
#include "WowRenderSettings.h"
#include "WowSavedVariables.h"
#include "WowAddonLoader.h"
#include "Formats/Dbc/DbcStore.h"
#include "GameFramework/GameUserSettings.h"
#include "Kismet/GameplayStatics.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "UnrealClient.h"
#include "HAL/IConsoleManager.h"

#if __has_include("lua.h")
extern "C" {
#include "lua.h"
#include "lauxlib.h"
}
namespace
{
void Register(lua_State* L,const char* Name,lua_CFunction Function) { lua_pushcfunction(L,Function); lua_setglobal(L,Name); }
int ShowingSlot(lua_State* L, uint8 Slot)
{
    const auto* Context = WowLuaApi::GetContext(L);
    const auto* Player = Context && Context->EntityManager ? Context->EntityManager->GetLocalPlayer() : nullptr;
    if (Player && WowVisibleEquipment::IsSlotShown(*Player,Slot)) lua_pushinteger(L,1);
    else lua_pushnil(L);
    return 1;
}
UWorld* World(lua_State* L)
{
    auto* C=WowLuaApi::GetContext(L); if(!C || !C->ConnectionManager || !C->ResolveActor) return nullptr;
    const auto* Actor=C->ResolveActor(C->ConnectionManager->PacketHandler.EntityManager.LocalPlayerGuid); return Actor?Actor->GetWorld():nullptr;
}
AWowAudioManager* ResolveAudioManager(lua_State* L) { auto* W=World(L); return W?Cast<AWowAudioManager>(UGameplayStatics::GetActorOfClass(W,AWowAudioManager::StaticClass())):nullptr; }
bool Preference(lua_State* L,const FString& Name,FString& Value);
struct FNumericOption { const TCHAR* Name; const TCHAR* Default; float Minimum,Maximum; };
constexpr FNumericOption UiScale{TEXT("uiscale"), TEXT("1"), .64f, 1.f};
constexpr FNumericOption UseUiScale{TEXT("useuiscale"), TEXT("0"), 0.f, 1.f};
// Display defaults use the window and size shipped in DefaultGameUserSettings.ini.
// The stock resolution panel resets its own two UI scale controls separately.
struct FDisplayDefault { const TCHAR* Name; const TCHAR* Value; };
constexpr FDisplayDefault DisplayDefaults[] = {
    {TEXT("gxmaximize"), TEXT("0")}, {TEXT("gxwindow"), TEXT("1")},
    {TEXT("gxresolution"), TEXT("1280x720")}, {TEXT("gxvsync"), TEXT("1")},
    {TEXT("gxtriplebuffer"), TEXT("0")}, {TEXT("gxcursor"), TEXT("1")},
    {TEXT("gxfixlag"), TEXT("0")}, {TEXT("windowresizelock"), TEXT("0")},
    {TEXT("desktopgamma"), TEXT("0")}, {TEXT("gamma"), TEXT("1")}
};
const FNumericOption EffectOptions[]={
    {TEXT("farclip"),TEXT("350"),WowRenderPolicy::ViewDistanceSliderMin,WowRenderPolicy::ViewDistanceSliderMax}, {TEXT("terrainmip"),TEXT("0"),0,1},
    {TEXT("particledensity"),TEXT("1"),.1f,1}, {TEXT("environmentdetail"),TEXT("1"),.5f,1.5f},
    {TEXT("groundeffectdensity"),TEXT("16"),16,64}, {TEXT("groundeffectdist"),TEXT("70"),70,140},
    {TEXT("basemip"),TEXT("0"),0,1}, {TEXT("extshadowquality"),TEXT("3"),0,4},
    {TEXT("texturefilteringmode"),TEXT("1"),0,5}, {TEXT("weatherdensity"),TEXT("2"),0,3},
    // The character renderer currently builds the 512x512 (2^9) Wrath atlas.
    {TEXT("componenttexturelevel"),TEXT("9"),8,9}, {TEXT("specular"),TEXT("0"),0,1},
    {TEXT("ffxglow"),TEXT("1"),0,1}, {TEXT("ffxdeath"),TEXT("1"),0,1},
    {TEXT("projectedtextures"),TEXT("0"),0,1}
};
bool IsInterfaceScaleOption(const FString& Name)
{
    return Name == UiScale.Name || Name == UseUiScale.Name;
}
const FNumericOption* NumericOption(const FString& Name)
{
    if (Name == UiScale.Name) return &UiScale;
    if (Name == UseUiScale.Name) return &UseUiScale;
    for(const auto& Option:EffectOptions) if(Name==Option.Name) return &Option;
    return nullptr;
}
FString SettingValue(const FString& Name,const FString& Value)
{
    if (Name == UseUiScale.Name)
        return Value.ToBool() || FCString::Atoi(*Value) != 0 ? TEXT("1") : TEXT("0");
    if(const auto* Option=NumericOption(Name))
    {
        if(!Value.IsNumeric()) return Option->Default;
        const float Number=FCString::Atof(*Value);
        return FMath::IsFinite(Number)?FString::Printf(TEXT("%.6g"),double(FMath::Clamp(Number,Option->Minimum,Option->Maximum))):Option->Default;
    }
    return Value;
}
void ApplyInterfaceScaleSettings(lua_State* L)
{
    const auto* Context = WowLuaApi::GetContext(L);
    if (!Context || !Context->FrameManager) return;

    FString Enabled = UseUiScale.Default;
    Preference(L, UseUiScale.Name, Enabled);
    TOptional<float> Override;
    if (SettingValue(UseUiScale.Name, Enabled) == TEXT("1"))
    {
        FString Value = UiScale.Default;
        Preference(L, UiScale.Name, Value);
        Override = FCString::Atof(*SettingValue(UiScale.Name, Value));
    }
    Context->FrameManager->SetInterfaceScaleOverride(Override);
}
void SetGlow(const FString& Value)
{
    if(auto* Bloom=IConsoleManager::Get().FindConsoleVariable(TEXT("r.BloomQuality")))
        Bloom->Set(Value.ToBool() || FCString::Atof(*Value)!=0?5:0,ECVF_SetByScalability);
}
int CvarLimit(lua_State* L,bool Maximum)
{
    const FString Name=FString(UTF8_TO_TCHAR(luaL_checkstring(L,1))).ToLower();
    float Low=0,High=1;
    if(Name==TEXT("farclip")) { Low=WowRenderPolicy::ViewDistanceSliderMin; High=WowRenderPolicy::ViewDistanceSliderMax; }
    else if(Name==TEXT("extshadowquality")) High=4;
    else if(Name==TEXT("maxfps")) High=360;
    else if(Name==TEXT("gamma")) { Low=.5f; High=1.5f; }
    else if(Name==UiScale.Name) { Low=UiScale.Minimum; High=UiScale.Maximum; }
    else if(Name!=TEXT("terrainmip") && Name!=TEXT("ffxglow"))
    {
        // Unbounded/unknown CVars must leave the original FrameXML range intact.
        // A generic 0..1 range truncates every effects and interface slider.
        lua_pushnil(L); return 1;
    }
    lua_pushnumber(L,Maximum?High:Low); return 1;
}
bool NativeValue(lua_State* L,const FString& Name,FString& Value)
{
    auto* W=World(L); if(!W) return false;
    if(auto* Render=W->GetSubsystem<UWowRenderSettings>())
    {
        if(Name==TEXT("farclip")) {Value=FString::SanitizeFloat(Render->GetRequestedViewDistance()); return true;}
        if(Name==TEXT("particledensity")) {Value=FString::SanitizeFloat(Render->GetParticleDensity()); return true;}
        if(Name==TEXT("environmentdetail")) {Value=FString::SanitizeFloat(Render->GetEnvironmentDetail()); return true;}
    }
    const auto* Settings=UGameUserSettings::GetGameUserSettings();
    if(Name.StartsWith(TEXT("sound_"))) if(auto* Manager=ResolveAudioManager(L); Manager && Manager->GetUiOption(Name,Value)) return true;
    if(Name==TEXT("gamma")) Value=FString::SanitizeFloat(GEngine?GEngine->DisplayGamma/2.2f:1.f);
    else if(Name==TEXT("extshadowquality") && Settings) Value=FString::FromInt(FMath::Clamp(Settings->GetShadowQuality(),0,4));
    else if(Name==TEXT("ffxglow"))
    {
        const auto* Bloom=IConsoleManager::Get().FindConsoleVariable(TEXT("r.BloomQuality"));
        if(!Bloom) return false;
        Value=Bloom->GetInt()>0?TEXT("1"):TEXT("0");
    }
    else if(Name==TEXT("terrainmip") && Settings) Value=FString::FromInt(FMath::Clamp(3-Settings->GetTextureQuality(),0,2));
    else if(Name==TEXT("gxwindow") && Settings) Value=(GEngine && GEngine->GameViewport && GEngine->GameViewport->Viewport?GEngine->GameViewport->Viewport->GetWindowMode():Settings->GetFullscreenMode())!=EWindowMode::Fullscreen?TEXT("1"):TEXT("0");
    else if(Name==TEXT("gxmaximize") && Settings) Value=(GEngine && GEngine->GameViewport && GEngine->GameViewport->Viewport?GEngine->GameViewport->Viewport->GetWindowMode():Settings->GetFullscreenMode())==EWindowMode::WindowedFullscreen?TEXT("1"):TEXT("0");
    else if(Name==TEXT("gxvsync") && Settings) Value=Settings->IsVSyncEnabled()?TEXT("1"):TEXT("0");
    else if(Name==TEXT("maxfps") && Settings) Value=FString::SanitizeFloat(Settings->GetFrameRateLimit());
    else if(Name==TEXT("gxresolution") && GEngine && GEngine->GameViewport) { FVector2D Size; GEngine->GameViewport->GetViewportSize(Size); Value=FString::Printf(TEXT("%dx%d"),int32(Size.X),int32(Size.Y)); }
    else return false;
    return true;
}
void ApplyNative(lua_State* L,const FString& Name,const FString& Value,UWorld* SettingsWorld=nullptr)
{
    if (Name == TEXT("farclip"))
    {
        auto* W = SettingsWorld ? SettingsWorld : World(L);
        if (auto* Render = W ? W->GetSubsystem<UWowRenderSettings>() : nullptr)
            Render->SetViewDistance(FCString::Atof(*Value));
        return;
    }
    if (Name == TEXT("equipmentmanager"))
    {
        WowLuaApi::ApplyEquipmentSetOption(L, Value.ToBool() || FCString::Atof(*Value) != 0);
        return;
    }
    if(Name==TEXT("buffdurations"))
    {
        lua_pushstring(L,TCHAR_TO_UTF8(*Value));
        lua_setglobal(L,"SHOW_BUFF_DURATIONS");
        return;
    }
    auto* W=World(L); if(!W) return;
    if(auto* Render=W->GetSubsystem<UWowRenderSettings>())
    {
        if(Name==TEXT("particledensity")) {Render->SetParticleDensity(FCString::Atof(*Value)); return;}
        if(Name==TEXT("environmentdetail")) {Render->SetEnvironmentDetail(FCString::Atof(*Value)); return;}
    }
    if(Name.StartsWith(TEXT("sound_"))) if(auto* Manager=ResolveAudioManager(L); Manager && Manager->SetUiOption(Name,Value)) return;
    auto* Settings=UGameUserSettings::GetGameUserSettings(); if(!Settings) return;
    const bool Enabled=Value.ToBool() || FCString::Atof(*Value)!=0;
    bool Resolution=false;
    if(Name==TEXT("gamma")) { if(GEngine) GEngine->DisplayGamma=2.2f*FMath::Clamp(FCString::Atof(*Value),.5f,1.5f); return; }
    if(Name==TEXT("ffxglow"))
    {
        SetGlow(Value);
        return;
    }
    if(Name==TEXT("terrainmip")) Settings->SetTextureQuality(FMath::Clamp(3-FCString::Atoi(*Value),0,3));
    else if(Name==TEXT("extshadowquality")) Settings->SetShadowQuality(FMath::Clamp(FCString::Atoi(*Value),0,4));
    else if(Name==TEXT("gxwindow") || Name==TEXT("gxmaximize"))
    {
        // The two independent Wrath flags select a single Unreal window mode.
        const auto Current = GEngine && GEngine->GameViewport && GEngine->GameViewport->Viewport
            ? GEngine->GameViewport->Viewport->GetWindowMode() : Settings->GetFullscreenMode();
        FString Window, Maximize;
        const bool bWindowed = Preference(L, TEXT("gxwindow"), Window)
            ? Window.ToBool() : Current != EWindowMode::Fullscreen;
        const bool bMaximized = Preference(L, TEXT("gxmaximize"), Maximize)
            ? Maximize.ToBool() : Current == EWindowMode::WindowedFullscreen;
        Settings->SetFullscreenMode(!bWindowed ? EWindowMode::Fullscreen :
            bMaximized ? EWindowMode::WindowedFullscreen : EWindowMode::Windowed);
        Resolution=true;
    }
    else if(Name==TEXT("gxresolution"))
    {
        FString X,Y; if(!Value.Split(TEXT("x"),&X,&Y)) return; const FIntPoint Size(FCString::Atoi(*X),FCString::Atoi(*Y));
        if(Size.X<640 || Size.X>7680 || Size.Y<360 || Size.Y>4320) return;
        Settings->SetScreenResolution(Size); Resolution=true;
    }
    else if(Name==TEXT("gxvsync")) Settings->SetVSyncEnabled(Enabled);
    else if(Name==TEXT("maxfps")) Settings->SetFrameRateLimit(FMath::Clamp(FCString::Atof(*Value),0.f,360.f));
    else return;
    if(Resolution) Settings->ApplyResolutionSettings(false); else Settings->ApplyNonResolutionSettings();
    // Scalability also writes bloom. Reapply the independent stock checkbox
    // at the same priority, avoiding ignored-CVar warnings on quality changes.
    FString Glow; if(Preference(L,TEXT("ffxglow"),Glow)) SetGlow(Glow);
    Settings->SaveSettings();
}
bool Preference(lua_State* L,const FString& Name,FString& Value)
{
    lua_getglobal(L,"IdleWowUIState"); bool Found=false;
    if(lua_istable(L,-1)) { lua_getfield(L,-1,TCHAR_TO_UTF8(*(TEXT("cvar_")+Name))); if(lua_isstring(L,-1)) { Value=UTF8_TO_TCHAR(lua_tostring(L,-1)); Found=true; } lua_pop(L,1); } lua_pop(L,1); return Found;
}
int GetCvar(lua_State* L)
{
    const FString Name=FString(UTF8_TO_TCHAR(luaL_checkstring(L,1))).ToLower(); FString Value;
    if(NativeValue(L,Name,Value) || Preference(L,Name,Value)) { Value=SettingValue(Name,Value); if(Name==TEXT("lasttalkedtogm") && Value==TEXT("0")) Value.Reset(); lua_pushstring(L,TCHAR_TO_UTF8(*Value)); return 1; }
    if(Name==TEXT("showtutorials")) { lua_pushstring(L,"1"); return 1; }
    if(const auto* Option=NumericOption(Name)) { lua_pushstring(L,TCHAR_TO_UTF8(Option->Default)); return 1; }
    lua_pushvalue(L,lua_upvalueindex(1)); lua_pushvalue(L,1); lua_call(L,1,1); return 1;
}
int SetCvar(lua_State* L)
{
    const FString Name=FString(UTF8_TO_TCHAR(luaL_checkstring(L,1))).ToLower();
    const FString Value=SettingValue(Name,lua_isboolean(L,2)?lua_toboolean(L,2)?TEXT("1"):TEXT("0"):UTF8_TO_TCHAR(luaL_checkstring(L,2)));
    lua_getglobal(L,"GetCVar"); lua_pushvalue(L,1); lua_call(L,1,1); const FString Old=UTF8_TO_TCHAR(lua_tostring(L,-1)); lua_pop(L,1);
    const bool Changed=Old!=Value && !(Old.IsNumeric() && Value.IsNumeric() && FMath::IsNearlyEqual(FCString::Atod(*Old),FCString::Atod(*Value),1.e-6));
    lua_getglobal(L,"IdleWowUIState"); if(!lua_istable(L,-1)) { lua_pop(L,1); lua_newtable(L); lua_pushvalue(L,-1); lua_setglobal(L,"IdleWowUIState"); }
    lua_pushstring(L,TCHAR_TO_UTF8(*Value)); lua_setfield(L,-2,TCHAR_TO_UTF8(*(TEXT("cvar_")+Name))); lua_pop(L,1);
    lua_pushvalue(L,lua_upvalueindex(1)); lua_pushvalue(L,1); lua_pushvalue(L,2); lua_call(L,2,0);
    const bool bInterfaceScale = IsInterfaceScaleOption(Name);
    if (bInterfaceScale) ApplyInterfaceScaleSettings(L);
    if(Changed)
    {
        if (!bInterfaceScale) ApplyNative(L,Name,Value);
        const FString Event=lua_isstring(L,3)?UTF8_TO_TCHAR(lua_tostring(L,3)):Name.ToUpper();
        if(auto* C=WowLuaApi::GetContext(L); C && C->EventSystem) C->EventSystem->FireEvent(TEXT("CVAR_UPDATE"),{Event,Value});
    }
    return 0;
}
int SetNamedValue(lua_State* L,const char* Name)
{
    lua_getglobal(L,"SetCVar"); lua_pushstring(L,Name); lua_pushvalue(L,1); lua_call(L,2,0); return 0;
}
TArray<FIntPoint> Resolutions()
{
    TArray<FIntPoint> Values; UKismetSystemLibrary::GetSupportedFullscreenResolutions(Values);
    for(const FIntPoint Size:{FIntPoint(1280,720),FIntPoint(1600,900),FIntPoint(1920,1080)}) Values.AddUnique(Size);
    if(GEngine && GEngine->GameViewport) { FVector2D Current=FVector2D::ZeroVector; GEngine->GameViewport->GetViewportSize(Current); if(Current.X>=640 && Current.Y>=360) Values.AddUnique(FIntPoint(Current.X,Current.Y)); }
    Values.RemoveAll([](const auto& S){return S.X<640 || S.Y<360;}); Values.Sort([](const auto& A,const auto& B){return A.X==B.X?A.Y<B.Y:A.X<B.X;}); return Values;
}
}
void WowLuaApi::ApplySavedUiSettings(lua_State* L, UWorld* SettingsWorld)
{
    // The world subsystem can outlive a character's FrameXML VM and preferences.
    FString FarClip = NumericOption(TEXT("farclip"))->Default;
    Preference(L, TEXT("farclip"), FarClip);
    ApplyNative(L, TEXT("farclip"), SettingValue(TEXT("farclip"), FarClip), SettingsWorld);
    lua_getglobal(L,"IdleWowUIState");
    if (lua_istable(L, -1))
    {
        lua_pushnil(L);
        while (lua_next(L, -2))
        {
            if (lua_type(L, -2) == LUA_TSTRING && lua_isstring(L, -1))
            {
                const FString Key = UTF8_TO_TCHAR(lua_tostring(L, -2));
                if (Key.StartsWith(TEXT("cvar_")))
                {
                    const FString Name = Key.Mid(5);
                    if (Name != TEXT("farclip") && !IsInterfaceScaleOption(Name)
                        && Name != TEXT("gxwindow") && Name != TEXT("gxmaximize"))
                        ApplyNative(L, Name, SettingValue(Name, UTF8_TO_TCHAR(lua_tostring(L, -1))));
                }
            }
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);
    FString Mode;
    if (Preference(L, TEXT("gxwindow"), Mode) || Preference(L, TEXT("gxmaximize"), Mode))
        ApplyNative(L, TEXT("gxwindow"), Mode);
    ApplyInterfaceScaleSettings(L);
}
void WowLuaApi::RegisterSettingsApi(lua_State* L)
{
    Register(L,"SetupFullscreenScale",[](lua_State* S)->int {
        auto* C=GetContext(S); luaL_checktype(S,1,LUA_TTABLE); lua_getfield(S,1,"__handle"); const int64 H=lua_tointeger(S,-1); lua_pop(S,1);
        if(C && C->FrameManager) {const auto R=C->FrameManager->GetLayoutRect(C->FrameManager->FindFrame(TEXT("UIParent"))); C->FrameManager->SetFrameScale(H,R.W>0?FMath::Min(float(R.Z/R.W*.75),1.f):1.f);} return 0;
    });
    // World playback currently has no cinematic camera mode. Stock modal
    // dialogs still query this gate before displaying their confirmation.
    Register(L,"InCinematic",[](lua_State* S)->int { lua_pushnil(S); return 1; });
    Register(L,"ShowingHelm",[](lua_State* S)->int { return ShowingSlot(S,PlayerField::EQUIPMENT_SLOT_HEAD); });
    Register(L,"ShowingCloak",[](lua_State* S)->int { return ShowingSlot(S,PlayerField::EQUIPMENT_SLOT_BACK); });
    Register(L,"ShowHelm",[](lua_State* S)->int { auto* C=GetContext(S); if(C && C->ConnectionManager) C->ConnectionManager->SendRawPacket(0x2B9,{uint8(lua_toboolean(S,1)!=0)}); return 0; });
    Register(L,"ShowCloak",[](lua_State* S)->int { auto* C=GetContext(S); if(C && C->ConnectionManager) C->ConnectionManager->SendRawPacket(0x2BA,{uint8(lua_toboolean(S,1)!=0)}); return 0; });
    lua_getglobal(L,"GetCVar"); lua_pushcclosure(L,GetCvar,1); lua_setglobal(L,"GetCVar");
    lua_getglobal(L,"SetCVar"); lua_pushcclosure(L,SetCvar,1); lua_setglobal(L,"SetCVar");
    lua_getglobal(L,"GetCVarDefault"); lua_pushcclosure(L,[](lua_State* S)->int {
        const FString Name=FString(UTF8_TO_TCHAR(luaL_checkstring(S,1))).ToLower();
        if(Name==TEXT("showtutorials")) { lua_pushstring(S,"1"); return 1; }
        for (const auto& Option : DisplayDefaults)
            if (Name == Option.Name) { lua_pushstring(S,TCHAR_TO_UTF8(Option.Value)); return 1; }
        if(const auto* Option=NumericOption(Name)) { lua_pushstring(S,TCHAR_TO_UTF8(Option->Default)); return 1; }
        lua_pushvalue(S,lua_upvalueindex(1)); lua_pushvalue(S,1); lua_call(S,1,1); return 1;
    },1); lua_setglobal(L,"GetCVarDefault");
    Register(L,"GetCVarMin",[](lua_State* S)->int { return CvarLimit(S,false); });
    Register(L,"GetCVarMax",[](lua_State* S)->int { return CvarLimit(S,true); });
    Register(L,"RestoreVideoResolutionDefaults",[](lua_State* S)->int {
        for (const auto& Option : DisplayDefaults)
        {
            lua_getglobal(S, "SetCVar");
            lua_pushstring(S, TCHAR_TO_UTF8(Option.Name));
            lua_pushstring(S, TCHAR_TO_UTF8(Option.Value));
            lua_call(S, 2, 0);
        }
        return 0;
    });
    Register(L,"RestoreVideoEffectsDefaults",[](lua_State* S)->int {
        for(const auto& Option:EffectOptions)
        {
            lua_getglobal(S,"SetCVar"); lua_pushstring(S,TCHAR_TO_UTF8(Option.Name)); lua_pushstring(S,TCHAR_TO_UTF8(Option.Default)); lua_call(S,2,0);
        }
        return 0;
    });
    Register(L,"GetCVarBool",[](lua_State* S)->int { lua_getglobal(S,"GetCVar"); lua_pushvalue(S,1); lua_call(S,1,1); const FString Value=UTF8_TO_TCHAR(lua_tostring(S,-1)); lua_pushboolean(S,Value.ToBool() || FCString::Atof(*Value)!=0); return 1; });
    // FrameXML uses a signed brightness offset (-0.5..0.5), while the CVar
    // and engine bridge store a multiplier with neutral value 1.
    Register(L,"GetGamma",[](lua_State* S)->int { lua_getglobal(S,"GetCVar"); lua_pushstring(S,"gamma"); lua_call(S,1,1); const float Gain=lua_tonumber(S,-1); lua_pop(S,1); lua_pushnumber(S,Gain-1.f); return 1; });
    Register(L,"SetGamma",[](lua_State* S)->int { const float Gain=1.f+FMath::Clamp(float(luaL_checknumber(S,1)),-.5f,.5f); lua_pushnumber(S,Gain); lua_replace(S,1); return SetNamedValue(S,"gamma"); });
    Register(L,"GetTerrainMip",[](lua_State* S)->int { FString Value; lua_pushnumber(S,NativeValue(S,TEXT("terrainmip"),Value)?FCString::Atoi(*Value):0); return 1; });
    Register(L,"SetTerrainMip",[](lua_State* S)->int { return SetNamedValue(S,"terrainMip"); });
    Register(L,"GetScreenResolutions",[](lua_State* S)->int { const auto Values=Resolutions(); for(const auto& Size:Values) lua_pushstring(S,TCHAR_TO_UTF8(*FString::Printf(TEXT("%dx%d"),Size.X,Size.Y))); return Values.Num(); });
    Register(L,"GetCurrentResolution",[](lua_State* S)->int { const auto Values=Resolutions(); FVector2D Current=FVector2D::ZeroVector; if(GEngine && GEngine->GameViewport) GEngine->GameViewport->GetViewportSize(Current); const int32 Index=Values.Find(FIntPoint(Current.X,Current.Y)); lua_pushinteger(S,FMath::Max(Index+1,1)); return 1; });
    Register(L,"SetScreenResolution",[](lua_State* S)->int { const auto Values=Resolutions(); const int32 Index=luaL_checkinteger(S,1)-1; if(Values.IsValidIndex(Index)) { lua_pushstring(S,TCHAR_TO_UTF8(*FString::Printf(TEXT("%dx%d"),Values[Index].X,Values[Index].Y))); lua_replace(S,1); SetNamedValue(S,"gxResolution"); } return 0; });
    Register(L,"RegisterForSave",[](lua_State* S)->int { for(int32 I=1;I<=lua_gettop(S);++I) { const FString Name=UTF8_TO_TCHAR(luaL_checkstring(S,I)); if(Name.IsEmpty() || Name.Contains(TEXT("/")) || Name.Contains(TEXT("\\"))) continue; FWowTocData Toc; Toc.SavedVariables.Add(Name); FWowSavedVariables::RegisterAddon(TEXT("FrameXML_")+Name,Toc); FWowSavedVariables::LoadForAddon(S,TEXT("FrameXML_")+Name,Toc); } return 0; });
    Register(L,"PlaySound",[](lua_State* S)->int {
        uint32 Id=0; if(lua_isnumber(S,1)) Id=lua_tointeger(S,1);
        else { const FString Name=UTF8_TO_TCHAR(luaL_checkstring(S,1)); for(const auto& Sound:FDbcStore::Get().SoundEntries().GetAll()) if(Sound.Name.Equals(Name,ESearchCase::IgnoreCase)) { Id=Sound.ID; break; } }
        if(Id) if(auto* Manager=ResolveAudioManager(S)) Manager->PlaySoundEffect(Id); lua_pushboolean(S,Id!=0); return 1;
    });
}
#else
void WowLuaApi::RegisterSettingsApi(lua_State*) {}
void WowLuaApi::ApplySavedUiSettings(lua_State*, UWorld*) {}
#endif
