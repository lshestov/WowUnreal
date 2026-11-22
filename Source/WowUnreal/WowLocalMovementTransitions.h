#pragma once

#include "CoreMinimal.h"
#include "WowAnimationController.h"
#include "WowOpcodes.h"

struct FWowLocalMovementEvent
{
	uint16 Opcode;
	uint32 MoveFlags;
};

namespace WowLocalMovement
{
	inline constexpr uint32 LongitudinalMask = WowMovementFlags::FORWARD | WowMovementFlags::BACKWARD;
	inline constexpr uint32 StrafeMask = WowMovementFlags::STRAFE_LEFT | WowMovementFlags::STRAFE_RIGHT;
	inline constexpr uint32 HorizontalMask = LongitudinalMask | StrafeMask;

	inline TArray<FWowLocalMovementEvent, TInlineAllocator<3>> BuildEvents(
		uint32 PreviousFlags, uint32 CurrentFlags, uint16 ModeOpcode)
	{
		TArray<FWowLocalMovementEvent, TInlineAllocator<3>> Events;
		const uint32 Changed = PreviousFlags ^ CurrentFlags;
		// Each event carries the state after its own transition. A simultaneous
		// landing or swim transition must still reach the server before the input edges.
		uint32 ReportedFlags = CurrentFlags ^ (Changed & HorizontalMask);
		if (ModeOpcode != WowOpcode::MSG_MOVE_HEARTBEAT || !(Changed & HorizontalMask))
			Events.Add({ModeOpcode, ReportedFlags});

		if (Changed & LongitudinalMask)
		{
			ReportedFlags = (ReportedFlags & ~LongitudinalMask) | (CurrentFlags & LongitudinalMask);
			uint16 Opcode = WowOpcode::MSG_MOVE_STOP;
			if (CurrentFlags & WowMovementFlags::FORWARD) Opcode = WowOpcode::MSG_MOVE_START_FORWARD;
			else if (CurrentFlags & WowMovementFlags::BACKWARD) Opcode = WowOpcode::MSG_MOVE_START_BACKWARD;
			Events.Add({Opcode, ReportedFlags});
		}

		if (Changed & StrafeMask)
		{
			ReportedFlags = (ReportedFlags & ~StrafeMask) | (CurrentFlags & StrafeMask);
			uint16 Opcode = WowOpcode::MSG_MOVE_STOP_STRAFE;
			if (CurrentFlags & WowMovementFlags::STRAFE_LEFT) Opcode = WowOpcode::MSG_MOVE_START_STRAFE_LEFT;
			else if (CurrentFlags & WowMovementFlags::STRAFE_RIGHT) Opcode = WowOpcode::MSG_MOVE_START_STRAFE_RIGHT;
			Events.Add({Opcode, ReportedFlags});
		}
		return Events;
	}
}
