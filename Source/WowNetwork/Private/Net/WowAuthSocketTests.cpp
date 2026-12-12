#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Async/Async.h"
#include "HAL/Event.h"
#include "Net/WowAuthSocket.h"
#include "Sockets.h"
#include "SocketSubsystem.h"

struct FWowAuthCallbackObservation
{
    TSharedPtr<FWowAuthSocket> Socket = MakeShared<FWowAuthSocket>();
    double Deadline = FPlatformTime::Seconds() + 5.0;
    int32 Current = 0;
    int32 Cancelled = 0;
    int32 Destroyed = 0;
};

DEFINE_LATENT_AUTOMATION_COMMAND_TWO_PARAMETER(FCheckWowAuthCallbacks, FAutomationTestBase*, Test,
    TSharedRef<FWowAuthCallbackObservation>, Observation);

bool FCheckWowAuthCallbacks::Update()
{
    if (Observation->Current == 0 && FPlatformTime::Seconds() < Observation->Deadline) return false;
    Test->TestEqual(TEXT("Deliver the callback from the current attempt"), Observation->Current, 1);
    Test->TestEqual(TEXT("Discard the callback from the cancelled attempt on the same socket"), Observation->Cancelled, 0);
    Test->TestEqual(TEXT("Discard the callback from the destroyed socket"), Observation->Destroyed, 0);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowAuthSocketCallbackCancellationTest, "WowUnreal.Network.AuthSocketCallbackCancellation",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FWowAuthSocketCallbackCancellationTest::RunTest(const FString&)
{
    const auto Observation = MakeShared<FWowAuthCallbackObservation>();
    auto& Socket = *Observation->Socket;
    Socket.BeginCallbackAttempt();
    Socket.DispatchToGameThread([Observation](FWowAuthSocket&) { ++Observation->Cancelled; });
    Socket.Disconnect();
    {
        const auto Discarded = MakeShared<FWowAuthSocket>();
        Discarded->BeginCallbackAttempt();
        Discarded->DispatchToGameThread([Observation](FWowAuthSocket&) { ++Observation->Destroyed; });
    }
    Socket.BeginCallbackAttempt();
    Socket.DispatchToGameThread([Observation](FWowAuthSocket&) { ++Observation->Current; });
    ADD_LATENT_AUTOMATION_COMMAND(FCheckWowAuthCallbacks(this, Observation));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowAuthSocketReadCancellationTest, "WowUnreal.Network.AuthSocketReadCancellation",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FWowAuthSocketReadCancellationTest::RunTest(const FString&)
{
    ISocketSubsystem* Sockets = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM);
    if (!TestNotNull(TEXT("Platform socket subsystem"), Sockets)) return false;

    const auto Listener = Sockets->CreateUniqueSocket(NAME_Stream, TEXT("Wow auth loopback listener"), FNetworkProtocolTypes::IPv4);
    const auto Address = Sockets->CreateInternetAddr(FNetworkProtocolTypes::IPv4);
    Address->SetIp(0x7f000001u);
    Address->SetPort(0);
    if (!TestTrue(TEXT("Listen on the local interface"), Listener && Listener->Bind(*Address) && Listener->Listen(1))) return false;

    const auto Auth = MakeShared<FWowAuthSocket>();
    if (!TestTrue(TEXT("Open a loopback connection"), Auth->Connect(TEXT("127.0.0.1"), Listener->GetPortNo(), TEXT("test"), TEXT("test")))) return false;
    const FUniqueSocket Peer(Listener->Accept(TEXT("Wow auth loopback peer")), FSocketDeleter(Sockets));
    if (!TestTrue(TEXT("Accept the connection"), Peer.IsValid())) return false;
    if (!TestTrue(TEXT("The client sent its challenge"), Peer->Wait(ESocketWaitConditions::WaitForRead, FTimespan::FromSeconds(1)))) return false;

    // Let the worker enter its receive loop. Bound the test even if disconnect regresses.
    FPlatformProcess::Sleep(0.03f);
    FEventRef Disconnected;
    auto Watchdog = Async(EAsyncExecution::Thread, [&Disconnected, &Peer]()
    {
        if (Disconnected->Wait(2000)) return true;
        Peer->Shutdown(ESocketShutdownMode::ReadWrite);
        Peer->Close();
        return false;
    });
    Auth->Disconnect();
    Disconnected->Trigger();
    return TestTrue(TEXT("Cancel the pending read while the peer remains open"), Watchdog.Get());
}
#endif
