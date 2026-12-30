#include "WowPacketHandler.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
template <typename T>
void AddField(TArray<uint8>& Bytes, T Value)
{
    Bytes.Append(reinterpret_cast<const uint8*>(&Value), sizeof(Value));
}

TArray<uint8> TicketBody(uint32 Id, const char* Text)
{
    TArray<uint8> Bytes;
    AddField(Bytes, 6u);
    AddField(Bytes, Id);
    Bytes.Append(reinterpret_cast<const uint8*>(Text), FCStringAnsi::Strlen(Text) + 1);
    Bytes.Add(1);
    AddField(Bytes, 2.5f);
    AddField(Bytes, 4.f);
    AddField(Bytes, 0.125f);
    Bytes.Append({2, 1});
    return Bytes;
}

TArray<uint8> ResponseBody(uint32 Id)
{
    TArray<uint8> Bytes;
    AddField(Bytes, 1u);
    AddField(Bytes, Id);
    Bytes.Append({'t', 'e', 'x', 't', 0});
    // A server chunk boundary can be inside a multibyte character.
    Bytes.Append({'A', 0xC3, 0, 0xA9, 'B', 0, 0, 0});
    return Bytes;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowTicketPacketTest, "WowUnreal.Network.GmTickets",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowTicketPacketTest::RunTest(const FString&)
{
    using namespace WowOpcode;
    FWowPacketHandler H;
    auto& S = H.Tickets;
    H.EntityManager.LocalPlayerGuid = 42;
    auto& Player = H.EntityManager.PromoteToTyped(42, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
    Player.Movement.Position = FVector(12.5, -91.25, 30);
    H.CurrentMapId = 571;
    TArray<uint32> Sent;
    TArray<uint8> Body;
    H.OnSendPacket.BindLambda([&](uint32 Op, const TArray<uint8>& Bytes) { Sent.Add(Op); Body = Bytes; });

    TestTrue(TEXT("Both initial queries are sent in the same frame and coalesce independently"),
        H.RequestTicketStatus() && H.RequestTicket() && !H.RequestTicketStatus() && !H.RequestTicket() &&
        Sent == TArray<uint32>{CMSG_GMTICKET_SYSTEMSTATUS, CMSG_GMTICKET_GETTICKET});
    H.HandlePacket(SMSG_GMTICKET_SYSTEMSTATUS, {1, 0, 0});
    H.HandlePacket(SMSG_GMTICKET_SYSTEMSTATUS, {1, 0, 0, 0, 0});
    H.HandlePacket(SMSG_GMTICKET_SYSTEMSTATUS, {2, 0, 0, 0});
    TestTrue(TEXT("Invalid status responses leave the queue unavailable"), !S.bStatusKnown && !S.bEnabled);
    H.HandlePacket(SMSG_GMTICKET_GETTICKET, {10, 0, 0, 0});
    TestTrue(TEXT("An empty snapshot permits no writes before status"),
        S.bTicketKnown && S.Events.Num() == 1 && S.Events.Last().Kind == EWowTicketEvent::Empty &&
        !H.CreateTicket(TEXT("valid note"), false, S.Revision));
    H.HandlePacket(SMSG_GMTICKET_SYSTEMSTATUS, {0, 0, 0, 0});
    TestTrue(TEXT("A disabled server rejects creation"), S.bStatusKnown && !S.bEnabled &&
        !H.CreateTicket(TEXT("valid note"), true, S.Revision));
    H.HandlePacket(SMSG_GMTICKET_SYSTEMSTATUS, {1, 0, 0, 0});
    const uint32 EmptyRevision = S.Revision;
    TestTrue(TEXT("Reject empty or oversized text without sending"),
        !H.CreateTicket(TEXT(" \t\r\n "), true, EmptyRevision) && S.Events.Last().ErrorKey == TEXT("ERR_TICKET_NO_TEXT") &&
        !H.CreateTicket(FString::ChrN(501, TEXT('x')), true, EmptyRevision) &&
        S.Events.Last().ErrorKey == TEXT("ERR_TICKET_TEXT_TOO_LONG") && Sent.Num() == 2);
    TestTrue(TEXT("Create with exact revision and suppress duplicates"), H.CreateTicket(TEXT("valid note"), true, EmptyRevision) &&
        !H.CreateTicket(TEXT("valid note"), true, EmptyRevision) && Sent.Num() == 3 && Sent.Last() == CMSG_GMTICKET_CREATE);
    {
        FPacketReader Reader(Body);
        TestTrue(TEXT("Map and position, response flag and empty chat history"), Reader.ReadU32() == 571 &&
            Reader.ReadFloat() == 12.5f && Reader.ReadFloat() == -91.25f && Reader.ReadFloat() == 30.f &&
            Reader.ReadCString() == TEXT("valid note") && Reader.Remaining() == 13 && Reader.ReadU32() == 17 &&
            Reader.ReadU8() == 0 && Reader.ReadU32() == 0 && Reader.ReadU32() == 0);
    }

    H.HandlePacket(SMSG_GMTICKET_CREATE, {2, 0, 0, 0, 0});
    H.HandlePacket(SMSG_GMTICKET_UPDATETEXT, {4, 0, 0, 0});
    TestEqual(TEXT("Malformed and mismatched acknowledgements are ignored"), Sent.Num(), 3);
    const int32 EventsBeforeAck = S.Events.Num();
    H.HandlePacket(SMSG_GMTICKET_CREATE, {2, 0, 0, 0});
    H.HandlePacket(SMSG_GMTICKET_CREATE, {2, 0, 0, 0});
    TestTrue(TEXT("Real acknowledgement triggers one reread without publishing the draft"),
        Sent.Num() == 4 && Sent.Last() == CMSG_GMTICKET_GETTICKET && S.Events.Num() == EventsBeforeAck &&
        !S.bTicketKnown && S.TicketId == 0);

    const auto Current = TicketBody(99, "valid note");
    for (int32 Length = 0; Length < Current.Num(); ++Length)
        H.HandlePacket(SMSG_GMTICKET_GETTICKET, TArray<uint8>(Current.GetData(), Length));
    H.HandlePacket(SMSG_GMTICKET_GETTICKET, TicketBody(0, "valid note"));
    TestTrue(TEXT("Truncated and unidentifiable snapshots remain pending"), !S.bTicketKnown && !H.RequestTicket());
    H.HandlePacket(SMSG_GMTICKET_GETTICKET, Current);
    const uint32 OpenRevision = S.Revision;
    const auto& Open = S.Events.Last();
    TestTrue(TEXT("An authoritative 0212 publishes the original FrameXML arguments"),
        S.bTicketKnown && S.TicketId == 99 && Open.Kind == EWowTicketEvent::Ticket && Open.Category == 1 &&
        Open.Text == TEXT("valid note") && Open.Age == 2.5f && Open.Oldest == 4.f && Open.Update == 0.125f &&
        Open.Assigned == 2 && Open.Opened == 1 && Open.TicketId == 99 && Open.Revision == OpenRevision);
    const int32 OpenEvents = S.Events.Num();
    H.HandlePacket(SMSG_GM_TICKET_STATUS_UPDATE, {1, 0, 0, 0});
    TestTrue(TEXT("0328 notification requests fresh details"), Sent.Last() == CMSG_GMTICKET_GETTICKET);
    H.HandlePacket(SMSG_GMTICKET_GETTICKET, Current);
    TestTrue(TEXT("Reloading the same snapshot replays it without invalidating the form"), S.Revision == OpenRevision &&
        S.Events.Num() == OpenEvents + 1 && S.Events.Last().Kind == EWowTicketEvent::Ticket);
    TestTrue(TEXT("Reject a stale form and a duplicate text"), !H.UpdateTicket(TEXT("modified"), EmptyRevision) &&
        !H.UpdateTicket(TEXT("valid note"), OpenRevision));
    TestTrue(TEXT("An update carries only the new C-string"), H.UpdateTicket(TEXT("Valid note"), OpenRevision) &&
        Sent.Last() == CMSG_GMTICKET_UPDATETEXT && Body == TArray<uint8>{'V','a','l','i','d',' ','n','o','t','e',0});
    H.HandlePacket(SMSG_GMTICKET_UPDATETEXT, {4, 0, 0, 0});
    H.HandlePacket(SMSG_GMTICKET_GETTICKET, TicketBody(99, "Valid note"));
    TestTrue(TEXT("Case changes invalidate the old edit revision"), S.Revision != OpenRevision &&
        !H.UpdateTicket(TEXT("second edit"), OpenRevision));

    // The disabled queue prevents a write even when a ticket is already open.
    H.HandlePacket(SMSG_GMTICKET_SYSTEMSTATUS, {0, 0, 0, 0});
    TestTrue(TEXT("Disable updates but allow the owner to abandon an existing ticket"),
        !H.UpdateTicket(TEXT("second edit"), S.Revision) && H.DeleteTicket(S.Revision) &&
        Sent.Last() == CMSG_GMTICKET_DELETETICKET && Body.IsEmpty());
    H.HandlePacket(SMSG_GMTICKET_DELETETICKET, {9, 0, 0, 0});
    H.HandlePacket(SMSG_GMTICKET_GETTICKET, {10, 0, 0, 0});
    H.HandlePacket(SMSG_GMTICKET_GETTICKET, Current);
    TestTrue(TEXT("Deletion clears both IDs and stale snapshots do not revive the ticket"), S.bTicketKnown &&
        !S.TicketId && !S.ResponseId && S.Events.Last().Kind == EWowTicketEvent::Empty);

    H.HandlePacket(SMSG_GMTICKET_SYSTEMSTATUS, {1, 0, 0, 0});
    TestTrue(TEXT("Request the next ticket snapshot independently"), H.RequestTicket());
    const auto Response = ResponseBody(100);
    for (int32 Length = 0; Length < Response.Num(); ++Length)
        H.HandlePacket(SMSG_GMRESPONSE_RECEIVED, TArray<uint8>(Response.GetData(), Length));
    TestEqual(TEXT("Truncated response never opens a ticket"), S.ResponseId, 0u);
    H.HandlePacket(SMSG_GMRESPONSE_RECEIVED, Response);
    TestTrue(TEXT("Complete response preserves UTF-8 across chunks and sets both IDs"), S.TicketId == 100 &&
        S.ResponseId == 1 && S.Events.Last().Response == TEXT("A\u00E9B") && S.Events.Last().Text == TEXT("text"));
    const uint32 ResponseRevision = S.Revision;
    TestTrue(TEXT("Follow-up uses create with separate flags"), H.RequestMoreTicketHelp(TEXT("follow up"), ResponseRevision) &&
        Sent.Last() == CMSG_GMTICKET_CREATE && Body.Num() == 39 && Body[26] == 17 && Body[30] == 1 &&
        !H.ResolveTicket(ResponseRevision));
    H.HandlePacket(SMSG_GMTICKET_CREATE, {3, 0, 0, 0});
    TestTrue(TEXT("Server refusal publishes an error and rereads the response"),
        S.Events.Last().ErrorKey == TEXT("ERR_TICKET_CREATE_ERROR") && Sent.Last() == CMSG_GMTICKET_GETTICKET);
    H.HandlePacket(SMSG_GMRESPONSE_RECEIVED, Response);
    TestTrue(TEXT("Resolve an open GM response exactly once"),
        H.ResolveTicket(ResponseRevision) && !H.ResolveTicket(ResponseRevision) &&
        Sent.Last() == CMSG_GMRESPONSE_RESOLVE && Body.IsEmpty());
    H.HandlePacket(SMSG_GMRESPONSE_STATUS_UPDATE, {1, 0});
    TestEqual(TEXT("A multi-byte resolve payload is rejected"), S.TicketId, 100u);
    H.HandlePacket(SMSG_GMRESPONSE_STATUS_UPDATE, {1});
    H.HandlePacket(SMSG_GMRESPONSE_STATUS_UPDATE, {1});
    H.HandlePacket(SMSG_GMTICKET_DELETETICKET, {9, 0, 0, 0});
    H.HandlePacket(SMSG_GMTICKET_GETTICKET, {10, 0, 0, 0});
    TestTrue(TEXT("Resolve clears the obsolete ticket and preserves the single survey event"),
        !S.TicketId && !S.ResponseId && S.Events.Last().Kind == EWowTicketEvent::Survey &&
        !H.ResolveTicket(ResponseRevision));

    TestTrue(TEXT("A subsequent creation can time out after being sent"),
        H.CreateTicket(TEXT("another ticket"), false, S.Revision) && Sent.Last() == CMSG_GMTICKET_CREATE);
    S.ActionDeadline = FPlatformTime::Seconds() - 1.;
    const int32 BeforeTimeout = Sent.Num();
    H.UpdateTickets();
    H.HandlePacket(SMSG_GMTICKET_CREATE, {2, 0, 0, 0});
    TestTrue(TEXT("Recover an uncertain write through a read, without retrying either mutation or stale ACK"),
        Sent.Num() == BeforeTimeout + 1 && Sent.Last() == CMSG_GMTICKET_GETTICKET && !S.bTicketKnown &&
        !H.CreateTicket(TEXT("another ticket"), false, S.Revision) && S.Events.Last().ErrorKey == TEXT("ERR_TICKET_DB_ERROR"));
    H.HandlePacket(SMSG_GMTICKET_GETTICKET, TicketBody(101, "another ticket"));
    TestTrue(TEXT("Recovery uses the server's committed ticket"), S.TicketId == 101 &&
        S.Events.Last().Kind == EWowTicketEvent::Ticket);
    H.HandlePacket(SMSG_GMRESPONSE_DB_ERROR, {});
    TestTrue(TEXT("The GM response database error has its own localized key"),
        S.Events.Last().Kind == EWowTicketEvent::Error && S.Events.Last().ErrorKey == TEXT("ERR_GMRESPONSE_DB_ERROR"));
    H.HandlePacket(SMSG_GM_TICKET_STATUS_UPDATE, {3, 0, 0, 0});
    TestTrue(TEXT("Legacy survey notification closes the prior ticket"),
        !S.TicketId && S.Events.Last().Kind == EWowTicketEvent::Survey);

    H.ResetTickets();
    H.HandlePacket(SMSG_GMTICKET_SYSTEMSTATUS, {1, 0, 0, 0});
    H.HandlePacket(SMSG_GMTICKET_GETTICKET, Current);
    TestTrue(TEXT("A fresh session ignores old packets and begins with neither status nor ticket"),
        S.Events.IsEmpty() && !S.bStatusKnown && !S.bTicketKnown && !S.bEnabled &&
        !H.CreateTicket(TEXT("old form"), true, ResponseRevision));
    return true;
}
#endif
