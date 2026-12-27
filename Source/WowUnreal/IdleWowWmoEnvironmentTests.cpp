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
#include "StaticMeshResources.h"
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
        if (!TestTrue(TEXT("Read group zero and its render batches"), Prepared && Prepared->Data && Prepared->RenderData)) continue;
        const auto& Batches = Prepared->Data->Batches;
        const int32 Slot = Batches.IndexOfByPredicate([&](const FWmoGroupData::FBatch& Batch)
        {
            return Batch.MaterialIndex == Example.Material;
        });
        int32 CompositeSlot = INDEX_NONE;
        constexpr int32 ForgeCompositeMaterial = 23;
        const TCHAR* ForgeCompositeLayer = TEXT("DUNGEONS\\TEXTURES\\ICECROWN\\IC_NEX_ICE_01.BLP");
        const auto& UVs = Prepared->RenderData->LODResources[0].VertexBuffers.StaticMeshVertexBuffer;
        if (Example.Shader == 3)
        {
            TestTrue(TEXT("Forge stock MOMT declares an opaque composite with the ice texture"),
                Root.Materials.IsValidIndex(ForgeCompositeMaterial) &&
                Root.Materials[ForgeCompositeMaterial].Shader == 6 &&
                Root.Materials[ForgeCompositeMaterial].BlendMode == 0 &&
                Root.Materials[ForgeCompositeMaterial].TexturePath2 == ForgeCompositeLayer);
            CompositeSlot = Batches.IndexOfByPredicate([](const FWmoGroupData::FBatch& Batch)
            {
                return Batch.MaterialIndex == ForgeCompositeMaterial;
            });
            TestTrue(TEXT("Forge group zero contains the composite batch"), CompositeSlot != INDEX_NONE);
            if (TestEqual(TEXT("Composite mesh carries two UV sets and a blend weight"), int32(UVs.GetNumTexCoords()), 3))
            {
                const struct
                {
                    int32 Index;
                    FVector2f Primary;
                    FVector2f Secondary;
                    uint8 PrimaryWeight;
                } Samples[] = {
                    {22475, FVector2f(0.264205f, 1.116313f), FVector2f(-1.432173f, 3.421332f), 0},
                    {22405, FVector2f(-0.014822f, 0.314511f), FVector2f(-1.976384f, 1.985952f), 127},
                    {22432, FVector2f(1.102426f, 0.037466f), FVector2f(-0.548344f, 0.315233f), 255},
                };
                for (const auto& Sample : Samples)
                {
                    if (!TestTrue(TEXT("Stock composite vertex is present"), uint32(Sample.Index) < UVs.GetNumVertices())) continue;
                    TestTrue(TEXT("Texture zero samples the first MOTV"), UVs.GetVertexUV(Sample.Index, 0).Equals(Sample.Primary, 0.002f));
                    TestTrue(TEXT("Texture one samples the second MOTV"), UVs.GetVertexUV(Sample.Index, 1).Equals(Sample.Secondary, 0.002f));
                    TestTrue(TEXT("Blend uses secondary MOCV alpha as the texture-zero weight"),
                        FMath::IsNearlyEqual(UVs.GetVertexUV(Sample.Index, 2).X, Sample.PrimaryWeight / 255.f, 0.001f));
                }
            }
        }
        else
        {
            TestEqual(TEXT("Reflection mesh without composite batches keeps one UV channel"), int32(UVs.GetNumTexCoords()), 1);
        }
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

        if (CompositeSlot != INDEX_NONE)
        {
            const auto* Composite = Cast<UMaterialInstanceDynamic>(Mesh->GetMaterial(CompositeSlot));
            if (TestNotNull(TEXT("Composite material instance"), Composite))
            {
                TestEqual(TEXT("Composite effect parent"), Composite->GetMaterial()->GetName(), FString(TEXT("M_WowWmoComposite")));
                UTexture* Layer = nullptr;
                const auto* ExpectedLayer = FWowTerrainMaterial::LoadBlpTexture(ForgeCompositeLayer, &Mpq, &Cache, true);
                TestTrue(TEXT("The original composite ice layer is bound with authored mips"), ExpectedLayer &&
                    Composite->GetTextureParameterValue(FMaterialParameterInfo(TEXT("Layer1Texture")), Layer) &&
                    Layer == ExpectedLayer);
            }
        }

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
