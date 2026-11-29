#include "WowTransportRoute.h"
#include "Algo/BinarySearch.h"
#include "Formats/DbcParser.h"
#include "Mpq/MpqManager.h"

namespace
{
bool ReadTable(FMpqManager& Mpq, const TCHAR* File, uint32 Columns, FDbcParser& Table)
{
    TArray<uint8> Bytes;
    return Mpq.ReadFile(FString(TEXT("DBFilesClient\\")) + File, Bytes) && Table.Parse(Bytes) && Table.GetFieldCount() >= Columns;
}

double Heading(const FVector& Tangent) { return FMath::Atan2(Tangent.Y, Tangent.X) + UE_DOUBLE_PI; }
}

bool FWowTransportRoute::Load(FMpqManager& Mpq, uint32 Entry, uint32 Path, uint32 MoveSpeed, uint32 Acceleration, bool IsShip)
{
    Ship = IsShip;
    FDbcParser Table;
    if (!Ship)
    {
        if (!ReadTable(Mpq, TEXT("TransportAnimation.dbc"), 6, Table)) return false;
        for (uint32 I = 0; I < Table.GetRecordCount(); ++I)
        {
            if (Table.GetUInt(I, 1) != Entry) continue;
            auto& Key = Keys.AddDefaulted_GetRef();
            Key.Arrive = Table.GetUInt(I, 2);
            Key.Position = FVector(Table.GetFloat(I, 3), Table.GetFloat(I, 4), Table.GetFloat(I, 5));
        }
        Keys.Sort([](const FKey& A, const FKey& B) { return A.Arrive < B.Arrive; });
        if (Keys.Num() < 2) return false;
        Period = Keys.Last().Arrive;
        if (ReadTable(Mpq, TEXT("TransportRotation.dbc"), 7, Table))
        {
            for (uint32 I = 0; I < Table.GetRecordCount(); ++I)
                if (Table.GetUInt(I, 1) == Entry)
                    Rotations.Add({Table.GetUInt(I, 2), (Table.GetFloat(I, 5) < 0 ? -2. : 2.) * FMath::Acos(Table.GetFloat(I, 6))});
            Rotations.Sort([](const FRotation& A, const FRotation& B) { return A.Time < B.Time; });
        }
        return Period != 0;
    }

    Speed = MoveSpeed;
    Accel = Acceleration;
    if (!Path || !MoveSpeed || !Acceleration || !ReadTable(Mpq, TEXT("TaxiPathNode.dbc"), 9, Table)) return false;
    TArray<uint32> Rows;
    for (uint32 I = 0; I < Table.GetRecordCount(); ++I) if (Table.GetUInt(I, 1) == Path) Rows.Add(I);
    Rows.Sort([&Table](uint32 A, uint32 B) { return Table.GetUInt(A, 2) < Table.GetUInt(B, 2); });
    auto Point = [&](int32 I)
    {
        const uint32 Row = Rows[I];
        return FVector(Table.GetFloat(Row, 4), Table.GetFloat(Row, 5), Table.GetFloat(Row, 6));
    };
    // Zone portals have two control points. Neither is a visitable waypoint.
    for (int32 I = 0; I < Rows.Num(); ++I)
    {
        const uint32 Row = Rows[I], Flags = Table.GetUInt(Row, 7), Map = Table.GetUInt(Row, 3);
        if (I + 1 < Rows.Num() && ((Flags & 1) || Map != Table.GetUInt(Rows[I + 1], 3)))
        {
            if (!Keys.IsEmpty()) Keys.Last().Teleport = true;
            ++I;
            continue;
        }
        auto& K = Keys.AddDefaulted_GetRef();
        K.Position = Point(I);
        K.Map = Map;
        K.Stop = Flags == 2;
        K.Delay = Table.GetUInt(Row, 8);
        K.Facing = Heading(Point(FMath::Min(I + 1, Rows.Num() - 1)) - Point(FMath::Max(I - 1, 0)));
    }
    if (Keys.Num() < 4) return false;
    Keys.Pop();
    Keys.RemoveAt(0);
    Keys.Last().Teleport = true;
    const int32 N = Keys.Num();
    int32 FirstStop = INDEX_NONE, LastStop = 0;
    for (int32 I = 0; I < N; ++I)
    {
        FKey& A = Keys[I];
        if (A.Stop) { if (FirstStop == INDEX_NONE) FirstStop = I; LastStop = I; }
        if (A.Teleport) continue;
        const FKey& B = Keys[I + 1];
        const FVector Previous = I && !Keys[I - 1].Teleport ? Keys[I - 1].Position : A.Position - FVector(1,0,0);
        const FVector Following = !B.Teleport ? Keys[I + 2].Position : B.Position;
        A.StartTangent = (B.Position - Previous) * .5;
        A.EndTangent = (Following - A.Position) * .5;
        FVector Prior = A.Position;
        // AzerothCore's route lengths use three equal Catmull-Rom parameter intervals.
        for (int32 Step = 1; Step <= 3; ++Step)
        {
            const FVector P = FMath::CubicInterp(A.Position, A.StartTangent, B.Position, A.EndTangent, Step / 3.);
            A.Length += FVector::Distance(P, Prior);
            Prior = P;
        }
    }
    if (FirstStop == INDEX_NONE) FirstStop = 0;
    float Distance = 0;
    for (int32 Step = 0; Step < N; ++Step)
    {
        const int32 I = (LastStop + Step) % N;
        Distance = Keys[I].Stop || !Step ? 0 : Distance + Keys[(I + N - 1) % N].Length;
        Keys[I].SinceStop = Distance;
    }
    Distance = 0;
    for (int32 Step = N - 1; Step >= 0; --Step)
    {
        const int32 I = (FirstStop + Step) % N;
        Keys[I].UntilStop = (Distance += Keys[I].Length);
        if (Keys[I].Stop || I == FirstStop) Distance = 0;
    }
    const float AccelDist = .5f * Speed * Speed / Accel;
    for (FKey& K : Keys)
    {
        const float Total = K.SinceStop + K.UntilStop;
        const float FullTime = Total < 2 * AccelDist ? 2 * FMath::Sqrt(Total / Accel) : Total / Speed + Speed / Accel;
        if (K.SinceStop < FMath::Min(AccelDist, Total * .5f))
            K.TimeTo = FullTime - FMath::Sqrt(2 * K.SinceStop / Accel);
        else if (K.UntilStop <= AccelDist) K.TimeTo = FMath::Sqrt(2 * K.UntilStop / Accel);
        else K.TimeTo = K.UntilStop / Speed + .5f * Speed / Accel;
    }
    float SegmentTime = 0, Clock = 0;
    for (int32 Step = 0; Step < N; ++Step)
    {
        auto& K = Keys[(LastStop + Step) % N];
        if (K.Stop || !Step) SegmentTime = K.TimeTo;
        K.TimeFrom = SegmentTime - K.TimeTo;
    }
    for (int32 I = 0; I < N; ++I)
    {
        auto& K = Keys[I];
        if (I) { Clock += Keys[I-1].TimeTo; if (!K.Stop) Clock -= K.TimeTo; }
        K.Arrive = static_cast<uint32>(FMath::Max(0.f, Clock) * 1000);
        if (K.Stop) Clock += K.Delay;
        K.Depart = static_cast<uint32>(FMath::Max(0.f, Clock) * 1000);
    }
    Period = Keys.Last().Depart;
    return Period > 0;
}

bool FWowTransportRoute::Sample(uint32 Phase, uint32 Map, const FVector& Origin, double Facing, double PathRotation,
    FVector& Position, double& Orientation) const
{
    if (!Period) return false;
    const uint32 Time = Phase % Period;
    const int32 I = FMath::Max(0, Algo::UpperBoundBy(Keys, Time, &FKey::Arrive) - 1);
    const auto& A = Keys[I];
    const auto& B = Keys[(I + 1) % Keys.Num()];
    if (!Ship)
    {
        const double Alpha = B.Arrive > A.Arrive ? double(Time - A.Arrive) / (B.Arrive - A.Arrive) : 0.;
        Position = Origin + FMath::Lerp(A.Position, B.Position, Alpha).RotateAngleAxis(FMath::RadiansToDegrees(PathRotation), FVector::UpVector);
        Orientation = Facing;
        const int32 R = Algo::UpperBoundBy(Rotations, Time, &FRotation::Time) - 1;
        if (R >= 0)
        {
            const auto& Start = Rotations[R];
            const auto& End = Rotations[(R + 1) % Rotations.Num()];
            const uint32 EndTime = R + 1 < Rotations.Num() ? End.Time : Period;
            Orientation += EndTime > Start.Time ? FMath::Lerp(Start.Angle, End.Angle, double(Time - Start.Time) / (EndTime - Start.Time)) : Start.Angle;
        }
        return true;
    }
    if (Map != A.Map) return false;
    Position = A.Position;
    Orientation = A.Facing;
    if (Time < A.Depart || A.Teleport || A.Length <= SMALL_NUMBER) return true;
    const float Elapsed = (Time - A.Depart) * .001f;
    const float Since = A.TimeFrom + Elapsed, Until = A.TimeTo - Elapsed;
    const float T = FMath::Max(0.f, FMath::Min(Since, Until));
    const float Distance = T < Speed / Accel ? .5f * Accel * T * T : Speed * (T - .5f * Speed / Accel);
    const double Alpha = FMath::Clamp((Since < Until ? Distance - A.SinceStop : A.UntilStop - Distance) / A.Length, 0.f, 1.f);
    Position = FMath::CubicInterp(A.Position, A.StartTangent, B.Position, A.EndTangent, Alpha);
    Orientation = Heading(FMath::CubicInterpDerivative(A.Position, A.StartTangent, B.Position, A.EndTangent, Alpha));
    return true;
}
