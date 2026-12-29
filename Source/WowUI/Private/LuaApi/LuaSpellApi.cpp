#include "LuaApiRegistry.h"
#include "../WowModifiedClicks.h"
#include "WowConnectionManager.h"
#include "WowOpcodes.h"
#include "WowEntityManager.h"
#include "WowFrameManager.h"
#include "WowEventSystem.h"
#include "Formats/DbcParser.h"
#include "Formats/Dbc/DbcStore.h"
#include "Mpq/MpqManager.h"

struct FWowSpellBookView
{
    struct FTab { FString Name,Texture; uint32 Skill = 0; int32 Offset=0,Count=0,HighestOffset=0,HighestCount=0; };
    TArray<FTab> Tabs;
    TArray<uint32> Spells;
    TArray<int32> HighestSlots;
    TSet<uint32> Known;
    uint8 Class=0,Race=0;
};
struct FWowPetSpellBookView
{
    uint64 Guid = 0;
    uint8 Race = 0;
    uint8 Class = 0;
    TArray<uint32> KnownSpells;
    TArray<uint32> Spells;
};

#if __has_include("lua.h")
extern "C" {
#include "lua.h"
#include "lauxlib.h"
}
namespace
{
constexpr uint32 MountSkill = 777;
constexpr uint32 CritterSkill = 778;

int32 ProgressionRank(const FSpellDbcEntry& S)
{
    return S.ProgressionRank();
}
bool VisibleInBook(const FSpellDbcEntry& S)
{
    if((S.Attributes&0xa0) || (S.AttributesEx4&0x8000) || S.EffectApplyAuraName[0]==78) return false;
    if(const auto* Abilities=FDbcStore::Get().SpellBook().Abilities(S.ID)) for(const auto& A:*Abilities) if(A.Skill==MountSkill || A.Skill==CritterSkill) return false;
    return true;
}
void RegisterSpell(lua_State* L,const char* Name,lua_CFunction Function) { lua_pushcfunction(L,Function); lua_setglobal(L,Name); }
TArray<uint32> Forms(FWowLuaContext* C)
{
    TArray<uint32> Result; if(!C || !C->ConnectionManager) return Result;
    for(uint32 Id:C->ConnectionManager->PacketHandler.KnownSpells) if(const auto* Spell=FDbcStore::Get().Spells().GetById(Id))
        for(int32 I=0;I<3;++I) if(Spell->Effect[I]==6 && Spell->EffectApplyAuraName[I]==36) { Result.Add(Id); break; }
    Result.Sort([](uint32 A,uint32 B) { return FDbcStore::Get().Spells().GetById(A)->EffectMiscValue[0]<FDbcStore::Get().Spells().GetById(B)->EffectMiscValue[0]; });
    return Result;
}
uint32 Form(lua_State* L, int32 Argument = 1)
{
    const double Slot = luaL_checknumber(L, Argument);
    const auto List = Forms(WowLuaApi::GetContext(L));
    return Slot >= 1 && Slot < List.Num() + 1.0 ? List[static_cast<int32>(Slot) - 1] : 0;
}
TArray<uint32> CompanionsForSkill(FWowLuaContext* C, uint32 Skill)
{
    TArray<uint32> Result;
    if(!Skill || !C || !C->ConnectionManager) return Result;
    for(uint32 Id:C->ConnectionManager->PacketHandler.KnownSpells) if(const auto* Abilities=FDbcStore::Get().SpellBook().Abilities(Id))
        for(const auto& A:*Abilities) if(A.Skill==Skill && FDbcStore::Get().Spells().GetById(Id)) { Result.Add(Id); break; }
    Result.Sort([](uint32 A,uint32 B){return FDbcStore::Get().Spells().GetById(A)->SpellName<FDbcStore::Get().Spells().GetById(B)->SpellName;}); return Result;
}
uint32 ReadCompanionSkill(lua_State* L)
{
    const char* Kind = lua_tostring(L, 1);
    if (!Kind) return 0;
    if (FCStringAnsi::Stricmp(Kind, "MOUNT") == 0) return MountSkill;
    if (FCStringAnsi::Stricmp(Kind, "CRITTER") == 0) return CritterSkill;
    return 0;
}

uint32 ResolveCompanionSpell(lua_State* L, const char* Usage)
{
    const uint32 Skill = ReadCompanionSkill(L);
    const double Slot = lua_tonumber(L, 2);
    // Test the representation before comparing with zero. Optimized Win64
    // builds can take the equality branch for an unordered comparison.
    if (Skill && !FMath::IsFinite(Slot)) return 0;
    if (!Skill || Slot == 0)
    {
        luaL_error(L, "%s", Usage);
        return 0;
    }

    const auto List = CompanionsForSkill(WowLuaApi::GetContext(L), Skill);
    return Slot >= 1 && Slot < List.Num() + 1.0 ? List[static_cast<int32>(Slot) - 1] : 0;
}
FWowSpellBookView* Book(FWowLuaContext* C)
{
    if(!C || !C->ConnectionManager) return nullptr;
    const auto* P=C->EntityManager?C->EntityManager->GetLocalPlayer():nullptr;
    const auto& Known=C->ConnectionManager->PacketHandler.KnownSpells;
    if(C->SpellBook && C->SpellBook->Class==(P?P->GetClassId():0) && C->SpellBook->Race==(P?P->GetRaceId():0) && C->SpellBook->Known.Num()==Known.Num() && C->SpellBook->Known.Includes(Known)) return C->SpellBook.Get();
    C->SpellBook=MakeShared<FWowSpellBookView>(); auto* B=C->SpellBook.Get(); B->Known=Known; B->Class=P?P->GetClassId():0; B->Race=P?P->GetRaceId():0;
    const auto& D=FDbcStore::Get(); TMap<uint32,TArray<uint32>> Groups;
    Groups.Add(0);
    for(const uint32 Id:Known)
    {
        const auto* S=D.Spells().GetById(Id); if(!S || !VisibleInBook(*S)) continue;
        const uint32 Group=D.SpellBook().DisplaySkill(Id,B->Race,B->Class);
        Groups.FindOrAdd(Group).Add(Id);
    }
    TArray<uint32> Keys; Groups.GetKeys(Keys); Keys.Sort([&](uint32 A,uint32 Z) { if(A==0 || Z==0) return A==0 && Z!=0; const auto* X=D.SpellBook().Skill(A); const auto* Y=D.SpellBook().Skill(Z); return X && Y?X->Name.Compare(Y->Name,ESearchCase::IgnoreCase)<0:A<Z; });
    if(Keys.Num()>8) { for(int32 I=8; I<Keys.Num(); ++I) Groups[0].Append(Groups[Keys[I]]); Keys.SetNum(8); }
    for(uint32 Key:Keys)
    {
        auto& Ids=Groups[Key];
        Ids.Sort([&](uint32 A,uint32 Z){ const auto* X=D.Spells().GetById(A); const auto* Y=D.Spells().GetById(Z); const int32 Name=X->SpellName.Compare(Y->SpellName,ESearchCase::IgnoreCase); if(Name) return Name<0; const int32 RankX=ProgressionRank(*X),RankY=ProgressionRank(*Y); const uint32 RX=RankX?RankX:X->SpellLevel,RY=RankY?RankY:Y->SpellLevel; return RX==RY?A<Z:RX<RY; });
        FWowSpellBookView::FTab Tab; Tab.Skill=Key; Tab.Name=TEXT("General"); Tab.Texture=TEXT("Interface\\Icons\\Ability_Kick");
        if(const auto* Skill=D.SpellBook().Skill(Key)) { Tab.Name=Skill->Name; if(const auto* Icon=D.SpellIcons().GetById(Skill->Icon)) Tab.Texture=Icon->TexturePath; }
        Tab.Offset=B->Spells.Num(); Tab.Count=Ids.Num(); B->Spells.Append(Ids); B->Tabs.Add(MoveTemp(Tab));
    }
    for(int32 I=0; I<Keys.Num(); ++I)
    {
        auto& Tab=B->Tabs[I]; Tab.HighestOffset=B->HighestSlots.Num(); const auto& Ids=Groups[Keys[I]];
        for(int32 J=0;J<Ids.Num();++J)
        {
            if(J+1<Ids.Num()) { const auto* Current=D.Spells().GetById(Ids[J]); const auto* Next=D.Spells().GetById(Ids[J+1]); if(Current->SpellName==Next->SpellName && ProgressionRank(*Next)>0) continue; }
            B->HighestSlots.Add(Tab.Offset+J);
        }
        Tab.HighestCount=B->HighestSlots.Num()-Tab.HighestOffset;
    }
    return B;
}
const FWowPetActionBarState* ActivePetBook(const FWowLuaContext* Context)
{
    const auto* Packets = Context && Context->ConnectionManager ? &Context->ConnectionManager->PacketHandler : nullptr;
    return Packets && Packets->HasOrdinaryPetActionBar() ? &Packets->PetActionBar : nullptr;
}

const FWowPetSpellBookView* PetBook(FWowLuaContext* Context)
{
    const auto* Bar = ActivePetBook(Context);
    const auto& Dbc = FDbcStore::Get();
    // Both the spell flags and the skill sort order arrive in LoadDeferred.
    if (!Bar || !Dbc.IsDeferredLoaded()) return nullptr;
    const auto* Player = Context->EntityManager ? Context->EntityManager->GetLocalPlayer() : nullptr;
    const uint8 Race = Player ? Player->GetRaceId() : 0;
    const uint8 Class = Player ? Player->GetClassId() : 0;
    if (const auto* View = Context->PetSpellBook.Get();
        View && View->Guid == Bar->PetGuid && View->Race == Race && View->Class == Class &&
        View->KnownSpells == Bar->KnownSpells) return View;

    Context->PetSpellBook = MakeShared<FWowPetSpellBookView>();
    auto& View = *Context->PetSpellBook;
    View.Guid = Bar->PetGuid;
    View.Race = Race;
    View.Class = Class;
    View.KnownSpells = Bar->KnownSpells;

    struct FDisplaySpell
    {
        const FSpellDbcEntry* Spell;
        int32 Tab;
        uint32 Rank;
    };
    const auto* PlayerBook = Book(Context);
    TArray<FDisplaySpell, TInlineAllocator<32>> Display;
    for (const uint32 Id : View.KnownSpells)
    {
        const auto* Spell = Dbc.Spells().GetById(Id);
        // 12340 applies these two visibility flags to the learned pet list.
        // A visible passive still belongs in the book.
        if (!Spell || (Spell->Attributes & 0x80) || (Spell->AttributesEx4 & 0x8000)) continue;

        int32 Tab = 0;
        if (PlayerBook)
        {
            const uint32 Skill = Dbc.SpellBook().DisplaySkill(Id, Race, Class);
            Tab = PlayerBook->Tabs.IndexOfByPredicate([Skill](const auto& Entry) { return Entry.Skill == Skill; });
            if (Tab == INDEX_NONE) Tab = PlayerBook->Tabs.Num();
        }
        const int32 Rank = ProgressionRank(*Spell);
        Display.Add({Spell, Tab, Rank > 0 ? uint32(Rank) : Spell->SpellLevel});
    }
    Display.StableSort([](const FDisplaySpell& A, const FDisplaySpell& B)
    {
        if (A.Tab != B.Tab) return A.Tab < B.Tab;
        const int32 Name = A.Spell->SpellName.Compare(B.Spell->SpellName, ESearchCase::IgnoreCase);
        if (Name) return Name < 0;
        if (A.Rank && B.Rank) return A.Rank < B.Rank;
        return A.Spell->Rank.Compare(B.Spell->Rank, ESearchCase::IgnoreCase) < 0;
    });
    View.Spells.Reserve(Display.Num());
    for (const auto& Entry : Display) View.Spells.Add(Entry.Spell->ID);
    return &View;
}

bool HasPetSpell(const FWowPetActionBarState& Bar, uint32 Spell)
{
    return Bar.KnownSpells.Contains(Spell) || Bar.ActionSlots.ContainsByPredicate([Spell](const FWowPetActionSlot& Slot) {
        return Slot.IsSpell() && Slot.ActionId == Spell;
    });
}

bool UsesPetSpellbook(lua_State* L, int32 Index)
{
    return lua_type(L, Index + 1) == LUA_TSTRING && FCStringAnsi::Stricmp(lua_tostring(L, Index + 1), "pet") == 0;
}
uint32 Resolve(lua_State* L,int32 Index=1)
{
    auto* C=WowLuaApi::GetContext(L);
    if(UsesPetSpellbook(L, Index))
    {
        const double Number = luaL_checknumber(L, Index);
        const auto* View = PetBook(C);
        if (!View || !(Number >= 1 && Number < View->Spells.Num() + 1.0)) return 0;
        return View->Spells[static_cast<int32>(Number) - 1];
    }
    if(lua_type(L,Index+1)==LUA_TSTRING && FCStringAnsi::Stricmp(lua_tostring(L,Index+1),"spell")==0)
    {
        const int32 Slot=luaL_checkinteger(L,Index)-1; auto* B=Book(C); return B && B->Spells.IsValidIndex(Slot)?B->Spells[Slot]:0;
    }
    if (lua_isnumber(L, Index))
    {
        const double Number = lua_tonumber(L, Index);
        return Number >= 1 && Number <= MAX_uint32 ? static_cast<uint32>(Number) : 0;
    }
    const FString Name=UTF8_TO_TCHAR(luaL_optstring(L,Index,"")); uint32 Found=0;
    if(C && C->ConnectionManager) for(uint32 Id:C->ConnectionManager->PacketHandler.KnownSpells)
        if(const auto* Spell=FDbcStore::Get().Spells().GetById(Id); Spell && Spell->SpellName.Equals(Name,ESearchCase::IgnoreCase)) Found=FMath::Max(Found,Id);
    return Found;
}

uint32 ResolvePetAutocastSpell(lua_State* L)
{
    if (lua_isnumber(L, 1)) return UsesPetSpellbook(L, 1) ? Resolve(L) : 0;
    const auto* View = PetBook(WowLuaApi::GetContext(L));
    if (!View) return 0;
    if (lua_type(L, 1) != LUA_TSTRING) return 0;

    FString Name = UTF8_TO_TCHAR(lua_tostring(L, 1));
    Name.TrimStartAndEndInline();
    Name.RemoveFromStart(TEXT("!"));
    const auto Lookup = [&](const FString& SpellName, const FString& Rank)
    {
        const FSpellDbcEntry* Best = nullptr;
        for (uint32 Id : View->Spells)
        {
            const auto* Spell = FDbcStore::Get().Spells().GetById(Id);
            if (!Spell || !Spell->SpellName.Equals(SpellName, ESearchCase::IgnoreCase) ||
                (!Rank.IsEmpty() && !Spell->Rank.Equals(Rank, ESearchCase::IgnoreCase))) continue;
            const int32 SpellRank = ProgressionRank(*Spell);
            const int32 BestRank = Best ? ProgressionRank(*Best) : 0;
            if (!Best || SpellRank > BestRank || (SpellRank == BestRank && Spell->ID > Best->ID)) Best = Spell;
        }
        return Best ? Best->ID : 0u;
    };

    const char* RankString = lua_tostring(L, 2);
    const FString Rank = RankString ? UTF8_TO_TCHAR(RankString) : TEXT("");
    if (!Rank.IsEmpty() && !UsesPetSpellbook(L, 1) && !WowLuaApi::ResolveUnitTokenGuid(L, 2)) return Lookup(Name, Rank);
    if (const uint32 Id = Lookup(Name, FString())) return Id;

    int32 Open = INDEX_NONE;
    if (!Name.EndsWith(TEXT(")")) || !Name.FindLastChar('(', Open)) return 0;
    return Lookup(Name.Left(Open).TrimEnd(), Name.Mid(Open + 1, Name.Len() - Open - 2));
}

int SetPetBookAutocast(lua_State* L, TOptional<bool> Enabled)
{
    const auto* Context = WowLuaApi::GetContext(L);
    if (const uint32 Spell = ResolvePetAutocastSpell(L)) Context->ConnectionManager->SetPetSpellAutocast(Spell, Enabled);
    return 0;
}

using EModifier = FWowPacketHandler::ESpellModifierOp;

const FWowItemTemplate* EquippedItemTemplate(const FWowLuaContext* Context, const FWowPlayerEntity* Player, int32 Slot)
{
    if (!Context || !Context->ConnectionManager || !Context->EntityManager || !Player) return nullptr;
    const auto* Item = Context->EntityManager->FindItem(Player->GetEquipmentItemGuid(Slot));
    return Item ? Context->ConnectionManager->PacketHandler.ItemTemplates.Find(Item->Entry) : nullptr;
}

int32 SpellRankLevel(const FWowEntity* Caster, const FSpellDbcEntry& Spell)
{
    if (!Caster) return 0;
    const int32 Level = FMath::Max(0, int32(Caster->GetField(UnitField::LEVEL)));
    return Spell.MaxLevel ? FMath::Min(Level, int32(Spell.MaxLevel)) : Level;
}

int32 PowerBase(const FWowEntity& Caster, int32 Type)
{
    switch (Type)
    {
    case -2: return int32(Caster.GetField(UnitField::BASE_HEALTH));
    case 0: return int32(Caster.GetField(UnitField::BASE_MANA));
    case 1: case 6: return 1000;
    case 2: case 3: return 100;
    case 5: return 1;
    default: return 0;
    }
}

double SpellCost(const FSpellDbcEntry& Spell, const FWowEntity& Caster, const FWowPlayerEntity* Player,
    const FWowLuaContext* Context, const FWowPacketHandler* Packets, int32 RankOffset)
{
    double Cost = int32(Spell.ManaCost) + double(Spell.ManaCostPerLevel) * RankOffset;
    Cost += int64(Spell.ManaCostPercentage) * PowerBase(Caster, int32(Spell.PowerType)) / 100;
    if (Player && Player->Guid == Caster.Guid && (Spell.AttributesEx4 & 0x400))
    {
        const auto* Weapon = EquippedItemTemplate(Context, Player, Spell.AttributesEx3 & 0x01000000 ? 16 : 15);
        const uint32 Delay = Weapon && Weapon->Delay ? Weapon->Delay : 2000;
        Cost += Delay / 100;
    }
    TOptional<int32> SchoolFlat;
    TOptional<double> SchoolMultiplier;
    for (uint16 School = 0; School < 7; ++School)
    {
        if (!(Spell.SchoolMask & (1u << School))) continue;
        const int32 Flat = int32(Caster.GetField(UnitField::POWER_COST_MODIFIER + School));
        const double Multiplier = Caster.GetFieldFloat(UnitField::POWER_COST_MULTIPLIER + School);
        if (!SchoolFlat || Flat < *SchoolFlat) SchoolFlat = Flat;
        if (FMath::IsFinite(Multiplier) && (!SchoolMultiplier || Multiplier < *SchoolMultiplier)) SchoolMultiplier = Multiplier;
    }
    Cost = FMath::RoundToDouble((Cost + SchoolFlat.Get(0)) * (1.0 + SchoolMultiplier.Get(0.0)));
    if (Packets) Cost = Packets->ApplySpellModifier(Spell, EModifier::Cost, Cost);
    return FMath::Max(0.0, Cost);
}

double SpellCastTimeMs(const FSpellDbcEntry& Spell, const FSpellDbc& Data, const FWowEntity* Caster,
    const FWowPlayerEntity* Player, const FWowLuaContext* Context, const FWowPacketHandler* Packets, int32 RankOffset)
{
    if (Spell.Attributes & 0x40) return 0;
    const auto* Timing = Data.GetCastTiming(Spell.CastingTimeIndex);
    if (!Timing) return 0;
    double Time = FMath::Max(double(Timing->MinimumMs), Timing->BaseMs + double(Timing->PerLevelMs) * RankOffset);
    if (Packets) Time = Packets->ApplySpellModifier(Spell, EModifier::CastTime, Time);
    if (Caster && Time > 0 && !(Spell.Attributes & 0x30) && !(Spell.AttributesEx3 & 0x20000000))
    {
        const float Speed = Caster->GetFieldFloat(UnitField::MOD_CAST_SPEED);
        if (FMath::IsFinite(Speed) && Speed > 0) Time *= Speed;
    }
    if (Spell.Attributes & 2)
    {
        Time += 500;
        if (Caster == Player && Player)
            if (const auto* Weapon = EquippedItemTemplate(Context, Player, 17); Weapon && Weapon->Delay)
                if (const uint32 Speed = Caster->GetField(UnitField::RANGED_ATTACK_TIME)) Time *= double(Speed) / Weapon->Delay;
    }
    return FMath::RoundToDouble(FMath::Max(0.0, Time));
}

bool UsesFriendlyRange(const FSpellDbcEntry& Spell)
{
    if (Spell.Targets & 0x100) return true;
    if (Spell.Targets & 0x80) return false;
    static constexpr uint32 Harmful[] = {2, 6, 15, 16, 24, 28, 53, 54, 93};
    static constexpr uint32 Helpful[] = {3, 4, 5, 20, 21, 27, 29, 30, 31, 33, 34, 35, 45, 56, 57, 58, 59, 61, 62};
    for (int32 Index = 0; Index < 3; ++Index)
        for (const uint32 Target : {Spell.EffectImplicitTargetA[Index], Spell.EffectImplicitTargetB[Index]})
            if (MakeArrayView(Harmful).Contains(Target)) return false;
    for (int32 Index = 0; Index < 3; ++Index)
        for (const uint32 Target : {Spell.EffectImplicitTargetA[Index], Spell.EffectImplicitTargetB[Index]})
            if ((Target == 1 && Spell.EffectApplyAuraName[Index] != 4) || MakeArrayView(Helpful).Contains(Target)) return true;
    return false;
}

int SpellInfo(lua_State* L)
{
    const auto& Dbc = FDbcStore::Get();
    const auto* Spell = Dbc.Spells().GetById(Resolve(L));
    if (!Spell) return 0;
    auto* Context = WowLuaApi::GetContext(L);
    const auto* Player = Context && Context->EntityManager ? Context->EntityManager->GetLocalPlayer() : nullptr;
    const auto* Packets = Context && Context->ConnectionManager ? &Context->ConnectionManager->PacketHandler : nullptr;
    const bool bPet = UsesPetSpellbook(L, 1);
    const FWowEntity* Caster = Player;
    if (bPet)
    {
        const uint64 Charm = Player ? Player->GetField64(UnitField::CHARM) : 0;
        Caster = Player ? Context->EntityManager->FindUnit(Charm ? Charm : Player->GetField64(UnitField::SUMMON)) : nullptr;
    }

    lua_pushstring(L, TCHAR_TO_UTF8(*Spell->SpellName));
    lua_pushstring(L, TCHAR_TO_UTF8(*Spell->Rank));
    const FString Icon = WowLuaApi::SpellIconForUi(Context, Spell->ID);
    if (Icon.IsEmpty() && ((Spell->Effect[0] == 78) || ((Spell->Attributes & 2) && (Spell->AttributesEx2 & 0x20)))) lua_pushnil(L);
    else lua_pushstring(L, TCHAR_TO_UTF8(*Icon));
    static constexpr int32 PowerDivisor[] = {1, 10, 1, 1, 1000, 1, 10};
    const int32 Divisor = Spell->PowerType < UE_ARRAY_COUNT(PowerDivisor) ? PowerDivisor[Spell->PowerType] : 1;
    const int32 RankOffset = SpellRankLevel(Caster, *Spell) - int32(Spell->BaseLevel);
    double PerSecond = Caster ? Spell->ManaPerSecond + double(Spell->ManaPerSecondPerLevel) * RankOffset : 0.0;
    if (PerSecond > 0 && Packets) PerSecond = Packets->ApplySpellModifier(*Spell, EModifier::Cost, PerSecond, false);
    const int32 DisplayPerSecond = int32(FMath::Clamp(PerSecond / Divisor, 0.0, double(MAX_int32)));
    const double Cost = Caster ? SpellCost(*Spell, *Caster, Player, Context, Packets, RankOffset) : double(MAX_uint32);
    lua_pushnumber(L, DisplayPerSecond > 0 ? double(DisplayPerSecond) : FMath::FloorToDouble(Cost / Divisor));
    lua_pushboolean(L, DisplayPerSecond > 0);
    lua_pushinteger(L, int32(Spell->PowerType));
    lua_pushnumber(L, SpellCastTimeMs(*Spell, Dbc.Spells(), Caster, Player, Context, Packets, RankOffset));
    if (!Player || !Caster) return 7;

    double Min = 0.0, Max = 0.0;
    if (const auto* Range = Dbc.Spells().GetRange(Spell->RangeIndex); Range && !(Range->Flags & 1))
    {
        if (Spell->IsNextMeleeSwing()) Max = 100.0;
        else
        {
            const int32 Side = UsesFriendlyRange(*Spell) ? 1 : 0;
            Min = Range->Min[Side] + (Range->Flags & 2 ? 5.0 : 0.0);
            Max = Range->Max[Side];
            if (Packets) Max = Packets->ApplySpellModifier(*Spell, EModifier::Range, Max);
        }
    }
    lua_pushnumber(L, Min);
    lua_pushnumber(L, FMath::Max(0.0, Max));
    return 9;
}

int SpellLink(lua_State* L)
{
    const uint32 Id = Resolve(L);
    const auto* Spell = FDbcStore::Get().Spells().GetById(Id);
    if (!Spell || (Spell->Attributes & 0x180) == 0x180)
    {
        lua_pushnil(L);
        lua_pushnil(L);
        return 2;
    }
    const FString Link = FString::Printf(TEXT("|cff71d5ff|Hspell:%u|h[%s]|h|r"), Id, *Spell->SpellName);
    lua_pushstring(L, TCHAR_TO_UTF8(*Link));
    lua_pushnil(L);
    return 2;
}

int SpellName(lua_State* L)
{
    const auto* S=FDbcStore::Get().Spells().GetById(Resolve(L));
    if(!S) { lua_pushnil(L); return 1; }
    lua_pushstring(L,TCHAR_TO_UTF8(*S->SpellName)); lua_pushstring(L,TCHAR_TO_UTF8(*S->Rank)); return 2;
}
int SpellTexture(lua_State* L)
{
    const auto* S=FDbcStore::Get().Spells().GetById(Resolve(L)); const auto* Icon=S?FDbcStore::Get().SpellIcons().GetById(S->SpellIconID):nullptr;
    if(Icon) lua_pushstring(L,TCHAR_TO_UTF8(*Icon->TexturePath)); else lua_pushnil(L); return 1;
}

constexpr uint32 PossessAura = 2;
constexpr uint32 CharmAura = 6;
constexpr uint32 PossessPetAura = 128;
constexpr uint32 ControlVehicleAura = 236;
constexpr uint32 SummonEffect = 28;
constexpr uint32 PuppetSummonControl = 3;

bool IsPuppetSummon(lua_State* L, const FWowLuaContext& Context, uint32 PropertiesId)
{
    constexpr char CacheKey[] = "IdleWow.PuppetSummonProperties";
    lua_getfield(L, LUA_REGISTRYINDEX, CacheKey);
    if (lua_isnil(L, -1))
    {
        lua_pop(L, 1);
        const auto* Mpq = Context.FrameManager ? Context.FrameManager->GetMpqManager() : nullptr;
        if (!Mpq || !Mpq->IsInitialized()) return false;

        lua_newtable(L);
        TArray<uint8> Data;
        FDbcParser Properties;
        if (Mpq->ReadFile(TEXT("DBFilesClient\\SummonProperties.dbc"), Data) && Properties.Parse(Data) && Properties.GetFieldCount() >= 2)
        {
            for (uint32 Row = 0; Row < Properties.GetRecordCount(); ++Row)
            {
                if (Properties.GetUInt(Row, 1) != PuppetSummonControl) continue;
                lua_pushboolean(L, true);
                lua_rawseti(L, -2, Properties.GetUInt(Row, 0));
            }
        }
        lua_pushvalue(L, -1);
        lua_setfield(L, LUA_REGISTRYINDEX, CacheKey);
    }

    lua_rawgeti(L, -1, PropertiesId);
    const bool bPuppet = lua_toboolean(L, -1) != 0;
    lua_pop(L, 2);
    return bPuppet;
}

const FSpellDbcEntry* FindPossessionSpell(lua_State* L)
{
    const auto* Context = WowLuaApi::GetContext(L);
    const auto* Player = Context && Context->EntityManager ? Context->EntityManager->GetLocalPlayer() : nullptr;
    const auto& Dbc = FDbcStore::Get();
    if (!Player || !Dbc.IsDeferredLoaded()) return nullptr;

    const uint64 Charm = Player->GetField64(UnitField::CHARM);
    const uint64 ControlledUnit = Charm ? Charm : Player->GetField64(UnitField::SUMMON);
    for (const FAuraInfo& Aura : Player->Auras)
    {
        if (!Aura.bActive || (Aura.Flags & 0x80)) continue; // Negative auras do not grant possession.
        const auto* Spell = Dbc.Spells().GetById(Aura.SpellId);
        if (!Spell) continue;
        for (int32 Index = 0; Index < UE_ARRAY_COUNT(Spell->Effect); ++Index)
        {
            const uint32 AuraType = Spell->EffectApplyAuraName[Index];
            if (AuraType == PossessAura || AuraType == CharmAura || AuraType == PossessPetAura ||
                (AuraType == ControlVehicleAura && ControlledUnit && Player->Movement.TransportGuid == ControlledUnit)) return Spell;
            if (Spell->Effect[Index] == SummonEffect && IsPuppetSummon(L, *Context, Spell->EffectMiscValueB[Index])) return Spell;
        }
    }
    return nullptr;
}

bool ShowsPossessionBar(const FSpellDbcEntry* Spell)
{
    if (!Spell) return false;
    for (const uint32 Effect : Spell->EffectApplyAuraName)
        if (Effect == ControlVehicleAura) return false;
    return true;
}

double SpellRemainingCooldown(const FWowLuaContext* Context, uint32 SpellId)
{
    const auto* Cooldown = Context->ConnectionManager ? Context->ConnectionManager->PacketHandler.GetActiveSpellCooldown(SpellId) : nullptr;
    return Cooldown && !Cooldown->bOnHold ? Cooldown->End() - FPlatformTime::Seconds() : 0.0;
}

int SetRankedTooltip(lua_State* L, FWowFrameManager& Frames, uint32 SpellId, int32 Level, double Remaining, bool bBrief)
{
    lua_getfield(L, 1, "__handle");
    const int64 Handle = lua_tointeger(L, -1);
    lua_pop(L, 1);
    const uint32 Seconds = Remaining >= 60 ? FMath::CeilToInt(Remaining) : FMath::Max(0, FMath::FloorToInt(Remaining));
    const FString CooldownText = Remaining > 0 ? WowLuaApi::FormatTooltipDuration(L, TEXT("ITEM_COOLDOWN_TIME"), Seconds) : FString();
    Frames.TooltipSetSpell(Handle, SpellId, Level, false, nullptr,
        bBrief ? ETooltipSpellStyle::RankOnTitleBrief : ETooltipSpellStyle::RankOnTitle, CooldownText);
    if (Remaining > 0) lua_pushnumber(L, 1);
    else lua_pushnil(L);
    return 1;
}
}
FString WowLuaApi::SpellIconForUi(FWowLuaContext* Context, uint32 SpellId)
{
    const auto& Dbc = FDbcStore::Get();
    const auto* Spell = Dbc.Spells().GetById(SpellId);
    if (!Spell) return {};
    const auto* Player = Context && Context->EntityManager ? Context->EntityManager->GetLocalPlayer() : nullptr;
    const bool bMelee = Spell->Effect[0] == 78;
    const bool bRanged = (Spell->Attributes & 2) && (Spell->AttributesEx2 & 0x20);
    if (bMelee || bRanged)
    {
        if (!Player) return {};
        const bool bDisarmed = bRanged ? (Player->GetField(UnitField::FLAGS_2) & 0x400) != 0
                                      : (Player->GetField(UnitField::FLAGS) & 0x00200000) != 0;
        const auto* Weapon = bDisarmed ? nullptr : EquippedItemTemplate(Context, Player, bMelee ? 15 : 17);
        if (Weapon && (!bRanged || Weapon->Subclass != 16)) return WowLuaApi::ItemIconForUi(Context, Weapon->Id);
        return bMelee ? FString(TEXT("Interface\\Buttons\\Spell-Reset")) : FString();
    }
    const auto* Icon = Dbc.SpellIcons().GetById(Spell->SpellIconID);
    return Icon ? Icon->TexturePath : FString();
}

int WowLuaApi::PushSpellCooldown(lua_State* L, uint32 SpellId, bool bIncludeShared)
{
    const auto* C=GetContext(L);
    const auto* Info=C && C->ConnectionManager?C->ConnectionManager->PacketHandler.GetActiveSpellCooldown(SpellId, bIncludeShared):nullptr;
    lua_pushnumber(L, Info ? (Info->bOnHold ? FPlatformTime::Seconds() : Info->Start) : 0);
    lua_pushnumber(L, Info ? Info->Duration : 0);
    lua_pushinteger(L, Info && Info->bOnHold ? 0 : 1);
    return 3;
}
int WowLuaApi::PushPetSpellCooldown(lua_State* L, uint32 SpellId)
{
    const auto* Context = GetContext(L);
    const auto* Bar = Context && Context->ConnectionManager ? &Context->ConnectionManager->PacketHandler.PetActionBar : nullptr;
    if (Bar && SpellId)
    {
        const double Now = FPlatformTime::Seconds();
        if (Bar->HeldSpellCooldowns.Contains(SpellId))
        {
            const auto* Spell = FDbcStore::Get().Spells().GetById(SpellId);
            lua_pushnumber(L, Now);
            lua_pushnumber(L, Spell ? FMath::Max(Spell->RecoveryTime, Spell->CategoryRecoveryTime) / 1000.0 : 0);
            lua_pushinteger(L, 0);
            return 3;
        }
        if (const auto* Cooldown = Bar->SpellCooldowns.Find(SpellId); Cooldown && Cooldown->Remaining(Now) > 0.0)
        {
            lua_pushnumber(L, Cooldown->Start);
            lua_pushnumber(L, Cooldown->Duration);
            lua_pushinteger(L, 1);
            return 3;
        }
    }

    lua_pushnumber(L, 0);
    lua_pushnumber(L, 0);
    lua_pushinteger(L, 1);
    return 3;
}

int WowLuaApi::SetSpellTooltip(lua_State* L)
{
    auto* C=GetContext(L); if(!C || !C->FrameManager) return 0;
    const uint32 Id=Resolve(L,2); lua_getfield(L,1,"__handle"); const int64 H=lua_tointeger(L,-1); lua_pop(L,1);
    const auto* P=C->EntityManager?C->EntityManager->GetLocalPlayer():nullptr;
    if (UsesPetSpellbook(L, 2))
    {
        const auto* Bar = ActivePetBook(C);
        const auto* Pet = Bar && C->EntityManager ? C->EntityManager->FindUnit(Bar->PetGuid) : nullptr;
        FString CooldownText;
        if (Bar && Id && !Bar->HeldSpellCooldowns.Contains(Id))
        {
            const auto* Cooldown = Bar->SpellCooldowns.Find(Id);
            const double Remaining = Cooldown ? Cooldown->Remaining(FPlatformTime::Seconds()) : 0.0;
            if (Remaining > 0.0)
                CooldownText = FormatTooltipDuration(L, TEXT("ITEM_COOLDOWN_TIME"),
                    Remaining >= 60.0 ? FMath::CeilToInt(Remaining) : FMath::FloorToInt(Remaining));
        }
        C->FrameManager->TooltipSetSpell(H, Id, Pet ? Pet->GetLevel() : 1, false, nullptr,
            ETooltipSpellStyle::Default, CooldownText);
        if (Id) lua_pushinteger(L, 1);
        else lua_pushnil(L);
        return 1;
    }
    C->FrameManager->TooltipSetSpell(H,Id,P?P->GetLevel():1); return 0;
}
int WowLuaApi::SetShapeshiftTooltip(lua_State* L)
{
    const uint32 SpellId = Form(L, 2);
    auto* Context = GetContext(L);
    const auto* Player = Context && Context->EntityManager ? Context->EntityManager->GetLocalPlayer() : nullptr;
    if (!SpellId || !Player || !Context->FrameManager)
    {
        lua_pushnil(L);
        return 1;
    }

    return SetRankedTooltip(L, *Context->FrameManager, SpellId, Player->GetLevel(), SpellRemainingCooldown(Context, SpellId),
        GetUiPreference(L, TEXT("cvar_ubertooltips"), 1) == 0);
}
int WowLuaApi::SetPetActionTooltip(lua_State* L)
{
    const double Slot = luaL_checknumber(L, 2);
    const auto* Context = GetContext(L);
    const auto* Bar = Context && Context->ConnectionManager ? &Context->ConnectionManager->PacketHandler.PetActionBar : nullptr;
    if (Context && Context->EntityManager && Context->FrameManager && Bar && Bar->HasActionBar() && Slot >= 1 && Slot < WOW_PET_ACTION_SLOT_COUNT + 1)
    {
        const int32 Index = static_cast<int32>(Slot) - 1;
        const auto* Action = Bar->GetSlot(Index);
        const auto* Pet = Context->EntityManager->FindUnit(Bar->PetGuid);
        if (Action && Action->IsSpell() && Action->ActionId && Pet && Context->EntityManager->GetLocalPlayer())
        {
            const auto* Spell = FDbcStore::Get().Spells().GetById(Action->ActionId);
            return SetRankedTooltip(L, *Context->FrameManager, Spell ? Spell->ID : 0, Pet->GetLevel(),
                Spell ? Bar->GetCooldownRemaining(Index) : 0, false);
        }
    }
    lua_pushnil(L);
    return 1;
}
int WowLuaApi::SetPossessionTooltip(lua_State* L)
{
    const double Slot = luaL_checknumber(L, 2);
    const auto* Context = GetContext(L);
    if (Slot >= 1 && Slot < 2 && Context && Context->FrameManager)
    {
        if (const auto* Spell = FindPossessionSpell(L))
        {
            const auto* Player = Context->EntityManager->GetLocalPlayer();
            return SetRankedTooltip(L, *Context->FrameManager, Spell->ID, Player->GetLevel(), SpellRemainingCooldown(Context, Spell->ID),
                GetUiPreference(L, TEXT("cvar_ubertooltips"), 1) == 0);
        }
    }
    lua_pushnil(L);
    return 1;
}
void WowLuaApi::UpdatePossessionState(lua_State* L)
{
    auto* Context = GetContext(L);
    if (!Context || !Context->EventSystem) return;
    const auto* Spell = FindPossessionSpell(L);
    const uint32 VisibleSpellId = ShowsPossessionBar(Spell) ? Spell->ID : 0;
    if (VisibleSpellId == Context->DisplayedPossessionSpellId) return;
    Context->DisplayedPossessionSpellId = VisibleSpellId;
    Context->EventSystem->FireEvent(TEXT("UPDATE_BONUS_ACTIONBAR"));
}
int WowLuaApi::SetAuraTooltip(lua_State* L,const char* DefaultFilter)
{
    auto* C=GetContext(L); if(!C || !C->FrameManager) return 0;
    lua_getfield(L,1,"__handle"); const int64 H=lua_tointeger(L,-1); lua_pop(L,1);
    const auto* Aura=FindUnitAura(L,2,DefaultFilter);
    C->FrameManager->TooltipSetSpell(H,Aura?Aura->SpellId:0,Aura?Aura->Level:1,true,Aura);
    if(!Aura)
    {
        // Match GameTooltip:Hide when the hovered aura is removed or expires.
        lua_pushnil(L); lua_setfield(L,1,"__tooltipOwner");
        C->FrameManager->GetTooltipState(H)->OwnerHandle=-1;
        return 0;
    }
    if(!Aura->DurationMs) return 0;
    const double Remaining=Aura->UpdatedAt+Aura->RemainingMs/1000.-FPlatformTime::Seconds();
    if(Remaining>0)
    {
        const int32 Unit=Remaining>=86400?86400:Remaining>=3600?3600:Remaining>=60?60:1;
        const char* Key=Unit==86400?"SPELL_TIME_REMAINING_DAYS":Unit==3600?"SPELL_TIME_REMAINING_HOURS":Unit==60?"SPELL_TIME_REMAINING_MIN":"SPELL_TIME_REMAINING_SEC";
        lua_getglobal(L,Key);
        if(lua_isstring(L,-1))
        {
            const FString Format=UTF8_TO_TCHAR(lua_tostring(L,-1));
            const FString Count=FString::FromInt(FMath::CeilToInt(Remaining/Unit));
            C->FrameManager->TooltipAddLine(H,Format.Replace(TEXT("%d"),*Count),1,1,1,false);
        }
        lua_pop(L,1);
    }
    return 0;
}
int WowLuaApi::PushCompanionSpellInfo(lua_State* L, uint32 SpellId)
{
    if (const auto* Abilities = FDbcStore::Get().SpellBook().Abilities(SpellId))
    {
        for (const auto& Ability : *Abilities)
        {
            if (Ability.Skill != MountSkill && Ability.Skill != CritterSkill) continue;
            lua_pushliteral(L, "companion");
            lua_pushinteger(L, CompanionsForSkill(GetContext(L), Ability.Skill).Find(SpellId) + 1);
            lua_pushstring(L, Ability.Skill == MountSkill ? "MOUNT" : "CRITTER");
            return 3;
        }
    }
    return 0;
}

int WowLuaApi::PushCursorSpellInfo(lua_State* L, uint32 SpellId)
{
    const int CompanionInfoCount = PushCompanionSpellInfo(L, SpellId);
    if (CompanionInfoCount) return CompanionInfoCount;

    auto* Context = GetContext(L);
    const auto* Player = Book(Context);
    int32 Slot = Player ? Player->Spells.Find(SpellId) : INDEX_NONE;
    bool bPet = false;
    if (Slot == INDEX_NONE)
    {
        if (const auto* View = PetBook(Context)) Slot = View->Spells.Find(SpellId);
        bPet = Slot != INDEX_NONE;
    }
    lua_pushliteral(L, "spell");
    lua_pushinteger(L, Slot + 1);
    lua_pushstring(L, bPet ? "pet" : "spell");
    return 3;
}

void WowLuaApi::RegisterSpellApi(lua_State* L)
{
    RegisterSpell(L, "GetSpellInfo", SpellInfo);
    RegisterSpell(L, "IsPossessBarVisible", [](lua_State* S) -> int
    {
        lua_pushboolean(S, ShowsPossessionBar(FindPossessionSpell(S)));
        return 1;
    });
    RegisterSpell(L, "GetPossessInfo", [](lua_State* S) -> int
    {
        const double Slot = luaL_checknumber(S, 1);
        if (Slot == 0) return luaL_argerror(S, 1, "nonzero slot expected");
        const auto* Spell = Slot >= 1 && Slot < 3 ? FindPossessionSpell(S) : nullptr;
        if (!Spell)
        {
            lua_pushnil(S);
            lua_pushnil(S);
            lua_pushnil(S);
            return 3;
        }

        const bool bCancel = Slot >= 2;
        const uint32 IconId = bCancel ? 693 : Spell->ActiveIconID ? Spell->ActiveIconID : Spell->SpellIconID;
        const auto* Icon = FDbcStore::Get().SpellIcons().GetById(IconId);
        if (Icon) lua_pushstring(S, TCHAR_TO_UTF8(*Icon->TexturePath));
        else lua_pushnil(S);
        lua_pushstring(S, TCHAR_TO_UTF8(*Spell->SpellName));
        lua_pushboolean(S, !bCancel || !(Spell->Attributes & 0x80000000u));
        return 3;
    });
    RegisterSpell(L, "GetNumCompanions", [](lua_State* S) -> int {
        const uint32 Skill = ReadCompanionSkill(S);
        if (!Skill) return luaL_error(S, "Usage: GetNumCompanions(type)");
        lua_pushinteger(S, CompanionsForSkill(GetContext(S), Skill).Num());
        return 1;
    });
    RegisterSpell(L, "GetCompanionInfo", [](lua_State* S) -> int {
        const uint32 SpellId = ResolveCompanionSpell(S, "Usage: GetCompanionInfo(type, index)");
        if (!SpellId) return 0;

        const auto& Dbc = FDbcStore::Get();
        const auto* Spell = Dbc.Spells().GetById(SpellId);
        uint32 Creature = 0;
        for (int32 Effect = 0; Effect < 3; ++Effect)
            if (Spell->Effect[Effect] == 28 || Spell->EffectApplyAuraName[Effect] == 78) Creature = Spell->EffectMiscValue[Effect];
        const auto* Context = GetContext(S);
        const auto* Player = Context->EntityManager ? Context->EntityManager->GetLocalPlayer() : nullptr;
        const bool bMount = ReadCompanionSkill(S) == MountSkill;
        bool bActive = false;
        if (Player && bMount)
        {
            bActive = Player->Auras.ContainsByPredicate([SpellId](const auto& Aura) {
                return Aura.bActive && Aura.SpellId == SpellId;
            });
        }
        else if (Player && Creature)
        {
            // Creature GUIDs carry their template entry before the separate object-create packet.
            const uint64 Critter = Player->GetField64(UnitField::CRITTER);
            bActive = static_cast<uint32>((Critter >> 24) & 0x00FFFFFFu) == Creature;
        }
        const auto* Icon = Dbc.SpellIcons().GetById(bActive && Spell->ActiveIconID ? Spell->ActiveIconID : Spell->SpellIconID);
        lua_pushinteger(S, Creature);
        lua_pushstring(S, TCHAR_TO_UTF8(*Spell->SpellName));
        lua_pushinteger(S, SpellId);
        lua_pushstring(S, Icon ? TCHAR_TO_UTF8(*Icon->TexturePath) : "");
        if (bActive) lua_pushinteger(S, 1);
        else lua_pushnil(S);
        return 5;
    });
    RegisterSpell(L, "PickupCompanion", [](lua_State* S) -> int {
        const uint32 SpellId = ResolveCompanionSpell(S, "Usage: PickupCompanion(type, index)");
        auto* Context = GetContext(S);
        if (!SpellId || !Context || !Context->ConnectionManager) return 0;

        auto& Connection = *Context->ConnectionManager;
        const bool bHadSpell = Connection.HasCursorSpellPayload();
        ClearGuildBankItemCursor(Context);
        if (Connection.HasCursorPayload()) Connection.ClearCursorPayload();
        if (!bHadSpell) Connection.PickupSpellCursor(SpellId);
        return 0;
    });
    RegisterSpell(L, "CallCompanion", [](lua_State* S) -> int {
        const uint32 SpellId = ResolveCompanionSpell(S, "Usage: CallCompanion(type, index)");
        auto* Context = GetContext(S);
        if (SpellId && Context && Context->ConnectionManager && Context->EntityManager)
        {
            Context->ConnectionManager->SendCastSpell(SpellId, Context->EntityManager->LocalPlayerGuid);
        }
        return 0;
    });
    RegisterSpell(L, "DismissCompanion", [](lua_State* S) -> int {
        const uint32 Skill = ReadCompanionSkill(S);
        if (!Skill) return luaL_error(S, "Usage: DismissCompanion(type)");
        auto* Context = GetContext(S);
        if (!Context || !Context->ConnectionManager) return 0;
        if (Skill == MountSkill)
        {
            Context->ConnectionManager->PacketHandler.RequestDismount();
            return 0;
        }
        const auto* Player = Context->EntityManager ? Context->EntityManager->GetLocalPlayer() : nullptr;
        const uint64 Guid = Player ? Player->GetField64(UnitField::CRITTER) : 0;
        if (Guid)
        {
            TArray<uint8> Data;
            Data.Append(reinterpret_cast<const uint8*>(&Guid), sizeof(Guid));
            Context->ConnectionManager->SendRawPacket(WowOpcode::CMSG_DISMISS_CRITTER, Data);
        }
        return 0;
    });
    RegisterSpell(L, "GetCompanionCooldown", [](lua_State* S) -> int {
        const uint32 Id = ResolveCompanionSpell(S, "Usage: GetCompanionCooldown(type, index)");
        return Id ? PushSpellCooldown(S, Id) : 0;
    });
    RegisterSpell(L,"GetNumSpellTabs",[](lua_State* S)->int { const auto* B=Book(GetContext(S)); lua_pushinteger(S,B?B->Tabs.Num():0); return 1; });
    RegisterSpell(L,"GetSpellTabInfo",[](lua_State* S)->int {
        const auto* B=Book(GetContext(S)); const int32 I=luaL_optinteger(S,1,1)-1;
        if(!B || !B->Tabs.IsValidIndex(I)) { lua_pushnil(S); lua_pushnil(S); for(int32 J=0; J<4; ++J) lua_pushinteger(S,0); return 6; }
        const auto& T=B->Tabs[I]; lua_pushstring(S,TCHAR_TO_UTF8(*T.Name)); lua_pushstring(S,TCHAR_TO_UTF8(*T.Texture));
        lua_pushinteger(S,T.Offset); lua_pushinteger(S,T.Count); lua_pushinteger(S,T.HighestOffset); lua_pushinteger(S,T.HighestCount); return 6;
    });
    RegisterSpell(L,"GetSpellName",SpellName); RegisterSpell(L,"GetSpellTexture",SpellTexture);
    RegisterSpell(L, "GetSpellLink", SpellLink);
    RegisterSpell(L, "IsUsableSpell", [](lua_State* S) -> int
    {
        auto* Context = GetContext(S);
        const uint32 Id = Resolve(S);
        bool bUsable = false;
        bool bNoPower = false;
        if (Id && Context && Context->ConnectionManager && Context->EntityManager)
        {
            const auto& Handler = Context->ConnectionManager->PacketHandler;
            const bool bPetBook = lua_isstring(S, 2) && FCStringAnsi::Strcmp(lua_tostring(S, 2), "pet") == 0;
            const auto* Caster = bPetBook ? Context->EntityManager->FindUnit(Handler.PetActionBar.PetGuid)
                                         : Context->EntityManager->GetLocalPlayer();
            if (Caster && (bPetBook || Handler.KnownSpells.Contains(Id)))
            {
                bNoPower = !Handler.HasSpellPower(*Caster, Id);
                bUsable = !bNoPower;
            }
        }
        lua_pushboolean(S, bUsable);
        lua_pushboolean(S, bNoPower);
        return 2;
    });
    RegisterSpell(L,"IsAutoRepeatSpell",[](lua_State* S)->int {
        const auto* Context=GetContext(S);
        const uint32 Spell=Resolve(S);
        lua_pushboolean(S,Spell && Context && Context->ConnectionManager && Context->ConnectionManager->PacketHandler.LocalAutoRepeatSpell==Spell);
        return 1;
    });
    RegisterSpell(L,"IsCurrentSpell",[](lua_State* S)->int {
        const auto* Context=GetContext(S);const uint32 Spell=Resolve(S);
        lua_pushboolean(S,Context && Context->ConnectionManager && Context->ConnectionManager->PacketHandler.IsLocalCurrentSpell(Spell));
        return 1;
    });
    RegisterSpell(L, "HasPetSpells", [](lua_State* S) -> int
    {
        auto* Context = GetContext(S);
        const auto* View = PetBook(Context);
        if (!View || View->Spells.IsEmpty())
        {
            lua_pushnil(S);
            lua_pushnil(S);
            return 2;
        }
        const auto* Player = Context->EntityManager ? Context->EntityManager->GetLocalPlayer() : nullptr;
        lua_pushinteger(S, View->Spells.Num());
        lua_pushstring(S, Player && Player->GetClassId() == 9 ? "DEMON" : "PET");
        return 2;
    });
    RegisterSpell(L, "GetSpellCooldown", [](lua_State* S) -> int
    {
        const auto* Context = GetContext(S);
        const auto* Bar = ActivePetBook(Context);
        const uint32 SpellId = Resolve(S);
        if (UsesPetSpellbook(S, 1)) return PushPetSpellCooldown(S, Bar ? SpellId : 0);

        if (Bar && SpellId && lua_gettop(S) == 1 && lua_isnumber(S, 1)
            && !Context->ConnectionManager->PacketHandler.KnownSpells.Contains(SpellId) && HasPetSpell(*Bar, SpellId))
        {
            return PushPetSpellCooldown(S, SpellId);
        }
        return PushSpellCooldown(S, SpellId, true);
    });
    RegisterSpell(L,"GetSpellAutocast",[](lua_State* S)->int {
        const auto* Bar = ActivePetBook(GetContext(S));
        const auto* Action = Bar ? Bar->KnownSpellActions.Find(ResolvePetAutocastSpell(S)) : nullptr;
        lua_pushboolean(S, Action && Action->IsAutocastCapable());
        lua_pushboolean(S, Action && Action->IsAutocastEnabled());
        return 2;
    });
    RegisterSpell(L,"IsSelectedSpell",[](lua_State* S)->int { auto* C=GetContext(S); const uint32 Id=Resolve(S); FString Type,Detail; int32 Selected=0; const bool Has=C && C->ConnectionManager && C->ConnectionManager->GetCursorInfo(Type,Selected,Detail); lua_pushboolean(S,Has && Type==TEXT("spell") && Selected==int32(Id)); return 1; });
    RegisterSpell(L,"GetKnownSlotFromHighestRankSlot",[](lua_State* S)->int {
        const auto* B=Book(GetContext(S)); const int32 Slot=luaL_checkinteger(S,1)-1;
        if(!B || !B->HighestSlots.IsValidIndex(Slot)) { lua_pushinteger(S,0); return 1; }
        lua_pushinteger(S,B->HighestSlots[Slot]+1); return 1;
    });
    RegisterSpell(L,"FindSpellBookSlotByID",[](lua_State* S)->int {
        const uint32 Id=luaL_checkinteger(S,1); auto* C=GetContext(S); int32 Slot=INDEX_NONE;
        if (lua_toboolean(S, 2)) { if (const auto* View = PetBook(C)) Slot = View->Spells.Find(Id); }
        else if(const auto* B=Book(C)) Slot=B->Spells.Find(Id);
        if(Slot==INDEX_NONE) lua_pushnil(S); else lua_pushinteger(S,Slot+1); return 1;
    });
    RegisterSpell(L,"UpdateSpells",[](lua_State* S)->int {
        for(int32 I=1; I<=12; ++I)
        {
            lua_getglobal(S,"SpellButton_UpdateButton"); if(!lua_isfunction(S,-1)) { lua_pop(S,1); break; }
            lua_getglobal(S,TCHAR_TO_UTF8(*FString::Printf(TEXT("SpellButton%d"),I)));
            if(lua_pcall(S,1,0,0)!=0) return lua_error(S);
        }
        return 0;
    });
    RegisterSpell(L,"GetSpellBookItemInfo",[](lua_State* S)->int { const uint32 Id=Resolve(S); if(!Id) { lua_pushnil(S); return 1; } lua_pushstring(S,"SPELL"); lua_pushinteger(S,Id); return 2; });
    RegisterSpell(L,"IsPassiveSpell",[](lua_State* S)->int { const auto* Spell=FDbcStore::Get().Spells().GetById(Resolve(S)); lua_pushboolean(S,Spell && (Spell->Attributes&0x40)); return 1; });
    RegisterSpell(L, "PickupSpell", [](lua_State* S) -> int {
        const auto* C = GetContext(S);
        const uint32 Id = Resolve(S);
        if (C && C->ConnectionManager && Id)
        {
            if (UsesPetSpellbook(S, 1)) C->ConnectionManager->PickupPetSpellCursor(Id);
            else C->ConnectionManager->PickupSpellCursor(Id);
        }
        return 0;
    });
    RegisterSpell(L, "EnableSpellAutocast", [](lua_State* S) -> int { return SetPetBookAutocast(S, true); });
    RegisterSpell(L, "DisableSpellAutocast", [](lua_State* S) -> int { return SetPetBookAutocast(S, false); });
    RegisterSpell(L, "ToggleSpellAutocast", [](lua_State* S) -> int { return SetPetBookAutocast(S, {}); });
    RegisterSpell(L, "CastSpell", [](lua_State* S) -> int
    {
        auto* Context = GetContext(S);
        const uint32 Spell = Resolve(S);
        if (!Context || !Context->ConnectionManager || !Spell) return 0;
        const int ArgumentType = lua_type(S, 3);
        bool bCastOnSelf = (ArgumentType == LUA_TBOOLEAN && lua_toboolean(S, 3) != 0) ||
            (ArgumentType == LUA_TNUMBER && lua_tointeger(S, 3) != 0);
        if (ArgumentType == LUA_TSTRING)
        {
            const char* Flag = lua_tostring(S, 3);
            bCastOnSelf = (*Flag && FCStringAnsi::Strchr("123456789TYty", *Flag)) ||
                FCStringAnsi::Stricmp(Flag, "on") == 0 || FCStringAnsi::Stricmp(Flag, "enabled") == 0;
        }
        const uint64 Target = bCastOnSelf
            ? Context->ConnectionManager->PacketHandler.EntityManager.LocalPlayerGuid
            : WowModifiedClicks::ActionTarget(S, 0);
        if (UsesPetSpellbook(S, 1)) Context->ConnectionManager->CastPetBookSpell(Spell, Target);
        else if (!bCastOnSelf || Target) Context->ConnectionManager->SendCastSpell(Spell, static_cast<int64>(Target));
        return 0;
    });
    RegisterSpell(L,"GetNumShapeshiftForms",[](lua_State* S)->int { lua_pushinteger(S,Forms(GetContext(S)).Num()); return 1; });
    RegisterSpell(L,"GetShapeshiftFormInfo",[](lua_State* S)->int {
        auto* C=GetContext(S); const uint32 Id=Form(S); const auto* Spell=FDbcStore::Get().Spells().GetById(Id); if(!Spell) { lua_pushnil(S); return 1; }
        const auto* Icon=FDbcStore::Get().SpellIcons().GetById(Spell->SpellIconID); const auto* P=C && C->EntityManager?C->EntityManager->GetLocalPlayer():nullptr;
        bool Active=false; for(int32 I=0;I<3;++I) if(Spell->EffectApplyAuraName[I]==36) Active=P && P->GetFieldByte(UnitField::BYTES_2,3)==Spell->EffectMiscValue[I];
        lua_pushstring(S,Icon?TCHAR_TO_UTF8(*Icon->TexturePath):""); lua_pushstring(S,TCHAR_TO_UTF8(*Spell->SpellName)); lua_pushboolean(S,Active); lua_pushboolean(S,P && !P->IsDead()); lua_pushinteger(S,Id); return 5;
    });
    RegisterSpell(L,"GetShapeshiftForm",[](lua_State* S)->int {
        auto* C=GetContext(S); const auto* P=C && C->EntityManager?C->EntityManager->GetLocalPlayer():nullptr; const auto List=Forms(C); int32 Active=0;
        if(P) for(int32 I=0;I<List.Num();++I) { const auto* Spell=FDbcStore::Get().Spells().GetById(List[I]); for(int32 E=0;E<3;++E) if(Spell->EffectApplyAuraName[E]==36 && Spell->EffectMiscValue[E]==P->GetFieldByte(UnitField::BYTES_2,3)) Active=I+1; }
        lua_pushinteger(S,Active); return 1;
    });
    RegisterSpell(L,"GetShapeshiftFormCooldown",[](lua_State* S)->int { return PushSpellCooldown(S,Form(S),true); });
    RegisterSpell(L,"CastShapeshiftForm",[](lua_State* S)->int { auto* C=GetContext(S); const uint32 Id=Form(S); if(C && C->ConnectionManager && Id) C->ConnectionManager->SendCastSpell(Id,C->EntityManager->LocalPlayerGuid); return 0; });
    RegisterSpell(L, "ToggleSheath", [](lua_State* S) -> int {
        const auto* Context = GetContext(S);
        if (Context && Context->ConnectionManager) Context->ConnectionManager->PacketHandler.RequestToggleSheath();
        return 0;
    });
}
void WowLuaApi::NotifyCastState(lua_State* L,uint64 Caster,uint32 Spell,uint8 Kind,bool HasRequest,uint8 Counter)
{
    auto* C=GetContext(L); if(!C || !C->EventSystem || Kind>9) return;
    static const TCHAR* Events[]={TEXT("UNIT_SPELLCAST_START"),TEXT("UNIT_SPELLCAST_SUCCEEDED"),TEXT("UNIT_SPELLCAST_FAILED"),TEXT("UNIT_SPELLCAST_CHANNEL_START"),TEXT("UNIT_SPELLCAST_CHANNEL_UPDATE"),TEXT("UNIT_SPELLCAST_CHANNEL_STOP"),TEXT("UNIT_SPELLCAST_SENT"),TEXT("UNIT_SPELLCAST_INTERRUPTED"),TEXT("UNIT_SPELLCAST_STOP"),TEXT("UNIT_SPELLCAST_DELAYED")};
    const auto* S=FDbcStore::Get().Spells().GetById(Spell); const int32 Top=lua_gettop(L);
    TArray<FString> Units={TEXT("player"),TEXT("target"),TEXT("focus"),TEXT("pet"),TEXT("vehicle")};
    for(int32 I=1;I<=4;++I) Units.Add(FString::Printf(TEXT("party%d"),I)); for(int32 I=1;I<=40;++I) Units.Add(FString::Printf(TEXT("raid%d"),I));
    for(const auto& Name:Units)
    {
        lua_pushstring(L,TCHAR_TO_UTF8(*Name)); const auto* Unit=ResolveUnitToken(L,Top+1); const bool Match=Unit && Unit->Guid==Caster; lua_settop(L,Top); if(!Match) continue;
        C->EventSystem->FireEventTyped(Events[Kind],[&](lua_State* VM){lua_pushstring(VM,TCHAR_TO_UTF8(*Name)); lua_pushstring(VM,S && HasRequest?TCHAR_TO_UTF8(*S->SpellName):nullptr); lua_pushstring(VM,S?TCHAR_TO_UTF8(*S->Rank):""); lua_pushinteger(VM,Counter); lua_pushinteger(VM,Spell); return 5;});
    }
}
#else
void WowLuaApi::RegisterSpellApi(lua_State*) {}
int WowLuaApi::SetSpellTooltip(lua_State*) { return 0; }
int WowLuaApi::SetShapeshiftTooltip(lua_State*) { return 0; }
int WowLuaApi::SetPetActionTooltip(lua_State*) { return 0; }
int WowLuaApi::SetPossessionTooltip(lua_State*) { return 0; }
void WowLuaApi::UpdatePossessionState(lua_State*) {}
int WowLuaApi::SetAuraTooltip(lua_State*,const char*) { return 0; }
int WowLuaApi::PushSpellCooldown(lua_State*, uint32, bool) { return 0; }
int WowLuaApi::PushPetSpellCooldown(lua_State*, uint32) { return 0; }
void WowLuaApi::NotifyCastState(lua_State*,uint64,uint32,uint8,bool,uint8) {}
#endif
