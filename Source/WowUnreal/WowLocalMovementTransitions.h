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
	inline constexpr uint32 VerticalMask = WowMovementFlags::ASCENDING | WowMovementFlags::DESCENDING;
	inline constexpr uint32 VerticalModes = WowMovementFlags::FLYING | WowMovementFlags::SWIMMING;
	inline constexpr float MouseLookSendDelta = 0.1f;

	inline bool NeedsFlightPitchUpdate(uint32 Flags, float PreviousPitch, float Pitch)
	{
		// Original mouse-look updates when the stored mover pitch changes by at least 0.1 radians.
		return (Flags & WowMovementFlags::FLYING) && FMath::Abs(Pitch - PreviousPitch) >= MouseLookSendDelta;
	}
	inline bool NeedsFacingUpdate(float Previous, float Facing)
	{
		return FMath::Abs(FMath::FindDeltaAngleRadians(Previous, Facing)) >= MouseLookSendDelta;
	}

	inline TArray<FWowLocalMovementEvent, TInlineAllocator<7>> BuildEvents(
		uint32 PreviousFlags, uint32 CurrentFlags, uint16 ModeOpcode, bool bFacingChanged = false, bool bPitchChanged = false)
	{
		TArray<FWowLocalMovementEvent, TInlineAllocator<7>> Events;
		const uint32 Changed = PreviousFlags ^ CurrentFlags;
		const bool bWalkChanged = (Changed & WowMovementFlags::WALK_MODE) != 0;
		const bool bVerticalChanged = (CurrentFlags & VerticalModes) && (Changed & VerticalMask);
		// Each event carries the state after its own transition. A simultaneous
		// takeoff, landing, or swim transition reaches the server before the input edges.
		const uint32 DeferredChanges = (Changed & (HorizontalMask | WowMovementFlags::WALK_MODE))
			| (bVerticalChanged ? Changed & VerticalMask : 0);
		uint32 ReportedFlags = CurrentFlags ^ DeferredChanges;
		if (ModeOpcode != WowOpcode::MSG_MOVE_HEARTBEAT || !(DeferredChanges || bFacingChanged || bPitchChanged))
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
		if (bWalkChanged)
		{
			ReportedFlags = (ReportedFlags & ~WowMovementFlags::WALK_MODE) | (CurrentFlags & WowMovementFlags::WALK_MODE);
			const uint16 Opcode = CurrentFlags & WowMovementFlags::WALK_MODE
				? WowOpcode::MSG_MOVE_SET_WALK_MODE : WowOpcode::MSG_MOVE_SET_RUN_MODE;
			Events.Add({Opcode, ReportedFlags});
		}
		if (bVerticalChanged)
		{
			ReportedFlags = (ReportedFlags & ~VerticalMask) | (CurrentFlags & VerticalMask);
			uint16 Opcode = WowOpcode::MSG_MOVE_STOP_ASCEND;
			if (CurrentFlags & WowMovementFlags::ASCENDING) Opcode = WowOpcode::MSG_MOVE_START_ASCEND;
			else if (CurrentFlags & WowMovementFlags::DESCENDING) Opcode = WowOpcode::MSG_MOVE_START_DESCEND;
			Events.Add({Opcode, ReportedFlags});
		}
		if (bFacingChanged) Events.Add({WowOpcode::MSG_MOVE_SET_FACING, ReportedFlags});
		if (bPitchChanged) Events.Add({WowOpcode::MSG_MOVE_SET_PITCH, ReportedFlags});
		return Events;
	}
}
