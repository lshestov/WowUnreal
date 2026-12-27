#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "WowDoodadMaterials.h"
#include "WowDoodadManager.h"
#include "WowAssetCache.h"
#include "WowWmoLighting.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "Formats/M2Types.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionMultiply.h"
#include "Materials/MaterialExpressionTextureSampleParameter2D.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Mpq/MpqManager.h"
#include "SceneTypes.h"
#include "UObject/UnrealType.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowWmoDoodadAdditiveTest, "WowUnreal.Lighting.WmoDoodadAdditive",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowWmoDoodadAdditiveTest::RunTest(const FString&)
{
    FString DataPath;
    if (!TestTrue(TEXT("Supply existing -wowdata"), FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath))) return false;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open client archives"), Mpq.Initialize(DataPath))) return false;
    const FString ModelPath(TEXT("World\\Expansion02\\Doodads\\HowlingFjord\\Fog\\HFJORD_FOG_01.m2"));
    const auto Model = FWowDoodadManager::GetOrParseM2(ModelPath, &Mpq);
    if (!TestTrue(TEXT("Read the Ulduar fog doodad"), Model.IsValid()) ||
        !TestEqual(TEXT("Original pass count"), Model->RenderPasses.Num(), 1)) return false;
    TestEqual(TEXT("Original fog pass uses source-alpha additive"), Model->RenderPasses[0].BlendMode, uint16(4));

    FWowAssetCache Cache;
    UStaticMesh* Mesh = FWowDoodadManager::GetOrCreateStaticMesh(ModelPath, &Mpq, &Cache);
    if (!TestNotNull(TEXT("Build the original fog mesh"), Mesh)) return false;
    auto* Single = NewObject<UStaticMeshComponent>();
    Single->SetStaticMesh(Mesh);
    UMaterialInterface* Original = Single->GetMaterial(0);
    if (!TestNotNull(TEXT("Fog mesh has a material slot"), Original)) return false;
    const FMaterialParameterInfo TextureParameter(TEXT("Layer0Texture"));
    UTexture* FogTexture = nullptr;
    const int32 FogTextureIndex = Model->RenderPasses[0].TextureIndex;
    TestTrue(TEXT("Fog slot uses the original BLP"), Original->GetTextureParameterValue(TextureParameter, FogTexture) && FogTexture &&
        Model->TexturePaths.IsValidIndex(FogTextureIndex) && FogTexture == Cache.FindTexture(Model->TexturePaths[FogTextureIndex]));

    WowDoodadMaterials::ApplyWmoPropMaterial(*Single, *Model);
    UMaterialInterface* FogSlot = Single->GetMaterial(0);
    if (!TestEqual(TEXT("Single fog prop uses additive blending"), FogSlot->GetBlendMode(), BLEND_Additive)) return false;
    UTexture* Bound = nullptr;
    TestTrue(TEXT("Additive slot retains the fog BLP"), FogSlot->GetTextureParameterValue(TextureParameter, Bound) && Bound == FogTexture);

    UMaterial* Shader = FogSlot->GetMaterial();
    TestTrue(TEXT("Additive WMO shader supports ISM"), Shader->GetUsageByFlag(MATUSAGE_InstancedStaticMeshes));
    const FExpressionInput* Alpha = Shader->GetExpressionInputForProperty(MP_Opacity);
    const auto* Multiply = Alpha ? Cast<UMaterialExpressionMultiply>(Alpha->Expression) : nullptr;
    auto* Sample = Multiply ? Cast<UMaterialExpressionTextureSampleParameter2D>(Multiply->A.Expression) : nullptr;
    const FExpressionOutput* AlphaOutput = Sample ? Sample->GetOutput(Multiply->A.OutputIndex) : nullptr;
    TestTrue(TEXT("Additive opacity reads Layer0Texture alpha"), Sample && Sample->ParameterName == TextureParameter.Name &&
        AlphaOutput && AlphaOutput->MaskA && !AlphaOutput->MaskR && !AlphaOutput->MaskG && !AlphaOutput->MaskB);

    TArray<UMaterialExpression*> Emissive;
    Shader->GetExpressionsInPropertyChain(MP_EmissiveColor, Emissive, nullptr);
    const auto HasInstanceInput = [&Emissive](FName ClassName, uint32 DataIndex) {
        return Emissive.ContainsByPredicate([ClassName, DataIndex](const UMaterialExpression* Expression) {
            if (Expression->GetClass()->GetFName() != ClassName) return false;
            const auto* Index = FindFProperty<FUInt32Property>(Expression->GetClass(), TEXT("DataIndex"));
            return Index && Index->GetPropertyValue_InContainer(Expression) == DataIndex;
        });
    };
    TestTrue(TEXT("Interior emissive reads instance RGB and interior flag"),
        HasInstanceInput(TEXT("MaterialExpressionPerInstanceCustomData3Vector"), 0) &&
        HasInstanceInput(TEXT("MaterialExpressionPerInstanceCustomData"), 3));
    TestTrue(TEXT("Single prop tint comes from the same primitive data"), Emissive.ContainsByPredicate([](const UMaterialExpression* Expression) {
        const auto* Primitive = Cast<UMaterialExpressionVectorParameter>(Expression);
        return Primitive && Primitive->ParameterName == FName(TEXT("WmoPlacementLight")) &&
            Primitive->bUseCustomPrimitiveData && Primitive->PrimitiveDataIndex == 0;
    }));
    FWowWmoPropLight Light;
    Light.Tint = FColor(82, 98, 144);
    Light.Bind(Single);
    const TArray<float>& Tint = Single->GetCustomPrimitiveData().Data;
    if (!TestTrue(TEXT("Single component receives four light parameters"), Tint.Num() >= 4)) return false;
    TestEqual(TEXT("Placement red"), Tint[0], 82.f / 255.f, 1.e-6f);
    TestEqual(TEXT("Placement green"), Tint[1], 98.f / 255.f, 1.e-6f);
    TestEqual(TEXT("Placement blue"), Tint[2], 144.f / 255.f, 1.e-6f);
    TestEqual(TEXT("Placement is interior"), Tint[3], 1.f);

    FM2Data Mixed = *Model;
    FM2RenderPass Masked = Mixed.RenderPasses[0];
    Masked.BlendMode = 1;
    Mixed.RenderPasses.Insert(Masked, 0);
    FM2RenderPass Rejected = Mixed.RenderPasses.Last();
    Rejected.SubmeshIndex = MAX_uint16;
    Mixed.RenderPasses.Insert(Rejected, 0);
    auto* MixedMesh = NewObject<UStaticMesh>();
    MixedMesh->GetStaticMaterials().Emplace(Original);
    MixedMesh->GetStaticMaterials().Emplace(Original);
    auto* Instances = NewObject<UInstancedStaticMeshComponent>();
    Instances->SetStaticMesh(MixedMesh);
    Instances->SetNumCustomDataFloats(4);
    WowDoodadMaterials::ApplyWmoPropMaterial(*Instances, Mixed);
    TestEqual(TEXT("Rejected M2 pass does not shift the masked slot"), Instances->GetMaterial(0)->GetBlendMode(), BLEND_Masked);
    TestEqual(TEXT("Instanced additive pass uses the same WMO shader"), Instances->GetMaterial(1)->GetMaterial(), Shader);
    return true;
}

#endif
