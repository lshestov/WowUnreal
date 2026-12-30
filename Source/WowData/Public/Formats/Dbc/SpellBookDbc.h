#pragma once
#include "CoreMinimal.h"
#include "Formats/DbcParser.h"

struct FWowSkillLine
{
    uint32 Id=0,Category=0,Icon=0;
    FString Name,Description;
    FString AlternateVerb;
    bool bCanLink = false;
};
struct FWowSkillAbility
{
    uint32 Skill=0,Spell=0,ClassMask=0,RaceMask=0;
    uint32 TrivialRankHigh = 0, TrivialRankLow = 0;
};
class WOWDATA_API FSpellBookDbc
{
public:
    bool LoadSkills(const FDbcParser& Parser);
    bool LoadSkillCategories(const FDbcParser& Parser);
    bool LoadAbilities(const FDbcParser& Parser);
    bool LoadRaceClassInfo(const FDbcParser& Parser);
    uint32 DisplaySkill(uint32 Spell,uint8 Race,uint8 Class) const;
    struct FSkillCategory { int32 SortIndex = 0; FString Name; };
    struct FSkillInfo { uint32 RaceMask = 0, ClassMask = 0, Flags = 0, MinLevel = 0, CostIndex = 0; };
    const FSkillCategory* SkillCategory(uint32 Id) const { return SkillCategories.Find(Id); }
    const FSkillInfo* SkillInfo(uint32 SkillId, uint8 Race, uint8 Class) const;
    const FWowSkillLine* Skill(uint32 Id) const { return Skills.Find(Id); }
    const TArray<FWowSkillAbility>* Abilities(uint32 Spell) const { return BySpell.Find(Spell); }
    const TArray<FWowSkillAbility>* LinkAbilities(uint32 Skill) const { return BySkillInLinkOrder.Find(Skill); }
private:
    TMap<uint32,FWowSkillLine> Skills;
    TMap<uint32,TArray<FWowSkillAbility>> BySpell;
    TMap<uint32,TArray<FWowSkillAbility>> BySkillInLinkOrder;
    TMap<uint32, FSkillCategory> SkillCategories;
    TMap<uint32,TArray<FSkillInfo>> RaceClassInfo;
};
