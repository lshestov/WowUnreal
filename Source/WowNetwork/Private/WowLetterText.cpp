#include "WowPacketHandler.h"

void FWowPacketHandler::RequestLetterText(uint64 Guid)
{
    if (!Guid || !OnSendPacket.IsBound() || LetterTexts.Contains(Guid) || PendingLetterTexts.Contains(Guid)) return;
    if (FailedLetterGuid == Guid) FailedLetterGuid = 0;
    PendingLetterTexts.Add(Guid);
    // Only the success response identifies its item. Serialize requests so an
    // anonymous failure always belongs to the letter at the front of the queue.
    if (PendingLetterTexts.Num() == 1) SendNextLetterQuery();
}

void FWowPacketHandler::SendNextLetterQuery()
{
    if (PendingLetterTexts.IsEmpty() || !OnSendPacket.IsBound()) return;
    TArray<uint8> Body;
    const uint64 Guid = PendingLetterTexts[0];
    Body.Append(reinterpret_cast<const uint8*>(&Guid), sizeof(Guid));
    OnSendPacket.Execute(WowOpcode::CMSG_ITEM_TEXT_QUERY, Body);
}

void FWowPacketHandler::HandleLetterText(FPacketReader& R)
{
    if (PendingLetterTexts.IsEmpty() || !R.CanRead(1)) return;
    const uint64 Guid = PendingLetterTexts[0];
    const uint8 Status = R.ReadU8();
    if (Status == 0)
    {
        if (!R.CanRead(9) || R.ReadU64() != Guid || R.Data[R.Size - 1] != 0) return;
        FString Text = R.ReadCString();
        if (R.Remaining() != 0) return;
        LetterTexts.Add(Guid, MoveTemp(Text));
    }
    else if (Status == 1 && R.Remaining() == 0)
    {
        FailedLetterGuid = Guid;
    }
    else return;

    PendingLetterTexts.RemoveAt(0);
    SendNextLetterQuery();
    RefreshLetterRead(Guid);
}

void FWowPacketHandler::ResetLetterTexts()
{
    LetterTexts.Reset();
    PendingLetterTexts.Reset();
    FailedLetterGuid = 0;
}
