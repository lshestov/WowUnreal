#include "WowEventSystem.h"
#include "Formats/Dbc/DbcStore.h"

void FWowEventSystem::FirePetTameFailure(uint8 Reason)
{
    static const TCHAR* Keys[] = {
        TEXT("PETTAME_UNKNOWNERROR"),
        TEXT("PETTAME_INVALIDCREATURE"),
        TEXT("PETTAME_TOOMANY"),
        TEXT("PETTAME_CREATUREALREADYOWNED"),
        TEXT("PETTAME_NOTTAMEABLE"),
        TEXT("PETTAME_ANOTHERSUMMONACTIVE"),
        TEXT("PETTAME_UNITSCANTTAME"),
        TEXT("PETTAME_NOPETAVAILABLE"),
        TEXT("PETTAME_INTERNALERROR"),
        TEXT("PETTAME_TOOHIGHLEVEL"),
        TEXT("PETTAME_DEAD"),
        TEXT("PETTAME_NOTDEAD"),
        TEXT("PETTAME_CANTCONTROLEXOTIC")
    };
    const TCHAR* Key = Keys[Reason < UE_ARRAY_COUNT(Keys) ? Reason : 0];
    const FString Explanation = ResolveText(Key);
    if (Explanation == Key || Explanation.IsEmpty()) return;

    FString Message = ResolveText(TEXT("ERR_TAME_FAILED"));
    if (!Message.ReplaceInline(TEXT("%1$s"), *Explanation) && !Message.ReplaceInline(TEXT("%s"), *Explanation))
        Message = Explanation;
    FireEvent(TEXT("UI_ERROR_MESSAGE"), {Message});
}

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

void FWowEventSystem::FirePetCooldownUpdate()
{
    FireEvent(TEXT("ACTIONBAR_UPDATE_COOLDOWN"));
    FireEvent(TEXT("SPELL_UPDATE_COOLDOWN"));
    FireEvent(TEXT("PET_BAR_UPDATE_COOLDOWN"));
}
