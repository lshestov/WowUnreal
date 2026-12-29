#include "Formats/Dbc/SpellDbc.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowGroundTargetRadiusTest, "WowUnreal.Data.GroundTargetRadius",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowGroundTargetRadiusTest::RunTest(const FString&)
{
    const auto BuildDbc = [](uint32 Fields, const TArray<uint32>& Values, const TArray<uint8>& Strings)
    {
        const uint32 Header[] = {0x43424457u, uint32(Values.Num()) / Fields, Fields, Fields * 4, uint32(Strings.Num())};
        TArray<uint8> Bytes;
        Bytes.Append(reinterpret_cast<const uint8*>(Header), sizeof(Header));
        Bytes.Append(reinterpret_cast<const uint8*>(Values.GetData()), Values.Num() * sizeof(uint32));
        Bytes.Append(Strings);
        return Bytes;
    };
    const auto FloatBits = [](float Value)
    {
        uint32 Bits;
        FMemory::Memcpy(&Bits, &Value, sizeof(Bits));
        return Bits;
    };

    TArray<uint32> RadiusRows = {
        1, FloatBits(10.f), FloatBits(0.f), FloatBits(10.f),
        2, FloatBits(5.f), FloatBits(0.5f), FloatBits(8.f),
        3, FloatBits(90.f), FloatBits(0.f), FloatBits(90.f)
    };
    constexpr uint32 SpellFields = 234;
    TArray<uint32> SpellRows;
    SpellRows.SetNumZeroed(2 * SpellFields);
    SpellRows[0] = 100;
    SpellRows[92] = 1;
    SpellRows[93] = 2;
    SpellRows[94] = 3;
    SpellRows[170] = 1;
    SpellRows[SpellFields] = 200;
    SpellRows[SpellFields + 92] = 123; // No matching radius record.
    SpellRows[SpellFields + 94] = 3;

    FSpellDbc Db;
    FDbcParser Parser;
    if (!TestTrue(TEXT("Load radius and spell records"), Parser.Parse(BuildDbc(4, RadiusRows, {0})) && Db.LoadRadii(Parser) &&
        Parser.Parse(BuildDbc(SpellFields, SpellRows, {0, '$', 'a', '2', 0})) && Db.Load(Parser))) return false;

    TestEqual(TEXT("Use the larger radius of the first two effects"), Db.GroundTargetRadius(100, 1), 10.f);
    TestEqual(TEXT("Scale each relevant effect at caster level before comparing"), Db.GroundTargetRadius(100, 12), 11.f);
    TestEqual(TEXT("Return the raw radius above the record maximum and the preview cap"), Db.GroundTargetRadius(100, 40), 25.f);
    TestEqual(TEXT("An unknown radius and a third-effect-only radius give zero"), Db.GroundTargetRadius(200, 80), 0.f);
    TestEqual(TEXT("A missing spell gives zero"), Db.GroundTargetRadius(300, 80), 0.f);
    TestEqual(TEXT("Tooltip radius still uses the DBC base value"), Db.Description(100, 40), FString(TEXT("5")));

    FSpellDbcEntry Spell{};
    TestFalse(TEXT("Neutral destinations use the first range pair"), Spell.UsesFriendlyRange());
    Spell.EffectImplicitTargetA[0] = 31;
    TestTrue(TEXT("A friendly area uses the second range pair"), Spell.UsesFriendlyRange());
    Spell.EffectImplicitTargetB[1] = 16;
    TestFalse(TEXT("A harmful effect takes priority over an implicit helpful one"), Spell.UsesFriendlyRange());
    Spell.Targets = 0x100;
    TestTrue(TEXT("An explicit friendly target takes priority over implicit effects"), Spell.UsesFriendlyRange());
    return true;
}
#endif
