#include "Misc/AutomationTest.h"
#include "WowItemMotionTrailComponent.h"
#include "Coord/WowCoordinate.h"
#include "Formats/Dbc/SpellVisualKitDbc.h"
#include "Formats/M2Types.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowItemMotionTrail, "WowUnreal.Equipment.ItemMotionTrail",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FIdleWowItemMotionTrail::RunTest(const FString& Parameters)
{
    FSpellVisualKitDbcEntry Kit;
    Kit.CharProc[0] = 9;
    TestFalse(TEXT("An unrelated procedural visual creates no trail"), FWowItemTrailStyle::FromKit(Kit).IsSet());
    Kit.CharProc[2] = 8;
    Kit.CharParams[0][2] = 0xf82929;
    Kit.CharParams[2][2] = 600;
    Kit.CharParams[3][2] = 100;
    const auto Style = FWowItemTrailStyle::FromKit(Kit);
    if (!TestTrue(TEXT("A type 8 visual can appear outside the first slot"), Style.IsSet())) return false;
    TestEqual(TEXT("Authored milliseconds become seconds"), Style->Seconds, .6f);
    TestEqual(TEXT("Authored RGB and opacity survive decoding"), Style->Color.ToFColor(true), FColor(248, 41, 41, 100));
    Kit.CharParams[2][2] = 0;
    TestFalse(TEXT("A zero duration cannot emit geometry"), FWowItemTrailStyle::FromKit(Kit).IsSet());

    FVector Top, Bottom;
    FM2Data Model;
    TestFalse(TEXT("A model without endpoint events creates no geometry"), UWowItemMotionTrailComponent::FindEndpoints(Model, Top, Bottom));
    auto& BottomEvent = Model.Events.AddDefaulted_GetRef();
    BottomEvent.Token = TEXT("$WTB");
    BottomEvent.Position = FVector(.2, 0, 0);
    TestFalse(TEXT("A bottom point alone is insufficient"), UWowItemMotionTrailComponent::FindEndpoints(Model, Top, Bottom));
    auto& TopEvent = Model.Events.AddDefaulted_GetRef();
    TopEvent.Token = TEXT("$WTT");
    TopEvent.Position = FVector(.9, 0, 0);
    if (TestTrue(TEXT("Both events resolve independently of event order"), UWowItemMotionTrailComponent::FindEndpoints(Model, Top, Bottom)))
    {
        TestTrue(TEXT("Top endpoint matches the authored model position"), Top.Equals(FWowCoordinate::ModelToUE(FVector(.9, 0, 0))));
        TestTrue(TEXT("Bottom endpoint matches the authored model position"), Bottom.Equals(FWowCoordinate::ModelToUE(FVector(.2, 0, 0))));
    }
    Model.Events.Swap(0, 1);
    TestTrue(TEXT("Opposite event order produces the same endpoints"), UWowItemMotionTrailComponent::FindEndpoints(Model, Top, Bottom) &&
        Top.Equals(FWowCoordinate::ModelToUE(FVector(.9, 0, 0))) && Bottom.Equals(FWowCoordinate::ModelToUE(FVector(.2, 0, 0))));
    Model.Events.Pop();
    TestFalse(TEXT("A top point alone is insufficient"), UWowItemMotionTrailComponent::FindEndpoints(Model, Top, Bottom));

    const float Opacity = Style->Color.A;
    TestTrue(TEXT("Newest segment retains its authored opacity"), FMath::IsNearlyEqual(UWowItemMotionTrailComponent::SampleOpacity(0.f, Opacity), Opacity));
    TestTrue(TEXT("Older segment opacity decreases continuously"), FMath::IsNearlyEqual(UWowItemMotionTrailComponent::SampleOpacity(.15f, Opacity), Opacity / 2.f));
    TestEqual(TEXT("An expired segment is invisible"), UWowItemMotionTrailComponent::SampleOpacity(.3f, Opacity), 0.f);
    return true;
}
#endif
