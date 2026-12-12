#include "WowOutdoorWaterSubsystem.h"

#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "Formats/BlpParser.h"
#include "Formats/Dbc/LiquidTypeDbc.h"
#include "Kismet/GameplayStatics.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/Paths.h"
#include "Mpq/MpqManager.h"
#include "WowTextureFactory.h"
#include "WowWaterMaterial.h"
#include "WowWorldManager.h"

DEFINE_LOG_CATEGORY_STATIC(LogWowOutdoorWater, Log, All);

namespace
{
    constexpr int32 WrathWaveFrameCount = 30;
    const FName WaveFrameParameter(TEXT("WaveFrame"));
    const FName DiffuseFrameParameter(TEXT("ParticleTexture"));
    const FName WaveStrengthParameter(TEXT("WaveStrength"));
    const FName ShallowParameter(TEXT("ShallowWater"));
    const FName DeepParameter(TEXT("DeepWater"));
    const FName SurfaceLightParameter(TEXT("WaterSurfaceLight"));
    const FName SpecularParameter(TEXT("WaterSunSpecular"));
    const FName LightDirectionParameter(TEXT("WaterDirectionToLight"));
}

void UWowOutdoorWaterSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
    Super::Initialize(Collection);
    EpochSeconds = FPlatformTime::Seconds();
}

UMaterialInterface* UWowOutdoorWaterSubsystem::GetMaterial(uint16 LiquidId, const FLiquidTypeDbcEntry* Type)
{
    if (const auto* Existing = Instances.Find(LiquidId)) return Existing->Material;

    // Magma and slime use diffuse frames, not the normal maps of oceans and rivers.
    // The existing opaque combiner samples UV0 and modulates it by vertex color.
    const bool bDiffuse = Type && (Type->Type == 2 || Type->Type == 3);
    if (bDiffuse && (Type->MaterialID != 2 || !Type->WaveTexture.EndsWith(TEXT(".blp"))))
        return FWowWaterMaterial::GetMaterialForCategory(Type->Type);
    auto* Base = LoadObject<UMaterialInterface>(nullptr, bDiffuse ?
        TEXT("/Game/Materials/M_WowGlueOpaqueTwoSided") : TEXT("/Game/Materials/M_WowOutdoorWater"));
    if (bDiffuse && !Base) return FWowWaterMaterial::GetMaterialForCategory(Type->Type);
    const bool bCloudFallback = !Base;
    if (bCloudFallback)
    {
        Base = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Materials/M_WowCloud"));
        if (!Base) Base = FWowWaterMaterial::GetWaterMaterial();
        UE_LOG(LogWowOutdoorWater, Warning, TEXT("Outdoor water material is missing; using %s"), *GetNameSafe(Base));
    }

    auto& Instance = Instances.Add(LiquidId);
    Instance.Material = UMaterialInstanceDynamic::Create(Base, this);
    Instance.bOcean = Type && Type->Type == 1;
    Instance.bDiffuseSequence = bDiffuse;
    Instance.bCloudFallback = bCloudFallback;
    if (!bCloudFallback && Type && (Type->MaterialID == 1 || bDiffuse) && Type->WaveTexture.EndsWith(TEXT(".blp")))
    {
        Instance.FramePattern = Type->WaveTexture;
        // The diffuse records have no wave period. Play their 30-frame sequence
        // at the same 24 fps as the standard water until a separate rate is supplied.
        Instance.PeriodMs = bDiffuse && !Type->WavePeriodMs ? 1250u : Type->WavePeriodMs;
        auto& Sequence = Sequences.FindOrAdd(Instance.FramePattern);
        if (Sequence.FrameCount == 0)
        {
            Sequence.FrameCount = Instance.FramePattern.Contains(TEXT("%d")) ? WrathWaveFrameCount : 1;
            Sequence.Frames.SetNum(Sequence.FrameCount);
        }
    }
    ApplyLighting(Instance);
    RefreshFrames();
    return Instance.Material;
}

void UWowOutdoorWaterSubsystem::Tick(float DeltaSeconds)
{
    LoadNextFrame();
    RefreshFrames();
}

void UWowOutdoorWaterSubsystem::LoadNextFrame()
{
    for (auto& Pair : Sequences)
    {
        auto& Sequence = Pair.Value;
        if (Sequence.NextFrame >= Sequence.FrameCount) continue;

        if (!WorldManager.IsValid())
            WorldManager = Cast<AWowWorldManager>(UGameplayStatics::GetActorOfClass(this, AWowWorldManager::StaticClass()));
        const auto* Mpq = WorldManager.IsValid() ? WorldManager->GetMpqManager() : nullptr;
        if (!Mpq || !Mpq->IsInitialized()) return;

        // Keep a streamed tile from issuing 30 MPQ reads and texture uploads
        // in one frame. All layers using a pattern share this one warm-up.
        const double Started = FPlatformTime::Seconds();
        const int32 Index = Sequence.NextFrame++;
        const FString Filename = Pair.Key.Replace(TEXT("%d"), *FString::FromInt(Index + 1));
        TArray<uint8> Bytes;
        if (Mpq->ReadFile(Filename, Bytes))
        {
            Sequence.Frames[Index] = FWowTextureFactory::CreateTexture(
                FBlpParser::Parse(Bytes), FPaths::GetBaseFilename(Filename), true);
            if (Sequence.Frames[Index])
            {
                if (Sequence.FirstAvailableFrame == INDEX_NONE) Sequence.FirstAvailableFrame = Index;
                ++Sequence.LoadedFrames;
            }
        }
        Sequence.MaxLoadMilliseconds = FMath::Max(Sequence.MaxLoadMilliseconds, (FPlatformTime::Seconds() - Started) * 1000.0);
        if (Sequence.NextFrame == Sequence.FrameCount)
        {
            UE_LOG(LogWowOutdoorWater, Log, TEXT("Water frames %s loaded=%d/%d maxFrameLoadMs=%.2f"),
                *Pair.Key, Sequence.LoadedFrames, Sequence.FrameCount, Sequence.MaxLoadMilliseconds);
        }
        return;
    }
}

int32 UWowOutdoorWaterSubsystem::SelectFrame(double ElapsedSeconds, uint32 PeriodMs, int32 FrameCount)
{
    if (FrameCount <= 1 || PeriodMs == 0 || !FMath::IsFinite(ElapsedSeconds) || ElapsedSeconds < 0.0) return 0;
    const double PeriodSeconds = double(PeriodMs) / 1000.0;
    const double Phase = FMath::Fmod(ElapsedSeconds, PeriodSeconds) / PeriodSeconds;
    return FMath::Min(FrameCount - 1, FMath::FloorToInt(Phase * FrameCount));
}

float UWowOutdoorWaterSubsystem::DepthCoordinate(uint8 Depth, uint32 DepthTable)
{
    return FMath::Min(1.f, Depth / (DepthTable == 1 ? 255.f : 42.f));
}

void UWowOutdoorWaterSubsystem::RefreshFrames()
{
    const double Elapsed = VerificationElapsed.Get(FPlatformTime::Seconds() - EpochSeconds);
    for (auto& Pair : Instances)
    {
        auto& Instance = Pair.Value;
        const auto* Sequence = Sequences.Find(Instance.FramePattern);
        if (!Instance.Material || !Sequence || Sequence->FirstAvailableFrame == INDEX_NONE) continue;

        // An incomplete source remains on a real frame while it loads, or
        // indefinitely if any source frame is missing.
        const int32 Index = Sequence->LoadedFrames == Sequence->FrameCount ?
            SelectFrame(Elapsed, Instance.PeriodMs, Sequence->FrameCount) : Sequence->FirstAvailableFrame;
        if (Index == Instance.CurrentFrame) continue;
        Instance.Material->SetTextureParameterValue(Instance.bDiffuseSequence ? DiffuseFrameParameter : WaveFrameParameter,
            Sequence->Frames[Index]);
        if (!Instance.bDiffuseSequence && Instance.CurrentFrame == INDEX_NONE)
            Instance.Material->SetScalarParameterValue(WaveStrengthParameter, 1.f);
        Instance.CurrentFrame = Index;
    }
}

void UWowOutdoorWaterSubsystem::SetVerificationElapsed(double Seconds)
{
    if (FMath::IsFinite(Seconds) && Seconds >= 0.0) VerificationElapsed = Seconds;
    else VerificationElapsed.Reset();
    RefreshFrames();
}

int32 UWowOutdoorWaterSubsystem::GetFrameNumber(uint16 LiquidType) const
{
    const auto* Instance = Instances.Find(LiquidType);
    return Instance ? Instance->CurrentFrame + 1 : 0;
}

void UWowOutdoorWaterSubsystem::ApplyLighting(FWowOutdoorWaterInstance& Instance) const
{
    if (!Instance.Material || Instance.bDiffuseSequence) return;
    const auto& Shallow = Instance.bOcean ? Lighting.OceanShallow : Lighting.RiverShallow;
    const auto& Deep = Instance.bOcean ? Lighting.OceanDeep : Lighting.RiverDeep;
    if (Instance.bCloudFallback)
    {
        Instance.Material->SetVectorParameterValue(TEXT("CloudColor"), FLinearColor::FromSRGBColor(Shallow.ToFColor(false)));
        Instance.Material->SetScalarParameterValue(TEXT("CloudOpacity"), Shallow.A);
        return;
    }
    Instance.Material->SetVectorParameterValue(ShallowParameter, Shallow);
    Instance.Material->SetVectorParameterValue(DeepParameter, Deep);
    Instance.Material->SetVectorParameterValue(SurfaceLightParameter, Lighting.SurfaceLight);
    Instance.Material->SetVectorParameterValue(SpecularParameter, Lighting.SunSpecular);
    Instance.Material->SetVectorParameterValue(LightDirectionParameter, Lighting.DirectionToLight);
}

void UWowOutdoorWaterSubsystem::SetLighting(const FWowOutdoorWaterLighting& NewLighting)
{
    if (Lighting.RiverShallow.Equals(NewLighting.RiverShallow) && Lighting.RiverDeep.Equals(NewLighting.RiverDeep) &&
        Lighting.OceanShallow.Equals(NewLighting.OceanShallow) && Lighting.OceanDeep.Equals(NewLighting.OceanDeep) &&
        Lighting.SurfaceLight.Equals(NewLighting.SurfaceLight) && Lighting.SunSpecular.Equals(NewLighting.SunSpecular) &&
        Lighting.DirectionToLight.Equals(NewLighting.DirectionToLight)) return;

    Lighting = NewLighting;
    for (auto& Pair : Instances) ApplyLighting(Pair.Value);
}
