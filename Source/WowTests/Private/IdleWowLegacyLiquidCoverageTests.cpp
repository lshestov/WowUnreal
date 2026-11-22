#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Formats/AdtParser.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Mpq/MpqManager.h"

#include <bit>

namespace
{
    constexpr uint64 MaskDigestOffset = 14695981039346656037ull;
    constexpr uint64 MaskDigestPrime = 1099511628211ull;

    struct FLiquidCoverageCounts
    {
        int32 Layers = 0;
        int32 Cells = 0;
        uint64 MaskDigest = MaskDigestOffset;
    };
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowLegacyLiquidCoverage, "WowUnreal.World.LegacyLiquidCoverage",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowLegacyLiquidCoverage::RunTest(const FString&)
{
    FString ManifestPath;
    const bool bHasManifest = FParse::Value(FCommandLine::Get(), TEXT("wowliquidcatalog="), ManifestPath);
    FString DataPath;
    if (!FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath))
    {
        if (bHasManifest)
        {
            AddError(TEXT("The legacy liquid manifest requires -wowdata pointing to the 3.3.5a client Data directory"));
            return false;
        }
        AddInfo(TEXT("Legacy liquid archive check requires -wowdata"));
        return true;
    }

    TArray<FString> Lines;
    if (bHasManifest)
    {
        FString Manifest;
        if (!TestTrue(TEXT("Read the independent legacy liquid manifest"), FFileHelper::LoadFileToString(Manifest, *ManifestPath)))
        {
            return false;
        }
        Manifest.ParseIntoArrayLines(Lines, true);
    }
    else
    {
        // Umbrafen Lake from patch.MPQ. The signature is based on its original MCLQ cell flags.
        Lines.Emplace(TEXT("530\t0\tWorld\\Maps\\Expansion01\\Expansion01_21_32.adt\t1:218:9908:011fbe24340c9fc0"));
    }

    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open the client archives"), Mpq.Initialize(DataPath)))
    {
        return false;
    }

    bool bSuccess = true;
    TSet<FString> SeenTiles;
    int32 TilesChecked = 0;
    int64 LayersChecked = 0;
    int64 CellsChecked = 0;
    TArray<uint8> Bytes;
    for (const FString& Line : Lines)
    {
        if (Line.StartsWith(TEXT("#")))
        {
            continue;
        }
        TArray<FString> Fields;
        Line.ParseIntoArray(Fields, TEXT("\t"), false);
        if (Fields.Num() != 4 || !Fields[0].IsNumeric() ||
            (Fields[1] != TEXT("0") && Fields[1] != TEXT("1")) || Fields[2].IsEmpty() || Fields[3].IsEmpty())
        {
            AddError(FString::Printf(TEXT("Malformed legacy liquid expectation: %s"), *Line));
            return false;
        }
        const FString& Path = Fields[2];
        if (SeenTiles.Contains(Path))
        {
            AddError(FString::Printf(TEXT("Duplicate ADT in legacy liquid manifest: %s"), *Path));
            return false;
        }
        SeenTiles.Add(Path);
        if (!TestTrue(FString::Printf(TEXT("Read %s"), *Path), Mpq.ReadFile(Path, Bytes)))
        {
            bSuccess = false;
            continue;
        }
        const FAdtData Tile = FAdtParser::Parse(Bytes, Fields[1] == TEXT("1"), FCString::Atoi(*Fields[0]));
        if (!TestTrue(FString::Printf(TEXT("Parse %s"), *Path), Tile.bIsValid))
        {
            bSuccess = false;
            continue;
        }

        TMap<uint16, FLiquidCoverageCounts> CountsById;
        for (int32 ChunkIndex = 0; ChunkIndex < UE_ARRAY_COUNT(Tile.WaterChunks); ++ChunkIndex)
        {
            for (const FMH2OInstance& Layer : Tile.WaterChunks[ChunkIndex].Layers)
            {
                FLiquidCoverageCounts& Counts = CountsById.FindOrAdd(Layer.LiquidType);
                ++Counts.Layers;
                Counts.Cells += std::popcount(Layer.ExistsBitmap);
                // This checks authored cells and chunk locations, including sparse shorelines.
                Counts.MaskDigest = (Counts.MaskDigest ^ uint64(ChunkIndex)) * MaskDigestPrime;
                Counts.MaskDigest = (Counts.MaskDigest ^ Layer.ExistsBitmap) * MaskDigestPrime;
            }
        }
        CountsById.KeySort(TLess<uint16>());
        TArray<FString> Signatures;
        int32 TileLayers = 0;
        int32 TileCells = 0;
        for (const TPair<uint16, FLiquidCoverageCounts>& Entry : CountsById)
        {
            const FLiquidCoverageCounts& Counts = Entry.Value;
            Signatures.Add(FString::Printf(TEXT("%u:%d:%d:%016llx"), uint32(Entry.Key),
                Counts.Layers, Counts.Cells, static_cast<unsigned long long>(Counts.MaskDigest)));
            TileLayers += Counts.Layers;
            TileCells += Counts.Cells;
        }
        const FString Actual = FString::Join(Signatures, TEXT(","));
        if (!TestEqual(FString::Printf(TEXT("Liquid IDs, layer counts, visible cells and masks in %s"), *Path), Actual, Fields[3]))
        {
            bSuccess = false;
            continue;
        }
        ++TilesChecked;
        LayersChecked += TileLayers;
        CellsChecked += TileCells;
    }

    AddInfo(FString::Printf(TEXT("Legacy liquid coverage: verified %d/%d ADTs, %lld layers and %lld visible cells"),
        TilesChecked, SeenTiles.Num(), static_cast<long long>(LayersChecked), static_cast<long long>(CellsChecked)));
    return TestTrue(TEXT("At least one legacy terrain tile was checked"), TilesChecked > 0) && bSuccess;
}

#endif
