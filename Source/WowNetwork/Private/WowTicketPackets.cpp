#include "WowPacketHandler.h"
#include "Formats/Dbc/DbcStore.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

DEFINE_LOG_CATEGORY_STATIC(LogWowTicketAudit, Log, All);

namespace
{
constexpr int32 MaxTicketCharacters = 500;
constexpr int32 MaxTicketBytes = 4 * MaxTicketCharacters;
constexpr int32 MaxResponseChunkBytes = 3999;
constexpr double TicketReplySeconds = 15.0;
constexpr int32 MaxTicketEvents = 64;

template <typename T>
void WriteField(TArray<uint8>& Body, const T& Value)
{
    Body.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value));
}

bool ReadStringBytes(FPacketReader& Reader, int32 Limit, TArray<uint8>& Bytes)
{
    const int32 Remaining = Reader.Remaining();
    int32 Length = 0;
    while (Length < Remaining && Length <= Limit && Reader.Data[Reader.Pos + Length] != 0) ++Length;
    if (Length >= Remaining || Length > Limit) return false;
    Bytes.Append(Reader.Data + Reader.Pos, Length);
    Reader.Skip(Length + 1);
    return true;
}

bool DecodeString(const TArray<uint8>& Bytes, FString& Value)
{
    if (Bytes.IsEmpty())
    {
        Value.Reset();
        return true;
    }
    const FUTF8ToTCHAR Decoded(reinterpret_cast<const ANSICHAR*>(Bytes.GetData()), Bytes.Num());
    const FTCHARToUTF8 RoundTrip(Decoded.Get(), Decoded.Length());
    if (RoundTrip.Length() != Bytes.Num() || FMemory::Memcmp(RoundTrip.Get(), Bytes.GetData(), Bytes.Num()) != 0)
        return false;
    Value = FString(Decoded.Length(), Decoded.Get());
    return true;
}

bool ReadTicketText(FPacketReader& Reader, FString& Text)
{
    TArray<uint8> Bytes;
    return ReadStringBytes(Reader, MaxTicketBytes, Bytes) && DecodeString(Bytes, Text);
}

const TCHAR* EncodeTicketText(const FString& Text, TArray<uint8>& Body, bool bAllowBlank = false)
{
    if (Text.Len() > MaxTicketCharacters * 2) return TEXT("ERR_TICKET_TEXT_TOO_LONG");
    if (!bAllowBlank && Text.TrimStartAndEnd().IsEmpty()) return TEXT("ERR_TICKET_NO_TEXT");
    const FTCHARToUTF8 Encoded(*Text, Text.Len());
    int32 Characters = 0;
    for (int32 Index = 0; Index < Encoded.Length(); ++Index)
    {
        const uint8 Byte = uint8(Encoded.Get()[Index]);
        if (Byte == 0) return TEXT("ERR_TICKET_NO_TEXT");
        if ((Byte & 0xC0) != 0x80) ++Characters;
    }
    if (Characters > MaxTicketCharacters) return TEXT("ERR_TICKET_TEXT_TOO_LONG");
    Body.Append(reinterpret_cast<const uint8*>(Encoded.Get()), Encoded.Length());
    Body.Add(0);
    return nullptr;
}
}

void FWowPacketHandler::RegisterTicketHandlers()
{
    Handlers.Add(WowOpcode::SMSG_GMTICKET_SYSTEMSTATUS, &FWowPacketHandler::HandleTicketStatus);
    Handlers.Add(WowOpcode::SMSG_GMTICKET_GETTICKET, &FWowPacketHandler::HandleTicketSnapshot);
    Handlers.Add(WowOpcode::SMSG_GMTICKET_CREATE, &FWowPacketHandler::HandleTicketCreated);
    Handlers.Add(WowOpcode::SMSG_GMTICKET_UPDATETEXT, &FWowPacketHandler::HandleTicketUpdated);
    Handlers.Add(WowOpcode::SMSG_GMTICKET_DELETETICKET, &FWowPacketHandler::HandleTicketDeleted);
    Handlers.Add(WowOpcode::SMSG_GM_TICKET_STATUS_UPDATE, &FWowPacketHandler::HandleTicketStatusUpdate);
    Handlers.Add(WowOpcode::SMSG_GMRESPONSE_DB_ERROR, &FWowPacketHandler::HandleTicketResponseError);
    Handlers.Add(WowOpcode::SMSG_GMRESPONSE_RECEIVED, &FWowPacketHandler::HandleTicketResponse);
    Handlers.Add(WowOpcode::SMSG_GMRESPONSE_STATUS_UPDATE, &FWowPacketHandler::HandleTicketResponseStatus);
}

void FWowPacketHandler::ResetTickets()
{
    const uint32 Revision = Tickets.Revision + 1;
    Tickets = {};
    Tickets.Revision = Revision;
}

bool FWowPacketHandler::IsTicketSession() const
{
    return Tickets.PlayerGuid && Tickets.PlayerGuid == EntityManager.LocalPlayerGuid && EntityManager.GetLocalPlayer();
}

bool FWowPacketHandler::BeginTicketSession()
{
    const auto* Player = EntityManager.GetLocalPlayer();
    if (!Player || !OnSendPacket.IsBound()) return false;
    if (Tickets.PlayerGuid != Player->Guid)
    {
        ResetTickets();
        Tickets.PlayerGuid = Player->Guid;
    }
    return true;
}

void FWowPacketHandler::QueueTicketEvent(FWowTicketEvent Event)
{
    Event.Revision = Tickets.Revision;
    if (Tickets.Events.Num() == MaxTicketEvents) Tickets.Events.RemoveAt(0, 1, EAllowShrinking::No);
    Tickets.Events.Add(MoveTemp(Event));
}

void FWowPacketHandler::TicketError(const TCHAR* Key)
{
    FWowTicketEvent Event;
    Event.Kind = EWowTicketEvent::Error;
    Event.ErrorKey = Key;
    QueueTicketEvent(MoveTemp(Event));
}

void FWowPacketHandler::QueueTicketSurvey()
{
    if (Tickets.SurveyRevision == Tickets.Revision) return;
    Tickets.SurveyRevision = Tickets.Revision;
    Tickets.bSurveyOffered = true;
    Tickets.SurveyAnswers.Reset();
    Tickets.SurveyAnswers.SetNum(FWowGMSurvey::MaxQuestions);
    Tickets.SurveyComment.Reset();
    FWowTicketEvent Event;
    Event.Kind = EWowTicketEvent::Survey;
    Event.Status = 1;
    QueueTicketEvent(MoveTemp(Event));
}

void FWowPacketHandler::PublishTicket(FWowTicketEvent Event, bool bReplay)
{
    const auto& Previous = Tickets.Snapshot;
    const bool bIdentityChanged = Event.Kind != Previous.Kind || Event.TicketId != Previous.TicketId ||
        Event.ResponseId != Previous.ResponseId || !Event.Text.Equals(Previous.Text, ESearchCase::CaseSensitive) ||
        !Event.Response.Equals(Previous.Response, ESearchCase::CaseSensitive);
    const bool bPublish = bReplay || bIdentityChanged || !Tickets.bTicketKnown;

    if (bIdentityChanged)
    {
        if (Event.Kind == EWowTicketEvent::Ticket || Event.Kind == EWowTicketEvent::Response)
            DismissTicketSurvey(Tickets.SurveyRevision);
        ++Tickets.Revision;
    }
    if (Tickets.TicketId && Event.TicketId != Tickets.TicketId) Tickets.ClosedTicketId = Tickets.TicketId;
    Event.Revision = Tickets.Revision;
    Tickets.TicketId = Event.TicketId;
    Tickets.ResponseId = Event.ResponseId;
    Tickets.bTicketKnown = true;
    Tickets.Snapshot = MoveTemp(Event);
    if (bPublish) QueueTicketEvent(Tickets.Snapshot);
}

void FWowPacketHandler::UpdateTickets()
{
    if (!IsTicketSession())
    {
        if (Tickets.PlayerGuid) ResetTickets();
        return;
    }
    const double Now = FPlatformTime::Seconds();
    if (Tickets.StatusDeadline && Now >= Tickets.StatusDeadline)
    {
        Tickets.StatusDeadline = 0.;
        Tickets.bStatusKnown = Tickets.bEnabled = false;
        TicketError(TEXT("ERR_TICKET_DB_ERROR"));
    }
    if (Tickets.ReadDeadline && Now >= Tickets.ReadDeadline)
    {
        Tickets.ReadDeadline = 0.;
        Tickets.bTicketKnown = false;
        TicketError(TEXT("ERR_TICKET_DB_ERROR"));
    }
    if (Tickets.Action != FWowTicketState::EAction::None && Now >= Tickets.ActionDeadline)
    {
        Tickets.Action = FWowTicketState::EAction::None;
        Tickets.ActionDeadline = 0.;
        Tickets.bTicketKnown = false;
        TicketError(TEXT("ERR_TICKET_DB_ERROR"));
        // The server might have committed the write. Read its snapshot before enabling another write.
        SendTicketQuery();
    }
}

bool FWowPacketHandler::RequestTicketStatus()
{
    if (!BeginTicketSession()) return false;
    UpdateTickets();
    if (Tickets.StatusDeadline) return false;
    Tickets.StatusDeadline = FPlatformTime::Seconds() + TicketReplySeconds;
    if (OnSendPacket.ExecuteIfBound(WowOpcode::CMSG_GMTICKET_SYSTEMSTATUS, {})) return true;
    Tickets.StatusDeadline = 0.;
    return false;
}

bool FWowPacketHandler::RequestTicket()
{
    if (!BeginTicketSession()) return false;
    UpdateTickets();
    return SendTicketQuery();
}

bool FWowPacketHandler::SendTicketQuery()
{
    if (!IsTicketSession() || !OnSendPacket.IsBound() || Tickets.ReadDeadline ||
        Tickets.Action != FWowTicketState::EAction::None) return false;
    Tickets.ReadDeadline = FPlatformTime::Seconds() + TicketReplySeconds;
    if (OnSendPacket.ExecuteIfBound(WowOpcode::CMSG_GMTICKET_GETTICKET, {})) return true;
    Tickets.ReadDeadline = 0.;
    return false;
}

bool FWowPacketHandler::CanChangeTicket(uint32 ExpectedRevision, EWowTicketEvent RequiredKind, bool bRequireEnabled)
{
    UpdateTickets();
    return IsTicketSession() && OnSendPacket.IsBound() && Tickets.bTicketKnown && !Tickets.ReadDeadline &&
        Tickets.Revision == ExpectedRevision && Tickets.Snapshot.Kind == RequiredKind &&
        Tickets.Action == FWowTicketState::EAction::None &&
        (!bRequireEnabled || (Tickets.bStatusKnown && Tickets.bEnabled && !Tickets.StatusDeadline)) &&
        (RequiredKind == EWowTicketEvent::Empty || Tickets.TicketId != 0) &&
        (RequiredKind != EWowTicketEvent::Response || Tickets.ResponseId != 0);
}

bool FWowPacketHandler::SendTicketAction(FWowTicketState::EAction Action, uint16 Opcode, const TArray<uint8>& Body)
{
    Tickets.Action = Action;
    Tickets.ActionDeadline = FPlatformTime::Seconds() + TicketReplySeconds;
    if (OnSendPacket.ExecuteIfBound(Opcode, Body)) return true;
    Tickets.Action = FWowTicketState::EAction::None;
    Tickets.ActionDeadline = 0.;
    return false;
}

bool FWowPacketHandler::SendNewTicket(const FString& Text, bool bNeedResponse, bool bFollowUp)
{
    const auto* Player = EntityManager.GetLocalPlayer();
    if (!Player || CurrentMapId == MAX_uint32) return false;
    const FVector Position = Player->Movement.Position;
    if (Position.ContainsNaN() || Position.GetAbsMax() > 32000.) return false;

    TArray<uint8> Body;
    WriteField(Body, CurrentMapId);
    WriteField(Body, float(Position.X));
    WriteField(Body, float(Position.Y));
    WriteField(Body, float(Position.Z));
    if (const TCHAR* Error = EncodeTicketText(Text, Body))
    {
        TicketError(Error);
        return false;
    }
    WriteField(Body, uint32(bNeedResponse ? 17 : 1));
    Body.Add(bFollowUp ? 1 : 0);
    Body.AddZeroed(8); // No chat timestamps and no compressed chat history.
    return SendTicketAction(bFollowUp ? FWowTicketState::EAction::FollowUp : FWowTicketState::EAction::Create,
        WowOpcode::CMSG_GMTICKET_CREATE, Body);
}

bool FWowPacketHandler::CreateTicket(const FString& Text, bool bNeedResponse, uint32 ExpectedRevision)
{
    return CanChangeTicket(ExpectedRevision, EWowTicketEvent::Empty, true) && SendNewTicket(Text, bNeedResponse, false);
}

bool FWowPacketHandler::RequestMoreTicketHelp(const FString& Text, uint32 ExpectedRevision)
{
    return CanChangeTicket(ExpectedRevision, EWowTicketEvent::Response, true) && SendNewTicket(Text, true, true);
}

bool FWowPacketHandler::UpdateTicket(const FString& Text, uint32 ExpectedRevision)
{
    if (!CanChangeTicket(ExpectedRevision, EWowTicketEvent::Ticket, true) ||
        Text.Equals(Tickets.Snapshot.Text, ESearchCase::CaseSensitive)) return false;
    TArray<uint8> Body;
    if (const TCHAR* Error = EncodeTicketText(Text, Body))
    {
        TicketError(Error);
        return false;
    }
    return SendTicketAction(FWowTicketState::EAction::Update, WowOpcode::CMSG_GMTICKET_UPDATETEXT, Body);
}

bool FWowPacketHandler::DeleteTicket(uint32 ExpectedRevision)
{
    return CanChangeTicket(ExpectedRevision, EWowTicketEvent::Ticket, false) &&
        SendTicketAction(FWowTicketState::EAction::Delete, WowOpcode::CMSG_GMTICKET_DELETETICKET);
}

bool FWowPacketHandler::ResolveTicket(uint32 ExpectedRevision)
{
    return CanChangeTicket(ExpectedRevision, EWowTicketEvent::Response, false) &&
        SendTicketAction(FWowTicketState::EAction::Resolve, WowOpcode::CMSG_GMRESPONSE_RESOLVE);
}

bool FWowPacketHandler::CanUseTicketSurvey(uint32 OfferRevision) const
{
    return IsTicketSession() && OnSendPacket.IsBound() && Tickets.bSurveyOffered &&
        Tickets.SurveyRevision == OfferRevision && FDbcStore::Get().GMSurveys().ForLocale(0);
}

bool FWowPacketHandler::SetTicketSurveyAnswer(uint32 OfferRevision, int32 Question, int32 Rank, const FString& Comment)
{
    if (!CanUseTicketSurvey(OfferRevision)) return false;
    const auto& Survey = *FDbcStore::Get().GMSurveys().ForLocale(0);
    if (!Survey.Questions.IsValidIndex(Question)) return false;
    const auto& Answers = Survey.Questions[Question].Answers;
    TArray<uint8> Encoded;
    if (!Answers.IsValidIndex(Rank) || Answers[Rank].IsEmpty() || EncodeTicketText(Comment, Encoded, true)) return false;
    Tickets.SurveyAnswers[Question] = {uint8(Rank), Comment};
    return true;
}

bool FWowPacketHandler::SetTicketSurveyComment(uint32 OfferRevision, const FString& Comment)
{
    if (!CanUseTicketSurvey(OfferRevision)) return false;
    TArray<uint8> Encoded;
    if (EncodeTicketText(Comment, Encoded, true)) return false;
    Tickets.SurveyComment = Comment;
    return true;
}

bool FWowPacketHandler::SubmitTicketSurvey(uint32 OfferRevision)
{
    if (!CanUseTicketSurvey(OfferRevision)) return false;
    const auto& Survey = *FDbcStore::Get().GMSurveys().ForLocale(0);
    TArray<uint8> Body;
    WriteField(Body, Survey.Id);
    for (int32 Index = 0; Index < Survey.Questions.Num(); ++Index)
    {
        const auto& Answer = Tickets.SurveyAnswers[Index];
        WriteField(Body, Survey.Questions[Index].Id);
        WriteField(Body, Answer.Rank);
        if (EncodeTicketText(Answer.Comment, Body, true)) return false;
    }
    if (Survey.Questions.Num() < FWowGMSurvey::MaxQuestions) WriteField(Body, uint32(0));
    if (EncodeTicketText(Tickets.SurveyComment, Body, true)) return false;
    // The realm sends no acknowledgement. Retire the invitation before
    // calling the transport so repeated or reentrant submission is silent.
    DismissTicketSurvey(OfferRevision);
    return OnSendPacket.ExecuteIfBound(WowOpcode::CMSG_GMSURVEY_SUBMIT, Body);
}

void FWowPacketHandler::DismissTicketSurvey(uint32 OfferRevision)
{
    if (!Tickets.bSurveyOffered || Tickets.SurveyRevision != OfferRevision) return;
    Tickets.bSurveyOffered = false;
    Tickets.SurveyAnswers.Reset();
    Tickets.SurveyComment.Reset();
}

void FWowPacketHandler::HandleTicketStatus(FPacketReader& Reader)
{
    if (!IsTicketSession() || Reader.Remaining() != 4) return;
    const uint32 Status = Reader.ReadU32();
    if (Status != 0 && Status != 1 && Status != MAX_uint32) return;

    Tickets.StatusDeadline = 0.;
    Tickets.bStatusKnown = true;
    Tickets.bEnabled = Status == 1;
    FWowTicketEvent Event;
    Event.Kind = EWowTicketEvent::Status;
    Event.Status = Status == MAX_uint32 ? -1 : int32(Status);
    QueueTicketEvent(MoveTemp(Event));
}

void FWowPacketHandler::HandleTicketSnapshot(FPacketReader& Reader)
{
    if (!IsTicketSession() || !Reader.CanRead(4)) return;
    const uint32 Status = Reader.ReadU32();
    if (Status == 0 && Reader.Remaining() == 0)
    {
        Tickets.ReadDeadline = 0.;
        Tickets.bTicketKnown = false;
        TicketError(TEXT("ERR_TICKET_DB_ERROR"));
        return;
    }
    FWowTicketEvent Event;
    if (Status == 6)
    {
        if (!Reader.CanRead(4)) return;
        Event.TicketId = Reader.ReadU32();
        if (!Event.TicketId || Event.TicketId == Tickets.ClosedTicketId ||
            !ReadTicketText(Reader, Event.Text) || Reader.Remaining() != 15) return;
        Event.Kind = EWowTicketEvent::Ticket;
        Event.Category = Reader.ReadU8();
        Event.Age = Reader.ReadFloat();
        Event.Oldest = Reader.ReadFloat();
        Event.Update = Reader.ReadFloat();
        Event.Assigned = Reader.ReadU8();
        Event.Opened = Reader.ReadU8();
        if (!FMath::IsFinite(Event.Age) || !FMath::IsFinite(Event.Oldest) || !FMath::IsFinite(Event.Update) ||
            Event.Assigned > 2 || Event.Opened > 1) return;
        Event.Age = FMath::Max(0.f, Event.Age);
    }
    else if (Status != 10 || Reader.Remaining())
    {
        return;
    }
    const bool bRequested = Tickets.ReadDeadline != 0.;
    Tickets.ReadDeadline = 0.;
    PublishTicket(MoveTemp(Event), bRequested);
}

void FWowPacketHandler::HandleTicketCreated(FPacketReader& Reader)
{
    HandleTicketSave(Reader, true);
}

void FWowPacketHandler::HandleTicketUpdated(FPacketReader& Reader)
{
    HandleTicketSave(Reader, false);
}

void FWowPacketHandler::HandleTicketSave(FPacketReader& Reader, bool bCreate)
{
    using EAction = FWowTicketState::EAction;
    if (!IsTicketSession() || Reader.Remaining() != 4) return;
    const bool bMatchingAction = bCreate ?
        (Tickets.Action == EAction::Create || Tickets.Action == EAction::FollowUp) : Tickets.Action == EAction::Update;
    if (!bMatchingAction) return;

    const uint32 Result = Reader.ReadU32();
    const uint32 Success = bCreate ? 2 : 4;
    const uint32 Failure = bCreate ? 3 : 5;
    if (Result != Success && Result != Failure && !(bCreate && Result == 1)) return;

    Tickets.Action = EAction::None;
    Tickets.ActionDeadline = 0.;
    Tickets.bTicketKnown = false;
    if (Result == 1) TicketError(TEXT("ERR_TICKET_ALREADY_EXISTS"));
    else if (Result != Success)
        TicketError(bCreate ? TEXT("ERR_TICKET_CREATE_ERROR") : TEXT("ERR_TICKET_UPDATE_ERROR"));

    // A write acknowledgement does not carry the new ticket ID, text, or state.
    SendTicketQuery();
}

void FWowPacketHandler::HandleTicketDeleted(FPacketReader& Reader)
{
    using EAction = FWowTicketState::EAction;
    if (!IsTicketSession() || Reader.Remaining() != 4) return;
    if (Reader.ReadU32() != 9)
    {
        if (Tickets.Action != EAction::Delete) return;
        Tickets.Action = EAction::None;
        Tickets.ActionDeadline = 0.;
        Tickets.bTicketKnown = false;
        TicketError(TEXT("ERR_TICKET_DB_ERROR"));
        SendTicketQuery();
        return;
    }
    if (Tickets.Action != EAction::None && Tickets.Action != EAction::Delete && Tickets.Action != EAction::Resolve)
        return;
    // A resolving AzerothCore realm sends 04F1 and then 0218/0212.
    if (Tickets.Action == EAction::Resolve) return;
    Tickets.Action = EAction::None;
    Tickets.ActionDeadline = 0.;
    PublishTicket(FWowTicketEvent{});
}

void FWowPacketHandler::HandleTicketStatusUpdate(FPacketReader& Reader)
{
    using EAction = FWowTicketState::EAction;
    if (!IsTicketSession() || Reader.Remaining() != 4) return;
    const uint32 Status = Reader.ReadU32();
    switch (Status)
    {
    case 1:
    case 4:
        SendTicketQuery();
        break;
    case 2:
    case 3:
    {
        Tickets.Action = EAction::None;
        Tickets.ActionDeadline = 0.;
        Tickets.ReadDeadline = 0.;
        PublishTicket(FWowTicketEvent{});
        if (Status == 3) QueueTicketSurvey();
        else DismissTicketSurvey(Tickets.SurveyRevision);
        break;
    }
    default:
        break;
    }
}

void FWowPacketHandler::HandleTicketResponse(FPacketReader& Reader)
{
    if (!IsTicketSession() || !Reader.CanRead(8)) return;
    const bool bRequested = Tickets.ReadDeadline != 0.;
    FWowTicketEvent Event;
    Event.Kind = EWowTicketEvent::Response;
    Event.ResponseId = Reader.ReadU32();
    Event.TicketId = Reader.ReadU32();
    if (!Event.ResponseId || !Event.TicketId || Event.TicketId == Tickets.ClosedTicketId ||
        (!bRequested && Tickets.bTicketKnown && Tickets.TicketId != Event.TicketId) ||
        !ReadTicketText(Reader, Event.Text)) return;

    // AzerothCore splits at byte offsets, including inside a UTF-8 character.
    TArray<uint8> Response;
    for (int32 Part = 0; Part < 4; ++Part)
        if (!ReadStringBytes(Reader, MaxResponseChunkBytes, Response)) return;
    if (Reader.Remaining() || !DecodeString(Response, Event.Response)) return;

    Tickets.ReadDeadline = 0.;
    PublishTicket(MoveTemp(Event), bRequested);
}

void FWowPacketHandler::HandleTicketResponseStatus(FPacketReader& Reader)
{
    using EAction = FWowTicketState::EAction;
    if (!IsTicketSession() || Reader.Remaining() != 1) return;
    const uint8 Survey = Reader.ReadU8();
    if (Survey > 1) return;
    if (FParse::Param(FCommandLine::Get(), TEXT("WowPacketAudit")))
        UE_LOG(LogWowTicketAudit, Log, TEXT("gm-survey-offer=%u"), uint32(Survey));
    if (Tickets.Action != EAction::Resolve) return;

    Tickets.Action = EAction::None;
    Tickets.ActionDeadline = 0.;
    PublishTicket(FWowTicketEvent{});
    if (Survey) QueueTicketSurvey();
    else DismissTicketSurvey(Tickets.SurveyRevision);
}

void FWowPacketHandler::HandleTicketResponseError(FPacketReader& Reader)
{
    using EAction = FWowTicketState::EAction;
    if (!IsTicketSession() || Reader.Remaining()) return;
    if (Tickets.ReadDeadline) Tickets.bTicketKnown = false;
    Tickets.ReadDeadline = 0.;
    if (Tickets.Action == EAction::Resolve)
    {
        Tickets.Action = EAction::None;
        Tickets.ActionDeadline = 0.;
    }
    TicketError(TEXT("ERR_GMRESPONSE_DB_ERROR"));
}
