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
		const TArray<FWowLocalMovementEvent>& Expected)
	{
		const auto Events = WowLocalMovement::BuildEvents(PreviousFlags, CurrentFlags, ModeOpcode);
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
	return true;
}
#endif
