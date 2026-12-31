#include "WowPacketHandler.h"
#include "WowOpcodes.h"

void FWowPacketHandler::HandleTriggerCinematic(FPacketReader& R)
{
    if (R.Remaining() != 4) return;
    const uint32 Sequence = R.ReadU32();
    if (!Sequence) return;

    // The acknowledgements carry no sequence ID. Only the newest request owns them.
    CinematicSequence = Sequence;
    ++CinematicRevision;
    NextCinematicSegment = 0;
}

bool FWowPacketHandler::NotifyCinematicCamera(uint64 Revision, int32 SegmentIndex)
{
    // A CinematicSequences record has up to eight camera slots.
    constexpr int32 MaxCameraSegments = 8;
    if (!CinematicSequence || Revision != CinematicRevision ||
        SegmentIndex != NextCinematicSegment || SegmentIndex >= MaxCameraSegments || !OnSendPacket.IsBound())
        return false;

    ++NextCinematicSegment;
    OnSendPacket.Execute(WowOpcode::CMSG_NEXT_CINEMATIC_CAMERA, {});
    return true;
}

bool FWowPacketHandler::FinishCinematic(uint64 Revision)
{
    if (!CinematicSequence || Revision != CinematicRevision || !OnSendPacket.IsBound()) return false;

    ResetCinematic();
    OnSendPacket.Execute(WowOpcode::CMSG_COMPLETE_CINEMATIC, {});
    return true;
}

void FWowPacketHandler::ResetCinematic()
{
    if (!CinematicSequence) return;

    CinematicSequence = 0;
    ++CinematicRevision;
    NextCinematicSegment = 0;
}
