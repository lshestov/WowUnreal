#include "LuaApiRegistry.h"
#include "Formats/Dbc/DbcStore.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"

#if __has_include("lua.h")
extern "C"
{
#include "lua.h"
#include "lauxlib.h"
}

namespace
{
int UnitThreatSituation(lua_State* L)
{
    luaL_checkstring(L, 1);
    auto* Context = WowLuaApi::GetContext(L);
    const auto* Unit = WowLuaApi::ResolveUnitToken(L);
    if (!Unit || !Unit->IsUnit() || !Context || !Context->ConnectionManager) return 0;

    const auto& Handler = Context->ConnectionManager->PacketHandler;
    TOptional<uint8> Status;
    if (lua_isstring(L, 2))
    {
        const auto* Mob = WowLuaApi::ResolveUnitToken(L, 2);
        if (!Mob || !Mob->IsUnit()) return 0;
        const auto Situation = Handler.FindThreatSituation(Unit->Guid, Mob->Guid);
        if (Situation.IsSet()) Status = Situation.GetValue().Status;
    }
    else
    {
        Status = Handler.FindThreatStatus(Unit->Guid);
    }
    if (!Status.IsSet()) return 0;
    lua_pushnumber(L, Status.GetValue());
    return 1;
}

int UnitDetailedThreatSituation(lua_State* L)
{
    luaL_checkstring(L, 1);
    luaL_checkstring(L, 2);
    auto* Context = WowLuaApi::GetContext(L);
    const auto* Unit = WowLuaApi::ResolveUnitToken(L);
    const auto* Mob = WowLuaApi::ResolveUnitToken(L, 2);
    if (!Unit || !Unit->IsUnit() || !Mob || !Mob->IsUnit() || !Context || !Context->ConnectionManager) return 0;

    const auto Situation = Context->ConnectionManager->PacketHandler.FindThreatSituation(Unit->Guid, Mob->Guid);
    if (!Situation.IsSet()) return 0;

    const auto& Result = Situation.GetValue();
    if (Result.bTanking) lua_pushnumber(L, 1);
    else lua_pushnil(L);
    lua_pushnumber(L, Result.Status);
    lua_pushnumber(L, Result.ScaledPercent);
    lua_pushnumber(L, Result.RawPercent);
    lua_pushnumber(L, Result.Threat);
    return 5;
}

int GetThreatStatusColor(lua_State* L)
{
    constexpr uint32 Colors[] = {0xFFFFFF, 0xB0B0B0, 0xFFFF77, 0xFF9900, 0xFF0000};
    const double Status = lua_tonumber(L, 1) + 1;
    const int Index = Status > -1 && Status < UE_ARRAY_COUNT(Colors) ? static_cast<int>(Status) : 1;
    const uint32 Color = Colors[Index];
    lua_pushnumber(L, ((Color >> 16) & 255) / 255.0);
    lua_pushnumber(L, ((Color >> 8) & 255) / 255.0);
    lua_pushnumber(L, (Color & 255) / 255.0);
    return 3;
}

bool ThreatWarningEnabled(lua_State* L, const FWowLuaContext* Context)
{
    const int32 Mode = WowLuaApi::GetUiPreference(L, TEXT("cvar_threatwarning"), 3);
    if (Mode == 0) return false;
    if (Mode != 1 && Mode != 2) return true;
    if (!Context || !Context->ConnectionManager) return false;
    const auto& Handler = Context->ConnectionManager->PacketHandler;
    if (Mode == 2) return !Handler.GroupInfo.Members.IsEmpty() || Handler.GroupInfo.IsRaidGroup();
    const FMapDbcEntry* Map = FDbcStore::Get().Maps().GetById(Handler.CurrentMapId);
    return Map && (Map->MapType == 1 || Map->MapType == 2);
}

int IsThreatWarningEnabled(lua_State* L)
{
    if (ThreatWarningEnabled(L, WowLuaApi::GetContext(L))) lua_pushnumber(L, 1);
    else lua_pushnil(L);
    return 1;
}
}

void WowLuaApi::RegisterThreatApi(lua_State* L)
{
    lua_register(L, "UnitThreatSituation", UnitThreatSituation);
    lua_register(L, "UnitDetailedThreatSituation", UnitDetailedThreatSituation);
    lua_register(L, "GetThreatStatusColor", GetThreatStatusColor);
    lua_register(L, "IsThreatWarningEnabled", IsThreatWarningEnabled);
    lua_register(L, "GetThreatWarningEnabled", IsThreatWarningEnabled);
}

void WowLuaApi::UpdateThreatEvents(lua_State* L)
{
    auto* Context = GetContext(L);
    if (!Context || !Context->EventSystem || !Context->ConnectionManager || !Context->EntityManager) return;
    auto& Handler = Context->ConnectionManager->PacketHandler;
    const bool bWarningEnabled = ThreatWarningEnabled(L, Context);
    if (!Context->LastThreatWarningEnabled.IsSet() || Context->LastThreatWarningEnabled.GetValue() != bWarningEnabled)
    {
        Context->LastThreatWarningEnabled = bWarningEnabled;
        Context->EventSystem->FireEvent(TEXT("UNIT_THREAT_SITUATION_UPDATE"));
        Context->EventSystem->FireEvent(TEXT("UNIT_THREAT_LIST_UPDATE"));
    }
    const auto Events = Handler.TakeThreatEvents();
    if (Events.Lists.IsEmpty() && Events.Situations.IsEmpty()) return;

    TArray<FString> Tokens = {TEXT("player"), TEXT("pet"), TEXT("target"), TEXT("focus"), TEXT("npc")};
    const auto AddIndexed = [&Tokens](const TCHAR* Prefix, int32 Count)
    {
        for (int32 Index = 1; Index <= Count; ++Index)
        {
            Tokens.Add(FString(Prefix) + FString::FromInt(Index));
        }
    };
    const auto& Group = Handler.GroupInfo;
    const int32 PartyCount = FMath::Min(Group.Members.Num(), 4);
    AddIndexed(TEXT("party"), PartyCount);
    AddIndexed(TEXT("partypet"), PartyCount);
    if (Group.IsRaidGroup())
    {
        const int32 RaidCount = FMath::Min(Group.Members.Num() + 1, 40);
        AddIndexed(TEXT("raid"), RaidCount);
        AddIndexed(TEXT("raidpet"), FMath::Min(RaidCount, int32(Group.MemberCount)));
    }
    AddIndexed(TEXT("arena"), FMath::Min(Context->ArenaOpponents.Num(), 5));
    AddIndexed(TEXT("arenapet"), FMath::Min(Context->ArenaOpponents.Num(), 5));

    for (const FString& Token : Tokens)
    {
        lua_pushstring(L, TCHAR_TO_UTF8(*Token));
        const auto* Unit = ResolveUnitToken(L, -1);
        lua_pop(L, 1);
        if (!Unit) continue;
        const uint64 Guid = Unit->Guid;
        if (Events.Situations.Contains(Guid)) Context->EventSystem->FireEvent(TEXT("UNIT_THREAT_SITUATION_UPDATE"), {Token});
        if (Events.Lists.Contains(Guid)) Context->EventSystem->FireEvent(TEXT("UNIT_THREAT_LIST_UPDATE"), {Token});
    }
}
#else
void WowLuaApi::RegisterThreatApi(lua_State*) {}
void WowLuaApi::UpdateThreatEvents(lua_State*) {}
#endif
