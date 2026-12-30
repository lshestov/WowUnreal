#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"

namespace WowQaPlayerFixtures
{
inline constexpr int32 StandardPeerCount = 4;
inline constexpr int32 MaxPeerCount = 9;
inline constexpr int32 GuildSignerCount = 9;
inline constexpr int32 GuildFounderCount = GuildSignerCount + 1;

inline bool IsPlayerGuid(double Value)
{
    return Value >= 1 && Value <= MAX_uint32 && FMath::FloorToDouble(Value) == Value;
}

inline bool ReadPlayerGuids(const FJsonObject& Fixture, const TCHAR* Field, int32 Minimum, int32 Maximum,
    TArray<uint64>& Guids)
{
    const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
    if (!Fixture.TryGetArrayField(Field, Values) || Values->Num() < Minimum || Values->Num() > Maximum)
        return false;
    TArray<uint64> Parsed;
    for (const auto& Value : *Values)
    {
        double Guid = 0;
        if (!Value || Value->Type != EJson::Number || !Value->TryGetNumber(Guid) ||
            !IsPlayerGuid(Guid) || Parsed.Contains(uint64(Guid))) return false;
        Parsed.Add(uint64(Guid));
    }
    Guids = MoveTemp(Parsed);
    return true;
}

inline bool IsQaCharacterName(const FString& Name)
{
    if (!Name.StartsWith(TEXT("Uiq"), ESearchCase::CaseSensitive) || Name.Len() < 8 || Name.Len() > 12)
        return false;
    for (const TCHAR Letter : Name)
        if (Letter > 127 || !FChar::IsAlpha(Letter)) return false;
    return true;
}

inline bool IsNamedFixture(const FString& Name, const TCHAR* Prefix)
{
    const int32 PrefixLength = FCString::Strlen(Prefix);
    if (!Name.StartsWith(Prefix, ESearchCase::CaseSensitive) || Name.Len() != PrefixLength + 8) return false;
    for (int32 Index = PrefixLength; Index < Name.Len(); ++Index)
        if (Name[Index] < TEXT('a') || Name[Index] > TEXT('p')) return false;
    return true;
}

inline bool IsGuildFixtureName(const FString& Name)
{
    return IsNamedFixture(Name, TEXT("QA UI "));
}

inline bool IsArenaFixtureName(const FString& Name)
{
    return IsNamedFixture(Name, TEXT("QA Arena "));
}

inline bool ReadArenaFounderTeamSize(const FJsonObject& Fixture, uint32& Size)
{
    double Number = 0;
    if (!Fixture.HasTypedField<EJson::Number>(TEXT("qaArenaTeamSize")) ||
        !Fixture.TryGetNumberField(TEXT("qaArenaTeamSize"), Number) || (Number != 3 && Number != 5)) return false;
    Size = uint32(Number);
    return true;
}

inline constexpr int32 ArenaTeamSlotCount = 3;

inline int32 ArenaFounderSlot(uint32 Size)
{
    return Size == 3 ? 1 : Size == 5 ? 2 : INDEX_NONE;
}

inline int32 ArenaTeamFieldOffset(int32 Slot)
{
    return 0x454 + Slot * 7;
}
}
