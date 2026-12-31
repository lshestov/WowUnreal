#include "WowWorldManager.h"
#include "WowSkyManager.h"
#include "EngineUtils.h"
#include "WowStreamingBudget.h"
#include "WowStreamingProfile.h"
#include "WowWmoArea.h"
#include "WowWorldCollision.h"
#include "WowRuntimeMeshMaterials.h"
#include "WowRuntimeStaticMesh.h"
#include "WowTerrainTile.h"
#include "WowTerrainGeometry.h"
#include "Mpq/MpqManager.h"
#include "WowAssetCache.h"
#include "Formats/AdtParser.h"
#include "Formats/WdtParser.h"
#include "Formats/WmoParser.h"
#include "Formats/WdtTypes.h"
#include "Formats/WdlParser.h"
#include "Formats/WdlTypes.h"
// ProceduralMeshComponent removed — all world rendering uses UStaticMesh
#include "Coord/WowCoordinate.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "PhysicsEngine/BodySetup.h"
#include "ProceduralMeshComponent.h"
#include "MeshDescription.h"
#include "StaticMeshAttributes.h"
#include "Kismet/GameplayStatics.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "WowDoodadManager.h"
#include "WowTerrainMaterial.h"
#include "UnrealClient.h"
#include "WowWmoRenderer.h"
#include "Formats/Dbc/DbcStore.h"
#include "Async/Async.h"
#include "VT/RuntimeVirtualTexture.h"
#include "Components/RuntimeVirtualTextureComponent.h"
#include "WowTerrainMeshBuilder.h"
#include "WowAudioManager.h"
#include "HAL/PlatformFileManager.h"
#include "HAL/PlatformMisc.h"
#include "Misc/FileHelper.h"
#include "Misc/DateTime.h"
#include "Misc/Paths.h"
#include "ImageUtils.h"
#include "UnrealClient.h"

DEFINE_LOG_CATEGORY_STATIC(LogWowWorld, Log, All);

namespace
{
constexpr uint8 WdlTransition_North = 1 << 0;
constexpr uint8 WdlTransition_South = 1 << 1;
constexpr uint8 WdlTransition_West = 1 << 2;
constexpr uint8 WdlTransition_East = 1 << 3;
constexpr int32 WdlTransitionSamples = 16 * 8 + 1;
constexpr float WdlTransitionDepthOffset = 15.0f;
constexpr int32 MaxPreparedStreamingJobs = 4;

uint32 FindTerrainMapId(const FString& MapName)
{
    for (const FMapDbcEntry& Map : FDbcStore::Get().Maps().GetAll())
    {
        if (Map.InternalName.Equals(MapName, ESearchCase::IgnoreCase))
            return Map.ID;
    }
    return 0;
}

int32 OuterVertexIndex(int32 X, int32 Y)
{
    return Y * 17 + X;
}

bool SaveViewportPng(const FString& OutputPath)
{
    FString AbsPath = FPaths::ConvertRelativePathToFull(OutputPath);

    // Use UE's built-in screenshot API — no platform-specific tools needed
    FScreenshotRequest::RequestScreenshot(AbsPath, true, false);

    UE_LOG(LogWowWorld, Log, TEXT("Screenshot requested via FScreenshotRequest: %s"), *AbsPath);
    return true; // Screenshot is async; file appears after next frame render
}

int32 GetTileDistance(const FIntPoint& CameraTile, int32 TX, int32 TY)
{
    return FMath::Max(FMath::Abs(TX - CameraTile.X), FMath::Abs(TY - CameraTile.Y));
}

float GetChunkOuterHeight(const FAdtChunkData& Chunk, int32 OuterX, int32 OuterY)
{
    return Chunk.WorldZ + Chunk.Heights[OuterVertexIndex(OuterX, OuterY)];
}

bool IsNeighborInLod1Range(const FWdtData* WdtData, const FIntPoint& CameraTile, int32 LoadRadius, int32 Lod1Radius, int32 TX, int32 TY)
{
    if (!WdtData || TX < 0 || TX >= 64 || TY < 0 || TY >= 64 || !WdtData->TileExists[TX][TY])
    {
        return false;
    }

    const int32 Distance = GetTileDistance(CameraTile, TX, TY);
    return Distance > LoadRadius && Distance <= Lod1Radius;
}

uint8 DetermineWdlTransitionEdges(const FWdtData* WdtData, const FIntPoint& CameraTile, int32 LoadRadius, int32 Lod1Radius, int32 TX, int32 TY)
{
    uint8 EdgeMask = 0;
    if (IsNeighborInLod1Range(WdtData, CameraTile, LoadRadius, Lod1Radius, TX, TY - 1))
    {
        EdgeMask |= WdlTransition_North;
    }
    if (IsNeighborInLod1Range(WdtData, CameraTile, LoadRadius, Lod1Radius, TX, TY + 1))
    {
        EdgeMask |= WdlTransition_South;
    }
    if (IsNeighborInLod1Range(WdtData, CameraTile, LoadRadius, Lod1Radius, TX - 1, TY))
    {
        EdgeMask |= WdlTransition_West;
    }
    if (IsNeighborInLod1Range(WdtData, CameraTile, LoadRadius, Lod1Radius, TX + 1, TY))
    {
        EdgeMask |= WdlTransition_East;
    }
    return EdgeMask;
}



void BuildNorthEdgeHeights(const FAdtData& AdtData, TArray<float>& OutHeights)
{
    OutHeights.Reset();
    OutHeights.Reserve(WdlTransitionSamples);

    for (int32 ChunkX = 0; ChunkX < 16; ++ChunkX)
    {
        const FAdtChunkData& Chunk = AdtData.Chunks[ChunkX];
        for (int32 SampleX = 0; SampleX < 8; ++SampleX)
        {
            OutHeights.Add(GetChunkOuterHeight(Chunk, SampleX, 0));
        }
    }

    OutHeights.Add(GetChunkOuterHeight(AdtData.Chunks[15], 8, 0));
}

void BuildSouthEdgeHeights(const FAdtData& AdtData, TArray<float>& OutHeights)
{
    OutHeights.Reset();
    OutHeights.Reserve(WdlTransitionSamples);

    for (int32 ChunkX = 0; ChunkX < 16; ++ChunkX)
    {
        const FAdtChunkData& Chunk = AdtData.Chunks[15 * 16 + ChunkX];
        for (int32 SampleX = 0; SampleX < 8; ++SampleX)
        {
            OutHeights.Add(GetChunkOuterHeight(Chunk, SampleX, 8));
        }
    }

    OutHeights.Add(GetChunkOuterHeight(AdtData.Chunks[15 * 16 + 15], 8, 8));
}

void BuildWestEdgeHeights(const FAdtData& AdtData, TArray<float>& OutHeights)
{
    OutHeights.Reset();
    OutHeights.Reserve(WdlTransitionSamples);

    for (int32 ChunkY = 0; ChunkY < 16; ++ChunkY)
    {
        const FAdtChunkData& Chunk = AdtData.Chunks[ChunkY * 16];
        for (int32 SampleY = 0; SampleY < 8; ++SampleY)
        {
            OutHeights.Add(GetChunkOuterHeight(Chunk, 0, SampleY));
        }
    }

    OutHeights.Add(GetChunkOuterHeight(AdtData.Chunks[15 * 16], 0, 8));
}

void BuildEastEdgeHeights(const FAdtData& AdtData, TArray<float>& OutHeights)
{
    OutHeights.Reset();
    OutHeights.Reserve(WdlTransitionSamples);

    for (int32 ChunkY = 0; ChunkY < 16; ++ChunkY)
    {
        const FAdtChunkData& Chunk = AdtData.Chunks[ChunkY * 16 + 15];
        for (int32 SampleY = 0; SampleY < 8; ++SampleY)
        {
            OutHeights.Add(GetChunkOuterHeight(Chunk, 8, SampleY));
        }
    }

    OutHeights.Add(GetChunkOuterHeight(AdtData.Chunks[15 * 16 + 15], 8, 8));
}

float SampleWdlRowHeight(const FWdlTileData& TileData, int32 Row, int32 SampleIndex)
{
    if (SampleIndex >= WdlTransitionSamples - 1)
    {
        return static_cast<float>(TileData.Height17[Row][16]);
    }

    const int32 Segment = FMath::Clamp(SampleIndex / 8, 0, 15);
    const float Alpha = static_cast<float>(SampleIndex % 8) / 8.0f;
    return FMath::Lerp(
        static_cast<float>(TileData.Height17[Row][Segment]),
        static_cast<float>(TileData.Height17[Row][Segment + 1]),
        Alpha);
}

float SampleWdlColumnHeight(const FWdlTileData& TileData, int32 Column, int32 SampleIndex)
{
    if (SampleIndex >= WdlTransitionSamples - 1)
    {
        return static_cast<float>(TileData.Height17[16][Column]);
    }

    const int32 Segment = FMath::Clamp(SampleIndex / 8, 0, 15);
    const float Alpha = static_cast<float>(SampleIndex % 8) / 8.0f;
    return FMath::Lerp(
        static_cast<float>(TileData.Height17[Segment][Column]),
        static_cast<float>(TileData.Height17[Segment + 1][Column]),
        Alpha);
}

void ComputeSectionNormals(const TArray<FVector>& Vertices, const TArray<int32>& Indices, TArray<FVector>& OutNormals)
{
    OutNormals.Init(FVector::ZeroVector, Vertices.Num());

    for (int32 Index = 0; Index + 2 < Indices.Num(); Index += 3)
    {
        const FVector& A = Vertices[Indices[Index]];
        const FVector& B = Vertices[Indices[Index + 1]];
        const FVector& C = Vertices[Indices[Index + 2]];
        const FVector FaceNormal = FVector::CrossProduct(B - A, C - A).GetSafeNormal();

        OutNormals[Indices[Index]] += FaceNormal;
        OutNormals[Indices[Index + 1]] += FaceNormal;
        OutNormals[Indices[Index + 2]] += FaceNormal;
    }

    for (FVector& Normal : OutNormals)
    {
        Normal = Normal.GetSafeNormal(UE_SMALL_NUMBER, FVector::UpVector);
    }
}

void BuildWdlTransitionGeometry(
    const FWdlTileData& TileData,
    int32 TX,
    int32 TY,
    uint8 Edge,
    const TArray<float>& OuterHeights,
    TArray<FVector>& OutVertices,
    TArray<int32>& OutIndices,
    TArray<FVector2D>& OutUVs)
{
    if (OuterHeights.Num() != WdlTransitionSamples) return;

    const int32 BaseVertex = OutVertices.Num();

    const float TileNgX = TX * FWowCoordinate::TILE_SIZE;
    const float TileNgZ = TY * FWowCoordinate::TILE_SIZE;
    const float FineStep = FWowCoordinate::UNIT_SIZE;
    const float CoarseStep = FWowCoordinate::CHUNK_SIZE;

    // Outer row
    for (int32 SampleIndex = 0; SampleIndex < WdlTransitionSamples; ++SampleIndex)
    {
        const float Offset = SampleIndex * FineStep;
        float OuterX = TileNgX, OuterZ = TileNgZ;

        switch (Edge)
        {
        case WdlTransition_North: OuterX += Offset; break;
        case WdlTransition_South: OuterX += Offset; OuterZ += FWowCoordinate::TILE_SIZE; break;
        case WdlTransition_West:  OuterZ += Offset; break;
        case WdlTransition_East:  OuterX += FWowCoordinate::TILE_SIZE; OuterZ += Offset; break;
        default: return;
        }

        FVector V = FWowCoordinate::AdtToUE(OuterX, OuterHeights[SampleIndex], OuterZ);
        V.Z -= WdlTransitionDepthOffset;
        OutVertices.Add(V);
        OutUVs.Add(FVector2D(static_cast<float>(SampleIndex) / (WdlTransitionSamples - 1), 0.0f));
    }

    // Inner row
    for (int32 SampleIndex = 0; SampleIndex < WdlTransitionSamples; ++SampleIndex)
    {
        const float Offset = SampleIndex * FineStep;
        float InnerX = TileNgX, InnerZ = TileNgZ;
        float InnerHeight = 0.0f;

        switch (Edge)
        {
        case WdlTransition_North:
            InnerX += Offset; InnerZ += CoarseStep;
            InnerHeight = SampleWdlRowHeight(TileData, 1, SampleIndex); break;
        case WdlTransition_South:
            InnerX += Offset; InnerZ += FWowCoordinate::TILE_SIZE - CoarseStep;
            InnerHeight = SampleWdlRowHeight(TileData, 15, SampleIndex); break;
        case WdlTransition_West:
            InnerX += CoarseStep; InnerZ += Offset;
            InnerHeight = SampleWdlColumnHeight(TileData, 1, SampleIndex); break;
        case WdlTransition_East:
            InnerX += FWowCoordinate::TILE_SIZE - CoarseStep; InnerZ += Offset;
            InnerHeight = SampleWdlColumnHeight(TileData, 15, SampleIndex); break;
        default: return;
        }

        FVector V = FWowCoordinate::AdtToUE(InnerX, InnerHeight, InnerZ);
        V.Z -= WdlTransitionDepthOffset;
        OutVertices.Add(V);
        OutUVs.Add(FVector2D(static_cast<float>(SampleIndex) / (WdlTransitionSamples - 1), 1.0f));
    }

    // Triangles
    for (int32 SampleIndex = 0; SampleIndex < WdlTransitionSamples - 1; ++SampleIndex)
    {
        const int32 TL = BaseVertex + SampleIndex;
        const int32 TR = BaseVertex + SampleIndex + 1;
        const int32 BL = BaseVertex + WdlTransitionSamples + SampleIndex;
        const int32 BR = BL + 1;

        OutIndices.Add(TL); OutIndices.Add(BL); OutIndices.Add(TR);
        OutIndices.Add(TR); OutIndices.Add(BL); OutIndices.Add(BR);
    }
}
}

AWowWorldManager::AWowWorldManager() { PrimaryActorTick.bCanEverTick = true; PrimaryActorTick.TickInterval = 0.1f; }

void AWowWorldManager::BeginPlay()
{
    Super::BeginPlay();
    const TWeakObjectPtr<AWowWorldManager> Weak(this);
    if(FWowStreamingProfile::IsEnabled()) UE_LOG(LogTemp,Display,TEXT("StreamPolicy allWmoWorkers=1 slots=4 legacyCutoff=%d"),MaxWmoGroupsPerObject);
    WmoTicker=FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([Weak](float){if(!Weak.IsValid()) return false; if(!Weak->bStreamingSuspended && Weak->MpqManager && Weak->MpqManager->IsInitialized()) Weak->PumpStreamingWork(); return true;}));
    const TCHAR* CmdLine = FCommandLine::Get();
    MpqManager = MakeUnique<FMpqManager>();
    AssetCache = MakeUnique<FWowAssetCache>();
    FString DataPath;
    FParse::Value(CmdLine, TEXT("-wowdata="), DataPath);
    if (DataPath.IsEmpty()) DataPath = TEXT("/Users/clancey/Downloads/World of Warcraft 3.3.5a/Data");
    int32 StartupTileX = DebugTileX;
    int32 StartupTileY = DebugTileY;
    float StartupCameraHeight = 40000.0f;
    float StartupCameraPitch = -20.0f;
    float StartupCameraYaw = 0.0f;
    FParse::Value(CmdLine, TEXT("-tilex="), StartupTileX);
    FParse::Value(CmdLine, TEXT("-tiley="), StartupTileY);
    FParse::Value(CmdLine, TEXT("-cameraheight="), StartupCameraHeight);
    FParse::Value(CmdLine, TEXT("-camerapitch="), StartupCameraPitch);
    FParse::Value(CmdLine, TEXT("-camerayaw="), StartupCameraYaw);
    FParse::Value(CmdLine, TEXT("-autoscreenshotdelay="), AutoScreenshotDelaySeconds);
    FParse::Value(CmdLine, TEXT("-autoquitdelay="), AutoQuitDelaySeconds);
    FParse::Value(CmdLine, TEXT("-autoscreenshot="), AutoScreenshotPath);
    bAutoWaitForInitialLoad = FParse::Param(CmdLine, TEXT("autologin"))
        && (AutoScreenshotDelaySeconds >= 0.0f || AutoQuitDelaySeconds >= 0.0f);
    bAutoTimerArmed = !bAutoWaitForInitialLoad;
    if (AutoScreenshotDelaySeconds >= 0.0f)
    {
        if (AutoScreenshotPath.IsEmpty())
        {
            AutoScreenshotPath = FString::Printf(TEXT("auto_%s.png"), *FDateTime::Now().ToString(TEXT("%Y%m%d_%H%M%S")));
        }
        if (FPaths::IsRelative(AutoScreenshotPath))
        {
            AutoScreenshotPath = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Screenshots"), AutoScreenshotPath);
        }

        IPlatformFile& PlatformFile = FPlatformFileManager::Get().GetPlatformFile();
        PlatformFile.CreateDirectoryTree(*FPaths::GetPath(AutoScreenshotPath));
        UE_LOG(LogWowWorld, Log, TEXT("Auto screenshot scheduled at %.1fs%s -> %s"),
            AutoScreenshotDelaySeconds,
            bAutoWaitForInitialLoad ? TEXT(" after initial terrain load") : TEXT(""),
            *AutoScreenshotPath);
    }
    if (AutoQuitDelaySeconds >= 0.0f)
    {
        UE_LOG(LogWowWorld, Log, TEXT("Auto quit scheduled at %.1fs%s"),
            AutoQuitDelaySeconds,
            bAutoWaitForInitialLoad ? TEXT(" after initial terrain load") : TEXT(""));
    }
    AutoStartWallClockSeconds = FPlatformTime::Seconds();
    if (!MpqManager->Initialize(DataPath))
    {
        UE_LOG(LogWowWorld, Error, TEXT("Failed to init MPQ from: %s"), *DataPath);
        return;
    }
    UE_LOG(LogWowWorld, Log, TEXT("World Manager ready: %s"), *MapName);

    // Load essential DBC tables (Tier 1) synchronously
    FDbcStore::Get().LoadAll(*MpqManager);

    // Load deferred DBC tables (Tier 2) on background thread
    DeferredDbcLoad = Async(EAsyncExecution::Thread, [Mpq = MpqManager.Get()]()
    {
        FDbcStore::Get().LoadDeferred(*Mpq);
    });

    // Check if a test scene mode wants MPQ-only (no terrain loading)
    FString TestScene;
    FParse::Value(FCommandLine::Get(), TEXT("-testscene="), TestScene);
    FString CurrentMapName;
    if (const UWorld* World = GetWorld())
    {
        CurrentMapName = World->GetMapName();
        CurrentMapName.RemoveFromStart(World->StreamingLevelsPrefix);
    }

    if (TestScene.Equals(TEXT("character"), ESearchCase::IgnoreCase) ||
        TestScene.Equals(TEXT("ui"), ESearchCase::IgnoreCase) ||
        CurrentMapName.Equals(TEXT("CharacterTest"), ESearchCase::IgnoreCase) ||
        CurrentMapName.Equals(TEXT("ModelViewer"), ESearchCase::IgnoreCase))
    {
        UE_LOG(LogWowWorld, Log, TEXT("Terrain loading skipped for test scene '%s' on map '%s' (MPQ-only mode)"),
            *TestScene, *CurrentMapName);
        return;
    }

    // If streaming is disabled at startup (e.g. login scene), skip all terrain
    // loading. The LoginController will enable streaming and call LoadInitialTerrain()
    // when the player enters the world.
    if (!bStreamingEnabled)
    {
        UE_LOG(LogWowWorld, Log, TEXT("Terrain loading deferred (bStreamingEnabled=false, login scene)"));
        return;
    }

    // Load WDT for the map
    FString WdtPath = FString::Printf(TEXT("World\\Maps\\%s\\%s.wdt"), *MapName, *MapName);
    TArray<uint8> WdtRaw;
    if (MpqManager->ReadFile(WdtPath, WdtRaw))
    {
        WdtData = MakeUnique<FWdtData>(FWdtParser::Parse(WdtRaw));
        UE_LOG(LogWowWorld, Log, TEXT("Loaded WDT for %s (BigAlpha=%d)"), *MapName, WdtData->bUseBigAlpha ? 1 : 0);

        // Log existing tiles for debugging
        int32 TileCount = 0;
        FString FirstTiles;
        for (int32 y = 0; y < 64; y++)
        {
            for (int32 x = 0; x < 64; x++)
            {
                if (WdtData->TileExists[x][y])
                {
                    TileCount++;
                    if (TileCount <= 10)
                    {
                        FirstTiles += FString::Printf(TEXT("(%d,%d) "), x, y);
                    }
                }
            }
        }
        UE_LOG(LogWowWorld, Log, TEXT("WDT has %d tiles. First: %s"), TileCount, *FirstTiles);

        // Check if debug tile exists
        if (StartupTileX >= 0 && StartupTileX < 64 && StartupTileY >= 0 && StartupTileY < 64)
        {
            UE_LOG(LogWowWorld, Log, TEXT("Startup tile %d,%d exists: %s"), StartupTileX, StartupTileY,
                WdtData->TileExists[StartupTileX][StartupTileY] ? TEXT("YES") : TEXT("NO"));
        }
    }
    else
    {
        UE_LOG(LogWowWorld, Warning, TEXT("Failed to load WDT: %s"), *WdtPath);
    }

    // Load WDL for distant terrain
    FString WdlPath = FString::Printf(TEXT("World\\Maps\\%s\\%s.wdl"), *MapName, *MapName);
    TArray<uint8> WdlRaw;
    if (MpqManager->ReadFile(WdlPath, WdlRaw))
    {
        WdlData = MakeUnique<FWdlData>(FWdlParser::Parse(WdlRaw));
        UE_LOG(LogWowWorld, Log, TEXT("Loaded WDL for %s (valid=%d)"), *MapName, WdlData->bIsValid ? 1 : 0);
    }
    else
    {
        UE_LOG(LogWowWorld, Warning, TEXT("No WDL file found: %s"), *WdlPath);
    }

    // Set up Runtime Virtual Texture for terrain
    SetupRuntimeVirtualTexture();

    // Load a 3x3 grid of tiles around the debug tile (async so the renderer
    // is not starved — each tile builds 256 mesh chunks on the game thread).
    for (int32 DX = -1; DX <= 1; ++DX)
    {
        for (int32 DY = -1; DY <= 1; ++DY)
        {
            LoadTileAsync(StartupTileX + DX, StartupTileY + DY);
        }
    }

    // Enable streaming so more tiles load as camera moves
    // Test scenes with limited terrain disable streaming after initial load
    if (TestScene.Equals(TEXT("terrain"), ESearchCase::IgnoreCase) ||
        TestScene.Equals(TEXT("wmo"), ESearchCase::IgnoreCase))
    {
        bStreamingEnabled = false;
        UE_LOG(LogWowWorld, Log, TEXT("Streaming disabled for test scene '%s'"), *TestScene);
    }
    else
    {
        bStreamingEnabled = true;
    }

    // Teleport player above the loaded terrain
    // The tile actor is at TileToWorld position, vertices are local to that
    // First chunk (0,0) starts at local offset ~(-26667, -26667, height*100)
    // The height for Elwynn is ~236 WoW units = 23600 UE cm
    FVector TileCenter = FWowCoordinate::TileToWorld(StartupTileX, StartupTileY);
    // Start at a reasonable flying height (above terrain which is ~100-300 WoW units = 10000-30000 cm)
    TileCenter.Z = StartupCameraHeight;

    APlayerController* PC = UGameplayStatics::GetPlayerController(this, 0);
    if (PC && PC->GetPawn())
    {
        PC->GetPawn()->SetActorLocation(TileCenter);
        // Allow verification runs to change the framing without touching defaults.
        PC->SetControlRotation(FRotator(StartupCameraPitch, StartupCameraYaw, 0.0f));
        UE_LOG(LogWowWorld, Log, TEXT("Teleported player to: %s"), *TileCenter.ToString());
    }
}

int32 AWowWorldManager::LoadTilesAroundPosition(const FVector& UEPosition, int32 Radius)
{
    if(WdtData && (WdtData->Flags&1)) {LoadGlobalWmo(UEPosition); return 0;}
    FIntPoint CenterTile = FWowCoordinate::WorldToTile(UEPosition);
    int32 Queued = 0;

    UE_LOG(LogWowWorld, Log, TEXT("Loading initial tiles around UE pos (%.0f, %.0f, %.0f) = tile (%d, %d), radius %d"),
        UEPosition.X, UEPosition.Y, UEPosition.Z, CenterTile.X, CenterTile.Y, Radius);

    InitialTilesQueued = 0;
    InitialTilesLoaded = 0;
    InitialObjectTiles=0;
    InitialTileKeys.Empty();

    for (int32 DX = -Radius; DX <= Radius; ++DX)
    {
        for (int32 DY = -Radius; DY <= Radius; ++DY)
        {
            int32 TX = CenterTile.X + DX;
            int32 TY = CenterTile.Y + DY;
            if (TX >= 0 && TX < 64 && TY >= 0 && TY < 64)
            {
                if (WdtData && !WdtData->TileExists[TX][TY]) continue;
                int64 Key = TileKey(TX, TY);
                if (!IsTileLoaded(TX, TY) && !IsTilePending(TX, TY))
                {
                    LoadTileAsync(TX, TY);
                    ++Queued;
                }
                InitialTileKeys.Add(Key);
            }
        }
    }

    InitialTilesQueued = InitialTileKeys.Num();
    // Count any already-loaded tiles
    for (int64 Key : InitialTileKeys)
    {
        if (LoadedTiles.Contains(Key)) ++InitialTilesLoaded;
    }

    UE_LOG(LogWowWorld, Log, TEXT("Initial load: %d tiles queued, %d already loaded, %d total tracked"),
        Queued, InitialTilesLoaded, InitialTilesQueued);
    return Queued;
}

bool AWowWorldManager::SelectMap(uint32 MapId)
{
    const auto* Map=FDbcStore::Get().Maps().GetById(MapId);
    if(!Map || Map->InternalName.IsEmpty()) return false;
    // Login and cross-map transfers must select lighting as well as terrain.
    // Do this even when the terrain map is already selected: the sky may have
    // started before the world manager loaded the essential DBC tables.
    for(TActorIterator<AWowSkyManager> Sky(GetWorld());Sky;++Sky)
        Sky->LoadLightZones(MapId);
    if(MapName.Equals(Map->InternalName,ESearchCase::IgnoreCase)) return true;
    bStreamingSuspended=true; bStreamingEnabled=false; CollisionReadyCached=false; ++MapGeneration;
    // Old MPQ reads can finish in the background; their generation prevents
    // them from being finalized into this map without blocking the game thread.
    for (auto& Job : PendingWmoLoads)
    {
        if (Job.ActivateReplacement && Job.Actor.IsValid()) Job.Actor->Destroy();
        RetireWmoReads(Job);
    }
    PendingTileKeys.Reset(); PendingLod1Keys.Reset(); PendingWdlKeys.Reset(); PendingWdlTiles.Reset(); InitialTileKeys.Reset(); InitialTilesQueued=InitialTilesLoaded=InitialObjectTiles=0; PendingWmoLoads.Reset(); WmoGroupCounts.Reset(); PendingObjectGroups=0;
#if !UE_BUILD_SHIPPING
    bTrackSkyWmoRequests = false;
    SkyObjectScanFocus.Reset();
    SkyWmosWaitingToStart.Reset();
    SkyWmoStartsToRetry.Reset();
#endif
    if(IsValid(GlobalWmo)) GlobalWmo->Destroy(); GlobalWmo=nullptr;
    for(auto& Pair:LoadedTiles) if(IsValid(Pair.Value))
    {
        for(auto& Wmo:Pair.Value->SpawnedWmos) if(IsValid(Wmo.Value)) Wmo.Value->Destroy();
        Pair.Value->SpawnedWmos.Reset(); Pair.Value->Destroy();
    }
    LoadedTiles.Reset();
    for(auto& Pair:WdlTiles) if(IsValid(Pair.Value)) Pair.Value->Destroy(); WdlTiles.Reset();
    for(auto& Pair:Lod1Tiles) if(IsValid(Pair.Value)) Pair.Value->Destroy(); Lod1Tiles.Reset();
    SpawnedWmoIds.Reset(); SpawnedDoodadIds.Reset(); ActiveDoodadCount=ActiveWmoGroupCount=0;
    WdtData.Reset(); WdlData.Reset(); CurrentAudioAreaId=0;
    CinematicFocus.Reset();
    StreamingFocusActor.Reset(); StreamingLoadPosition.Reset(); LastCameraTile=FIntPoint(-9999,-9999);
    MapName=Map->InternalName;
    UE_LOG(LogWowWorld,Log,TEXT("Selected server map %u: %s"),MapId,*MapName);
    return true;
}

void AWowWorldManager::EnableTerrainStreaming()
{
    if (bStreamingEnabled) return; // Already enabled
    if (!MpqManager || !MpqManager->IsInitialized())
    {
        UE_LOG(LogWowWorld, Error, TEXT("Cannot enable terrain streaming — MPQ not initialized"));
        return;
    }

    UE_LOG(LogWowWorld, Log, TEXT("Enabling deferred terrain streaming for map: %s"), *MapName);

    // Load WDT
    FString WdtPath = FString::Printf(TEXT("World\\Maps\\%s\\%s.wdt"), *MapName, *MapName);
    TArray<uint8> WdtRaw;
    if (MpqManager->ReadFile(WdtPath, WdtRaw))
    {
        WdtData = MakeUnique<FWdtData>(FWdtParser::Parse(WdtRaw));
        UE_LOG(LogWowWorld, Log, TEXT("Loaded WDT for %s (BigAlpha=%d)"), *MapName, WdtData->bUseBigAlpha ? 1 : 0);
    }

    // Load WDL
    FString WdlPath = FString::Printf(TEXT("World\\Maps\\%s\\%s.wdl"), *MapName, *MapName);
    TArray<uint8> WdlRaw;
    if (MpqManager->ReadFile(WdlPath, WdlRaw))
    {
        WdlData = MakeUnique<FWdlData>(FWdlParser::Parse(WdlRaw));
        UE_LOG(LogWowWorld, Log, TEXT("Loaded WDL for %s"), *MapName);
    }

    SetupRuntimeVirtualTexture();

    bStreamingEnabled = true;
    UE_LOG(LogWowWorld, Log, TEXT("Terrain streaming enabled — tiles will load around camera position"));
}

void AWowWorldManager::EndPlay(const EEndPlayReason::Type R)
{
    if(IsValid(GlobalWmo)) GlobalWmo->Destroy(); GlobalWmo=nullptr;
    FTSTicker::RemoveTicker(WmoTicker); WmoTicker.Reset();
    for (auto& Job : PendingWmoLoads)
    {
        if (Job.ActivateReplacement && Job.Actor.IsValid()) Job.Actor->Destroy();
        for (auto& Read : Job.GroupReads) Read.Wait();
    }
    for(auto& F:RetiredWmoReads) if(F.IsValid()) F.Wait(); PendingWmoLoads.Reset(); RetiredWmoReads.Reset();
    // Wait for any pending async loads to complete before cleanup
    for (FPendingTileLoad& Pending : PendingLoads)
    {
        if (Pending.Future.IsValid())
        {
            Pending.Future.Wait();
        }
    }
    PendingLoads.Empty();
    PendingTileKeys.Empty();

    // Destroy all loaded tiles
    for (auto& Pair : LoadedTiles)
    {
        if (Pair.Value)
        {
            Pair.Value->Destroy();
        }
    }
    LoadedTiles.Empty();

    // Destroy WDL tiles and release their static meshes
    for (auto& Pair : WdlTiles)
    {
        if (Pair.Value)
        {
            Pair.Value->Destroy();
        }
    }
    WdlTiles.Empty();

    // Destroy LOD 1 tiles
    for (auto& Pair : Lod1Tiles)
    {
        if (Pair.Value) Pair.Value->Destroy();
    }
    Lod1Tiles.Empty();

    WdtData.Reset();
    WdlData.Reset();

    FinishDeferredDbcLoad();
    if (AssetCache) AssetCache->Clear();
    if (MpqManager) MpqManager->Shutdown();
    Super::EndPlay(R);
}

void AWowWorldManager::BeginDestroy()
{
    FinishDeferredDbcLoad();
    Super::BeginDestroy();
}

void AWowWorldManager::FinishDeferredDbcLoad()
{
    if (DeferredDbcLoad.IsValid())
    {
        DeferredDbcLoad.Wait();
        DeferredDbcLoad.Reset();
    }
}

void AWowWorldManager::Tick(float DT)
{
    FWowStreamingProfile Profile(TEXT("worldTick"));
    Super::Tick(DT);

    // The core ticker also pumps queued debug-map loads when streaming is disabled
    // Heavy work is round-robin pumped by the core ticker, one unit per frame.
    if(!bStreamingSuspended && bStreamingEnabled && MpqManager && MpqManager->IsInitialized())
    {UpdateStreaming();}

    if (bAutoWaitForInitialLoad && !bAutoTimerArmed)
    {
        if (IsInitialLoadComplete())
        {
            bAutoTimerArmed = true;
            AutoStartWallClockSeconds = FPlatformTime::Seconds();
            AutoLogBucket = -1;
            UE_LOG(LogWowWorld, Log, TEXT("Auto timers armed after initial terrain load (%d/%d tiles)"),
                InitialTilesLoaded, InitialTilesQueued);
        }
        else if (InitialTilesQueued > 0)
        {
            return;
        }
    }

    const double AutoElapsedSeconds = FPlatformTime::Seconds() - AutoStartWallClockSeconds;

    if ((AutoScreenshotDelaySeconds >= 0.0f || AutoQuitDelaySeconds >= 0.0f) && AutoElapsedSeconds >= 0.0)
    {
        const int32 CurrentBucket = FMath::FloorToInt32(AutoElapsedSeconds / 5.0);
        if (CurrentBucket != AutoLogBucket)
        {
            AutoLogBucket = CurrentBucket;
            UE_LOG(LogWowWorld, Log, TEXT("Auto timer: %.1fs elapsed (shot=%.1fs quit=%.1fs)"),
                AutoElapsedSeconds, AutoScreenshotDelaySeconds, AutoQuitDelaySeconds);
        }
    }

    if (!bAutoScreenshotRequested && AutoScreenshotDelaySeconds >= 0.0f && AutoElapsedSeconds >= AutoScreenshotDelaySeconds)
    {
        bAutoScreenshotRequested = true;
        const bool bSaved = SaveViewportPng(AutoScreenshotPath);
        UE_LOG(LogWowWorld, Log, TEXT("%s auto screenshot capture: %s"),
            bSaved ? TEXT("Saved") : TEXT("Failed to save"),
            *AutoScreenshotPath);
    }

    if (!bAutoQuitRequested && AutoQuitDelaySeconds >= 0.0f && AutoElapsedSeconds >= AutoQuitDelaySeconds)
    {
        bAutoQuitRequested = true;
        UE_LOG(LogWowWorld, Log, TEXT("Requesting auto quit at %.1fs"), AutoElapsedSeconds);
        FPlatformMisc::RequestExit(false);
        return;
    }

    if (bStreamingSuspended || !bStreamingEnabled || !MpqManager || !MpqManager->IsInitialized())
    {
        return;
    }

    UpdateZoneAudio();

    // Periodically purge stale cache entries and check budget
    static int32 CachePurgeCounter = 0;
    if (AssetCache && (++CachePurgeCounter % 100 == 0)) // every ~10 seconds at 0.1s tick
    {
        AssetCache->PurgeStaleEntries();
        if (AssetCache->IsOverBudget())
        {
            FWowCacheStats Stats = AssetCache->GetStats();
            UE_LOG(LogWowWorld, Warning, TEXT("Asset cache over budget: %lld MB (budget: %lld MB, %d textures, %d meshes)"),
                Stats.TotalEstimatedMemory() / (1024 * 1024),
                AssetCache->MemoryBudget / (1024 * 1024),
                Stats.TextureCount, Stats.MeshCount);
        }
    }
}

void AWowWorldManager::LoadTile(int32 TX, int32 TY)
{
    if (IsTileLoaded(TX, TY) || IsTilePending(TX, TY))
    {
        return;
    }

    // Check WDT if available
    if (WdtData && WdtData->bIsValid)
    {
        if (TX < 0 || TX >= 64 || TY < 0 || TY >= 64 || !WdtData->TileExists[TX][TY])
        {
            UE_LOG(LogWowWorld, Warning, TEXT("Tile %d,%d does not exist in WDT"), TX, TY);
            return;
        }
    }
    else
    {
        UE_LOG(LogWowWorld, Warning, TEXT("No valid WDT data, attempting tile load anyway"));
    }

    // Read ADT file from MPQ
    FString AdtPath = FString::Printf(TEXT("World\\Maps\\%s\\%s_%d_%d.adt"), *MapName, *MapName, TX, TY);
    TArray<uint8> AdtRaw;
    if (!MpqManager->ReadFile(AdtPath, AdtRaw))
    {
        UE_LOG(LogWowWorld, Warning, TEXT("Failed to read ADT: %s"), *AdtPath);
        return;
    }

    bool bBigAlpha = WdtData ? WdtData->bUseBigAlpha : false;
    FAdtData AdtData = FAdtParser::Parse(AdtRaw, bBigAlpha, FindTerrainMapId(MapName));
    if (!AdtData.bIsValid)
    {
        UE_LOG(LogWowWorld, Warning, TEXT("Failed to parse ADT: %s"), *AdtPath);
        return;
    }

    UE_LOG(LogWowWorld, Log, TEXT("Loading tile %d,%d (%s)"), TX, TY, *AdtPath);

    // Spawn terrain tile actor
    FActorSpawnParameters SpawnParams;
    SpawnParams.Name = *FString::Printf(TEXT("TerrainTile_%d_%d"), TX, TY);
    SpawnParams.NameMode = FActorSpawnParameters::ESpawnActorNameMode::Requested;
    AWowTerrainTile* Tile = GetWorld()->SpawnActor<AWowTerrainTile>(AWowTerrainTile::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, SpawnParams);
    if (Tile)
    {
        Tile->BuildFromAdtData(AdtData, TX, TY, MpqManager.Get(), AssetCache.Get(), &SpawnedWmoIds);
        if (TerrainRVT) Tile->ApplyRuntimeVirtualTexture(TerrainRVT);
        LoadedTiles.Add(TileKey(TX, TY), Tile);
    }
}

void AWowWorldManager::LoadTileAsync(int32 TX, int32 TY)
{
    if (IsTileLoaded(TX, TY) || IsTilePending(TX, TY))
    {
        return;
    }

    // Check WDT if available
    if (WdtData && WdtData->bIsValid)
    {
        if (TX < 0 || TX >= 64 || TY < 0 || TY >= 64 || !WdtData->TileExists[TX][TY])
        {
            return;
        }
    }

    int64 Key = TileKey(TX, TY);
    PendingTileKeys.Add(Key);

    UE_LOG(LogWowWorld, Log, TEXT("Async loading tile %d,%d"), TX, TY);

    FPendingTileLoad Pending;
    Pending.TX=TX; Pending.TY=TY; Pending.Generation=MapGeneration;
    PendingLoads.Add(MoveTemp(Pending));
}

void AWowWorldManager::StartPendingTileLoads()
{
    // Ready results count against the same four-slot cap as active reads.
    // Camera/map changes discard stale work without waiting on the game thread.
    const FVector Focus=GetStreamingFocus(); const auto Tile=FWowCoordinate::WorldToTile(Focus);
    for(int32 I=PendingLoads.Num()-1;I>=0;--I)
    {
        auto& P=PendingLoads[I];
        const int32 Limit=P.Wdl?WdlRadius:P.Lod1?Lod1Radius+1:UnloadRadius;
        const bool Far=GetTileDistance(Tile,P.TX,P.TY)>Limit && !InitialTileKeys.Contains(TileKey(P.TX,P.TY));
        if(P.Generation!=MapGeneration || Far)
        {
            if(P.Generation==MapGeneration) (P.Wdl?PendingWdlKeys:P.Lod1?PendingLod1Keys:PendingTileKeys).Remove(TileKey(P.TX,P.TY));
            if(!P.Future.IsValid() || P.Future.IsReady()){if(P.Future.IsValid()) P.Future.Get(); PendingLoads.RemoveAt(I);}
        }
    }
    int32 InFlight=GetPreparedTileCount();
    while(InFlight<MaxPreparedStreamingJobs)
    {
        int32 Best=INDEX_NONE; double Distance=MAX_dbl;
        for(int32 I=0;I<PendingLoads.Num();++I)
        {
            const auto& P=PendingLoads[I]; if(P.Generation!=MapGeneration || P.Future.IsValid()) continue;
            const double D=FVector::DistSquared2D(FWowCoordinate::TileToWorld(P.TX,P.TY),Focus)+(P.Wdl?2.e14:P.Lod1?1.e14:0);
            if(D<Distance){Distance=D; Best=I;}
        }
        if(Best<0) break;
        auto& P=PendingLoads[Best]; const int32 TX=P.TX,TY=P.TY; const bool Lod1=P.Lod1,Wdl=P.Wdl,BigAlpha=WdtData && WdtData->bUseBigAlpha;
        FMpqManager* Mpq=MpqManager.Get(); const FString Map=MapName;
        const uint32 MapId = FindTerrainMapId(Map);
        P.Future=Async(EAsyncExecution::ThreadPool,[Mpq,Map,MapId,TX,TY,Lod1,Wdl,BigAlpha]()
        {
            FWowStreamingProfile Profile(Wdl?TEXT("wdlTransitionWorker"):TEXT("tileReadWorker"));
            FWowPreparedTile Result; TArray<uint8> Raw;
            if(Mpq->ReadFile(FString::Printf(TEXT("World\\Maps\\%s\\%s_%d_%d.adt"),*Map,*Map,TX,TY),Raw))
            {
                auto Data=MakeShared<FAdtData>(FAdtParser::Parse(Raw,BigAlpha,MapId));
                if(Data->bIsValid){if(!Wdl) Result.Geometry=MakeShared<FWowTerrainGeometry>(*Data,TX,TY,Lod1); Result.Data=MoveTemp(Data);}
            }
            return Result;
        });
        ++InFlight;
    }
}

void AWowWorldManager::FinalizeTileLoad(int32 TX, int32 TY, TSharedPtr<FAdtData> AdtData,TSharedPtr<FWowTerrainGeometry> Prepared)
{
    FWowStreamingProfile Profile(TEXT("finalizeTile"));
    if (!AdtData || IsTileLoaded(TX, TY))
    {
        return;
    }

    UE_LOG(LogWowWorld, Log, TEXT("Finalizing async tile %d,%d on game thread"), TX, TY);

    FActorSpawnParameters SpawnParams;
    SpawnParams.Name = *FString::Printf(TEXT("TerrainTile_%d_%d"), TX, TY);
    SpawnParams.NameMode = FActorSpawnParameters::ESpawnActorNameMode::Requested;
    AWowTerrainTile* Tile = GetWorld()->SpawnActor<AWowTerrainTile>(AWowTerrainTile::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, SpawnParams);
    if (Tile)
    {
        Tile->BuildFromAdtData(*AdtData, TX, TY, MpqManager.Get(), AssetCache.Get(), &SpawnedWmoIds,MoveTemp(Prepared),FString::Printf(TEXT("terrain:v2:%s:%d:%d"),*MapName,TX,TY));
        if (TerrainRVT) Tile->ApplyRuntimeVirtualTexture(TerrainRVT);
        int64 Key = TileKey(TX, TY);
        LoadedTiles.Add(Key, Tile);
        ObjectScanPending=true;

        // Track initial load progress
        if (InitialTileKeys.Contains(Key))
        {
            ++InitialTilesLoaded;
            UE_LOG(LogWowWorld, Log, TEXT("Initial tile %d,%d loaded (%d/%d)"),
                TX, TY, InitialTilesLoaded, InitialTilesQueued);
        }
    }
}

bool AWowWorldManager::ProcessPendingLoads(bool Lod1)
{
    int32 Best=INDEX_NONE; double Distance=MAX_dbl; const FVector Focus=GetStreamingFocus();
    for(int32 I=0;I<PendingLoads.Num();++I)
    {
        const auto& P=PendingLoads[I]; if(P.Wdl || P.Generation!=MapGeneration || P.Lod1!=Lod1 || !P.Future.IsValid() || !P.Future.IsReady()) continue;
        const double D=FVector::DistSquared2D(FWowCoordinate::TileToWorld(P.TX,P.TY),Focus);
        if(D<Distance){Distance=D; Best=I;}
    }
    if(Best<0) return false;
    auto& P=PendingLoads[Best]; const int32 TX=P.TX,TY=P.TY; auto Result=P.Future.Get();
    (Lod1?PendingLod1Keys:PendingTileKeys).Remove(TileKey(TX,TY)); PendingLoads.RemoveAt(Best);
    if(Result.Data)
    {
        if(Lod1){if(!IsTileLoaded(TX,TY) && !IsTilePending(TX,TY)) SpawnLod1Tile(TX,TY,*Result.Data,MoveTemp(Result.Geometry));}
        else FinalizeTileLoad(TX,TY,MoveTemp(Result.Data),MoveTemp(Result.Geometry));
    }
    return true;
}

FVector AWowWorldManager::GetStreamingFocus() const
{
    FVector Position=FVector::ZeroVector; FRotator Rotation;
    if(auto* PC=UGameplayStatics::GetPlayerController(this,0)) PC->GetPlayerViewPoint(Position,Rotation);
    return StreamingPosition(Position);
}
int32 AWowWorldManager::GetPendingDoodadJobs() const
{
    int32 Count=0; for(const auto& P:LoadedTiles) if(IsValid(P.Value) && P.Value->HasPendingDoodads()) ++Count;
    return Count;
}
int32 AWowWorldManager::GetPreparedTileCount() const
{
    int32 Count = RetiredWmoReads.Num();
    for (const auto& Load : PendingLoads) if (Load.Future.IsValid()) ++Count;
    for (const auto& Job : PendingWmoLoads) Count += Job.GroupReads.Num();
    return Count;
}
bool AWowWorldManager::NeedsTerrainAt(const FVector& Position) const
{
    if (!bStreamingEnabled || !WdtData || (WdtData->Flags & 1)) return false;
    const auto Tile = FWowCoordinate::WorldToTile(Position);
    return Tile.X >= 0 && Tile.X < 64 && Tile.Y >= 0 && Tile.Y < 64 &&
        WdtData->TileExists[Tile.X][Tile.Y] && !IsTileLoaded(Tile.X, Tile.Y);
}

bool AWowWorldManager::IsGroundSupportStreamingAt(const FVector& Feet, double Tolerance) const
{
    // A global WMO owns the map's floor without an ADT tile. Its create packets
    // can arrive before the first streaming tick or while group collision cooks.
    if (WdtData && (WdtData->Flags & 1)) return !IsInitialLoadComplete();
    if (!bStreamingEnabled || bStreamingSuspended) return false;
    if (NeedsTerrainAt(Feet)) return true;

    const auto Location = FWowCoordinate::WorldToTile(Feet);
    if (Location.X < 0 || Location.X >= 64 || Location.Y < 0 || Location.Y >= 64) return false;
    const auto* Tile = LoadedTiles.FindRef(TileKey(Location.X, Location.Y)).Get();
    if (!IsValid(Tile)) return false;
    if (!FWowWorldCollision::IsReady(Tile)) return true;
    for (const auto& Placement : Tile->WmoPlacements)
    {
        if ((Placement.Flags & 1) || !Placement.BoundingBox.IsValid) continue;
        const auto& Min = Placement.BoundingBox.Min;
        const auto& Max = Placement.BoundingBox.Max;
        const FBox Bounds(FWowCoordinate::AdtToUE(Min.X, Min.Y, Max.Z), FWowCoordinate::AdtToUE(Max.X, Max.Y, Min.Z));
        if (!Bounds.ExpandBy(Tolerance).IsInsideOrOn(Feet)) continue;

        const AActor* Wmo = Tile->SpawnedWmos.FindRef(Placement.UniqueId).Get();
        if (!Wmo && SpawnedWmoIds.Contains(Placement.UniqueId))
        {
            // A placement can be owned by a different ADT when it spans a tile boundary.
            for (const auto& Other : LoadedTiles)
            {
                if (!IsValid(Other.Value)) continue;
                Wmo = Other.Value->SpawnedWmos.FindRef(Placement.UniqueId).Get();
                if (Wmo) break;
            }
        }
        if (!IsValid(Wmo) || !FWowWorldCollision::IsReady(Wmo) ||
            PendingWmoLoads.ContainsByPredicate([Wmo](const auto& Job) { return Job.Actor.Get() == Wmo; }))
            return true;
    }
    return false;
}

bool AWowWorldManager::IsInitialLoadComplete() const
{
    if(WdtData && (WdtData->Flags&1)) return WdtData->bIsValid && IsValid(GlobalWmo) && PendingWmoLoads.IsEmpty() && IsCollisionReady();
    return InitialTilesQueued>0 && InitialTilesLoaded>=InitialTilesQueued && InitialObjectTiles>=InitialTilesQueued && PendingWmoLoads.IsEmpty() && GetPendingDoodadJobs()==0 && IsCollisionReady();
}
bool AWowWorldManager::IsCollisionReady() const
{
    if(CollisionReadyCached) return true;
    if(IsValid(GlobalWmo) && !FWowWorldCollision::IsReady(GlobalWmo)) return false;
    for(const auto& P:LoadedTiles) if(IsValid(P.Value))
    {
        if(!FWowWorldCollision::IsReady(P.Value)) return false;
        for(const auto& W:P.Value->SpawnedWmos) if(IsValid(W.Value) && !FWowWorldCollision::IsReady(W.Value)) return false;
    }
    CollisionReadyCached=true; return true;
}
bool AWowWorldManager::IsStreamingWorkIdle() const
{return PendingTileKeys.IsEmpty() && PendingLod1Keys.IsEmpty() && PendingWdlKeys.IsEmpty() && GetPendingWmoGroupCount()==0 && GetPendingDoodadJobs()==0 && IsCollisionReady();}
int32 AWowWorldManager::GetMissingTerrainCoverage() const
{
    if(!WdtData || !WdlData || !WdlData->bIsValid || (WdtData->Flags&1)) return INDEX_NONE;
    const auto Center=FWowCoordinate::WorldToTile(GetStreamingFocus()); int32 Missing=0;
    for(int32 X=Center.X-WdlRadius;X<=Center.X+WdlRadius;++X) for(int32 Y=Center.Y-WdlRadius;Y<=Center.Y+WdlRadius;++Y)
    {
        if(X<0 || X>=64 || Y<0 || Y>=64) continue;
        const int32 D=GetTileDistance(Center,X,Y); const auto Key=TileKey(X,Y);
        if(WdtData->TileExists[X][Y] && D<=LoadRadius){if(!LoadedTiles.Contains(Key)) ++Missing; continue;}
        if(WdtData->TileExists[X][Y] && D<=Lod1Radius){if(!LoadedTiles.Contains(Key) && !Lod1Tiles.Contains(Key)) ++Missing; continue;}
        if(!WdlData->HasTile(X,Y) || LoadedTiles.Contains(Key) || Lod1Tiles.Contains(Key) || WdlTiles.Contains(Key)) continue;
        bool HasSurface=false; for(int32 R=0;R<16 && !HasSurface;++R) for(int32 C=0;C<16;++C) if(!WdlData->Tiles[Y][X]->IsHole(C,R)){HasSurface=true; break;}
        if(HasSurface) ++Missing;
    }
    return Missing;
}
bool AWowWorldManager::ProcessDoodadJob()
{
    AWowTerrainTile* Best=nullptr; double Distance=MAX_dbl; const FVector Focus=GetStreamingFocus();
    for(const auto& Pair:LoadedTiles) if(IsValid(Pair.Value) && Pair.Value->HasPendingDoodads())
    {
        const double D=FVector::DistSquared2D(Pair.Value->GetActorLocation(),Focus);
        if(D<Distance){Distance=D; Best=Pair.Value;}
    }
    return Best && Best->StreamNextDoodad();
}
bool AWowWorldManager::ProcessWdlJob()
{
    for(int32 I=0;I<PendingLoads.Num();++I)
    {
        auto& P=PendingLoads[I]; if(!P.Wdl || P.Generation!=MapGeneration || !P.Future.IsValid() || !P.Future.IsReady()) continue;
        const int32 TX=P.TX,TY=P.TY; auto Result=P.Future.Get(); PendingLoads.RemoveAt(I); PendingWdlKeys.Remove(TileKey(TX,TY));
        if(!IsTileLoaded(TX,TY) && !IsTilePending(TX,TY) && !Lod1Tiles.Contains(TileKey(TX,TY)) && !WdlTiles.Contains(TileKey(TX,TY))) SpawnWdlTile(TX,TY,Result.Data.Get());
        return true;
    }
    while(!PendingWdlTiles.IsEmpty())
    {
        const auto Point=PendingWdlTiles.Pop(EAllowShrinking::No);
        const auto Focus=FWowCoordinate::WorldToTile(GetStreamingFocus());
        if(GetTileDistance(Focus,Point.X,Point.Y)>WdlRadius || IsTileLoaded(Point.X,Point.Y) || IsTilePending(Point.X,Point.Y) || Lod1Tiles.Contains(TileKey(Point.X,Point.Y)) || WdlTiles.Contains(TileKey(Point.X,Point.Y))) {PendingWdlKeys.Remove(TileKey(Point.X,Point.Y)); continue;}
        if(DetermineWdlTransitionEdges(WdtData.Get(),LastCameraTile,LoadRadius,Lod1Radius,Point.X,Point.Y))
        {
            FPendingTileLoad P; P.TX=Point.X; P.TY=Point.Y; P.Generation=MapGeneration; P.Wdl=true; PendingLoads.Add(MoveTemp(P)); return true;
        }
        PendingWdlKeys.Remove(TileKey(Point.X,Point.Y));
        SpawnWdlTile(Point.X,Point.Y); return true;
    }
    return false;
}
void AWowWorldManager::PumpStreamingWork()
{
    StartPendingTileLoads(); StartPendingWmoReads();
    FWowStreamingBudget Budget(FPlatformTime::Seconds());
    // Keep fairness, but use remaining time for cheap jobs instead of making
    // every model/room wait an entire rendered UI frame. Never weaken readiness.
    while(Budget.Jobs<FWowStreamingBudget::MaxJobs)
    {
        bool Worked=false;
        for(int32 Attempt=0;Attempt<6;++Attempt)
        {
            const int32 Kind=NextWorkKind; NextWorkKind=(NextWorkKind+1)%6;
            if(!Budget.CanStart(Kind,FPlatformTime::Seconds())) continue;
            Worked=Kind==0?ProcessPendingLoads():Kind==1?ProcessDoodadJob():Kind==2?UpdatePendingWmoLoads():Kind==3?ProcessPendingLoads(true):Kind==4?ProcessWdlJob():UpdateObjectStreaming();
            if(Worked){CollisionReadyCached=false; Budget.Complete(Kind); break;}
        }
        if(!Worked) break;
    }
    if(Budget.Jobs && FWowStreamingProfile::IsEnabled()) UE_LOG(LogTemp,Display,TEXT("StreamBudget jobs=%d terrain=%d ms=%.3f frame=%llu"),Budget.Jobs,Budget.TerrainUploads,(FPlatformTime::Seconds()-Budget.Started)*1000.,GFrameCounter);
}

bool AWowWorldManager::IsTilePending(int32 TX, int32 TY) const
{
    return PendingTileKeys.Contains(TileKey(TX, TY));
}

void AWowWorldManager::UnloadTile(int32 TX, int32 TY)
{
    int64 Key = TileKey(TX, TY);
    TObjectPtr<AWowTerrainTile>* Found = LoadedTiles.Find(Key);
    if (Found && *Found)
    {
        (*Found)->Destroy();
        LoadedTiles.Remove(Key);
        UE_LOG(LogWowWorld, Log, TEXT("Unloaded tile %d,%d"), TX, TY);
    }
}

bool AWowWorldManager::IsTileLoaded(int32 TX, int32 TY) const
{
    return LoadedTiles.Contains(TileKey(TX, TY));
}

void AWowWorldManager::UpdateStreaming()
{
    if(WdtData && (WdtData->Flags&1)) return;
    // Get camera position
    APlayerController* PC = UGameplayStatics::GetPlayerController(this, 0);
    if (!PC) return;

    FVector CamLoc;
    FRotator CamRot;
    PC->GetPlayerViewPoint(CamLoc, CamRot);
    CamLoc=StreamingPosition(CamLoc);

    // Figure out which tile the camera is over
    FIntPoint CameraTile = FWowCoordinate::WorldToTile(CamLoc);

    const bool bTileChanged = (CameraTile != LastCameraTile);

    // Always run throttled LOD1/WDL spawning (they limit per-tick work internally)
    UpdateWdlStreaming(CameraTile);
    UpdateLod1Streaming(CameraTile);

    if (!bTileChanged) return;
    LastCameraTile = CameraTile;

    // Keep RVT volume centered on camera
    UpdateRVTBounds(CameraTile);

    UE_LOG(LogWowWorld, Verbose, TEXT("Camera tile: %d,%d"), CameraTile.X, CameraTile.Y);

    // Load tiles within radius (async to avoid main-thread stalls)
    for (int32 DX = -LoadRadius; DX <= LoadRadius; ++DX)
    {
        for (int32 DY = -LoadRadius; DY <= LoadRadius; ++DY)
        {
            int32 TX = CameraTile.X + DX;
            int32 TY = CameraTile.Y + DY;
            if (TX >= 0 && TX < 64 && TY >= 0 && TY < 64)
            {
                LoadTileAsync(TX, TY);
            }
        }
    }

    // Unload tiles beyond unload radius
    // The pawn still collides and sends heartbeats during remote camera shots.
    TOptional<FIntPoint> PlayerTile;
    if (CinematicFocus.IsValid() && PC->GetPawn())
        PlayerTile = FWowCoordinate::WorldToTile(PC->GetPawn()->GetActorLocation());
    TArray<int64> TilesToUnload;
    for (auto& Pair : LoadedTiles)
    {
        if (Pair.Value)
        {
            FIntPoint Coord = Pair.Value->GetTileCoord();
            int32 Dist = FMath::Max(FMath::Abs(Coord.X - CameraTile.X), FMath::Abs(Coord.Y - CameraTile.Y));
            if (Dist > UnloadRadius)
            {
                if (PlayerTile && GetTileDistance(*PlayerTile, Coord.X, Coord.Y) <= LoadRadius) continue;
                TilesToUnload.Add(Pair.Key);
            }
        }
    }
    for (int64 Key : TilesToUnload)
    {
        TObjectPtr<AWowTerrainTile>* Found = LoadedTiles.Find(Key);
        if (Found && *Found)
        {
            AWowTerrainTile* Tile = *Found;
            UE_LOG(LogWowWorld, Log, TEXT("Unloading tile %d,%d (too far)"), Tile->GetTileCoord().X, Tile->GetTileCoord().Y);

            // Clean up spawned objects tracked by this tile
            // HISMC doodads are destroyed automatically with the tile actor
            if (!Tile->bUsesInstancedDoodads)
            {
                for (auto& DoodadPair : Tile->SpawnedDoodads)
                {
                    if (DoodadPair.Value)
                    {
                        FWowWorldCollision::DestroyChildren(DoodadPair.Value);
                        DoodadPair.Value->DestroyComponent();
                        --ActiveDoodadCount;
                    }
                    SpawnedDoodadIds.Remove(DoodadPair.Key);
                }
            }
            for (auto& WmoPair : Tile->SpawnedWmos)
            {
                if (WmoPair.Value)
                {
                    const auto* Area=WmoPair.Value->FindComponentByClass<UWowWmoAreaComponent>(); ActiveWmoGroupCount=FMath::Max(0,ActiveWmoGroupCount-(Area?Area->Groups.Num():1));
                    WmoPair.Value->Destroy();
                }
                SpawnedWmoIds.Remove(WmoPair.Key);
            }

            Tile->Destroy();
        }
        LoadedTiles.Remove(Key);
    }
}

void AWowWorldManager::UpdateWdlStreaming(const FIntPoint& CameraTile)
{
    if (!WdlData || !WdlData->bIsValid) return;

    // Load WDL tiles in range (beyond LOD 0 radius, up to WdlRadius).
    // Throttle to 5 per call to avoid spawning 500+ tiles in one frame.
    PendingWdlTiles.RemoveAll([&](const FIntPoint& P)
    {
        const bool Gone=GetTileDistance(CameraTile,P.X,P.Y)>WdlRadius || IsTileLoaded(P.X,P.Y) || IsTilePending(P.X,P.Y) || Lod1Tiles.Contains(TileKey(P.X,P.Y));
        if(Gone) PendingWdlKeys.Remove(TileKey(P.X,P.Y)); return Gone;
    });
    for (int32 DX = -WdlRadius; DX <= WdlRadius; ++DX)
    {
        for (int32 DY = -WdlRadius; DY <= WdlRadius; ++DY)
        {
            int32 TX = CameraTile.X + DX;
            int32 TY = CameraTile.Y + DY;
            if (TX < 0 || TX >= 64 || TY < 0 || TY >= 64) continue;

            // Skip tiles that have full-detail ADT loaded, pending, or LOD 1
            if (IsTileLoaded(TX, TY) || IsTilePending(TX, TY)) continue;
            if (Lod1Tiles.Contains(TileKey(TX, TY))) continue;

            // Skip tiles already loaded as WDL
            int64 Key = TileKey(TX, TY);
            if (WdlTiles.Contains(Key) || PendingWdlKeys.Contains(Key)) continue;

            // Must have WDL data for this tile
            if (!WdlData->HasTile(TX, TY)) continue;

            if(!PendingWdlKeys.Contains(Key)) {PendingWdlKeys.Add(Key); PendingWdlTiles.Add(FIntPoint(TX,TY));}
        }
    }

    // Unload WDL tiles beyond unload radius or that now have full ADT loaded
    TArray<int64> ToUnload;
    for (auto& Pair : WdlTiles)
    {
        int32 TX = (int32)(Pair.Key >> 32);
        int32 TY = (int32)(Pair.Key & 0xFFFFFFFF);
        int32 Dist = FMath::Max(FMath::Abs(TX - CameraTile.X), FMath::Abs(TY - CameraTile.Y));

        // Unload if too far or if full-detail tile is now loaded
        if (Dist > WdlUnloadRadius || IsTileLoaded(TX, TY))
        {
            ToUnload.Add(Pair.Key);
        }
    }
    for (int64 Key : ToUnload)
    {
        TObjectPtr<AActor>* Found = WdlTiles.Find(Key);
        if (Found && *Found)
        {
            // Release the UStaticMesh from root before destroying actor
            (*Found)->Destroy();
        }
        WdlTiles.Remove(Key);
    }
}

void AWowWorldManager::SpawnWdlTile(int32 TX, int32 TY,const FAdtData* Transition)
{
    FWowStreamingProfile Profile(TEXT("wdl"));
    if (!WdlData || !WdlData->HasTile(TX, TY)) return;

    const FWdlTileData& TileData = *WdlData->Tiles[TY][TX];

    // Build a 17x17 mesh from WDL heights
    TArray<FVector> Vertices;
    TArray<int32> Indices;
    TArray<FVector2D> UVs;

    Vertices.Reserve(17 * 17);
    UVs.Reserve(17 * 17);

    float StepSize = FWowCoordinate::TILE_SIZE / 16.0f;
    float TileNgX = TX * FWowCoordinate::TILE_SIZE;
    float TileNgZ = TY * FWowCoordinate::TILE_SIZE;

    for (int32 Row = 0; Row < 17; Row++)
    {
        for (int32 Col = 0; Col < 17; Col++)
        {
            float NgX = TileNgX + Col * StepSize;
            float NgZ = TileNgZ + Row * StepSize;
            float NgY = (float)TileData.Height17[Row][Col];
            Vertices.Add(FWowCoordinate::AdtToUE(NgX, NgY, NgZ));
            UVs.Add(FVector2D((float)Col / 16.0f, (float)Row / 16.0f));
        }
    }

    Indices.Reserve(16 * 16 * 6);
    for (int32 Row = 0; Row < 16; Row++)
    {
        for (int32 Col = 0; Col < 16; Col++)
        {
            if (TileData.IsHole(Col, Row)) continue;
            int32 TL = Row * 17 + Col;
            int32 TR = TL + 1;
            int32 BL = TL + 17;
            int32 BR = BL + 1;
            Indices.Add(TL); Indices.Add(BL); Indices.Add(TR);
            Indices.Add(TR); Indices.Add(BL); Indices.Add(BR);
        }
    }

    // Append transition strip geometry into the same vertex/index arrays
    int32 TransitionSectionCount = 0;
    const uint8 TransitionEdges = DetermineWdlTransitionEdges(WdtData.Get(), LastCameraTile, LoadRadius, Lod1Radius, TX, TY);
    if (TransitionEdges != 0)
    {
        if (Transition && Transition->bIsValid)
        {
            const auto& TransitionAdtData=*Transition;
            TArray<float> EdgeHeights;
            if ((TransitionEdges & WdlTransition_North) != 0)
            {
                BuildNorthEdgeHeights(TransitionAdtData, EdgeHeights);
                BuildWdlTransitionGeometry(TileData, TX, TY, WdlTransition_North, EdgeHeights, Vertices, Indices, UVs);
                TransitionSectionCount++;
            }
            if ((TransitionEdges & WdlTransition_South) != 0)
            {
                BuildSouthEdgeHeights(TransitionAdtData, EdgeHeights);
                BuildWdlTransitionGeometry(TileData, TX, TY, WdlTransition_South, EdgeHeights, Vertices, Indices, UVs);
                TransitionSectionCount++;
            }
            if ((TransitionEdges & WdlTransition_West) != 0)
            {
                BuildWestEdgeHeights(TransitionAdtData, EdgeHeights);
                BuildWdlTransitionGeometry(TileData, TX, TY, WdlTransition_West, EdgeHeights, Vertices, Indices, UVs);
                TransitionSectionCount++;
            }
            if ((TransitionEdges & WdlTransition_East) != 0)
            {
                BuildEastEdgeHeights(TransitionAdtData, EdgeHeights);
                BuildWdlTransitionGeometry(TileData, TX, TY, WdlTransition_East, EdgeHeights, Vertices, Indices, UVs);
                TransitionSectionCount++;
            }
        }
    }

    if (Indices.Num() == 0) return;

    // Compute normals
    TArray<FVector> Normals;
    Normals.SetNumZeroed(Vertices.Num());
    for (int32 i = 0; i < Indices.Num(); i += 3)
    {
        const FVector& V0 = Vertices[Indices[i]];
        const FVector& V1 = Vertices[Indices[i + 1]];
        const FVector& V2 = Vertices[Indices[i + 2]];
        FVector FaceNormal = FVector::CrossProduct(V1 - V0, V2 - V0).GetSafeNormal();
        Normals[Indices[i]] += FaceNormal;
        Normals[Indices[i + 1]] += FaceNormal;
        Normals[Indices[i + 2]] += FaceNormal;
    }
    for (FVector& N : Normals) N = N.GetSafeNormal();

    UStaticMesh* SM=NewObject<UStaticMesh>();

    // Simple green-brown material for distant terrain
    UMaterial* DistantBase = LoadObject<UMaterial>(nullptr, TEXT("/Game/Materials/M_WowDistantTerrain"));
    UMaterialInstanceDynamic* Mat = DistantBase ? UMaterialInstanceDynamic::Create(DistantBase, SM) : nullptr;
    if (Mat)
    {
        Mat->SetVectorParameterValue(TEXT("BaseColor"), FLinearColor(0.3f, 0.4f, 0.2f, 1.0f));
    }
    FWowRuntimeStaticMesh::Initialize(SM,FWowRuntimeStaticMesh::PrepareSurface(Vertices,Normals,UVs,Indices),TArray<UMaterialInterface*>{Mat});

    // Spawn actor with UStaticMeshComponent
    FActorSpawnParameters SpawnParams;
    SpawnParams.Name = *FString::Printf(TEXT("WdlTile_%d_%d"), TX, TY);
    SpawnParams.NameMode = FActorSpawnParameters::ESpawnActorNameMode::Requested;
    AActor* WdlActor = GetWorld()->SpawnActor<AActor>(AActor::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, SpawnParams);
    if (!WdlActor) { return; }

    UStaticMeshComponent* MeshComp = NewObject<UStaticMeshComponent>(WdlActor, TEXT("WdlMesh"));
    MeshComp->SetStaticMesh(SM);
    MeshComp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    MeshComp->SetCastShadow(false);
    MeshComp->RegisterComponent();
    WdlActor->SetRootComponent(MeshComp);

    WdlTiles.Add(TileKey(TX, TY), WdlActor);

    if (TransitionSectionCount > 0)
    {
        UE_LOG(LogWowWorld, Log, TEXT("Spawned WDL tile %d,%d with %d transition strips (%d verts, UStaticMesh)"), TX, TY, TransitionSectionCount, Vertices.Num());
    }
    else
    {
        UE_LOG(LogWowWorld, Verbose, TEXT("Spawned WDL tile %d,%d (%d verts, UStaticMesh)"), TX, TY, Vertices.Num());
    }
}

void AWowWorldManager::UpdateLod1Streaming(const FIntPoint& CameraTile)
{
    if (!WdtData || !WdtData->bIsValid || !MpqManager) return;

    // Load LOD 1 tiles in mid-range (beyond full-detail, within Lod1Radius).
    // Spawn up to 4 LOD1 tiles per tick for faster loading
    for (int32 DX = -Lod1Radius; DX <= Lod1Radius; ++DX)
    {
        for (int32 DY = -Lod1Radius; DY <= Lod1Radius; ++DY)
        {
            int32 Dist = FMath::Max(FMath::Abs(DX), FMath::Abs(DY));
            // Only LOD 1 range: beyond LoadRadius, within Lod1Radius
            if (Dist <= LoadRadius) continue;

            int32 TX = CameraTile.X + DX;
            int32 TY = CameraTile.Y + DY;
            if (TX < 0 || TX >= 64 || TY < 0 || TY >= 64) continue;
            if (!WdtData->TileExists[TX][TY]) continue;

            // Skip if full ADT loaded or pending
            if (IsTileLoaded(TX, TY) || IsTilePending(TX, TY)) continue;

            int64 Key = TileKey(TX, TY);
            if (Lod1Tiles.Contains(Key) || PendingLod1Keys.Contains(Key)) continue;

            if(!PendingLod1Keys.Contains(Key))
            {
                PendingLod1Keys.Add(Key); FPendingTileLoad Pending; Pending.TX=TX; Pending.TY=TY; Pending.Generation=MapGeneration; Pending.Lod1=true; PendingLoads.Add(MoveTemp(Pending));
            }
        }
    }

    // Unload LOD 1 tiles that are too far or superseded by full ADT
    TArray<int64> ToUnload;
    for (auto& Pair : Lod1Tiles)
    {
        int32 TX = (int32)(Pair.Key >> 32);
        int32 TY = (int32)(Pair.Key & 0xFFFFFFFF);
        int32 Dist = FMath::Max(FMath::Abs(TX - CameraTile.X), FMath::Abs(TY - CameraTile.Y));

        if (Dist > Lod1Radius + 1 || IsTileLoaded(TX, TY))
        {
            ToUnload.Add(Pair.Key);
        }
    }
    for (int64 Key : ToUnload)
    {
        TObjectPtr<AActor>* Found = Lod1Tiles.Find(Key);
        if (Found && *Found) (*Found)->Destroy();
        Lod1Tiles.Remove(Key);
    }
}

void AWowWorldManager::SpawnLod1Tile(int32 TX,int32 TY,const FAdtData& AdtData,TSharedPtr<FWowTerrainGeometry> Prepared)
{
    FWowStreamingProfile Profile(TEXT("lod1"));
    if(!Prepared || Lod1Tiles.Contains(TileKey(TX,TY))) return;

    FActorSpawnParameters SpawnParams;
    SpawnParams.Name = *FString::Printf(TEXT("Lod1Tile_%d_%d"), TX, TY);
    SpawnParams.NameMode = FActorSpawnParameters::ESpawnActorNameMode::Requested;
    AActor* Lod1Actor = GetWorld()->SpawnActor<AActor>(AActor::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, SpawnParams);
    if (!Lod1Actor) return;

    USceneComponent* Root = NewObject<USceneComponent>(Lod1Actor, TEXT("Root"));
    Lod1Actor->SetRootComponent(Root);
    Root->RegisterComponent();
    // The base actor has no root at spawn time. The prepared mesh uses
    // tile-local X/Y, so place the new root before registering that mesh.
    Lod1Actor->SetActorLocation(FWowCoordinate::TileToWorld(TX, TY));

    TArray<UMaterialInterface*> SectionMaterials;
    UMaterial* BaseMat=FWowTerrainMaterial::GetBaseMaterial();
    const int32 TotalChunks=Prepared->Chunks;
    for(int32 Representative:Prepared->Representatives)
    {
        const auto& Chunk=AdtData.Chunks[Representative];
        const int32 BaseTexture=Chunk.TextureIndices.IsEmpty()?INDEX_NONE:Chunk.TextureIndices[0];
        // One MID per unique base texture
        UMaterialInstanceDynamic* MID = nullptr;
        if (BaseMat && BaseTexture >= 0 && AdtData.TexturePaths.IsValidIndex(BaseTexture))
        {
            UTexture2D* Tex = FWowTerrainMaterial::LoadBlpTexture(
                AdtData.TexturePaths[BaseTexture], MpqManager.Get(), AssetCache.Get());
            if (Tex)
            {
                MID = UMaterialInstanceDynamic::Create(BaseMat, Lod1Actor);
                MID->SetTextureParameterValue(FName(TEXT("Layer0Texture")), Tex);
            }
        }
        SectionMaterials.Add(MID ? MID : (UMaterialInterface*)LoadObject<UMaterial>(
            nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial")));
    }

    if (TotalChunks > 0)
    {
        UStaticMesh* SM = NewObject<UStaticMesh>();
        FWowRuntimeStaticMesh::Initialize(SM,MoveTemp(Prepared->RenderData),SectionMaterials);

        UStaticMeshComponent* MeshComp = NewObject<UStaticMeshComponent>(Lod1Actor, TEXT("Lod1Mesh"));
        MeshComp->SetStaticMesh(SM);
        MeshComp->SetupAttachment(Root);
        MeshComp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        for (int32 s = 0; s < SectionMaterials.Num(); ++s)
        {
            MeshComp->SetMaterial(s, SectionMaterials[s]);
        }
        MeshComp->RegisterComponent();
        MeshComp->SetCastShadow(false);
    }

    Lod1Tiles.Add(TileKey(TX, TY), Lod1Actor);
    UE_LOG(LogWowWorld, Log, TEXT("Spawned LOD 1 tile %d,%d (%d chunks, %d materials)"), TX, TY, TotalChunks, SectionMaterials.Num());
}

TOptional<double> AWowWorldManager::GetOutdoorLiquidSurfaceZ(const FVector& Position) const
{
    const auto Tile = FWowCoordinate::WorldToTile(Position);
    const auto* Found = LoadedTiles.Find(TileKey(Tile.X, Tile.Y));
    return Found && IsValid(*Found) ? (*Found)->GetOutdoorLiquidSurfaceZ(Position) : TOptional<double>();
}

void AWowWorldManager::TrackWmoLiquid(UWowWmoAreaComponent& Area)
{
    LiquidWmos.RemoveAllSwap([](const auto& Entry) { return !Entry.IsValid(); });
    LiquidWmos.AddUnique(&Area);
}

TOptional<FWowLiquidSurface> AWowWorldManager::FindLiquidSurface(const FVector& Position, bool bSubmerged) const
{
    const auto ClearColumn = [&](double SurfaceZ)
    {
        FCollisionQueryParams Query(SCENE_QUERY_STAT(WowCameraLiquid), true);
        Query.AddIgnoredActor(UGameplayStatics::GetPlayerPawn(this, 0));
        return !bSubmerged || !GetWorld()->LineTraceTestByChannel(Position,
            FVector(Position.X, Position.Y, SurfaceZ), ECC_Camera, Query);
    };

    TOptional<FWowLiquidSurface> NearestWmo;
    for (const auto& Entry : LiquidWmos)
    {
        const auto* Area = Entry.Get();
        if (!Area || !Area->IsRegistered() || Area->GetOwner()->IsHidden()) continue;
        const auto Surface = Area->FindLiquidSurface(Position, bSubmerged);
        if (Surface && (!NearestWmo || FMath::Abs(Surface->Z - Position.Z) < FMath::Abs(NearestWmo->Z - Position.Z)) &&
            ClearColumn(Surface->Z)) NearestWmo = Surface;
    }
    if (NearestWmo) return NearestWmo;

    const auto Tile = FWowCoordinate::WorldToTile(Position);
    const auto* Found = LoadedTiles.Find(TileKey(Tile.X, Tile.Y));
    if (!Found || !IsValid(*Found)) return {};
    const auto Surface = (*Found)->FindLiquidSurface(Position, bSubmerged);
    return Surface && ClearColumn(Surface->Z) ? Surface : TOptional<FWowLiquidSurface>();
}

TOptional<double> AWowWorldManager::GetLiquidSurfaceZ(const FVector& Position) const
{
    const auto Surface = FindLiquidSurface(Position);
    return Surface ? TOptional<double>(Surface->Z) : TOptional<double>();
}

uint32 AWowWorldManager::GetAreaAt(const FVector& Position) const
{
    for(const auto& Map:FDbcStore::Get().Maps().GetAll()) if(Map.InternalName.Equals(MapName,ESearchCase::IgnoreCase))
    {const auto Location=UWowWmoAreaComponent::Locate(GetWorld(),Position,Map.ID); if(Location.AreaId) return Location.AreaId; break;}
    const auto Tile=FWowCoordinate::WorldToTile(Position),Chunk=FWowCoordinate::WorldToChunk(Position);
    const auto* Found=LoadedTiles.Find(TileKey(Tile.X,Tile.Y));
    if(!Found || !IsValid(*Found)) return 0;
    const int32 Index=Chunk.Y*16+Chunk.X;
    return (*Found)->ChunkAreaIds.IsValidIndex(Index)?(*Found)->ChunkAreaIds[Index]:0;
}

void AWowWorldManager::UpdateZoneAudio()
{
    APlayerController* PC = UGameplayStatics::GetPlayerController(this, 0);
    if (!PC) return;

    FVector CamLoc;
    FRotator CamRot;
    PC->GetPlayerViewPoint(CamLoc, CamRot);

    const uint32 AreaId=GetAreaAt(StreamingPosition(CamLoc));
    if (AreaId == 0 || AreaId == CurrentAudioAreaId) return;

    CurrentAudioAreaId = AreaId;

    // Look up the zone (parent area) from AreaTable.dbc
    const FAreaTableDbcEntry* AreaEntry = FDbcStore::Get().AreaTable().GetById(AreaId);
    uint32 ZoneId = AreaEntry ? AreaEntry->ParentAreaID : 0;
    if (ZoneId == 0) ZoneId = AreaId; // Top-level zone

    // Find audio manager and notify zone change
    TArray<AActor*> Found;
    UGameplayStatics::GetAllActorsOfClass(GetWorld(), AWowAudioManager::StaticClass(), Found);
    if (Found.Num() > 0)
    {
        AWowAudioManager* AudioMgr = Cast<AWowAudioManager>(Found[0]);
        if (AudioMgr)
        {
            AudioMgr->SetCurrentZone(ZoneId, AreaId);
        }
    }
}

bool AWowWorldManager::UpdateObjectStreaming()
{
    if(!bStreamingEnabled) return false;
    if(WdtData && (WdtData->Flags&1)) return false;
    const double Now=FPlatformTime::Seconds(); if(!ObjectScanPending && Now<NextObjectScan) return false;
    APlayerController* PC = UGameplayStatics::GetPlayerController(this, 0);
    if (!PC) return false;

    FVector CamLoc;
    FRotator CamRot;
    PC->GetPlayerViewPoint(CamLoc, CamRot);
    CamLoc=StreamingPosition(CamLoc);

    const float DoodadRadiusSq = DoodadRadius * DoodadRadius;
    const float DoodadDespawnRadiusSq = (DoodadRadius * 1.2f) * (DoodadRadius * 1.2f);
    const float WmoRadiusSq = WmoRadius * WmoRadius;
    const float WmoDespawnRadiusSq = (WmoRadius * 1.2f) * (WmoRadius * 1.2f);
    int32 WmosStarted=0,DoodadsStarted=0; PendingObjectGroups=0;
#if !UE_BUILD_SHIPPING
    bool bDeferredFailedWmoRetry = false;
    if (bTrackSkyWmoRequests) SkyWmosWaitingToStart.Reset();
#endif

    // Debug: log once per second
    static int32 DebugCounter = 0;
    bool bDebugLog = (DebugCounter++ % 2 == 0); // every other tick (1 second at 0.5s tick)
    if (bDebugLog && UE_LOG_ACTIVE(LogWowWorld,Verbose))
    {
        int32 TotalDoodads = 0, TotalWmos = 0;
        for (auto& TP : LoadedTiles)
        {
            if (TP.Value) { TotalDoodads += TP.Value->DoodadPlacements.Num(); TotalWmos += TP.Value->WmoPlacements.Num(); }
        }
        UE_LOG(LogWowWorld, Verbose, TEXT("ObjectStreaming: cam=%s, %d tiles, %d total doodads, %d total wmos, active: %d doodads, %d wmo groups"),
            *CamLoc.ToString(), LoadedTiles.Num(), TotalDoodads, TotalWmos, ActiveDoodadCount, ActiveWmoGroupCount);
    }

    // Iterate all loaded tiles
    for (auto& TilePair : LoadedTiles)
    {
        AWowTerrainTile* Tile = TilePair.Value;
        if (!Tile || !Tile->CachedMpq) continue;

        // --- DOODADS: Skip per-instance streaming if tile uses HISMC instancing ---
        // HISMC handles culling automatically via built-in LOD and cull distances
        if (!Tile->bUsesInstancedDoodads)
        {
            // Legacy per-instance doodad streaming (fallback)
            // --- DOODADS: despawn out-of-range ---
            {
                TArray<uint32> ToDespawn;
                for (auto& Pair : Tile->SpawnedDoodads)
                {
                    if (!Pair.Value) { ToDespawn.Add(Pair.Key); continue; }
                    float DistSq = FVector::DistSquared(CamLoc, Pair.Value->GetComponentLocation());
                    if (DistSq > DoodadDespawnRadiusSq)
                    {
                        ToDespawn.Add(Pair.Key);
                    }
                }
                for (uint32 Id : ToDespawn)
                {
                    TObjectPtr<UStaticMeshComponent>* Comp = Tile->SpawnedDoodads.Find(Id);
                    if (Comp && *Comp)
                    {
                        FWowWorldCollision::DestroyChildren(*Comp);
                        (*Comp)->DestroyComponent();
                        --ActiveDoodadCount;
                    }
                    Tile->SpawnedDoodads.Remove(Id);
                    SpawnedDoodadIds.Remove(Id);
                }
            }

            // --- DOODADS: spawn in-range ---
            for (const FAdtDoodadPlacement& Placement : Tile->DoodadPlacements)
            {
                if (ActiveDoodadCount >= MaxActiveDoodads) break;

                // Already spawned globally (could be on this tile or another)
                if (SpawnedDoodadIds.Contains(Placement.UniqueId)) continue;

                // Resolve path
                if (Placement.NameIndex < 0 || Placement.NameIndex >= Tile->DoodadPaths.Num()) continue;
                const FString& M2Path = Tile->DoodadPaths[Placement.NameIndex];
                if (M2Path.IsEmpty()) continue;

                // Distance check: convert MDDF to ADT space then UE (matches terrain)
                FVector UEPos = FWowCoordinate::AdtToUE(
                    Placement.Position.X,
                    Placement.Position.Y,
                    Placement.Position.Z);
                float DistSq = FVector::DistSquared(CamLoc, UEPos);
                if (DistSq > DoodadRadiusSq) continue;
                if(DoodadsStarted>=2) continue;

                // Spawn it
                UStaticMeshComponent* Comp = FWowDoodadManager::SpawnSingleDoodad(
                    Tile, Placement, M2Path, Tile->CachedMpq, Tile->CachedCache);
                if (Comp)
                {
                    Tile->SpawnedDoodads.Add(Placement.UniqueId, Comp);
                    SpawnedDoodadIds.Add(Placement.UniqueId);
                    ++ActiveDoodadCount;
                    ++DoodadsStarted;
                }
            }
        }

        // --- WMOs: despawn out-of-range ---
        {
            TArray<uint32> ToDespawn;
            for (auto& Pair : Tile->SpawnedWmos)
            {
                if (!Pair.Value) { ToDespawn.Add(Pair.Key); continue; }
                float DistSq = FVector::DistSquared(CamLoc, Pair.Value->GetActorLocation());
                if (DistSq > WmoDespawnRadiusSq)
                {
                    ToDespawn.Add(Pair.Key);
                }
            }
            for (uint32 Id : ToDespawn)
            {
                TObjectPtr<AActor>* Act = Tile->SpawnedWmos.Find(Id);
                if (Act && *Act)
                {
                    const auto* Area=(*Act)->FindComponentByClass<UWowWmoAreaComponent>(); ActiveWmoGroupCount=FMath::Max(0,ActiveWmoGroupCount-(Area?Area->Groups.Num():1));
                    (*Act)->Destroy();
                }
                Tile->SpawnedWmos.Remove(Id);
                SpawnedWmoIds.Remove(Id);
            }
        }

        // --- WMOs: spawn in-range ---
        for (const FAdtWmoPlacement& Placement : Tile->WmoPlacements)
        {
            if (ActiveWmoGroupCount >= MaxActiveWmoGroups) break;

            // MODF bit 0 is a destructible proxy (CMapChunk::CreateRefs).
            // The game object owns the active display, including collision.
            // Streaming the intact building here as well would occlude the
            // server object and leave a solid copy behind after destruction.
            if (Placement.Flags & 0x1) continue;

            // Already spawned globally
            if (SpawnedWmoIds.Contains(Placement.UniqueId)) continue;

            // Resolve path
            if (Placement.NameIndex < 0 || Placement.NameIndex >= Tile->WmoPaths.Num()) continue;
            const FString& WmoPath = Tile->WmoPaths[Placement.NameIndex];
            if (WmoPath.IsEmpty()) continue;

            // Distance check: convert MODF to ADT space then UE (matches terrain)
            FVector UEPos = FWowCoordinate::AdtToUE(
                Placement.Position.X,
                Placement.Position.Y,
                Placement.Position.Z);
            float DistSq = FVector::DistSquared(CamLoc, UEPos);
            if (DistSq > WmoRadiusSq) continue;

            // Large cities use the same renderer in a bounded, incremental job.
            const FString CountKey=WmoPath.ToLower();
            const uint32* Known=WmoGroupCounts.Find(CountKey);
            if(Known && (*Known==0 || ActiveWmoGroupCount+int32(*Known)>MaxActiveWmoGroups)) continue;
#if !UE_BUILD_SHIPPING
            if (bTrackSkyWmoRequests)
            {
                const auto* Retry = SkyWmoStartsToRetry.Find(CountKey);
                if (Retry && Retry->Contains(Placement.UniqueId))
                {
                    bDeferredFailedWmoRetry = true;
                    continue;
                }
            }
#endif
            // Budget root reads too: querying every remaining root here used
            // to bypass the one-object-start limit on the first scan.
            if (WmosStarted >= 1)
            {
                PendingObjectGroups += Known ? int32(*Known) : 1;
#if !UE_BUILD_SHIPPING
                // This placement is still eligible even if the earlier attempt failed.
                if (bTrackSkyWmoRequests) SkyWmosWaitingToStart.Add(Placement.UniqueId);
#endif
                continue;
            }
            ++WmosStarted;
            if(!WmoGroupCounts.Contains(CountKey)) WmoGroupCounts.Add(CountKey,FWowWmoRenderer::GetWmoGroupCount(WmoPath,Tile->CachedMpq));
            const uint32 GroupCount=WmoGroupCounts[CountKey];
            if (GroupCount == 0) continue;
            // Check if adding this WMO would exceed the group limit
            if (ActiveWmoGroupCount + (int32)GroupCount > MaxActiveWmoGroups) continue;

            // Spawn it
            AActor* WmoActor=nullptr;
            // Always enqueue, including single-group walls/houses. Older map
            // instances serialize the previous cutoff and must not bypass workers.
            TArray<uint8> Bytes;
            if (Tile->CachedMpq->ReadFile(WmoPath, Bytes))
            {
                TSharedPtr<FWmoRootData, ESPMode::ThreadSafe> Root = MakeShared<FWmoRootData, ESPMode::ThreadSafe>(FWmoParser::ParseRoot(Bytes));
                if (Root->bIsValid && Root->NumGroups == GroupCount && GroupCount <= 4096)
                {
                    WmoActor = FWowWmoRenderer::SpawnWmo(GetWorld(), WmoPath, Placement, Tile->CachedMpq, Tile->CachedCache, nullptr, Root.Get(), 0, 0);
                    if (WmoActor)
                    {
                        const FVector P=WmoActor->GetActorTransform().InverseTransformPosition(CamLoc)/FWowCoordinate::SCALE;
                        FPendingWmoLoad Job; Job.Actor=WmoActor; Job.Path=WmoPath; Job.Placement=Placement; Job.Root=Root; Job.Mpq=Tile->CachedMpq; Job.Cache=Tile->CachedCache;
                        Job.Order=FWowWmoRenderer::GroupLoadOrder(*Root,FVector(P.Y,P.X,P.Z)); PendingWmoLoads.Add(MoveTemp(Job));
                        UE_LOG(LogWowWorld,Log,TEXT("Streaming large WMO %s (%u groups)"),*WmoPath,GroupCount);
                    }
                }
            }
            if (!WmoActor)
            {
#if !UE_BUILD_SHIPPING
                if (bTrackSkyWmoRequests) SkyWmoStartsToRetry.FindOrAdd(CountKey).Add(Placement.UniqueId);
#endif
                continue;
            }
            WmoActor->AttachToActor(Tile, FAttachmentTransformRules::KeepWorldTransform);
            Tile->SpawnedWmos.Add(Placement.UniqueId, WmoActor);
            SpawnedWmoIds.Add(Placement.UniqueId);
            ActiveWmoGroupCount += (int32)GroupCount;
        }
#if !UE_BUILD_SHIPPING
        if (bTrackSkyWmoRequests) Tile->bSkyObjectScanComplete = true;
#endif
    }
#if !UE_BUILD_SHIPPING
    if (bTrackSkyWmoRequests)
    {
        SkyObjectScanFocus = CamLoc;
        // Failed starts yield until the round has no other attempts to make.
        if (bDeferredFailedWmoRetry && WmosStarted == 0) SkyWmoStartsToRetry.Reset();
    }
#endif
    InitialObjectTiles=PendingObjectGroups?0:InitialTilesLoaded;
    ObjectScanPending=PendingObjectGroups>0; NextObjectScan=Now+.1;
    return WmosStarted>0 || DoodadsStarted>0;
}

void AWowWorldManager::CancelGameObjectWmoReplacement(const AActor* Previous)
{
    for (auto& Job : PendingWmoLoads)
    {
        if (Job.Replaces.Get() != Previous || !Job.ActivateReplacement) continue;
        if (auto* Actor = Job.Actor.Get()) Actor->Destroy();
        Job.Actor.Reset();
    }
}

AActor* AWowWorldManager::StreamGameObjectWmo(const FString& Path, const FTransform& Transform,
    AActor* Replaces, FName ReplacementDisplay, TFunction<bool(AActor&)> ActivateReplacement)
{
    if (Replaces)
    {
        for (auto& Job : PendingWmoLoads)
        {
            if (Job.Replaces.Get() != Replaces || Job.ReplacementDisplay != ReplacementDisplay || !Job.Actor.IsValid()) continue;
            Job.Actor->SetActorTransform(Transform);
            Job.ActivateReplacement = MoveTemp(ActivateReplacement);
            return Job.Actor.Get();
        }
        CancelGameObjectWmoReplacement(Replaces);
    }
    TArray<uint8> Bytes;
    if (!MpqManager || !AssetCache || !MpqManager->ReadFile(Path, Bytes)) return nullptr;
    TSharedPtr<FWmoRootData> Root = MakeShared<FWmoRootData, ESPMode::ThreadSafe>(FWmoParser::ParseRoot(Bytes));
    if (!Root->bIsValid || !Root->NumGroups || Root->NumGroups > 4096) return nullptr;

    auto* Actor = FWowWmoRenderer::SpawnWmo(GetWorld(), Path, FAdtWmoPlacement{}, MpqManager.Get(),
        AssetCache.Get(), nullptr, Root.Get(), 0, 0, nullptr, &Transform, true);
    if (!Actor) return nullptr;
    if (Replaces)
    {
        Actor->SetActorHiddenInGame(true);
        Actor->SetActorEnableCollision(false);
    }

    const FVector Local = Transform.InverseTransformPosition(GetStreamingFocus()) / FWowCoordinate::SCALE;
    FPendingWmoLoad Job;
    Job.Actor = Actor;
    Job.Replaces = Replaces;
    Job.ReplacementDisplay = ReplacementDisplay;
    Job.ActivateReplacement = MoveTemp(ActivateReplacement);
    Job.Path = Path;
    Job.Root = MoveTemp(Root);
    Job.Mpq = MpqManager.Get();
    Job.Cache = AssetCache.Get();
    Job.Order = FWowWmoRenderer::GroupLoadOrder(*Job.Root, FVector(Local.Y, Local.X, Local.Z));
    PendingWmoLoads.Add(MoveTemp(Job));
    return Actor;
}

bool AWowWorldManager::LoadGlobalWmo(const FVector& Position)
{
    if(IsValid(GlobalWmo)) return true;
    if(!WdtData || !WdtData->bIsValid || !(WdtData->Flags&1) || !WdtData->bHasGlobalWmoPlacement || !MpqManager || !AssetCache) return false;
    TArray<uint8> Bytes; if(!MpqManager->ReadFile(WdtData->GlobalWmoPath,Bytes)) return false;
    TSharedPtr<FWmoRootData,ESPMode::ThreadSafe> Root=MakeShared<FWmoRootData,ESPMode::ThreadSafe>(FWmoParser::ParseRoot(Bytes)); if(!Root->bIsValid || !Root->NumGroups || Root->NumGroups>4096) return false;
    auto Placement=WdtData->GlobalWmoPlacement; Placement.Position=FWowCoordinate::WdtWmoToAdt(Placement.Position);
    GlobalWmo=FWowWmoRenderer::SpawnWmo(GetWorld(),WdtData->GlobalWmoPath,Placement,MpqManager.Get(),AssetCache.Get(),nullptr,Root.Get(),0,0);
    if(!GlobalWmo) return false; GlobalWmo->AttachToActor(this,FAttachmentTransformRules::KeepWorldTransform);
    const FVector P=GlobalWmo->GetActorTransform().InverseTransformPosition(Position)/FWowCoordinate::SCALE;
    FPendingWmoLoad Job; Job.Actor=GlobalWmo; Job.Path=WdtData->GlobalWmoPath; Job.Placement=Placement; Job.Root=Root; Job.Mpq=MpqManager.Get(); Job.Cache=AssetCache.Get(); Job.Order=FWowWmoRenderer::GroupLoadOrder(*Root,FVector(P.Y,P.X,P.Z)); PendingWmoLoads.Add(MoveTemp(Job));
    ActiveWmoGroupCount=Root->NumGroups; UE_LOG(LogWowWorld,Log,TEXT("Streaming global WMO %s (%u groups)"),*WdtData->GlobalWmoPath,Root->NumGroups); return true;
}
void AWowWorldManager::RetireWmoReads(FPendingWmoLoad& Job)
{
    for (auto& Read : Job.GroupReads) RetiredWmoReads.Add(MoveTemp(Read));
    Job.GroupReads.Reset();
}

void AWowWorldManager::StartPendingWmoReads()
{
    RetiredWmoReads.RemoveAll([](const auto& Read) { return Read.IsReady(); });
    int32 Slots = GetPreparedTileCount();
    const FVector Focus = GetStreamingFocus();
    while (Slots < MaxPreparedStreamingJobs)
    {
        FPendingWmoLoad* FirstRead = nullptr;
        FPendingWmoLoad* ReadAhead = nullptr;
        double FirstDistance = MAX_dbl;
        double AheadDistance = MAX_dbl;
        for (auto& Job : PendingWmoLoads)
        {
            const auto* Actor = Job.Actor.Get();
            if (!Actor || Actor->IsActorBeingDestroyed() || !Job.Root || Job.Next + Job.GroupReads.Num() >= Job.Order.Num()) continue;

            const double Distance = FVector::DistSquared(Actor->GetActorLocation(), Focus);
            if (Job.GroupReads.IsEmpty())
            {
                if (Distance >= FirstDistance) continue;
                FirstRead = &Job;
                FirstDistance = Distance;
            }
            else if (Distance < AheadDistance)
            {
                ReadAhead = &Job;
                AheadDistance = Distance;
            }
        }

        // Terrain requests run first. Give each building its next group before
        // using spare slots for read-ahead, and keep one slot for new requests.
        FPendingWmoLoad* Job = FirstRead;
        if (!Job && Slots < MaxPreparedStreamingJobs - 1) Job = ReadAhead;
        if (!Job) break;

        const auto Root = Job->Root;
        const auto Path = Job->Path;
        auto* Mpq = Job->Mpq;
        const int32 Group = Job->Order[Job->Next + Job->GroupReads.Num()];
        Job->GroupReads.Add(Async(EAsyncExecution::ThreadPool, [Root, Path, Mpq, Group]()
        {
            return FWowWmoRenderer::PrepareGroup(Mpq, Path, *Root, Group);
        }));
        ++Slots;
        if (FWowStreamingProfile::IsEnabled())
        {
            if (Job->FirstReadAt == 0) Job->FirstReadAt = FPlatformTime::Seconds();
            Job->PeakGroupReads = FMath::Max(Job->PeakGroupReads, Job->GroupReads.Num());
        }
    }
}
bool AWowWorldManager::UpdatePendingWmoLoads()
{
    FWowStreamingProfile Profile(TEXT("wmoJob"));
    for (auto& Job : PendingWmoLoads)
    {
        if (Job.ActivateReplacement && (!Job.Replaces.IsValid() || Job.Replaces->IsActorBeingDestroyed()))
        {
            if (auto* Actor = Job.Actor.Get()) Actor->Destroy();
            Job.Actor.Reset();
        }
        if (!Job.Actor.IsValid() || Job.Actor->IsActorBeingDestroyed() || Job.Next >= Job.Order.Num())
            RetireWmoReads(Job);
    }
    PendingWmoLoads.RemoveAll([](const auto& Job)
    {
        return !Job.Actor.IsValid() || Job.Actor->IsActorBeingDestroyed()
            || (!Job.ActivateReplacement && Job.Next >= Job.Order.Num());
    });
    for (int32 Index = 0; Index < PendingWmoLoads.Num(); ++Index)
    {
        auto& Job = PendingWmoLoads[Index];
        if (!Job.ActivateReplacement || Job.Next < Job.Order.Num()) continue;
        auto* Actor = Job.Actor.Get();
        const auto* Area = Actor->FindComponentByClass<UWowWmoAreaComponent>();
        const bool bPhysicsReady = Area && !Area->Groups.ContainsByPredicate([](const auto& Group)
        {
            auto* Collision = Cast<UProceduralMeshComponent>(Group.Collision.Get());
            if (!Collision) return false;
            const auto* Body = Collision->GetBodySetup();
            return !Body || Body->TriMeshGeometries.IsEmpty();
        });
        if (!bPhysicsReady && FPlatformTime::Seconds() < Job.ReplacementCollisionDeadline) continue;
        if (!bPhysicsReady)
            UE_LOG(LogWowWorld, Warning, TEXT("Game object WMO replacement %s did not finish cooking collision"), *Job.Path);
        if (!bPhysicsReady || !Job.ActivateReplacement(*Actor)) Actor->Destroy();
        PendingWmoLoads.RemoveAt(Index);
        return true;
    }
    if(PendingWmoLoads.IsEmpty()) return false;
    const FVector Focus=GetStreamingFocus(); int32 Best=INDEX_NONE; double Distance=MAX_dbl;
    for(int32 I=0;I<PendingWmoLoads.Num();++I)
    {
        const auto& J=PendingWmoLoads[I]; if(J.GroupReads.IsEmpty() || !J.GroupReads[0].IsReady()) continue; const FVector Local=J.Actor->GetActorTransform().InverseTransformPosition(Focus)/FWowCoordinate::SCALE;
        const double D=J.Root?J.Root->BoundingBox.ComputeSquaredDistanceToPoint(FVector(Local.Y,Local.X,Local.Z)):0;
        if(D<Distance){Distance=D; Best=I;}
    }
    if(Best==INDEX_NONE) return false;
    auto& Job = PendingWmoLoads[Best];
    const int32 Group = Job.Order[Job.Next++];
    auto Prepared = Job.GroupReads[0].Get();
    Job.GroupReads.RemoveAt(0, EAllowShrinking::No);
    FWowWmoRenderer::SpawnWmo(GetWorld(),Job.Path,Job.Placement,Job.Mpq,Job.Cache,Job.Actor.Get(),Job.Root.Get(),Group,1,MoveTemp(Prepared));
    if (Job.FirstReadAt > 0)
    {
        if (Job.LastCommitFrame != GFrameCounter)
        {
            Job.LastCommitFrame = GFrameCounter;
            ++Job.CommitFrames;
        }
        if (Job.Next == Job.Order.Num())
            UE_LOG(LogWowWorld, Display, TEXT("StreamWmo path=%s groups=%d peakReads=%d commitFrames=%d ms=%.3f"),
                *Job.Path, Job.Next, Job.PeakGroupReads, Job.CommitFrames, (FPlatformTime::Seconds() - Job.FirstReadAt) * 1000.);
    }
    if (Job.ActivateReplacement)
    {
        auto* Actor = Job.Actor.Get();
        const FName ComponentName(*FString::Printf(TEXT("WmoGroup_%d"), Group));
        const auto* Mesh = FindObjectFast<UStaticMeshComponent>(Actor, ComponentName);
        if (!Mesh || !Mesh->IsRegistered() || !Mesh->GetStaticMesh())
        {
            UE_LOG(LogWowWorld, Warning, TEXT("Game object WMO replacement %s failed loading group %d"), *Job.Path, Group);
            Actor->Destroy();
            RetireWmoReads(Job);
            PendingWmoLoads.RemoveAt(Best);
            return true;
        }
        // The procedural bodies are cooked asynchronously after their components register.
        if (Job.Next >= Job.Order.Num()) Job.ReplacementCollisionDeadline = FPlatformTime::Seconds() + 10.0;
    }
    else if(Job.Next>=Job.Order.Num()) {UE_LOG(LogWowWorld,Log,TEXT("Large WMO streaming complete: %s"),*Job.Path); PendingWmoLoads.RemoveAt(Best);}
    return true;
}
void AWowWorldManager::SetupRuntimeVirtualTexture()
{
    if(TerrainRVT && RVTVolumeComponent) return;
    // Create the Runtime Virtual Texture object
    // Uses defaults: BaseColor_Normal_Specular, TileCount=8 (256), TileSize=2 (256px)
    TerrainRVT = NewObject<URuntimeVirtualTexture>(this, TEXT("TerrainRVT"));
    if (!TerrainRVT)
    {
        UE_LOG(LogWowWorld, Warning, TEXT("Failed to create Runtime Virtual Texture"));
        return;
    }

    // Create the RVT volume component that defines world bounds
    RVTVolumeComponent = NewObject<URuntimeVirtualTextureComponent>(this, TEXT("RVTVolume"));
    if (RVTVolumeComponent)
    {
        // The coverage volume follows the camera tile, including on world transfers.
        RVTVolumeComponent->SetMobility(EComponentMobility::Movable);
        RVTVolumeComponent->SetupAttachment(GetRootComponent());
        RVTVolumeComponent->RegisterComponent();
        RVTVolumeComponent->SetVirtualTexture(TerrainRVT);

        // Set initial bounds covering loaded terrain area
        // Scale defines the volume extents - RVT bounds come from CalcBounds using transform
        float TileSizeUE = FWowCoordinate::TILE_SIZE * 100.0f; // ADT units to UE cm
        float CoverageHalfSize = (LoadRadius + 1) * TileSizeUE;
        FVector TileCenter = FWowCoordinate::TileToWorld(DebugTileX, DebugTileY);

        RVTVolumeComponent->SetWorldLocation(TileCenter);
        RVTVolumeComponent->SetWorldScale3D(FVector(CoverageHalfSize * 2.0f, CoverageHalfSize * 2.0f, 100000.0f));

        UE_LOG(LogWowWorld, Log, TEXT("RVT volume at %s, coverage %.0f cm"), *TileCenter.ToString(), CoverageHalfSize);
    }

    UE_LOG(LogWowWorld, Log, TEXT("Runtime Virtual Texture created for terrain"));
}

void AWowWorldManager::UpdateRVTBounds(const FIntPoint& CameraTile)
{
    if (!RVTVolumeComponent) return;

    // Recenter RVT volume on the camera tile
    FVector TileCenter = FWowCoordinate::TileToWorld(CameraTile.X, CameraTile.Y);
    RVTVolumeComponent->SetWorldLocation(FVector(TileCenter.X, TileCenter.Y, 0.0f));
}
