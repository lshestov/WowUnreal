#include "Misc/AutomationTest.h"
#include "WowWmoLighting.h"
#include "WowWmoGroundLink.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowWmoUnitFloorBytes, "WowUnreal.Lighting.WmoUnitFloorBytes",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowWmoUnitFloorBytes::RunTest(const FString&)
{
    FWmoRootData Root;
    Root.Flags = 1;
    FWmoGroupData Group;
    Group.Vertices = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}};
    Group.TransitionBatchCount = 1;
    Group.Batches.SetNum(1);
    Group.Batches[0].VertexEnd = 2;
    Group.VertexColors = {FColor(15, 21, 38, 3), FColor(5, 8, 14, 130), FColor(26, 33, 66, 250)};
    // Hyjal face 167 bytes. Root flag 1 preserves the authored transition alpha.
    const auto Hyjal = FWowWmoLighting::PrepareVertices(Root, Group);
    const FIntVector Face(0, 1, 2);
    const FVector3f A(0, 0, 0), B(1, 0, 0), C(0, 1, 0);
    const auto Sample = [&](const FWowWmoVertexLighting& Colors, const FVector3f& Point)
    {
        return Colors.SampleUnitFloor(Face, Point, A, B, C);
    };
    const auto Interior = Sample(Hyjal, FVector3f(8.75f / 256, 74.25f / 256, 0));
    TestTrue(TEXT("Weights 174, 8 and 74 make the independently decoded Hyjal floor RGB 16, 22, 44"),
        Interior.IsSet() && Interior.GetValue() == FColor(16, 22, 44, 78));
    const auto Vertical = Hyjal.SampleUnitFloor(Face, FVector3f(0, 8.75f / 256, 74.25f / 256),
        FVector3f(0, 0, 0), FVector3f(0, 1, 0), FVector3f(0, 0, 1));
    TestTrue(TEXT("A different dominant normal selects the corresponding projection axes"),
        Vertical.IsSet() && Vertical.GetValue() == FColor(16, 22, 44, 78));
    TestTrue(TEXT("Ordinary room lighting preserves per-vertex doubling and normalized portal alpha"),
        Hyjal.RoomColor(0).Equals(FLinearColor(14.f / 255, 20.f / 255, 38.f / 255, 3.f / 255), UE_SMALL_NUMBER));
    TestTrue(TEXT("Surface geometry still receives half-light and its original alpha"),
        Hyjal.SurfaceColor(0).Equals(FLinearColor(7.f / 255, 10.f / 255, 19.f / 255, 3.f / 255), UE_SMALL_NUMBER));

    Root.Flags = 8;
    Group.TransitionBatchCount = 0;
    Group.VertexColors = {FColor(0, 0, 0, 0), FColor(0, 0, 0, 0), FColor(128, 64, 4, 255)};
    const auto Edge = FWowWmoLighting::PrepareVertices(Root, Group);
    const auto JustOutside = Sample(Edge, FVector3f(-17.f / 256, 85.f / 256, 0));
    TestTrue(TEXT("The stock negative-weight redistribution gives 176, 0, 80 after integer truncation"),
        JustOutside.IsSet() && JustOutside.GetValue() == FColor(80, 40, 2, 79));
    TestFalse(TEXT("A degenerate triangle uses the established room fallback"),
        Edge.SampleUnitFloor(Face, A, A, B, B).IsSet());

    Root.Flags = 2 | 8;
    Root.AmbientColor = FColor(40, 9, 20);
    Group.Batches.Reset();
    Group.Flags = 8;
    Group.VertexColors[0] = FColor(150, 125, 1, 7);
    TestTrue(TEXT("Fixture takes the unified exterior rendering branch"),
        FWowWmoLighting::UsesUnifiedExteriorLighting(Root, Group));
    const auto Unified = FWowWmoLighting::PrepareVertices(Root, Group);
    const auto Saturated = Sample(Unified, A);
    TestTrue(TEXT("Unit RGB adds MOHD ambient after the factor of two and saturates at 255"),
        Saturated.IsSet() && Saturated.GetValue() == FColor(255, 255, 22, 7));
    const FLinearColor Exterior = Unified.RoomColor(0);
    // Test the decoded byte values. A reciprocal multiply and a float literal
    // can round to adjacent floats even though they encode the same byte.
    TestEqual(TEXT("Exterior red saturates"), Exterior.R, 1.f);
    TestEqual(TEXT("Exterior green excludes MOHD ambient"), Exterior.G * 255.f, 250.f, 0.0001f);
    TestEqual(TEXT("Exterior blue excludes MOHD ambient"), Exterior.B * 255.f, 2.f, 0.0001f);
    TestEqual(TEXT("Unified exterior receives full outdoor light"), Exterior.A, 1.f);

    Group.Flags = 0;
    const auto Baked = FWowWmoLighting::PrepareVertices(Root, Group);
    TestTrue(TEXT("Ordinary interior still adds ambient per vertex and reports the old outdoor weight"),
        Baked.RoomColor(0).Equals(FLinearColor(1.f, 1.f, 22.f / 255, 0.f), UE_SMALL_NUMBER));

    Root.Flags = 0;
    Group.VertexColors.Reset();
    const auto Uniform = FWowWmoLighting::PrepareVertices(Root, Group);
    TestTrue(TEXT("An uncolored interior keeps the ordinary MOHD fallback without byte sampling"),
        Uniform.Num() == 3 && !Sample(Uniform, A).IsSet()
        && Uniform.RoomColor(1).Equals(FLinearColor(40.f / 255, 9.f / 255, 20.f / 255, 0.f), UE_SMALL_NUMBER));
    Group.VertexColors.Add(FColor::White);
    TestEqual(TEXT("An incomplete MOCV keeps the invalid array fallback"),
        FWowWmoLighting::PrepareVertices(Root, Group).Num(), 0);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowWmoGroundLinkTest, "WowUnreal.Lighting.WmoGroundLink",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowWmoGroundLinkTest::RunTest(const FString&)
{
    FWmoRootData Root;
    Root.Flags = 8; // This fixture directly supplies the prepared MOCV.
    FWmoGroupData Group;
    Group.Vertices = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {1, 0, 1}, {0, 1, 1}};
    Group.VertexColors = {FColor(7, 10, 19, 255), FColor(4, 5, 11, 255), FColor(5, 7, 14, 255),
        FColor::White, FColor::White, FColor::White};
    Group.Indices.SetNumZeroed(168 * 3);
    Group.TriangleMaterials.SetNum(168);
    const auto Face = [&](int32 Id, uint8 Flags, uint16 FirstVertex)
    {
        for (int32 Index = 0; Index < 3; ++Index) Group.Indices[Id * 3 + Index] = uint16(FirstVertex + Index);
        Group.TriangleMaterials[Id].Flags = Flags;
    };
    Face(32, 0x24, 0);
    Face(167, 0x08, 0);
    Face(33, 0x0C, 3); // Interior takes precedence over 0x04.
    Face(34, 0xA0, 3); // 12340 ignores 0x82.
    Face(35, 0x20, 3); // Absent from MOBR.
    Group.BspFaceRefs = {167, 33, 34, 32, 32};
    TestTrue(TEXT("Movement collision and WMO ground selection keep different rules"),
        Group.HasCollision(167) && !Group.HasCollision(32));

    const auto Ground = FWowWmoGroundLink::Build(Group);
    const auto VertexAt = [&](uint16 Index) { return FVector3f(Group.Vertices[Index]); };
    const FVector3f Start(16.5f / 256, 132.5f / 256, 2.f);
    const auto Hit = Ground.Find(Start, Start - FVector3f(0, 0, 4), VertexAt);
    if (!TestTrue(TEXT("Ground face 32 wins over coplanar interior face 167 and higher ineligible faces"),
        Hit.IsSet() && Hit->Face == 32)) return false;
    TestTrue(TEXT("The ground query reproduces the coincident Z"), Hit->Point.Z == 0.f);
    const auto Lighting = FWowWmoLighting::PrepareVertices(Root, Group);
    const auto Color = Lighting.SampleUnitFloor(Hit->Vertices, Hit->Point, VertexAt(0), VertexAt(1), VertexAt(2));
    TestTrue(TEXT("Ground face 32 yields the reference floor RGB 10, 16, 30"),
        Color.IsSet() && Color.GetValue() == FColor(10, 16, 30, 255));

    Group.BspFaceRefs = {167, 33, 34};
    TestFalse(TEXT("Interior-only hits provide no ground sample"),
        FWowWmoGroundLink::Build(Group).Find(Start, Start - FVector3f(0, 0, 4), VertexAt).IsSet());
    return true;
}
#endif
