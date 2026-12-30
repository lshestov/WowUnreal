#include "Formats/Dbc/SpellBookDbc.h"

bool FSpellBookDbc::LoadSkills(const FDbcParser& P)
{
    if(!P.IsValid() || P.GetFieldCount()<38) return false;
    Skills.Reset();
    for(uint32 I=0; I<P.GetRecordCount(); ++I)
    {
        FWowSkillLine S; S.Id=P.GetUInt(I,0); S.Category=P.GetUInt(I,1); S.Name=P.GetString(I,3); S.Icon=P.GetUInt(I,37);
        S.Description=P.GetString(I,20);
        S.bCanLink = P.GetFieldCount() >= 56 && P.GetUInt(I,55) != 0;
        for (uint32 Column = 38; Column < 54 && Column < P.GetFieldCount(); ++Column)
        {
            S.AlternateVerb = P.GetString(I, Column);
            if (!S.AlternateVerb.IsEmpty()) break;
        }
        Skills.Add(S.Id,MoveTemp(S));
    }
    return true;
}
bool FSpellBookDbc::LoadSkillCategories(const FDbcParser& P)
{
    if (!P.IsValid() || P.GetFieldCount() < 19) return false;
    SkillCategories.Reset();
    for (uint32 Row = 0; Row < P.GetRecordCount(); ++Row)
        SkillCategories.Add(P.GetUInt(Row, 0), {int32(P.GetUInt(Row, 18)), P.GetString(Row, 1)});
    return true;
}

bool FSpellBookDbc::LoadAbilities(const FDbcParser& P)
{
    if(!P.IsValid() || P.GetFieldCount()<5) return false;
    BySpell.Reset();
    BySkillInLinkOrder.Reset();
    uint32 PreviousSkill = MAX_uint32;
    TArray<FWowSkillAbility>* LinkBlock = nullptr;
    for(uint32 I=0; I<P.GetRecordCount(); ++I)
    {
        FWowSkillAbility A; A.Skill=P.GetUInt(I,1); A.Spell=P.GetUInt(I,2); A.RaceMask=P.GetUInt(I,3); A.ClassMask=P.GetUInt(I,4);
        A.TrivialRankHigh = P.GetUInt(I, 10);
        A.TrivialRankLow = P.GetUInt(I, 11);
        BySpell.FindOrAdd(A.Spell).Add(A);
        // Stock trade links address the first contiguous block for each skill.
        // Its DBC row positions include openers and class-specific duplicates.
        if (PreviousSkill != A.Skill)
        {
            PreviousSkill = A.Skill;
            const auto* Skill = Skills.Find(A.Skill);
            LinkBlock = Skill && Skill->bCanLink && !BySkillInLinkOrder.Contains(A.Skill)
                ? &BySkillInLinkOrder.Add(A.Skill) : nullptr;
        }
        if (LinkBlock) LinkBlock->Add(A);
    }
    return true;
}
bool FSpellBookDbc::LoadRaceClassInfo(const FDbcParser& P)
{
    if(!P.IsValid() || P.GetFieldCount()<8) return false;
    RaceClassInfo.Reset();
    for (uint32 Row = 0; Row < P.GetRecordCount(); ++Row)
        RaceClassInfo.FindOrAdd(P.GetUInt(Row, 1)).Add({P.GetUInt(Row, 2), P.GetUInt(Row, 3),
            P.GetUInt(Row, 4), P.GetUInt(Row, 5), P.GetUInt(Row, 7)});
    return true;
}
const FSpellBookDbc::FSkillInfo* FSpellBookDbc::SkillInfo(uint32 SkillId, uint8 Race, uint8 Class) const
{
    const auto* Infos = RaceClassInfo.Find(SkillId);
    if (!Infos) return nullptr;
    const uint32 RaceBit = Race >= 1 && Race <= 32 ? 1u << (Race - 1) : 0;
    const uint32 ClassBit = Class >= 1 && Class <= 32 ? 1u << (Class - 1) : 0;
    return Infos->FindByPredicate([&](const FSkillInfo& Info)
    {
        return (!Info.RaceMask || (Info.RaceMask & RaceBit)) && (!Info.ClassMask || (Info.ClassMask & ClassBit));
    });
}

uint32 FSpellBookDbc::DisplaySkill(uint32 Spell,uint8 Race,uint8 Class) const
{
    const uint32 RaceBit=Race>=1 && Race<=32?1u<<(Race-1):0,ClassBit=Class>=1 && Class<=32?1u<<(Class-1):0;
    const auto Matches=[&](uint32 R,uint32 C) { return (!R || (R&RaceBit)!=0) && (!C || (C&ClassBit)!=0); };
    if(const auto* AbilitiesForSpell=Abilities(Spell)) for(const auto& Ability:*AbilitiesForSpell)
    {
        if(!Matches(Ability.RaceMask,Ability.ClassMask)) continue;
        if(const auto* Infos=RaceClassInfo.Find(Ability.Skill)) for(const auto& Info:*Infos)
            if(Matches(Info.RaceMask,Info.ClassMask)) return Info.Flags&0x80?0:Ability.Skill;
    }
    return 0;
}
