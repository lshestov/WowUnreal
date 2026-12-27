#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "WowAudioOutputRoute.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowAudioOutputRecoveryTest, "WowUnreal.Audio.OutputRoute.HotUnplugAndDefault",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowAudioOutputRecoveryTest::RunTest(const FString&)
{
    const FString Headphones = TEXT("headphones");
    const FString Speakers = TEXT("speakers");
    const FString Monitor = TEXT("monitor");

    const auto DefaultChanged = FWowAudioOutputRoute::Resolve({}, Monitor);
    TestTrue(TEXT("A default profile follows the new Windows endpoint using the system alias"),
        DefaultChanged.EndpointId == Monitor && DefaultChanged.SwapId.IsEmpty()
        && DefaultChanged.ShouldRequest(Speakers, {}, 1.0, 0.0));

    const auto ExplicitStillAvailable = FWowAudioOutputRoute::Resolve(Headphones, Monitor);
    TestTrue(TEXT("A default change has no effect on a healthy explicitly selected output"),
        ExplicitStillAvailable.EndpointId == Headphones && ExplicitStillAvailable.SwapId == Headphones
        && !ExplicitStillAvailable.ShouldRequest(Headphones, {}, 1.0, 0.0));

    const auto ExplicitUnplugged = FWowAudioOutputRoute::Resolve({}, Speakers);
    TestTrue(TEXT("The unavailable explicit output falls back to the current default immediately"),
        ExplicitUnplugged.EndpointId == Speakers && ExplicitUnplugged.SwapId.IsEmpty()
        && ExplicitUnplugged.ShouldRequest({}, Headphones, 2.0, 6.0));
    TestFalse(TEXT("An open fallback is stable while the explicit output is unplugged"),
        ExplicitUnplugged.ShouldRequest(Speakers, {}, 2.1, 0.0));

    const auto ExplicitReplugged = FWowAudioOutputRoute::Resolve(Headphones, Monitor);
    TestTrue(TEXT("A reappearing explicit output supersedes an unfinished fallback request"),
        ExplicitReplugged.ShouldRequest(Speakers, Speakers, 3.0, 7.0));
    TestFalse(TEXT("An accepted request is not repeatedly sent while waiting for the mixer"),
        ExplicitReplugged.ShouldRequest(Speakers, Headphones, 7.9, 8.0));
    TestTrue(TEXT("An accepted request that never opened the output is retried"),
        ExplicitReplugged.ShouldRequest(Speakers, Headphones, 8.0, 8.0));
    TestFalse(TEXT("A completed request is never resent when the retry time elapses"),
        ExplicitReplugged.ShouldRequest(Headphones, Headphones, 9.0, 8.0));

    const auto AllUnplugged = FWowAudioOutputRoute::Resolve({}, {});
    TestFalse(TEXT("Without an active endpoint there is no attempt to reopen a stale device"),
        AllUnplugged.ShouldRequest({}, Headphones, 10.0, 8.0));
    TestTrue(TEXT("A new system default is used after a period with no active outputs"),
        DefaultChanged.ShouldRequest({}, {}, 11.0, 0.0));
    return true;
}
#endif
