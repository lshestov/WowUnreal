#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && !UE_BUILD_SHIPPING

#include "Layout/Children.h"
#include "Net/WowWorldSocket.h"
#include "SWowPartyInvite.h"
#include "UObject/StrongObjectPtr.h"
#include "WowConnectionManager.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowPartyInvitePacketTest, "WowUnreal.Network.PartyInvitePackets",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowPartyInvitePacketTest::RunTest(const FString&)
{
    const TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    Connection->State = EWowSessionState::WorldInGame;
    Connection->WorldSocket = MakeShared<FWowWorldSocket, ESPMode::ThreadSafe>();

    const auto Click = [this, &Connection](int32 ButtonIndex, const TArray<uint8>& ExpectedFrame)
    {
        const TSharedRef<SWowPartyInvite> Invite = SNew(SWowPartyInvite).ConnectionManager(Connection.Get())
            .InviterName(TEXT("Party leader"));
        TArray<TSharedRef<SButton>> Buttons;
        const auto CollectButtons = [&Buttons](const TSharedRef<SWidget>& Widget, const auto& Recurse) -> void
        {
            if (Widget->GetType() == FName(TEXT("SButton")))
            {
                Buttons.Add(StaticCastSharedRef<SButton>(Widget));
                return;
            }
            FChildren* Children = Widget->GetChildren();
            for (int32 Index = 0; Index < Children->Num(); ++Index)
            {
                Recurse(Children->GetChildAt(Index), Recurse);
            }
        };
        CollectButtons(Invite, CollectButtons);
        if (!TestEqual(TEXT("Party invite has Accept and Decline buttons"), Buttons.Num(), 2))
        {
            return;
        }

        Buttons[ButtonIndex]->SimulateClick();
        FWowWorldSocket::FQueuedPacket Queued;
        if (TestTrue(TEXT("Click queues a world packet"), Connection->WorldSocket->SendQueue.Dequeue(Queued)))
        {
            TestTrue(TEXT("World header, opcode and payload match this action"), Queued.Frame == ExpectedFrame);
        }
        TestTrue(TEXT("Click queues exactly one packet"), Connection->WorldSocket->SendQueue.IsEmpty());
        TestTrue(TEXT("Click closes the invite"), Invite->GetVisibility() == EVisibility::Collapsed);
    };

    Click(0, {0, 8, 0x72, 0, 0, 0, 0, 0, 0, 0});
    Click(1, {0, 4, 0x73, 0, 0, 0});
    Connection->WorldSocket.Reset();
    Connection->State = EWowSessionState::Disconnected;
    return true;
}

#endif
