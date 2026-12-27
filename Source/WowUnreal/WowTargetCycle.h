#pragma once

#include "CoreMinimal.h"
#include "WowEntity.h"

class FWowTargetCycle
{
public:
    struct FCandidate
    {
        uint64 Guid;
        double DistanceSquared;
        bool bFront;
    };

    static TOptional<FCandidate> Candidate(uint64 Guid, const FVector& DifferenceInYards, const FVector& Forward)
    {
        const double DistanceSquared = DifferenceInYards.SizeSquared();
        const FVector Direction = DifferenceInYards.GetSafeNormal2D();
        const bool bFront = FVector::DotProduct(Direction, Forward.GetSafeNormal2D()) > 0.8660254037844386;
        if (!FMath::IsFinite(DistanceSquared) || DistanceSquared > (bFront ? 41.0 * 41.0 : 10.0 * 10.0))
            return {};
        return FCandidate{Guid, DistanceSquared, bFront};
    }

    uint64 Select(TArray<FCandidate>& Candidates, EWowTargetSearch Search, uint64 Searcher, uint64 Current,
        double Now, bool bReverse)
    {
        if (Candidates.IsEmpty())
        {
            Order.Reset();
            return 0;
        }
        if (Order.IsEmpty() || Type != Search || Origin != Searcher || Now - LastInput >= 3.0)
            return Rebuild(Candidates, Search, Searcher, Now);

        int32 Index = Cursor;
        if (Current == Order[Index])
        {
            const int32 Next = Index + (bReverse ? -1 : 1);
            if (!bReverse && Next >= Order.Num() && Now - SortedAt >= 1.0)
                return Rebuild(Candidates, Search, Searcher, Now);
            Index = (Next + Order.Num()) % Order.Num();
        }

        for (int32 Checked = 0; Checked < Order.Num(); ++Checked)
        {
            if (Candidates.ContainsByPredicate([Guid = Order[Index]](const FCandidate& Candidate)
                { return Candidate.Guid == Guid; }))
            {
                Cursor = Index;
                LastInput = Now;
                return Order[Cursor];
            }
            if (!bReverse && Index + 1 == Order.Num() && Now - SortedAt >= 1.0)
                return Rebuild(Candidates, Search, Searcher, Now);
            Index = (Index + (bReverse ? -1 : 1) + Order.Num()) % Order.Num();
        }
        return Rebuild(Candidates, Search, Searcher, Now);
    }

private:
    uint64 Rebuild(TArray<FCandidate>& Candidates, EWowTargetSearch Search, uint64 Searcher, double Now)
    {
        Candidates.Sort([](const FCandidate& A, const FCandidate& B)
        {
            if (A.bFront != B.bFront) return A.bFront;
            if (A.DistanceSquared != B.DistanceSquared) return A.DistanceSquared < B.DistanceSquared;
            return A.Guid < B.Guid;
        });
        Order.Reset();
        for (const auto& Candidate : Candidates) Order.Add(Candidate.Guid);
        SortedAt = LastInput = Now;
        Cursor = 0;
        Type = Search;
        Origin = Searcher;
        return Order[0];
    }

    TArray<uint64> Order;
    EWowTargetSearch Type = EWowTargetSearch::Any;
    uint64 Origin = 0;
    int32 Cursor = 0;
    double LastInput = 0, SortedAt = 0;
};
