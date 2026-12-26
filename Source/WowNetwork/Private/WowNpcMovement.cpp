#include "WowEntity.h"

namespace
{
struct FCreateSplineSegment
{
    FVector Before;
    FVector Start;
    FVector End;
    FVector After;

    FVector Sample(double T) const
    {
        const FVector Quadratic = 2.0 * Before - 5.0 * Start + 4.0 * End - After;
        const FVector Cubic = -Before + 3.0 * Start - 3.0 * End + After;
        return Start + 0.5 * T * ((End - Before) + T * (Quadratic + T * Cubic));
    }

    FVector Tangent(double T) const
    {
        return 0.5 * ((End - Before) + T * (2.0 * (2.0 * Before - 5.0 * Start + 4.0 * End - After)
            + 3.0 * T * (-Before + 3.0 * Start - 3.0 * End + After)));
    }
};

FCreateSplineSegment GetCreateSplineSegment(const FWowMovementInfo& Move, const FWowCreateSpline& Shape, int32 Index)
{
    return {
        Index == 0 ? Shape.LeadingControl : Index == 1 ? Move.SplineStartPosition : Move.SplineWaypoints[Index - 2].Position,
        Index == 0 ? Move.SplineStartPosition : Move.SplineWaypoints[Index - 1].Position,
        Move.SplineWaypoints[Index].Position,
        Move.SplineWaypoints.IsValidIndex(Index + 1) ? Move.SplineWaypoints[Index + 1].Position : Shape.TrailingControl,
    };
}

double CreateSplineTotalLength(const FWowCreateSpline& Shape)
{
    double Length = 0;
    for (const double Segment : Shape.SegmentLengths) Length += Segment;
    return Length;
}

FVector RotateSplineOffset(const FVector& Offset, double Yaw)
{
    const double Cos = FMath::Cos(Yaw);
    const double Sin = FMath::Sin(Yaw);
    return FVector(Offset.X * Cos - Offset.Y * Sin, Offset.X * Sin + Offset.Y * Cos, Offset.Z);
}

double SplineFallDistance(double Seconds)
{
    constexpr double Gravity = 19.291105;
    constexpr double TerminalSpeed = 60.148003;
    const double AccelerationTime = FMath::Min(Seconds, TerminalSpeed / Gravity);
    return 0.5 * Gravity * AccelerationTime * AccelerationTime + TerminalSpeed * (Seconds - AccelerationTime);
}

void AdvanceCreateSpline(FWowMovementInfo& Move, float DeltaSeconds, const FVector* FacingTargetPosition,
    const FWowMovementInfo* Transport)
{
    using namespace WowSplineFlags;
    if (Move.SplineFlags & Frozen) return;
    auto& Shape = Move.CreateSpline.GetValue();
    Move.SplineElapsed += FMath::Max(0.f, DeltaSeconds) * 1000;
    double Duration = Move.SplineDuration * double(Shape.DurationModifier);
    const bool bCyclic = (Move.SplineFlags & Cyclic) != 0;
    const bool bFinished = !bCyclic && Move.SplineElapsed >= Duration;
    if (bCyclic && Move.SplineElapsed >= Duration)
    {
        Move.SplineElapsed -= Duration;
        Shape.DurationModifier = Shape.NextDurationModifier;
        Shape.NextDurationModifier = 1.f;
        Duration = Move.SplineDuration * double(Shape.DurationModifier);
        if (Move.SplineElapsed >= Duration)
        {
            Move.SplineElapsed = FMath::Fmod(double(Move.SplineElapsed) - Duration, double(Move.SplineDuration));
            Duration = Move.SplineDuration;
            Shape.DurationModifier = 1.f;
        }
    }
    const double Progress = FMath::Clamp(double(Move.SplineElapsed) / Duration, 0.0, 1.0);
    double Distance = CreateSplineTotalLength(Shape) * Progress;
    int32 SegmentIndex = 0;
    while (SegmentIndex + 1 < Shape.SegmentLengths.Num() && Distance > Shape.SegmentLengths[SegmentIndex])
    {
        Distance -= Shape.SegmentLengths[SegmentIndex++];
    }
    const auto Segment = GetCreateSplineSegment(Move, Shape, SegmentIndex);
    const double SegmentLength = Shape.SegmentLengths[SegmentIndex];
    const double T = SegmentLength > UE_SMALL_NUMBER ? FMath::Clamp(Distance / SegmentLength, 0.0, 1.0) : Progress;
    FVector Position = Shape.bCatmullRom ? Segment.Sample(T) : FMath::Lerp(Segment.Start, Segment.End, T);
    FVector Direction = Segment.End - Segment.Start;
    if (Shape.bCatmullRom)
    {
        const FVector Tangent = Segment.Tangent(T);
        if (FVector::DotProduct(Tangent.GetSafeNormal(), Direction.GetSafeNormal()) >= 0.5) Direction = Tangent;
    }

    double TransportYaw = 0;
    FVector TransportOrigin = FVector::ZeroVector;
    double Orientation = Move.Orientation;
    if (Shape.bTransportRelative)
    {
        TransportYaw = Transport ? Transport->Orientation : Move.Orientation - Move.TransportOrientation;
        TransportOrigin = Transport ? Transport->Position : Move.Position - RotateSplineOffset(Move.TransportOffset, TransportYaw);
        Orientation = Move.TransportOrientation;
    }
    if (!(Move.SplineFlags & (FixedOrientation | Falling)) && Direction.SizeSquared2D() > UE_SMALL_NUMBER)
    {
        Orientation = FMath::Atan2(Direction.Y, Direction.X);
        if (Move.SplineFlags & Backward) Orientation += PI;
    }
    if (Move.MoveFlags & (WowMovementFlags::SWIMMING | WowMovementFlags::FLYING))
    {
        Move.Pitch = FMath::Asin(Direction.GetSafeNormal().Z);
    }
    if (bFinished)
    {
        Position = Shape.Endpoint;
        if (Move.SplineMoveType == 4) Orientation = Move.SplineFacingAngle;
        else if (Move.SplineMoveType == 2 || (Move.SplineMoveType == 3 && FacingTargetPosition))
        {
            const FVector Target = Move.SplineMoveType == 2 ? Move.SplineFacingPoint
                : RotateSplineOffset(*FacingTargetPosition - TransportOrigin, -TransportYaw);
            const FVector Facing = Target - Position;
            if (Facing.SizeSquared2D() > UE_SMALL_NUMBER) Orientation = FMath::Atan2(Facing.Y, Facing.X);
        }
        Move.bHasActiveSpline = false;
        Move.MoveFlags &= ~(0xF | 0x08000000);
    }
    else if (!(Move.SplineFlags & Animation))
    {
        if ((Move.SplineFlags & Parabolic) && Move.SplineElapsed > Shape.EffectStart)
        {
            const double Time = (Move.SplineElapsed - Shape.EffectStart) * .001;
            const double EffectDuration = (double(Move.SplineDuration) - Shape.EffectStart) * .001;
            Position.Z += .5 * Shape.VerticalAcceleration * Time * (EffectDuration - Time);
        }
        else if (Move.SplineFlags & Falling)
        {
            Position.Z = FMath::Max(Move.SplineStartPosition.Z - SplineFallDistance(Move.SplineElapsed * .001), Shape.Endpoint.Z);
        }
    }
    if (Shape.bTransportRelative)
    {
        Move.TransportOffset = Position;
        Move.TransportOrientation = static_cast<float>(Orientation);
        Position = TransportOrigin + RotateSplineOffset(Position, TransportYaw);
        Orientation += TransportYaw;
    }
    Move.Position = Position;
    Orientation = FMath::Fmod(Orientation, double(2 * PI));
    Move.Orientation = static_cast<float>(Orientation < 0 ? Orientation + 2 * PI : Orientation);
    if (bFinished)
    {
        Move.SplineWaypoints.Reset();
        Move.CreateSpline.Reset();
    }
}
}

void FWowMovementInfo::CacheCreateSplineLengths()
{
    auto& Shape = CreateSpline.GetValue();
    Shape.SegmentLengths.Reset(SplineWaypoints.Num());
    for (int32 Index = 0; Index < SplineWaypoints.Num(); ++Index)
    {
        const auto Segment = GetCreateSplineSegment(*this, Shape, Index);
        double Length = 0;
        if (Shape.bCatmullRom)
        {
            FVector Previous = Segment.Start;
            for (int32 Step = 1; Step <= 20; ++Step)
            {
                const FVector SamplePosition = Segment.Sample(Step / 20.0);
                Length += FVector::Distance(Previous, SamplePosition);
                Previous = SamplePosition;
            }
        }
        else Length = FVector::Distance(Segment.Start, Segment.End);
        Shape.SegmentLengths.Add(Length);
    }
}

double FWowMovementInfo::GetSplineFlightFallDistance(double Now) const
{
    return SplineFallDistance(FMath::Max(0.0, Now - SplineFlightFallStartedAt));
}

float FWowMovementInfo::GetSplineSpeed() const
{
    if (!bHasActiveSpline || SplineDuration == 0) return 0;
    if (CreateSpline.IsSet())
    {
        const auto& Shape = CreateSpline.GetValue();
        return CreateSplineTotalLength(Shape) * 1000.0 / (SplineDuration * double(Shape.DurationModifier));
    }
    double Length = 0;
    FVector Previous = SplineStartPosition;
    for (const auto& Point : SplineWaypoints) { Length += FVector::Distance(Previous, Point.Position); Previous = Point.Position; }
    return Length * 1000.0 / SplineDuration;
}

void FWowMovementInfo::AdvanceSpline(float DeltaSeconds, const FVector* FacingTargetPosition, const FWowMovementInfo* Transport)
{
    if (!bHasActiveSpline || SplineWaypoints.IsEmpty() || SplineDuration == 0) return;
    bPositionFromCreate = false;
    if (CreateSpline.IsSet())
    {
        AdvanceCreateSpline(*this, DeltaSeconds, FacingTargetPosition, Transport);
        return;
    }
    const double BaseYaw = Transport ? Transport->Orientation : Orientation - TransportOrientation;
    const FVector BaseOrigin = Transport ? Transport->Position : Position - RotateSplineOffset(TransportOffset, BaseYaw);
    if (TransportGuid) Orientation = TransportOrientation;
    const double Length = GetSplineSpeed() * SplineDuration * 0.001;
    SplineElapsed += FMath::Max(0.0f, DeltaSeconds) * 1000;
    const bool bCyclic = (SplineFlags & 0x00080000) != 0;
    const bool bFinished = !bCyclic && SplineElapsed >= SplineDuration;
    if (bCyclic) SplineElapsed = FMath::Fmod(SplineElapsed, float(SplineDuration));
    double Remaining = Length * FMath::Clamp(double(SplineElapsed) / SplineDuration, 0.0, 1.0);
    FVector Previous = SplineStartPosition;
    FVector Direction = FVector::ZeroVector;
    for (int32 Index = 0; Index < SplineWaypoints.Num(); ++Index)
    {
        const FVector Next = SplineWaypoints[Index].Position;
        const double Segment = FVector::Distance(Previous, Next);
        if (Remaining <= Segment || Index == SplineWaypoints.Num() - 1)
        {
            Position = FMath::Lerp(Previous, Next, Segment > UE_SMALL_NUMBER ? FMath::Clamp(Remaining / Segment, 0.0, 1.0) : 1.0);
            Direction = Next - Previous;
            break;
        }
        Remaining -= Segment;
        Previous = Next;
    }
    if (!(SplineFlags & 0x00004000) && !Direction.IsNearlyZero()) Orientation = FMath::Atan2(Direction.Y, Direction.X);
    if (bFinished)
    {
        Position = SplineWaypoints.Last().Position;
        if (SplineMoveType == 4) Orientation = SplineFacingAngle;
        if (SplineMoveType == 2 || (SplineMoveType == 3 && FacingTargetPosition))
        {
            const FVector Facing = (SplineMoveType == 2 ? SplineFacingPoint : *FacingTargetPosition) - Position;
            if (!Facing.IsNearlyZero()) Orientation = FMath::Atan2(Facing.Y, Facing.X);
        }
        bHasActiveSpline = false;
        MoveFlags &= ~(0xF | 0x08000000); // finished spline no longer moves the unit
        SplineWaypoints.Reset();
    }
    if (TransportGuid)
    {
        TransportOffset = Position;
        TransportOrientation = Orientation;
        Position = BaseOrigin + RotateSplineOffset(TransportOffset, BaseYaw);
        Orientation = BaseYaw + TransportOrientation;
    }
}
