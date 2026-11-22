#include "Formats/Dbc/EmotesTextDbc.h"

DEFINE_LOG_CATEGORY_STATIC(LogEmotesTextDbc, Log, All);

bool FEmotesTextDbc::Load(const FDbcParser& Parser)
{
	if (!Parser.IsValid())
	{
		return false;
	}

	Entries.Reset();
	IdIndex.Reset();
	Entries.Reserve(Parser.GetRecordCount());

	for (uint32 i = 0; i < Parser.GetRecordCount(); ++i)
	{
		FEmotesTextDbcEntry E;
		E.ID = Parser.GetUInt(i, 0);
		E.Name = Parser.GetString(i, 1);
		E.EmoteID = Parser.GetUInt(i, 2);
		for (uint32 Slot = 0; Slot < UE_ARRAY_COUNT(E.TextIds); ++Slot)
			E.TextIds[Slot] = Parser.GetUInt(i, 3 + Slot);

		IdIndex.Add(E.ID, Entries.Num());
		Entries.Add(MoveTemp(E));
	}

	UE_LOG(LogEmotesTextDbc, Log, TEXT("Loaded EmotesText.dbc: %d records"), Entries.Num());
	return true;
}

const FEmotesTextDbcEntry* FEmotesTextDbc::GetById(uint32 ID) const
{
	const int32* Idx = IdIndex.Find(ID);
	return Idx ? &Entries[*Idx] : nullptr;
}

bool FEmotesTextDbc::LoadMessages(const FDbcParser& Parser)
{
	if (!Parser.IsValid() || Parser.GetFieldCount() < 18)
		return false;

	Messages.Reset();
	for (uint32 Row = 0; Row < Parser.GetRecordCount(); ++Row)
	{
		for (uint32 Locale = 1; Locale <= 16; ++Locale)
		{
			FString Message = Parser.GetString(Row, Locale);
			if (!Message.IsEmpty())
			{
				Messages.Add(Parser.GetUInt(Row, 0), MoveTemp(Message));
				break;
			}
		}
	}
	return true;
}

FString FEmotesTextDbc::FormatMessage(uint32 EmoteId, bool bFemale, bool bLocalSender, bool bLocalTarget,
	const FString& Sender, const FString& Target) const
{
	const FEmotesTextDbcEntry* Entry = GetById(EmoteId);
	if (!Entry)
		return {};

	// Wrath's EmotesText record contains perspectives for each gender and for an empty target.
	const int32 Perspective = bLocalSender ? 2 : (bLocalTarget ? 1 : 0);
	const int32 Slot = Perspective | (Target.IsEmpty() ? 4 : 0);
	const int32 NoTarget = bLocalSender ? 6 : 4;
	const int32 Gender = bFemale ? 8 : 0;
	const int32 Candidates[] = {Slot | Gender, Slot, NoTarget | Gender, NoTarget};
	for (int32 Index : Candidates)
	{
		const FString* Pattern = Messages.Find(Entry->TextIds[Index]);
		if (!Pattern)
			continue;

		const FString* Names[2];
		int32 NameCount = 0;
		if (!bLocalSender)
			Names[NameCount++] = &Sender;
		if (bLocalSender || !bLocalTarget)
			Names[NameCount++] = &Target;

		FString Result;
		int32 Start = 0;
		for (int32 Arg = 0; Arg < NameCount; ++Arg)
		{
			const int32 Pos = Pattern->Find(TEXT("%s"), ESearchCase::CaseSensitive, ESearchDir::FromStart, Start);
			if (Pos == INDEX_NONE)
				break;
			Result += Pattern->Mid(Start, Pos - Start);
			Result += *Names[Arg];
			Start = Pos + 2;
		}
		return Result + Pattern->Mid(Start);
	}
	return {};
}
