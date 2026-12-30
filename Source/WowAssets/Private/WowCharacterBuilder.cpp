#include "WowCharacterBuilder.h"
#include "WowM2Cache.h"
#include "WowM2EmitterComponent.h"
#include "UObject/StrongObjectPtr.h"
#include "Misc/ScopeExit.h"
#include "WowSkeletalMeshBuilder.h"
#include "WowCharacterTexture.h"
#include "WowEquipmentManager.h"
#include "WowRuntimeMeshMaterials.h"
#include "WowAssetCache.h"
#include "WowTextureFactory.h"
#include "WowAnimationController.h"
#include "Mpq/MpqManager.h"
#include "Formats/M2Parser.h"
#include "Formats/M2Types.h"
#include "Formats/BlpParser.h"
#include "Formats/BlpTypes.h"
#include "Formats/Dbc/DbcStore.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "Animation/AnimSequence.h"

#include "Animation/Skeleton.h"
#include "GameFramework/Actor.h"
#include "Engine/World.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "ProceduralMeshComponent.h"
#include "Coord/WowCoordinate.h"
#include "UObject/SoftObjectPath.h"
#include "Misc/PackageName.h"
#include "UObject/SavePackage.h"
#if WITH_EDITOR
#include "Materials/MaterialExpressionTextureSampleParameter2D.h"
#include "Materials/MaterialExpressionTextureCoordinate.h"
#include "Materials/MaterialExpressionConstant.h"
#include "UObject/UObjectGlobals.h"
#include "ShaderCompiler.h"
#endif

DEFINE_LOG_CATEGORY_STATIC(LogWowCharacter, Log, All);

// Parsed M2 cache (shared with doodad manager via static)
static FWowM2Cache CharM2Cache(64ull*1024*1024);
static FCriticalSection CharCacheLock;
FWowM2CacheStats FWowCharacterBuilder::GetParsedCacheStats() {FScopeLock Lock(&CharCacheLock); return CharM2Cache.GetStats();}
static TMap<FString, TWeakObjectPtr<USkeleton>> CharSkeletonCache;

static TMap<FString, TArray<FGeosetSectionInfo>> CharGeosetCache;

namespace
{
UMaterial* GetCharacterMaterial()
{
    static TStrongObjectPtr<UMaterial> Retained;
    if(Retained.IsValid()) return Retained.Get();
    UMaterial* CachedMat=nullptr; ON_SCOPE_EXIT {Retained.Reset(CachedMat);};

    // Try loading a pre-compiled version first
    const TCHAR* MatPaths[] = {
        TEXT("/Game/Wow/Materials/M_WowCharacter"),
        TEXT("/Game/Materials/M_WowCharacter")
    };
    for (const TCHAR* Path : MatPaths)
    {
        FSoftObjectPath MatPath(FString(Path) + TEXT(".") + FPaths::GetBaseFilename(Path));
        if (MatPath.ResolveObject() || FPackageName::DoesPackageExist(MatPath.GetLongPackageName()))
        {
            CachedMat = LoadObject<UMaterial>(nullptr, Path);
            if (CachedMat)
            {
                UE_LOG(LogWowCharacter, Log, TEXT("Loaded character material from %s"), Path);
#if WITH_EDITOR
                if (!CachedMat->IsComplete())
                {
                    CachedMat->ForceRecompileForRendering();
                    if (GShaderCompilingManager)
                        GShaderCompilingManager->FinishAllCompilation();
                }
#endif
                return CachedMat;
            }
        }
    }

#if WITH_EDITOR
    UE_LOG(LogWowCharacter, Log, TEXT("Creating character material (UV0-based, DefaultLit with PBR)"));

    UPackage* MatPackage = CreatePackage(TEXT("/Game/Materials/M_WowCharacter"));
    CachedMat = NewObject<UMaterial>(MatPackage, TEXT("M_WowCharacter"),
        RF_Public | RF_Standalone);
    CachedMat->SetShadingModel(MSM_DefaultLit);
    CachedMat->BlendMode = BLEND_Masked; // Alpha cutout for hair transparency
    CachedMat->TwoSided = true;          // Hair and some body parts need two-sided
    CachedMat->bUsedWithSkeletalMesh = true;

    UTexture2D* WhiteTex = LoadObject<UTexture2D>(nullptr, TEXT("/Engine/EngineResources/WhiteSquareTexture"));
    auto& Expressions = CachedMat->GetExpressionCollection();

    // UV0 for texture sampling
    auto* TexCoord = NewObject<UMaterialExpressionTextureCoordinate>(CachedMat);
    TexCoord->CoordinateIndex = 0;
    TexCoord->MaterialExpressionEditorX = -400;
    TexCoord->MaterialExpressionEditorY = 0;
    Expressions.AddExpression(TexCoord);

    auto* TextureSampler = NewObject<UMaterialExpressionTextureSampleParameter2D>(CachedMat);
    TextureSampler->ParameterName = TEXT("BaseTexture");
    TextureSampler->SamplerType = SAMPLERTYPE_Color;
    TextureSampler->Texture = WhiteTex;
    TextureSampler->Coordinates.Connect(0, TexCoord);
    TextureSampler->MaterialExpressionEditorX = -200;
    TextureSampler->MaterialExpressionEditorY = 0;
    Expressions.AddExpression(TextureSampler);

    // DefaultLit: connect texture to BaseColor and alpha to OpacityMask
    CachedMat->GetEditorOnlyData()->BaseColor.Connect(0, TextureSampler);
    CachedMat->GetEditorOnlyData()->OpacityMask.Connect(4, TextureSampler); // Output 4 = Alpha

    // Add Roughness constant (1.0 = fully rough, no specular highlights)
    auto* RoughnessConstant = NewObject<UMaterialExpressionConstant>(CachedMat);
    RoughnessConstant->R = 1.0f;
    RoughnessConstant->MaterialExpressionEditorX = -200;
    RoughnessConstant->MaterialExpressionEditorY = 100;
    Expressions.AddExpression(RoughnessConstant);
    CachedMat->GetEditorOnlyData()->Roughness.Connect(0, RoughnessConstant);

    // Add Metallic constant
    auto* MetallicConstant = NewObject<UMaterialExpressionConstant>(CachedMat);
    MetallicConstant->R = 0.0f;
    MetallicConstant->MaterialExpressionEditorX = -200;
    MetallicConstant->MaterialExpressionEditorY = 200;
    Expressions.AddExpression(MetallicConstant);
    CachedMat->GetEditorOnlyData()->Metallic.Connect(0, MetallicConstant);

    // Add Specular constant (0.0 = no specular, WoW-style diffuse only)
    auto* SpecularConstant = NewObject<UMaterialExpressionConstant>(CachedMat);
    SpecularConstant->R = 0.0f;
    SpecularConstant->MaterialExpressionEditorX = -200;
    SpecularConstant->MaterialExpressionEditorY = 300;
    Expressions.AddExpression(SpecularConstant);
    CachedMat->GetEditorOnlyData()->Specular.Connect(0, SpecularConstant);

    CachedMat->PreEditChange(nullptr);
    CachedMat->PostEditChange();
    CachedMat->ForceRecompileForRendering();

    // Block until shader compilation is done — otherwise skeletal meshes render black
    if (GShaderCompilingManager)
    {
        UE_LOG(LogWowCharacter, Log, TEXT("Waiting for character material shader compilation..."));
        GShaderCompilingManager->FinishAllCompilation();
        UE_LOG(LogWowCharacter, Log, TEXT("Character material compiled, IsComplete=%d"),
            CachedMat->IsComplete() ? 1 : 0);
    }

    // Save to disk so it persists for subsequent launches
    {
        FString PackageFilename = FPackageName::LongPackageNameToFilename(
            TEXT("/Game/Materials/M_WowCharacter"), FPackageName::GetAssetPackageExtension());
        FSavePackageArgs SaveArgs;
        SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
        UPackage::SavePackage(MatPackage, CachedMat, *PackageFilename, SaveArgs);
        UE_LOG(LogWowCharacter, Log, TEXT("Saved character material to: %s"), *PackageFilename);
    }
#endif

    if (!CachedMat)
    {
        CachedMat = UMaterial::GetDefaultMaterial(MD_Surface);
    }
    return CachedMat;
}

UTexture2D* LoadBlpTexture(FMpqManager* Mpq, FWowAssetCache* Cache, const FString& TexturePath)
{
    if (!Mpq || TexturePath.IsEmpty())
    {
        return nullptr;
    }

    // The same BLP can also be loaded as a single-level interface image.
    const FString CacheKey = TEXT("ModelSkin_") + TexturePath;
    if (Cache)
    {
        if (UTexture2D* Cached = Cache->FindTexture(CacheKey))
        {
            return Cached;
        }
    }

    TArray<uint8> BlpRaw;
    if (!Mpq->ReadFile(TexturePath, BlpRaw))
    {
        return nullptr;
    }

    FBlpTexture BlpData = FBlpParser::Parse(BlpRaw);
    if (!BlpData.bIsValid)
    {
        return nullptr;
    }

    UTexture2D* Texture = FWowTextureFactory::CreateTexture(BlpData, CacheKey, true);
    if (Texture && Cache)
    {
        Cache->CacheTexture(CacheKey, Texture);
    }
    return Texture;
}

void ApplyCharacterMaterial(UPrimitiveComponent* Component, int32 Slot, UMaterialInterface* BaseMaterial,
    UMaterialInterface* AlphaMaterial, UTexture2D* Texture, float DisplayOpacity, const FM2RenderPass* Pass = nullptr)
{
    auto* MID = UMaterialInstanceDynamic::Create(AlphaMaterial ? AlphaMaterial : BaseMaterial, Component);
    if (Texture)
        MID->SetTextureParameterValue(TEXT("BaseTexture"), Texture);
    if (AlphaMaterial)
    {
        MID->SetScalarParameterValue(FWowRuntimeMeshMaterials::DisplayOpacityParameter, DisplayOpacity);
        if (Pass)
        {
            MID->SetScalarParameterValue(TEXT("TextureAlphaMode"), FMath::Min(Pass->BlendMode, uint16(2)));
            MID->SetScalarParameterValue(TEXT("TextureAlphaCutoff"), 224.0f / 255.0f);
            MID->SetScalarParameterValue(TEXT("ShowBackfaces"), (Pass->Flags & 4) ? 1.0f : 0.0f);
        }
    }
    Component->SetMaterial(Slot, MID);
}

UTexture2D* LoadHairTexture(FMpqManager* Mpq, FWowAssetCache* Cache,
    const FWowCharacterTexture::FCustomization& Customization)
{
    for (const FCharSectionsDbcEntry& Entry : FDbcStore::Get().CharSections().GetAll())
    {
        if (Entry.RaceID == Customization.RaceId && Entry.SexID == Customization.Gender &&
            Entry.Type == 3 && Entry.Variation == Customization.HairStyle &&
            Entry.Color == Customization.HairColor && !Entry.Textures[0].IsEmpty())
        {
            return LoadBlpTexture(Mpq, Cache, Entry.Textures[0]);
        }
    }
    return nullptr;
}

UTexture2D* ResolveCreatureTextureOverride(FMpqManager* Mpq, FWowAssetCache* Cache,
    const FString& ModelPath, const FString& TexturePath)
{
    if (TexturePath.IsEmpty())
    {
        return nullptr;
    }

    FString ResolvedPath = TexturePath;
    ResolvedPath.ReplaceInline(TEXT("/"), TEXT("\\"));
    if (!ResolvedPath.EndsWith(TEXT(".blp"), ESearchCase::IgnoreCase))
    {
        ResolvedPath += TEXT(".blp");
    }

    if (UTexture2D* Texture = LoadBlpTexture(Mpq, Cache, ResolvedPath))
    {
        return Texture;
    }

    FString RelativePath = FPaths::Combine(FPaths::GetPath(ModelPath), FPaths::GetCleanFilename(ResolvedPath));
    RelativePath.ReplaceInline(TEXT("/"), TEXT("\\"));
    return LoadBlpTexture(Mpq, Cache, RelativePath);
}
}

TMap<uint16, uint16> FWowCharacterBuilder::ComputeDefaultGeosets(const FWowCharacterTexture::FCustomization& Customization)
{
    TMap<uint16, uint16> Result;
    const FDbcStore& Dbc = FDbcStore::Get();

    // WMV defaults ALL groups to variant 1. Variant 0 = hide entire group.
    // GeosetId = group*100 + variant. Group 0 variant 1 = geosetId 1 (body mesh).

    // Group 0 (CG_SKIN_OR_HAIRSTYLE): Hair mesh is in group 0!
    // GeosetId=0 (base body) always visible via special case in mesh filter.
    // Hair geoset ID from CharHairGeosets sets which additional group 0 variant to show.
    {
        const FCharHairGeosetsDbcEntry* HairEntry = Dbc.CharHairGeosets().GetByRaceGenderVariation(
            Customization.RaceId, Customization.Gender, Customization.HairStyle);

        uint16 HairVariant = 1; // Default: variant 1 = basic body
        if (HairEntry)
        {
            HairVariant = static_cast<uint16>(FMath::Max(1u,HairEntry->GeosetID));
            UE_LOG(LogWowCharacter, Log, TEXT("Hair geoset: Race=%d Gender=%d Style=%d → group 0 variant %d"),
                Customization.RaceId, Customization.Gender, Customization.HairStyle, HairVariant);
        }
        Result.Add(0, HairVariant);
    }

    // Original SetBeardStyle: beard, moustache, sideburn, jewellery, eyes.
    // Zero is an authored variant and must not be replaced with variant one.
    {
        const FCharacterFacialHairStylesDbcEntry* FacialEntry = Dbc.CharacterFacialHairStyles().GetByRaceGenderVariation(
            Customization.RaceId, Customization.Gender, Customization.FacialHairStyle);

        if (FacialEntry)
        {
            Result.Add(1, static_cast<uint16>(FacialEntry->Geosets[0]));
            Result.Add(3, static_cast<uint16>(FacialEntry->Geosets[1]));
            Result.Add(2, static_cast<uint16>(FacialEntry->Geosets[2]));
            Result.Add(16,static_cast<uint16>(FacialEntry->Geosets[3]));
            Result.Add(17,static_cast<uint16>(FacialEntry->Geosets[4]));
        }
        else
        {
            Result.Add(1, 1);
            Result.Add(2, 1);
            Result.Add(3, 1);
        }
    }
    Result.Add(4, 1);  // Forearms/gloves: variant 1 = bare forearms
    Result.Add(5, 1);  // Shins/boots: variant 1 = bare shins
    Result.Add(6, 1);  // Tail/misc
    Result.Add(7, 2);  // Ears: visible (WMV uses 2)
    Result.Add(8, 1);  // Wristbands/sleeves
    Result.Add(9, 1);  // Kneepads
    Result.Add(10, 1); // Chest
    Result.Add(11, 1); // Pants lower
    Result.Add(12, 1); // Tabard
    Result.Add(13, 1); // Trousers
    Result.Add(14, 1); // Loincloth
    Result.Add(15, 1); // Cape

    for (uint16 g = 16; g <= 18; ++g)
        if(!Result.Contains(g)) Result.Add(g, 1);
    bool EyeGlow=Customization.ClassId==6;
    for(const auto& Face:Dbc.CharSections().GetAll())
        if(Face.RaceID==Customization.RaceId && Face.SexID==Customization.Gender && Face.Type==1 &&
            Face.Variation==Customization.FaceVariation && Face.Color==Customization.SkinColor && (Face.Flags&4)) {EyeGlow=true;break;}
    if(EyeGlow) Result.Add(17,3); // Original GeosRenderPrep, geoset 1703.

    return Result;
}

TMap<uint16, uint16> FWowCharacterBuilder::ComputeGeosetWithEquipment(
    const FWowCharacterTexture::FCustomization& Customization,
    const FBodyEquipment& BodyEquipment)
{
    // Start with default geosets based on customization
    TMap<uint16, uint16> Result = ComputeDefaultGeosets(Customization);

    const FDbcStore& Dbc = FDbcStore::Get();

    // Apply equipment geoset changes
    auto ApplyEquipmentGeoset = [&](uint32 DisplayId, auto GeosetModifier) {
        if (DisplayId == 0) return;

        const FItemDisplayInfoDbcEntry* Item = Dbc.ItemDisplayInfo().GetById(DisplayId);
        if (!Item) return;

        GeosetModifier(Item, Result);
    };

    ApplyEquipmentGeoset(BodyEquipment.HelmetDisplayId, [&](const FItemDisplayInfoDbcEntry* Item, TMap<uint16, uint16>& Geosets)
    {
        if (Customization.Gender > 1 || Customization.RaceId >= 32 || Item->ModelNames[0].IsEmpty()) return;
        const auto* Visibility = Dbc.ItemDisplayInfo().GetHelmetVisibility(Item->HelmetGeosetVis[Customization.Gender]);
        if (!Visibility) return;
        // In HelmetGeosetVisData, bits are indexed by race ID. The concealed
        // variant is 1 for hair, beard, sideburns, moustache, ears, jewellery and eyes.
        static constexpr uint16 Groups[] = {0, 1, 2, 3, 7, 16, 17};
        for (int32 Index = 0; Index < UE_ARRAY_COUNT(Groups); ++Index)
            if (Visibility->HideForRaces[Index] & (1u << Customization.RaceId))
                Geosets.Add(Groups[Index], 1);
    });

    // Check if wearing a robe (determines if pants geosets should be skipped)
    bool bIsWearingRobe = BodyEquipment.bIsRobeEquipped;
    if (!bIsWearingRobe && BodyEquipment.ChestDisplayId > 0)
    {
        const FItemDisplayInfoDbcEntry* ChestItem = Dbc.ItemDisplayInfo().GetById(BodyEquipment.ChestDisplayId);
        if (ChestItem && ChestItem->GeosetGroups[2] > 0)
        {
            bIsWearingRobe = true;
            UE_LOG(LogWowCharacter, Log, TEXT("Chest DisplayID %d detected as robe (GeosetGroups[2]=%d)"),
                BodyEquipment.ChestDisplayId, ChestItem->GeosetGroups[2]);
        }
    }

    // CHEST: Apply chest item geosets according to WMVx formula
    ApplyEquipmentGeoset(BodyEquipment.ChestDisplayId, [](const FItemDisplayInfoDbcEntry* Item, TMap<uint16, uint16>& Geosets) {
        // geosetGroup[0] → CG_SLEEVES (group 8)
        if (Item->GeosetGroups[0] > 0)
        {
            Geosets.Add(8, static_cast<uint16>(Item->GeosetGroups[0] + 1));
        }
        // geosetGroup[1] → CG_CHEST (group 10)
        if (Item->GeosetGroups[1] > 0)
        {
            Geosets.Add(10, static_cast<uint16>(Item->GeosetGroups[1] + 1));
        }
        // geosetGroup[2] → CG_TROUSERS (group 13) for robes
        if (Item->GeosetGroups[2] > 0)
        {
            Geosets.Add(13, static_cast<uint16>(Item->GeosetGroups[2] + 1));
        }
    });

    // SHIRT: Also affects CG_SLEEVES
    ApplyEquipmentGeoset(BodyEquipment.ShirtDisplayId, [](const FItemDisplayInfoDbcEntry* Item, TMap<uint16, uint16>& Geosets) {
        if (Item->GeosetGroups[0] > 0)
        {
            Geosets.Add(8, static_cast<uint16>(Item->GeosetGroups[0] + 1));
        }
    });

    // PANTS: Only apply if NOT wearing a robe
    if (!bIsWearingRobe)
    {
        ApplyEquipmentGeoset(BodyEquipment.PantsDisplayId, [](const FItemDisplayInfoDbcEntry* Item, TMap<uint16, uint16>& Geosets) {
            // geosetGroup[0] → CG_PANTS (group 11)
            if (Item->GeosetGroups[0] > 0)
            {
                Geosets.Add(11, static_cast<uint16>(Item->GeosetGroups[0] + 1));
            }
            // geosetGroup[1] → CG_KNEEPADS (group 9)
            if (Item->GeosetGroups[1] > 0)
            {
                Geosets.Add(9, static_cast<uint16>(Item->GeosetGroups[1] + 1));
            }
            // geosetGroup[2] → CG_TROUSERS (group 13) for pants
            if (Item->GeosetGroups[2] > 0)
            {
                Geosets.Add(13, static_cast<uint16>(Item->GeosetGroups[2] + 1));
            }
        });
    }

    // GLOVES: CG_GLOVES (group 4)
    ApplyEquipmentGeoset(BodyEquipment.GlovesDisplayId, [](const FItemDisplayInfoDbcEntry* Item, TMap<uint16, uint16>& Geosets) {
        if (Item->GeosetGroups[0] > 0)
        {
            Geosets.Add(4, static_cast<uint16>(Item->GeosetGroups[0] + 1));
        }
    });

    // BOOTS: CG_BOOTS (group 5) and CG_FEET (group 20)
    ApplyEquipmentGeoset(BodyEquipment.BootsDisplayId, [](const FItemDisplayInfoDbcEntry* Item, TMap<uint16, uint16>& Geosets) {
        // geosetGroup[0] → CG_BOOTS (group 5)
        if (Item->GeosetGroups[0] > 0)
        {
            Geosets.Add(5, static_cast<uint16>(Item->GeosetGroups[0] + 1));
        }
        // geosetGroup[1] → CG_FEET (group 20)
        if (Item->GeosetGroups[1] > 0)
        {
            Geosets.Add(20, static_cast<uint16>(Item->GeosetGroups[1] + 1));
        }
    });

    // BRACERS: May have additional geosets beyond just affecting sleeves
    ApplyEquipmentGeoset(BodyEquipment.BracersDisplayId, [](const FItemDisplayInfoDbcEntry* Item, TMap<uint16, uint16>& Geosets) {
        // geosetGroup[0] → CG_SLEEVES (group 8) - bracers can modify sleeves
        if (Item->GeosetGroups[0] > 0)
        {
            Geosets.Add(8, static_cast<uint16>(Item->GeosetGroups[0] + 1));
        }
        // geosetGroup[1] → CG_HAND_ATTACHMENT (group 23) potentially
        if (Item->GeosetGroups[1] > 0)
        {
            Geosets.Add(23, static_cast<uint16>(Item->GeosetGroups[1] + 1));
        }
    });

    // BELT: CG_BELT (group 18)
    ApplyEquipmentGeoset(BodyEquipment.BeltDisplayId, [](const FItemDisplayInfoDbcEntry* Item, TMap<uint16, uint16>& Geosets) {
        if (Item->GeosetGroups[0] > 0)
        {
            Geosets.Add(18, static_cast<uint16>(Item->GeosetGroups[0] + 1));
        }
    });

    // TABARD: CG_TABARD (group 12) - typically variant 1 when equipped
    ApplyEquipmentGeoset(BodyEquipment.TabardDisplayId, [](const FItemDisplayInfoDbcEntry* Item, TMap<uint16, uint16>& Geosets) {
        if (Item->GeosetGroups[0] > 0)
        {
            Geosets.Add(12, static_cast<uint16>(Item->GeosetGroups[0] + 1));
        }
        else
        {
            // Default to variant 1 if no specific geoset
            Geosets.Add(12, 1);
        }
    });

    // CAPE: CG_CLOAK (group 15)
    ApplyEquipmentGeoset(BodyEquipment.CapeDisplayId, [](const FItemDisplayInfoDbcEntry* Item, TMap<uint16, uint16>& Geosets) {
        if (Item->GeosetGroups[0] > 0)
        {
            Geosets.Add(15, static_cast<uint16>(Item->GeosetGroups[0] + 1));
        }
    });

    if (bIsWearingRobe)
    {
        UE_LOG(LogWowCharacter, Log, TEXT("Robe equipped (DisplayID %d): Using robe trousers geoset, skipping pants geosets"),
            BodyEquipment.ChestDisplayId);
    }

    return Result;
}

void FWowCharacterBuilder::ApplyGeosetVisibility(USkeletalMeshComponent* MeshComp,
    const TArray<FGeosetSectionInfo>& GeosetInfo,
    const TMap<uint16, uint16>& VisibleGeosets)
{
    if (!MeshComp || GeosetInfo.Num() == 0)
    {
        return;
    }

    int32 VisibleCount = 0;
    int32 HiddenCount = 0;

    // Debug: log all sections and rules
    UE_LOG(LogWowCharacter, Log, TEXT("ApplyGeosetVisibility: %d sections, %d rules"), GeosetInfo.Num(), VisibleGeosets.Num());
    for (const FGeosetSectionInfo& Info : GeosetInfo)
    {
        UE_LOG(LogWowCharacter, Verbose, TEXT("  Section %d: geosetId=%d group=%d variant=%d"),
            Info.SectionIndex, Info.GeosetId, Info.GeosetGroup, Info.GeosetVariant);
    }
    for (const auto& Rule : VisibleGeosets)
    {
        UE_LOG(LogWowCharacter, Log, TEXT("  Rule: group %d → show variant %d"), Rule.Key, Rule.Value);
    }

    for (const FGeosetSectionInfo& Info : GeosetInfo)
    {
        bool bShouldBeVisible = true; // Default: show unless explicitly filtered

        if (Info.GeosetId == 0)
        {
            // GeosetId 0 = base body mesh in 3.3.5 M2, always visible
            bShouldBeVisible = true;
        }
        else
        {
            const uint16* DesiredVariant = VisibleGeosets.Find(Info.GeosetGroup);
            if (DesiredVariant)
            {
                // For groups with a rule, show only the matching variant
                bShouldBeVisible = (Info.GeosetVariant == *DesiredVariant);
                if (!bShouldBeVisible)
                {
                    UE_LOG(LogWowCharacter, Log, TEXT("  HIDING section %d: group=%d has variant=%d but rule wants %d"),
                        Info.SectionIndex, Info.GeosetGroup, Info.GeosetVariant, *DesiredVariant);
                }
            }
            // else: Groups not in our rule set: show by default (creatures, etc.)
        }

        // MaterialID = SectionIndex since we have one material slot per section.
        // SectionIndex param = INDEX_NONE means use MaterialID directly.
        MeshComp->ShowMaterialSection(Info.SectionIndex, Info.SectionIndex, bShouldBeVisible, 0);

        if (bShouldBeVisible)
        {
            VisibleCount++;
        }
        else
        {
            HiddenCount++;
        }
    }

    UE_LOG(LogWowCharacter, Log, TEXT("Applied geoset visibility: %d visible, %d hidden (of %d sections)"),
        VisibleCount, HiddenCount, GeosetInfo.Num());

    // Debug: Log all geoset groups found for verification
    if (GeosetInfo.Num() > 0)
    {
        TSet<uint16> UniqueGroups;
        for (const FGeosetSectionInfo& Info : GeosetInfo)
        {
            UniqueGroups.Add(Info.GeosetGroup);
        }
        UE_LOG(LogWowCharacter, Verbose, TEXT("Character geoset groups present: %s"),
            *FString::JoinBy(UniqueGroups.Array(), TEXT(", "), [](uint16 Group) { return FString::FromInt(Group); }));
    }
}

FString FWowCharacterBuilder::GetCharacterModelPath(ERace Race, EGender Gender)
{
    const FDbcStore& Dbc = FDbcStore::Get();
    uint32 RaceId = static_cast<uint32>(Race);
    const FChrRacesDbcEntry* RaceEntry = Dbc.ChrRaces().GetById(RaceId);

    if (!RaceEntry)
    {
        UE_LOG(LogWowCharacter, Warning, TEXT("Unknown race ID %d"), RaceId);
        return FString();
    }

    FString RaceStr = RaceEntry->ClientFileString;
    FString GenderStr = (Gender == EGender::Male) ? TEXT("Male") : TEXT("Female");

    return FString::Printf(TEXT("Character\\%s\\%s\\%s%s.m2"), *RaceStr, *GenderStr, *RaceStr, *GenderStr);
}

AActor* FWowCharacterBuilder::SpawnCharacter(UWorld* World, FMpqManager* Mpq, FWowAssetCache* Cache,
    ERace Race, EGender Gender, const FVector& Location, const FRotator& Rotation)
{
    FString ModelPath = GetCharacterModelPath(Race, Gender);
    if (ModelPath.IsEmpty()) return nullptr;

    UE_LOG(LogWowCharacter, Log, TEXT("Spawning character: Race=%d Gender=%d Model=%s"),
        static_cast<int32>(Race), static_cast<int32>(Gender), *ModelPath);

    // Build composite texture with default customization
    FWowCharacterTexture::FCustomization Cust;
    Cust.RaceId = static_cast<uint32>(Race);
    Cust.Gender = static_cast<uint32>(Gender);
    UTexture2D* CompositeTex = FWowCharacterTexture::BuildCompositeTexture(Mpq, Cache, Cust);

    return SpawnM2Actor(World, Mpq, Cache, ModelPath, Location, Rotation, 1.0f, CompositeTex, &Cust);
}

void FWowCharacterBuilder::AddCharacterEquipment(FCharacterParams& Params, uint32 DisplayId,
    uint32 InventoryType, uint8 Slot)
{
    if (!DisplayId) return;

    using Point = FWowEquipmentManager::EAttachmentPoint;
    switch (InventoryType)
    {
    case 1:
        Params.Equipment.Add({DisplayId, Point::Helmet});
        break;
    case 3:
        Params.Equipment.Add({DisplayId, Point::RightShoulder});
        Params.Equipment.Add({DisplayId, Point::LeftShoulder});
        break;
    case 4:
        Params.BodyEquipment.ShirtDisplayId = DisplayId;
        break;
    case 5:
    case 20:
        Params.BodyEquipment.ChestDisplayId = DisplayId;
        Params.BodyEquipment.bIsRobeEquipped = InventoryType == 20;
        break;
    case 6:
        Params.BodyEquipment.BeltDisplayId = DisplayId;
        break;
    case 7:
        Params.BodyEquipment.PantsDisplayId = DisplayId;
        break;
    case 8:
        Params.BodyEquipment.BootsDisplayId = DisplayId;
        break;
    case 9:
        Params.BodyEquipment.BracersDisplayId = DisplayId;
        break;
    case 10:
        Params.BodyEquipment.GlovesDisplayId = DisplayId;
        break;
    case 16:
        Params.BodyEquipment.CapeDisplayId = DisplayId;
        break;
    case 19:
        Params.BodyEquipment.TabardDisplayId = DisplayId;
        break;
    case 13:
    case 14:
    case 15:
    case 17:
    case 21:
    case 22:
    case 23:
    case 26:
    {
        constexpr uint8 OffHandSlot = 16;
        const bool bOffHand = Slot == OffHandSlot || InventoryType == 22 || InventoryType == 14 || InventoryType == 23;
        Params.Equipment.Add({DisplayId, bOffHand ? Point::LeftHand : Point::RightHand});
        break;
    }
    }
}

AActor* FWowCharacterBuilder::SpawnCharacterWithEquipment(UWorld* World, FMpqManager* Mpq, FWowAssetCache* Cache,
    const FCharacterParams& Params, const FVector& Location, const FRotator& Rotation)
{
    FString ModelPath = Params.ModelPathOverride.IsEmpty() ? GetCharacterModelPath(Params.Race, Params.Gender) : Params.ModelPathOverride;
    if (ModelPath.IsEmpty()) return nullptr;

    UE_LOG(LogWowCharacter, Log, TEXT("Spawning equipped character: Race=%d Gender=%d Equipment=%d slots"),
        static_cast<int32>(Params.Race), static_cast<int32>(Params.Gender), Params.Equipment.Num());

    // Build composite texture with full customization
    UTexture2D* CompositeTex = Params.BakedTexturePath.IsEmpty() ? nullptr : LoadBlpTexture(Mpq, Cache, Params.BakedTexturePath);
    const bool bUsingBakedTexture = CompositeTex != nullptr;
    if (!CompositeTex) CompositeTex = FWowCharacterTexture::BuildCompositeTexture(Mpq, Cache, Params.Customization);

    // Apply equipment texture overlays if body equipment is specified
    UTexture2D* FinalTex = CompositeTex;
    if (CompositeTex && !bUsingBakedTexture && (Params.BodyEquipment.ChestDisplayId > 0 || Params.BodyEquipment.PantsDisplayId > 0 ||
        Params.BodyEquipment.BootsDisplayId > 0 || Params.BodyEquipment.GlovesDisplayId > 0 ||
        Params.BodyEquipment.BracersDisplayId > 0 || Params.BodyEquipment.ShirtDisplayId > 0 ||
        Params.BodyEquipment.TabardDisplayId > 0 || Params.BodyEquipment.BeltDisplayId > 0))
    {
        // Get the composite texture data
        FTexture2DMipMap& Mip = CompositeTex->GetPlatformData()->Mips[0];
        const void* TextureData = Mip.BulkData.LockReadOnly();
        if (TextureData)
        {
            uint32 TexWidth = CompositeTex->GetSizeX();
            uint32 TexHeight = CompositeTex->GetSizeY();
            uint32 TextureSize = TexWidth * TexHeight * 4; // RGBA

            // Copy texture data to modifiable buffer
            TArray<uint8> CompositeBuffer;
            CompositeBuffer.SetNumUninitialized(TextureSize);
            FMemory::Memcpy(CompositeBuffer.GetData(), TextureData, TextureSize);
            Mip.BulkData.Unlock();

            // Apply equipment overlays
            FWowCharacterTexture::ApplyEquipmentOverlays(CompositeBuffer, TexWidth, TexHeight,
                Params.BodyEquipment, Mpq, Cache);

            // Keep the cached skin atlas immutable: NPC outfits must not leak
            // into other NPCs or the local player with the same customization.
            FinalTex = UTexture2D::CreateTransient(TexWidth, TexHeight, CompositeTex->GetPixelFormat());
            auto& OutputMip = FinalTex->GetPlatformData()->Mips[0];
            void* OutputData = OutputMip.BulkData.Lock(LOCK_READ_WRITE);
            FMemory::Memcpy(OutputData, CompositeBuffer.GetData(), TextureSize);
            OutputMip.BulkData.Unlock();
            FinalTex->UpdateResource();

            UE_LOG(LogWowCharacter, Log, TEXT("Applied equipment texture overlays to character"));
        }
        else
        {
            Mip.BulkData.Unlock();
        }
    }

    // Spawn base character with geoset visibility and equipment
    FBodyEquipment VisibleEquipment = Params.BodyEquipment;
    if (const auto* Helm = Params.Equipment.FindByPredicate([](const FEquipmentSlot& Slot)
        { return Slot.AttachPoint == FWowEquipmentManager::EAttachmentPoint::Helmet; }))
        VisibleEquipment.HelmetDisplayId = Helm->ItemDisplayId;
    AActor* Actor = SpawnM2Actor(World, Mpq, Cache, ModelPath, Location, Rotation, Params.Scale, FinalTex,
        &Params.Customization, &VisibleEquipment, nullptr, Params.DisplayOpacity);
    if (!Actor) return nullptr;

    // Attach equipment
    if (Params.Equipment.Num() > 0)
    {
        auto* Animation = GetAnimationController(Actor);
        USkeletalMeshComponent* MeshComp = Animation ? Animation->GetModelMesh() : Actor->FindComponentByClass<USkeletalMeshComponent>();
        if (MeshComp)
        {
            // Get the character's M2 data for attachment point bone lookup
            FString NormPath = ModelPath.ToLower();
            NormPath.ReplaceInline(TEXT("/"), TEXT("\\"));

            TSharedPtr<const FM2Data> CharM2;
            if(auto* Controller=GetAnimationController(Actor)) CharM2=Controller->GetRuntimeModel();
            {
                FScopeLock Lock(&CharCacheLock);
                TSharedPtr<FM2Data>* Found = CharM2Cache.Find(NormPath);
                if (!CharM2 && Found) CharM2 = *Found;
            }

            if (CharM2)
            {
                for (const FEquipmentSlot& Slot : Params.Equipment)
                {
                    if (Slot.ItemDisplayId == 0) continue;

                    USceneComponent* EquipComp = FWowEquipmentManager::AttachEquipment(
                        Mpq, Cache, Slot.ItemDisplayId, Slot.AttachPoint, MeshComp, *CharM2,
                        static_cast<uint32>(Params.Race), static_cast<uint32>(Params.Gender));

                    if (EquipComp)
                    {
                        UE_LOG(LogWowCharacter, Log, TEXT("Equipped item DisplayID=%d at attachment %d"),
                            Slot.ItemDisplayId, static_cast<uint32>(Slot.AttachPoint));
                    }
                }
            }
            else
            {
                UE_LOG(LogWowCharacter, Warning, TEXT("No cached M2 data for equipment attachment: %s"), *NormPath);
            }
        }
    }

    return Actor;
}

AActor* FWowCharacterBuilder::SpawnCreatureByDisplayId(UWorld* World, FMpqManager* Mpq, FWowAssetCache* Cache,
    uint32 DisplayId, const FVector& Location, const FRotator& Rotation)
{
    const FDbcStore& Dbc = FDbcStore::Get();
    const FCreatureDisplayInfoDbcEntry* DisplayInfo = Dbc.CreatureDisplayInfo().GetById(DisplayId);
    if (!DisplayInfo)
    {
        UE_LOG(LogWowCharacter, Warning, TEXT("Unknown CreatureDisplayInfo ID %d"), DisplayId);
        return nullptr;
    }

    const FCreatureModelDataDbcEntry* ModelData = Dbc.CreatureModelData().GetById(DisplayInfo->ModelID);
    if (!ModelData)
    {
        UE_LOG(LogWowCharacter, Warning, TEXT("Unknown CreatureModelData ID %d for display %d"),
            DisplayInfo->ModelID, DisplayId);
        return nullptr;
    }

    FString ModelPath = ModelData->ModelPath;
    if (ModelPath.IsEmpty()) return nullptr;

    if (ModelPath.EndsWith(TEXT(".mdx"), ESearchCase::IgnoreCase))
    {
        ModelPath = ModelPath.Left(ModelPath.Len() - 4) + TEXT(".m2");
    }

    const float Scale = DisplayInfo->Scale * ModelData->Scale;
    const float DisplayOpacity = FMath::Min(DisplayInfo->Opacity, 255u) / 255.0f;
    UE_LOG(LogWowCharacter, Log, TEXT("Spawning creature: DisplayID=%d Model=%s Scale=%.2f Opacity=%.4f"),
        DisplayId, *ModelPath, Scale, DisplayOpacity);

    if (const auto* Extra = Dbc.CreatureDisplayInfoExtra().GetById(DisplayInfo->ExtendedDisplayInfoID))
    {
        FCharacterParams Params;
        Params.Race = static_cast<ERace>(Extra->Race);
        Params.Gender = static_cast<EGender>(Extra->Gender);
        Params.Customization = {Extra->Race, Extra->Gender, Extra->Skin, Extra->Face,
            Extra->HairStyle, Extra->HairColor, Extra->FacialHair};
        Params.ModelPathOverride = ModelPath;
        Params.Scale = Scale;
        Params.DisplayOpacity = DisplayOpacity;
        if (!Extra->BakedTexture.IsEmpty())
        {
            Params.BakedTexturePath = TEXT("Textures\\BakedNpcTextures\\") + Extra->BakedTexture;
            if (!Params.BakedTexturePath.EndsWith(TEXT(".blp"), ESearchCase::IgnoreCase)) Params.BakedTexturePath += TEXT(".blp");
        }
        auto& Body = Params.BodyEquipment;
        Body.RaceId = Extra->Race; Body.Gender = Extra->Gender;
        Body.ShirtDisplayId = Extra->ItemDisplay[2]; Body.ChestDisplayId = Extra->ItemDisplay[3];
        Body.BeltDisplayId = Extra->ItemDisplay[4]; Body.PantsDisplayId = Extra->ItemDisplay[5];
        Body.BootsDisplayId = Extra->ItemDisplay[6]; Body.BracersDisplayId = Extra->ItemDisplay[7];
        Body.GlovesDisplayId = Extra->ItemDisplay[8]; Body.TabardDisplayId = Extra->ItemDisplay[9];
        Body.CapeDisplayId = Extra->ItemDisplay[10];
        if (Extra->ItemDisplay[0]) Params.Equipment.Add({Extra->ItemDisplay[0], FWowEquipmentManager::EAttachmentPoint::Helmet});
        if (Extra->ItemDisplay[1])
        {
            Params.Equipment.Add({Extra->ItemDisplay[1], FWowEquipmentManager::EAttachmentPoint::RightShoulder});
            Params.Equipment.Add({Extra->ItemDisplay[1], FWowEquipmentManager::EAttachmentPoint::LeftShoulder});
        }
        UE_LOG(LogWowCharacter, Log, TEXT("NpcAppearance: display=%u extra=%u baked=%s race=%u gender=%u"),
            DisplayId, Extra->ID, *Params.BakedTexturePath, Extra->Race, Extra->Gender);
        return SpawnCharacterWithEquipment(World, Mpq, Cache, Params, Location, Rotation);
    }
    TMap<uint32, UTexture2D*> Replacements;
    const FString Skins[] = {DisplayInfo->Texture1, DisplayInfo->Texture2, DisplayInfo->Texture3};
    for (int32 Skin = 0; Skin < 3; ++Skin)
        if (auto* Texture = ResolveCreatureTextureOverride(Mpq, Cache, ModelPath, Skins[Skin])) Replacements.Add(11 + Skin, Texture);
    return SpawnM2Actor(World, Mpq, Cache, ModelPath, Location, Rotation, Scale,
        nullptr, nullptr, nullptr, &Replacements, DisplayOpacity);
}

AActor* FWowCharacterBuilder::SpawnM2Actor(UWorld* World, FMpqManager* Mpq, FWowAssetCache* Cache,
    const FString& ModelPath, const FVector& Location, const FRotator& Rotation, float Scale,
    UTexture2D* OverrideTexture, const FWowCharacterTexture::FCustomization* Customization,
    const FBodyEquipment* BodyEquipment, const TMap<uint32, UTexture2D*>* ReplacementTextures, float DisplayOpacity)
{
    if (!World || !Mpq) return nullptr;

    FString NormPath = ModelPath.ToLower();
    NormPath.ReplaceInline(TEXT("/"), TEXT("\\"));

    // Parse M2
    TSharedPtr<FM2Data> M2Data;
    {
        FScopeLock Lock(&CharCacheLock);
        TSharedPtr<FM2Data>* Found = CharM2Cache.Find(NormPath);
        if (Found) M2Data = *Found;
    }

    if (!M2Data)
    {
        TArray<uint8> M2Raw;
        if (!Mpq->ReadFile(ModelPath, M2Raw))
        {
            UE_LOG(LogWowCharacter, Warning, TEXT("Failed to read M2: %s"), *ModelPath);
            return nullptr;
        }

        FString SkinPath = ModelPath;
        if (SkinPath.EndsWith(TEXT(".m2"), ESearchCase::IgnoreCase))
            SkinPath = SkinPath.Left(SkinPath.Len() - 3);
        SkinPath += TEXT("00.skin");

        TArray<uint8> SkinRaw;
        Mpq->ReadFile(SkinPath, SkinRaw);

        M2Data = MakeShared<FM2Data>(FM2Parser::Parse(M2Raw, SkinRaw, Mpq, ModelPath));
        if (!M2Data->bIsValid)
        {
            UE_LOG(LogWowCharacter, Warning, TEXT("Failed to parse M2: %s"), *ModelPath);
            return nullptr;
        }

        FScopeLock Lock(&CharCacheLock);
        CharM2Cache.Add(NormPath, M2Data);
    }

    const bool bHasGeometry = !M2Data->Vertices.IsEmpty() && !M2Data->Indices.IsEmpty();
    // An authored empty skin can be an invisible trigger or a creature
    // rendered entirely by particle emitters. A missing or corrupt skin is neither.
    const bool bEmitterOnly = M2Data->bHasAuthoredEmptySkin && !M2Data->ParticleEmitters.IsEmpty();
    const bool bInvisibleTrigger = M2Data->bHasAuthoredEmptySkin &&
        NormPath == TEXT("creature\\invisiblestalker\\invisiblestalker.m2");
    if (!bHasGeometry && !bInvisibleTrigger && !bEmitterOnly)
    {
        UE_LOG(LogWowCharacter, Warning, TEXT("M2 has no geometry: %s"), *ModelPath);
        return nullptr;
    }

    AActor* Actor = World->SpawnActor<AActor>(AActor::StaticClass(), FTransform(Rotation, Location));
    if (!Actor) return nullptr;

    if (bInvisibleTrigger || DisplayOpacity <= 0.0f)
        Actor->SetActorHiddenInGame(true);

    USceneComponent* Root = NewObject<USceneComponent>(Actor, TEXT("Root"));
    Actor->SetRootComponent(Root);
    Root->RegisterComponent();
    // AActor had no root at SpawnActor time, so its requested transform could
    // not be retained. Apply it after registering the actual root.
    Actor->SetActorLocationAndRotation(Location, Rotation);

    if (!bHasGeometry)
    {
        Actor->SetActorEnableCollision(false);
        if (!Actor->IsHidden())
        {
            auto* Effects = NewObject<UWowM2EmitterComponent>(Actor);
            Actor->AddInstanceComponent(Effects);
            Effects->SetupAttachment(Root);
            Effects->SetRelativeScale3D(FVector(Scale));
            Effects->RegisterComponent();
            Effects->ConfigureWorldAnimation();
            Effects->SetDisplayOpacity(DisplayOpacity);
            if (!Effects->Initialize(M2Data, Mpq, Cache, 60.f, false, false))
            {
                UE_LOG(LogWowCharacter, Warning, TEXT("M2 has no supported creature emitters: %s"), *ModelPath);
                Actor->Destroy();
                return nullptr;
            }
            // The unit owns the effect for its entire life, including movement
            // and idle periods longer than the spell renderer's one-minute cap.
            Effects->ExtendEmission(TNumericLimits<double>::Max());
        }
        return Actor;
    }

    UMaterialInterface* AlphaMaterial = DisplayOpacity > 0.0f && DisplayOpacity < 1.0f
        ? FWowRuntimeMeshMaterials::GetCreatureAlphaMaterial() : nullptr;

    if (M2Data->HasBones())
    {
        USkeleton* Skeleton = nullptr;
        {
            FScopeLock Lock(&CharCacheLock);
            if (TWeakObjectPtr<USkeleton>* CachedSkel = CharSkeletonCache.Find(NormPath))
            {
                Skeleton = CachedSkel->Get();
            }
        }

        if (!Skeleton)
        {
            Skeleton = FWowSkeletalMeshBuilder::CreateSkeleton(*M2Data, ModelPath);
            if (Skeleton)
            {
                FScopeLock Lock(&CharCacheLock);
                CharSkeletonCache.Add(NormPath, Skeleton);
            }
        }

        // Compute geoset visibility BEFORE building mesh
        TMap<uint16, uint16> VisibleGeosets;
        if (Customization)
        {
            if (BodyEquipment)
            {
                VisibleGeosets = ComputeGeosetWithEquipment(*Customization, *BodyEquipment);
            }
            else
            {
                VisibleGeosets = ComputeDefaultGeosets(*Customization);
            }
        }

        // Hair sections are identified by M2 texture type 6.
        TMap<uint16, uint16> BodyGeosets = VisibleGeosets;
        TMap<uint16, uint16> HairOnlyGeosets;
        bool bHasHairSections = false;

        // Check if any render passes reference type 6 (hair) texture
        if (Customization && M2Data->TextureTypes.Num() > 0)
        {
            for (const FM2RenderPass& Pass : M2Data->RenderPasses)
            {
                if (Pass.TextureIndex < static_cast<uint16>(M2Data->TextureTypes.Num()) &&
                    M2Data->TextureTypes[Pass.TextureIndex] == 6)
                {
                    bHasHairSections = true;
                    break;
                }
            }
        }

        // Build body mesh
        const TMap<uint16, uint16>* GeosetFilter = Customization ? &BodyGeosets : nullptr;
        TArray<FGeosetSectionInfo> GeosetInfo;
        USkeletalMesh* SkeletalMesh = nullptr;
        if (Skeleton)
        {
            SkeletalMesh = FWowSkeletalMeshBuilder::CreateSkeletalMesh(*M2Data, Skeleton, ModelPath, Mpq, Cache, &GeosetInfo, GeosetFilter);
        }

        if (SkeletalMesh && SkeletalMesh->GetResourceForRendering() &&
            SkeletalMesh->GetResourceForRendering()->LODRenderData.Num() > 0)
        {
            // Resolve skin texture
            UTexture2D* SkinTexture = OverrideTexture;
            if (!SkinTexture && M2Data->TexturePaths.Num() > 0 && !M2Data->TexturePaths[0].IsEmpty())
            {
                SkinTexture = LoadBlpTexture(Mpq, Cache, M2Data->TexturePaths[0]);
            }

            // Create body mesh component with skin texture
            USkeletalMeshComponent* SkelMesh = NewObject<USkeletalMeshComponent>(Actor, TEXT("CharacterMesh"));
            SkelMesh->SetupAttachment(Root);
            SkelMesh->SetSkeletalMesh(SkeletalMesh);
            SkelMesh->SetWorldScale3D(FVector(Scale));
            SkelMesh->SetCastShadow(true);
            SkelMesh->SetLightingChannels(true,true,false);
            SkelMesh->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
            SkelMesh->SetCollisionResponseToChannel(ECC_Pawn, ECR_Block);
            SkelMesh->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
            SkelMesh->SetCollisionObjectType(ECC_Pawn);

            // Fix M2 model orientation: M2 models face +Y in WoW space, need -90 degree yaw for UE5
            SkelMesh->SetRelativeRotation(FRotator(0, -90, 0));

            UTexture2D* HairTexture = bHasHairSections ? LoadHairTexture(Mpq, Cache, *Customization) : nullptr;
            if (UMaterial* BaseMat = GetCharacterMaterial())
            {
                for (int32 MatIdx = 0; MatIdx < SkeletalMesh->GetMaterials().Num(); ++MatIdx)
                {
                    UTexture2D* SectionTexture = SkinTexture;
                    const FGeosetSectionInfo* Section = GeosetInfo.IsValidIndex(MatIdx) ? &GeosetInfo[MatIdx] : nullptr;
                    const int32 TextureIndex = Section ? Section->TextureIndex : 0;
                    const uint32 Type = M2Data->TextureTypes.IsValidIndex(TextureIndex) ? M2Data->TextureTypes[TextureIndex] : 0;
                    if (Type == 0 && M2Data->TexturePaths.IsValidIndex(TextureIndex) && !M2Data->TexturePaths[TextureIndex].IsEmpty())
                        SectionTexture = LoadBlpTexture(Mpq, Cache, M2Data->TexturePaths[TextureIndex]);
                    if (ReplacementTextures)
                        if (UTexture2D* const* Replacement = ReplacementTextures->Find(Type)) SectionTexture = *Replacement;
                    // Blending the hair from two components would compound its opacity.
                    if (AlphaMaterial && Type == 6 && HairTexture)
                        SectionTexture = HairTexture;
                    if (Type == 2 && BodyEquipment && BodyEquipment->CapeDisplayId)
                        if (const auto* Cape = FDbcStore::Get().ItemDisplayInfo().GetById(BodyEquipment->CapeDisplayId))
                            SectionTexture = ResolveCreatureTextureOverride(Mpq, Cache, TEXT("Item\\ObjectComponents\\Cape\\Cape.m2"), Cape->ModelTextures[0]);

                    const FM2RenderPass* Pass = Section && M2Data->RenderPasses.IsValidIndex(Section->RenderPassIndex)
                        ? &M2Data->RenderPasses[Section->RenderPassIndex] : nullptr;
                    if (SectionTexture && Pass && Pass->TextureCount == 1 &&
                        Pass->BlendMode >= 3 && Pass->BlendMode <= 6 &&
                        (Pass->TexCoord == 0 || Pass->TexCoord == MAX_uint16))
                    {
                        const bool bModulate = Pass->BlendMode >= 5;
                        const TCHAR* MaterialPath = bModulate ? TEXT("/Game/Materials/M_WowCreatureModulate") : TEXT("/Game/Materials/M_WowCreatureAdd");
                        if (UMaterial* EffectMaterial = LoadObject<UMaterial>(nullptr, MaterialPath))
                        {
                            auto* MID = UMaterialInstanceDynamic::Create(EffectMaterial, SkelMesh);
                            MID->SetTextureParameterValue(TEXT("ParticleTexture"), SectionTexture);
                            if (AlphaMaterial)
                                MID->SetScalarParameterValue(FWowRuntimeMeshMaterials::DisplayOpacityParameter, DisplayOpacity);
                            MID->SetScalarParameterValue(TEXT("SphereMap"), Pass->TexCoord == MAX_uint16 ? 1.0f : 0.0f);
                            if (bModulate)
                                MID->SetScalarParameterValue(TEXT("ModulationGain"), Pass->BlendMode == 6 ? 2.0f : 1.0f);
                            else
                                MID->SetScalarParameterValue(TEXT("IgnoreAlpha"), Pass->BlendMode == 3 ? 1.0f : 0.0f);
                            SkelMesh->SetMaterial(MatIdx, MID);
                            continue;
                        }
                    }
                    ApplyCharacterMaterial(SkelMesh, MatIdx, BaseMat, AlphaMaterial, SectionTexture, DisplayOpacity, Pass);
                }
            }
            SkelMesh->RegisterComponent();

            // Apply geoset visibility to hide/show sections based on equipment
            if (GeosetInfo.Num() > 0 && VisibleGeosets.Num() > 0)
            {
                ApplyGeosetVisibility(SkelMesh, GeosetInfo, VisibleGeosets);
            }

            // Build SEPARATE hair mesh if there are hair-textured sections
            if (HairTexture && !AlphaMaterial)
            {
                // Build hair-only mesh: include ONLY render passes with texture type 6
                USkeletalMesh* HairMesh = FWowSkeletalMeshBuilder::CreateSkeletalMeshByTextureType(
                    *M2Data, Skeleton, ModelPath + TEXT("_hair"), Mpq, Cache, 6, GeosetFilter);

                if (HairMesh)
                {
                    USkeletalMeshComponent* HairComp = NewObject<USkeletalMeshComponent>(Actor, TEXT("HairMesh"));
                    HairComp->SetupAttachment(SkelMesh);
                    HairComp->SetSkeletalMesh(HairMesh);
                    HairComp->SetRelativeTransform(FTransform::Identity);
                    HairComp->SetCastShadow(true);
                    HairComp->SetLightingChannels(true,true,false);
                    HairComp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
                    HairComp->SetLeaderPoseComponent(SkelMesh); // Follow body animations

                    if (UMaterial* BaseMat = GetCharacterMaterial())
                    {
                        for (int32 MatIdx = 0; MatIdx < HairMesh->GetMaterials().Num(); ++MatIdx)
                            ApplyCharacterMaterial(HairComp, MatIdx, BaseMat, nullptr, HairTexture, 1.0f);
                    }
                    HairComp->RegisterComponent();
                    UE_LOG(LogWowCharacter, Log, TEXT("Created separate hair mesh with texture: %s"),
                        *HairTexture->GetName());
                }
            }

            if (M2Data->HasAnimationData())
            {
                UWowAnimationController* AnimController = NewObject<UWowAnimationController>(Actor, TEXT("WowAnimationController"));
                Actor->AddInstanceComponent(AnimController);
                AnimController->RegisterComponent();
                AnimController->InitializeRuntime(SkelMesh, M2Data);
            }
            UE_LOG(LogWowCharacter, Log, TEXT("Spawned skeletal M2 actor: %s at %s (scale=%.2f, %d bones, %d anims)"),
                *ModelPath, *Location.ToString(), Scale, M2Data->Bones.Num(), M2Data->AnimationTracks.Num());
            return Actor;
        }
    }

    UProceduralMeshComponent* ProcMesh = NewObject<UProceduralMeshComponent>(Actor, TEXT("CharacterMesh"));
    ProcMesh->SetupAttachment(Root);
    ProcMesh->SetWorldScale3D(FVector(Scale * FWowCoordinate::SCALE));
    ProcMesh->SetCastShadow(true);
    ProcMesh->SetLightingChannels(true,true,false);
    ProcMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);

    // Build mesh section from M2 vertex data
    const int32 NumVerts = M2Data->Vertices.Num();
    const int32 NumIndices = M2Data->Indices.Num();

    TArray<FVector> Vertices;
    TArray<FVector> Normals;
    TArray<FVector2D> UVs;
    TArray<FColor> Colors;
    TArray<int32> Triangles;

    Vertices.SetNum(NumVerts);
    Normals.SetNum(NumVerts);
    UVs.SetNum(NumVerts);
    Colors.SetNum(NumVerts);

    for (int32 i = 0; i < NumVerts; ++i)
    {
        const FM2Vertex& V = M2Data->Vertices[i];
        // Positions in WoW units (yards), component world scale handles UE conversion
        Vertices[i] = FVector(V.Position.Y, V.Position.X, V.Position.Z);
        Normals[i] = FVector(V.Normal.Y, V.Normal.X, V.Normal.Z).GetSafeNormal();
        UVs[i] = FVector2D(V.TexCoord.X, V.TexCoord.Y);
        Colors[i] = FColor::White;
    }

    Triangles.SetNum(NumIndices);
    for (int32 i = 0; i < NumIndices; ++i)
    {
        Triangles[i] = M2Data->Indices[i];
    }

    ProcMesh->CreateMeshSection(0, Vertices, Triangles, Normals, UVs, Colors, TArray<FProcMeshTangent>(), false);

    // Load and apply texture
    UTexture2D* TexToApply = OverrideTexture;
    if (!TexToApply && M2Data->TexturePaths.Num() > 0 && !M2Data->TexturePaths[0].IsEmpty())
    {
        TexToApply = LoadBlpTexture(Mpq, Cache, M2Data->TexturePaths[0]);
    }

    if (TexToApply || AlphaMaterial)
        ApplyCharacterMaterial(ProcMesh, 0, GetCharacterMaterial(), AlphaMaterial, TexToApply, DisplayOpacity);

    ProcMesh->RegisterComponent();

    UE_LOG(LogWowCharacter, Log, TEXT("Spawned M2 actor: %s at %s (scale=%.1f, %d verts, %d tris)"),
        *ModelPath, *Location.ToString(), Scale, NumVerts, NumIndices / 3);

    return Actor;
}

UWowAnimationController* FWowCharacterBuilder::GetAnimationController(AActor* CharacterActor)
{
    return CharacterActor ? CharacterActor->FindComponentByClass<UWowAnimationController>() : nullptr;
}
