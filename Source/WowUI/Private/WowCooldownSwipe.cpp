#include "WowCooldownSwipe.h"
#include "Framework/Application/SlateApplication.h"
#include "Rendering/DrawElementTypes.h"
#include "Rendering/SlateRenderer.h"
#include "Styling/CoreStyle.h"

namespace
{
TArray<FVector2f, TInlineAllocator<10>> BuildRemainingCooldown(float Progress)
{
    TArray<FVector2f, TInlineAllocator<10>> Points;
    if (Progress >= 1.0f) return Points;

    // The Wrath swipe advances evenly along eight half-edges of the button.
    static const FVector2f Edge[] = {
        {0.5f, 0.0f}, {1.0f, 0.0f}, {1.0f, 0.5f}, {1.0f, 1.0f}, {0.5f, 1.0f},
        {0.0f, 1.0f}, {0.0f, 0.5f}, {0.0f, 0.0f}, {0.5f, 0.0f}
    };
    constexpr int32 NumOctants = UE_ARRAY_COUNT(Edge) - 1;
    const float Position = FMath::Max(Progress, 0.0f) * NumOctants;
    const int32 Octant = FMath::Min(FMath::FloorToInt(Position), NumOctants - 1);
    Points.Add({0.5f, 0.5f});
    Points.Add(FMath::Lerp(Edge[Octant], Edge[Octant + 1], Position - Octant));
    for (int32 Index = Octant + 1; Index <= NumOctants; ++Index) Points.Add(Edge[Index]);
    return Points;
}
}

void SWowCooldownSwipe::Construct(const FArguments&)
{
    // The remaining area moves between layout changes and must be repainted each frame.
    ForceVolatile(true);
}

void SWowCooldownSwipe::SetInterval(double InStartTime, double InDuration)
{
    StartTime = InStartTime;
    Duration = InDuration;
}

int32 SWowCooldownSwipe::OnPaint(const FPaintArgs&, const FGeometry& Geometry, const FSlateRect&,
    FSlateWindowElementList& Elements, int32 Layer, const FWidgetStyle& Style, bool bParentEnabled) const
{
    if (Duration <= 0.0) return Layer;
    const FVector2f Size(Geometry.GetLocalSize());
    if (Size.X <= 0.0f || Size.Y <= 0.0f) return Layer;

    const auto Points = BuildRemainingCooldown(static_cast<float>((FPlatformTime::Seconds() - StartTime) / Duration));
    if (Points.IsEmpty()) return Layer;

    const FColor Color = FLinearColor(0.0f, 0.0f, 0.0f, 0.6f * Style.GetColorAndOpacityTint().A).ToFColor(true);
    TArray<FSlateVertex> Vertices;
    TArray<SlateIndex> Indices;
    Vertices.Reserve(Points.Num());
    Indices.Reserve((Points.Num() - 2) * 3);
    for (const FVector2f& Point : Points)
        Vertices.Add(FSlateVertex::Make<ESlateVertexRounding::Disabled>(Geometry.GetAccumulatedRenderTransform(),
            Point * Size, FVector2f(0.5f, 0.5f), Color));
    for (int32 Index = 2; Index < Vertices.Num(); ++Index)
    {
        Indices.Add(0);
        Indices.Add(static_cast<SlateIndex>(Index - 1));
        Indices.Add(static_cast<SlateIndex>(Index));
    }

    const auto* WhiteBrush = FCoreStyle::Get().GetBrush(TEXT("WhiteBrush"));
    const auto Resource = FSlateApplication::Get().GetRenderer()->GetResourceHandle(*WhiteBrush);
    FSlateDrawElement::MakeCustomVerts(Elements, Layer, Resource, Vertices, Indices, nullptr, 0, 0,
        bParentEnabled ? ESlateDrawEffect::None : ESlateDrawEffect::DisabledEffect);
    return Layer;
}

#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowCooldownSweepGeometryTest, "WowUnreal.Hud.CooldownSweepGeometry",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FWowCooldownSweepGeometryTest::RunTest(const FString&)
{
    for (const float Progress : {0.0f, 0.0625f, 0.125f, 0.25f, 0.5f, 0.875f, 0.95f, 1.0f})
    {
        const auto Points = BuildRemainingCooldown(Progress);
        float Area = 0.0f;
        for (int32 Index = 2; Index < Points.Num(); ++Index)
        {
            const FVector2f A = Points[Index - 1] - Points[0];
            const FVector2f B = Points[Index] - Points[0];
            Area += (A.X * B.Y - A.Y * B.X) * 0.5f;
        }
        TestTrue(FString::Printf(TEXT("Remaining area at %.2f elapsed"), Progress), FMath::IsNearlyEqual(Area, 1.0f - Progress, 0.00001f));
    }
    const auto Quarter = BuildRemainingCooldown(0.25f);
    TestTrue(TEXT("The top-right quadrant clears first in the clockwise swipe"),
        Quarter.Num() > 1 && Quarter[1] == FVector2f(1.0f, 0.5f));
    TestTrue(TEXT("The sweep ends with no triangles"), BuildRemainingCooldown(1.0f).IsEmpty());
    return true;
}
#endif
