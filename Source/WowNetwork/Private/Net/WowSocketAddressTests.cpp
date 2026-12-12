#include "Misc/AutomationTest.h"
#include "WowSocketAddress.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowSocketAddressTest, "WowUnreal.Network.SocketAddressResolution",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FWowSocketAddressTest::RunTest(const FString&)
{
    ISocketSubsystem* Sockets = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM);
    if (!TestNotNull(TEXT("Platform socket subsystem"), Sockets)) return false;

    const auto AuthAddress = WowSocketAddress::Resolve(*Sockets, TEXT("127.0.0.1"), 3724);
    if (!TestTrue(TEXT("Resolve a numeric IPv4 address"), AuthAddress.IsValid())) return false;
    TestEqual(TEXT("Preserve the IPv4 address"), AuthAddress->ToString(false), FString(TEXT("127.0.0.1")));
    TestEqual(TEXT("Preserve the auth port"), AuthAddress->GetPort(), 3724);

    const auto WorldAddress = WowSocketAddress::Resolve(*Sockets, TEXT("localhost"), 8085);
    if (!TestTrue(TEXT("Resolve the local hostname"), WorldAddress.IsValid())) return false;
    const FString Host = WorldAddress->ToString(false);
    TestTrue(TEXT("The hostname resolves to a loopback address"), Host == TEXT("127.0.0.1") || Host == TEXT("::1"));
    TestEqual(TEXT("Preserve the world port"), WorldAddress->GetPort(), 8085);
    return true;
}
#endif
