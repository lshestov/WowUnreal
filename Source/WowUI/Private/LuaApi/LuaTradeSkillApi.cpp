#include "LuaApiRegistry.h"
#include "Formats/Dbc/DbcStore.h"
#include "WowCombatLogUi.h"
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
constexpr uint32 FirstAidSkill = 129;
constexpr uint32 CreateItemEffect = 24;
constexpr uint32 OpenTradeSkillEffect = 47;

struct FReagent
{
    uint32 Item = 0, Required = 0, Owned = 0;
    FString Name;
    bool operator==(const FReagent&) const = default;
};

struct FRecipe
{
    uint32 Spell = 0, Item = 0, Yellow = 0, Gray = 0, Available = 0, ItemLevel = 0;
    FString Name, ItemName, Group;
    TArray<FReagent, TInlineAllocator<8>> Reagents;
    bool operator==(const FRecipe&) const = default;
};

struct FRecipeRow
{
    int32 Recipe = INDEX_NONE;
    FString Group;
};

struct FCraftBatch
{
    uint32 Spell = 0, Item = 0, Remaining = 0, FirstNotice = 0;
    double Deadline = 0;
    uint8 Counter = 0;
    bool bCastSucceeded = false;
};
}

struct FWowTradeSkillUiView
{
    uint64 Player = 0;
    uint32 Rank = 0, MaxRank = 0, Selected = 0;
    bool bOnlyMakeable = false, bOnlySkillUps = false;
    int32 MinItemLevel = 0, MaxItemLevel = 0;
    FString Search;
    TSet<FString> CollapsedGroups, HiddenGroups;
    TArray<FString> Groups;
    TArray<FRecipe> Recipes;
    TArray<FRecipeRow> Rows;
    FCraftBatch Batch;
};

namespace
{
FWowTradeSkillUiView* View(lua_State* L)
{
    auto* C = WowLuaApi::GetContext(L);
    return C ? C->TradeSkillUi.Get() : nullptr;
}

void Fire(lua_State* L, const TCHAR* Event)
{
    const auto* C = WowLuaApi::GetContext(L);
    if (C && C->EventSystem) C->EventSystem->FireEvent(Event);
}

void PushText(lua_State* L, const FString& Text)
{
    lua_pushstring(L, TCHAR_TO_UTF8(*Text));
}

void PushFlag(lua_State* L, bool bValue)
{
    if (bValue) lua_pushinteger(L, 1);
    else lua_pushnil(L);
}

const FRecipeRow* Row(lua_State* L, int32 Index)
{
    const auto* V = View(L);
    return V && Index > 0 && V->Rows.IsValidIndex(Index - 1) ? &V->Rows[Index - 1] : nullptr;
}

const FRecipe* Recipe(lua_State* L, int32 Index)
{
    const auto* V = View(L);
    const auto* R = Row(L, Index);
    return R && V->Recipes.IsValidIndex(R->Recipe) ? &V->Recipes[R->Recipe] : nullptr;
}

TPair<int32, int32> RecipeOutputCount(const FSpellDbcEntry& Spell)
{
    const int32 Base = Spell.EffectBasePoints[0];
    const int32 Sides = Spell.EffectDieSides[0];
    return {FMath::Max(1, Base + FMath::Min(1, Sides)), FMath::Max(1, Base + FMath::Max(1, Sides))};
}

const FReagent* Reagent(lua_State* L)
{
    const auto* R = Recipe(L, luaL_checkinteger(L, 1));
    const int32 Index = luaL_checkinteger(L, 2);
    return R && Index > 0 && R->Reagents.IsValidIndex(Index - 1) ? &R->Reagents[Index - 1] : nullptr;
}

int32 FirstRecipe(const FWowTradeSkillUiView* V)
{
    if (!V) return 0;
    return V->Rows.IndexOfByPredicate([](const FRecipeRow& R) { return R.Recipe != INDEX_NONE; }) + 1;
}

uint32 SkillRanks(const FWowPlayerEntity* Player)
{
    if (!Player) return 0;
    for (uint16 Base = PlayerField::SKILL_INFO; Base < PlayerField::SKILL_INFO + 128 * 3; Base += 3)
        if ((Player->GetField(Base) & 0xffffu) == FirstAidSkill) return Player->GetField(Base + 1);
    return 0;
}

const FWowSkillAbility* FirstAidAbility(uint32 Spell)
{
    const auto* Abilities = FDbcStore::Get().SpellBook().Abilities(Spell);
    return Abilities ? Abilities->FindByPredicate([](const FWowSkillAbility& A) { return A.Skill == FirstAidSkill; }) : nullptr;
}

TArray<FRecipe> ReadRecipes(FWowLuaContext& C)
{
    TArray<FRecipe> Recipes;
    TMap<uint32, uint32> Counts;
    for (const auto* Item : C.EntityManager->GetInventoryItems(false))
        Counts.FindOrAdd(Item->Entry) += FMath::Max(1, Item->GetStackCount());

    const auto& Dbc = FDbcStore::Get();
    for (uint32 Id : C.ConnectionManager->PacketHandler.KnownSpells)
    {
        const auto* Ability = FirstAidAbility(Id);
        const auto* Spell = Ability ? Dbc.Spells().GetById(Id) : nullptr;
        if (!Spell || Spell->Effect[0] != CreateItemEffect || !Spell->EffectItemType[0]) continue;

        auto& R = Recipes.AddDefaulted_GetRef();
        R.Spell = Id;
        R.Item = Spell->EffectItemType[0];
        R.Name = Spell->SpellName;
        R.Yellow = Ability->TrivialRankLow;
        R.Gray = Ability->TrivialRankHigh;
        R.Available = MAX_uint32;
        if (const auto* Item = WowLuaApi::QueryItemTemplate(&C, R.Item))
        {
            R.ItemName = Item->Name;
            R.ItemLevel = Item->ItemLevel;
        }
        // Layout uses client data so item-query replies cannot move recipe rows.
        if (const auto* Model = Dbc.ItemUi().ItemModel(R.Item))
            if (const auto* Name = Dbc.ItemUi().SubclassName(Model->Class, Model->Subclass)) R.Group = *Name;
        if (R.Group.IsEmpty())
            if (const auto* Skill = Dbc.SpellBook().Skill(FirstAidSkill)) R.Group = Skill->Name;

        for (int32 Slot = 0; Slot < UE_ARRAY_COUNT(Spell->Reagent); ++Slot)
        {
            const int32 ReagentId = Spell->Reagent[Slot];
            const uint32 Required = Spell->ReagentCount[Slot];
            if (ReagentId <= 0 || !Required) continue;
            auto& Input = R.Reagents.AddDefaulted_GetRef();
            Input.Item = uint32(ReagentId);
            Input.Required = Required;
            Input.Owned = Counts.FindRef(Input.Item);
            if (const auto* Item = WowLuaApi::QueryItemTemplate(&C, Input.Item)) Input.Name = Item->Name;
            R.Available = FMath::Min(R.Available, Input.Owned / Required);
        }
    }

    Recipes.Sort([](const FRecipe& A, const FRecipe& B)
    {
        if (A.Group != B.Group) return A.Group < B.Group;
        if (A.Yellow != B.Yellow) return A.Yellow > B.Yellow;
        return A.Spell < B.Spell;
    });
    return Recipes;
}

void RebuildRows(FWowTradeSkillUiView& V)
{
    V.Rows.Reset();
    V.Groups.Reset();
    for (int32 Index = 0; Index < V.Recipes.Num(); ++Index)
    {
        const auto& R = V.Recipes[Index];
        V.Groups.AddUnique(R.Group);
        if (V.HiddenGroups.Contains(R.Group) || (!V.Search.IsEmpty() && !R.Name.Contains(V.Search) && !R.ItemName.Contains(V.Search))
            || (V.bOnlyMakeable && R.Available == 0) || (V.bOnlySkillUps && (V.Rank >= R.Gray || V.Rank >= V.MaxRank))
            || R.ItemLevel < uint32(V.MinItemLevel) || (V.MaxItemLevel > 0 && R.ItemLevel > uint32(V.MaxItemLevel))) continue;
        if (V.Rows.IsEmpty() || V.Rows.Last().Group != R.Group) V.Rows.Add({INDEX_NONE, R.Group});
        if (!V.CollapsedGroups.Contains(R.Group)) V.Rows.Add({Index, R.Group});
    }
}

void FilterChanged(lua_State* L, FWowTradeSkillUiView& V)
{
    RebuildRows(V);
    Fire(L, TEXT("TRADE_SKILL_FILTER_UPDATE"));
}

bool Refresh(FWowLuaContext& C, FWowTradeSkillUiView& V, uint32 Ranks)
{
    auto Recipes = ReadRecipes(C);
    if (V.Recipes == Recipes && V.Rank == (Ranks & 0xffffu) && V.MaxRank == (Ranks >> 16)) return false;
    V.Rank = Ranks & 0xffffu;
    V.MaxRank = Ranks >> 16;
    V.Recipes = MoveTemp(Recipes);
    RebuildRows(V);
    return true;
}

void Stop(lua_State* L, FWowTradeSkillUiView& V)
{
    if (!V.Batch.Spell) return;
    V.Batch = {};
    Fire(L, TEXT("UPDATE_TRADESKILL_RECAST"));
}

void Close(lua_State* L)
{
    auto* C = WowLuaApi::GetContext(L);
    if (!C || !C->TradeSkillUi) return;
    C->TradeSkillUi.Reset();
    Fire(L, TEXT("TRADE_SKILL_CLOSE"));
}

bool CastNext(FWowLuaContext& C, FWowTradeSkillUiView& V, const FRecipe& R, uint32 Count)
{
    if (!Count || !R.Available) return false;
    const auto& Packets = C.ConnectionManager->PacketHandler;
    const auto* Spell = FDbcStore::Get().Spells().GetById(R.Spell);
    const float CastSeconds = FDbcStore::Get().Spells().CastTime(Spell->CastingTimeIndex);
    V.Batch = {R.Spell, R.Item, Count, Packets.NextLootNotification,
        FPlatformTime::Seconds() + FMath::Max(0.f, CastSeconds) + 10.};
    // The local spell-sent Lua event can close the window or stop repeats.
    const auto Counter = C.ConnectionManager->SendTradeSkillCast(R.Spell);
    if (!Counter.IsSet()) { V.Batch = {}; return false; }
    if (!V.Batch.Spell || C.TradeSkillUi.Get() != &V) return false;
    V.Batch.Counter = Counter.GetValue();
    return true;
}

const char* Difficulty(const FWowTradeSkillUiView& V, const FRecipe& R)
{
    if (V.Rank < R.Yellow) return "optimal";
    if (V.Rank < (R.Yellow + R.Gray) / 2) return "medium";
    if (V.Rank < R.Gray) return "easy";
    return "trivial";
}

int ToggleGroups(lua_State* L, bool bExpand)
{
    const int32 Index = luaL_checkinteger(L, 1);
    auto* V = View(L);
    if (!V) return 0;
    if (Index == 0)
    {
        V->CollapsedGroups.Reset();
        if (!bExpand) for (const auto& Group : V->Groups) V->CollapsedGroups.Add(Group);
    }
    else if (const auto* R = Row(L, Index); R && R->Recipe == INDEX_NONE)
    {
        if (bExpand) V->CollapsedGroups.Remove(R->Group);
        else V->CollapsedGroups.Add(R->Group);
    }
    else return 0;
    FilterChanged(L, *V);
    return 0;
}

int PushLink(lua_State* L, uint32 Id)
{
    auto* C = WowLuaApi::GetContext(L);
    if (Id && WowLuaApi::QueryItemTemplate(C, Id)) PushText(L, WowLuaApi::ItemLinkForUi(C, Id));
    else lua_pushnil(L);
    return 1;
}
}

bool WowLuaApi::TryOpenTradeSkill(lua_State* L, uint32 Id)
{
    const auto* Spell = FDbcStore::Get().Spells().GetById(Id);
    if (!Spell || Spell->Effect[0] != OpenTradeSkillEffect || !FirstAidAbility(Id)) return false;
    auto* C = GetContext(L);
    const auto* Player = C && C->EntityManager ? C->EntityManager->GetLocalPlayer() : nullptr;
    const uint32 Ranks = SkillRanks(Player);
    if (!Ranks || !C->ConnectionManager || !C->ConnectionManager->PacketHandler.KnownSpells.Contains(Id)) return true;
    if (C->TradeSkillUi && C->TradeSkillUi->Player == Player->Guid)
    {
        Close(L);
        return true;
    }
    C->TradeSkillUi = MakeShared<FWowTradeSkillUiView>();
    C->TradeSkillUi->Player = Player->Guid;
    Refresh(*C, *C->TradeSkillUi, Ranks);
    Fire(L, TEXT("TRADE_SKILL_SHOW"));
    return true;
}

void WowLuaApi::NotifyTradeSkillCast(lua_State* L, uint32 Spell, uint8 Counter, bool bSuccess)
{
    auto* V = View(L);
    if (!V || V->Batch.Spell != Spell || V->Batch.Counter != Counter) return;
    if (bSuccess) V->Batch.bCastSucceeded = true;
    else Stop(L, *V);
}

void WowLuaApi::UpdateTradeSkill(lua_State* L)
{
    auto* C = GetContext(L);
    const auto V = C ? C->TradeSkillUi : nullptr;
    if (!V) return;
    const auto* Player = C->EntityManager->GetLocalPlayer();
    const uint32 Ranks = SkillRanks(Player);
    if (!Ranks || Player->Guid != V->Player)
    {
        Close(L);
        return;
    }

    const bool bUpdated = Refresh(*C, *V, Ranks);
    auto& Batch = V->Batch;
    if (Batch.Spell)
    {
        const auto& Packets = C->ConnectionManager->PacketHandler;
        const bool bProductReceived = Batch.bCastSucceeded && Packets.LootNotifications.ContainsByPredicate([&](const FWowLootNotification& Notice)
        {
            return int32(Notice.Sequence - Batch.FirstNotice) >= 0 && Notice.Created && Notice.Player == V->Player && Notice.Item == Batch.Item;
        });
        if (bProductReceived)
        {
            const auto* R = V->Recipes.FindByPredicate([&](const FRecipe& Entry) { return Entry.Spell == Batch.Spell; });
            if (!R || !CastNext(*C, *V, *R, Batch.Remaining - 1)) Stop(L, *V);
            else Fire(L, TEXT("UPDATE_TRADESKILL_RECAST"));
        }
        else if (FPlatformTime::Seconds() >= Batch.Deadline) Stop(L, *V);
    }
    if (bUpdated && C->TradeSkillUi == V) Fire(L, TEXT("TRADE_SKILL_UPDATE"));
}

int WowLuaApi::SetTradeSkillItemTooltip(lua_State* L, int64 Handle)
{
    const auto* Context = GetContext(L);
    auto* Frames = Context ? Context->FrameManager : nullptr;
    const auto* Def = Frames ? Frames->GetFrameDef(Handle) : nullptr;
    if (!Def || Def->Type != EWowFrameType::GameTooltip) return luaL_argerror(L, 1, "GameTooltip expected");

    const char* Error = "Invalid trade skill item in SetTradeSkillItem(index [,reagent])";
    const lua_Integer Index = lua_tointeger(L, 2);
    const auto* R = lua_isnumber(L, 2) && Index > 0 && Index <= MAX_int32 ? Recipe(L, int32(Index)) : nullptr;
    const auto* Spell = R ? FDbcStore::Get().Spells().GetById(R->Spell) : nullptr;
    if (!Spell) return luaL_error(L, "%s", Error);

    if (lua_isnumber(L, 3))
    {
        const lua_Integer ReagentIndex = lua_tointeger(L, 3);
        if (ReagentIndex <= 0 || ReagentIndex > UE_ARRAY_COUNT(Spell->Reagent)) return luaL_error(L, "%s", Error);
        int32 Ordinal = 0;
        for (int32 Slot = 0; Slot < UE_ARRAY_COUNT(Spell->Reagent); ++Slot)
        {
            if (Spell->Reagent[Slot] <= 0 || ++Ordinal != ReagentIndex) continue;
            const int32 Count = int32(Spell->ReagentCount[Slot]);
            ShowProfessionItemTooltip(L, Handle, Spell->Reagent[Slot], Count, Count);
            return 0;
        }
        return luaL_error(L, "%s", Error);
    }

    constexpr uint32 CreateRandomItemEffect = 59;
    constexpr uint32 CreateItem2Effect = 157;
    const uint32 Kind = Spell->Effect[0];
    if (Spell->EffectItemType[0] && (Kind == CreateItemEffect || Kind == CreateRandomItemEffect || Kind == CreateItem2Effect))
    {
        const auto Count = RecipeOutputCount(*Spell);
        ShowProfessionItemTooltip(L, Handle, Spell->EffectItemType[0], Count.Key, Count.Value, Kind == CreateItemEffect);
    }
    else
    {
        const auto* Player = Context->EntityManager ? Context->EntityManager->GetLocalPlayer() : nullptr;
        Frames->TooltipSetSpell(Handle, Spell->ID, Player ? Player->GetLevel() : 1,
            false, nullptr, ETooltipSpellStyle::WithoutRank);
    }
    return 0;
}

void WowLuaApi::RegisterTradeSkillApi(lua_State* L)
{
    lua_register(L, "CloseTradeSkill", [](lua_State* S) { Close(S); return 0; });
    lua_register(L, "GetTradeSkillLine", [](lua_State* S)
    {
        const auto* V = View(S);
        const auto* Skill = V ? FDbcStore::Get().SpellBook().Skill(FirstAidSkill) : nullptr;
        if (Skill) PushText(S, Skill->Name);
        else lua_getglobal(S, "UNKNOWN");
        lua_pushinteger(S, V ? V->Rank : 0);
        lua_pushinteger(S, V ? V->MaxRank : 0);
        return 3;
    });
    lua_register(L, "GetNumTradeSkills", [](lua_State* S) { const auto* V = View(S); lua_pushinteger(S, V ? V->Rows.Num() : 0); return 1; });
    lua_register(L, "GetFirstTradeSkill", [](lua_State* S) { lua_pushinteger(S, FirstRecipe(View(S))); return 1; });
    lua_register(L, "GetTradeSkillInfo", [](lua_State* S)
    {
        const int32 Index = luaL_checkinteger(S, 1);
        const auto* V = View(S);
        const auto* R = Recipe(S, Index);
        const auto* Entry = Row(S, Index);
        if (R)
        {
            PushText(S, R->Name);
            lua_pushstring(S, Difficulty(*V, *R));
        }
        else if (Entry)
        {
            PushText(S, Entry->Group);
            lua_pushliteral(S, "header");
        }
        else
        {
            lua_pushnil(S);
            lua_pushnil(S);
        }
        lua_pushinteger(S, R ? R->Available : 0);
        PushFlag(S, !R && Entry && !V->CollapsedGroups.Contains(Entry->Group));
        lua_pushnil(S); // First aid recipes use the default craft verb.
        return 5;
    });
    lua_register(L, "SelectTradeSkill", [](lua_State* S)
    {
        const auto* R = Recipe(S, luaL_checkinteger(S, 1));
        if (auto* V = View(S)) V->Selected = R ? R->Spell : 0;
        return 0;
    });
    lua_register(L, "GetTradeSkillSelectionIndex", [](lua_State* S)
    {
        const auto* V = View(S);
        const int32 Index = V ? V->Rows.IndexOfByPredicate([&](const FRecipeRow& R)
        { return R.Recipe != INDEX_NONE && V->Recipes[R.Recipe].Spell == V->Selected; }) + 1 : 0;
        lua_pushinteger(S, Index);
        return 1;
    });
    lua_register(L, "GetTradeSkillIcon", [](lua_State* S)
    {
        if (const auto* R = Recipe(S, luaL_checkinteger(S, 1)))
        {
            const auto* Model = FDbcStore::Get().ItemUi().ItemModel(R->Item);
            PushText(S, Model ? ItemIconForUi(GetContext(S), R->Item, Model->DisplayId) : SpellIconForUi(GetContext(S), R->Spell));
        }
        else lua_pushnil(S);
        return 1;
    });
    lua_register(L, "GetTradeSkillCooldown", [](lua_State* S)
    {
        const auto* R = Recipe(S, luaL_checkinteger(S, 1));
        const auto* C = GetContext(S);
        const auto* Time = R ? C->ConnectionManager->PacketHandler.GetActiveSpellCooldown(R->Spell, false) : nullptr;
        if (Time) lua_pushnumber(S, FMath::Max(0., Time->Start + Time->Duration - FPlatformTime::Seconds()));
        else lua_pushnil(S);
        return 1;
    });
    lua_register(L, "GetTradeSkillNumMade", [](lua_State* S)
    {
        const auto* R = Recipe(S, luaL_checkinteger(S, 1));
        const auto* Spell = R ? FDbcStore::Get().Spells().GetById(R->Spell) : nullptr;
        if (!Spell) return 0;
        const auto Count = RecipeOutputCount(*Spell);
        lua_pushinteger(S, Count.Key);
        lua_pushinteger(S, Count.Value);
        return 2;
    });
    lua_register(L, "GetTradeSkillItemLink", [](lua_State* S) { const auto* R = Recipe(S, luaL_checkinteger(S, 1)); return PushLink(S, R ? R->Item : 0); });
    lua_register(L, "GetTradeSkillNumReagents", [](lua_State* S)
    { const auto* R = Recipe(S, luaL_checkinteger(S, 1)); lua_pushinteger(S, R ? R->Reagents.Num() : 0); return 1; });
    lua_register(L, "GetTradeSkillReagentInfo", [](lua_State* S)
    {
        const auto* Input = Reagent(S);
        if (!Input) return 0;
        // Read names from the same cache as reagent links. The snapshot still
        // tracks changes so the open frame receives TRADE_SKILL_UPDATE.
        auto* C = GetContext(S);
        const auto* Item = QueryItemTemplate(C, Input->Item);
        if (Item && !Item->Name.IsEmpty()) PushText(S, Item->Name);
        else lua_pushnil(S);
        const auto* Model = FDbcStore::Get().ItemUi().ItemModel(Input->Item);
        PushText(S, ItemIconForUi(C, Input->Item, Model ? Model->DisplayId : 0));
        lua_pushinteger(S, Input->Required);
        lua_pushinteger(S, Input->Owned);
        return 4;
    });
    lua_register(L, "GetTradeSkillReagentItemLink", [](lua_State* S) { const auto* Input = Reagent(S); return PushLink(S, Input ? Input->Item : 0); });
    lua_register(L, "GetTradeSkillTools", [](lua_State*) { return 0; });
    lua_register(L, "GetTradeSkillDescription", [](lua_State* S)
    {
        const auto* R = Recipe(S, luaL_checkinteger(S, 1));
        const FString Description = R ? FDbcStore::Get().Spells().Description(R->Spell) : FString();
        if (Description.IsEmpty()) lua_pushnil(S);
        else PushText(S, Description);
        return 1;
    });
    lua_register(L, "SetTradeSkillItemNameFilter", [](lua_State* S)
    {
        if (auto* V = View(S))
        {
            const FString Search(UTF8_TO_TCHAR(luaL_optstring(S, 1, "")));
            if (V->Search != Search) { V->Search = Search; FilterChanged(S, *V); }
        }
        return 0;
    });
    lua_register(L, "GetTradeSkillItemNameFilter", [](lua_State* S)
    { if (const auto* V = View(S)) PushText(S, V->Search); else lua_pushnil(S); return 1; });
    lua_register(L, "SetTradeSkillItemLevelFilter", [](lua_State* S)
    {
        if (auto* V = View(S))
        {
            const int32 Min = FMath::Max(0, int32(luaL_optinteger(S, 1, 0)));
            const int32 Max = FMath::Max(0, int32(luaL_optinteger(S, 2, 0)));
            if (V->MinItemLevel != Min || V->MaxItemLevel != Max)
            {
                V->MinItemLevel = Min;
                V->MaxItemLevel = Max;
                FilterChanged(S, *V);
            }
        }
        return 0;
    });
    lua_register(L, "GetTradeSkillItemLevelFilter", [](lua_State* S)
    {
        const auto* V = View(S);
        lua_pushinteger(S, V ? V->MinItemLevel : 0);
        lua_pushinteger(S, V ? V->MaxItemLevel : 0);
        return 2;
    });
    lua_register(L, "GetTradeSkillSubClasses", [](lua_State* S)
    {
        const auto* V = View(S);
        if (!V || !lua_checkstack(S, V->Groups.Num())) return 0;
        for (const auto& Group : V->Groups) PushText(S, Group);
        return V->Groups.Num();
    });
    lua_register(L, "SetTradeSkillSubClassFilter", [](lua_State* S)
    {
        auto* V = View(S);
        const int32 Index = luaL_checkinteger(S, 1);
        if (!V || Index < 0 || Index > V->Groups.Num()) return 0;
        if (Index == 0) V->HiddenGroups.Reset();
        else
        {
            const bool bShow = luaL_checkinteger(S, 2) != 0;
            if (bShow && luaL_optinteger(S, 3, 0))
                for (const auto& Group : V->Groups) V->HiddenGroups.Add(Group);
            if (bShow) V->HiddenGroups.Remove(V->Groups[Index - 1]);
            else V->HiddenGroups.Add(V->Groups[Index - 1]);
        }
        FilterChanged(S, *V);
        return 0;
    });
    lua_register(L, "GetTradeSkillSubClassFilter", [](lua_State* S)
    {
        const auto* V = View(S);
        const int32 Index = luaL_checkinteger(S, 1);
        PushFlag(S, V && (Index == 0 ? V->HiddenGroups.IsEmpty()
            : Index > 0 && V->Groups.IsValidIndex(Index - 1) && !V->HiddenGroups.Contains(V->Groups[Index - 1])));
        return 1;
    });
    // First aid produces consumables and has no equipment slots to filter.
    lua_register(L, "GetTradeSkillInvSlots", [](lua_State*) { return 0; });
    lua_register(L, "SetTradeSkillInvSlotFilter", [](lua_State*) { return 0; });
    lua_register(L, "GetTradeSkillInvSlotFilter", [](lua_State* S) { PushFlag(S, luaL_checkinteger(S, 1) == 0); return 1; });
    lua_register(L, "CollapseTradeSkillSubClass", [](lua_State* S) { return ToggleGroups(S, false); });
    lua_register(L, "ExpandTradeSkillSubClass", [](lua_State* S) { return ToggleGroups(S, true); });
    lua_register(L, "TradeSkillOnlyShowMakeable", [](lua_State* S)
    {
        if (auto* V = View(S))
        {
            const bool bEnabled = lua_isnumber(S, 1) ? lua_tonumber(S, 1) != 0 : lua_toboolean(S, 1) != 0;
            if (V->bOnlyMakeable != bEnabled) { V->bOnlyMakeable = bEnabled; FilterChanged(S, *V); }
        }
        return 0;
    });
    lua_register(L, "TradeSkillOnlyShowSkillUps", [](lua_State* S)
    {
        if (auto* V = View(S))
        {
            const bool bEnabled = lua_isnumber(S, 1) ? lua_tonumber(S, 1) != 0 : lua_toboolean(S, 1) != 0;
            if (V->bOnlySkillUps != bEnabled) { V->bOnlySkillUps = bEnabled; FilterChanged(S, *V); }
        }
        return 0;
    });
    lua_register(L, "GetTradeskillRepeatCount", [](lua_State* S)
    { const auto* V = View(S); lua_pushinteger(S, V && V->Batch.Spell ? V->Batch.Remaining : 1); return 1; });
    lua_register(L, "StopTradeSkillRepeat", [](lua_State* S)
    {
        if (auto* V = View(S); V && V->Batch.Remaining > 1)
        {
            // An acknowledged craft still needs its inventory result after repeats are stopped.
            V->Batch.Remaining = 1;
            Fire(S, TEXT("UPDATE_TRADESKILL_RECAST"));
        }
        return 0;
    });
    lua_register(L, "DoTradeSkill", [](lua_State* S)
    {
        auto* C = GetContext(S);
        const auto V = C ? C->TradeSkillUi : nullptr;
        const auto* Selected = Recipe(S, luaL_checkinteger(S, 1));
        const lua_Integer Count = luaL_optinteger(S, 2, 1);
        if (!Selected || Count <= 0 || V->Batch.Spell) return 0;
        const uint32 Spell = Selected->Spell;
        const uint32 Ranks = SkillRanks(C->EntityManager->GetLocalPlayer());
        if (!Ranks) return 0;
        const bool bUpdated = Refresh(*C, *V, Ranks);
        const auto* R = V->Recipes.FindByPredicate([&](const FRecipe& Entry) { return Entry.Spell == Spell; });
        if (R && R->Available && CastNext(*C, *V, *R, uint32(FMath::Min<lua_Integer>(Count, R->Available))))
            Fire(S, TEXT("UPDATE_TRADESKILL_RECAST"));
        else if (R && !R->Available)
        {
            const auto* Missing = R->Reagents.FindByPredicate([](const FReagent& Input)
            {
                return Input.Owned < Input.Required;
            });
            FWowCombatLogUi::ShowMissingReagentError(S, Missing ? Missing->Name : FString());
        }
        if (bUpdated && C->TradeSkillUi == V) Fire(S, TEXT("TRADE_SKILL_UPDATE"));
        return 0;
    });
    lua_register(L, "GetTradeSkillRecipeLink", [](lua_State* S)
    {
        const auto* R = Recipe(S, luaL_checkinteger(S, 1));
        if (R) PushText(S, FString::Printf(TEXT("|cffffd000|Henchant:%u|h[%s]|h|r"), R->Spell, *R->Name));
        else lua_pushnil(S);
        return 1;
    });
    lua_register(L, "GetTradeSkillListLink", [](lua_State* S) { lua_pushnil(S); return 1; });
    lua_register(L, "IsTradeSkillLinked", [](lua_State* S) { lua_pushnil(S); return 1; });
}
#else
bool WowLuaApi::TryOpenTradeSkill(lua_State*, uint32) { return false; }
void WowLuaApi::NotifyTradeSkillCast(lua_State*, uint32, uint8, bool) {}
void WowLuaApi::UpdateTradeSkill(lua_State*) {}
int WowLuaApi::SetTradeSkillItemTooltip(lua_State*, int64) { return 0; }
void WowLuaApi::RegisterTradeSkillApi(lua_State*) {}
#endif
