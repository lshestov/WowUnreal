#include "LuaApiRegistry.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"
#include "Formats/Dbc/DbcStore.h"

struct FWowReputationPanel
{
    uint64 PlayerGuid = 0;
    TOptional<int32> SelectedId;
    TOptional<int32> WatchedIndex;
    TSet<int32> Collapsed = {-1};
};

#if __has_include("lua.h")
extern "C" {
#include "lua.h"
#include "lauxlib.h"
}
namespace
{
constexpr int32 Root = MIN_int32, InactiveGroup = -1, OtherGroup = 0;
constexpr uint8 Visible = 0x01, AtWar = 0x02, Header = 0x08, ForcedPeace = 0x10, Inactive = 0x20;
constexpr uint8 HeaderHasRep = 0x80;
using FFaction = FDbcStore::FFaction;

struct FFactionRow
{
    int32 Id = 0, Parent = Root;
    const FFaction* Faction = nullptr;
    bool bHeader = false, bHasRep = false, bChild = false;
};

void Register(lua_State* L, const char* Name, lua_CFunction Function)
{
    lua_pushcfunction(L, Function);
    lua_setglobal(L, Name);
}

const FFaction* FindFaction(uint32 Id)
{
    return FDbcStore::Get().Factions().FindByPredicate([Id](const FFaction& Faction) { return Faction.Id == Id; });
}

const FWowPlayerEntity* Player(const FWowLuaContext* Context)
{
    return Context && Context->EntityManager ? Context->EntityManager->GetLocalPlayer() : nullptr;
}

FWowReputationPanel& Panel(FWowLuaContext& Context)
{
    const auto* Local = Player(&Context);
    const uint64 Guid = Local ? Local->Guid : 0;
    if (!Context.ReputationPanel || Context.ReputationPanel->PlayerGuid != Guid)
    {
        Context.ReputationPanel = MakeShared<FWowReputationPanel>();
        Context.ReputationPanel->PlayerGuid = Guid;
    }
    return *Context.ReputationPanel;
}

const FWowPacketHandler::FReputation* Reputation(const FWowLuaContext* Context, const FFaction* Faction)
{
    if (!Context || !Context->ConnectionManager || !Faction) return nullptr;
    const auto& State = Context->ConnectionManager->PacketHandler.Reputations;
    return State.IsValidIndex(Faction->Index) ? &State[Faction->Index] : nullptr;
}

int32 Watched(const FWowLuaContext* Context)
{
    const auto* Local = Player(Context);
    return Local && Local->Fields.Contains(PlayerField::WATCHED_FACTION_INDEX)
        ? int32(Local->GetField(PlayerField::WATCHED_FACTION_INDEX)) : -1;
}

int32 Value(const FWowLuaContext* Context, const FFaction* Faction)
{
    const auto* State = Reputation(Context, Faction);
    if (!State) return 0;
    const auto* Local = Player(Context);
    return State->Standing + (Local ? Faction->BaseFor(Local->GetRaceId(), Local->GetClassId()) : 0);
}

int32 FactionParent(const FFaction* Faction, int32 Fallback)
{
    return Faction && Faction->Parent && Faction->Parent != Faction->Id && FindFaction(Faction->Parent)
        ? int32(Faction->Parent) : Fallback;
}

TArray<FFactionRow> Rows(FWowLuaContext* Context, bool bIncludeCollapsed = false)
{
    TArray<FFactionRow> Result;
    if (!Context || !Context->ConnectionManager || !Player(Context)) return Result;
    TMap<int32, FFactionRow> Headers;
    TMap<int32, TArray<FFactionRow>> Children;
    const auto AddHeaders = [&](int32 Id)
    {
        while (Id != Root && !Headers.Contains(Id))
        {
            const auto* Faction = Id > 0 ? FindFaction(Id) : nullptr;
            const auto* State = Reputation(Context, Faction);
            const int32 Parent = FactionParent(Faction, Root);
            Headers.Add(Id, {Id, Parent, Faction, true, State && (State->Flags & HeaderHasRep), false});
            Id = Parent;
        }
    };
    for (const auto& Faction : FDbcStore::Get().Factions())
    {
        const auto* State = Reputation(Context, &Faction);
        if (!State || !(State->Flags & Visible)) continue;
        if ((State->Flags & Header) && !(State->Flags & Inactive))
        {
            AddHeaders(Faction.Id);
        }
        else
        {
            const int32 Parent = State->Flags & Inactive ? InactiveGroup : FactionParent(&Faction, OtherGroup);
            AddHeaders(Parent);
            Children.FindOrAdd(Parent).Add({int32(Faction.Id), Parent, &Faction, false, true, false});
        }
    }
    for (auto& Pair : Children)
        Pair.Value.RemoveAll([&](const FFactionRow& Row) { return Row.Parent != InactiveGroup && Headers.Contains(Row.Id); });
    for (const auto& Pair : Headers)
        Children.FindOrAdd(Pair.Value.Parent).Add(Pair.Value);

    auto& View = Panel(*Context);
    const auto Append = [&](const auto& Self, int32 Parent) -> void
    {
        auto* Group = Children.Find(Parent);
        if (!Group) return;
        Group->Sort([](const FFactionRow& A, const FFactionRow& B)
        {
            if (A.bHeader != B.bHeader) return !A.bHeader;
            if (!A.Faction || !B.Faction) return A.Id > B.Id;
            const int32 Compare = A.Faction->Name.Compare(B.Faction->Name, ESearchCase::IgnoreCase);
            return Compare == 0 ? A.Id < B.Id : Compare < 0;
        });
        for (auto Row : *Group)
        {
            const auto* GroupHeader = Headers.Find(Parent);
            Row.bChild = Row.bHeader ? Parent != Root : GroupHeader && GroupHeader->Parent != Root;
            Result.Add(Row);
            if (Row.bHeader && (bIncludeCollapsed || !View.Collapsed.Contains(Row.Id)))
                Self(Self, Row.Id);
        }
    };
    Append(Append, Root);
    return Result;
}

FFactionRow Row(FWowLuaContext* Context, int32 Index)
{
    const auto List = Rows(Context);
    return Index > 0 && List.IsValidIndex(Index - 1) ? List[Index - 1] : FFactionRow{};
}

void PushFlag(lua_State* L, bool bEnabled)
{
    if (bEnabled) lua_pushinteger(L, 1);
    else lua_pushnil(L);
}

void PushStanding(lua_State* L, int32 Value, bool bHasRep)
{
    static constexpr int32 Thresholds[] = {-42000, -6000, -3000, 0, 3000, 9000, 21000, 42000, 43000};
    int32 Rank = 0;
    while (bHasRep && Rank < 7 && Value >= Thresholds[Rank + 1]) ++Rank;
    lua_pushinteger(L, Rank + 1);
    lua_pushinteger(L, bHasRep ? Thresholds[Rank] : 0);
    lua_pushinteger(L, bHasRep ? Thresholds[Rank + 1] : 0);
    lua_pushinteger(L, bHasRep ? Value : 0);
}

void Update(FWowLuaContext* Context)
{
    if (Context && Context->EventSystem) Context->EventSystem->FireEvent(TEXT("UPDATE_FACTION"));
}

int PushFactionInfo(lua_State* L, FWowLuaContext* Context, const FFactionRow& Row)
{
    const auto* State = Reputation(Context, Row.Faction);
    if (Row.Faction)
    {
        lua_pushstring(L, TCHAR_TO_UTF8(*Row.Faction->Name));
        lua_pushstring(L, TCHAR_TO_UTF8(*Row.Faction->Description));
    }
    else if (Row.bHeader)
    {
        lua_getglobal(L, Row.Id == InactiveGroup ? "FACTION_INACTIVE" : "FACTION_OTHER");
        lua_pushliteral(L, "");
    }
    else
    {
        lua_pushnil(L);
        lua_pushnil(L);
    }
    PushStanding(L, Value(Context, Row.Faction), State != nullptr);
    PushFlag(L, State && (State->Flags & AtWar));
    PushFlag(L, State && !(State->Flags & ForcedPeace) && Value(Context, Row.Faction) >= -3000);
    PushFlag(L, Row.bHeader);
    PushFlag(L, Row.bHeader && Context && Panel(*Context).Collapsed.Contains(Row.Id));
    PushFlag(L, Row.bHeader && Row.bHasRep);
    PushFlag(L, State && Watched(Context) == Row.Faction->Index);
    PushFlag(L, Row.bChild);
    // Keep the faction ID extension already exposed by the Unreal API.
    if (Row.Faction) lua_pushinteger(L, Row.Faction->Id); else lua_pushnil(L);
    return 14;
}

int SetHeader(lua_State* L, bool bCollapse, bool bAll)
{
    const int32 Index = bAll ? 0 : luaL_checkinteger(L, 1);
    auto* Context = WowLuaApi::GetContext(L);
    if (!Context) return 0;
    auto& Collapsed = Panel(*Context).Collapsed;
    const auto Target = Row(Context, Index);
    if (Target.bHeader)
    {
        if (bCollapse) Collapsed.Add(Target.Id); else Collapsed.Remove(Target.Id);
    }
    else
    {
        Collapsed.Reset();
        if (bCollapse)
            for (const auto& Candidate : Rows(Context, true)) if (Candidate.bHeader) Collapsed.Add(Candidate.Id);
    }
    Update(Context);
    return 0;
}

void SubmitFactionFlag(FWowLuaContext* Context, uint32 Opcode, uint32 Index, bool bSet)
{
    TArray<uint8> Data;
    Data.Append(reinterpret_cast<const uint8*>(&Index), sizeof(Index));
    Data.Add(bSet ? 1 : 0);
    Context->ConnectionManager->SendRawPacket(Opcode, Data);
}

int SetFactionInactive(lua_State* L, bool bInactive)
{
    const int32 Index = luaL_checkinteger(L, 1);
    auto* Context = WowLuaApi::GetContext(L);
    const auto Target = Row(Context, Index);
    const auto* Current = Reputation(Context, Target.Faction);
    if (!Current || Target.bHeader || ((Current->Flags & Inactive) != 0) == bInactive) return 0;
    auto& State = Context->ConnectionManager->PacketHandler.Reputations[Target.Faction->Index];
    SubmitFactionFlag(Context, 0x0317, Target.Faction->Index, bInactive);
    if (bInactive) State.Flags |= Inactive;
    else State.Flags &= ~Inactive;
    Update(Context);
    return 0;
}
}

void WowLuaApi::RegisterReputationApi(lua_State* L)
{
    Register(L, "GetNumFactions", [](lua_State* State) -> int {
        lua_pushinteger(State, Rows(GetContext(State)).Num());
        return 1;
    });
    Register(L, "GetFactionInfo", [](lua_State* State) -> int {
        auto* Context = GetContext(State);
        return PushFactionInfo(State, Context, Row(Context, luaL_checkinteger(State, 1)));
    });
    Register(L, "GetFactionInfoByID", [](lua_State* State) -> int {
        const int32 Id = luaL_checkinteger(State, 1);
        auto* Context = GetContext(State);
        const auto List = Rows(Context, true);
        if (const auto* Found = List.FindByPredicate([Id](const auto& Candidate) { return Candidate.Id == Id; }))
            return PushFactionInfo(State, Context, *Found);
        return PushFactionInfo(State, Context, {Id, Root, Id > 0 ? FindFaction(Id) : nullptr});
    });
    Register(L, "CollapseFactionHeader", [](lua_State* State) -> int { return SetHeader(State, true, false); });
    Register(L, "ExpandFactionHeader", [](lua_State* State) -> int { return SetHeader(State, false, false); });
    Register(L, "CollapseAllFactionHeaders", [](lua_State* State) -> int { return SetHeader(State, true, true); });
    Register(L, "ExpandAllFactionHeaders", [](lua_State* State) -> int { return SetHeader(State, false, true); });
    Register(L, "SetSelectedFaction", [](lua_State* State) -> int {
        const int32 Index = luaL_checkinteger(State, 1);
        auto* Context = GetContext(State);
        if (!Context) return 0;
        const auto Target = Row(Context, Index);
        auto& Selected = Panel(*Context).SelectedId;
        if (Target.Faction || Target.bHeader) Selected = Target.Id;
        else Selected.Reset();
        return 0;
    });
    Register(L, "GetSelectedFaction", [](lua_State* State) -> int {
        auto* Context = GetContext(State);
        const auto List = Rows(Context);
        const auto Selected = Context ? Panel(*Context).SelectedId : TOptional<int32>{};
        const int32 Index = Selected ? List.IndexOfByPredicate([&](const auto& Candidate) { return Candidate.Id == *Selected; }) : INDEX_NONE;
        lua_pushinteger(State, Index + 1);
        return 1;
    });
    Register(L, "GetWatchedFactionInfo", [](lua_State* State) -> int {
        auto* Context = GetContext(State);
        const int32 Index = Watched(Context);
        const auto* Faction = Index >= 0 ? FDbcStore::Get().Factions().FindByPredicate([Index](const auto& Candidate) { return Candidate.Index == Index; }) : nullptr;
        if (Reputation(Context, Faction))
        {
            lua_pushstring(State, TCHAR_TO_UTF8(*Faction->Name));
            PushStanding(State, Value(Context, Faction), true);
        }
        else
        {
            lua_pushnil(State);
            for (int32 Arg = 0; Arg < 4; ++Arg) lua_pushinteger(State, 0);
        }
        return 5;
    });
    Register(L, "SetWatchedFactionIndex", [](lua_State* State) -> int {
        const int32 Index = luaL_checkinteger(State, 1);
        auto* Context = GetContext(State);
        if (!Player(Context) || !Context->ConnectionManager) return 0;
        const auto Target = Row(Context, Index);
        if (Index != 0 && (!Target.bHasRep || !Reputation(Context, Target.Faction))) return 0;
        const int32 RepIndex = Target.Faction ? Target.Faction->Index : -1;
        if (RepIndex == Watched(Context)) return 0;
        TArray<uint8> Data;
        Data.Append(reinterpret_cast<const uint8*>(&RepIndex), sizeof(RepIndex));
        Context->ConnectionManager->SendRawPacket(0x0318, Data);
        return 0;
    });
    Register(L, "IsFactionInactive", [](lua_State* State) -> int {
        auto* Context = GetContext(State);
        const auto Target = Row(Context, luaL_checkinteger(State, 1));
        const auto* Value = Reputation(Context, Target.Faction);
        PushFlag(State, Value && (Value->Flags & Inactive));
        return 1;
    });
    Register(L, "SetFactionInactive", [](lua_State* State) -> int { return SetFactionInactive(State, true); });
    Register(L, "SetFactionActive", [](lua_State* State) -> int { return SetFactionInactive(State, false); });
    Register(L, "FactionToggleAtWar", [](lua_State* State) -> int {
        auto* Context = GetContext(State);
        const auto Target = Row(Context, luaL_checkinteger(State, 1));
        const auto* Current = Reputation(Context, Target.Faction);
        if (!Current || Target.bHeader || (Current->Flags & ForcedPeace) || Value(Context, Target.Faction) < -3000) return 0;
        const bool bAtWar = (Current->Flags & AtWar) != 0;
        if (bAtWar && (Player(Context)->GetField(UnitField::FLAGS) & 0x00080000))
        {
            if (Context->EventSystem) Context->EventSystem->FireEventTyped(TEXT("UI_ERROR_MESSAGE"), [](lua_State* S) {
                lua_getglobal(S, "ERR_NOT_IN_COMBAT");
                return 1;
            });
            return 0;
        }
        SubmitFactionFlag(Context, 0x0125, Target.Faction->Index, !bAtWar);
        Context->ConnectionManager->PacketHandler.Reputations[Target.Faction->Index].Flags ^= AtWar;
        Update(Context);
        return 0;
    });
}

void WowLuaApi::UpdateWatchedFaction(lua_State* L)
{
    auto* Context = GetContext(L);
    if (!Player(Context)) return;
    auto& View = Panel(*Context);
    const int32 Index = Watched(Context);
    if (View.WatchedIndex && *View.WatchedIndex == Index) return;
    View.WatchedIndex = Index;
    Update(Context);
}
#else
void WowLuaApi::RegisterReputationApi(lua_State*) {}
void WowLuaApi::UpdateWatchedFaction(lua_State*) {}
#endif
