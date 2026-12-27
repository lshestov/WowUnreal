#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "WowAssetCache.h"
#include "WowDoodadManager.h"
#include "WowDoodadMaterials.h"
#include "WowTerrainMaterial.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "Formats/M2Types.h"
#include "Coord/WowCoordinate.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionCustom.h"
#include "Materials/MaterialExpressionCollectionParameter.h"
#include "Materials/MaterialExpressionPixelDepth.h"
#include "Materials/MaterialExpressionSceneDepth.h"
#include "Materials/MaterialExpressionLinearInterpolate.h"
#include "Materials/MaterialExpressionMultiply.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionSceneColor.h"
#include "Materials/MaterialExpressionStep.h"
#include "Materials/MaterialExpressionTextureSampleParameter2D.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Mpq/MpqManager.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowWmoLampMaterialsTest, "WowUnreal.Lighting.WmoLampMaterials",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowWmoLampMaterialsTest::RunTest(const FString&)
{
    FString DataPath;
    if (!TestTrue(TEXT("Supply existing -wowdata"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath))) return false;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open client archives"), Mpq.Initialize(DataPath))) return false;

    const FString StormwindLamp = TEXT("World\\Generic\\Human\\Passive Doodads\\Lamps\\StormwindStreetLamp01.m2");
    const FString KalidarLamp = TEXT("World\\Generic\\NightElf\\Passive Doodads\\Lamps\\KalidarStreetLamp01.m2");
    const FString FoggedLantern = TEXT("World\\Environment\\Doodad\\GeneralDoodads\\NightElfLanternBlue\\NE_LanternBlue01.m2");
    const FMaterialParameterInfo TextureParameter(TEXT("Layer0Texture"));
    const FMaterialParameterInfo UnlitParameter(TEXT("Unlit"));
    const FMaterialParameterInfo WeightParameter(TEXT("TextureWeight"));
    const FMaterialParameterInfo AlphaKeyParameter(TEXT("AlphaKey"));
    FWowAssetCache Cache;

    const auto CheckSlot = [&](UStaticMeshComponent& Component, const FM2Data& Model, int32 Slot, float ExpectedUnlit,
        EBlendMode ExpectedBlend, const FString& TexturePath, float ExpectedWeight, bool bExpectedAlphaKey = false)
    {
        UMaterialInterface* Material = Component.GetMaterial(Slot);
        if (!TestNotNull(TEXT("Lamp batch has a material"), Material)) return;
        TestEqual(TEXT("Lamp batch uses the matching blend"), Material->GetBlendMode(), ExpectedBlend);
        UTexture* Texture = nullptr;
        const int32 TextureIndex = Model.RenderPasses[Slot].TextureIndex;
        if (TestTrue(TEXT("Lamp batch has a texture entry"), Model.TexturePaths.IsValidIndex(TextureIndex)))
        {
            const FString& AuthoredPath = Model.TexturePaths[TextureIndex];
            TestEqual(TEXT("Lamp batch names the expected BLP"), AuthoredPath.ToLower(), TexturePath.ToLower());
            UTexture2D* Expected = bExpectedAlphaKey
                ? FWowTerrainMaterial::LoadBlpTexture(AuthoredPath, &Mpq, &Cache, true)
                : Cache.FindTexture(AuthoredPath);
            TestTrue(*FString::Printf(TEXT("Lamp material binds the loaded BLP %s"), *AuthoredPath),
                Material->GetTextureParameterValue(TextureParameter, Texture) && Texture && Texture == Expected);
            if (TestNotNull(TEXT("Texture for the active lamp pass"), Expected))
            {
                TestEqual(TEXT("Only WMO AlphaKey samples the authored mip chain"), Expected->GetNumMips(),
                    bExpectedAlphaKey ? 9 : 1);
            }
        }
        float Unlit = -1.f;
        TestTrue(TEXT("Lamp batch reads the authored Unlit bit"),
            Material->GetScalarParameterValue(UnlitParameter, Unlit) && Unlit == ExpectedUnlit);
        float AlphaKey = -1.f;
        const bool bHasAlphaKey = Material->GetScalarParameterValue(AlphaKeyParameter, AlphaKey);
        if (ExpectedBlend == BLEND_Additive)
        {
            TestFalse(TEXT("Additive glow does not apply the AlphaKey cutoff"), bHasAlphaKey);
            float Weight = -1.f;
            TestTrue(TEXT("Additive lamp batch uses its authored texture weight"),
                Material->GetScalarParameterValue(WeightParameter, Weight) &&
                FMath::IsNearlyEqual(Weight, ExpectedWeight));
        }
        else
        {
            TestTrue(TEXT("Only the authored AlphaKey pass enables the cutoff"),
                bHasAlphaKey && AlphaKey == (bExpectedAlphaKey ? 1.f : 0.f));
            const FExpressionInput* MaskOutput = Material->GetMaterial()->GetExpressionInputForProperty(MP_OpacityMask);
            const auto* Mask = MaskOutput ? Cast<UMaterialExpressionLinearInterpolate>(MaskOutput->Expression) : nullptr;
            const auto* Cutoff = Mask ? Cast<UMaterialExpressionStep>(Mask->B.Expression) : nullptr;
            const auto* Switch = Mask ? Cast<UMaterialExpressionScalarParameter>(Mask->Alpha.Expression) : nullptr;
            auto* Sample = Mask ? Cast<UMaterialExpressionTextureSampleParameter2D>(Mask->A.Expression) : nullptr;
            const auto* Alpha = Sample ? Sample->GetOutput(Mask->A.OutputIndex) : nullptr;
            TestTrue(TEXT("AlphaKey applies 224/255 to the same BLP alpha used by the default mask"),
                Cutoff && !Cutoff->Y.IsConnected() && FMath::IsNearlyEqual(Cutoff->ConstY, 224.f / 255.f) &&
                Switch && Switch->ParameterName == AlphaKeyParameter.Name && Switch->DefaultValue == 0.f &&
                Sample && Sample->ParameterName == TextureParameter.Name &&
                Alpha && Alpha->MaskA && !Alpha->MaskR && !Alpha->MaskG && !Alpha->MaskB &&
                Cutoff->X.Expression == Sample && Cutoff->X.OutputIndex == Mask->A.OutputIndex);
        }

        const FExpressionInput* Output = Material->GetMaterial()->GetExpressionInputForProperty(MP_EmissiveColor);
        const auto* Emissive = Output ? Cast<UMaterialExpressionLinearInterpolate>(Output->Expression) : nullptr;
        const auto* Select = Emissive ? Cast<UMaterialExpressionScalarParameter>(Emissive->Alpha.Expression) : nullptr;
        if (!TestTrue(TEXT("Unlit bit selects emissive while lit props keep the room shader"),
            Select && Select->ParameterName == UnlitParameter.Name && Emissive->A.IsConnected())) return;
        if (ExpectedBlend == BLEND_Additive)
        {
            const auto* DisplayBlend = Cast<UMaterialExpressionCustom>(Emissive->B.Expression);
            if (!TestTrue(TEXT("Unlit additive emissive uses the pre-translucency destination"),
                DisplayBlend && DisplayBlend->Inputs.Num() == 8 &&
                DisplayBlend->Inputs[0].InputName == TEXT("OpaqueRGB") &&
                Cast<UMaterialExpressionSceneColor>(DisplayBlend->Inputs[0].Input.Expression))) return;
            const bool bNoFog = (Model.RenderPasses[Slot].Flags & 2) != 0;
            float NoFog = -1.f;
            const auto* FogMode = Cast<UMaterialExpressionScalarParameter>(DisplayBlend->Inputs[7].Input.Expression);
            TestTrue(TEXT("The additive batch binds its authored NoFog bit to fragment fog"),
                FogMode && FogMode->ParameterName == TEXT("WmoNoFog") &&
                Material->GetScalarParameterValue(FMaterialParameterInfo(FogMode->ParameterName), NoFog) &&
                NoFog == (bNoFog ? 1.f : 0.f));
            const auto* Range = Cast<UMaterialExpressionCollectionParameter>(DisplayBlend->Inputs[5].Input.Expression);
            const auto* Color = Cast<UMaterialExpressionCollectionParameter>(DisplayBlend->Inputs[6].Input.Expression);
            TestTrue(TEXT("The additive pass receives opaque depth, fragment depth and the current room fog"),
                Cast<UMaterialExpressionSceneDepth>(DisplayBlend->Inputs[3].Input.Expression) &&
                Cast<UMaterialExpressionPixelDepth>(DisplayBlend->Inputs[4].Input.Expression) &&
                Range && Range->ParameterName == TEXT("IndoorFogRange") && Color && Color->ParameterName == TEXT("IndoorFogColor") &&
                Range->Collection && Range->Collection == Color->Collection);
            const auto& SourceRGB = DisplayBlend->Inputs[1];
            const auto& SourceAlpha = DisplayBlend->Inputs[2];
            auto* Albedo = Cast<UMaterialExpressionTextureSampleParameter2D>(SourceRGB.Input.Expression);
            const FExpressionInput* Opacity = Material->GetMaterial()->GetExpressionInputForProperty(MP_Opacity);
            const auto* WeightedAlpha = Opacity ? Cast<UMaterialExpressionMultiply>(Opacity->Expression) : nullptr;
            const auto* Alpha = Albedo && WeightedAlpha ? Albedo->GetOutput(WeightedAlpha->A.OutputIndex) : nullptr;
            const auto* Weight = WeightedAlpha ? Cast<UMaterialExpressionScalarParameter>(WeightedAlpha->B.Expression) : nullptr;
            TestTrue(TEXT("Display blend and UE additive opacity use the same authored source alpha"),
                SourceRGB.InputName == TEXT("SourceRGB") && SourceAlpha.InputName == TEXT("SourceAlpha") &&
                Albedo && Albedo->ParameterName == TextureParameter.Name && Alpha && Alpha->MaskA &&
                !Alpha->MaskR && !Alpha->MaskG && !Alpha->MaskB && Weight && Weight->ParameterName == WeightParameter.Name &&
                WeightedAlpha->A.Expression == Albedo && SourceAlpha.Input.Expression == WeightedAlpha);
        }
        else
        {
            const auto* Albedo = Cast<UMaterialExpressionTextureSampleParameter2D>(Emissive->B.Expression);
            TestTrue(TEXT("Unlit masked emissive uses the original BLP RGB"),
                Albedo && Albedo->ParameterName == TextureParameter.Name);
        }
    };

    const auto Stormwind = FWowDoodadManager::GetOrParseM2(StormwindLamp, &Mpq);
    auto* StormwindMesh = FWowDoodadManager::GetOrCreateStaticMesh(StormwindLamp, &Mpq, &Cache, true);
    if (!TestTrue(TEXT("Load both Stormwind lamp passes"), Stormwind && Stormwind->RenderPasses.Num() == 2) ||
        !TestNotNull(TEXT("Build Stormwind lamp mesh"), StormwindMesh)) return false;
    auto* Single = NewObject<UStaticMeshComponent>();
    Single->SetStaticMesh(StormwindMesh);
    WowDoodadMaterials::ApplyWmoPropMaterial(*Single, *Stormwind);
    CheckSlot(*Single, *Stormwind, 0, 0.f, BLEND_Masked,
        TEXT("World/Generic/Human/Passive Doodads/Lamps/StreetLamp.blp"), 1.f);
    CheckSlot(*Single, *Stormwind, 1, 1.f, BLEND_Masked,
        TEXT("Dungeons/Textures/Doodads/StormwindLampGlass.blp"), 1.f);

    const auto Lantern = FWowDoodadManager::GetOrParseM2(FoggedLantern, &Mpq);
    auto* LanternMesh = FWowDoodadManager::GetOrCreateStaticMesh(FoggedLantern, &Mpq, &Cache, true);
    if (!TestTrue(TEXT("Load the original fogged lantern pass"), Lantern && !Lantern->RenderPasses.IsEmpty()) ||
        !TestNotNull(TEXT("Build the fogged lantern mesh"), LanternMesh)) return false;
    auto* LanternComponent = NewObject<UStaticMeshComponent>();
    LanternComponent->SetStaticMesh(LanternMesh);
    WowDoodadMaterials::ApplyWmoPropMaterial(*LanternComponent, *Lantern);
    CheckSlot(*LanternComponent, *Lantern, 0, 1.f, BLEND_Additive,
        TEXT("World/Generic/NightElf/Passive Doodads/Lamps/GlowBlue32.blp"), 1.f);

    const auto Kalidar = FWowDoodadManager::GetOrParseM2(KalidarLamp, &Mpq);
    auto* BaseMesh = FWowDoodadManager::GetOrCreateStaticMesh(KalidarLamp, &Mpq, &Cache);
    auto* KalidarMesh = FWowDoodadManager::GetOrCreateStaticMesh(KalidarLamp, &Mpq, &Cache, true);
    if (!TestTrue(TEXT("Load all three Kalidar lamp passes"), Kalidar && Kalidar->RenderPasses.Num() == 3) ||
        !TestNotNull(TEXT("Build Kalidar lamp mesh"), KalidarMesh)) return false;
    if (!TestNotNull(TEXT("The ordinary Kalidar mesh is available separately"), BaseMesh)) return false;
    TestTrue(TEXT("WMO AlphaKey uses a distinct cached mesh"), KalidarMesh != BaseMesh);
    TestTrue(TEXT("A subsequent WMO placement reuses that mesh"),
        FWowDoodadManager::GetOrCreateStaticMesh(KalidarLamp, &Mpq, &Cache, true) == KalidarMesh);
    TestTrue(TEXT("An ordinary placement reuses the ordinary mesh"),
        FWowDoodadManager::GetOrCreateStaticMesh(KalidarLamp, &Mpq, &Cache) == BaseMesh);
    const int32 AlphaKeyIndex = Kalidar->RenderPasses[0].TextureIndex;
    if (!TestTrue(TEXT("Kalidar AlphaKey has an authored BLP"), Kalidar->TexturePaths.IsValidIndex(AlphaKeyIndex))) return false;
    const FString& AlphaKeyPath = Kalidar->TexturePaths[AlphaKeyIndex];
    UTexture2D* BaseTexture = Cache.FindTexture(AlphaKeyPath);
    UTexture* BaseBound = nullptr;
    TestTrue(TEXT("Ordinary mesh retains its original base-only BLP despite the WMO cache entry"),
        BaseTexture && BaseTexture->GetNumMips() == 1 && BaseMesh->GetMaterial(0) &&
        BaseMesh->GetMaterial(0)->GetTextureParameterValue(TextureParameter, BaseBound) && BaseBound == BaseTexture);

    auto* Instanced = NewObject<UInstancedStaticMeshComponent>();
    Instanced->SetStaticMesh(KalidarMesh);
    Instanced->SetNumCustomDataFloats(4);
    WowDoodadMaterials::ApplyWmoPropMaterial(*Instanced, *Kalidar);
    CheckSlot(*Instanced, *Kalidar, 0, 0.f, BLEND_Masked,
        TEXT("World/Generic/NightElf/Passive Doodads/Lamps/KalidarLampPost_256.blp"), 1.f, true);
    CheckSlot(*Instanced, *Kalidar, 1, 1.f, BLEND_Additive,
        TEXT("World/Generic/NightElf/Passive Doodads/Lamps/GlowBlue32.blp"), 1.f);
    CheckSlot(*Instanced, *Kalidar, 2, 1.f, BLEND_Additive, TEXT("Spells/LensFlare1A.blp"), 7209.f / 32767.f);

    TestEqual(TEXT("An instanced Kalidar placement has its own global animation origin"), Instanced->NumCustomDataFloats, 5);
    for (int32 Slot = 1; Slot < 3; ++Slot)
    {
        const FM2RenderPass& Pass = Kalidar->RenderPasses[Slot];
        const FM2Vertex& Vertex = Kalidar->Vertices[Kalidar->Indices[Kalidar->Submeshes[Pass.SubmeshIndex].StartTriangle]];
        const FM2Bone& Bone = Kalidar->Bones[Vertex.BoneIndices[0]];
        TestEqual(TEXT("Kalidar glow is weighted to an authored root spherical billboard"), Bone.Flags & 0x78, 8u);
        const FLinearColor ExpectedPivot(Bone.PivotPoint.Y * FWowCoordinate::SCALE, Bone.PivotPoint.X * FWowCoordinate::SCALE,
            Bone.PivotPoint.Z * FWowCoordinate::SCALE, 1.f);
        FLinearColor Pivot;
        TestTrue(TEXT("Material gets the model-space billboard pivot after coordinate conversion"),
            Instanced->GetMaterial(Slot)->GetVectorParameterValue(FMaterialParameterInfo(TEXT("BillboardPivot")), Pivot) &&
            Pivot.Equals(ExpectedPivot));
        FLinearColor Track;
        TestTrue(TEXT("Glow follows the six linear keys of the 3267 ms global sequence"),
            Instanced->GetMaterial(Slot)->GetVectorParameterValue(FMaterialParameterInfo(TEXT("BillboardTrack")), Track) &&
            Track.R == 6.f && Track.G == 3267.f && Track.B == 1.f);
        UTexture* Curve = nullptr;
        TestTrue(TEXT("Material binds an exact float key table for vertex-stage lookup"),
            Instanced->GetMaterial(Slot)->GetTextureParameterValue(FMaterialParameterInfo(TEXT("BillboardKeys")), Curve) &&
            Cast<UTexture2D>(Curve) && Cast<UTexture2D>(Curve)->GetSizeX() == 6 && !Curve->SRGB);
    }
    TestTrue(TEXT("WMO glow bounds enclose the camera-facing billboard across scale phases"),
        KalidarMesh->GetBounds().BoxExtent.X > BaseMesh->GetBounds().BoxExtent.X);
    FM2Data Mixed = *Kalidar;
    const FM2RenderPass& Glow = Mixed.RenderPasses[1];
    auto& Vertex = Mixed.Vertices[Mixed.Indices[Mixed.Submeshes[Glow.SubmeshIndex].StartTriangle]];
    Vertex.BoneWeights[0] = 128;
    Vertex.BoneWeights[1] = 127;
    auto* Blended = NewObject<UStaticMeshComponent>();
    Blended->SetStaticMesh(KalidarMesh);
    WowDoodadMaterials::ApplyWmoPropMaterial(*Blended, Mixed);
    FLinearColor BlendedPivot;
    TestTrue(TEXT("A mixed-weight batch keeps static geometry"),
        Blended->GetMaterial(1)->GetVectorParameterValue(FMaterialParameterInfo(TEXT("BillboardPivot")), BlendedPivot) &&
        BlendedPivot.A == 0.f);
    Mixed.AnimationTracks.Reset();
    WowDoodadMaterials::ApplyWmoPropMaterial(*Blended, Mixed);
    FLinearColor StaticPivot;
    FLinearColor StaticTrack;
    TestTrue(TEXT("A keyless spherical batch still faces the camera at unit scale"),
        Blended->GetMaterial(2)->GetVectorParameterValue(FMaterialParameterInfo(TEXT("BillboardPivot")), StaticPivot) &&
        StaticPivot.A == 1.f &&
        Blended->GetMaterial(2)->GetVectorParameterValue(FMaterialParameterInfo(TEXT("BillboardTrack")), StaticTrack) &&
        StaticTrack.R == 0.f);
    return true;
}

#endif
