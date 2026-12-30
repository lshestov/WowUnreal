#pragma once

#include "CoreMinimal.h"

enum class EWowTicketEvent : uint8
{
    Status,
    Ticket,
    Empty,
    Response,
    Survey,
    Error
};

struct FWowTicketEvent
{
    EWowTicketEvent Kind = EWowTicketEvent::Empty;
    int32 Status = 0;
    uint32 Category = 0;
    FString Text;
    FString Response;
    float Age = 0.f;
    float Oldest = 0.f;
    float Update = 0.f;
    uint32 Assigned = 0;
    uint32 Opened = 0;
    FString ErrorKey;
    uint32 TicketId = 0;
    uint32 ResponseId = 0;
    uint32 Revision = 0;
};

struct FWowTicketState
{
    bool bStatusKnown = false;
    bool bEnabled = false;
    bool bTicketKnown = false;
    uint32 TicketId = 0;
    uint32 ResponseId = 0;
    uint32 Revision = 1;
    TArray<FWowTicketEvent> Events;

private:
    friend class FWowPacketHandler;
#if WITH_DEV_AUTOMATION_TESTS
    friend class FWowTicketPacketTest;
#endif

    enum class EAction : uint8 { None, Create, Update, Delete, FollowUp, Resolve };

    uint64 PlayerGuid = 0;
    uint32 ClosedTicketId = 0;
    struct FSurveyAnswer
    {
        uint8 Rank = 0;
        FString Comment;
    };

    uint32 SurveyRevision = 0;
    bool bSurveyOffered = false;
    TArray<FSurveyAnswer> SurveyAnswers;
    FString SurveyComment;
    double StatusDeadline = 0.;
    double ReadDeadline = 0.;
    double ActionDeadline = 0.;
    EAction Action = EAction::None;
    FWowTicketEvent Snapshot;
};
