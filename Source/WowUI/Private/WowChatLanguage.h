#pragma once

#include "CoreMinimal.h"

struct FWowPlayerEntity;

namespace WowChatLanguage
{
constexpr int32 FullSkill = 300;
TMap<uint32, int32> SkillRanks(const FWowPlayerEntity& Player, const TSet<uint32>& KnownSpells);
FString Translate(const FString& Message, uint32 Language, int32 Skill);
}
