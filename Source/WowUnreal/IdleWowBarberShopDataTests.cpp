#include "WowBarberShop.h"
#include "Formats/Dbc/DbcStore.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Mpq/MpqManager.h"

#if WITH_DEV_AUTOMATION_TESTS
namespace
{
bool LoadBarberData(FAutomationTestBase& Test)
{
    FString Path;
    FMpqManager Mpq;
    if (!FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Path) || !Mpq.Initialize(Path))
    {
        Test.AddError(TEXT("Pass -wowdata=<12340 Data directory> to use the original barber tables"));
        return false;
    }

    FDbcStore& Data = FDbcStore::Get();
    if (!Data.IsLoaded()) Data.LoadAll(Mpq);
    if (!Data.IsDeferredLoaded()) Data.LoadDeferred(Mpq);
    return Test.TestTrue(TEXT("Original DBC tables loaded"), Data.IsLoaded() && Data.IsDeferredLoaded());
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowBarberPriceTest, "WowUnreal.BarberShop.Data.Prices",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowBarberPriceTest::RunTest(const FString&)
{
    if (!LoadBarberData(*this)) return false;

    FWowBarberSelection Selection;
    if (!TestTrue(TEXT("Human warrior starts from original DBC style"), Selection.Initialize(1, 0, 1, 80, {})))
        return false;

    TestEqual(TEXT("Original hair name"), Selection.Name(1), FString(TEXT("Bald")));
    TestEqual(TEXT("Original hair DBC ID"), Selection.StyleId(1), 63u);
    TestEqual(TEXT("Original facial DBC ID"), Selection.StyleId(3), 85u);
    TestTrue(TEXT("The original hair has no description"), Selection.Description(1).IsEmpty());
    TestFalse(TEXT("Human has no fourth selector"), Selection.CanAlterSkin());
    TestEqual(TEXT("The disabled skin slot has wire value zero"), Selection.StyleId(4), 0u);
    TestFalse(TEXT("Disabled skin and invalid slots do nothing"), Selection.Next(4, false) || Selection.Next(-1, false));
    TestTrue(TEXT("Unchanged selections compare equal"), Selection.IsCurrent(1) && Selection.IsCurrent(2) &&
        Selection.IsCurrent(3) && Selection.IsCurrent(4));
    TestEqual(TEXT("No-op price"), Selection.TotalCost(), 0u);

    TestTrue(TEXT("The first forward haircut changes the selection"), Selection.Next(1, false));
    TestEqual(TEXT("First haircut raw appearance index"), Selection.Current.Hair, uint8(1));
    TestEqual(TEXT("First haircut DBC ID"), Selection.StyleId(1), 64u);
    TestEqual(TEXT("First haircut name"), Selection.Name(1), FString(TEXT("Peasant")));
    TestFalse(TEXT("Changed haircut compares different"), Selection.IsCurrent(1));
    TestEqual(TEXT("Level 80 haircut"), Selection.TotalCost(), 111173u);
    TestTrue(TEXT("Change dye with haircut"), Selection.Next(2, false));
    TestEqual(TEXT("Haircut and dye charge one full price"), Selection.TotalCost(), 111173u);

    Selection.Reset();
    TestTrue(TEXT("Reset restores exact original appearance"), Selection.Current == Selection.Original);
    TestTrue(TEXT("Dye-only choice changes appearance"), Selection.Next(2, false));
    TestEqual(TEXT("Dye wire value is a raw color index"), Selection.StyleId(2), 1u);
    TestTrue(TEXT("Dye has no DBC name or description"), Selection.Name(2).IsEmpty() && Selection.Description(2).IsEmpty());
    TestEqual(TEXT("12340 dye selector price"), Selection.Cost(2), 55586u);
    TestTrue(TEXT("Textured facial choice changes appearance"), Selection.Next(3, false));
    TestEqual(TEXT("Facial DBC ID after cycling"), Selection.StyleId(3), 86u);
    TestEqual(TEXT("Facial choice name"), Selection.Name(3), FString(TEXT("Colonel")));
    TestEqual(TEXT("Facial choice preserves compatible dye"), Selection.Current.Color, uint8(1));
    TestEqual(TEXT("12340 facial selector price"), Selection.Cost(3), 83379u);
    TestEqual(TEXT("Separate terms shown by 12340 round down to 138965"), Selection.Cost(2) + Selection.Cost(3), 138965u);
    TestEqual(TEXT("AzerothCore rounds after summing the terms"), Selection.TotalCost(), 138966u);

    Selection.Initialize(1, 0, 1, 1, {});
    TestTrue(TEXT("Level one can change hair"), Selection.Next(1, false));
    TestEqual(TEXT("Level one changes are free"), Selection.TotalCost(), 0u);
    Selection.Initialize(1, 0, 1, 101, {});
    TestTrue(TEXT("Level above the server price table can change hair"), Selection.Next(1, false));
    TestEqual(TEXT("AzerothCore caps the level to the 100th row"), Selection.TotalCost(), 223468u);
    TestFalse(TEXT("Level zero is invalid"), Selection.Initialize(1, 0, 1, 0, {}));
    TestFalse(TEXT("A failed reinitialization disables old selections"), Selection.Next(1, false));
    TestEqual(TEXT("Failed reinitialization clears the wire style"), Selection.StyleId(1), 0u);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowBarberTaurenTest, "WowUnreal.BarberShop.Data.Tauren",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowBarberTaurenTest::RunTest(const FString&)
{
    if (!LoadBarberData(*this)) return false;

    FWowBarberSelection Selection;
    if (!TestTrue(TEXT("Male Tauren starts with a priced skin"), Selection.Initialize(6, 0, 1, 80, {})))
        return false;

    TestTrue(TEXT("Tauren has the fourth selector"), Selection.CanAlterSkin());
    TestEqual(TEXT("Male Tauren horn label"), Selection.HairLabel(), FString(TEXT("HORNS")));
    TestEqual(TEXT("Male Tauren facial label"), Selection.FacialLabel(), FString(TEXT("NORMAL")));
    TestEqual(TEXT("Original Tauren skin wire ID"), Selection.StyleId(4), 1120u);
    TestTrue(TEXT("Change Tauren skin"), Selection.Next(4, false));
    TestEqual(TEXT("Next raw skin index"), Selection.Current.Skin, uint8(1));
    TestEqual(TEXT("Next Tauren skin wire ID"), Selection.StyleId(4), 1121u);
    TestTrue(TEXT("The skin DBC strings are empty"), Selection.Name(4).IsEmpty() && Selection.Description(4).IsEmpty());
    TestEqual(TEXT("12340 skin selector price"), Selection.Cost(4), 55586u);
    TestEqual(TEXT("AzerothCore uses the skin surcharge of 0.75"), Selection.TotalCost(), 83379u);
    Selection.Reset();
    TestTrue(TEXT("Horn dye wraps backwards from zero"), Selection.Next(2, true));
    TestEqual(TEXT("Last legal Longhorn dye"), Selection.Current.Color, uint8(2));
    TestTrue(TEXT("Tauren facial geoset wraps backwards from zero"), Selection.Next(3, true));
    TestEqual(TEXT("Male Tauren last facial geoset"), Selection.Current.Facial, uint8(6));

    FWowBarberAppearance Appearance;
    Appearance.Skin = 10;
    if (!TestTrue(TEXT("Female Tauren starts with her last priced skin"), Selection.Initialize(6, 1, 1, 80, Appearance)))
        return false;

    TestEqual(TEXT("Female Tauren horn label"), Selection.HairLabel(), FString(TEXT("HORNS")));
    TestEqual(TEXT("Female Tauren facial label"), Selection.FacialLabel(), FString(TEXT("HAIR")));
    TestEqual(TEXT("Female Tauren uses distinct skin DBC IDs"), Selection.StyleId(4), 1149u);
    TestTrue(TEXT("Female skin wraps forward"), Selection.Next(4, false));
    TestEqual(TEXT("Female Tauren first skin wire ID"), Selection.StyleId(4), 1139u);
    TestTrue(TEXT("Female Tauren cycles facial geosets"), Selection.Next(3, true));
    TestEqual(TEXT("Female Tauren last facial geoset"), Selection.StyleId(3), 845u);

    Appearance.Skin = 19;
    TestTrue(TEXT("Tauren death knight with a class-only skin can enter"), Selection.Initialize(6, 0, 6, 80, Appearance));
    TestFalse(TEXT("The original class-only skin has no barber style"), Selection.CanAlterSkin());
    TestFalse(TEXT("The missing skin style disables cycling"), Selection.Next(4, false));
    TestEqual(TEXT("No skin substitution is sent"), Selection.StyleId(4), 0u);
    TestEqual(TEXT("Unpriced original skin remains intact"), Selection.Current.Skin, uint8(19));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowBarberOptionsTest, "WowUnreal.BarberShop.Data.OriginalOptions",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowBarberOptionsTest::RunTest(const FString&)
{
    if (!LoadBarberData(*this)) return false;

    FWowBarberSelection Selection;
    FWowBarberAppearance Human;
    Human.Color = 9;
    TestTrue(TEXT("Human warrior with last common hair dye"), Selection.Initialize(1, 0, 1, 80, Human));
    TestTrue(TEXT("Cycle warrior dye"), Selection.Next(2, false));
    TestEqual(TEXT("Warrior dye wraps before death knight colors"), Selection.Current.Color, uint8(0));
    Selection.Reset();
    TestTrue(TEXT("The barber includes additional hairstyles"), Selection.Next(1, true));
    TestEqual(TEXT("Backward hair wrap to the barber-only entry"), Selection.StyleId(1), 1016u);
    TestEqual(TEXT("Slicked hair label"), Selection.Name(1), FString(TEXT("Slicked")));
    TestEqual(TEXT("The style change preserves a valid color"), Selection.Current.Color, uint8(9));

    TestTrue(TEXT("Human death knight with common dye"), Selection.Initialize(1, 0, 6, 80, Human));
    TestTrue(TEXT("Cycle death knight dye"), Selection.Next(2, false));
    TestEqual(TEXT("First death knight dye after common palette"), Selection.Current.Color, uint8(10));
    TestTrue(TEXT("Death knight dye is charged alone"), Selection.TotalCost() == 55586u);

    // Recorded from the original barber context with the race's level-80 playable classes.
    struct FRaceOptions
    {
        uint8 Race;
        uint8 ClassId;
        int32 HairCount[2];
        int32 FacialCount[2];
    };
    const FRaceOptions Options[] = {
        {1, 1, {17, 24}, {9, 7}}, {2, 1, {12, 13}, {11, 7}}, {3, 1, {16, 19}, {11, 6}},
        {4, 1, {12, 12}, {6, 10}}, {5, 1, {15, 15}, {17, 8}}, {6, 1, {13, 12}, {7, 5}},
        {7, 1, {12, 12}, {8, 7}}, {8, 1, {10, 10}, {11, 6}}, {10, 2, {16, 19}, {10, 11}},
        {11, 1, {14, 16}, {8, 7}},
    };
    for (const FRaceOptions& Entry : Options)
    {
        for (uint8 Sex = 0; Sex < 2; ++Sex)
        {
            const FString Character = FString::Printf(TEXT("race %u gender %u"), uint32(Entry.Race), uint32(Sex));
            if (!TestTrue(*Character, Selection.Initialize(Entry.Race, Sex, Entry.ClassId, 80, {}))) continue;

            for (int32 Slot : {1, 3})
            {
                Selection.Reset();
                const int32 Count = (Slot == 1 ? Entry.HairCount : Entry.FacialCount)[Sex];
                TSet<uint32> Styles;
                for (int32 Index = 0; Index < Count; ++Index)
                {
                    Styles.Add(Selection.StyleId(Slot));
                    TestTrue(*FString::Printf(TEXT("Cycle slot %d for %s"), Slot, *Character), Selection.Next(Slot, false));
                }
                TestFalse(*FString::Printf(TEXT("Every style in slot %d has a wire ID for %s"), Slot, *Character), Styles.Contains(0));
                TestEqual(*FString::Printf(TEXT("Slot %d choice count for %s"), Slot, *Character), Styles.Num(), Count);
                TestTrue(*FString::Printf(TEXT("Slot %d wraps to the initial style for %s"), Slot, *Character), Selection.IsCurrent(Slot));
            }
        }
    }
    return true;
}
#endif
