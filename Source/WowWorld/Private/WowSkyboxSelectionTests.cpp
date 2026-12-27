#include "WowSkyboxSelection.h"
#include "WowZoneLighting.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowSkyboxLayerSelectionTest, "WowUnreal.Lighting.SkyboxLayerSelection",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowSkyboxLayerSelectionTest::RunTest(const FString&)
{
    TMap<uint32, FLightSkyboxDbcEntry> Rows;
    for (uint32 ID = 1; ID <= 7; ++ID)
        Rows.Add(ID, FLightSkyboxDbcEntry{ID, TEXT("fixture.m2"), 2});

    FLightDbcEntry FirstGlobal{}, Global{};
    FirstGlobal.ParamIDs[0] = 7;
    Global.ParamIDs[0] = 1;
    const auto Local = [](float Distance, uint32 Param)
    {
        FLightDbcEntry Light{};
        Light.X = Distance;
        Light.FalloffEnd = 100.f;
        Light.ParamIDs[0] = Param;
        return Light;
    };
    auto Far = Local(60.f, 2);
    auto Middle = Local(40.f, 3);
    auto Near = Local(30.f, 4);
    auto Nearest = Local(20.f, 2);
    TArray<const FLightDbcEntry*> Map{&FirstGlobal, &Global, &Near, &Nearest, &Middle, &Far};
    FWowZoneLighting Lighting;
    const auto Select = [&](uint32 Override = 0)
    {
        Lighting.Resolve(530, Map, FVector::ZeroVector, FVector::ZeroVector);
        return FWowSkyboxSelection::Select(Lighting, 0, Override, [](uint32 Param) { return Param; },
            [&](uint32 ID) { return Rows.Find(ID); });
    };
    const auto AllReady = [](const FWowSkyboxLayer&) { return true; };
    Lighting.Resolve(530, Map, FVector::ZeroVector, FVector::ZeroVector);
    for (const int32 BadBand : {-1, 8})
    {
        const auto Invalid = FWowSkyboxSelection::Select(Lighting, BadBand, 1, [](uint32 Param) { return Param; },
            [&](uint32 ID) { return Rows.Find(ID); });
        TestTrue(TEXT("Invalid bands leave the base sky alone"),
            Invalid.AreaLayers.IsEmpty() && !Invalid.Override.IsSet());
    }
    const auto NoneReady = [](const FWowSkyboxLayer&) { return false; };

    auto Selection = Select();
    if (!TestEqual(TEXT("Three distinct slots"), Selection.AreaLayers.Num(), 3)) return false;
    TestEqual(TEXT("Last global wins"), Selection.AreaLayers[0].Skybox.ID, 1u);
    TestEqual(TEXT("First local precedes closer locals"), Selection.AreaLayers[1].Skybox.ID, 2u);
    TestEqual(TEXT("A duplicate can saturate even when the slots are full"), Selection.AreaLayers[1].Weight, 1.f);
    TestEqual(TEXT("Fourth distinct layer does not evict an existing slot"), Selection.AreaLayers[2].Skybox.ID, 3u);
    TestTrue(TEXT("Independent area weight is not normalized"),
        FMath::IsNearlyEqual(Selection.AreaLayers[2].Weight, .6f));
    TestTrue(TEXT("Raw flag 2 preserves the procedural base"), Selection.BuildDrawPlan(true, AllReady).bDrawBase);
    TestFalse(TEXT("No scene sky yields no procedural base"), Selection.BuildDrawPlan(false, AllReady).bDrawBase);
    TestEqual(TEXT("No scene sky yields no M2 draws"), Selection.BuildDrawPlan(false, AllReady).Layers.Num(), 0);

    Rows[2].Flags = 0;
    Selection = Select();
    if (!TestEqual(TEXT("Opaque full replacement discards only preceding layers"), Selection.AreaLayers.Num(), 2))
        return false;
    TestEqual(TEXT("Replacement retains later layers"), Selection.AreaLayers[1].Skybox.ID, 3u);
    TestFalse(TEXT("Drawable full replacement suppresses the base"), Selection.BuildDrawPlan(true, AllReady).bDrawBase);
    TestTrue(TEXT("A pending replacement leaves the base visible"), Selection.BuildDrawPlan(true, NoneReady).bDrawBase);
    const auto OnlyPartial = [](const FWowSkyboxLayer& Layer) { return Layer.Skybox.ID != 2; };
    TestEqual(TEXT("Ready partial layer still draws while replacement loads"),
        Selection.BuildDrawPlan(true, OnlyPartial).Layers.Num(), 1);
    TestFalse(TEXT("Exactly 0.99 does not replace the base"), (FWowSkyboxLayer{Rows[2], .99f}).ReplacesBase());

    Selection = Select(6);
    const auto ActiveOverride = Selection.BuildDrawPlan(true, AllReady);
    if (!TestEqual(TEXT("Full override skips area draws"), ActiveOverride.Layers.Num(), 1)) return false;
    TestEqual(TEXT("Override is the last draw"), ActiveOverride.Layers[0].Skybox.ID, 6u);
    TestFalse(TEXT("Hard override suppresses base even with raw flag 2"), ActiveOverride.bDrawBase);
    const auto PendingOverride = Selection.BuildDrawPlan(true,
        [](const FWowSkyboxLayer& Layer) { return Layer.Skybox.ID != 6; });
    TestEqual(TEXT("Pending full override skips area draws"), PendingOverride.Layers.Num(), 0);
    TestFalse(TEXT("Ready area replacement is considered for base suppression even during override drawing"),
        PendingOverride.bDrawBase);

    Rows[2].ModelPath.Reset();
    Selection = Select();
    TestEqual(TEXT("An empty-path record still truncates preceding ordered slots"), Selection.AreaLayers.Num(), 2);
    TestTrue(TEXT("An empty path cannot hide the procedural base"), Selection.BuildDrawPlan(true, AllReady).bDrawBase);
    Rows.Remove(2);
    Selection = Select();
    TestEqual(TEXT("An absent DBC record does not truncate earlier slots"), Selection.AreaLayers.Num(), 2);
    TestEqual(TEXT("Missing record does not promote a fourth source"), Selection.AreaLayers.Last().Skybox.ID, 3u);

    Map.Reset();
    Selection = Select(6);
    TestEqual(TEXT("Map switch to no sources clears area layers"), Selection.AreaLayers.Num(), 0);
    TestFalse(TEXT("Map switch to no sources clears the hard override"), Selection.Override.IsSet());
    return true;
}
#endif
