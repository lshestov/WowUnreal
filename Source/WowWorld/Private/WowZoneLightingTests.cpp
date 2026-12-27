#include "WowZoneLighting.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowZoneLightingTest, "WowUnreal.Lighting.ZoneBoundaries",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowZoneLightingTest::RunTest(const FString&)
{
    FLightDbcEntry Global{}, Tundra{}, Far{}, Near{};
    Global.ParamIDs[0] = 1;
    Tundra.ID = 914;
    Tundra.ParamIDs[0] = 2;
    Tundra.Z = 487.f;
    FWowZoneLighting Lighting;
    const FVector Player(2131.54, 5288.52, 25);
    TArray<const FLightDbcEntry*> Map{&Global, &Tundra};
    const auto At = [&](FVector Eye, int32 MapId = 571)
    {
        Lighting.Resolve(MapId, Map, Eye, Player);
        return Lighting.Sample<float>(0, [](uint32 Param) { return float(Param - 1); }).Get(-1.f);
    };
    // Perpendicular transect of the southern coastline. Move only the camera.
    TestEqual(TEXT("Outside the blend margin"), At({389.37653,4629.40468,0}), 0.f);
    TestTrue(TEXT("25 yards outside"), FMath::IsNearlyEqual(At({413.69434,4638.60491,0}), .25f, .001f));
    TestTrue(TEXT("Edge at flight height"), FMath::IsNearlyEqual(At({437.07685,4647.45129,900}), .5f, .001f));
    TestTrue(TEXT("25 yards inside"), FMath::IsNearlyEqual(At({460.45935,4656.29767,0}), .75f, .001f));
    TestEqual(TEXT("Within the plateau"), At({484.77716,4665.49790,0}), 1.f);
    TestEqual(TEXT("No lighting leak to another map"), At(Player, 0), 0.f);

    Far.X = Near.X = float(Player.X);
    Far.Y = Near.Y = float(Player.Y);
    Far.Z = 5.f;
    Near.Z = 15.f;
    Far.FalloffEnd = 40.f;
    Near.FalloffEnd = 20.f;
    Far.ParamIDs[0] = 4;
    Near.ParamIDs[0] = 8;
    Map.Add(&Near);
    Map.Add(&Far);
    TestTrue(TEXT("Nearest sphere blends last over the region and distant sphere"),
        FMath::IsNearlyEqual(At(Player), 4.5f, .001f));

    // The pair of concentric Outland lights 451/755 must also work in
    // reverse table order. Move the wider centre slightly towards the eye.
    Near.FalloffStart = 12.f;
    Far.FalloffStart = 16.f;
    Far.Z = Near.Z;
    TestEqual(TEXT("Narrower concentric volume wins"), At(Player), 7.f);
    Far.Z += .3f;
    TestEqual(TEXT("Sub-third-yard centre jitter preserves priority"), At(Player), 7.f);
    Far.Z += .1f;
    TestEqual(TEXT("Separate centres go by distance"), At(Player), 3.f);
    return true;
}
#endif
