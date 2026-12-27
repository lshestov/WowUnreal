#if WITH_DEV_AUTOMATION_TESTS

#include "Components/StaticMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "Formats/AdtTypes.h"
#include "Formats/WmoParser.h"
#include "GameFramework/Actor.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Mpq/MpqManager.h"
#include "WowAssetCache.h"
#include "WowTerrainMaterial.h"
#include "WowWmoRenderer.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowWmoEnvironment, "WowUnreal.Rendering.WmoEnvironment",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowWmoEnvironment::RunTest(const FString&)
{
    FString DataPath;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Mount the stock MPQs"), FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath) &&
        Mpq.Initialize(DataPath)))
    {
        return false;
    }

    struct FExample
    {
        const TCHAR* Model;
        const TCHAR* Environment;
        uint8 Material;
        uint32 Shader;
    };
    const FExample Examples[] = {
        {TEXT("World\\Wmo\\Northrend\\Dalaran\\Nd_Dalaran.wmo"),
         TEXT("WORLD\\EXPANSION02\\DOODADS\\GENERIC\\BARBERSHOP\\BARBERMIRRORREF_01.BLP"), 34, 5},
        {TEXT("World\\Wmo\\Dungeon\\Icecrown_Dungeon\\Icecrown_Dungeon.wmo"),
         TEXT("DUNGEONS\\TEXTURES\\ICECROWN\\GATE\\JLO_ICEC_ENVIRON.BLP"), 2, 3}
    };

    FWowAssetCache Cache;
    auto* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Test world"), World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);

    for (const FExample& Example : Examples)
    {
        TArray<uint8> Raw;
        if (!TestTrue(Example.Model, Mpq.ReadFile(Example.Model, Raw))) continue;
        auto Root = FWmoParser::ParseRoot(Raw);
        if (!TestTrue(TEXT("Stock opaque MOMT entry uses the expected effect and BLP"),
            Root.Materials.IsValidIndex(Example.Material) &&
            Root.Materials[Example.Material].Shader == Example.Shader &&
            Root.Materials[Example.Material].BlendMode == 0 &&
            Root.Materials[Example.Material].TexturePath2 == Example.Environment))
        {
            continue;
        }

        Root.Doodads.Reset();
        const auto Prepared = FWowWmoRenderer::PrepareGroup(&Mpq, Example.Model, Root, 0);
        if (!TestTrue(TEXT("Read group zero and its render batches"), Prepared && Prepared->Data)) continue;
        const auto& Batches = Prepared->Data->Batches;
        const int32 Slot = Batches.IndexOfByPredicate([&](const FWmoGroupData::FBatch& Batch)
        {
            return Batch.MaterialIndex == Example.Material;
        });
        auto* Wmo = FWowWmoRenderer::SpawnWmo(World, Example.Model, FAdtWmoPlacement(), &Mpq, &Cache,
            nullptr, &Root, 0, 1, Prepared);
        auto* Mesh = Wmo ? FindObjectFast<UStaticMeshComponent>(Wmo, TEXT("WmoGroup_0")) : nullptr;
        if (!TestTrue(TEXT("The stock effect is used by a visible material slot"), Mesh && Slot != INDEX_NONE)) continue;

        const auto* Material = Cast<UMaterialInstanceDynamic>(Mesh->GetMaterial(Slot));
        if (!TestNotNull(TEXT("WMO material instance"), Material)) continue;
        TestEqual(TEXT("Effect parent"), Material->GetMaterial()->GetName(), FString(TEXT("M_WowWmoEnvironment")));
        UTexture* Environment = nullptr;
        const auto* Expected = FWowTerrainMaterial::LoadBlpTexture(Example.Environment, &Mpq, &Cache, true);
        TestTrue(TEXT("Layer 1 binds the original environment texture with authored mips"),
            Expected && Material->GetTextureParameterValue(FMaterialParameterInfo(TEXT("EnvironmentTexture")), Environment) &&
            Environment == Expected);
        float Tinted = -1.f;
        TestTrue(TEXT("Only EnvMetal tints the reflection with the base texture"),
            Material->GetScalarParameterValue(FMaterialParameterInfo(TEXT("TintEnvironmentWithBase")), Tinted) &&
            Tinted == (Example.Shader == 5 ? 1.f : 0.f));

        const int32 DiffuseSlot = Batches.IndexOfByPredicate([&](const FWmoGroupData::FBatch& Batch)
        {
            return Root.Materials.IsValidIndex(Batch.MaterialIndex) && Root.Materials[Batch.MaterialIndex].Shader == 0;
        });
        const auto* Diffuse = DiffuseSlot != INDEX_NONE ? Mesh->GetMaterial(DiffuseSlot) : nullptr;
        if (TestNotNull(TEXT("Neighbouring stock diffuse batch"), Diffuse))
        {
            TestEqual(TEXT("Diffuse uses the single-texture parent"), Diffuse->GetMaterial()->GetName(), FString(TEXT("M_WowWmo")));
        }
    }

    World->DestroyWorld(false);
    GEngine->DestroyWorldContext(World);
    return true;
}

#endif
