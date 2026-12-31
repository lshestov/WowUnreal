#include "LuaApiRegistry.h"
#include "Formats/Dbc/DbcStore.h"
#include "WowCombatLogUi.h"
#include "WowCombatLog.h"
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
constexpr uint32 TradeSpellAttribute = 0x20;
constexpr uint32 CreateRandomItemEffect = 59;
constexpr uint32 CreateItem2Effect = 157;
constexpr uint32 CreateItemEffect = 24;
constexpr uint32 OpenTradeSkillEffect = 47;
constexpr TCHAR LinkAlphabet[] = TEXT("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/");
constexpr int32 TradeLinkBufferSize = 256;
constexpr uint64 PlayerGuidMask = 0x0000FFFFFFFFFFFFull;

struct FReagent
{
    uint32 Item = 0, Required = 0, Owned = 0;
    FString Name;
    bool operator==(const FReagent&) const = default;
};

struct FRecipeTool
{
    FString Name;
    bool bAvailable = false;
    bool operator==(const FRecipeTool&) const = default;
};

struct FRecipe
{
    uint32 Spell = 0, Item = 0, Yellow = 0, Gray = 0, Available = 0;
    TOptional<uint32> RequiredLevel;
    uint32 Slots = 0;
    bool bCreatesItem = false;
    uint32 MissingTool = 0, MissingCategory = 0;
    FString Name, ItemName, Group;
    TArray<FRecipeTool> Tools;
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
    uint64 LinkedOwner = 0;
    uint32 Opener = 0, Skill = 0, Rank = 0, MaxRank = 0, Selected = 0;
    uint32 DisplaySlots = 0, SlotFilter = MAX_uint32, TargetingSpell = 0;
    TSet<uint32> KnownSpells;
    TMap<uint32, int32> LinkedOrdinals;
    TMap<uint32, uint32> Counts;
    int32 TemplateCount = 0;
    bool bOnlyMakeable = false, bOnlySkillUps = false;
    int32 MinItemLevel = 0, MaxItemLevel = 0;
    FString Search;
    FString LinkedOwnerName;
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

TPair<int32, int32> RecipeOutputCount(const FRecipe& R, const FSpellDbcEntry& Spell)
{
    if (!R.Item) return {1, 1};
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

uint32 SkillRanks(const FWowPlayerEntity* Player, uint32 Skill)
{
    if (!Player) return 0;
    for (uint16 Base = PlayerField::SKILL_INFO; Base < PlayerField::SKILL_INFO + 128 * 3; Base += 3)
        if ((Player->GetField(Base) & 0xffffu) == Skill) return Player->GetField(Base + 1);
    return 0;
}

bool MatchesPlayer(const FWowSkillAbility& Ability, const FWowPlayerEntity& Player)
{
    const auto Matches = [](uint32 Mask, uint8 Id)
    {
        return !Mask || (Id > 0 && Id <= 32 && (Mask & (1u << (Id - 1))));
    };
    return Matches(Ability.RaceMask, Player.GetRaceId()) && Matches(Ability.ClassMask, Player.GetClassId());
}

const FWowSkillAbility* ProfessionAbility(uint32 Spell, const FWowPlayerEntity& Player, uint32 Skill = 0)
{
    const auto* Abilities = FDbcStore::Get().SpellBook().Abilities(Spell);
    return Abilities ? Abilities->FindByPredicate([&](const FWowSkillAbility& A)
    {
        return (!Skill || A.Skill == Skill) && MatchesPlayer(A, Player);
    }) : nullptr;
}

bool ReadLinkNumber(const FString& Field, uint32 Radix, uint64 Limit, uint64& Value)
{
    Value = 0;
    if (Field.IsEmpty()) return false;
    for (const TCHAR Char : Field)
    {
        const TCHAR Upper = FChar::ToUpper(Char);
        int32 Digit = -1;
        if (Upper >= '0' && Upper <= '9') Digit = Upper - '0';
        else if (Upper >= 'A' && Upper <= 'F') Digit = Upper - 'A' + 10;
        if (Digit < 0 || uint32(Digit) >= Radix || Value > (Limit - uint32(Digit)) / Radix) return false;
        Value = Value * Radix + uint32(Digit);
    }
    return true;
}

FString TradeOwnerName(const FWowLuaContext& C, uint64 Guid)
{
    const auto& Packets = C.ConnectionManager->PacketHandler;
    if (const auto* Name = Packets.PlayerNameCache.Find(Guid)) return *Name;
    return Guid == C.EntityManager->LocalPlayerGuid ? C.ConnectionManager->GetCharacterName() : FString();
}

// The dropdown lists slot names, not inventory types. Paired rings, trinkets
// and bag slots each have a single entry. Weapons can occupy either hand.
constexpr const char* ProfessionSlots[] = {
    "HEADSLOT", "NECKSLOT", "SHOULDERSLOT", "SHIRTSLOT", "CHESTSLOT", "WAISTSLOT",
    "LEGSSLOT", "FEETSLOT", "WRISTSLOT", "HANDSSLOT", "FINGER0SLOT", "FINGER1SLOT",
    "TRINKET0SLOT", "TRINKET1SLOT", "BACKSLOT", "MAINHANDSLOT", "SECONDARYHANDSLOT",
    "RANGEDSLOT", "TABARDSLOT", "BAGSLOT", "BAGSLOT", "BAGSLOT", "BAGSLOT",
    "ENCHSLOT_WEAPON", "ENCHSLOT_2HWEAPON", "SHIELDSLOT", "NONEQUIPSLOT"
};

uint32 ProfessionSlotMask(const FSpellDbcEntry& Spell, const FItemUiDbc::FItemModel* Product)
{
    constexpr uint32 Other = 1u << 26;
    constexpr uint32 Hands = (1u << 15) | (1u << 16);
    constexpr uint32 SlotByType[] = {
        Other, 1, 2, 4, 8, 16, 32, 64, 128, 256, 512, 1024, 4096, Hands, 65536,
        131072, 16384, Hands, 524288, 262144, 16, Hands, Hands, 65536, Other,
        131072, 131072, Other, 131072
    };
    if (Product)
        return Product->InventoryType < UE_ARRAY_COUNT(SlotByType) ? SlotByType[Product->InventoryType] : Other;
    if (Spell.EquippedItemClass == 2)
        return Spell.EquippedItemSubClassMask & 1 ? 1u << 23 : 1u << 24;
    if (Spell.EquippedItemClass == 4)
    {
        if (!Spell.EquippedItemInventoryTypeMask && (Spell.EquippedItemSubClassMask & 0x40)) return 1u << 25;
        for (uint32 Type = 0; Type < UE_ARRAY_COUNT(SlotByType); ++Type)
            if (Spell.EquippedItemInventoryTypeMask & (1u << Type)) return SlotByType[Type];
    }
    return Other;
}

uint32 ProfessionSlotAt(uint32 Mask, int32 Index)
{
    for (uint32 Bit = 1; Bit && Index > 0; Bit <<= 1)
        if ((Mask & Bit) && --Index == 0) return Bit;
    return 0;
}

void ReadTools(FWowLuaContext& C, const FSpellDbcEntry& Spell, const TMap<uint32, uint32>& Counts,
    TOptional<TArray<uint32>>& Categories, FRecipe& R)
{
    const auto& Dbc = FDbcStore::Get();
    const auto& Items = Dbc.ItemUi();
    // Focus and area labels describe the station. The realm checks proximity
    // at cast time. Only the carried tools have a missing (red) state.
    if (Spell.RequiresSpellFocus)
        if (const auto* Name = Items.SpellFocusName(Spell.RequiresSpellFocus)) R.Tools.Add({*Name, true});
    if (Spell.RequiredAreaGroupId > 0)
        if (const auto* Name = Dbc.RequiredAreaName(Spell.RequiredAreaGroupId)) R.Tools.Add({*Name, true});
    for (uint32 Id : Spell.TotemItems)
    {
        if (!Id) continue;
        const bool bPresent = Counts.Contains(Id);
        if (!bPresent && !R.MissingTool) R.MissingTool = Id;
        if (const auto* Tool = WowLuaApi::QueryItemTemplate(&C, Id)) R.Tools.Add({Tool->Name, bPresent});
    }
    for (uint32 Id : Spell.RequiredTotemCategories)
    {
        const auto* Name = Id ? Items.TotemCategoryName(Id) : nullptr;
        if (!Name) continue;
        if (!Categories.IsSet())
        {
            Categories.Emplace();
            for (const auto* Item : C.EntityManager->GetInventoryItems(false, false))
                if (const auto* Tool = WowLuaApi::QueryItemTemplate(&C, Item->Entry); Tool && Tool->TotemCategory)
                    Categories->AddUnique(Tool->TotemCategory);
        }
        const bool bPresent = Items.MatchesTotemCategory(Categories.GetValue(), Id);
        if (!bPresent && !R.MissingCategory) R.MissingCategory = Id;
        R.Tools.Add({*Name, bPresent});
    }
}

int32 DifficultyIndex(uint32 Rank, const FRecipe& R)
{
    if (Rank < R.Yellow) return 0;
    if (Rank < (R.Yellow + R.Gray) / 2) return 1;
    return Rank < R.Gray ? 2 : 3;
}

TArray<FRecipe> ReadRecipes(FWowLuaContext& C, const FWowTradeSkillUiView& V)
{
    TArray<FRecipe> Recipes;
    TOptional<TArray<uint32>> Categories;
    const auto& Dbc = FDbcStore::Get();
    const auto* Player = C.EntityManager->GetLocalPlayer();
    const auto* LinkedAbilities = V.LinkedOwner ? Dbc.SpellBook().LinkAbilities(V.Skill) : nullptr;
    const auto& Skill = *Dbc.SpellBook().Skill(V.Skill);
    for (uint32 Id : V.KnownSpells)
    {
        const auto* Spell = Dbc.Spells().GetById(Id);
        if (!Spell || !(Spell->Attributes & TradeSpellAttribute)) continue;
        const int32* Ordinal = V.LinkedOwner ? V.LinkedOrdinals.Find(Id) : nullptr;
        const FWowSkillAbility* Ability = nullptr;
        if (Ordinal && LinkedAbilities && LinkedAbilities->IsValidIndex(*Ordinal)) Ability = &(*LinkedAbilities)[*Ordinal];
        else if (!V.LinkedOwner && Player) Ability = ProfessionAbility(Id, *Player, V.Skill);
        if (!Ability) continue;

        auto& R = Recipes.AddDefaulted_GetRef();
        R.Spell = Id;
        // An enchant may name a vellum product, but normally modifies a
        // selected item in place. It must not wait for a loot notification.
        const uint32 Kind = Spell->Effect[0];
        R.bCreatesItem = Kind == CreateItemEffect || Kind == CreateRandomItemEffect || Kind == CreateItem2Effect;
        R.Item = R.bCreatesItem ? Spell->EffectItemType[0] : 0;
        R.Name = Spell->SpellName;
        R.Gray = Ability->TrivialRankHigh;
        R.Yellow = Ability->TrivialRankLow ? Ability->TrivialRankLow : FMath::Max(25u, R.Gray) - 25;
        R.Available = MAX_uint32;
        if (const auto* Item = WowLuaApi::QueryItemTemplate(&C, R.Item))
        {
            R.ItemName = Item->Name;
            R.RequiredLevel = Item->RequiredLevel;
        }
        // Keep rows stable while item queries are in flight.
        const auto* Model = R.Item ? Dbc.ItemUi().ItemModel(R.Item) : nullptr;
        R.Slots = ProfessionSlotMask(*Spell, Model);
        if (Model)
            if (const auto* Name = Dbc.ItemUi().SubclassName(Model->Class, Model->Subclass)) R.Group = *Name;
        if (R.Group.IsEmpty()) R.Group = !R.Item && !Skill.AlternateVerb.IsEmpty() ? Skill.AlternateVerb : Skill.Name;
        ReadTools(C, *Spell, V.Counts, Categories, R);

        for (int32 Slot = 0; Slot < UE_ARRAY_COUNT(Spell->Reagent); ++Slot)
        {
            const int32 ReagentId = Spell->Reagent[Slot];
            const uint32 Required = Spell->ReagentCount[Slot];
            if (ReagentId <= 0 || !Required) continue;
            auto& Input = R.Reagents.AddDefaulted_GetRef();
            Input.Item = uint32(ReagentId);
            Input.Required = Required;
            Input.Owned = V.Counts.FindRef(Input.Item);
            if (const auto* Item = WowLuaApi::QueryItemTemplate(&C, Input.Item)) Input.Name = Item->Name;
            R.Available = FMath::Min(R.Available, Input.Owned / Required);
        }
    }

    Recipes.Sort([Rank = V.Rank](const FRecipe& A, const FRecipe& B)
    {
        if (A.Group != B.Group) return A.Group < B.Group;
        if (DifficultyIndex(Rank, A) != DifficultyIndex(Rank, B))
            return DifficultyIndex(Rank, A) < DifficultyIndex(Rank, B);
        if (A.Gray != B.Gray) return A.Gray > B.Gray;
        if (A.Name != B.Name) return A.Name < B.Name;
        return A.Spell < B.Spell;
    });
    return Recipes;
}

void RebuildRows(FWowTradeSkillUiView& V)
{
    V.Rows.Reset();
    V.Groups.Reset();
    V.DisplaySlots = 0;
    for (int32 Index = 0; Index < V.Recipes.Num(); ++Index)
    {
        const auto& R = V.Recipes[Index];
        V.Groups.AddUnique(R.Group);
        if (V.HiddenGroups.Contains(R.Group)) continue;
        V.DisplaySlots |= R.Slots;
        if (!(R.Slots & V.SlotFilter) || (V.bOnlyMakeable && R.Available == 0)
            || (V.bOnlySkillUps && (V.Rank >= R.Gray || V.Rank >= V.MaxRank))) continue;
        // The numeric search is the required character level shown on the item.
        // Recipes without item stats remain eligible until the item reply arrives.
        if (R.RequiredLevel.IsSet() && (R.RequiredLevel.GetValue() < uint32(V.MinItemLevel)
            || (V.MaxItemLevel > 0 && R.RequiredLevel.GetValue() > uint32(V.MaxItemLevel)))) continue;
        if (!V.Search.IsEmpty() && !R.Name.Contains(V.Search) && !R.ItemName.Contains(V.Search)
            && !R.Reagents.ContainsByPredicate([&V](const FReagent& Reagent) { return Reagent.Name.Contains(V.Search); }))
            continue;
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
    // This poll runs repeatedly. Avoid querying, rebuilding and sorting
    // hundreds of recipes until the spell book, inventory or cache changes.
    const auto& Packets = C.ConnectionManager->PacketHandler;
    TMap<uint32, uint32> Counts;
    for (const auto* Item : C.EntityManager->GetInventoryItems(false))
        Counts.FindOrAdd(Item->Entry) += FMath::Max(1, Item->GetStackCount());

    const bool bRankChanged = V.Rank != (Ranks & 0xffffu) || V.MaxRank != (Ranks >> 16);
    bool bSpellsChanged = !V.LinkedOwner && V.KnownSpells.Num() != Packets.KnownSpells.Num();
    if (!V.LinkedOwner && !bSpellsChanged)
        for (uint32 Id : Packets.KnownSpells)
            if (!V.KnownSpells.Contains(Id)) { bSpellsChanged = true; break; }
    if (!bRankChanged && !bSpellsChanged && V.TemplateCount == Packets.ItemTemplates.Num()
        && V.Counts.OrderIndependentCompareEqual(Counts)) return false;
    if (bSpellsChanged) V.KnownSpells = Packets.KnownSpells;
    V.Counts = MoveTemp(Counts);
    V.TemplateCount = Packets.ItemTemplates.Num();
    V.Rank = Ranks & 0xffffu;
    V.MaxRank = Ranks >> 16;
    auto Recipes = ReadRecipes(C, V);
    if (!bRankChanged && V.Recipes == Recipes) return false;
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

void CancelRecipeTarget(FWowLuaContext& C, FWowTradeSkillUiView& V)
{
    const uint32 Spell = V.TargetingSpell;
    V.TargetingSpell = 0;
    if (Spell && C.ConnectionManager && C.ConnectionManager->GetPendingItemSpellId() == Spell)
        C.ConnectionManager->CancelItemSpell();
}

void ClearTradeSkillView(FWowLuaContext& C)
{
    if (const auto Previous = MoveTemp(C.TradeSkillUi)) CancelRecipeTarget(C, *Previous);
}

void ShowTradeSkillView(lua_State* L, FWowLuaContext& C, TSharedRef<FWowTradeSkillUiView> V, uint32 Ranks)
{
    if (const auto Previous = C.TradeSkillUi; Previous && Previous->Skill == V->Skill)
    {
        V->Selected = Previous->Selected;
        V->SlotFilter = Previous->SlotFilter;
        V->bOnlyMakeable = Previous->bOnlyMakeable;
        V->bOnlySkillUps = Previous->bOnlySkillUps;
        V->MinItemLevel = Previous->MinItemLevel;
        V->MaxItemLevel = Previous->MaxItemLevel;
        V->Search = MoveTemp(Previous->Search);
        V->HiddenGroups = MoveTemp(Previous->HiddenGroups);
        V->CollapsedGroups = MoveTemp(Previous->CollapsedGroups);
    }
    ClearTradeSkillView(C);
    C.TradeSkillUi = V;
    Refresh(C, *V, Ranks);
    Fire(L, TEXT("TRADE_SKILL_SHOW"));
}

void Close(lua_State* L)
{
    auto* C = WowLuaApi::GetContext(L);
    if (!C || !C->TradeSkillUi) return;
    ClearTradeSkillView(*C);
    Fire(L, TEXT("TRADE_SKILL_CLOSE"));
}

// Check the first absent tool before sending the cast. The server may
// return every required category, including tools the player already has.
bool CheckTools(lua_State* L, const FRecipe& R)
{
    if (!R.MissingTool && !R.MissingCategory) return true;
    FWowCombatEntry Error;
    Error.Spell = R.Spell;
    Error.Values.Add(FWowCombatValue::L(R.MissingTool ? TEXT("SPELL_FAILED_TOTEMS") : TEXT("SPELL_FAILED_TOTEM_CATEGORY")));
    Error.CastFailureArgs = {R.MissingTool ? R.MissingTool : R.MissingCategory, 0, 1};
    FWowCombatLogUi::ShowDirectCastError(L, Error);
    return false;
}

bool CastNext(FWowLuaContext& C, FWowTradeSkillUiView& V, const FRecipe& R, uint32 Count)
{
    if (V.LinkedOwner || !Count || !R.Available) return false;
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
    constexpr const char* Names[] = {"optimal", "medium", "easy", "trivial"};
    return Names[DifficultyIndex(V.Rank, R)];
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

void PushRecipeSpellLink(lua_State* L, const FRecipe& Recipe)
{
    PushText(L, FString::Printf(TEXT("|cffffd000|Henchant:%u|h[%s]|h|r"), Recipe.Spell, *Recipe.Name));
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
    if (!Spell || Spell->Effect[0] != OpenTradeSkillEffect) return false;
    auto* C = GetContext(L);
    const auto* Player = C && C->EntityManager ? C->EntityManager->GetLocalPlayer() : nullptr;
    const auto* Ability = Player ? ProfessionAbility(Id, *Player) : nullptr;
    if (!Ability || !FDbcStore::Get().SpellBook().Skill(Ability->Skill)) return false;
    const uint32 Ranks = SkillRanks(Player, Ability->Skill);
    if (!Ranks || !C->ConnectionManager || !C->ConnectionManager->PacketHandler.KnownSpells.Contains(Id)) return true;
    if (C->TradeSkillUi && !C->TradeSkillUi->LinkedOwner && C->TradeSkillUi->Player == Player->Guid && C->TradeSkillUi->Skill == Ability->Skill)
    {
        Close(L);
        return true;
    }
    auto V = MakeShared<FWowTradeSkillUiView>();
    V->Opener = Id;
    V->Skill = Ability->Skill;
    V->Player = Player->Guid;
    ShowTradeSkillView(L, *C, V, Ranks);
    return true;
}

FString WowLuaApi::TradeSkillListLink(lua_State* L, uint32 Id)
{
    const auto* C = GetContext(L);
    const auto* Player = C && C->EntityManager ? C->EntityManager->GetLocalPlayer() : nullptr;
    const auto& Dbc = FDbcStore::Get();
    const auto* Spell = Dbc.Spells().GetById(Id);
    if (!Player || !C->ConnectionManager || !Spell || Spell->Effect[0] != OpenTradeSkillEffect) return {};
    const auto* Ability = ProfessionAbility(Id, *Player);
    const auto* Skill = Ability ? Dbc.SpellBook().Skill(Ability->Skill) : nullptr;
    const auto* Rows = Skill && Skill->bCanLink ? Dbc.SpellBook().LinkAbilities(Skill->Id) : nullptr;
    const uint32 Ranks = Skill ? SkillRanks(Player, Skill->Id) : 0;
    if (!Rows || !Ranks) return {};

    const auto& Known = C->ConnectionManager->PacketHandler.KnownSpells;
    FString Bitmap;
    Bitmap.Reserve(FMath::DivideAndRoundUp(Rows->Num(), 6));
    int32 Bits = 0;
    for (int32 Index = 0; Index < Rows->Num(); ++Index)
    {
        const auto& Row = (*Rows)[Index];
        if (Known.Contains(Row.Spell) && MatchesPlayer(Row, *Player)) Bits |= 1 << (Index % 6);
        if (Index % 6 == 5 || Index == Rows->Num() - 1)
        {
            Bitmap.AppendChar(LinkAlphabet[Bits]);
            Bits = 0;
        }
    }
    const FString Link = FString::Printf(TEXT("|cffffd000|Htrade:%u:%u:%u:%llX:%s|h[%s]|h|r"),
        Id, Ranks & 0xffffu, Ranks >> 16, static_cast<unsigned long long>(Player->Guid), *Bitmap, *Spell->SpellName);
    return FTCHARToUTF8(*Link).Length() < TradeLinkBufferSize ? Link : FString();
}

bool WowLuaApi::TryOpenTradeSkillLink(lua_State* L, const FString& Link)
{
    if (!Link.StartsWith(TEXT("trade:"), ESearchCase::CaseSensitive) || Link.Len() >= TradeLinkBufferSize) return false;
    TArray<FString> Parts;
    Link.ParseIntoArray(Parts, TEXT(":"), false);
    if (Parts.Num() != 6) return false;
    uint64 Id, Rank, Maximum, Owner;
    if (!ReadLinkNumber(Parts[1], 10, MAX_uint32, Id) || !ReadLinkNumber(Parts[2], 10, MAX_uint16, Rank) ||
        !ReadLinkNumber(Parts[3], 10, MAX_uint16, Maximum) || !ReadLinkNumber(Parts[4], 16, PlayerGuidMask, Owner) ||
        !Id || !Owner || !Rank || Rank > Maximum) return false;

    auto* C = GetContext(L);
    const auto* Player = C && C->EntityManager ? C->EntityManager->GetLocalPlayer() : nullptr;
    const auto& Dbc = FDbcStore::Get();
    const auto* Spell = Dbc.Spells().GetById(uint32(Id));
    if (!Player || !C->ConnectionManager || !Spell || Spell->Effect[0] != OpenTradeSkillEffect) return false;
    const auto* Abilities = Dbc.SpellBook().Abilities(uint32(Id));
    const auto* Ability = Abilities ? Abilities->FindByPredicate([&Dbc](const FWowSkillAbility& A)
    {
        const auto* Skill = Dbc.SpellBook().Skill(A.Skill);
        return Skill && Skill->bCanLink;
    }) : nullptr;
    const auto* Rows = Ability ? Dbc.SpellBook().LinkAbilities(Ability->Skill) : nullptr;
    if (!Rows || Parts[5].Len() != FMath::DivideAndRoundUp(Rows->Num(), 6)) return false;

    auto V = MakeShared<FWowTradeSkillUiView>();
    V->Opener = uint32(Id);
    V->Skill = Ability->Skill;
    V->Player = Player->Guid;
    V->LinkedOwner = Owner;
    for (int32 Group = 0; Group < Parts[5].Len(); ++Group)
    {
        const TCHAR* Symbol = FCString::Strchr(LinkAlphabet, Parts[5][Group]);
        if (!Symbol || !*Symbol) return false;
        const int32 Bits = int32(Symbol - LinkAlphabet);
        const int32 Count = FMath::Min(6, Rows->Num() - Group * 6);
        if (Bits >> Count) return false;
        for (int32 Index = 0; Index < Count; ++Index)
        {
            if (!(Bits & (1 << Index))) continue;
            const int32 Ordinal = Group * 6 + Index;
            const uint32 RecipeSpell = (*Rows)[Ordinal].Spell;
            V->LinkedOrdinals.FindOrAdd(RecipeSpell, Ordinal);
            V->KnownSpells.Add(RecipeSpell);
        }
    }

    V->LinkedOwnerName = TradeOwnerName(*C, Owner);
    if (V->LinkedOwnerName.IsEmpty() && Owner != Player->Guid)
        C->ConnectionManager->SendNameQuery(int64(Owner));
    ShowTradeSkillView(L, *C, V, uint32(Rank) | (uint32(Maximum) << 16));
    return true;
}

void WowLuaApi::NotifyTradeSkillCast(lua_State* L, uint32 Spell, uint8 Counter, bool bSuccess)
{
    auto* V = View(L);
    if (!V || V->LinkedOwner || V->Batch.Spell != Spell || V->Batch.Counter != Counter) return;
    if (bSuccess) V->Batch.bCastSucceeded = true;
    else Stop(L, *V);
}

void WowLuaApi::UpdateTradeSkill(lua_State* L)
{
    auto* C = GetContext(L);
    const auto V = C ? C->TradeSkillUi : nullptr;
    if (!V) return;
    const auto* Player = C->EntityManager ? C->EntityManager->GetLocalPlayer() : nullptr;
    const uint32 Ranks = V->LinkedOwner ? V->Rank | (V->MaxRank << 16) : SkillRanks(Player, V->Skill);
    if (!Player || !C->ConnectionManager || !Ranks || Player->Guid != V->Player)
    {
        Close(L);
        return;
    }

    if (V->TargetingSpell && C->ConnectionManager->GetPendingItemSpellId() != V->TargetingSpell)
        V->TargetingSpell = 0;
    bool bUpdated = Refresh(*C, *V, Ranks);
    if (V->LinkedOwner && V->LinkedOwnerName.IsEmpty())
    {
        V->LinkedOwnerName = TradeOwnerName(*C, V->LinkedOwner);
        bUpdated |= !V->LinkedOwnerName.IsEmpty();
    }
    auto& Batch = V->Batch;
    if (Batch.Spell)
    {
        const auto& Packets = C->ConnectionManager->PacketHandler;
        const bool bProductReceived = Batch.bCastSucceeded && (!Batch.Item || Packets.LootNotifications.ContainsByPredicate([&](const FWowLootNotification& Notice)
        {
            return int32(Notice.Sequence - Batch.FirstNotice) >= 0 && Notice.Created && Notice.Player == V->Player && Notice.Item == Batch.Item;
        }));
        if (bProductReceived)
        {
            const auto* R = V->Recipes.FindByPredicate([&](const FRecipe& Entry) { return Entry.Spell == Batch.Spell; });
            if (Batch.Remaining <= 1 || !R || !CheckTools(L, *R) || !CastNext(*C, *V, *R, Batch.Remaining - 1))
            {
                if (C->TradeSkillUi == V) Stop(L, *V);
            }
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

    if (R->Item)
    {
        const auto Count = RecipeOutputCount(*R, *Spell);
        ShowProfessionItemTooltip(L, Handle, R->Item, Count.Key, Count.Value, Spell->Effect[0] == CreateItemEffect);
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
        const auto* Skill = V ? FDbcStore::Get().SpellBook().Skill(V->Skill) : nullptr;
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
        lua_pushinteger(S, R ? (R->Available == MAX_uint32 ? -1 : int64(R->Available)) : 0);
        PushFlag(S, !R && Entry && !V->CollapsedGroups.Contains(Entry->Group));
        const auto* Skill = R && !R->bCreatesItem ? FDbcStore::Get().SpellBook().Skill(V->Skill) : nullptr;
        if (Skill && !Skill->AlternateVerb.IsEmpty()) PushText(S, Skill->AlternateVerb);
        else lua_pushnil(S);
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
        // Stock TradeSkillFrame selects index 0 on an empty search and still
        // compares maxMade numerically before hiding the previous details.
        if (!Spell)
        {
            lua_pushinteger(S, 1);
            lua_pushinteger(S, 1);
            return 2;
        }
        const auto Count = RecipeOutputCount(*R, *Spell);
        lua_pushinteger(S, Count.Key);
        lua_pushinteger(S, Count.Value);
        return 2;
    });
    lua_register(L, "GetTradeSkillItemLink", [](lua_State* S) -> int
    {
        if (!lua_isnumber(S, 1)) return luaL_error(S, "Usage: GetTradeSkillItemLink(index)");
        const lua_Number Index = lua_tonumber(S, 1);
        if (!(Index >= 1 && Index < static_cast<lua_Number>(MAX_int32) + 1)) return 0;
        const auto* R = Recipe(S, static_cast<int32>(Index));
        if (!R) return 0;

        auto* C = GetContext(S);
        if (R->Item && QueryItemTemplate(C, R->Item)) PushText(S, ItemLinkForUi(C, R->Item));
        else PushRecipeSpellLink(S, *R);
        return 1;
    });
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
    lua_register(L, "GetTradeSkillTools", [](lua_State* S)
    {
        const auto* R = Recipe(S, luaL_checkinteger(S, 1));
        if (!R || !lua_checkstack(S, R->Tools.Num() * 2)) return 0;
        for (const auto& Tool : R->Tools)
        {
            PushText(S, Tool.Name);
            PushFlag(S, Tool.bAvailable);
        }
        return R->Tools.Num() * 2;
    });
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
    lua_register(L, "GetTradeSkillInvSlots", [](lua_State* S)
    {
        const auto* V = View(S);
        if (!V || !lua_checkstack(S, UE_ARRAY_COUNT(ProfessionSlots))) return 0;
        int32 Count = 0;
        for (uint32 Index = 0; Index < UE_ARRAY_COUNT(ProfessionSlots); ++Index)
        {
            if (!(V->DisplaySlots & (1u << Index))) continue;
            lua_getglobal(S, ProfessionSlots[Index]);
            ++Count;
        }
        return Count;
    });
    lua_register(L, "SetTradeSkillInvSlotFilter", [](lua_State* S)
    {
        auto* V = View(S);
        const int32 Index = luaL_checkinteger(S, 1);
        if (!V) return 0;
        uint32 Mask = MAX_uint32;
        if (Index > 0)
        {
            const uint32 Bit = ProfessionSlotAt(V->DisplaySlots, Index);
            if (!Bit) return luaL_argerror(S, 1, "Bad inv slot in SetTradeSkillInvSlotFilter");
            if (!luaL_checkinteger(S, 2)) Mask = V->SlotFilter & ~Bit;
            else Mask = luaL_optinteger(S, 3, 0) ? Bit : V->SlotFilter | Bit;
        }
        if (Mask != V->SlotFilter)
        {
            V->SlotFilter = Mask;
            RebuildRows(*V);
            Fire(S, TEXT("TRADE_SKILL_UPDATE"));
        }
        return 0;
    });
    lua_register(L, "GetTradeSkillInvSlotFilter", [](lua_State* S)
    {
        const auto* V = View(S);
        const int32 Index = luaL_checkinteger(S, 1);
        if (!V || V->SlotFilter == MAX_uint32) PushFlag(S, Index <= 0);
        else if (Index <= 0) lua_pushnil(S);
        else
        {
            const uint32 Bit = ProfessionSlotAt(V->DisplaySlots, Index);
            if (!Bit) return luaL_argerror(S, 1, "Bad inv type in GetTradeSkillInvSlotFilter");
            PushFlag(S, (V->SlotFilter & Bit) != 0);
        }
        return 1;
    });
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
        if (!Selected || !V || V->LinkedOwner || Count <= 0 || V->Batch.Spell) return 0;
        const uint32 Spell = Selected->Spell;
        CancelRecipeTarget(*C, *V);
        if (C->TradeSkillUi != V) return 0;
        const auto* Player = C->EntityManager->GetLocalPlayer();
        const uint32 Ranks = SkillRanks(Player, V->Skill);
        if (!Ranks || Player->Guid != V->Player) return 0;
        const bool bUpdated = Refresh(*C, *V, Ranks);
        const auto* R = V->Recipes.FindByPredicate([&](const FRecipe& Entry) { return Entry.Spell == Spell; });
        if (!R || !CheckTools(S, *R)) return 0;
        if (R->Available)
        {
            const auto* Data = FDbcStore::Get().Spells().GetById(Spell);
            if (Data && (Data->Targets & 0x10))
            {
                if (C->ConnectionManager->BeginItemSpell(Spell)) V->TargetingSpell = Spell;
            }
            else
            {
                const uint32 Limit = R->Available == MAX_uint32 ? 1u : R->Available;
                if (CastNext(*C, *V, *R, uint32(FMath::Min<lua_Integer>(Count, Limit))))
                    Fire(S, TEXT("UPDATE_TRADESKILL_RECAST"));
            }
        }
        else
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
        if (R) PushRecipeSpellLink(S, *R);
        else lua_pushnil(S);
        return 1;
    });
    lua_register(L, "GetTradeSkillListLink", [](lua_State* S)
    {
        const auto* V = View(S);
        const FString Link = V && !V->LinkedOwner ? TradeSkillListLink(S, V->Opener) : FString();
        if (Link.IsEmpty()) lua_pushnil(S);
        else PushText(S, Link);
        return 1;
    });
    lua_register(L, "IsTradeSkillLinked", [](lua_State* S)
    {
        const auto* V = View(S);
        PushFlag(S, V && V->LinkedOwner);
        if (V && V->LinkedOwner && !V->LinkedOwnerName.IsEmpty()) PushText(S, V->LinkedOwnerName);
        else lua_pushnil(S);
        return 2;
    });
}
#else
bool WowLuaApi::TryOpenTradeSkill(lua_State*, uint32) { return false; }
bool WowLuaApi::TryOpenTradeSkillLink(lua_State*, const FString&) { return false; }
FString WowLuaApi::TradeSkillListLink(lua_State*, uint32) { return {}; }
void WowLuaApi::NotifyTradeSkillCast(lua_State*, uint32, uint8, bool) {}
void WowLuaApi::UpdateTradeSkill(lua_State*) {}
int WowLuaApi::SetTradeSkillItemTooltip(lua_State*, int64) { return 0; }
void WowLuaApi::RegisterTradeSkillApi(lua_State*) {}
#endif
