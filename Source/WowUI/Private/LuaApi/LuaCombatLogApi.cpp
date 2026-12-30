#include "WowCombatLogUi.h"
#include "WowCombatTextUi.h"
#include "LuaApiRegistry.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"
#include "Formats/Dbc/DbcStore.h"

struct FWowCombatLogView
{
    struct FSelector { bool HasMask=false; uint32 Mask=0; FString Guid; };
    struct FFilter { bool HasEvents=false; TSet<FString> Events; FSelector Source,Destination; uint32 Spell=0; FString SpellName; };
    TArray<FFilter> Filters;
    TArray<uint64> Selected;
    uint64 Cursor=0,End=0,First=0,Target=0;
    uint32 Group=0;
    bool Dirty=true;
    TOptional<FWowCombatEntry> Active;
    struct FPendingCastError
    {
        FWowCombatEntry Entry;
        double ExpiresAt = 0;
    };
    TArray<FPendingCastError> PendingCastErrors;
};
#if __has_include("lua.h")
extern "C" {
#include "lua.h"
#include "lauxlib.h"
}
namespace
{
void Register(lua_State* L,const char* Name,lua_CFunction Fn) { lua_pushcfunction(L,Fn); lua_setglobal(L,Name); }
bool Boolean(lua_State* L,int I) {return lua_toboolean(L,I) && (!lua_isnumber(L,I) || lua_tonumber(L,I)!=0);}
FWowCombatHistory* History(lua_State* L) { auto* C=WowLuaApi::GetContext(L); return C && C->ConnectionManager?&C->ConnectionManager->PacketHandler.CombatHistory:nullptr; }
bool IsLocalCastSource(const FWowLuaContext& Context, uint64 Source)
{
    if (!Source) return false;
    if (Context.EntityManager && Context.EntityManager->LocalPlayerGuid == Source) return true;
    if (!Context.ConnectionManager) return false;
    const auto& Handler = Context.ConnectionManager->PacketHandler;
    return Source == Handler.PetActionBar.PetGuid && Handler.HasControlledVehicleActionBar();
}

void DispatchUnitCombat(lua_State* L, const FWowLuaContext& Context, const FWowCombatEntry& Entry)
{
    if (!Entry.UnitCombat || !Entry.Destination || !Context.EntityManager) return;
    const char* Unit = nullptr;
    if (Entry.Destination == Context.EntityManager->LocalPlayerGuid) Unit = "player";
    else
    {
        lua_pushliteral(L, "pet");
        const auto* Pet = WowLuaApi::ResolveUnitToken(L, lua_gettop(L));
        lua_pop(L, 1);
        if (Pet && Pet->Guid == Entry.Destination) Unit = "pet";
    }
    if (!Unit) return;

    static const char* Actions[] = {"MISS", "WOUND", "DODGE", "PARRY", "INTERRUPT",
        "BLOCK", "EVADE", "IMMUNE", "DEFLECT", "HEAL"};
    const FWowUnitCombat& Feedback = *Entry.UnitCombat;
    const char* Modifier = "";
    if (Feedback.Amount <= 0)
    {
        if (Feedback.HitInfo & 0x20) Modifier = "ABSORB";
        else if (Feedback.HitInfo & 0x2000) Modifier = "BLOCK";
        else if (Feedback.HitInfo & 0x80) Modifier = "RESIST";
    }
    else
    {
        if (Feedback.HitInfo & 0x200) Modifier = "CRITICAL";
        else if (Feedback.HitInfo & 0x10000) Modifier = "GLANCING";
        else if (Feedback.HitInfo & 0x20000) Modifier = "CRUSHING";
    }

    Context.EventSystem->FireEventTyped(TEXT("UNIT_COMBAT"), [&](lua_State* S)
    {
        lua_pushstring(S, Unit);
        lua_pushstring(S, Actions[uint8(Feedback.Action)]);
        lua_pushstring(S, Modifier);
        lua_pushinteger(S, Feedback.Amount);
        lua_pushinteger(S, Feedback.SchoolMask);
        return 5;
    });
}

FWowCombatLogView* View(lua_State* L)
{
    auto* C=WowLuaApi::GetContext(L); if(!C) return nullptr;
    if(!C->CombatLog) C->CombatLog=MakeShared<FWowCombatLogView>(); return C->CombatLog.Get();
}
FString GuidString(uint64 Guid) { return FString::Printf(TEXT("0x%016llX"),Guid); }
bool ObjectIsA(uint32 Flags,uint32 Mask)
{
    if(!Mask) return false;
    if(Flags&0x80000000u) return (Mask&0x80000000u)!=0;
    if(Mask==0x80000000u) return false;
    for(uint32 Category:{0xfu,0xf0u,0x300u,0xfc00u}) if(!(Flags&Mask&Category)) return false;
    const uint32 Special=Mask&0x7fff0000u;
    return !Special || Special==0x7fff0000u || (Flags&Special)!=0;
}
bool Selector(const FWowCombatLogView::FSelector& S,uint64 Guid,uint32 Flags)
{
    return S.HasMask?ObjectIsA(Flags,S.Mask):S.Guid.IsEmpty() || S.Guid.Equals(GuidString(Guid),ESearchCase::IgnoreCase);
}
bool Matches(lua_State* L,const FWowCombatEntry& E)
{
    auto* V=View(L); if(!V || V->Filters.IsEmpty()) return true;
    auto* C=WowLuaApi::GetContext(L);
    for(const auto& F:V->Filters)
    {
        const auto* Spell=FDbcStore::Get().Spells().GetById(E.Spell);
        if((!F.HasEvents || F.Events.Contains(E.Event)) && (!F.Spell || F.Spell==E.Spell) && (F.SpellName.IsEmpty() || (Spell && Spell->SpellName.Equals(F.SpellName,ESearchCase::IgnoreCase))) && Selector(F.Source,E.Source,E.FlagsCaptured?E.SourceFlags:WowLuaApi::CombatLogFlags(C,E.Source)) && Selector(F.Destination,E.Destination,E.FlagsCaptured?E.DestinationFlags:WowLuaApi::CombatLogFlags(C,E.Destination))) return true;
    }
    return false;
}
void Refresh(lua_State* L)
{
    auto* V=View(L); auto* H=History(L); if(!V || !H) return;
    auto* C=WowLuaApi::GetContext(L); const uint64 Target=C->ConnectionManager->GetTargetGuid();
    const auto& Group=C->ConnectionManager->PacketHandler.GroupInfo; uint32 GroupKey=Group.GroupType;
    for(const auto& Member:Group.Members) GroupKey=HashCombine(GroupKey,GetTypeHash(Member.Guid));
    if(!V->Dirty && V->End==H->End() && V->First==H->First() && V->Target==Target && V->Group==GroupKey) return;
    V->Selected.Reset();
    for(uint64 I=H->First();I<H->End();++I) if(const auto* E=H->Find(I); E && Matches(L,*E)) V->Selected.Add(I);
    V->Dirty=false; V->End=H->End(); V->First=H->First(); V->Target=Target; V->Group=GroupKey;
}
void PushName(lua_State* L,uint64 Guid)
{
    auto* C=WowLuaApi::GetContext(L); const FString* Name=nullptr;
    if(C && C->ConnectionManager && Guid)
    {
        auto& H=C->ConnectionManager->PacketHandler;
        Name=H.PlayerNameCache.Find(Guid);
        if(!Name) { const auto* E=H.EntityManager.Find(Guid); Name=H.CreatureNameCache.Find(E?E->Entry:uint32((Guid>>24)&0xffffff)); }
    }
    if(Name && !Name->IsEmpty()) lua_pushstring(L,TCHAR_TO_UTF8(**Name)); else lua_pushnil(L);
}
FString CombatGlobalText(lua_State* L, const TCHAR* Name)
{
    lua_getglobal(L, TCHAR_TO_UTF8(Name));
    const FString Text = lua_isstring(L, -1) ? UTF8_TO_TCHAR(lua_tostring(L, -1)) : TEXT("");
    lua_pop(L, 1);
    return Text;
}
FString CastFailureFallback(lua_State* L)
{
    const FString Text = CombatGlobalText(L, TEXT("SPELL_FAILED_CANT_DO_THAT_RIGHT_NOW"));
    return Text.IsEmpty() ? FString(TEXT("Cannot cast that spell right now.")) : Text;
}
FString LocalizedCombatText(lua_State* L,const FString& Key,uint32 SpellId)
{
    // Build 12340 uses the spell's resource-specific UI error for NO_POWER;
    // there is no usable generic SPELL_FAILED_NO_POWER in GlobalStrings.lua.
    if(Key==TEXT("SPELL_FAILED_NO_POWER")) if(const auto* Spell=FDbcStore::Get().Spells().GetById(SpellId))
    {
        static const TCHAR* Errors[]={TEXT("ERR_OUT_OF_MANA"),TEXT("ERR_OUT_OF_RAGE"),TEXT("ERR_OUT_OF_FOCUS"),
            TEXT("ERR_OUT_OF_ENERGY"),TEXT("ERR_NOT_HAPPY_ENOUGH"),TEXT("ERR_OUT_OF_RUNES"),TEXT("ERR_OUT_OF_RUNIC_POWER")};
        const TCHAR* Error=Spell->PowerType<UE_ARRAY_COUNT(Errors)?Errors[Spell->PowerType]:
            int32(Spell->PowerType)==-2?TEXT("ERR_OUT_OF_HEALTH"):nullptr;
        if(Error) { FString Text = CombatGlobalText(L, Error); if (!Text.IsEmpty()) return Text; }
    }
    FString Text = CombatGlobalText(L, *Key);
    return Text.IsEmpty() ? CastFailureFallback(L) : Text;
}
FString FormatCastError(lua_State* L, const FString& Format, TConstArrayView<FWowCombatValue> Args)
{
    if (!Format.Contains(TEXT("%"))) return Format;
    lua_getglobal(L, "format");
    if (!lua_isfunction(L, -1)) { lua_pop(L, 1); return {}; }
    lua_pushstring(L, TCHAR_TO_UTF8(*Format));
    for (const auto& Arg : Args)
    {
        if (Arg.Kind == FWowCombatValue::EKind::Number) lua_pushnumber(L, Arg.Number);
        else lua_pushstring(L, TCHAR_TO_UTF8(*Arg.String));
    }
    const int32 Status = lua_pcall(L, int32(Args.Num()) + 1, 1, 0);
    const FString Value = !Status && lua_isstring(L, -1) ? UTF8_TO_TCHAR(lua_tostring(L, -1)) : TEXT("");
    lua_pop(L, 1);
    return Value;
}

const FString* CastSubclassName(const FItemUiDbc& Items, uint32 Class, uint32 Mask)
{
    if (const auto* Name = Items.SubclassMaskName(Class, Mask)) return Name;
    for (uint32 Index = 0; Index < 32; ++Index)
        if ((Mask & (1u << Index)) && Items.SubclassName(Class, Index)) return Items.SubclassName(Class, Index);
    return nullptr;
}

struct FCastErrorText
{
    FString Text;
    uint32 MissingItem = 0;
    bool bSilent = false;
};

FCastErrorText ResolveCastError(lua_State* L, const FWowCombatEntry& Entry, bool bWaitForItems)
{
    if (Entry.Values.IsEmpty()) return {};
    if (Entry.Values[0].Kind == FWowCombatValue::EKind::String) return {Entry.Values[0].String};
    const auto& Key = Entry.Values[0].String;
    const auto& Args = Entry.CastFailureArgs;
    const auto& Dbc = FDbcStore::Get();
    const auto& Items = Dbc.ItemUi();
    FString Format = LocalizedCombatText(L, Key, Entry.Spell);
    TArray<FWowCombatValue, TInlineAllocator<2>> Values;
    using V = FWowCombatValue;
    const auto AddName = [&](const FString* Name) { if (Name && !Name->IsEmpty()) Values.Add(V::S(*Name)); };
    const auto UnknownName = [&]()
    {
        const FString Unknown = CombatGlobalText(L, TEXT("UNKNOWN"));
        return Unknown.IsEmpty() ? FString(TEXT("Unknown")) : Unknown;
    };

    if (Key == TEXT("SPELL_FAILED_CUSTOM_ERROR") && Args.Count)
    {
        const FString CustomKey = FString::Printf(TEXT("SPELL_FAILED_CUSTOM_ERROR_%u"), Args.First);
        Format = CombatGlobalText(L, *CustomKey);
        if (Format.IsEmpty()) Format = CombatGlobalText(L, *(CustomKey + TEXT("_NONE")));
    }
    else if (Args.Count)
    {
        if (Key == TEXT("SPELL_FAILED_EQUIPPED_ITEM_CLASS") || Key == TEXT("SPELL_FAILED_EQUIPPED_ITEM_CLASS_MAINHAND")
            || Key == TEXT("SPELL_FAILED_EQUIPPED_ITEM_CLASS_OFFHAND"))
        {
            AddName(CastSubclassName(Items, Args.First, Args.Second));
        }
        else if (Key == TEXT("SPELL_FAILED_NEED_EXOTIC_AMMO"))
        {
            const FString* Name = CastSubclassName(Items, 6, Args.First);
            AddName(Name ? Name : Items.SubclassName(6, Args.First));
        }
        else if (Key == TEXT("SPELL_FAILED_NEED_MORE_ITEMS") || Key == TEXT("SPELL_FAILED_REAGENTS") || Key == TEXT("SPELL_FAILED_TOTEMS"))
        {
            if (Key == TEXT("SPELL_FAILED_REAGENTS") && Args.First == 0xfffffffeu) return {CastFailureFallback(L), 0, true};
            const uint32 ItemId = Key == TEXT("SPELL_FAILED_TOTEMS") && !Args.First ? Args.Second : Args.First;
            const auto* C = WowLuaApi::GetContext(L);
            const auto* Template = C && C->ConnectionManager ? C->ConnectionManager->PacketHandler.ItemTemplates.Find(ItemId) : nullptr;
            if (ItemId && ItemId < 0x80000000u && (!Template || Template->Name.IsEmpty()) && bWaitForItems)
                return {CastFailureFallback(L), ItemId};
            if (Key == TEXT("SPELL_FAILED_NEED_MORE_ITEMS")) Values.Add(V::N(Args.Second));
            Values.Add(V::S(Template && !Template->Name.IsEmpty() ? Template->Name : UnknownName()));
        }
        else if (Key == TEXT("SPELL_FAILED_REQUIRES_AREA"))
        {
            if (const auto* Area = Dbc.AreaTable().GetById(Args.First)) AddName(&Area->Name);
        }
        else if (Key == TEXT("SPELL_FAILED_REQUIRES_SPELL_FOCUS")) AddName(Items.SpellFocusName(Args.First));
        else if (Key == TEXT("SPELL_FAILED_TOTEM_CATEGORY")) AddName(Items.TotemCategoryName(Args.First ? Args.First : Args.Second));
        else if (Key == TEXT("SPELL_FAILED_PREVENTED_BY_MECHANIC")) AddName(Items.MechanicName(Args.First));
        else if (Key == TEXT("SPELL_FAILED_TOO_MANY_OF_ITEM"))
        {
            if (const auto* Limit = Items.ItemLimit(Args.First))
            {
                Format = CombatGlobalText(L, TEXT("ERR_ITEM_MAX_LIMIT_CATEGORY_COUNT_EXCEEDED_IS"));
                Values.Add(V::N(Limit->Quantity));
                Values.Add(V::S(Limit->Name));
            }
        }
        else if (Key == TEXT("SPELL_FAILED_MIN_SKILL"))
        {
            const auto* Skill = Dbc.SpellBook().Skill(Args.First);
            Values.Add(V::S(Skill ? Skill->Name : UnknownName()));
            Values.Add(V::N(Args.Second));
        }
        else if (Key == TEXT("SPELL_FAILED_FISHING_TOO_LOW")) Values.Add(V::N(Args.First));
    }

    FString Text = FormatCastError(L, Format, Values);
    if (Text.IsEmpty()) Text = CastFailureFallback(L);
    return {MoveTemp(Text)};
}
int Push(lua_State* L,const FWowCombatEntry* E)
{
    if(!E) { lua_pushnil(L); return 1; }
    auto* C=WowLuaApi::GetContext(L);
    lua_pushnumber(L,E->Timestamp); lua_pushstring(L,TCHAR_TO_UTF8(*E->Event));
    for(int32 Side=0;Side<2;++Side)
    { const uint64 Guid=Side?E->Destination:E->Source; lua_pushstring(L,TCHAR_TO_UTF8(*GuidString(Guid))); PushName(L,Guid); lua_pushnumber(L,E->FlagsCaptured?(Side?E->DestinationFlags:E->SourceFlags):WowLuaApi::CombatLogFlags(C,Guid)); }
    int Count=8;
    if(E->Spell)
    {
        const auto* Spell=FDbcStore::Get().Spells().GetById(E->Spell);
        lua_pushinteger(L,E->Spell); if(Spell) lua_pushstring(L,TCHAR_TO_UTF8(*Spell->SpellName)); else lua_pushnil(L); lua_pushinteger(L,E->School); Count+=3;
    }
    for (int32 Index = 0; Index < E->Values.Num(); ++Index)
    {
        const auto& V = E->Values[Index];
        if(V.Kind==FWowCombatValue::EKind::Nil) lua_pushnil(L);
        else if (V.Kind == FWowCombatValue::EKind::Localized)
        {
            const FString Text = Index == 0 && E->Event == TEXT("SPELL_CAST_FAILED")
                ? ResolveCastError(L, *E, true).Text : LocalizedCombatText(L, V.String, E->Spell);
            lua_pushstring(L, TCHAR_TO_UTF8(*Text));
        }
        else if(V.Kind==FWowCombatValue::EKind::String) lua_pushstring(L,TCHAR_TO_UTF8(*V.String)); else lua_pushnumber(L,V.Number);
        ++Count;
    }
    return Count;
}
FWowCombatLogView::FSelector ReadSelector(lua_State* L,int I)
{
    FWowCombatLogView::FSelector S;
    if(lua_type(L,I)==LUA_TNUMBER) { S.HasMask=true; S.Mask=uint32(lua_tonumber(L,I)); if(!(S.Mask&0xffff0000u) && (!(S.Mask&0xfu) || !(S.Mask&0xf0u) || !(S.Mask&0x300u) || !(S.Mask&0xfc00u))) luaL_error(L,"CombatLogAddFilter(): incomplete filter mask"); }
    else if(lua_isstring(L,I)) S.Guid=UTF8_TO_TCHAR(lua_tostring(L,I));
    return S;
}
}
void FWowCombatLogUi::RegisterApi(lua_State* L)
{
    FWowCombatTextUi::RegisterApi(L);
    Register(L,"CombatLog_Object_IsA",[](lua_State* S)->int { lua_pushboolean(S,ObjectIsA(uint32(luaL_checknumber(S,1)),uint32(luaL_checknumber(S,2)))); return 1; });
    Register(L,"CombatLogGetNumEntries",[](lua_State* S)->int { Refresh(S); const auto* V=View(S); const auto* H=History(S); lua_pushinteger(S,Boolean(S,1)?(H?H->Num():0):(V?V->Selected.Num():0)); return 1; });
    Register(L,"CombatLogResetFilter",[](lua_State* S)->int { if(auto* V=View(S)) { V->Filters.Reset(); V->Dirty=true; } return 0; });
    Register(L,"CombatLogAddFilter",[](lua_State* S)->int {
        if(auto* V=View(S))
        {
            FWowCombatLogView::FFilter F; F.Source=ReadSelector(S,2); F.Destination=ReadSelector(S,3);
            if(lua_type(S,4)==LUA_TNUMBER) F.Spell=uint32(lua_tonumber(S,4)); else if(lua_isstring(S,4)) F.SpellName=UTF8_TO_TCHAR(lua_tostring(S,4));
            if(lua_isstring(S,1)) { F.HasEvents=true; TArray<FString> Names; FString(UTF8_TO_TCHAR(lua_tostring(S,1))).ParseIntoArray(Names,TEXT(","),true); for(auto& Name:Names) F.Events.Add(Name.TrimStartAndEnd()); }
            V->Filters.Add(MoveTemp(F)); V->Dirty=true;
        } return 0;
    });
    Register(L,"CombatLogSetCurrentEntry",[](lua_State* S)->int {
        Refresh(S); auto* V=View(S); auto* H=History(S); const int I=luaL_checkinteger(S,1); const bool All=Boolean(S,2);
        if(V) {const int64 Index=I<=0?(All?(H?H->Num():0):V->Selected.Num())-1+int64(I):I-1; V->Cursor=All?(H && Index>=0 && Index<H->Num()?H->First()+Index:0):(Index>=0 && Index<V->Selected.Num()?V->Selected[Index]:0);}
        if(V && V->Cursor) lua_pushinteger(S,1); else lua_pushnil(S); return 1;
    });
    Register(L,"CombatLogGetCurrentEntry",[](lua_State* S)->int { const auto* V=View(S); const auto* H=History(S); return Push(S,V && H?H->Find(V->Cursor):nullptr); });
    Register(L,"CombatLogAdvanceEntry",[](lua_State* S)->int {
        Refresh(S); auto* V=View(S); auto* H=History(S); int64 Count=luaL_checkinteger(S,1); const bool All=Boolean(S,2); bool Valid=V && H && H->Find(V->Cursor);
        if(Valid && Count) {const int64 Direction=Count<0?-1:1; Count=FMath::Abs(Count); int64 Serial=int64(V->Cursor); Valid=false; while(Count && Serial+Direction>=int64(H->First()) && Serial+Direction<int64(H->End())) {Serial+=Direction; if(const auto* E=H->Find(Serial); E && (All || Matches(S,*E))) --Count;} Valid=Count==0; V->Cursor=Valid?Serial:0;}
        if(Valid) lua_pushboolean(S,true); else lua_pushnil(S); return 1;
    });
    Register(L,"CombatLogGetCurrentEventInfo",[](lua_State* S)->int { const auto* V=View(S); const auto* H=History(S); return Push(S,V && V->Active.IsSet()?&V->Active.GetValue():H?H->Find(H->End()-1):nullptr); });
    Register(L,"CombatLogClearEntries",[](lua_State* S)->int { if(auto* H=History(S)) H->Reset(); if(auto* V=View(S)) { V->Dirty=true; V->Cursor=0; } auto* C=WowLuaApi::GetContext(S); if(C && C->EventSystem) C->EventSystem->FireEvent(TEXT("COMBAT_LOG_CLEARED")); return 0; });
}
void FWowCombatLogUi::Dispatch(lua_State* L,const FWowCombatEntry& Entry)
{
    auto* C=WowLuaApi::GetContext(L); auto* V=View(L); if(!C || !C->EventSystem || !V) return;
    const auto Previous=V->Active;
    const bool bCastFailure = Entry.Event == TEXT("SPELL_CAST_FAILED") && !Entry.Values.IsEmpty();
    const bool bLocalFailure = bCastFailure && IsLocalCastSource(*C, Entry.Source);
    FCastErrorText Error;
    TOptional<FWowCombatEntry> Published;
    if (bCastFailure)
    {
        Error = ResolveCastError(L, Entry, true);
        Published = Entry;
        Published->Values[0] = FWowCombatValue::S(Error.Text);
    }
    const auto& Delivered = Published.IsSet() ? Published.GetValue() : Entry;
    V->Active = Delivered;
    if (C->EventSystem->IsCombatLogging())
    {
        const int32 Top = lua_gettop(L);
        const int32 Count = Push(L, &Delivered);
        C->EventSystem->WriteCombatLog(L, Top + 1, Count, Delivered.Spell != 0);
        lua_settop(L, Top);
    }
    C->EventSystem->FireEventTyped(TEXT("COMBAT_LOG_EVENT_UNFILTERED"), [&](lua_State* S) { return Push(S, &Delivered); });
    if (Matches(L, Delivered)) C->EventSystem->FireEventTyped(TEXT("COMBAT_LOG_EVENT"), [&](lua_State* S) { return Push(S, &Delivered); });
    if (bLocalFailure && !Error.bSilent)
    {
        if (Error.MissingItem && C->ConnectionManager)
        {
            C->ConnectionManager->RequestItemTemplate(Error.MissingItem);
            V->PendingCastErrors.Add({Entry, FPlatformTime::Seconds() + 5.0});
        }
        else if (!Error.Text.IsEmpty()) C->EventSystem->FireEvent(TEXT("UI_ERROR_MESSAGE"), {Error.Text});
    }
    V->Active=Previous;
    FWowCombatTextUi::Dispatch(L,Entry);
    DispatchUnitCombat(L,*C,Entry);
}

void FWowCombatLogUi::UpdatePendingCastErrors(lua_State* L)
{
    auto* C = WowLuaApi::GetContext(L);
    auto* V = C ? C->CombatLog.Get() : nullptr;
    if (!V || !C->EventSystem || !C->EntityManager || V->PendingCastErrors.IsEmpty()) return;
    const double Now = FPlatformTime::Seconds();
    auto Pending = MoveTemp(V->PendingCastErrors);
    for (auto& Error : Pending)
    {
        if (!IsLocalCastSource(*C, Error.Entry.Source)) continue;
        const auto Text = ResolveCastError(L, Error.Entry, Now < Error.ExpiresAt);
        if (Text.MissingItem) V->PendingCastErrors.Add(MoveTemp(Error));
        else if (!Text.bSilent && !Text.Text.IsEmpty()) C->EventSystem->FireEvent(TEXT("UI_ERROR_MESSAGE"), {Text.Text});
    }
}
void FWowCombatLogUi::ShowDirectCastError(lua_State* L, const FWowCombatEntry& Entry)
{
    const auto* C = WowLuaApi::GetContext(L);
    if (!C || !C->EventSystem) return;
    auto Error = ResolveCastError(L, Entry, false);
    if (!Entry.Values.IsEmpty() && Entry.Values[0].String == TEXT("SPELL_FAILED_NOT_READY"))
    {
        if (const auto* Spell = FDbcStore::Get().Spells().GetById(Entry.Spell))
        {
            // 12340 distinguishes potions, food, physical abilities and spells.
            const TCHAR* Key = Spell->Category == 4 || Spell->Category == 9 ? TEXT("ERR_POTION_COOLDOWN") :
                Spell->Category == 10 || Spell->Category == 11 ? TEXT("ERR_FOOD_COOLDOWN") :
                (Spell->Attributes & 0x10) ? TEXT("ERR_ABILITY_COOLDOWN") : TEXT("ERR_SPELL_COOLDOWN");
            const FString Localized = CombatGlobalText(L, Key);
            if (!Localized.IsEmpty()) Error.Text = Localized;
        }
    }
    if (!Error.bSilent && !Error.Text.IsEmpty()) C->EventSystem->FireEvent(TEXT("UI_ERROR_MESSAGE"), {Error.Text});
}

void FWowCombatLogUi::ShowMissingReagentError(lua_State* L, const FString& Name)
{
    const auto* C = WowLuaApi::GetContext(L);
    if (!C || !C->EventSystem) return;

    FString Error;
    if (!Name.IsEmpty())
    {
        const FWowCombatValue Argument[] = {FWowCombatValue::S(Name)};
        Error = FormatCastError(L, CombatGlobalText(L, TEXT("SPELL_FAILED_REAGENTS")), Argument);
    }
    if (Error.IsEmpty()) Error = CombatGlobalText(L, TEXT("ERR_SPELL_FAILED_REAGENTS_GENERIC"));
    if (Error.IsEmpty()) Error = TEXT("Missing reagent");
    C->EventSystem->FireEvent(TEXT("UI_ERROR_MESSAGE"), {Error});
}
#else
void FWowCombatLogUi::ShowDirectCastError(lua_State*, const FWowCombatEntry&) {}
void FWowCombatLogUi::ShowMissingReagentError(lua_State*, const FString&) {}
void FWowCombatLogUi::RegisterApi(lua_State*) {}
void FWowCombatLogUi::Dispatch(lua_State*,const FWowCombatEntry&) {}
void FWowCombatLogUi::UpdatePendingCastErrors(lua_State*) {}
#endif
