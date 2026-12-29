#include "LuaApiRegistry.h"
#include "Formats/Dbc/DbcStore.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"
#include "WowFrameManager.h"

struct FWowMultiCastView
{
    uint64 PlayerGuid = 0;
    uint32 SpellBookRevision = MAX_uint32;
    TArray<uint32> Options[FWowPacketHandler::TotemSlotCount];
    uint32 Actions[UWowConnectionManager::MultiCastSlotCount] = {};
    uint32 InventoryRevision = MAX_uint32;
    uint8 AvailableComponents = 0, ActiveTotems = 0, CallSpells = 0;
    bool bNeedsUpdate = true;
};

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
    const auto& Dbc = FDbcStore::Get().ItemUi();
    const uint32 CategoryId = UWowConnectionManager::MultiCastTotemCategory(UWowConnectionManager::FirstMultiCastSlot + Slot);
    const auto* Required = Dbc.TotemCategory(CategoryId);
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

FWowMultiCastView* MultiCastView(FWowLuaContext& Context)
{
    const auto* Player = Context.ConnectionManager
        ? Context.ConnectionManager->PacketHandler.EntityManager.GetLocalPlayer() : nullptr;
    if (!Player || Player->GetClassId() != 7) return nullptr;

    if (!Context.MultiCast || Context.MultiCast->PlayerGuid != Player->Guid)
    {
        Context.MultiCast = MakeShared<FWowMultiCastView>();
        Context.MultiCast->PlayerGuid = Player->Guid;
    }

    auto& View = *Context.MultiCast;
    const auto& Packets = Context.ConnectionManager->PacketHandler;
    if (View.SpellBookRevision == Packets.SpellBookRevision) return &View;
    View.SpellBookRevision = Packets.SpellBookRevision;
    const auto& Known = Packets.KnownSpells;
    static constexpr uint32 CallSpells[] = {66842, 66843, 66844, 36936};
    uint8 Calls = 0;
    for (int32 Index = 0; Index < UE_ARRAY_COUNT(CallSpells); ++Index)
        if (Known.Contains(CallSpells[Index])) Calls |= 1u << Index;
    View.bNeedsUpdate |= Calls != View.CallSpells;
    View.CallSpells = Calls;

    const auto& Dbc = FDbcStore::Get().Spells();
    const auto Rank = [](const FSpellDbcEntry& Spell)
    {
        const int32 Progression = Spell.ProgressionRank();
        return Progression > 0 ? uint32(Progression) : Spell.SpellLevel;
    };
    TArray<uint32> Options[FWowPacketHandler::TotemSlotCount];
    for (const uint32 SpellId : Packets.SpellLearnOrder)
    {
        const auto* Spell = Dbc.GetById(SpellId);
        if (!Spell || (Spell->AttributesEx4 & 0x8000)) continue;
        for (int32 Slot = 0; Slot < FWowPacketHandler::TotemSlotCount; ++Slot)
        {
            if (!UWowConnectionManager::IsMultiCastTotemForSlot(UWowConnectionManager::FirstMultiCastSlot + Slot, Spell)) continue;
            auto& List = Options[Slot];
            auto* SameSpell = Rank(*Spell) ? List.FindByPredicate([&](uint32 Other)
            {
                return Dbc.GetById(Other)->SpellName == Spell->SpellName;
            }) : nullptr;
            if (!SameSpell) List.Add(SpellId);
            else if (Rank(*Dbc.GetById(*SameSpell)) < Rank(*Spell)) *SameSpell = SpellId;
        }
    }
    for (int32 Slot = 0; Slot < FWowPacketHandler::TotemSlotCount; ++Slot)
    {
        View.bNeedsUpdate |= View.Options[Slot] != Options[Slot];
        View.Options[Slot] = MoveTemp(Options[Slot]);
    }
    return &View;
}

int GetMultiCastTotemSpells(lua_State* L)
{
    const double Index = luaL_checknumber(L, 1);
    if (!FMath::IsFinite(Index) || Index < MIN_int32 || Index > MAX_int32) return 0;
    auto* Context = WowLuaApi::GetContext(L);
    auto* View = Context ? MultiCastView(*Context) : nullptr;
    if (!View) return 0;
    const auto& Options = View->Options[uint32(int64(Index) - 1) & 3u];
    if (!lua_checkstack(L, Options.Num())) return 0;
    for (const uint32 Spell : Options) lua_pushinteger(L, Spell);
    return Options.Num();
}

int SetMultiCastSpell(lua_State* L)
{
    const double Index = luaL_checknumber(L, 1);
    const double Spell = luaL_checknumber(L, 2);
    constexpr int32 First = UWowConnectionManager::FirstMultiCastSlot + 1;
    if (!FMath::IsFinite(Index) || Index < First || Index >= First + UWowConnectionManager::MultiCastSlotCount ||
        !FMath::IsFinite(Spell) || Spell < 0 || Spell > 0x00FFFFFFu) return 0;
    if (auto* Connection = TotemConnection(L)) Connection->SetMultiCastAction(int32(Index) - 1, uint32(Spell));
    return 0;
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

void WowLuaApi::UpdateMultiCastBar(lua_State* L)
{
    auto* Context = GetContext(L);
    if (!Context || !Context->EventSystem) return;
    auto* View = MultiCastView(*Context);
    if (!View)
    {
        if (Context->MultiCast)
        {
            Context->MultiCast.Reset();
            Context->EventSystem->FireEvent(TEXT("UPDATE_MULTI_CAST_ACTIONBAR"));
        }
        return;
    }

    auto* Connection = Context->ConnectionManager;
    const auto& Packets = Connection->PacketHandler;
    if (View->InventoryRevision != Packets.PlayerInventoryRevision)
    {
        View->InventoryRevision = Packets.PlayerInventoryRevision;
        uint8 Available = 0;
        for (uint8 Slot = 0; Slot < FWowPacketHandler::TotemSlotCount; ++Slot)
        {
            const uint8 Bit = 1u << Slot;
            if (HasTotemComponent(Connection, Slot)) Available |= Bit;
        }
        View->bNeedsUpdate |= View->AvailableComponents != Available;
        View->AvailableComponents = Available;
    }

    // Match the native per-character one-shot mask. Wait for the authoritative action layout.
    constexpr const TCHAR* FilledKey = TEXT("autoFilledMultiCastSlots");
    if (Packets.bHasInitialSpellSnapshot && Packets.bHasActionButtonSnapshot && !Packets.bActionButtonsPending)
    {
        const int32 Filled = GetUiPreference(L, FilledKey);
        int32 NewFilled = Filled;
        for (int32 Slot = 0; Slot < FWowPacketHandler::TotemSlotCount; ++Slot)
        {
            const int32 Bit = 1 << Slot;
            if (View->Options[Slot].IsEmpty()) NewFilled &= ~Bit;
            else if (!(Filled & Bit) &&
                Connection->FillEmptyMultiCastActions(Slot, View->Options[Slot][0])) NewFilled |= Bit;
        }
        if (NewFilled != Filled) SetUiPreference(L, FilledKey, NewFilled);
    }

    uint8 Active = 0;
    for (uint8 Slot = 0; Slot < FWowPacketHandler::TotemSlotCount; ++Slot)
        if (Packets.GetActiveTotem(Slot)) Active |= 1u << Slot;
    View->bNeedsUpdate |= View->ActiveTotems != Active;
    View->ActiveTotems = Active;
    for (int32 Slot = 0; Slot < UWowConnectionManager::MultiCastSlotCount; ++Slot)
    {
        const int32 ActionIndex = UWowConnectionManager::FirstMultiCastSlot + Slot;
        const uint32 Action = Packets.ActionButtons.IsValidIndex(ActionIndex) ? Packets.ActionButtons[ActionIndex] : 0;
        View->bNeedsUpdate |= View->Actions[Slot] != Action;
        View->Actions[Slot] = Action;
    }
    if (View->bNeedsUpdate)
    {
        View->bNeedsUpdate = false;
        Context->EventSystem->FireEvent(TEXT("UPDATE_MULTI_CAST_ACTIONBAR"));
    }
}

void WowLuaApi::RegisterTotemApi(lua_State* L)
{
    lua_register(L, "GetMultiCastBarOffset", [](lua_State* S) -> int { lua_pushinteger(S, 6); return 1; });
    lua_register(L, "GetMultiCastTotemSpells", GetMultiCastTotemSpells);
    lua_register(L, "SetMultiCastSpell", SetMultiCastSpell);
    lua_register(L, "GetTotemInfo", GetTotemInfo);
    lua_register(L, "GetTotemTimeLeft", GetTotemTimeLeft);
    lua_register(L, "DestroyTotem", DestroyTotem);
}
#else
void WowLuaApi::RegisterTotemApi(lua_State*) {}
void WowLuaApi::UpdateMultiCastBar(lua_State*) {}
int WowLuaApi::SetTotemTooltip(lua_State*) { return 0; }
#endif
