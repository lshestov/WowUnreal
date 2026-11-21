#include "WowConnectionManager.h"
#include "Net/WowWorldSocket.h"
#include "WowOpcodes.h"

TArray<uint8> UWowConnectionManager::BuildChatComplaintPacket(uint64 SenderGuid, uint32 SenderContext,
    uint32 Type, uint32 ChannelId, uint32 AgeSeconds, const FString& Description)
{
    const FTCHARToUTF8 Utf8(*Description);
    constexpr int32 FixedPayloadSize = 1 + 8 + 4 * 4;
    constexpr int32 MaxWorldPacketSize = 10239; // AzerothCore limit, including the four-byte opcode.
    constexpr int32 MaxDescriptionSize = MaxWorldPacketSize - 4 - FixedPayloadSize - 1;
    if (Utf8.Length() > MaxDescriptionSize) return {};

    TArray<uint8> Data;
    Data.Reserve(FixedPayloadSize + Utf8.Length() + 1);
    Data.Add(1); // Chat spam, as opposed to mail spam.
    const auto AppendLittleEndian = [&Data](uint64 Value, int32 Size)
    {
        for (int32 Index = 0; Index < Size; ++Index)
            Data.Add(static_cast<uint8>(Value >> (8 * Index)));
    };
    AppendLittleEndian(SenderGuid, 8);
    AppendLittleEndian(SenderContext, 4);
    AppendLittleEndian(Type, 4);
    AppendLittleEndian(ChannelId, 4);
    AppendLittleEndian(AgeSeconds, 4);
    Data.Append(reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length());
    Data.Add(0);
    return Data;
}

bool UWowConnectionManager::SendChatComplaint(uint64 SenderGuid, uint32 SenderContext, uint32 Type,
    uint32 ChannelId, uint32 AgeSeconds, const FString& Description)
{
    const uint64 PlayerGuid = PacketHandler.EntityManager.LocalPlayerGuid;
    if (!WorldSocket || State != EWowSessionState::WorldInGame || !PacketHandler.ChatComplaintMode ||
        !PlayerGuid || !SenderGuid || SenderGuid == PlayerGuid || PacketHandler.HasComplainedAboutChatSender(SenderGuid))
        return false;

    if (PacketHandler.FriendsList.ContainsByPredicate(
        [SenderGuid](const FWowFriendInfo& Friend) { return Friend.Guid == SenderGuid; }))
        return false;

    const TArray<uint8> Data = BuildChatComplaintPacket(SenderGuid, SenderContext, Type, ChannelId, AgeSeconds, Description);
    if (Data.IsEmpty()) return false;

    WorldSocket->SendPacket(WowOpcode::CMSG_COMPLAIN, Data);
    PacketHandler.RememberChatComplaint(SenderGuid);
    return true;
}

void FWowPacketHandler::ResetChatComplaintState()
{
    ChatComplaintMode = 0;
    ComplainedChatSenders.Reset();
}

void FWowPacketHandler::RememberChatComplaint(uint64 SenderGuid)
{
    // The Wrath client keeps up to 32 complained-about senders per login.
    constexpr int32 MaxComplainedSenders = 32;
    if (ComplainedChatSenders.Num() == MaxComplainedSenders)
        ComplainedChatSenders.Pop(EAllowShrinking::No);
    ComplainedChatSenders.Insert(SenderGuid, 0);
}

void FWowPacketHandler::HandleFeatureSystemStatus(FPacketReader& R)
{
    if (R.Remaining() != 2) return;
    const uint8 Mode = R.ReadU8();
    R.ReadU8(); // Voice chat feature status.
    if (Mode <= 2) ChatComplaintMode = Mode;
}

void FWowPacketHandler::HandleChatComplaintResult(FPacketReader& R)
{
    const int32 Size = R.Remaining();
    if (Size != 1 && Size != 2) return;
    const uint8 Result = R.ReadU8();
    // AzerothCore sends just the result. The original client also reads a reason.
    const uint8 Reason = Size == 2 ? R.ReadU8() : 0;
    if (Result == 1) ChatComplaintMode = 0;
    if (Reason != 12) OnChatComplaintAcknowledged.Broadcast(); // Reason 12 belongs to Calendar.
}
