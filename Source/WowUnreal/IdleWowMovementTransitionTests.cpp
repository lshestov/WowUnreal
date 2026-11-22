#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "WowConnectionManager.h"
#include "WowLocalMovementTransitions.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowLocalMovementTransitionsTest, "WowUnreal.Traversal.LocalMovementTransitions",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowLocalMovementTransitionsTest::RunTest(const FString&)
{
	using namespace WowMovementFlags;
	const auto Check = [&](const TCHAR* Context, uint32 PreviousFlags, uint32 CurrentFlags, uint16 ModeOpcode,
		const TArray<FWowLocalMovementEvent>& Expected, bool bFacingChanged = false, bool bPitchChanged = false)
	{
		const auto Events = WowLocalMovement::BuildEvents(PreviousFlags, CurrentFlags, ModeOpcode, bFacingChanged, bPitchChanged);
		if (!TestEqual(FString::Printf(TEXT("%s packet count"), Context), Events.Num(), Expected.Num())) return;

		for (int32 Index = 0; Index < Events.Num(); ++Index)
		{
			const auto& Event = Events[Index];
			TestEqual(FString::Printf(TEXT("%s opcode %d"), Context, Index), Event.Opcode, Expected[Index].Opcode);

			FWowMovementInfo Info;
			Info.MoveFlags = Event.MoveFlags;
			const auto Payload = UWowConnectionManager::BuildMovementPacket(1, Info, 1000);
			FPacketReader Reader(Payload);
			Reader.ReadPackedGuid();
			TestEqual(FString::Printf(TEXT("%s movement flags %d"), Context, Index), Reader.ReadU32(), Expected[Index].MoveFlags);
		}
	};

	const uint16 Heartbeat = WowOpcode::MSG_MOVE_HEARTBEAT;
	Check(TEXT("Start backpedaling"), 0, BACKWARD, Heartbeat, {{0xB6, BACKWARD}});
	Check(TEXT("Keep backpedaling"), BACKWARD, BACKWARD, Heartbeat, {{0xEE, BACKWARD}});
	Check(TEXT("Stop backpedaling"), BACKWARD, 0, Heartbeat, {{0xB7, 0}});
	Check(TEXT("Keep facing while stationary"), 0, 0, Heartbeat, {{0xEE, 0}});
	Check(TEXT("Reverse into forward movement"), BACKWARD, FORWARD, Heartbeat, {{0xB5, FORWARD}});
	Check(TEXT("Start two directions in one frame"), 0, BACKWARD | STRAFE_LEFT, Heartbeat,
		{{0xB6, BACKWARD}, {0xB8, BACKWARD | STRAFE_LEFT}});
	Check(TEXT("Release backward while holding strafe"), BACKWARD | STRAFE_LEFT, STRAFE_LEFT, Heartbeat,
		{{0xB7, STRAFE_LEFT}});
	Check(TEXT("Switch strafe direction"), STRAFE_LEFT, STRAFE_RIGHT, Heartbeat, {{0xB9, STRAFE_RIGHT}});
	Check(TEXT("Stop strafing"), STRAFE_RIGHT, 0, Heartbeat, {{0xBA, 0}});
	Check(TEXT("Jump and start backpedaling"), 0, FALLING | BACKWARD, WowOpcode::MSG_MOVE_JUMP,
		{{0xBB, FALLING}, {0xB6, FALLING | BACKWARD}});
	Check(TEXT("Land and release both directions"), FALLING | BACKWARD | STRAFE_RIGHT, 0, WowOpcode::MSG_MOVE_FALL_LAND,
		{{0xC9, BACKWARD | STRAFE_RIGHT}, {0xB7, STRAFE_RIGHT}, {0xBA, 0}});
	Check(TEXT("Enter the water and start backpedaling"), FORWARD, SWIMMING | BACKWARD, WowOpcode::MSG_MOVE_START_SWIM,
		{{0xCA, SWIMMING | FORWARD}, {0xB6, SWIMMING | BACKWARD}});
	Check(TEXT("Stop backward movement while still swimming"), SWIMMING | BACKWARD, SWIMMING, Heartbeat,
		{{0xB7, SWIMMING}});
	Check(TEXT("First flight reports takeoff before ascending"), CAN_FLY, CAN_FLY | FLYING | ASCENDING, WowOpcode::CMSG_MOVE_SET_FLY,
		{{0x0346, CAN_FLY | FLYING}, {0x0359, CAN_FLY | FLYING | ASCENDING}});
	Check(TEXT("Level flight sends the shared vertical stop"), FLYING | ASCENDING, FLYING, Heartbeat, {{0x035A, FLYING}});
	Check(TEXT("Descend in flight"), FLYING, FLYING | DESCENDING, Heartbeat, {{0x03A7, FLYING | DESCENDING}});
	Check(TEXT("Reverse directly from descent to ascent while swimming"), SWIMMING | DESCENDING, SWIMMING | ASCENDING, Heartbeat,
		{{0x0359, SWIMMING | ASCENDING}});
	Check(TEXT("Leaving swim clears ascent in the mode packet"), SWIMMING | ASCENDING, FALLING, WowOpcode::MSG_MOVE_STOP_SWIM,
		{{0x00CB, FALLING}});
	Check(TEXT("Walk and run key transitions carry the new walk bit"), 0, WALK_MODE, Heartbeat, {{0x00C3, WALK_MODE}});
	Check(TEXT("Run resumes without the walk bit"), FORWARD | WALK_MODE, FORWARD, Heartbeat, {{0x00C2, FORWARD}});
	Check(TEXT("Stationary flight pitch has its own opcode"), FLYING, FLYING, Heartbeat, {{0x00DB, FLYING}}, false, true);
	Check(TEXT("Simultaneous forward, facing, and pitch keep all three transitions"), FLYING, FLYING | FORWARD, Heartbeat,
		{{0x00B5, FLYING | FORWARD}, {0x00DA, FLYING | FORWARD}, {0x00DB, FLYING | FORWARD}}, true, true);
	TestTrue(TEXT("Mouse-look facing has the original 0.1-radian change threshold"),
		!WowLocalMovement::NeedsFacingUpdate(0.0f, .09f) && WowLocalMovement::NeedsFacingUpdate(0.0f, -.11f));

	FWowPacketHandler Handler;
	constexpr uint64 ObserverGuid = 2;
	auto& Observed = Handler.EntityManager.PromoteToTyped(ObserverGuid, WowTypeMask::OBJECT | WowTypeMask::UNIT | WowTypeMask::PLAYER);
	const FWowLocalMovementEvent Relays[] = {
		{0x0359, FLYING | ASCENDING}, {0x035A, FLYING}, {0x03A7, FLYING | DESCENDING},
		{0x00DA, FLYING | FORWARD}, {0x00DB, FLYING | FORWARD}, {0x00C3, WALK_MODE}, {0x00C2, 0},
	};
	for (const auto& Relay : Relays)
	{
		FWowMovementInfo Info;
		Info.MoveFlags = Relay.MoveFlags;
		Info.Orientation = -.2f;
		Info.Pitch = .3f;
		Observed.Movement.Orientation = 1.0f;
		Handler.HandlePacket(Relay.Opcode, UWowConnectionManager::BuildMovementPacket(ObserverGuid, Info, 1000));
		TestTrue(TEXT("The actual observer handler applies the full relay's flags, facing and conditional pitch"),
			Observed.Movement.MoveFlags == Relay.MoveFlags && Observed.Movement.Orientation == Info.Orientation &&
			Observed.Movement.Pitch == ((Relay.MoveFlags & FLYING) ? Info.Pitch : 0.0f));
	}
	return true;
}
#endif
