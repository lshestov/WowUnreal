#include "WowChatLanguage.h"

#include "Formats/Dbc/DbcStore.h"
#include "WowEntity.h"
#include "WowUiText.h"
#include "WowUpdateFields.h"

namespace
{
constexpr uint32 ComprehendLanguageFlag = 0x8;
constexpr uint32 ComprehendLanguageAura = 244;

bool IsChatWordCharacter(TCHAR Char)
{
    return uint32(Char) > 0xFF || Char == '\'' || (Char >= '0' && Char <= '9') ||
        (Char >= 'A' && Char <= 'Z') || (Char >= 'a' && Char <= 'z') ||
        (Char >= 0xC0 && Char <= 0xDD && Char != 0xD7) || Char == 0xDF ||
        (Char >= 0xE0 && Char <= 0xFF && Char != 0xF7 && Char != 0xFE);
}

// Build 12340 uses the case-insensitive Storm string hash to select dictionary words.
uint32 WordHash(const FTCHARToUTF8& Word)
{
    constexpr uint32 Nibbles[] = {
        0x486E26EE, 0xDCAA16B3, 0xE1918EEF, 0x202DAFDB, 0x341C7DC7, 0x1C365303, 0x40EF2D37, 0x65FD5E49,
        0xD6057177, 0x904ECE93, 0x1C38024F, 0x98FD323B, 0xE3061AE7, 0xA39B0FA1, 0x9797F25F, 0xE4444563
    };
    uint32 Hash = 0x7FED7FED;
    uint32 Mix = 0xEEEEEEEE;
    for (int32 Byte = 0; Byte < Word.Length(); ++Byte)
    {
        uint8 Value = uint8(Word.Get()[Byte]);
        if (Value >= 'a' && Value <= 'z') Value -= 'a' - 'A';
        Hash = (Nibbles[Value >> 4] - Nibbles[Value & 0xF]) ^ (Mix + Hash);
        Mix = 33 * Mix + Value + Hash + 3;
    }
    return Hash ? Hash : 1;
}

// The 12340 UTF-8 chat path treats every codepoint outside these lower-case ranges as upper-case.
bool IsLowerForSpeech(uint16 Codepoint)
{
    return (Codepoint >= 'a' && Codepoint <= 'z') || (Codepoint >= 0xE0 && Codepoint <= 0xFE) ||
        (Codepoint >= 0x430 && Codepoint <= 0x44F) || Codepoint == 0x451;
}

void AppendWithSourceCase(FString& Result, const FString& Replacement, const TCHAR* Source, int32 SourceLength)
{
    int32 SourceIndex = 0;
    for (TCHAR Letter : Replacement)
    {
        if (SourceIndex >= SourceLength) break;
        uint32 Codepoint = uint32(Source[SourceIndex++]);
        if (Codepoint >= 0xD800 && Codepoint <= 0xDBFF && SourceIndex < SourceLength)
        {
            const uint32 Trail = uint32(Source[SourceIndex]);
            if (Trail >= 0xDC00 && Trail <= 0xDFFF)
            {
                Codepoint = 0x10000 + ((Codepoint - 0xD800) << 10) + Trail - 0xDC00;
                ++SourceIndex;
            }
        }
        Result.AppendChar(IsLowerForSpeech(uint16(Codepoint)) ? FChar::ToLower(Letter) : FChar::ToUpper(Letter));
    }
}

FString StripSpeechMarkup(const FString& Message)
{
    constexpr int32 MaxSpeechBytes = 2999; // 12340's 3000-byte buffer includes the terminator.
    const FTCHARToUTF8 Utf8(*Message, FMath::Min(Message.Len(), MaxSpeechBytes + 1));
    int32 Bytes = FMath::Min(Utf8.Length(), MaxSpeechBytes);
    while (Bytes > 0 && Bytes < Utf8.Length() && (uint8(Utf8.Get()[Bytes]) & 0xC0) == 0x80) --Bytes;
    const FUTF8ToTCHAR Text(Utf8.Get(), Bytes);
    return WowUiPlainText(FString(Text.Length(), Text.Get()), true);
}
}

TMap<uint32, int32> WowChatLanguage::SkillRanks(const FWowPlayerEntity& Player, const TSet<uint32>& KnownSpells)
{
    TMap<uint32, int32> Ranks;
    const auto& Data = FDbcStore::Get();
    if (!Data.AreChatLanguagesReady()) return Ranks;

    TMap<uint32, int32> Skills;
    for (int32 Slot = 0; Slot < 128; ++Slot)
    {
        const uint16 Field = PlayerField::SKILL_INFO + Slot * 3;
        const uint32 Skill = Player.GetField(Field) & 0xFFFF;
        if (!Skill) continue;
        const int32 Rank = Player.GetField(Field + 1) & 0xFFFF;
        const uint32 Bonuses = Player.GetField(Field + 2);
        const int32 Permanent = Rank ? uint16(Bonuses >> 16) : 0;
        const int32 Temporary = int16(Bonuses & 0xFFFF);
        Skills.Add(Skill, FMath::Clamp(Rank + Permanent + Temporary, 0, FullSkill));
    }
    const uint8 Race = Player.GetRaceId();
    const uint8 Class = Player.GetClassId();
    const uint32 RaceBit = Race >= 1 && Race <= 32 ? 1u << (Race - 1) : 0;
    const uint32 ClassBit = Class >= 1 && Class <= 32 ? 1u << (Class - 1) : 0;
    const auto& SpellBook = Data.SpellBook();
    TSet<uint32> LearnedLanguages;
    for (const auto& Language : Data.ChatLanguages())
    {
        const auto* Spells = Data.ChatLanguageSpells(Language.Id);
        if (!Spells) continue;
        const auto* Known = Spells->FindByPredicate([&KnownSpells](uint32 Spell) { return KnownSpells.Contains(Spell); });
        if (!Known) continue;

        LearnedLanguages.Add(Language.Id);
        const auto* Abilities = SpellBook.Abilities(*Known);
        if (!Abilities) continue;
        const auto* Ability = Abilities->FindByPredicate([&](const FWowSkillAbility& Row)
        {
            return (!Row.RaceMask || (Row.RaceMask & RaceBit)) && (!Row.ClassMask || (Row.ClassMask & ClassBit)) &&
                SpellBook.SkillInfo(Row.Skill, Race, Class);
        });
        if (Ability && SpellBook.Skill(Ability->Skill))
        {
            if (const auto* Rank = Skills.Find(Ability->Skill))
                Ranks.Add(Language.Id, *Rank);
        }
    }
    if (Player.GetField(UnitField::FLAGS_2) & ComprehendLanguageFlag)
    {
        for (const FAuraInfo& Aura : Player.Auras)
        {
            if (!Aura.bActive) continue;
            const auto* Spell = Data.Spells().GetById(Aura.SpellId);
            if (!Spell) continue;
            for (int32 Effect = 0; Effect < UE_ARRAY_COUNT(Spell->Effect); ++Effect)
            {
                const uint32 Language = uint32(Spell->EffectMiscValue[Effect]);
                if (Spell->EffectApplyAuraName[Effect] == ComprehendLanguageAura &&
                    Data.ChatLanguage(Language) && !LearnedLanguages.Contains(Language))
                    Ranks.Add(Language, FullSkill);
            }
        }
    }
    return Ranks;
}

FString WowChatLanguage::Translate(const FString& Message, uint32 Language, int32 Skill)
{
    if (!Language || Language == MAX_uint32 || Skill >= FullSkill) return Message;

    const FString Plain = StripSpeechMarkup(Message);
    const auto* Dictionary = FDbcStore::Get().ChatLanguageWords(Language);
    FString Result;
    Result.Reserve(Plain.Len());
    for (int32 Index = 0; Index < Plain.Len(); )
    {
        if (!IsChatWordCharacter(Plain[Index]))
        {
            Result.AppendChar(' ');
            do { ++Index; } while (Index < Plain.Len() && !IsChatWordCharacter(Plain[Index]));
            continue;
        }

        const int32 Start = Index++;
        while (Index < Plain.Len() && IsChatWordCharacter(Plain[Index])) ++Index;
        const int32 Units = Index - Start;
        const FTCHARToUTF8 Word(&Plain[Start], Units);
        const uint32 Hash = WordHash(Word);
        if (int32(Hash % FullSkill) < Skill)
        {
            Result.AppendChars(&Plain[Start], Units);
            continue;
        }

        const TArray<FString>* Candidates = nullptr;
        if (Dictionary)
        {
            for (int32 Bytes = FMath::Min(18, Word.Length()); Bytes > 0 && !Candidates; --Bytes)
                Candidates = Dictionary->Find(Bytes);
        }
        if (Candidates && !Candidates->IsEmpty())
            AppendWithSourceCase(Result, (*Candidates)[Hash % Candidates->Num()], &Plain[Start], Units);
        else
            Result += TEXT("...");
    }
    return Result;
}
