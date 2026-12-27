#include "WowEquipmentManager.h"
#include "WowSkeletalMeshBuilder.h"
#include "WowRuntimeMeshMaterials.h"
#include "GameFramework/Actor.h"
#include "WowAssetCache.h"
#include "WowTextureFactory.h"
#include "Mpq/MpqManager.h"
#include "Formats/M2Parser.h"
#include "Formats/M2Types.h"
#include "Formats/BlpParser.h"
#include "Formats/BlpTypes.h"
#include "Formats/Dbc/DbcStore.h"
#include "Coord/WowCoordinate.h"
#include "Components/PrimitiveComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/SkeletalMesh.h"
#include "PhysicsEngine/BodySetup.h"
#include "MeshDescription.h"
#include "StaticMeshAttributes.h"
#include "Engine/Texture2D.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "UObject/UObjectGlobals.h"
#include "Misc/App.h"

DEFINE_LOG_CATEGORY_STATIC(LogWowEquip, Log, All);

namespace
{
FString NormalizeAssetPath(const FString& Path, const TCHAR* Extension)
{
    FString Result = Path;
    Result.ReplaceInline(TEXT("/"), TEXT("\\"));

    if (Result.EndsWith(TEXT(".mdx"), ESearchCase::IgnoreCase) && FCString::Stricmp(Extension, TEXT(".m2")) == 0)
    {
        Result = Result.LeftChop(4) + TEXT(".m2");
    }
    else if (!Result.EndsWith(Extension, ESearchCase::IgnoreCase))
    {
        Result += Extension;
    }

    return Result;
}

bool TryResolveAssetPath(FMpqManager* Mpq, const FString& FileName, const TCHAR* Extension,
    const TArray<FString>& CandidateDirs, FString& OutPath)
{
    if (!Mpq || FileName.IsEmpty())
    {
        return false;
    }

    TArray<FString> Candidates;
    Candidates.Reserve(1 + CandidateDirs.Num());

    const FString NormalizedFile = NormalizeAssetPath(FileName, Extension);
    Candidates.Add(NormalizedFile);

    for (const FString& Dir : CandidateDirs)
    {
        Candidates.Add(Dir + FPaths::GetCleanFilename(NormalizedFile));
    }

    for (const FString& Candidate : Candidates)
    {
        if (Mpq->FileExists(Candidate))
        {
            OutPath = Candidate;
            return true;
        }
    }

    return false;
}

TArray<FString> GetCandidateDirs(FWowEquipmentManager::EAttachmentPoint AttachPoint)
{
    switch (AttachPoint)
    {
    case FWowEquipmentManager::EAttachmentPoint::Helmet:
        return {
            TEXT("Item\\ObjectComponents\\Head\\"),
            TEXT("Item\\ObjectComponents\\Helmet\\")
        };
    case FWowEquipmentManager::EAttachmentPoint::LeftShoulder:
    case FWowEquipmentManager::EAttachmentPoint::RightShoulder:
        return {
            TEXT("Item\\ObjectComponents\\Shoulder\\")
        };
    case FWowEquipmentManager::EAttachmentPoint::Back:
        return {
            TEXT("Item\\ObjectComponents\\Cape\\"),
            TEXT("Item\\ObjectComponents\\Cloak\\")
        };
    case FWowEquipmentManager::EAttachmentPoint::Shield:
    case FWowEquipmentManager::EAttachmentPoint::ShieldSheath:
    case FWowEquipmentManager::EAttachmentPoint::ShieldInHand:
        return {
            TEXT("Item\\ObjectComponents\\Shield\\"),
            TEXT("Item\\ObjectComponents\\Weapon\\")
        };
    default:
        return {
            TEXT("Item\\ObjectComponents\\Weapon\\"),
            TEXT("Item\\ObjectComponents\\Shield\\"),
            TEXT("Item\\ObjectComponents\\Bow\\"),
            TEXT("Item\\ObjectComponents\\Crossbow\\"),
            TEXT("Item\\ObjectComponents\\Gun\\"),
            TEXT("Item\\ObjectComponents\\Thrown\\"),
            TEXT("Item\\ObjectComponents\\Misc\\")
        };
    }
}

const FM2Attachment* FindAttachment(const FM2Data& M2Data, FWowEquipmentManager::EAttachmentPoint AttachPoint)
{
    const uint32 PointId = static_cast<uint32>(AttachPoint);

    if (PointId < static_cast<uint32>(M2Data.AttachmentLookup.Num()))
    {
        const int16 AttachIdx = M2Data.AttachmentLookup[PointId];
        if (AttachIdx >= 0 && AttachIdx < M2Data.Attachments.Num())
        {
            return &M2Data.Attachments[AttachIdx];
        }
    }

    for (const FM2Attachment& Attach : M2Data.Attachments)
    {
        if (Attach.Id == PointId)
        {
            return &Attach;
        }
    }

    return nullptr;
}

UTexture2D* LoadBlpTexture(FMpqManager* Mpq, FWowAssetCache* Cache, const FString& TexturePath)
{
    if (!Mpq || TexturePath.IsEmpty())
    {
        return nullptr;
    }

    if (Cache)
    {
        if (UTexture2D* Cached = Cache->FindTexture(TexturePath))
        {
            return Cached;
        }
    }

    TArray<uint8> BlpRaw;
    if (!Mpq->ReadFile(TexturePath, BlpRaw))
    {
        return nullptr;
    }

    FBlpTexture Blp = FBlpParser::Parse(BlpRaw);
    if (!Blp.bIsValid)
    {
        return nullptr;
    }

    UTexture2D* Texture = FWowTextureFactory::CreateTexture(Blp, TexturePath);
    if (Texture && Cache)
    {
        Cache->CacheTexture(TexturePath, Texture);
    }
    return Texture;
}

UMaterial* GetEquipmentMaterial()
{
    static TWeakObjectPtr<UMaterial> CachedMaterial;
    if (!CachedMaterial.IsValid())
        CachedMaterial = LoadObject<UMaterial>(nullptr, TEXT("/Game/Materials/M_WowCharacter.M_WowCharacter"));
    if (!CachedMaterial.IsValid())
        UE_LOG(LogWowEquip, Error, TEXT("Missing cookable M_WowCharacter material for equipment"));
    return CachedMaterial.Get();
}
void ApplyEquipmentMaterial(UPrimitiveComponent* Component, UTexture2D* Texture, const USkeletalMeshComponent& CharacterMesh)
{
    float DisplayOpacity = 1.0f;
    // The character material also carries the display's alpha when the server
    // attaches a hand item after the creature was spawned.
    const FMaterialParameterInfo Parameter(FWowRuntimeMeshMaterials::DisplayOpacityParameter);
    for (int32 Slot = 0; Slot < CharacterMesh.GetNumMaterials(); ++Slot)
    {
        const UMaterialInterface* Material = CharacterMesh.GetMaterial(Slot);
        if (Material && Material->GetScalarParameterValue(Parameter, DisplayOpacity))
            break;
    }

    UMaterialInterface* AlphaMaterial = DisplayOpacity < 1.0f ? FWowRuntimeMeshMaterials::GetCreatureAlphaMaterial() : nullptr;
    if (!Texture && !AlphaMaterial)
        return;

    if (UMaterialInterface* BaseMat = AlphaMaterial ? AlphaMaterial : GetEquipmentMaterial())
    {
        UMaterialInstanceDynamic* MID = UMaterialInstanceDynamic::Create(BaseMat, Component);
        if (Texture)
            MID->SetTextureParameterValue(TEXT("BaseTexture"), Texture);
        if (AlphaMaterial)
            MID->SetScalarParameterValue(FWowRuntimeMeshMaterials::DisplayOpacityParameter, DisplayOpacity);
        Component->SetMaterial(0, MID);
    }
}
}

FWowEquipmentManager::EAttachmentPoint FWowEquipmentManager::GetWorldHandAttachment(
    uint8 Slot, uint32 InventoryType, uint32 Sheath, uint8 SheathState)
{
    // WotLK CGUnit_C::AddHandItem and CCharacterComponent::GetSheatheLink.
    constexpr uint8 MeleeMode = 1;
    constexpr uint8 RangedMode = 2;
    if (Slot == 2)
    {
        if (SheathState != RangedMode) return EAttachmentPoint::None;
        return (InventoryType == 25 || InventoryType == 26) ? EAttachmentPoint::RightHand : EAttachmentPoint::LeftHand;
    }
    if (Slot > 2) return EAttachmentPoint::None;
    const bool bMainHand = Slot == 0;
    if (SheathState == MeleeMode)
    {
        if (bMainHand) return EAttachmentPoint::RightHand;
        return InventoryType == 14 ? EAttachmentPoint::ShieldInHand : EAttachmentPoint::LeftHand;
    }
    switch (Sheath)
    {
        case 1: return bMainHand ? EAttachmentPoint::MainHandSheath : EAttachmentPoint::OffHandSheath;
        case 2: return bMainHand ? EAttachmentPoint::MainHandBack : EAttachmentPoint::OffHandBack;
        case 3: return bMainHand ? EAttachmentPoint::MainHandHip : EAttachmentPoint::OffHandHip;
        case 4: return EAttachmentPoint::ShieldSheath;
        default: return EAttachmentPoint::None;
    }
}

void FWowEquipmentManager::UpdateWorldHandSlot(FMpqManager* Mpq, FWowAssetCache* Cache,
    USkeletalMeshComponent* Mesh, const FM2Data& Model, FWorldHandSlot& Slot,
    uint32 DisplayId, EAttachmentPoint Attachment)
{
    if (Slot.DisplayId == DisplayId && Slot.Attachment == Attachment) return;

    USceneComponent* Component = Slot.Component.Get();
    const bool bHasAttachment = DisplayId && Attachment != EAttachmentPoint::None && FindAttachment(Model, Attachment);
    if (bHasAttachment && Component && Slot.DisplayId == DisplayId)
    {
        Component->AttachToComponent(Mesh, FAttachmentTransformRules::KeepRelativeTransform,
            GetAttachmentBoneName(Model, Attachment));
        Component->SetRelativeLocation(GetAttachmentOffset(Model, Attachment));
    }
    else
    {
        if (Component) Component->DestroyComponent();
        Slot.Component = bHasAttachment
            ? AttachEquipment(Mpq, Cache, DisplayId, Attachment, Mesh, Model, 0, 0, true)
            : nullptr;
    }
    Slot.DisplayId = DisplayId;
    Slot.Attachment = Attachment;
}

FName FWowEquipmentManager::GetAttachmentBoneName(const FM2Data& M2Data, EAttachmentPoint AttachPoint)
{
    if (const FM2Attachment* Attachment = FindAttachment(M2Data, AttachPoint))
    {
        if (Attachment->Bone >= 0)
        {
            return FWowSkeletalMeshBuilder::GetBoneName(Attachment->Bone);
        }
    }

    UE_LOG(LogWowEquip, Warning, TEXT("Attachment point %d not found in M2 data"), static_cast<uint32>(AttachPoint));
    return NAME_None;
}

FVector FWowEquipmentManager::GetAttachmentOffset(const FM2Data& M2Data, EAttachmentPoint AttachPoint)
{
    if (const auto* Attachment = FindAttachment(M2Data, AttachPoint))
    {
        if (M2Data.Bones.IsValidIndex(Attachment->Bone))
        {
            const FVector Offset = Attachment->Position - M2Data.Bones[Attachment->Bone].PivotPoint;
            return FVector(Offset.Y, Offset.X, Offset.Z) * FWowCoordinate::SCALE;
        }
    }
    return FVector::ZeroVector;
}

void FWowEquipmentManager::ClearEquipment(USkeletalMeshComponent* Mesh)
{
    if (!Mesh || !Mesh->GetOwner()) return;
    TArray<UStaticMeshComponent*> Components;
    Mesh->GetOwner()->GetComponents(Components);
    for (auto* Component : Components)
        if (Component->ComponentHasTag(TEXT("WowEquipment")) && Component->GetAttachParent() == Mesh) Component->DestroyComponent();
}

void FWowEquipmentManager::CopyEquipment(USkeletalMeshComponent* Source, USkeletalMeshComponent* Target)
{
    if (!Source || !Target || !Target->GetOwner()) return;
    ClearEquipment(Target);
    TArray<UStaticMeshComponent*> Components;
    Source->GetOwner()->GetComponents(Components);
    for (const auto* Part : Components)
    {
        if (!Part->ComponentHasTag(TEXT("WowEquipment")) || Part->GetAttachParent() != Source) continue;
        auto* Copy = NewObject<UStaticMeshComponent>(Target->GetOwner(),
            MakeUniqueObjectName(Target->GetOwner(), UStaticMeshComponent::StaticClass(), Part->GetFName()));
        Copy->ComponentTags.Add(TEXT("WowEquipment"));
        Copy->SetStaticMesh(Part->GetStaticMesh());
        Copy->SetupAttachment(Target, Part->GetAttachSocketName());
        Copy->SetRelativeTransform(Part->GetRelativeTransform());
        Copy->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Copy->SetCastShadow(Part->CastShadow);
        Copy->SetLightingChannels(Part->LightingChannels.bChannel0,Part->LightingChannels.bChannel1,Part->LightingChannels.bChannel2);
        for (int32 Slot = 0; Slot < Part->GetNumMaterials(); ++Slot) Copy->SetMaterial(Slot, Part->GetMaterial(Slot));
        Copy->RegisterComponent();
    }
}

bool FWowEquipmentManager::ResolveEquipmentPaths(FMpqManager* Mpq, uint32 ItemDisplayId, EAttachmentPoint AttachPoint,
    FString& OutModelPath, FString* OutTexturePath, uint32 RaceId, uint32 Gender, bool bWorldHandItem)
{
    const FItemDisplayInfoDbcEntry* DisplayInfo = FDbcStore::Get().ItemDisplayInfo().GetById(ItemDisplayId);
    if (!DisplayInfo)
    {
        return false;
    }

    FString ModelFile;
    FString TextureFile;

    // Shoulder equipment model selection follows WMVx convention:
    // - LeftShoulder uses ModelNames[0] (the right-hand model) but gets attached to left bone
    // - RightShoulder uses ModelNames[1] (the left-hand model) but gets attached to right bone
    // This is because WoW shoulders are mirrored - the same 3D model is used for both sides
    if (AttachPoint == EAttachmentPoint::LeftShoulder)
    {
        ModelFile = DisplayInfo->ModelNames[0]; // Right-hand model for left shoulder
        TextureFile = DisplayInfo->ModelTextures[0];
    }
    else if (AttachPoint == EAttachmentPoint::RightShoulder)
    {
        ModelFile = DisplayInfo->ModelNames[1]; // Left-hand model for right shoulder
        TextureFile = DisplayInfo->ModelTextures[1];
        if (TextureFile.IsEmpty()) TextureFile = DisplayInfo->ModelTextures[0];
    }
    else if (AttachPoint == EAttachmentPoint::LeftHand && !bWorldHandItem)
    {
        ModelFile = DisplayInfo->ModelNames[1];
        TextureFile = DisplayInfo->ModelTextures[1];
        if (ModelFile.IsEmpty()) ModelFile = DisplayInfo->ModelNames[0];
        if (TextureFile.IsEmpty()) TextureFile = DisplayInfo->ModelTextures[0];
    }
    else
    {
        ModelFile = DisplayInfo->ModelNames[0];
        TextureFile = DisplayInfo->ModelTextures[0];
    }

    if (ModelFile.IsEmpty())
    {
        return false;
    }

    const TArray<FString> CandidateDirs = GetCandidateDirs(
        bWorldHandItem && AttachPoint == EAttachmentPoint::MainHandSheath ? EAttachmentPoint::RightHand : AttachPoint);
    bool bResolved = false;
    if (AttachPoint == EAttachmentPoint::Helmet && Gender <= 2)
    {
        const auto* Race = FDbcStore::Get().ChrRaces().GetById(RaceId);
        if (Race && !Race->ClientPrefix.IsEmpty())
        {
            const FString Variant = FPaths::GetBaseFilename(ModelFile, false) + TEXT("_")
                + Race->ClientPrefix + TEXT("MFU")[Gender];
            bResolved = TryResolveAssetPath(Mpq, Variant, TEXT(".m2"), CandidateDirs, OutModelPath);
        }
    }
    if (!bResolved && !TryResolveAssetPath(Mpq, ModelFile, TEXT(".m2"), CandidateDirs, OutModelPath))
    {
        return false;
    }

    if (OutTexturePath)
    {
        OutTexturePath->Reset();
        if (!TextureFile.IsEmpty())
        {
            TryResolveAssetPath(Mpq, TextureFile, TEXT(".blp"), CandidateDirs, *OutTexturePath);
        }
    }

    return true;
}

USceneComponent* FWowEquipmentManager::AttachEquipment(FMpqManager* Mpq, FWowAssetCache* Cache,
    uint32 ItemDisplayId, EAttachmentPoint AttachPoint,
    USkeletalMeshComponent* CharacterMesh, const FM2Data& CharacterM2, uint32 RaceId, uint32 Gender, bool bWorldHandItem)
{
    if (!Mpq || !CharacterMesh || !FApp::CanEverRenderOrProduceRenderData()) return nullptr;

    FString ModelPath;
    FString OverrideTexturePath;
    if (!ResolveEquipmentPaths(Mpq, ItemDisplayId, AttachPoint, ModelPath, &OverrideTexturePath, RaceId, Gender, bWorldHandItem))
    {
        UE_LOG(LogWowEquip, Verbose, TEXT("No equipment visual for display %d at attachment %d"),
            ItemDisplayId, static_cast<uint32>(AttachPoint));
        return nullptr;
    }

    FName BoneName = GetAttachmentBoneName(CharacterM2, AttachPoint);
    if (BoneName == NAME_None)
    {
        UE_LOG(LogWowEquip, Warning, TEXT("Cannot find bone for attachment point %d"),
            static_cast<uint32>(AttachPoint));
        return nullptr;
    }

    // Load the weapon M2
    TArray<uint8> M2Raw;
    if (!Mpq->ReadFile(ModelPath, M2Raw))
    {
        UE_LOG(LogWowEquip, Warning, TEXT("Failed to read equipment M2: %s"), *ModelPath);
        return nullptr;
    }

    FString SkinPath = ModelPath;
    if (SkinPath.EndsWith(TEXT(".m2"), ESearchCase::IgnoreCase))
        SkinPath = SkinPath.Left(SkinPath.Len() - 3);
    SkinPath += TEXT("00.skin");

    TArray<uint8> SkinRaw;
    Mpq->ReadFile(SkinPath, SkinRaw);

    FM2Data WeaponData = FM2Parser::Parse(M2Raw, SkinRaw);
    if (!WeaponData.bIsValid)
    {
        UE_LOG(LogWowEquip, Warning, TEXT("Failed to parse equipment M2: %s"), *ModelPath);
        return nullptr;
    }

    // Build a static mesh for the weapon (weapons don't animate independently)
    // Using the existing mesh building pipeline from doodad manager
    FString NormPath = ModelPath.ToLower();
    NormPath.ReplaceInline(TEXT("/"), TEXT("\\"));
    UStaticMesh* WeaponMesh = Cache ? Cache->FindMesh(NormPath) : nullptr;

    if (!WeaponMesh)
    {
        // Build static mesh from M2 data
        FMeshDescription MeshDesc;
        FStaticMeshAttributes MeshAttribs(MeshDesc);
        MeshAttribs.Register();

        if (WeaponData.Vertices.Num() > 0 && WeaponData.Indices.Num() > 0)
        {
            MeshDesc.ReserveNewVertices(WeaponData.Vertices.Num());
            FPolygonGroupID PGId = MeshDesc.CreatePolygonGroup();

            TVertexAttributesRef<FVector3f> Positions = MeshAttribs.GetVertexPositions();
            TVertexInstanceAttributesRef<FVector3f> Normals = MeshAttribs.GetVertexInstanceNormals();
            TVertexInstanceAttributesRef<FVector2f> UVs = MeshAttribs.GetVertexInstanceUVs();

            TArray<FVertexID> VertexIds;
            VertexIds.SetNum(WeaponData.Vertices.Num());
            for (int32 v = 0; v < WeaponData.Vertices.Num(); v++)
            {
                VertexIds[v] = MeshDesc.CreateVertex();
                const FM2Vertex& Vertex = WeaponData.Vertices[v];
                Positions[VertexIds[v]] = FVector3f(
                    Vertex.Position.Y * FWowCoordinate::SCALE,
                    Vertex.Position.X * FWowCoordinate::SCALE,
                    Vertex.Position.Z * FWowCoordinate::SCALE);
            }

            for (int32 t = 0; t + 2 < WeaponData.Indices.Num(); t += 3)
            {
                TArray<FVertexInstanceID> Insts;
                for (int32 j = 0; j < 3; j++)
                {
                    int32 Idx = WeaponData.Indices[t + j];
                    if (Idx >= WeaponData.Vertices.Num()) continue;
                    FVertexInstanceID VI = MeshDesc.CreateVertexInstance(VertexIds[Idx]);
                    const FM2Vertex& Vertex = WeaponData.Vertices[Idx];
                    FVector3f Normal(Vertex.Normal.Y, Vertex.Normal.X, Vertex.Normal.Z);
                    Normal.Normalize();
                    Normals[VI] = Normal;
                    UVs[VI] = FVector2f(Vertex.TexCoord.X, Vertex.TexCoord.Y);
                    Insts.Add(VI);
                }
                if (Insts.Num() == 3)
                {
                    MeshDesc.CreatePolygon(PGId, Insts);
                }
            }

            WeaponMesh = NewObject<UStaticMesh>();
            WeaponMesh->CreateBodySetup();
            WeaponMesh->GetBodySetup()->bNeverNeedsCookedCollisionData = true;
            FWowRuntimeMeshMaterials::AssignSingle(WeaponMesh, MeshDesc, GetEquipmentMaterial());
            TArray<const FMeshDescription*> MeshDescs;
            MeshDescs.Add(&MeshDesc);
            UStaticMesh::FBuildMeshDescriptionsParams Params;
            Params.bFastBuild = true;
            Params.bBuildSimpleCollision = false;
            WeaponMesh->BuildFromMeshDescriptions(MeshDescs, Params);
            WeaponMesh->NeverStream = true;
            WeaponMesh->InitResources();
            for (FStaticMaterial& Mat : WeaponMesh->GetStaticMaterials()) { Mat.UVChannelData.bInitialized = true; }
            if (WeaponMesh->GetStaticMaterials().Num() == 0)
            {
                WeaponMesh->GetStaticMaterials().Add(FStaticMaterial(UMaterial::GetDefaultMaterial(MD_Surface)));
            }

            if (Cache) Cache->CacheMesh(NormPath, WeaponMesh);
        }
    }

    if (!WeaponMesh) return nullptr;

    // Attach to character bone
    AActor* Owner = CharacterMesh->GetOwner();
    UStaticMeshComponent* WeaponComp = NewObject<UStaticMeshComponent>(Owner,
        MakeUniqueObjectName(Owner, UStaticMeshComponent::StaticClass(),
            *FString::Printf(TEXT("Equip_%u_%u"), ItemDisplayId, static_cast<uint32>(AttachPoint))));
    WeaponComp->ComponentTags.Add(TEXT("WowEquipment"));
    // Equipment currently combines its M2 passes in a single static section.
    if (WeaponData.RenderPasses.ContainsByPredicate([](const FM2RenderPass& Pass) { return !Pass.SupportsPortraitLighting(); }))
        WeaponComp->ComponentTags.Add(TEXT("WowPortraitPreserveMaterial"));
    WeaponComp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    WeaponComp->SetStaticMesh(WeaponMesh);
    WeaponComp->SetupAttachment(CharacterMesh, BoneName);
    WeaponComp->SetCastShadow(true);
    WeaponComp->SetLightingChannels(true,true,false);
    WeaponComp->SetCollisionEnabled(ECollisionEnabled::NoCollision);

    WeaponComp->SetRelativeLocation(GetAttachmentOffset(CharacterM2, AttachPoint));

    WeaponComp->RegisterComponent();

    UTexture2D* EquipmentTexture = nullptr;
    if (!OverrideTexturePath.IsEmpty())
    {
        EquipmentTexture = LoadBlpTexture(Mpq, Cache, OverrideTexturePath);
    }

    if (!EquipmentTexture && WeaponData.TexturePaths.Num() > 0 && !WeaponData.TexturePaths[0].IsEmpty())
    {
        FString TexPath = WeaponData.TexturePaths[0];
        if (!TexPath.EndsWith(TEXT(".blp"), ESearchCase::IgnoreCase))
        {
            TexPath += TEXT(".blp");
        }
        EquipmentTexture = LoadBlpTexture(Mpq, Cache, TexPath);
    }

    ApplyEquipmentMaterial(WeaponComp, EquipmentTexture, *CharacterMesh);

    UE_LOG(LogWowEquip, Log, TEXT("Attached equipment %d (%s) to bone %s"),
        ItemDisplayId, *ModelPath, *BoneName.ToString());

    return WeaponComp;
}
