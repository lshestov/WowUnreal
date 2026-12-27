#include "WowZoneLighting.h"

namespace WowZoneLighting
{
struct FPoint { float X, Y; };

struct FRegion
{
    uint32 LightId;
    const FPoint* Points;
    int32 Count;
    FPoint Min, Max;

    template<int32 N>
    constexpr FRegion(uint32 Id, const FPoint (&Path)[N])
        : LightId(Id), Points(Path), Count(N), Min(Path[0]), Max(Path[0])
    {
        for (const FPoint& P : Path)
        {
            if (P.X < Min.X) Min.X = P.X;
            if (P.Y < Min.Y) Min.Y = P.Y;
            if (P.X > Max.X) Max.X = P.X;
            if (P.Y > Max.Y) Max.Y = P.Y;
        }
    }

    float Weight(FVector2D P) const
    {
        constexpr double Margin = 50.;
        if (P.X < Min.X - Margin || P.X > Max.X + Margin ||
            P.Y < Min.Y - Margin || P.Y > Max.Y + Margin) return 0.f;

        // A 100-yard crossfade centred on the nearest polygon edge. Height
        // does not change the zone. Include the segment closing the contour.
        bool bInside = false;
        double DistanceSq = Margin * Margin;
        FVector2D A(Points[Count-1].X, Points[Count-1].Y);
        for (int32 I = 0; I < Count; ++I)
        {
            const FVector2D B(Points[I].X, Points[I].Y);
            const FVector2D Edge = B - A;
            if ((A.Y > P.Y) != (B.Y > P.Y) && P.X < A.X + Edge.X * (P.Y - A.Y) / Edge.Y)
                bInside = !bInside;
            const double LengthSq = Edge.SizeSquared();
            if (LengthSq > 0.)
            {
                const double T = FMath::Clamp(FVector2D::DotProduct(P - A, Edge) / LengthSq, 0., 1.);
                DistanceSq = FMath::Min(DistanceSq, (P - A - Edge * T).SizeSquared());
            }
            A = B;
        }
        return float(.5 + (bInside ? .01 : -.01) * FMath::Sqrt(DistanceSq));
    }
};

#include "WowNorthrendRegions.inl"
}

void FWowZoneLighting::Resolve(int32 MapId, TConstArrayView<const FLightDbcEntry*> Lights,
    FVector Camera, FVector Reference)
{
    Layers.Reset();
    struct FLocal
    {
        const FLightDbcEntry* Light;
        double DistanceSq;
    };
    TArray<FLocal, TInlineAllocator<8>> Locals;
    for (const FLightDbcEntry* Light : Lights)
    {
        if (Light->IsGlobal())
        {
            Layers.Add({Light, 1.f});
            continue;
        }
        if (Light->FalloffEnd < 3.f) continue;
        const double DistanceSq = FVector::DistSquared(Reference, FVector(Light->X, Light->Y, Light->Z));
        if (DistanceSq < FMath::Square(Light->FalloffEnd)) Locals.Add({Light, DistanceSq});
    }

    if (MapId == 571)
    {
        int32 Count = 0;
        for (const auto& Region : WowZoneLighting::Regions)
        {
            const float Weight = Region.Weight(FVector2D(Camera));
            if (Weight <= 0.f) continue;
            const auto* Match = Lights.FindByPredicate([&](const auto* L) { return L->ID == Region.LightId; });
            if (!Match) continue;
            Layers.Add({*Match, Weight});
            if (++Count == 5) break;
        }
    }

    // DayNight::DoAreaLights applies the nearest sphere last, on top of
    // the local zone. Normalizing all overlapping spheres loses that priority.
    // DayNight::LightQE prioritizes the wider inner radius for centres
    // within 1/3 yard. The proximity test is pairwise, so it cannot be
    // used as a strict weak ordering for Sort.
    const auto Before = [](const FLocal& A, const FLocal& B)
    {
        const FVector Delta(A.Light->X - B.Light->X, A.Light->Y - B.Light->Y, A.Light->Z - B.Light->Z);
        if (Delta.SizeSquared() <= 1.0 / 9.0)
            return A.Light->FalloffStart > B.Light->FalloffStart;
        return A.DistanceSq > B.DistanceSq;
    };
    for (int32 I = 1; I < Locals.Num(); ++I)
        for (int32 J = I; J > 0 && Before(Locals[J], Locals[J - 1]); --J)
            Locals.Swap(J, J - 1);
    for (const FLocal& Local : Locals)
    {
        const auto* Light = Local.Light;
        const float Distance = float(FMath::Sqrt(Local.DistanceSq));
        const float Weight = Distance <= Light->FalloffStart ? 1.f :
            (Light->FalloffEnd - Distance) / (Light->FalloffEnd - Light->FalloffStart);
        Layers.Add({Light, Weight});
    }
}
