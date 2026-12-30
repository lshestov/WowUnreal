#pragma once

#include "CoreMinimal.h"

class FDbcParser;

struct FWowGMSurveyQuestion
{
    static constexpr int32 MaxAnswers = 12;
    uint32 Id = 0;
    FString Text;
    // The slot is the zero-based rank sent over the wire.
    TArray<FString> Answers;
};

struct FWowGMSurvey
{
    static constexpr int32 MaxQuestions = 10;
    uint32 Id = 0;
    TArray<FWowGMSurveyQuestion> Questions;
};

class WOWDATA_API FWowGMSurveyDbc
{
public:
    bool Load(const FDbcParser& Current, const FDbcParser& Surveys, const FDbcParser& Questions, const FDbcParser& Answers);
    const FWowGMSurvey* ForLocale(uint32 Locale) const { return CurrentByLocale.Find(Locale); }

private:
    TMap<uint32, FWowGMSurvey> CurrentByLocale;
};
