#include "WowTransportRoute.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Mpq/MpqManager.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowTransportRoutesTest, "WowUnreal.World.TransportRoutes",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowTransportRoutesTest::RunTest(const FString&)
{
    FString Data;
    FMpqManager Mpq;
    if (!FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Data) || !Mpq.Initialize(Data))
    {
        AddError(TEXT("The original client archives are required via -wowdata"));
        return false;
    }
    FWowTransportRoute Lift;
    if (!TestTrue(TEXT("Mesa Elevator has an animation"), Lift.Load(Mpq,4170,0,0,0,false))) return false;
    TestEqual(TEXT("Mesa cycle"), Lift.Period, 30033u);
    const FVector Top(-1286.24,189.72,130.08);
    FVector Point;
    double Facing = 0;
    for (const uint32 Time : {0u,5000u,15000u,45033u})
    {
        TestTrue(TEXT("Lift position available"), Lift.Sample(Time,1,Top,-1.07338,0,Point,Facing));
        const double ExpectedZ = Time % 30033 == 15000 ? Top.Z - 61.244316 : Top.Z;
        TestTrue(TEXT("Original animation relative to the actual spawn"), FMath::IsNearlyEqual(Point.Z,ExpectedZ,.001));
    }
    FWowTransportRoute Ship;
    if (!TestTrue(TEXT("Feathermoon Ferry has a path"), Ship.Load(Mpq,177233,777,30,1,true))) return false;
    const FVector Mainland(-4352.361816,2441.196533,0), Island(-4200.27,3281.40,0);
    int32 MainlandSeconds = 0, IslandSeconds = 0, TravelSeconds = 0;
    FVector LastPoint;
    for (uint32 Time = 0; Time < Ship.Period; Time += 1000)
    {
        if (!TestTrue(TEXT("Ferry remains on Kalimdor"), Ship.Sample(Time,1,Top,0,0,Point,Facing))) return false;
        if (Point.Equals(Mainland,.02)) ++MainlandSeconds;
        if (Point.Equals(Island,.02)) ++IslandSeconds;
        if (Time && FVector::Dist(Point,LastPoint) > 1.) ++TravelSeconds;
        LastPoint = Point;
    }
    TestTrue(TEXT("Both 30-second ferry stops"), MainlandSeconds >= 30 && IslandSeconds >= 30);
    TestTrue(TEXT("Travel between the docks"), TravelSeconds > 60);
    TestFalse(TEXT("Kalimdor ferry hidden on Eastern Kingdoms"), Ship.Sample(0,0,Top,0,0,Point,Facing));
    return true;
}
#endif
