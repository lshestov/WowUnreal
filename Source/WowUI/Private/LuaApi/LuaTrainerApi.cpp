#include "LuaApiRegistry.h"
#include "Formats/Dbc/DbcStore.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"
#include "WowFrameManager.h"
#include "WowUiText.h"

#if __has_include("lua.h")
extern "C" {
#include "lua.h"
#include "lauxlib.h"
}

struct FWowTrainerUiView
{
    struct FRow
    {
        int32 Offer = INDEX_NONE;
        uint32 Group = 0;
    };
    uint64 TrainerGuid = 0;
    uint32 Revision = 0;
    bool bDirty = true;
    uint8 TypeFilter = 0b011;
    TSet<uint32> HiddenGroups;
    TSet<uint32> CollapsedGroups;
    TArray<uint32> Groups;
    TArray<FRow> Rows;
};

namespace
{
using FOffer = FWowPacketHandler::FTrainerOffer;
constexpr uint32 TradeskillTrainer = 2;
constexpr uint32 LearnSpellEffect = 36;
constexpr uint32 SkillStepEffect = 44;
constexpr uint32 PetTarget = 5;
constexpr uint32 PassiveSpell = 0x40;
constexpr uint8 AvailableService = 0;
constexpr uint8 UsedService = 2;
const char* ServiceTypes[] = {"available", "unavailable", "used"};
const char* TradeskillGroups[] = {"", "TRADESKILL_SERVICE_STEP", "TRADESKILL_SERVICE_LEARN", "TRADESKILL_SERVICE_PASSIVE"};

FString GlobalText(lua_State* L, const char* Key)
{
    lua_getglobal(L, Key);
    const FString Text = lua_isstring(L, -1) ? UTF8_TO_TCHAR(lua_tostring(L, -1)) : TEXT("");
    lua_pop(L, 1);
    return Text;
}

void PushText(lua_State* L, const FString& Text)
{
    if (Text.IsEmpty()) lua_pushnil(L);
    else lua_pushstring(L, TCHAR_TO_UTF8(*Text));
}

void PushFlag(lua_State* L, bool bValue)
{
    if (bValue) lua_pushinteger(L, 1);
    else lua_pushnil(L);
}

FWowPacketHandler* Packets(lua_State* L)
{
    auto* C = WowLuaApi::GetContext(L);
    return C && C->ConnectionManager ? &C->ConnectionManager->PacketHandler : nullptr;
}

const FSpellDbcEntry* Spell(uint32 Id)
{
    return FDbcStore::Get().Spells().GetById(Id);
}

const FSpellDbcEntry* TaughtSpell(const FSpellDbcEntry* Entry)
{
    if (Entry)
        for (int32 Effect = 0; Effect < UE_ARRAY_COUNT(Entry->Effect); ++Effect)
            if (Entry->Effect[Effect] == LearnSpellEffect && Entry->EffectImplicitTargetA[Effect] != PetTarget)
                if (const auto* Taught = Spell(Entry->EffectTriggerSpell[Effect])) return Taught;
    return Entry;
}

int32 SkillStep(const FSpellDbcEntry* Entry)
{
    if (Entry)
        for (int32 Effect = 0; Effect < UE_ARRAY_COUNT(Entry->Effect); ++Effect)
            if (Entry->Effect[Effect] == SkillStepEffect && Entry->EffectMiscValue[Effect] > 0) return Effect;
    return INDEX_NONE;
}

const FWowSkillLine* SkillLine(uint32 Id)
{
    return FDbcStore::Get().SpellBook().Skill(Id);
}

uint32 SpellSkill(const FSpellDbcEntry* Entry, const FWowPlayerEntity* Player)
{
    if (!Entry) return 0;
    if (const int32 Step = SkillStep(Entry); Step != INDEX_NONE) return uint32(Entry->EffectMiscValue[Step]);
    const auto& Book = FDbcStore::Get().SpellBook();
    const uint8 Race = Player ? Player->GetRaceId() : 0;
    const uint8 Class = Player ? Player->GetClassId() : 0;
    if (const uint32 Skill = Book.DisplaySkill(Entry->ID, Race, Class)) return Skill;
    const uint32 RaceBit = Race >= 1 && Race <= 32 ? 1u << (Race - 1) : 0;
    const uint32 ClassBit = Class >= 1 && Class <= 32 ? 1u << (Class - 1) : 0;
    if (const auto* Abilities = Book.Abilities(Entry->ID))
        for (const auto& Ability : *Abilities)
            if ((!Ability.RaceMask || (Ability.RaceMask & RaceBit)) && (!Ability.ClassMask || (Ability.ClassMask & ClassBit)))
                return Ability.Skill;
    return 0;
}

uint32 GroupFor(const FOffer& Offer, const FWowPacketHandler& Handler)
{
    const auto* Entry = Spell(Offer.Spell);
    if (Handler.Trainer.Type == TradeskillTrainer)
    {
        if (Entry && (Entry->Attributes & PassiveSpell)) return 3;
        return SkillStep(TaughtSpell(Entry)) != INDEX_NONE ? 1 : 2;
    }
    if (const uint32 Skill = SpellSkill(TaughtSpell(Entry), Handler.EntityManager.GetLocalPlayer())) return Skill;
    return Offer.Skill;
}

FString GroupName(lua_State* L, const FWowPacketHandler& Handler, uint32 Group)
{
    if (Handler.Trainer.Type == TradeskillTrainer && Group > 0 && Group < UE_ARRAY_COUNT(TradeskillGroups))
        return GlobalText(L, TradeskillGroups[Group]);
    if (const auto* Skill = SkillLine(Group)) return Skill->Name;
    const FString General = GlobalText(L, "GENERAL");
    return General.IsEmpty() ? FString(TEXT("General")) : General;
}

uint8 ServiceState(const FWowPacketHandler& Handler, const FOffer& Offer)
{
    return Handler.UnlearnedTrainerSpells.Contains(Offer.Spell) ? UsedService : Offer.State;
}

void RebuildView(FWowTrainerUiView& View, FWowPacketHandler& Handler)
{
    View.Revision = Handler.TrainerRevision;
    View.bDirty = false;
    View.Groups.Reset();
    View.Rows.Reset();
    if (!Handler.Trainer.Guid) return;

    TMap<uint32, TArray<int32>> OffersByGroup;
    const auto& Offers = Handler.Trainer.Offers;
    for (int32 Index = 0; Index < Offers.Num(); ++Index)
    {
        const auto& Offer = Offers[Index];
        const uint32 Group = GroupFor(Offer, Handler);
        auto& Rows = OffersByGroup.FindOrAdd(Group);
        if ((View.TypeFilter & (1u << ServiceState(Handler, Offer))) && !View.HiddenGroups.Contains(Group)) Rows.Add(Index);
    }
    OffersByGroup.GetKeys(View.Groups);
    View.Groups.Sort();
    for (uint32 Group : View.Groups)
    {
        auto& Rows = OffersByGroup.FindChecked(Group);
        if (Rows.IsEmpty()) continue;
        View.Rows.Add({INDEX_NONE, Group});
        if (View.CollapsedGroups.Contains(Group)) continue;
        Rows.Sort([&](int32 Left, int32 Right)
        {
            const auto& A = Offers[Left];
            const auto& B = Offers[Right];
            if (Handler.Trainer.Type != TradeskillTrainer && A.Level != B.Level) return A.Level < B.Level;
            if (A.Rank != B.Rank) return A.Rank < B.Rank;
            const auto* SpellA = Spell(A.Spell);
            const auto* SpellB = Spell(B.Spell);
            if (SpellA && SpellB)
            {
                const int32 NameOrder = SpellA->SpellName.Compare(SpellB->SpellName, ESearchCase::IgnoreCase);
                if (NameOrder) return NameOrder < 0;
                const int32 RankOrder = SpellA->Rank.Compare(SpellB->Rank, ESearchCase::IgnoreCase);
                if (RankOrder) return RankOrder < 0;
            }
            else if (SpellA != SpellB) return SpellA != nullptr;
            return A.Spell < B.Spell;
        });
        for (int32 Index : Rows) View.Rows.Add({Index, Group});
    }

    uint32 FirstSelectable = 0;
    uint32 FirstAvailable = 0;
    for (const auto& Row : View.Rows)
    {
        if (Row.Offer == INDEX_NONE) continue;
        const auto& Offer = Offers[Row.Offer];
        if (Offer.Spell == Handler.Trainer.Selected) return;
        if (!FirstSelectable) FirstSelectable = Offer.Spell;
        if (!FirstAvailable && ServiceState(Handler, Offer) == AvailableService) FirstAvailable = Offer.Spell;
    }
    Handler.Trainer.Selected = FirstAvailable ? FirstAvailable : FirstSelectable;
}

FWowTrainerUiView* ViewFor(lua_State* L)
{
    auto* C = WowLuaApi::GetContext(L);
    if (!C) return nullptr;
    if (!C->TrainerUi) C->TrainerUi = MakeShared<FWowTrainerUiView>();
    auto& View = *C->TrainerUi;
    if (auto* Handler = Packets(L))
    {
        if (View.TrainerGuid != Handler->Trainer.Guid)
        {
            View.TrainerGuid = Handler->Trainer.Guid;
            View.HiddenGroups.Reset();
            View.CollapsedGroups.Reset();
            View.bDirty = true;
        }
        if (View.bDirty || View.Revision != Handler->TrainerRevision) RebuildView(View, *Handler);
    }
    return &View;
}

const FWowTrainerUiView::FRow* RowAt(lua_State* L, int32 Index)
{
    const auto* View = ViewFor(L);
    return View && View->Rows.IsValidIndex(Index) ? &View->Rows[Index] : nullptr;
}

const FOffer* OfferAt(lua_State* L, int32 Index)
{
    const auto* Handler = Packets(L);
    const auto* Row = RowAt(L, Index);
    return Handler && Row && Handler->Trainer.Offers.IsValidIndex(Row->Offer) ? &Handler->Trainer.Offers[Row->Offer] : nullptr;
}

const FOffer* OfferArgument(lua_State* L)
{
    return OfferAt(L, luaL_checkinteger(L, 1) - 1);
}

void RefreshView(lua_State* L, FWowTrainerUiView& View)
{
    View.bDirty = true;
    ViewFor(L);
    auto* C = WowLuaApi::GetContext(L);
    if (C && C->EventSystem) C->EventSystem->FireEvent(TEXT("TRAINER_UPDATE"));
}

int32 TypeIndex(lua_State* L)
{
    const char* Name = luaL_checkstring(L, 1);
    for (int32 Index = 0; Index < UE_ARRAY_COUNT(ServiceTypes); ++Index)
        if (!FCStringAnsi::Stricmp(Name, ServiceTypes[Index])) return Index;
    luaL_argerror(L, 1, "unknown trainer service type");
    return INDEX_NONE;
}

int32 ToggleGroups(lua_State* L, bool bExpanded)
{
    const int32 Index = luaL_checkinteger(L, 1) - 1;
    auto* View = ViewFor(L);
    if (!View) return 0;
    if (Index < 0)
    {
        View->CollapsedGroups.Reset();
        if (!bExpanded)
            for (uint32 Group : View->Groups) View->CollapsedGroups.Add(Group);
    }
    else if (const auto* Row = RowAt(L, Index))
    {
        if (bExpanded) View->CollapsedGroups.Remove(Row->Group);
        else View->CollapsedGroups.Add(Row->Group);
    }
    RefreshView(L, *View);
    return 0;
}

uint32 SkillField(const FWowPlayerEntity* Player, uint32 Skill)
{
    if (Player && Skill)
        for (int32 Index = 0; Index < 128; ++Index)
        {
            const uint16 Base = PlayerField::SKILL_INFO + Index * 3;
            if ((Player->GetField(Base) & 0xffff) == Skill) return Player->GetField(Base + 1);
        }
    return 0;
}

uint32 StepRequirement(const FOffer& Offer)
{
    if (!Offer.Skill) return 0;
    for (uint32 Required : Offer.RequiredSpells)
    {
        const auto* Entry = TaughtSpell(Spell(Required));
        const int32 Step = SkillStep(Entry);
        if (Step != INDEX_NONE && uint32(Entry->EffectMiscValue[Step]) == Offer.Skill) return Required;
    }
    return 0;
}

int32 SkillCap(const FSpellDbcEntry* Entry)
{
    const int32 Step = SkillStep(Entry);
    return Step == INDEX_NONE ? 0 : 5 * (Entry->EffectBasePoints[Step] + FMath::Max(Entry->EffectDieSides[Step], 1));
}

bool KnowsRequirement(const FWowPacketHandler& Handler, uint32 Id)
{
    if (Handler.KnownSpells.Contains(Id) || Handler.UnlearnedTrainerSpells.Contains(Id)) return true;
    const auto* Required = Spell(Id);
    if (!Required || !Required->ProgressionRank()) return false;
    for (uint32 Known : Handler.KnownSpells)
        if (const auto* Rank = Spell(Known); Rank && Rank->SpellFamilyName == Required->SpellFamilyName
            && Rank->SpellName == Required->SpellName && Rank->ProgressionRank() > Required->ProgressionRank()) return true;
    return false;
}

uint32 CreatedItem(const FSpellDbcEntry* Entry)
{
    if (!Entry) return 0;
    const uint32 Effect = Entry->Effect[0];
    return Effect == 24 || Effect == 59 || Effect == 157 ? Entry->EffectItemType[0] : 0;
}
}

int WowLuaApi::SetTrainerServiceTooltip(lua_State* L, int64 Handle)
{
    const auto* Context = GetContext(L);
    auto* Frames = Context ? Context->FrameManager : nullptr;
    const auto* Def = Frames ? Frames->GetFrameDef(Handle) : nullptr;
    if (!Def || Def->Type != EWowFrameType::GameTooltip) return luaL_argerror(L, 1, "GameTooltip expected");

    const lua_Integer Index = lua_tointeger(L, 2);
    const auto* Offer = lua_isnumber(L, 2) && Index > 0 && Index <= MAX_int32 ? OfferAt(L, int32(Index) - 1) : nullptr;
    const auto* Entry = Offer ? Spell(Offer->Spell) : nullptr;
    if (!Entry) return luaL_error(L, "Invalid trainer service in SetTrainerService(index)");

    const auto* DisplaySpell = Entry;
    bool bPetSpell = false;
    for (int32 Effect = 0; Effect < UE_ARRAY_COUNT(Entry->Effect); ++Effect)
    {
        constexpr uint32 LearnPetSpellEffect = 57;
        const uint32 Kind = Entry->Effect[Effect];
        if (Kind != LearnSpellEffect && Kind != LearnPetSpellEffect) continue;
        const auto* Learned = Spell(Entry->EffectTriggerSpell[Effect]);
        if (!Learned) continue;
        constexpr uint32 TradeSpell = 0x20;
        if (const uint32 Item = (Learned->Attributes & TradeSpell) ? CreatedItem(Learned) : 0)
        {
            ShowProfessionItemTooltip(L, Handle, Item);
            return 0;
        }
        DisplaySpell = Learned;
        bPetSpell = Kind == LearnPetSpellEffect;
        break;
    }

    auto* Handler = Packets(L);
    const FWowUnitEntity* Caster = bPetSpell ? Handler->EntityManager.FindUnit(Handler->PetActionBar.PetGuid)
                                          : Handler->EntityManager.GetLocalPlayer();
    Frames->TooltipSetSpell(Handle, DisplaySpell->ID, Caster ? Caster->GetLevel() : 1,
        false, nullptr, ETooltipSpellStyle::WithoutRank);
    return 0;
}

void WowLuaApi::RegisterTrainerApi(lua_State* L)
{
    lua_register(L, "GetNumTrainerServices", [](lua_State* S)
    {
        const auto* View = ViewFor(S);
        lua_pushinteger(S, View ? View->Rows.Num() : 0);
        return 1;
    });
    lua_register(L, "GetTrainerGreetingText", [](lua_State* S)
    {
        const auto* C = GetContext(S);
        const auto* H = Packets(S);
        const auto* P = H ? H->EntityManager.GetLocalPlayer() : nullptr;
        const auto* Race = P ? FDbcStore::Get().ChrRaces().GetById(P->GetRaceId()) : nullptr;
        const FString Greeting = H && C ? WowQuestText(H->Trainer.Greeting, C->ConnectionManager->GetCharacterName(),
            P ? P->GetClassId() : 0, Race ? Race->Name : FString(), P && P->GetGenderId() == 1) : FString();
        lua_pushstring(S, TCHAR_TO_UTF8(*Greeting));
        return 1;
    });
    lua_register(L, "IsTradeskillTrainer", [](lua_State* S)
    {
        const auto* H = Packets(S);
        PushFlag(S, H && H->Trainer.Guid && H->Trainer.Type == TradeskillTrainer);
        return 1;
    });
    lua_register(L, "GetTrainerServiceInfo", [](lua_State* S)
    {
        const int32 Index = luaL_checkinteger(S, 1) - 1;
        const auto* Row = RowAt(S, Index);
        const auto* H = Packets(S);
        if (!Row || !H) return 0;
        if (Row->Offer == INDEX_NONE)
        {
            PushText(S, GroupName(S, *H, Row->Group));
            lua_pushliteral(S, "");
            lua_pushliteral(S, "header");
            PushFlag(S, !ViewFor(S)->CollapsedGroups.Contains(Row->Group));
            return 4;
        }
        const auto& Offer = H->Trainer.Offers[Row->Offer];
        const auto* Entry = Spell(Offer.Spell);
        PushText(S, Entry ? Entry->SpellName : FString::Printf(TEXT("Spell %u"), Offer.Spell));
        // ClassTrainer_SetSelection formats the subtext unconditionally.
        // A valid spell can have an empty rank in Spell.dbc.
        if (Entry) lua_pushstring(S, TCHAR_TO_UTF8(*Entry->Rank));
        else lua_pushnil(S);
        lua_pushstring(S, ServiceTypes[ServiceState(*H, Offer)]);
        lua_pushinteger(S, 1);
        return 4;
    });
    lua_register(L, "SelectTrainerService", [](lua_State* S)
    {
        const auto* Offer = OfferArgument(S);
        if (auto* H = Packets(S)) H->Trainer.Selected = Offer ? Offer->Spell : 0;
        return 0;
    });
    lua_register(L, "GetTrainerSelectionIndex", [](lua_State* S)
    {
        const auto* View = ViewFor(S);
        const auto* H = Packets(S);
        if (View && H && H->Trainer.Selected)
        {
            const int32 Index = View->Rows.IndexOfByPredicate([&](const auto& Row)
            {
                return Row.Offer != INDEX_NONE && H->Trainer.Offers[Row.Offer].Spell == H->Trainer.Selected;
            });
            if (Index != INDEX_NONE) { lua_pushinteger(S, Index + 1); return 1; }
        }
        lua_pushnil(S);
        return 1;
    });
    lua_register(L, "GetTrainerServiceCost", [](lua_State* S)
    {
        const auto* Offer = OfferArgument(S);
        lua_pushinteger(S, Offer ? Offer->Cost : 0);
        lua_pushinteger(S, Offer ? Offer->TalentCost : 0);
        lua_pushinteger(S, Offer ? Offer->ProfessionCost : 0);
        return 3;
    });
    lua_register(L, "GetTrainerServiceLevelReq", [](lua_State* S)
    {
        const auto* Offer = OfferArgument(S);
        lua_pushinteger(S, Offer ? Offer->Level : 0);
        return 1;
    });
    lua_register(L, "GetTrainerServiceSkillReq", [](lua_State* S)
    {
        const auto* Offer = OfferArgument(S);
        const auto* H = Packets(S);
        const auto* Skill = Offer && Offer->Rank ? SkillLine(Offer->Skill) : nullptr;
        PushText(S, Skill ? Skill->Name : FString());
        lua_pushinteger(S, Skill ? Offer->Rank : 0);
        PushFlag(S, !Skill || ((SkillField(H->EntityManager.GetLocalPlayer(), Offer->Skill) & 0xffff) >= Offer->Rank));
        return 3;
    });
    lua_register(L, "GetTrainerServiceNumAbilityReq", [](lua_State* S)
    {
        const auto* Offer = OfferArgument(S);
        int32 Total = 0;
        if (Offer)
        {
            const uint32 Step = StepRequirement(*Offer);
            for (uint32 Id : Offer->RequiredSpells) if (Id && Id != Step) ++Total;
        }
        lua_pushinteger(S, Total);
        return 1;
    });
    lua_register(L, "GetTrainerServiceAbilityReq", [](lua_State* S)
    {
        const auto* Offer = OfferArgument(S);
        int32 Wanted = luaL_checkinteger(S, 2);
        const auto* H = Packets(S);
        if (Offer && H && Wanted > 0)
        {
            const uint32 Step = StepRequirement(*Offer);
            for (uint32 Id : Offer->RequiredSpells)
            {
                if (!Id || Id == Step || --Wanted != 0) continue;
                const auto* Required = Spell(Id);
                FString Name = Required ? Required->SpellName : FString::Printf(TEXT("Spell %u"), Id);
                if (Required && !Required->Rank.IsEmpty()) Name += TEXT(" (") + Required->Rank + TEXT(")");
                PushText(S, Name);
                PushFlag(S, KnowsRequirement(*H, Id));
                return 2;
            }
        }
        lua_pushnil(S);
        lua_pushinteger(S, 1);
        return 2;
    });
    lua_register(L, "GetTrainerServiceStepReq", [](lua_State* S)
    {
        const auto* Offer = OfferArgument(S);
        const auto* H = Packets(S);
        const uint32 Required = Offer ? StepRequirement(*Offer) : 0;
        const auto* Entry = TaughtSpell(Spell(Required));
        PushText(S, Entry ? Entry->SpellName : FString());
        PushFlag(S, !Entry || KnowsRequirement(*H, Required)
            || int32(SkillField(H->EntityManager.GetLocalPlayer(), Offer->Skill) >> 16) >= SkillCap(Entry));
        return 2;
    });
    lua_register(L, "IsTrainerServiceSkillStep", [](lua_State* S)
    {
        const auto* Offer = OfferArgument(S);
        PushFlag(S, Offer && SkillStep(TaughtSpell(Spell(Offer->Spell))) != INDEX_NONE);
        return 1;
    });
    lua_register(L, "GetTrainerServiceStepIncrease", [](lua_State* S)
    {
        const auto* Offer = OfferArgument(S);
        const auto* H = Packets(S);
        const auto* Entry = Offer ? TaughtSpell(Spell(Offer->Spell)) : nullptr;
        FString Text;
        if (Offer && H && ServiceState(*H, *Offer) != UsedService)
        {
            const auto* Skill = SkillLine(SpellSkill(Entry, H->EntityManager.GetLocalPlayer()));
            const int32 Increase = SkillCap(Entry) - SkillCap(TaughtSpell(Spell(StepRequirement(*Offer))));
            if (Skill && Increase > 0)
                Text = GlobalText(S, "INCREASE_POTENTIAL").Replace(TEXT("%s"), *Skill->Name)
                    .Replace(TEXT("%d"), *FString::FromInt(Increase));
        }
        PushText(S, Text);
        return 1;
    });
    lua_register(L, "GetTrainerServiceSkillLine", [](lua_State* S)
    {
        const auto* Offer = OfferArgument(S);
        const auto* H = Packets(S);
        const auto* P = H ? H->EntityManager.GetLocalPlayer() : nullptr;
        const uint32 SkillId = Offer ? SpellSkill(TaughtSpell(Spell(Offer->Spell)), P) : 0;
        const auto* Skill = SkillLine(SkillId ? SkillId : Offer ? Offer->Skill : 0);
        PushText(S, Skill ? Skill->Name : FString());
        return 1;
    });
    lua_register(L, "GetTrainerServiceIcon", [](lua_State* S)
    {
        const auto* Offer = OfferArgument(S);
        const auto* H = Packets(S);
        const auto* Entry = Offer ? Spell(Offer->Spell) : nullptr;
        const uint32 Item = H && H->Trainer.Type == TradeskillTrainer ? CreatedItem(Entry) : 0;
        if (Item)
        {
            const auto* Model = FDbcStore::Get().ItemUi().ItemModel(Item);
            PushText(S, ItemIconForUi(GetContext(S), Item, Model ? Model->DisplayId : 0));
        }
        else
        {
            const auto* Icon = Entry ? FDbcStore::Get().SpellIcons().GetById(Entry->SpellIconID) : nullptr;
            PushText(S, Icon ? Icon->TexturePath : FString());
        }
        return 1;
    });
    lua_register(L, "GetTrainerServiceDescription", [](lua_State* S)
    {
        const auto* Context = GetContext(S);
        const auto* Offer = OfferArgument(S);
        const auto* H = Packets(S);
        const auto* P = H ? H->EntityManager.GetLocalPlayer() : nullptr;
        const auto* Entry = Offer ? Spell(Offer->Spell) : nullptr;
        const auto& Spells = FDbcStore::Get().Spells();
        FString Text;
        if (Entry)
        {
            const int32 Level = P ? P->GetLevel() : 1;
            const auto Describe = [&](uint32 Id)
            {
                return Context && Context->FrameManager ? Context->FrameManager->DescribeSpell(Id, Level) : Spells.Description(Id, Level);
            };
            Text = Describe(Entry->ID);
            const auto* Taught = TaughtSpell(Entry);
            if (Text.IsEmpty() && Taught != Entry) Text = Describe(Taught->ID);
            if (Text.IsEmpty())
                if (const auto* Item = QueryItemTemplate(GetContext(S), CreatedItem(Entry))) Text = Item->Description;
        }
        PushText(S, Text);
        return 1;
    });
    lua_register(L, "GetTrainerServiceItemLink", [](lua_State* S)
    {
        const auto* Offer = OfferArgument(S);
        const auto* H = Packets(S);
        const uint32 Item = Offer && H && H->Trainer.Type == TradeskillTrainer ? CreatedItem(Spell(Offer->Spell)) : 0;
        if (Item && QueryItemTemplate(GetContext(S), Item)) PushText(S, ItemLinkForUi(GetContext(S), Item));
        else lua_pushnil(S);
        return 1;
    });
    lua_register(L, "GetTrainerSkillLines", [](lua_State* S)
    {
        const auto* View = ViewFor(S);
        const auto* H = Packets(S);
        if (!View || !H || !lua_checkstack(S, View->Groups.Num())) return 0;
        for (uint32 Group : View->Groups) PushText(S, GroupName(S, *H, Group));
        return View->Groups.Num();
    });
    lua_register(L, "GetTrainerSkillLineFilter", [](lua_State* S)
    {
        const int32 Index = luaL_checkinteger(S, 1) - 1;
        const auto* View = ViewFor(S);
        PushFlag(S, View && (Index < 0 ? View->HiddenGroups.IsEmpty()
            : View->Groups.IsValidIndex(Index) && !View->HiddenGroups.Contains(View->Groups[Index])));
        return 1;
    });
    lua_register(L, "SetTrainerSkillLineFilter", [](lua_State* S)
    {
        const int32 Index = luaL_checkinteger(S, 1) - 1;
        auto* View = ViewFor(S);
        if (!View) return 0;
        if (Index < 0) View->HiddenGroups.Reset();
        else if (View->Groups.IsValidIndex(Index))
        {
            const uint32 Group = View->Groups[Index];
            if (!luaL_checkinteger(S, 2)) View->HiddenGroups.Add(Group);
            else
            {
                if (luaL_optinteger(S, 3, 0))
                    for (uint32 Other : View->Groups) View->HiddenGroups.Add(Other);
                View->HiddenGroups.Remove(Group);
            }
        }
        RefreshView(S, *View);
        return 0;
    });
    lua_register(L, "GetTrainerServiceTypeFilter", [](lua_State* S)
    {
        const auto* View = ViewFor(S);
        PushFlag(S, ((View ? View->TypeFilter : 0b011) & (1u << TypeIndex(S))) != 0);
        return 1;
    });
    lua_register(L, "SetTrainerServiceTypeFilter", [](lua_State* S)
    {
        auto* View = ViewFor(S);
        if (!View) return 0;
        if (!FCStringAnsi::Stricmp(luaL_checkstring(S, 1), "all")) View->TypeFilter = 0b111;
        else
        {
            const uint8 Mask = 1u << TypeIndex(S);
            if (!luaL_checkinteger(S, 2)) View->TypeFilter &= ~Mask;
            else if (luaL_optinteger(S, 3, 0)) View->TypeFilter = Mask;
            else View->TypeFilter |= Mask;
        }
        RefreshView(S, *View);
        return 0;
    });
    lua_register(L, "CollapseTrainerSkillLine", [](lua_State* S) { return ToggleGroups(S, false); });
    lua_register(L, "ExpandTrainerSkillLine", [](lua_State* S) { return ToggleGroups(S, true); });
    lua_register(L, "BuyTrainerService", [](lua_State* S)
    {
        const int32 Index = luaL_checkinteger(S, 1) - 1;
        auto* H = Packets(S);
        if (!H) return 0;
        const auto* Offer = Index >= 0 ? OfferAt(S, Index) : H->Trainer.Offers.FindByPredicate([&](const FOffer& Row)
            { return Row.Spell == H->Trainer.Selected; });
        const auto* P = H->EntityManager.GetLocalPlayer();
        if (Offer && P && P->GetCoinage() >= Offer->Cost && P->GetField(PlayerField::CHARACTER_POINTS1) >= Offer->TalentCost
            && P->GetField(PlayerField::CHARACTER_POINTS2) >= Offer->ProfessionCost) H->BuyTrainerSpell(Offer->Spell);
        return 0;
    });
    lua_register(L, "OpenTrainer", [](lua_State* S)
    {
        const auto* C = GetContext(S);
        auto* H = Packets(S);
        if (!C || !H || C->ConnectionManager->GetState() != EWowSessionState::WorldInGame) return 0;
        const uint64 Guid = H->Trainer.Guid ? H->Trainer.Guid : uint64(C->ConnectionManager->GetTargetGuid());
        const auto* Npc = H->EntityManager.FindUnit(Guid);
        if (Npc && (Npc->GetNpcFlags() & (WowNpcFlags::TRAINER | WowNpcFlags::TRAINER_CLASS | WowNpcFlags::TRAINER_PROF))) H->RequestTrainerList(Guid);
        return 0;
    });
    lua_register(L, "CloseTrainer", [](lua_State* S)
    {
        if (auto* H = Packets(S)) H->CloseTrainer();
        ViewFor(S);
        return 0;
    });
    lua_register(L, "UnitCharacterPoints", [](lua_State* S)
    {
        const auto* Unit = ResolveUnitToken(S);
        lua_pushinteger(S, Unit && Unit->IsPlayer() ? Unit->GetField(PlayerField::CHARACTER_POINTS1) : 0);
        lua_pushinteger(S, Unit && Unit->IsPlayer() ? Unit->GetField(PlayerField::CHARACTER_POINTS2) : 0);
        return 2;
    });
}
#else
int WowLuaApi::SetTrainerServiceTooltip(lua_State*, int64) { return 0; }
void WowLuaApi::RegisterTrainerApi(lua_State*) {}
#endif
