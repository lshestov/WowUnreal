#include "WowWorldManager.h"
#include "Coord/WowCoordinate.h"
#include "WowTerrainTile.h"
#include "WowWmoArea.h"

namespace
{
// Enumerate only rows reached by the segment and columns reached within each row.
// Include cells on both sides of an exact grid edge so a wet neighbor can supply the hit.
template <typename Visit>
void VisitGridCells(const FVector& Start, const FVector& End, FIntRect Bounds, Visit&& VisitCell)
{
    const FVector Delta = End - Start;
    const int32 FirstRow = FMath::Max(Bounds.Min.Y, FMath::CeilToInt32(FMath::Min(Start.Y, End.Y)) - 1);
    const int32 LastRow = FMath::Min(Bounds.Max.Y - 1, FMath::FloorToInt32(FMath::Max(Start.Y, End.Y)));
    for (int32 Row = FirstRow; Row <= LastRow; ++Row)
    {
        double Enter = 0.0, Exit = 1.0;
        if (Delta.Y != 0.0)
        {
            const double T0 = (Row - Start.Y) / Delta.Y, T1 = (Row + 1 - Start.Y) / Delta.Y;
            Enter = FMath::Max(0.0, FMath::Min(T0, T1));
            Exit = FMath::Min(1.0, FMath::Max(T0, T1));
        }
        const double X0 = Start.X + Enter * Delta.X, X1 = Start.X + Exit * Delta.X;
        const int32 FirstCol = FMath::Max(Bounds.Min.X, FMath::CeilToInt32(FMath::Min(X0, X1)) - 1);
        const int32 LastCol = FMath::Min(Bounds.Max.X - 1, FMath::FloorToInt32(FMath::Max(X0, X1)));
        for (int32 Col = FirstCol; Col <= LastCol; ++Col) VisitCell(Col, Row);
    }
}

struct FLiquidRay
{
    FVector Start;
    FVector End;
    double& FirstHit;

    void TraceTriangle(const FVector& A, const FVector& B, const FVector& C) const
    {
        const FVector Normal = FVector::CrossProduct(B - A, C - A);
        const FVector Delta = End - Start;
        const double AlongNormal = FVector::DotProduct(Normal, Delta);
        if (FMath::IsNearlyZero(AlongNormal, UE_DOUBLE_SMALL_NUMBER)) return;

        const double T = FVector::DotProduct(Normal, A - Start) / AlongNormal;
        if (!(T >= 0.0 && T < FirstHit)) return;
        const FVector Hit = Start + Delta * T;
        const FVector AB = FVector::CrossProduct(B - A, Hit - A);
        const FVector BC = FVector::CrossProduct(C - B, Hit - B);
        const FVector CA = FVector::CrossProduct(A - C, Hit - C);
        if (FVector::DotProduct(AB, Normal) >= -UE_DOUBLE_SMALL_NUMBER &&
            FVector::DotProduct(BC, Normal) >= -UE_DOUBLE_SMALL_NUMBER &&
            FVector::DotProduct(CA, Normal) >= -UE_DOUBLE_SMALL_NUMBER)
            FirstHit = T;
    }

    void TraceCell(int32 X, int32 Y, double TopLeft, double TopRight, double BottomLeft, double BottomRight) const
    {
        const FVector TL(X, Y, TopLeft), TR(X + 1, Y, TopRight);
        const FVector BL(X, Y + 1, BottomLeft), BR(X + 1, Y + 1, BottomRight);
        // Wrath's physical liquid triangles share the TL–BR diagonal.
        TraceTriangle(TL, BR, BL);
        TraceTriangle(TL, TR, BR);
    }
};

constexpr int32 CellsPerChunk = 8;
constexpr int32 ChunksPerTile = 16;
constexpr int32 ChunksPerMap = 64 * ChunksPerTile;

FVector TerrainGridPosition(const FVector& Position)
{
    return FVector(Position.Y / FWowCoordinate::SCALE + FWowCoordinate::ADT_CENTER_X,
        -Position.X / FWowCoordinate::SCALE + FWowCoordinate::ADT_CENTER_Z,
        Position.Z / FWowCoordinate::SCALE);
}

void TraceTerrainChunk(const FMH2OChunkData& Chunk, int32 MinX, int32 MinY, const FLiquidRay& Ray)
{
    const FIntRect Bounds(MinX, MinY, MinX + CellsPerChunk, MinY + CellsPerChunk);
    VisitGridCells(Ray.Start, Ray.End, Bounds, [&](int32 X, int32 Y)
    {
        const int32 Col = X - MinX, Row = Y - MinY;
        const uint64 CellBit = uint64(1) << (Row * CellsPerChunk + Col);
        for (const FMH2OInstance& Layer : Chunk.Layers)
        {
            const int32 U = Col - Layer.XOffset, V = Row - Layer.YOffset;
            if (!(Layer.ExistsBitmap & CellBit) || U < 0 || V < 0 || U >= Layer.Width || V >= Layer.Height) continue;

            if (Layer.Heights.IsEmpty())
            {
                const double Z = Layer.MinHeight;
                Ray.TraceCell(X, Y, Z, Z, Z, Z);
                continue;
            }
            const int32 Stride = Layer.Width + 1;
            const int32 Top = V * Stride + U, Bottom = Top + Stride;
            if (Layer.Heights.IsValidIndex(Bottom + 1))
                Ray.TraceCell(X, Y, Layer.Heights[Top], Layer.Heights[Top + 1], Layer.Heights[Bottom], Layer.Heights[Bottom + 1]);
        }
    });
}

void TraceWmoLiquid(const UWowWmoAreaComponent& Area, const FVector& Start, const FVector& End, double& FirstHit)
{
    const FVector LocalStart = Area.ToLocal(Start), LocalEnd = Area.ToLocal(End);
    const FVector Direction = LocalEnd - LocalStart;
    if (Area.Bounds.IsValid && !FMath::LineBoxIntersection(Area.Bounds, LocalStart, LocalEnd, Direction)) return;

    for (const auto& Pair : Area.Liquids)
    {
        if (!Area.Groups.IsValidIndex(Pair.Key)) continue;
        const FBox& Bounds = Area.Groups[Pair.Key].Bounds;
        if (Bounds.IsValid && !FMath::LineBoxIntersection(Bounds, LocalStart, LocalEnd, Direction)) continue;

        const auto& Liquid = Pair.Value.Data;
        if (!Pair.Value.Type || !Liquid.HasLiquid()) continue;
        const auto GridPosition = [&](const FVector& Position)
        {
            return FVector((Position.X - Liquid.Position.X) / FWmoLiquidData::TileSize,
                (Position.Y - Liquid.Position.Y) / FWmoLiquidData::TileSize, Position.Z);
        };
        const FLiquidRay Ray{GridPosition(LocalStart), GridPosition(LocalEnd), FirstHit};
        VisitGridCells(Ray.Start, Ray.End, FIntRect(0, 0, Liquid.XTiles, Liquid.YTiles), [&](int32 X, int32 Y)
        {
            const int32 Cell = Y * Liquid.XTiles + X;
            if (!Liquid.TileFlags.IsValidIndex(Cell) || !FWmoLiquidData::IsWet(Liquid.TileFlags[Cell])) return;
            const int32 Top = Y * Liquid.XVerts + X, Bottom = Top + Liquid.XVerts;
            if (Liquid.Vertices.IsValidIndex(Bottom + 1))
                Ray.TraceCell(X, Y, Liquid.Vertices[Top].Height, Liquid.Vertices[Top + 1].Height,
                    Liquid.Vertices[Bottom].Height, Liquid.Vertices[Bottom + 1].Height);
        });
    }
}
}

TOptional<FVector> AWowWorldManager::TraceLiquidSurface(const FVector& Start, const FVector& End) const
{
    const FVector TerrainStart = TerrainGridPosition(Start), TerrainEnd = TerrainGridPosition(End);
    double FirstHit = 1.0;
    const FLiquidRay Ray{
        FVector(TerrainStart.X / FWowCoordinate::UNIT_SIZE, TerrainStart.Y / FWowCoordinate::UNIT_SIZE, TerrainStart.Z),
        FVector(TerrainEnd.X / FWowCoordinate::UNIT_SIZE, TerrainEnd.Y / FWowCoordinate::UNIT_SIZE, TerrainEnd.Z),
        FirstHit};
    const FVector ChunkStart = Ray.Start / CellsPerChunk, ChunkEnd = Ray.End / CellsPerChunk;
    VisitGridCells(ChunkStart, ChunkEnd, FIntRect(0, 0, ChunksPerMap, ChunksPerMap), [&](int32 X, int32 Y)
    {
        const int32 TileX = X / ChunksPerTile, TileY = Y / ChunksPerTile;
        const auto* Tile = LoadedTiles.Find(TileKey(TileX, TileY));
        if (!Tile || !IsValid(*Tile)) return;
        const int32 ChunkIndex = (Y % ChunksPerTile) * ChunksPerTile + X % ChunksPerTile;
        if (const auto* Chunk = (*Tile)->LiquidChunks.Find(ChunkIndex))
            TraceTerrainChunk(*Chunk, X * CellsPerChunk, Y * CellsPerChunk, Ray);
    });

    for (const auto& Entry : LiquidWmos)
    {
        const auto* Area = Entry.Get();
        if (Area && Area->IsRegistered() && !Area->GetOwner()->IsHidden())
            TraceWmoLiquid(*Area, Start, End, FirstHit);
    }
    return FirstHit < 1.0 ? TOptional<FVector>(FMath::Lerp(Start, End, FirstHit)) : TOptional<FVector>();
}
