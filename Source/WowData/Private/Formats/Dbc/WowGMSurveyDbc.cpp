#include "Formats/Dbc/WowGMSurveyDbc.h"
#include "Formats/DbcParser.h"

namespace
{
FString ReadText(const FDbcParser& Table, uint32 Row, uint32 FirstColumn, uint32 Locale)
{
    FString Text = Table.GetString(Row, FirstColumn + Locale);
    if (Text.IsEmpty() && Locale != 0) Text = Table.GetString(Row, FirstColumn);
    return Text;
}
}

bool FWowGMSurveyDbc::Load(const FDbcParser& Current, const FDbcParser& Surveys,
    const FDbcParser& Questions, const FDbcParser& Answers)
{
    CurrentByLocale.Reset();
    if (!Current.IsValid() || Current.GetFieldCount() != 2 || !Surveys.IsValid() ||
        Surveys.GetFieldCount() != 11 || !Questions.IsValid() || Questions.GetFieldCount() != 18 ||
        !Answers.IsValid() || Answers.GetFieldCount() != 20)
        return false;

    TMap<uint32, uint32> SurveyRows, QuestionRows;
    for (uint32 Row = 0; Row < Surveys.GetRecordCount(); ++Row)
        SurveyRows.Add(Surveys.GetUInt(Row, 0), Row);
    for (uint32 Row = 0; Row < Questions.GetRecordCount(); ++Row)
        QuestionRows.Add(Questions.GetUInt(Row, 0), Row);

    for (uint32 Row = 0; Row < Current.GetRecordCount(); ++Row)
    {
        const uint32 Locale = Current.GetUInt(Row, 0);
        const uint32 SurveyId = Current.GetUInt(Row, 1);
        const auto* SurveyRow = SurveyRows.Find(SurveyId);
        if (!SurveyId || !SurveyRow || Locale >= 16) continue;

        FWowGMSurvey Survey;
        Survey.Id = SurveyId;
        TSet<uint32> SeenQuestions;
        bool bValid = true;
        for (int32 Slot = 0; Slot < FWowGMSurvey::MaxQuestions; ++Slot)
        {
            const uint32 QuestionId = Surveys.GetUInt(*SurveyRow, Slot + 1);
            if (!QuestionId) break; // The wire stream stops at the first vacant slot.
            const auto* QuestionRow = QuestionRows.Find(QuestionId);
            if (!QuestionRow || SeenQuestions.Contains(QuestionId))
            {
                bValid = false;
                break;
            }

            FWowGMSurveyQuestion Question;
            Question.Id = QuestionId;
            Question.Text = ReadText(Questions, *QuestionRow, 1, Locale);
            for (uint32 AnswerRow = 0; AnswerRow < Answers.GetRecordCount(); ++AnswerRow)
            {
                if (Answers.GetUInt(AnswerRow, 2) != QuestionId) continue;
                const uint32 Rank = Answers.GetUInt(AnswerRow, 1);
                if (Rank >= FWowGMSurveyQuestion::MaxAnswers) continue;
                if (Rank >= uint32(Question.Answers.Num())) Question.Answers.SetNum(Rank + 1);
                Question.Answers[Rank] = ReadText(Answers, AnswerRow, 3, Locale);
            }
            if (Question.Text.IsEmpty() || Question.Answers.IsEmpty() || Question.Answers[0].IsEmpty())
            {
                bValid = false;
                break;
            }
            SeenQuestions.Add(QuestionId);
            Survey.Questions.Add(MoveTemp(Question));
        }
        if (bValid && !Survey.Questions.IsEmpty()) CurrentByLocale.Add(Locale, MoveTemp(Survey));
    }
    return !CurrentByLocale.IsEmpty();
}
