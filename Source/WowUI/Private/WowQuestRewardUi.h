#pragma once

#include "Formats/Dbc/DbcStore.h"

namespace WowQuestRewardUi
{
struct FSpell
{
    FString Name;
    FString Icon;
    bool bTradeskill = false;
    bool bLearned = false;
};

inline FSpell Spell(uint32 Display, int32 Cast)
{
    FSpell Reward;
    const auto& Dbc = FDbcStore::Get();
    const auto* Info = Display ? Dbc.Spells().GetById(Display) : nullptr;
    if (!Info) return Reward;

    Reward.Name = Info->SpellName;
    if (const auto* Icon = Dbc.SpellIcons().GetById(Info->SpellIconID)) Reward.Icon = Icon->TexturePath;
    Reward.bTradeskill = (Info->Attributes & 0x20) != 0;
    if (const auto* CastInfo = Cast > 0 ? Dbc.Spells().GetById(uint32(Cast)) : nullptr)
        for (const uint32 Effect : CastInfo->Effect)
            Reward.bLearned |= Effect == 36 || Effect == 57; // LEARN_SPELL and LEARN_PET_SPELL.
    return Reward;
}

inline FString Title(uint32 Id, bool bFemale, const FString& PlayerName)
{
    const auto* Record = Id ? FDbcStore::Get().TitleById(Id) : nullptr;
    if (!Record) return {};
    FString Text = bFemale ? Record->Female : Record->Male;
    if (Text.IsEmpty()) Text = bFemale ? Record->Male : Record->Female;
    Text.ReplaceInline(TEXT("%1$s"), *PlayerName);
    Text.ReplaceInline(TEXT("%s"), *PlayerName);
    return Text;
}
}
