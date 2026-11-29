#include "LuaApiRegistry.h"
#include "Formats/Dbc/DbcStore.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"
#include "WowFrameManager.h"

#if __has_include("lua.h")
extern "C" {
#include "lua.h"
#include "lauxlib.h"
}

namespace
{
uint8 TotemSlot(lua_State* L)
{
    const double Value = luaL_checknumber(L, 1);
    if (!(Value >= 1. && Value < 1. + FWowPacketHandler::TotemSlotCount))
        luaL_error(L, "Totem slot must be in range of 1 to %d", FWowPacketHandler::TotemSlotCount);
    return uint8(Value) - 1;
}

bool HasTotemComponent(UWowConnectionManager* Connection, uint8 Slot)
{
    if (!Connection || !Connection->PacketHandler.EntityManager.GetLocalPlayer()) return false;
    static constexpr uint32 Categories[] = {4, 2, 5, 3};
    const auto& Dbc = FDbcStore::Get().ItemUi();
    const auto* Required = Dbc.TotemCategory(Categories[Slot]);
    if (!Required) return false;

    const auto& Packets = Connection->PacketHandler;
    uint32 MissingMask = Required->Mask;
    for (const auto* Item : Packets.EntityManager.GetInventoryItems(true, false))
    {
        const auto* Row = Packets.ItemTemplates.Find(Item->Entry);
        if (!Row)
        {
            Connection->RequestItemTemplate(Item->Entry);
            continue;
        }
        const auto* Category = Dbc.TotemCategory(Row->TotemCategory);
        if (!Category || Category->Type != Required->Type) continue;
        MissingMask &= ~Category->Mask;
        if (!MissingMask) return true;
    }
    return false;
}

UWowConnectionManager* TotemConnection(lua_State* L)
{
    const auto* Context = WowLuaApi::GetContext(L);
    return Context ? Context->ConnectionManager : nullptr;
}

FString TotemName(const FWowPacketHandler& Packets, const FWowPacketHandler::FTotemSlot& Totem)
{
    if (const auto* Entity = Packets.EntityManager.Find(Totem.Guid))
        if (const auto* Name = Packets.CreatureNameCache.Find(Entity->Entry)) return *Name;
    const auto* Spell = FDbcStore::Get().Spells().GetById(Totem.SpellId);
    return Spell ? Spell->SpellName : FString();
}

FString TotemTimeText(const FWowEventSystem& Events, double Seconds)
{
    const TCHAR* Key = TEXT("SPELL_TIME_REMAINING_SEC");
    int32 Count = FMath::FloorToInt(Seconds);
    if (Seconds >= 86400.)
    {
        Count = FMath::CeilToInt(Seconds / 86400.);
        Key = TEXT("SPELL_TIME_REMAINING_DAYS");
    }
    else if (Seconds >= 3600.)
    {
        Count = FMath::CeilToInt(Seconds / 3600.);
        Key = TEXT("SPELL_TIME_REMAINING_HOURS");
        if (Count == 24) { Count = 1; Key = TEXT("SPELL_TIME_REMAINING_DAYS"); }
    }
    else if (Seconds >= 60.)
    {
        Count = FMath::CeilToInt(Seconds / 60.);
        Key = TEXT("SPELL_TIME_REMAINING_MIN");
        if (Count == 60) { Count = 1; Key = TEXT("SPELL_TIME_REMAINING_HOURS"); }
    }
    return Events.ResolveText(Key).Replace(TEXT("%d"), *FString::FromInt(Count));
}

int GetTotemInfo(lua_State* L)
{
    const uint8 Slot = TotemSlot(L);
    auto* Connection = TotemConnection(L);
    const auto* Totem = Connection ? Connection->PacketHandler.GetActiveTotem(Slot) : nullptr;
    FString Name;
    FString Icon;
    if (Totem)
    {
        Name = TotemName(Connection->PacketHandler, *Totem);
        const auto& Dbc = FDbcStore::Get();
        if (const auto* Spell = Dbc.Spells().GetById(Totem->SpellId))
        {
            if (const auto* SpellIcon = Dbc.SpellIcons().GetById(Spell->SpellIconID)) Icon = SpellIcon->TexturePath;
        }
    }
    lua_pushboolean(L, Totem || HasTotemComponent(Connection, Slot));
    lua_pushstring(L, TCHAR_TO_UTF8(*Name));
    lua_pushnumber(L, Totem ? Totem->Started : 0.);
    lua_pushnumber(L, Totem ? Totem->DurationMs / 1000. : 0.);
    lua_pushstring(L, TCHAR_TO_UTF8(*Icon));
    return 5;
}

int GetTotemTimeLeft(lua_State* L)
{
    const uint8 Slot = TotemSlot(L);
    const auto* Connection = TotemConnection(L);
    const auto* Totem = Connection ? Connection->PacketHandler.GetActiveTotem(Slot) : nullptr;
    lua_pushnumber(L, Totem ? Totem->TimeLeft(FPlatformTime::Seconds()) : 0.);
    return 1;
}

int DestroyTotem(lua_State* L)
{
    const uint8 Slot = TotemSlot(L);
    auto* Connection = TotemConnection(L);
    if (Connection && Connection->GetState() == EWowSessionState::WorldInGame)
        Connection->PacketHandler.DestroyTotem(Slot);
    return 0;
}
}

int WowLuaApi::SetTotemTooltip(lua_State* L)
{
    const double Slot = luaL_checknumber(L, 2);
    if (!(Slot >= 1. && Slot < 1. + FWowPacketHandler::TotemSlotCount)) return 0;
    auto* Context = GetContext(L);
    if (!Context || !Context->ConnectionManager || !Context->FrameManager || !Context->EventSystem) return 0;
    const auto& Packets = Context->ConnectionManager->PacketHandler;
    const auto* Totem = Packets.GetActiveTotem(uint8(Slot) - 1);
    if (!Totem) return 0;

    lua_getfield(L, 1, "__handle");
    const int64 Handle = lua_tointeger(L, -1);
    lua_pop(L, 1);
    auto& Frames = *Context->FrameManager;
    Frames.TooltipSetText(Handle, TotemName(Packets, *Totem));
    Frames.TooltipAddLine(Handle, TotemTimeText(*Context->EventSystem, Totem->TimeLeft(FPlatformTime::Seconds())), 1, 1, 1, false);
    Frames.SetFrameVisible(Handle, true);
    return 0;
}

void WowLuaApi::RegisterTotemApi(lua_State* L)
{
    lua_register(L, "GetTotemInfo", GetTotemInfo);
    lua_register(L, "GetTotemTimeLeft", GetTotemTimeLeft);
    lua_register(L, "DestroyTotem", DestroyTotem);
}
#else
void WowLuaApi::RegisterTotemApi(lua_State*) {}
int WowLuaApi::SetTotemTooltip(lua_State*) { return 0; }
#endif
