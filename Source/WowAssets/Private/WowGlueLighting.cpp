#include "WowGlueLighting.h"

#include "Coord/WowCoordinate.h"

FLinearColor FWowGlueLighting::Shade(const FVector& Position, const FVector& Normal) const
{
    const FVector N = Normal.GetSafeNormal();
    FLinearColor Color = Ambient + Diffuse * float(FMath::Max(0., FVector::DotProduct(N, -Direction)));
    for (const FPoint& Light : Points)
    {
        const FVector Delta = Light.Position - Position;
        const double Distance = Delta.Size();
        if (Distance <= UE_SMALL_NUMBER) continue;
        const double Cosine = FVector::DotProduct(N, Delta) / Distance;
        if (Cosine <= 0.) continue;
        // The build-12340 M2 vertex shader uses reciprocal attenuation in model units.
        // The final sum is clamped once, after adding every local light.
        const double D = Distance / FWowCoordinate::SCALE;
        Color += Light.Color * float(Cosine / (0.7 * D + 0.03 * D * D));
    }
    return Color.GetClamped();
}
