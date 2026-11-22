#include "LuaApiRegistry.h"
#include "Misc/Paths.h"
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
UWowConnectionManager* Connection(lua_State* L)
{
    auto* Context = WowLuaApi::GetContext(L);
    return Context ? Context->ConnectionManager : nullptr;
}

FWowPacketHandler* Handler(lua_State* L)
{
    auto* Net = Connection(L);
    return Net ? &Net->PacketHandler : nullptr;
}

const FWowEquipmentSet* SetByName(lua_State* L, int32 Argument)
{
    const FString Name = UTF8_TO_TCHAR(luaL_checkstring(L, Argument));
    const auto* Packets = Handler(L);
    return Packets ? Packets->FindEquipmentSet(Name) : nullptr;
}

const FWowEquipmentSet* SetByRow(lua_State* L)
{
    const int32 Index = luaL_checkinteger(L, 1) - 1;
    const auto* Packets = Handler(L);
    return Packets && Packets->GetEquipmentSets().IsValidIndex(Index) ? &Packets->GetEquipmentSets()[Index] : nullptr;
}

FString LuaText(lua_State* L, const char* Key)
{
    lua_getglobal(L, Key);
    const FString Text = lua_isstring(L, -1) ? UTF8_TO_TCHAR(lua_tostring(L, -1)) : TEXT("");
    lua_pop(L, 1);
    return Text;
}

void PushText(lua_State* L, const FString& Value)
{
    lua_pushstring(L, TCHAR_TO_UTF8(*Value));
}

void ShowUseError(lua_State* L, const char* Key, const FString& Name = {})
{
    auto* Context = WowLuaApi::GetContext(L);
    if (!Context || !Context->EventSystem) return;
    FString Text = LuaText(L, Key);
    Text.ReplaceInline(TEXT("%s"), *Name);
    if (!Text.IsEmpty()) Context->EventSystem->FireEvent(TEXT("UI_ERROR_MESSAGE"), {Text});
}

bool IsEnabled(lua_State* L)
{
    lua_getglobal(L, "GetCVarBool");
    lua_pushliteral(L, "equipmentManager");
    lua_call(L, 1, 1);
    const bool bEnabled = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    return bEnabled;
}

bool IsLocked(UWowConnectionManager& Net, uint64 Guid)
{
    if (Guid <= FWowEquipmentSet::IgnoreSlot) return false;
    const auto* CursorItem = Net.GetCursorItem();
    return (CursorItem && CursorItem->Guid == Guid) || Net.IsItemInOutgoingMail(Guid) || Net.IsItemInTrade(Guid);
}

FString ReadName(lua_State* L, int32 Argument)
{
    size_t Length = 0;
    const char* Raw = luaL_checklstring(L, Argument, &Length);
    if (Length > 16 || size_t(FCStringAnsi::Strlen(Raw)) != Length)
    {
        luaL_argerror(L, Argument, "equipment set names must contain at most 16 UTF-8 bytes");
        return {};
    }
    FString Name = UTF8_TO_TCHAR(Raw);
    Name.TrimStartAndEndInline();
    return Name;
}

FString ReadIcon(lua_State* L, lua_Integer IconIndex)
{
    if (IconIndex < 0 && IconIndex >= -FWowEquipmentSet::SlotCount)
    {
        lua_getglobal(L, "GetInventoryItemTexture");
        lua_pushliteral(L, "player");
        lua_pushinteger(L, -IconIndex);
        lua_call(L, 2, 1);
    }
    else
    {
        lua_getglobal(L, "GetMacroIconInfo");
        lua_pushinteger(L, IconIndex);
        lua_call(L, 1, 1);
    }
    const FString Path = lua_isstring(L, -1) ? UTF8_TO_TCHAR(lua_tostring(L, -1)) : TEXT("");
    lua_pop(L, 1);
    const FString Icon = FPaths::GetBaseFilename(Path.Replace(TEXT("\\"), TEXT("/")));
    return Icon.IsEmpty() ? FString(TEXT("INV_Misc_QuestionMark")) : Icon;
}

int SaveEquipmentSet(lua_State* L)
{
    auto* Context = WowLuaApi::GetContext(L);
    auto* Net = Connection(L);
    if (!Context || !Net || Net->GetState() != EWowSessionState::WorldInGame) return 0;
    const FString Name = ReadName(L, 1);
    const FString Icon = ReadIcon(L, luaL_checkinteger(L, 2));
    auto& Packets = Net->PacketHandler;
    Packets.SaveEquipmentSet(Name, Icon, Context->EquipmentSetIgnoredSlots, Packets.FindEquipmentSet(Name));
    return 0;
}

int RenameEquipmentSet(lua_State* L)
{
    auto* Context = WowLuaApi::GetContext(L);
    auto* Net = Connection(L);
    const auto* Set = SetByName(L, 1);
    const FString Name = ReadName(L, 2);
    if (Context && Net && Net->GetState() == EWowSessionState::WorldInGame && Set && !Net->PacketHandler.FindEquipmentSet(Name))
        Net->PacketHandler.SaveEquipmentSet(Name, Set->Icon, Context->EquipmentSetIgnoredSlots, Set);
    return 0;
}

int DeleteEquipmentSet(lua_State* L)
{
    auto* Net = Connection(L);
    const auto* Set = SetByName(L, 1);
    if (Net && Net->GetState() == EWowSessionState::WorldInGame && Set)
    {
        const uint32 Index = Set->Index;
        if (Net->PacketHandler.DeleteEquipmentSet(Index)) Net->RemoveEquipmentSetActions(Index);
    }
    return 0;
}

int UseEquipmentSet(lua_State* L)
{
    const auto* Set = SetByName(L, 1);
    auto* Net = Connection(L);
    if (!Set || !Net || Net->GetState() != EWowSessionState::WorldInGame) return 0;
    if (!IsEnabled(L))
    {
        ShowUseError(L, "EQUIPMENT_MANAGER_IS_DISABLED");
        return 0;
    }
    if (Net->HasCursorItemPayload())
    {
        ShowUseError(L, "SPELL_FAILED_CANT_DO_THAT_RIGHT_NOW");
        return 0;
    }
    const FString Name = Set->Name;
    FWowEquipmentSetWarnings Warnings;
    if (!Net->PacketHandler.UseEquipmentSet(Set->Index, Warnings)) return 0;
    if (Warnings.bCombat) ShowUseError(L, "EQUIPMENT_MANAGER_COMBAT_SWAP", Name);
    if (Warnings.bMissingItem) ShowUseError(L, "EQUIPMENT_MANAGER_MISSING_ITEM", Name);
    if (auto* Context = WowLuaApi::GetContext(L); Context && Context->EventSystem)
    {
        Context->EventSystem->FireEvent(TEXT("EQUIPMENT_SWAP_PENDING"));
        Context->EventSystem->FireEvent(TEXT("ACTIONBAR_UPDATE_USABLE"));
    }
    lua_pushboolean(L, 1);
    return 1;
}

int CheckedSlot(lua_State* L)
{
    const int32 Slot = luaL_checkinteger(L, 1) - 1;
    if (Slot < 0 || Slot >= FWowEquipmentSet::SlotCount) luaL_argerror(L, 1, "invalid equipment slot");
    return Slot;
}

int SetSlotIgnored(lua_State* L, bool bIgnored)
{
    const int32 Slot = CheckedSlot(L);
    if (auto* Context = WowLuaApi::GetContext(L))
    {
        if (bIgnored) Context->EquipmentSetIgnoredSlots |= 1u << Slot;
        else Context->EquipmentSetIgnoredSlots &= ~(1u << Slot);
    }
    return 0;
}

int GetSetSlots(lua_State* L, bool bLocations)
{
    const auto* Set = SetByName(L, 1);
    const auto* Packets = Handler(L);
    if (!Set || !Packets || !Packets->EntityManager.GetLocalPlayer()) return 0;
    if (lua_istable(L, 2)) lua_pushvalue(L, 2);
    else lua_createtable(L, FWowEquipmentSet::SlotCount, 0);
    for (uint8 Slot = 0; Slot < FWowEquipmentSet::SlotCount; ++Slot)
    {
        const uint64 Guid = Set->Items[Slot];
        int32 Value = -1;
        if (Guid <= FWowEquipmentSet::IgnoreSlot) Value = int32(Guid);
        else if (bLocations)
        {
            if (const auto Location = Packets->FindEquipmentSetItem(Guid)) Value = Location->ToLuaLocation();
        }
        else if (const auto* Item = Packets->EntityManager.FindItem(Guid)) Value = Item->Entry;
        lua_pushinteger(L, Value);
        lua_rawseti(L, -2, Slot + 1);
    }
    return 1;
}

FString PluralText(lua_State* L, const char* Key, int32 Total)
{
    FString Text = LuaText(L, Key).Replace(TEXT("%d"), *FString::FromInt(Total));
    const int32 Open = Text.Find(TEXT("|4"));
    if (Open == INDEX_NONE) return Text;
    const int32 Colon = Text.Find(TEXT(":"), ESearchCase::CaseSensitive, ESearchDir::FromStart, Open + 2);
    const int32 End = Text.Find(TEXT(";"), ESearchCase::CaseSensitive, ESearchDir::FromStart, Open + 2);
    if (Colon == INDEX_NONE || End <= Colon) return Text;
    const FString Form = Total == 1 ? Text.Mid(Open + 2, Colon - Open - 2) : Text.Mid(Colon + 1, End - Colon - 1);
    return Text.Left(Open) + Form + Text.Mid(End + 1);
}
}

void WowLuaApi::RegisterEquipmentSetApi(lua_State* L)
{
    lua_register(L, "GetNumEquipmentSets", [](lua_State* S)
    {
        const auto* Packets = Handler(S);
        lua_pushinteger(S, Packets ? Packets->GetEquipmentSets().Num() : 0);
        return 1;
    });
    lua_register(L, "GetEquipmentSetInfo", [](lua_State* S)
    {
        const auto* Set = SetByRow(S);
        if (!Set) return 0;
        PushText(S, Set->Name);
        PushText(S, Set->GetIconPath());
        lua_pushinteger(S, Set->Index);
        return 3;
    });
    lua_register(L, "GetEquipmentSetInfoByName", [](lua_State* S)
    {
        const auto* Set = SetByName(S, 1);
        if (!Set) return 0;
        PushText(S, Set->Icon);
        lua_pushinteger(S, Set->Index);
        return 2;
    });
    lua_register(L, "SaveEquipmentSet", SaveEquipmentSet);
    lua_register(L, "RenameEquipmentSet", RenameEquipmentSet);
    lua_register(L, "DeleteEquipmentSet", DeleteEquipmentSet);
    lua_register(L, "UseEquipmentSet", UseEquipmentSet);
    lua_register(L, "CanUseEquipmentSets", [](lua_State* S)
    {
        const auto* Packets = Handler(S);
        lua_pushinteger(S, IsEnabled(S) && (!Packets || !Packets->HasPendingEquipmentSetSwap()) ? 1 : 0);
        return 1;
    });
    lua_register(L, "GetEquipmentSetItemIDs", [](lua_State* S) { return GetSetSlots(S, false); });
    lua_register(L, "GetEquipmentSetLocations", [](lua_State* S) { return GetSetSlots(S, true); });
    lua_register(L, "PickupEquipmentSet", [](lua_State* S)
    {
        const auto* Set = SetByRow(S);
        if (auto* Net = Connection(S); Net && Set) Net->PickupEquipmentSetCursor(Set->Index);
        return 0;
    });
    lua_register(L, "PickupEquipmentSetByName", [](lua_State* S)
    {
        const auto* Set = SetByName(S, 1);
        if (auto* Net = Connection(S); Net && Set) Net->PickupEquipmentSetCursor(Set->Index);
        return 0;
    });
    lua_register(L, "EquipmentSetContainsLockedItems", [](lua_State* S)
    {
        auto* Net = Connection(S);
        const auto* Set = SetByName(S, 1);
        if (!Net || !Set) return 0;
        for (uint64 Guid : Set->Items)
            if (IsLocked(*Net, Guid))
            {
                lua_pushboolean(S, 1);
                return 1;
            }
        return 0;
    });
    lua_register(L, "EquipmentManagerIgnoreSlotForSave", [](lua_State* S) { return SetSlotIgnored(S, true); });
    lua_register(L, "EquipmentManagerUnignoreSlotForSave", [](lua_State* S) { return SetSlotIgnored(S, false); });
    lua_register(L, "EquipmentManagerIsSlotIgnoredForSave", [](lua_State* S)
    {
        const int32 Slot = CheckedSlot(S);
        const auto* Context = GetContext(S);
        lua_pushboolean(S, Context && (Context->EquipmentSetIgnoredSlots & (1u << Slot)));
        return 1;
    });
    lua_register(L, "EquipmentManagerClearIgnoredSlotsForSave", [](lua_State* S)
    {
        if (auto* Context = GetContext(S)) Context->EquipmentSetIgnoredSlots = 0;
        return 0;
    });
}

void WowLuaApi::UpdateEquipmentSets(lua_State* L)
{
    auto* Context = GetContext(L);
    const auto* Packets = Handler(L);
    if (!Context || !Context->EventSystem || !Packets) return;
    auto& Events = *Context->EventSystem;
    if (Context->EquipmentSetSession != Packets->GetEquipmentSetSession())
    {
        Context->EquipmentSetSession = Packets->GetEquipmentSetSession();
        Context->EquipmentSetIgnoredSlots = 0;
    }
    if (Context->EquipmentSetRevision != Packets->GetEquipmentSetRevision())
    {
        Context->EquipmentSetRevision = Packets->GetEquipmentSetRevision();
        Events.FireEvent(TEXT("EQUIPMENT_SETS_CHANGED"));
        if (Packets->ActionButtons.ContainsByPredicate([](uint32 Action) { return (Action >> 24) == FWowEquipmentSet::ActionType; }))
            Events.FireEventNumbers(TEXT("ACTIONBAR_SLOT_CHANGED"), {0});
    }
    if (Context->EquipmentSetSwapRevision != Packets->GetEquipmentSetSwapRevision())
    {
        Context->EquipmentSetSwapRevision = Packets->GetEquipmentSetSwapRevision();
        const auto Swap = Packets->GetEquipmentSetSwap();
        if (Swap.Name.IsEmpty()) return;
        Events.FireEventTyped(TEXT("EQUIPMENT_SWAP_FINISHED"), [&](lua_State* S)
        {
            lua_pushboolean(S, Swap.Result == 0);
            PushText(S, Swap.Name);
            return 2;
        });
        if (Swap.Result == 4) ShowUseError(L, "EQUIPMENT_MANAGER_BAGS_FULL");
        Events.FireEvent(TEXT("ACTIONBAR_UPDATE_USABLE"));
    }
}

void WowLuaApi::ApplyEquipmentSetOption(lua_State* L, bool bEnabled)
{
    auto* Context = GetContext(L);
    if (!Context || !Context->FrameManager) return;
    auto& Frames = *Context->FrameManager;
    const int64 Toggle = Frames.FindFrame(TEXT("GearManagerToggleButton"));
    const int64 Dialog = Frames.FindFrame(TEXT("GearManagerDialog"));
    if (Toggle >= 0) Frames.SetFrameVisible(Toggle, bEnabled);
    if (!bEnabled && Dialog >= 0) Frames.SetFrameVisible(Dialog, false);
    if (Context->EventSystem) Context->EventSystem->FireEvent(TEXT("ACTIONBAR_UPDATE_USABLE"));
}

bool WowLuaApi::UseEquipmentSetAction(lua_State* L, const FString& Name)
{
    auto* Context = GetContext(L);
    if (!Context || !Context->EventSystem) return false;
    Context->EventSystem->FireEvent(TEXT("WEAR_EQUIPMENT_SET"), {Name});
    return true;
}

int WowLuaApi::SetEquipmentSetTooltip(lua_State* L)
{
    auto* Context = GetContext(L);
    const auto* Packets = Handler(L);
    const auto* Set = SetByName(L, 2);
    if (!Context || !Context->FrameManager) return 0;
    auto& Frames = *Context->FrameManager;
    lua_getfield(L, 1, "__handle");
    const int64 Handle = lua_tointeger(L, -1);
    lua_pop(L, 1);
    Frames.TooltipClearLines(Handle);
    if (!Set || !Packets) return 0;

    static constexpr const char* SlotKeys[] = {
        "HEADSLOT", "NECKSLOT", "SHOULDERSLOT", "SHIRTSLOT", "CHESTSLOT", "WAISTSLOT", "LEGSSLOT",
        "FEETSLOT", "WRISTSLOT", "HANDSSLOT", "FINGER0SLOT", "FINGER1SLOT", "TRINKET0SLOT", "TRINKET1SLOT",
        "BACKSLOT", "MAINHANDSLOT", "SECONDARYHANDSLOT", "RANGEDSLOT", "TABARDSLOT"
    };
    int32 Equipped = 0, Inventory = 0, Ignored = 0;
    TArray<uint8, TInlineAllocator<FWowEquipmentSet::SlotCount>> Missing;
    for (uint8 Slot = 0; Slot < FWowEquipmentSet::SlotCount; ++Slot)
    {
        const uint64 Guid = Set->Items[Slot];
        if (!Guid) continue;
        if (Guid == FWowEquipmentSet::IgnoreSlot) ++Ignored;
        else if (const auto Location = Packets->FindEquipmentSetItem(Guid))
        {
            if (Location->Bag == 255 && Location->Slot < FWowEquipmentSet::SlotCount) ++Equipped;
            else ++Inventory;
        }
        else Missing.Add(Slot);
    }
    Frames.TooltipAddDoubleLine(Handle, Set->Name, PluralText(L, "ITEMS_VARIABLE_QUANTITY", Equipped + Inventory + Missing.Num()),
        1, 1, 1, 1, 0.82f, 0);
    if (Equipped) Frames.TooltipAddLine(Handle, PluralText(L, "ITEMS_EQUIPPED", Equipped), 1, 0.82f, 0, false);
    if (Inventory) Frames.TooltipAddLine(Handle, PluralText(L, "ITEMS_IN_INVENTORY", Inventory), 1, 1, 1, false);
    if (Ignored) Frames.TooltipAddLine(Handle, PluralText(L, "ITEM_SLOTS_IGNORED", Ignored), 0.6f, 0.6f, 0.6f, false);
    for (int32 Row = Missing.Num() - 1; Row >= 0; --Row)
    {
        const FString SlotName = LuaText(L, SlotKeys[Missing[Row]]);
        Frames.TooltipAddLine(Handle, LuaText(L, "ITEM_MISSING").Replace(TEXT("%s"), *SlotName), 1, 0.2f, 0.2f, false);
    }
    if (Context->EventSystem) Context->EventSystem->RunFrameScript(Handle, TEXT("OnTooltipSetEquipmentSet"));
    Frames.SetFrameVisible(Handle, true);
    return 0;
}
#else
void WowLuaApi::RegisterEquipmentSetApi(lua_State*) {}
void WowLuaApi::UpdateEquipmentSets(lua_State*) {}
void WowLuaApi::ApplyEquipmentSetOption(lua_State*, bool) {}
bool WowLuaApi::UseEquipmentSetAction(lua_State*, const FString&) { return false; }
int WowLuaApi::SetEquipmentSetTooltip(lua_State*) { return 0; }
#endif
