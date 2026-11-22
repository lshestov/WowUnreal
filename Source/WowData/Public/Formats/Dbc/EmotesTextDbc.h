#pragma once

#include "CoreMinimal.h"
#include "Formats/DbcParser.h"

struct FEmotesTextDbcEntry
{
	uint32 ID;
	FString Name;
	uint32 EmoteID;
	uint32 TextIds[16]{};
};

class WOWDATA_API FEmotesTextDbc
{
public:
	bool Load(const FDbcParser& Parser);
	bool LoadMessages(const FDbcParser& Parser);
	FString FormatMessage(uint32 EmoteId, bool bFemale, bool bLocalSender, bool bLocalTarget,
		const FString& Sender, const FString& Target) const;
	const FEmotesTextDbcEntry* GetById(uint32 ID) const;
	const TArray<FEmotesTextDbcEntry>& GetAll() const { return Entries; }
	int32 Num() const { return Entries.Num(); }

private:
	TArray<FEmotesTextDbcEntry> Entries;
	TMap<uint32, int32> IdIndex;
	TMap<uint32, FString> Messages;
};
