#include "WowConnectionManager.h"
#include "WowOpcodes.h"

bool UWowConnectionManager::SendTutorialFlag(int32 ZeroBasedId)
{
    return WorldSocket.IsValid() && State == EWowSessionState::WorldInGame &&
        PacketHandler.SetTutorialFlag(ZeroBasedId);
}

bool UWowConnectionManager::SendTutorialClear()
{
    return WorldSocket.IsValid() && State == EWowSessionState::WorldInGame &&
        PacketHandler.SetAllTutorialFlags(true);
}

bool UWowConnectionManager::SendTutorialReset()
{
    return WorldSocket.IsValid() && State == EWowSessionState::WorldInGame &&
        PacketHandler.SetAllTutorialFlags(false);
}

void FWowPacketHandler::HandleTutorialFlags(FPacketReader& R)
{
    if (R.Remaining() != static_cast<int32>(sizeof(TutorialFlags))) return;

    uint32 Words[TutorialWordCount];
    for (uint32& Word : Words)
        Word = R.ReadU32();

    if (bHasTutorialFlags && FMemory::Memcmp(TutorialFlags, Words, sizeof(Words)) == 0) return;

    FMemory::Memcpy(TutorialFlags, Words, sizeof(Words));
    bHasTutorialFlags = true;
    OnTutorialFlagsChanged.Broadcast();
}

void FWowPacketHandler::ResetTutorialFlags()
{
    if (!bHasTutorialFlags) return;

    FMemory::Memzero(TutorialFlags, sizeof(TutorialFlags));
    bHasTutorialFlags = false;
    OnTutorialFlagsChanged.Broadcast();
}

bool FWowPacketHandler::IsTutorialFlagged(int32 ZeroBasedId) const
{
    if (!bHasTutorialFlags || ZeroBasedId < 0 || ZeroBasedId >= TutorialWordCount * 32) return false;

    return (TutorialFlags[ZeroBasedId / 32] & (uint32(1) << (ZeroBasedId % 32))) != 0;
}

bool FWowPacketHandler::HasAnyTutorialFlag() const
{
    for (const uint32 Word : TutorialFlags)
        if (Word != 0) return true;
    return false;
}

bool FWowPacketHandler::SetTutorialFlag(int32 ZeroBasedId)
{
    if (!OnSendPacket.IsBound() || !bHasTutorialFlags || ZeroBasedId < 0 ||
        ZeroBasedId >= TutorialWordCount * 32 || IsTutorialFlagged(ZeroBasedId))
        return false;

    // Every valid ID fits in one byte, but the wire field is uint32.
    OnSendPacket.Execute(WowOpcode::CMSG_TUTORIAL_FLAG, {static_cast<uint8>(ZeroBasedId), 0, 0, 0});
    TutorialFlags[ZeroBasedId / 32] |= uint32(1) << (ZeroBasedId % 32);
    OnTutorialFlagsChanged.Broadcast();
    return true;
}

bool FWowPacketHandler::SetAllTutorialFlags(bool bFlagged)
{
    if (!OnSendPacket.IsBound()) return false;

    OnSendPacket.Execute(bFlagged ? WowOpcode::CMSG_TUTORIAL_CLEAR : WowOpcode::CMSG_TUTORIAL_RESET, {});
    const uint32 Word = bFlagged ? MAX_uint32 : 0;
    bool bChanged = !bHasTutorialFlags;
    for (uint32& Current : TutorialFlags)
    {
        bChanged |= Current != Word;
        Current = Word;
    }
    bHasTutorialFlags = true;
    if (bChanged) OnTutorialFlagsChanged.Broadcast();
    return true;
}
