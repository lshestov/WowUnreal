#include "WowWaterRenderer.h"
#include "WowOutdoorWaterSubsystem.h"
#include "WowRuntimeStaticMesh.h"
#include "WowWaterMaterial.h"
#include "Formats/AdtTypes.h"
#include "Formats/Dbc/DbcStore.h"
#include "Coord/WowCoordinate.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "StaticMeshResources.h"
#include "Materials/Material.h"

DEFINE_LOG_CATEGORY_STATIC(LogWowWater, Log, All);

TOptional<float> FWowWaterRenderer::SampleLayer(const FMH2OInstance& Layer, double CellX, double CellY)
{
    if (!(CellX >= Layer.XOffset && CellX < Layer.XOffset + Layer.Width && CellX < 8 &&
          CellY >= Layer.YOffset && CellY < Layer.YOffset + Layer.Height && CellY < 8)) return {};
    const int32 X = FMath::FloorToInt(CellX), Y = FMath::FloorToInt(CellY);
    if (!(Layer.ExistsBitmap & (uint64(1) << (Y * 8 + X)))) return {};
    if (Layer.Heights.IsEmpty()) return Layer.MinHeight;

    const int32 Stride = Layer.Width + 1;
    const int32 I = (Y - Layer.YOffset) * Stride + X - Layer.XOffset;
    if (!Layer.Heights.IsValidIndex(I + Stride + 1)) return {};
    const float U = CellX - X, V = CellY - Y;
    const float TL = Layer.Heights[I], TR = Layer.Heights[I + 1];
    const float BL = Layer.Heights[I + Stride], BR = Layer.Heights[I + Stride + 1];
    // Wrath's liquid-state query interpolates the four corners of the current cell.
    return FMath::Lerp(FMath::Lerp(TL, TR, U), FMath::Lerp(BL, BR, U), V);
}

// ── Helper: build a UStaticMesh from vertices/indices/UVs/colors ───────────────

static UStaticMesh* BuildLiquidStaticMesh(
	const TArray<FVector>& Vertices,
	const TArray<int32>& Indices,
	const TArray<FVector2D>& UVs,
	const TArray<FVector4f>& Colors,
	UMaterialInterface* Material)
{
    // Preserve authored positions, triangles, UVs, +X tangent and depth alpha.
    // Build runtime buffers directly; the editor mesh builder also cooked an
    // unnecessary physics body and destroyed topology on the game thread.
    TArray<FVector> Normals; Normals.Init(FVector(0,0,1),Vertices.Num());
    UStaticMesh* SM=NewObject<UStaticMesh>();
    FWowRuntimeStaticMesh::Initialize(SM,FWowRuntimeStaticMesh::PrepareSurface(Vertices,Normals,UVs,Indices,&Colors),TArray<UMaterialInterface*>{Material});

	return SM;
}

// ── Create water meshes for all MH2O layers in an ADT ──────────────────────────

TArray<UStaticMeshComponent*> FWowWaterRenderer::CreateWaterMeshes(
	AActor* Owner, const FAdtData& AdtData, int32 TileX, int32 TileY)
{
	TArray<UStaticMeshComponent*> Result;
	if (!Owner || !Owner->GetRootComponent()) return Result;

	const auto& LiquidTypes = FDbcStore::Get().LiquidTypes();
	const FVector TileCenter = FWowCoordinate::TileToWorld(TileX, TileY);
	auto* World = Owner->GetWorld();
	auto* OutdoorWater = World ? World->GetSubsystem<UWowOutdoorWaterSubsystem>() : nullptr;
	int32 WaterSectionIndex = 0;

	for (int32 ChunkIdx = 0; ChunkIdx < 256; ChunkIdx++)
	{
		const FMH2OChunkData& WaterChunk = AdtData.WaterChunks[ChunkIdx];
		if (!WaterChunk.HasWater()) continue;

		for (const FMH2OInstance& Layer : WaterChunk.Layers)
		{
			if (Layer.Width == 0 || Layer.Height == 0) continue;

			int32 ChunkX = ChunkIdx % 16;
			int32 ChunkY = ChunkIdx / 16;

			float ChunkNgX = TileX * FWowCoordinate::TILE_SIZE + ChunkX * FWowCoordinate::CHUNK_SIZE;
			float ChunkNgZ = TileY * FWowCoordinate::TILE_SIZE + ChunkY * FWowCoordinate::CHUNK_SIZE;
			float SubTileSize = FWowCoordinate::CHUNK_SIZE / 8.0f;

			int32 VW = Layer.Width + 1;
			int32 VH = Layer.Height + 1;

			TArray<FVector> Vertices;
			TArray<FVector2D> UVs;
			TArray<FVector4f> Colors;
			Vertices.Reserve(VW * VH);
			UVs.Reserve(VW * VH);
			Colors.Reserve(VW * VH);

			const auto* LiquidType = LiquidTypes.GetById(Layer.LiquidType);
			const uint32 Category = LiquidType && LiquidType->Type <= 3 ? LiquidType->Type : 0;
			const bool bIsWater = Category <= 1;
			UMaterialInterface* LiquidMat = OutdoorWater ? OutdoorWater->GetMaterial(Layer.LiquidType, LiquidType) :
				FWowWaterMaterial::GetMaterialForCategory(Category);
			const bool bTranslucentWater = bIsWater && LiquidMat && LiquidMat->GetBlendMode() == BLEND_Translucent;
			const float WaveScale = LiquidType && FMath::IsFinite(LiquidType->WaveUVScale) ? LiquidType->WaveUVScale : 1.f;
			const float WaveAngle = LiquidType && FMath::IsFinite(LiquidType->WaveUVAngle) ? LiquidType->WaveUVAngle : 0.f;
			const float WaveCos = FMath::Cos(WaveAngle), WaveSin = FMath::Sin(WaveAngle);
			const uint32 DepthTable = LiquidType ? LiquidType->DepthTable : 0;
			const auto WaveCoordinates = [&](float NgX, float NgZ)
			{
				const float WowX = FWowCoordinate::MAP_ORIGIN - NgZ;
				const float WowY = FWowCoordinate::MAP_ORIGIN - NgX;
				return FVector2D(WowX * WaveCos - WowY * WaveSin, WowX * WaveSin + WowY * WaveCos) * (0.06f * WaveScale);
			};
			const FVector2D FirstWaveUV = WaveCoordinates(ChunkNgX + Layer.XOffset * SubTileSize, ChunkNgZ + Layer.YOffset * SubTileSize);
			// Subtract whole repetitions so the packed UV buffer has enough
			// precision even far from the origin. Adjacent layers still wrap in phase.
			const FVector2D WaveUVOrigin(FMath::FloorToDouble(FirstWaveUV.X), FMath::FloorToDouble(FirstWaveUV.Y));

			for (int32 Row = 0; Row <= Layer.Height; Row++)
			{
				for (int32 Col = 0; Col <= Layer.Width; Col++)
				{
					float NgX = ChunkNgX + (Layer.XOffset + Col) * SubTileSize;
					float NgZ = ChunkNgZ + (Layer.YOffset + Row) * SubTileSize;

					int32 HeightIdx = Row * VW + Col;
					float NgY = (HeightIdx < Layer.Heights.Num()) ? Layer.Heights[HeightIdx] : Layer.MinHeight;

					// The terrain tile root already supplies the world translation.
					Vertices.Add(FWowCoordinate::AdtToUE(NgX, NgY, NgZ) - TileCenter);
					if (bIsWater)
					{
						// Wrath tiles its normal water sequence in world coordinates.
						UVs.Add(WaveCoordinates(NgX, NgZ) - WaveUVOrigin);
					}
					else UVs.Emplace(float(Col) / Layer.Width, float(Row) / Layer.Height);
					const uint8 Depth = Layer.Depths.IsValidIndex(HeightIdx) ? Layer.Depths[HeightIdx] : 0;
					if (bTranslucentWater)
					{
						Colors.Emplace(1.f, 1.f, 1.f, UWowOutdoorWaterSubsystem::DepthCoordinate(Depth, DepthTable));
					}
					else if (bIsWater) Colors.Emplace(.1f, .3f, .6f, 1.f);
					else if (OutdoorWater && LiquidType && LiquidType->MaterialID == 2) Colors.Emplace(1.f, 1.f, 1.f, 1.f);
					else if (Category == 2) Colors.Emplace(1.f, .4f, .1f, 1.f);
					else Colors.Emplace(.2f, .7f, .1f, 1.f);
				}
			}

			// Build triangles, skipping sub-tiles where liquid doesn't exist
			TArray<int32> Indices;
			for (int32 Row = 0; Row < Layer.Height; Row++)
			{
				for (int32 Col = 0; Col < Layer.Width; Col++)
				{
					int32 BitX = Layer.XOffset + Col;
					int32 BitY = Layer.YOffset + Row;
					if (BitX < 8 && BitY < 8)
					{
						uint64 Bit = 1ULL << (BitY * 8 + BitX);
						if ((Layer.ExistsBitmap & Bit) == 0) continue;
					}

					int32 TL = Row * VW + Col;
					int32 TR = TL + 1;
					int32 BL = TL + VW;
					int32 BR = BL + 1;

					Indices.Add(TL);
					Indices.Add(BL);
					Indices.Add(TR);

					Indices.Add(TR);
					Indices.Add(BL);
					Indices.Add(BR);
				}
			}

			if (Indices.Num() == 0) continue;

			UStaticMesh* SM = BuildLiquidStaticMesh(Vertices, Indices, UVs, Colors, LiquidMat);

			FString CompName = FString::Printf(TEXT("Water_%d"), WaterSectionIndex++);
			UStaticMeshComponent* WaterMeshComp = NewObject<UStaticMeshComponent>(Owner, *CompName);
			WaterMeshComp->SetupAttachment(Owner->GetRootComponent());
			WaterMeshComp->SetStaticMesh(SM);
			WaterMeshComp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			WaterMeshComp->SetCastShadow(false);
			WaterMeshComp->RegisterComponent();

			Result.Add(WaterMeshComp);
		}
	}

	if (Result.Num() > 0)
	{
		UE_LOG(LogWowWater, Log, TEXT("Created %d water meshes for tile %d,%d"), Result.Num(), TileX, TileY);
	}

	return Result;
}
