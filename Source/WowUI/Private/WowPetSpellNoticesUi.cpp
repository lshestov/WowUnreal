#include "WowEventSystem.h"
#include "Formats/Dbc/DbcStore.h"

void FWowEventSystem::FirePetSpellNotice(uint32 SpellId, bool bLearned)
{
    const auto* Spell = FDbcStore::Get().Spells().GetById(SpellId);
    if (!Spell || Spell->SpellName.IsEmpty()) return;
    const TCHAR* Label = !bLearned ? TEXT("ERR_PET_SPELL_UNLEARNED_S") :
        (Spell->Attributes & 0x10) ? TEXT("ERR_PET_LEARN_ABILITY_S") : TEXT("ERR_PET_LEARN_SPELL_S");
    FString Message = ResolveText(Label);
    if (Message == Label || Message.IsEmpty()) return;
    const FString Name = Spell->Rank.IsEmpty() ? Spell->SpellName : FString::Printf(TEXT("%s (%s)"), *Spell->SpellName, *Spell->Rank);
    Message.ReplaceInline(TEXT("%1$s"), *Name);
    Message.ReplaceInline(TEXT("%s"), *Name);
    FireChatMessage(0, 0, 0, FString(), Message, FString());
}
