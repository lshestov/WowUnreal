#include "Misc/AutomationTest.h"
#include "Components/StaticMeshComponent.h"
#include "Coord/WowCoordinate.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Engine/StaticMesh.h"
#include "Formats/Dbc/LiquidTypeDbc.h"
#include "Materials/MaterialInterface.h"
#include "Materials/Material.h"
#include "Misc/ScopeExit.h"
#include "WowOutdoorWaterSubsystem.h"
#include "WowRuntimeStaticMesh.h"
#include "WowTerrainTile.h"
#include "WowWaterRenderer.h"
#include "Formats/AdtParser.h"
#include "Formats/WmoParser.h"
#include "Mpq/MpqManager.h"
#include "StaticMeshResources.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowWmoLiquidCells, "WowUnreal.World.WmoLiquidCells",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FIdleWowWmoLiquidCells::RunTest(const FString&)
{
    constexpr int32 Mliq = 8 + 68 + 8;
    constexpr int32 PayloadSize = 30 + 6 * 8 + 2;
    TArray<uint8> Bytes;
    Bytes.SetNumZeroed(Mliq + PayloadSize);
    const auto Write = [&Bytes](int32 At, const auto& Value)
    {
        FMemory::Memcpy(Bytes.GetData() + At, &Value, sizeof(Value));
    };
    FMemory::Memcpy(Bytes.GetData(), "PGOM", 4);
    Write(4, uint32(Bytes.Num() - 8));
    Write(8 + 52, uint32(15));
    FMemory::Memcpy(Bytes.GetData() + Mliq - 8, "QILM", 4);
    Write(Mliq - 4, uint32(PayloadSize));
    Write(Mliq, uint32(3));
    Write(Mliq + 4, uint32(2));
    Write(Mliq + 8, uint32(2));
    Write(Mliq + 12, uint32(1));
    Write(Mliq + 16, -100.f);
    Write(Mliq + 20, 200.f);
    Write(Mliq + 24, 777.f);
    Write(Mliq + 28, uint16(189));
    const float Heights[] = {10.f, 12.f, 30.f, 14.f, 30.f, 40.f};
    for (int32 I = 0; I < UE_ARRAY_COUNT(Heights); ++I) Write(Mliq + 34 + I * 8, Heights[I]);
    Write(Mliq + PayloadSize - 2, uint8(0x88));
    Write(Mliq + PayloadSize - 1, uint8(0x4F));

    const auto Group = FWmoParser::ParseGroup(Bytes);
    TestTrue(TEXT("The declared two-tile grid was read"), Group.Liquid.HasLiquid());
    TestEqual(TEXT("Legacy fallback reads the first wet low nibble, including bit 3"), Group.ResolveLiquidType(0), 13u);
    const auto& Liquid = Group.Liquid;
    const double Unit = Liquid.TileSize;
    const auto Surface = Liquid.SampleHeight(-100.0 + .25 * Unit, 200.0 + .25 * Unit);
    TestTrue(TEXT("The survey uses absolute four-corner height without the corner Z"), Surface && FMath::IsNearlyEqual(*Surface, 12.375));
    TestFalse(TEXT("Low nibble 15 masks its own cell despite flag 0x40"), Liquid.SampleHeight(-100.0 + 1.5 * Unit, 200.0 + .5 * Unit).IsSet());
    TestFalse(TEXT("A query just outside the WMO grid stays dry"), Liquid.SampleHeight(-100.01, 200.0).IsSet());

    Write(8 + 52, uint32(42));
    TestEqual(TEXT("A direct nonlegacy DBC ID bypasses the mask-derived fallback"), FWmoParser::ParseGroup(Bytes).ResolveLiquidType(4), 42u);
    Write(Mliq - 4, uint32(PayloadSize - 1));
    TestFalse(TEXT("A missing mask byte stays missing even when bytes follow the declared MLIQ extent"),
        FWmoParser::ParseGroup(Bytes).Liquid.HasLiquid());
    Write(Mliq - 4, uint32(PayloadSize));
    Write(Mliq, MAX_uint32);
    TestFalse(TEXT("Unrepresentable vertex counts are rejected before allocation"), FWmoParser::ParseGroup(Bytes).Liquid.HasLiquid());
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowWmoLiquidArchives, "WowUnreal.World.WmoLiquidArchives",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FIdleWowWmoLiquidArchives::RunTest(const FString&)
{
    struct FSample { const TCHAR* Root; int32 Group; uint32 Type; int32 Cells; };
    const FSample Samples[] = {
        {TEXT("World\\Wmo\\Azeroth\\Buildings\\Stormwind\\Stormwind"), 281, 13, 707},
        {TEXT("World\\Wmo\\Azeroth\\Buildings\\Stormwind\\Stormwind"), 282, 13, 567},
        {TEXT("World\\Wmo\\Dungeon\\KL_Wailing\\WailingCaverns_Instance"), 1, 13, 311},
        {TEXT("World\\Wmo\\Dungeon\\Az_Blackrock\\Blackrock"), 38, 19, 3232}
    };
    FString Path;
    FParse::Value(FCommandLine::Get(), TEXT("wowdata="), Path);
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open the original client archives"), Mpq.Initialize(Path))) return false;
    TArray<uint8> Bytes;
    for (const auto& Sample : Samples)
    {
        const FString GroupPath = FString::Printf(TEXT("%s_%03d.wmo"), Sample.Root, Sample.Group);
        if (!TestTrue(TEXT("Read WMO root"), Mpq.ReadFile(FString(Sample.Root) + TEXT(".wmo"), Bytes))) return false;
        const auto Root = FWmoParser::ParseRoot(Bytes);
        if (!TestTrue(TEXT("Read group and default MFOG"), Root.Fogs.Num() > 1 && Mpq.ReadFile(GroupPath, Bytes))) return false;
        const auto Group = FWmoParser::ParseGroup(Bytes);
        TestEqual(GroupPath + TEXT(" resolves to the stock DBC record"), Group.ResolveLiquidType(Root.Flags), Sample.Type);
        int32 Wet = 0;
        for (const uint8 Flag : Group.Liquid.TileFlags) Wet += FWmoLiquidData::IsWet(Flag);
        TestEqual(GroupPath + TEXT(" retains the original wet cells"), Wet, Sample.Cells);
    }
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowLiquidSurface, "WowUnreal.World.OutdoorLiquidSurface",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FIdleWowLiquidSurface::RunTest(const FString&)
{
    FMH2OInstance Slope;
    Slope.Width = Slope.Height = 1;
    Slope.ExistsBitmap = 1;
    Slope.Heights = {10, 12, 14, 30};
    const auto Lower = FWowWaterRenderer::SampleLayer(Slope, .25, .25);
    const auto Upper = FWowWaterRenderer::SampleLayer(Slope, .75, .75);
    TestTrue(TEXT("A nonplanar cell samples the four original liquid heights"), Lower && Upper && *Lower == 12.375f && *Upper == 22.375f);
    TestFalse(TEXT("The adjacent cell is outside the layer"), FWowWaterRenderer::SampleLayer(Slope, 1, .2).IsSet());

    FString DataPath;
    FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath);
    FMpqManager Mpq;
    TArray<uint8> Bytes;
    if (!TestTrue(TEXT("Loaded original Elwynn ADT"), Mpq.Initialize(DataPath) &&
        Mpq.ReadFile(TEXT("World\\Maps\\Azeroth\\Azeroth_32_49.adt"), Bytes))) return false;
    const auto Tile = FAdtParser::Parse(Bytes);
    if (!TestTrue(TEXT("Crystal Lake tile and reference layer exist"), Tile.bIsValid && Tile.WaterChunks[162].Layers.Num() == 1)) return false;
    const FMH2OInstance& Shore = Tile.WaterChunks[162].Layers[0];
    // Original 5x4 rectangle at (3,4) has the packed mask 0xFFB90, low bit first.
    TestEqual(TEXT("Sparse shoreline mask occupies the authored cells"), Shore.ExistsBitmap, uint64(0xf8f0e08000000000ULL));
    TestFalse(TEXT("A dry hole has no water surface"), FWowWaterRenderer::SampleLayer(Shore, 3.5, 4.5).IsSet());
    const auto Surface = FWowWaterRenderer::SampleLayer(Shore, 7.5, 4.5);
    TestTrue(TEXT("Independent MLIQ surface at Crystal Lake is 57.631 yards"), Surface && FMath::IsNearlyEqual(*Surface, 57.631f, .002f));
    FLiquidTypeDbc LiquidTypes;
    FDbcParser Dbc;
    if (!TestTrue(TEXT("Stock LiquidType table loads from MPQ"), Mpq.ReadFile(TEXT("DBFilesClient\\LiquidType.dbc"), Bytes) &&
        Dbc.Parse(Bytes) && LiquidTypes.Load(Dbc))) return false;
    const auto* SlowWater = LiquidTypes.GetById(Shore.LiquidType);
    if (!TestNotNull(TEXT("The Crystal Lake layer resolves to its stock liquid type"), SlowWater)) return false;
    TestEqual(TEXT("Slow Water uses the original animated lake texture"), SlowWater->WaveTexture, FString(TEXT("XTextures\\river\\lake_a.%d.blp")));
    TestEqual(TEXT("The DBC specifies one full wave cycle in 1,250 ms"), SlowWater->WavePeriodMs, 1250u);
    TestEqual(TEXT("Slow Water uses the depth-in-yards table"), SlowWater->DepthTable, 0u);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowLiquidBuffers,"WowUnreal.Rendering.LiquidBuffersAndDepth",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FIdleWowLiquidBuffers::RunTest(const FString&)
{
    const TArray<FVector> Positions={{0,0,7},{100,0,7},{0,100,7}},Normals={{0,0,1},{0,0,1},{0,0,1}};
    const TArray<FVector2D> UVs={{0,0},{1,0},{0,1}};
    const TArray<int32> Indices={0,1,2}; const TArray<FVector4f> Colors={FVector4f(1,1,1,0),FVector4f(1,1,1,.25f),FVector4f(1,1,1,1)};
    auto Data=FWowRuntimeStaticMesh::PrepareSurface(Positions,Normals,UVs,Indices,&Colors); const auto& L=Data->LODResources[0];
    if (!TestEqual(TEXT("Liquid stores its single authored UV channel"), int32(L.VertexBuffers.StaticMeshVertexBuffer.GetNumTexCoords()), 1)) return false;
    TestTrue(TEXT("Liquid keeps authored transparency rather than losing the color stream"),L.bHasColorVertexData && L.VertexBuffers.ColorVertexBuffer.GetNumVertices()==3);
    for(int32 I=0;I<3;++I)
    {
        TestTrue(TEXT("Liquid positions, UVs, original +X tangent and upward normal survive"),L.VertexBuffers.PositionVertexBuffer.VertexPosition(I)==FVector3f(Positions[I]) && L.VertexBuffers.StaticMeshVertexBuffer.GetVertexUV(I,0)==FVector2f(UVs[I]) && FVector3f(L.VertexBuffers.StaticMeshVertexBuffer.VertexTangentX(I)).Equals(FVector3f(1,0,0),.01f) && FVector3f(L.VertexBuffers.StaticMeshVertexBuffer.VertexTangentZ(I)).Equals(FVector3f(0,0,1),.01f));
        const auto C=L.VertexBuffers.ColorVertexBuffer.VertexColor(I); TestTrue(TEXT("Water RGB remains white and source depth alpha is retained"),C.R==255 && C.G==255 && C.B==255 && C.A==(I==0?0:I==1?64:255));
        TestEqual(TEXT("Original triangle winding survives"),int32(L.IndexBuffer.GetIndex(I)),I);
    }
    auto Wdl=FWowRuntimeStaticMesh::PrepareSurface(Positions,Normals,UVs,Indices);
    TestFalse(TEXT("Uncoloured WDL retains its original no-colour-stream path"),Wdl->LODResources[0].bHasColorVertexData);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowLiquidTilePlacement, "WowUnreal.Rendering.LiquidTilePlacement",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FIdleWowLiquidTilePlacement::RunTest(const FString&)
{
    UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Liquid placement world"), World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    ON_SCOPE_EXIT
    {
        World->DestroyWorld(false);
        GEngine->DestroyWorldContext(World);
    };

    auto Adt = MakeUnique<FAdtData>();
    Adt->bIsValid = true;
    for (auto& Chunk : Adt->Chunks) Chunk.Holes = 0xffff; // Only the liquid geometry is needed.
    auto& Lake = Adt->WaterChunks[162].Layers.AddDefaulted_GetRef();
    Lake.LiquidType = 5; // LiquidType.dbc Slow Water, not ocean.
    Lake.MinHeight = Lake.MaxHeight = 57.631f;
    Lake.Width = 2;
    Lake.Height = 1;
    Lake.XOffset = 6;
    Lake.YOffset = 4;
    Lake.ExistsBitmap = uint64(1) << (4 * 8 + 7);
    auto& Ocean = Adt->WaterChunks[163].Layers.AddDefaulted_GetRef();
    Ocean.LiquidType = 6; // LiquidType.dbc Slow Ocean.
    Ocean.MinHeight = Ocean.MaxHeight = 41.f;
    Ocean.Width = Ocean.Height = 1;
    Ocean.ExistsBitmap = 1;

    auto* Tile = World->SpawnActor<AWowTerrainTile>();
    Tile->BuildFromAdtData(*Adt, 32, 49, nullptr, nullptr);
    const TInlineComponentArray<UStaticMeshComponent*> Meshes(Tile);
    TestEqual(TEXT("Each liquid layer contributes a mesh and no extra plane"), Meshes.Num(), 2);

    // The cell centers are in Azeroth's WoW world coordinates. Both should
    // land on a tile over nine kilometers from the Unreal origin.
    const FVector LakeWet = FWowCoordinate::WowToUE(FVector(-9418.75, -97.916667, 57.631));
    const FVector LakeDry = FWowCoordinate::WowToUE(FVector(-9418.75, -93.75, 57.631));
    const FVector OceanWet = FWowCoordinate::WowToUE(FVector(-9402.083333, -102.083333, 41));
    const auto CheckCell = [&](const FVector& Center, const TCHAR* Label)
    {
        const UStaticMeshComponent* Component = nullptr;
        for (const auto* Mesh : Meshes)
        {
            if (Mesh->Bounds.GetBox().ExpandBy(1.0).IsInsideOrOn(Center))
            {
                Component = Mesh;
                break;
            }
        }
        if (!TestNotNull(Label, Component)) return;
        TestTrue(TEXT("Liquid mesh is registered and visible"), Component->IsRegistered() && Component->IsVisible());
        TestEqual(TEXT("Only the authored wet cell supplies two rendered triangles"), Component->GetStaticMesh()->GetNumTriangles(0), 2);
        const auto* Material = Component->GetMaterial(0);
        TestTrue(TEXT("Liquid binds the double-sided translucent outdoor water shader"),
            Material && Material->GetMaterial()->GetFName() == TEXT("M_WowOutdoorWater") && Material->IsTwoSided() &&
            Material->GetBlendMode() == BLEND_Translucent);
        float WaveStrength = -1.f;
        TestTrue(TEXT("The absent MPQ wave sequence leaves a visible flat-water gradient"),
            Material && Material->GetScalarParameterValue(FMaterialParameterInfo(TEXT("WaveStrength")), WaveStrength) && WaveStrength == 0.f);
    };
    CheckCell(LakeWet, TEXT("Lake mesh shares the world-space center of its wet cell"));
    CheckCell(OceanWet, TEXT("Ocean mesh shares the world-space center of its wet cell"));
    TestTrue(TEXT("Lake wet cell has a physical surface"), Tile->GetOutdoorLiquidSurfaceZ(LakeWet).IsSet());
    TestFalse(TEXT("The neighboring masked lake cell remains dry"), Tile->GetOutdoorLiquidSurfaceZ(LakeDry).IsSet());
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowOutdoorWaterPlayback, "WowUnreal.Rendering.OutdoorWaterPlayback",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FIdleWowOutdoorWaterPlayback::RunTest(const FString&)
{
    TestEqual(TEXT("The first wave frame starts the stock cycle"), UWowOutdoorWaterSubsystem::SelectFrame(.020, 1250, 30), 0);
    TestEqual(TEXT("The sixteenth wave frame starts at half a cycle"), UWowOutdoorWaterSubsystem::SelectFrame(.645, 1250, 30), 15);
    TestEqual(TEXT("The thirtieth rendered frame precedes the wrap"), UWowOutdoorWaterSubsystem::SelectFrame(1.240, 1250, 30), 29);
    TestEqual(TEXT("The thirty-first rendered frame repeats the first source frame"), UWowOutdoorWaterSubsystem::SelectFrame(1.270, 1250, 30), 0);
    TestEqual(TEXT("A static or incomplete source remains on a real frame"), UWowOutdoorWaterSubsystem::SelectFrame(.645, 0, 1), 0);
    TestEqual(TEXT("Very shallow water uses the shallow end of the river lighting ramp"), UWowOutdoorWaterSubsystem::DepthCoordinate(0, 0), 0.f);
    TestEqual(TEXT("A depth byte of 21 represents half of the 4.667-yard river ramp"), UWowOutdoorWaterSubsystem::DepthCoordinate(21, 0), .5f);
    TestEqual(TEXT("The deep end of the river lighting ramp saturates"), UWowOutdoorWaterSubsystem::DepthCoordinate(84, 0), 1.f);
    TestEqual(TEXT("The second DBC depth table preserves normalized alpha"), UWowOutdoorWaterSubsystem::DepthCoordinate(84, 1), 84.f / 255.f);
    return true;
}
#endif
