#include "WowWmoRenderer.h"
#include "WowRuntimeStaticMesh.h"
#include "StaticMeshResources.h"
#include "WowStreamingProfile.h"
#include "WowWmoArea.h"
#include "WowWmoLighting.h"
#include "WowM2LightSubsystem.h"
#include "ProceduralMeshComponent.h"
#include "WowWorldCollision.h"
#include "PhysicsEngine/BodySetup.h"
#include "WowRuntimeMeshMaterials.h"
#include "WowWaterMaterial.h"
#include "WowOutdoorWaterSubsystem.h"
#include "WowWorldManager.h"
#include "Formats/Dbc/DbcStore.h"
#include "Kismet/GameplayStatics.h"
#include "Mpq/MpqManager.h"
#include "WowAssetCache.h"
#include "Formats/WmoParser.h"
#include "Formats/WmoTypes.h"
#include "Formats/BlpParser.h"
#include "Formats/BlpTypes.h"
#include "WowTextureFactory.h"
#include "WowTerrainMaterial.h"
#include "Coord/WowCoordinate.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Formats/AdtTypes.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "MeshDescription.h"
#include "StaticMeshAttributes.h"
#include "GameFramework/Actor.h"

DEFINE_LOG_CATEGORY_STATIC(LogWowWmo, Log, All);

namespace
{
const FName GameObjectWmoTag(TEXT("WowGameObjectWmo"));
const FName GameObjectCollisionTag(TEXT("WowGameObjectCollision"));
const FName GameObjectSelectionTag(TEXT("WowGameObjectWmoSelection"));
const FName GameObjectWmoMeshTag(TEXT("WowGameObjectWmoMesh"));
const FName SelectableWmoTag(TEXT("WowGameObjectWmoSelectable"));
const FName SolidWmoTag(TEXT("WowGameObjectWmoSolid"));

void SyncGameObjectWmoBody(UPrimitiveComponent& Body, const AActor& Actor)
{
    const bool bSelectable = !Actor.IsHidden() && Actor.ActorHasTag(SelectableWmoTag);
    const bool bSolid = !Actor.IsHidden() && Actor.ActorHasTag(SolidWmoTag);
    if (bSelectable) Body.ComponentTags.AddUnique(GameObjectSelectionTag);
    else Body.ComponentTags.Remove(GameObjectSelectionTag);
    Body.SetCollisionResponseToChannel(ECC_Pawn, bSolid ? ECR_Block : ECR_Ignore);
    Body.SetCollisionResponseToChannel(ECC_Camera, bSolid ? ECR_Block : ECR_Ignore);
    Body.SetCollisionResponseToChannel(ECC_Visibility, bSolid || bSelectable ? ECR_Block : ECR_Ignore);
    Body.SetCollisionEnabled(bSolid || bSelectable ? ECollisionEnabled::QueryOnly : ECollisionEnabled::NoCollision);
}
}

void FWowWmoRenderer::SetGameObjectCollision(AActor& Actor, bool bSelectable, bool bSolid)
{
    if (bSelectable) Actor.Tags.AddUnique(SelectableWmoTag);
    else Actor.Tags.Remove(SelectableWmoTag);
    if (bSolid) Actor.Tags.AddUnique(SolidWmoTag);
    else Actor.Tags.Remove(SolidWmoTag);

    const TInlineComponentArray<UProceduralMeshComponent*> Bodies(&Actor);
    for (auto* Body : Bodies)
        if (Body->ComponentHasTag(GameObjectCollisionTag)) SyncGameObjectWmoBody(*Body, Actor);
}

FString FWowWmoRenderer::GetGroupPath(const FString& RootPath, int32 GroupIndex)
{
    // Replace ".wmo" with "_XXX.wmo" where XXX is zero-padded group index
    FString Base = RootPath;
    if (Base.EndsWith(TEXT(".wmo"), ESearchCase::IgnoreCase))
    {
        Base = Base.Left(Base.Len() - 4);
    }
    return FString::Printf(TEXT("%s_%03d.wmo"), *Base, GroupIndex);
}

FWowPreparedWmoGroup::~FWowPreparedWmoGroup()=default;

static bool HasCompositeLayer(const FWmoMaterial& Material)
{
    return Material.Shader == 6 && !Material.TexturePath2.IsEmpty();
}

static TUniquePtr<FStaticMeshRenderData> PrepareWmoGeometry(const FWmoGroupData& GroupData,
    const FWmoRootData& RootData, const FWowWmoVertexLighting& Lighting)
{
    FMeshDescription MeshDesc;
    FStaticMeshAttributes Attributes(MeshDesc);
    Attributes.Register();

    const int32 NumVerts = GroupData.Vertices.Num();

    TVertexAttributesRef<FVector3f> VertexPositions = Attributes.GetVertexPositions();
    TVertexInstanceAttributesRef<FVector3f> VertexInstanceNormals = Attributes.GetVertexInstanceNormals();
    TVertexInstanceAttributesRef<FVector3f> VertexInstanceTangents = Attributes.GetVertexInstanceTangents();
    TVertexInstanceAttributesRef<float> VertexInstanceBinormalSigns = Attributes.GetVertexInstanceBinormalSigns();
    TVertexInstanceAttributesRef<FVector2f> VertexInstanceUVs = Attributes.GetVertexInstanceUVs();
    TVertexInstanceAttributesRef<FVector4f> VertexInstanceColors = Attributes.GetVertexInstanceColors();
    const bool bHasCompositeLayers = GroupData.Batches.ContainsByPredicate([&RootData](const FWmoGroupData::FBatch& Batch)
    {
        return RootData.Materials.IsValidIndex(Batch.MaterialIndex) && HasCompositeLayer(RootData.Materials[Batch.MaterialIndex]);
    });
    if (bHasCompositeLayers)
    {
        VertexInstanceUVs.SetNumChannels(3);
    }

    // Create vertices and instances
    TArray<FVertexInstanceID> VertexInstanceIDs;
    VertexInstanceIDs.SetNum(NumVerts);

    // If we have batches, create one polygon group per batch for separate materials
    int32 NumPolyGroups = FMath::Max(1, GroupData.Batches.Num());
    TArray<FPolygonGroupID> PolyGroups;
    for (int32 i = 0; i < NumPolyGroups; ++i)
    {
        PolyGroups.Add(MeshDesc.CreatePolygonGroup());
    }

    MeshDesc.ReserveNewVertices(NumVerts);
    MeshDesc.ReserveNewVertexInstances(NumVerts);

    for (int32 i = 0; i < NumVerts; ++i)
    {
        const FVector& P = GroupData.Vertices[i];
        FVertexID VertID = MeshDesc.CreateVertex();
        // WMO model space → UE local space: (Y, X, Z) * SCALE
        // Derivation: WMO→ADT is (X,Z,-Y) [noggit3], ADT→UE is (-Z,X,Y)
        // Combined: UE.X=WMO.Y, UE.Y=WMO.X, UE.Z=WMO.Z (det=-1 handles RH→LH winding)
        VertexPositions[VertID] = FVector3f(P.Y * FWowCoordinate::SCALE, P.X * FWowCoordinate::SCALE, P.Z * FWowCoordinate::SCALE);

        FVertexInstanceID InstID = MeshDesc.CreateVertexInstance(VertID);
        VertexInstanceIDs[i] = InstID;

        FVector3f N = (i < GroupData.Normals.Num())
            ? FVector3f(GroupData.Normals[i].Y, GroupData.Normals[i].X, GroupData.Normals[i].Z)
            : FVector3f(0, 0, 1);
        N.Normalize();
        VertexInstanceNormals[InstID] = N;

        FVector3f T = FVector3f::CrossProduct(N, FVector3f(0, 1, 0));
        if (T.SizeSquared() < 0.001f)
        {
            T = FVector3f::CrossProduct(N, FVector3f(1, 0, 0));
        }
        T.Normalize();
        VertexInstanceTangents[InstID] = T;
        VertexInstanceBinormalSigns[InstID] = 1.0f;

        FVector2f UV = (i < GroupData.TexCoords.Num())
            ? FVector2f(GroupData.TexCoords[i].X, GroupData.TexCoords[i].Y)
            : FVector2f(0, 0);
        VertexInstanceUVs.Set(InstID, 0, UV);
        if (bHasCompositeLayers)
        {
            // UV1 samples the second layer. UV2.x carries the secondary MOCV alpha
            // independently of the primary vertex lighting and its portal weight.
            const FVector2f SecondaryUV = GroupData.SecondaryTexCoords.IsValidIndex(i)
                ? FVector2f(GroupData.SecondaryTexCoords[i]) : FVector2f::ZeroVector;
            const float Blend = GroupData.CompositeBlendWeights.IsValidIndex(i)
                ? GroupData.CompositeBlendWeights[i] / 255.f : 0.f;
            VertexInstanceUVs.Set(InstID, 1, SecondaryUV);
            VertexInstanceUVs.Set(InstID, 2, FVector2f(Blend, 0.f));
        }

        if (Lighting.IsValidIndex(i))
        {
            const FLinearColor LC = Lighting.SurfaceColor(i);
            VertexInstanceColors[InstID] = FVector4f(LC.R, LC.G, LC.B, LC.A);
        }
        else VertexInstanceColors[InstID]=FVector4f(1,1,1,1);
    }

    // Create triangles
    if (GroupData.Batches.Num() > 0)
    {
        for (int32 BatchIdx = 0; BatchIdx < GroupData.Batches.Num(); ++BatchIdx)
        {
            const FWmoGroupData::FBatch& Batch = GroupData.Batches[BatchIdx];
            for (uint16 j = 0; j + 2 < Batch.IndexCount; j += 3)
            {
                int32 Idx0 = Batch.IndexStart + j;
                int32 Idx1 = Batch.IndexStart + j + 1;
                int32 Idx2 = Batch.IndexStart + j + 2;
                if (Idx2 >= GroupData.Indices.Num()) break;

                TArray<FVertexInstanceID> TriVerts;
                TriVerts.Add(VertexInstanceIDs[GroupData.Indices[Idx0]]);
                TriVerts.Add(VertexInstanceIDs[GroupData.Indices[Idx1]]);
                TriVerts.Add(VertexInstanceIDs[GroupData.Indices[Idx2]]);
                MeshDesc.CreatePolygon(PolyGroups[BatchIdx], TriVerts);
            }
        }
    }
    else
    {
        int32 NumTris = GroupData.Indices.Num() / 3;
        for (int32 i = 0; i < NumTris; ++i)
        {
            TArray<FVertexInstanceID> TriVerts;
            TriVerts.Add(VertexInstanceIDs[GroupData.Indices[i * 3]]);
            TriVerts.Add(VertexInstanceIDs[GroupData.Indices[i * 3 + 1]]);
            TriVerts.Add(VertexInstanceIDs[GroupData.Indices[i * 3 + 2]]);
            MeshDesc.CreatePolygon(PolyGroups[0], TriVerts);
        }
    }

    // The WMO material doubles the interpolated MOCV values. Keep their encoded
    // bytes in the vertex buffer so bright light still has headroom in the material.
    return FWowRuntimeStaticMesh::Prepare(MeshDesc, true, true, /*bEncodeVertexColorsAsSRGB=*/false);
}
TSharedPtr<FWowPreparedWmoGroup> FWowWmoRenderer::PrepareGroup(FMpqManager* Mpq,const FString& Path,const FWmoRootData& Root,int32 Index)
{
    FWowStreamingProfile P(TEXT("wmoPrepareWorker")); auto Result=MakeShared<FWowPreparedWmoGroup>(); Result->Index=Index;
    TArray<uint8> Raw; if(!Mpq || !Mpq->ReadFile(GetGroupPath(Path,Index),Raw)) return Result;
    Result->Data=MakeShared<FWmoGroupData>(FWmoParser::ParseGroup(Raw));
    if(!Result->Data->bIsValid || Result->Data->Vertices.IsEmpty() || Result->Data->Indices.IsEmpty()){Result->Data.Reset(); return Result;}
    Result->Lighting = FWowWmoLighting::PrepareVertices(Root, *Result->Data);
    Result->GroundLink = FWowWmoGroundLink::Build(*Result->Data);
    Result->RenderData = PrepareWmoGeometry(*Result->Data, Root, Result->Lighting);
    return Result;
}

AActor* FWowWmoRenderer::SpawnWmo(UWorld* World, const FString& WmoPath, const FAdtWmoPlacement& Placement,
    FMpqManager* Mpq, FWowAssetCache* Cache,AActor* Existing,const FWmoRootData* ParsedRoot,int32 FirstGroup,int32 GroupLimit,TSharedPtr<FWowPreparedWmoGroup> PreparedGroup,
    const FTransform* WorldTransform, bool bGameObject)
{
    FWowStreamingProfile Profile(TEXT("wmoSpawn"));
    if (!World || !Mpq || WmoPath.IsEmpty())
    {
        return nullptr;
    }

    // Read and parse root WMO
    TArray<uint8> RootRaw;
    if (!ParsedRoot && !Mpq->ReadFile(WmoPath, RootRaw))
    {
        UE_LOG(LogWowWmo, Verbose, TEXT("Failed to read WMO root: %s"), *WmoPath);
        return nullptr;
    }

    const FWmoRootData OwnedRoot=ParsedRoot?FWmoRootData():FWmoParser::ParseRoot(RootRaw);
    const FWmoRootData& RootData=ParsedRoot?*ParsedRoot:OwnedRoot;
    if (!RootData.bIsValid || RootData.NumGroups == 0)
    {
        UE_LOG(LogWowWmo, Verbose, TEXT("Invalid WMO root or no groups: %s"), *WmoPath);
        return nullptr;
    }

    // Spawn actor for this WMO (use NAME_None to auto-generate unique name)
    FActorSpawnParameters SpawnParams;
    SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

    AActor* WmoActor = Existing?Existing:World->SpawnActor<AActor>(AActor::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, SpawnParams);
    if (!WmoActor)
    {
        return nullptr;
    }

    // Create root component
    USceneComponent* RootComp=Existing?WmoActor->GetRootComponent():NewObject<USceneComponent>(WmoActor,TEXT("WmoRoot"));
    if(!Existing)
    {
    WmoActor->SetRootComponent(RootComp);
    RootComp->RegisterComponent();

    // Position in ADT space
    FVector UEPos = FWowCoordinate::AdtToUE(Placement.Position.X, Placement.Position.Y, Placement.Position.Z);
    WmoActor->SetActorLocation(UEPos);

    WmoActor->SetActorRotation(FWowCoordinate::WmoRotationToUEQuat(Placement.Rotation));

    // Scale (WMOs can have scale too)
    float ScaleVal = (Placement.Scale == 0) ? 1.0f : Placement.Scale / 1024.0f;
    WmoActor->SetActorScale3D(FVector(ScaleVal));
    if (WorldTransform)
    {
        WmoActor->SetActorTransform(*WorldTransform);
    }
    if (bGameObject)
    {
        WmoActor->Tags.Add(GameObjectWmoTag);
    }
    else if (WorldTransform)
    {
        // Keep the actor in passenger coordinates and adapt the swapped model axes on its children.
        auto* Geometry = NewObject<USceneComponent>(WmoActor,TEXT("TransportGeometry"));
        WmoActor->AddInstanceComponent(Geometry);
        Geometry->SetupAttachment(RootComp);
        Geometry->SetRelativeRotation(FRotator(0,-90,0));
        Geometry->RegisterComponent();
        RootComp = Geometry;
        WmoActor->Tags.Add(UWowWmoAreaComponent::TransportGeometryTag);
    }
    else RootComp->SetMobility(EComponentMobility::Static);

    auto* Area=NewObject<UWowWmoAreaComponent>(WmoActor);
    WmoActor->AddInstanceComponent(Area); Area->RegisterComponent();
    Area->Path=WmoPath; Area->RootId=RootData.RootId; Area->NameSet=Placement.NameSet; Area->Bounds=RootData.BoundingBox;
    Area->PortalVertices=RootData.PortalVertices; Area->Portals=RootData.Portals; Area->PortalRefs=RootData.PortalRefs;
    Area->Groups.SetNum(RootData.NumGroups);
    if (RootData.Fogs.Num() > 1) Area->DefaultLiquidFog = RootData.Fogs[0];
    }
    auto* Area=WmoActor->FindComponentByClass<UWowWmoAreaComponent>();
    const FVector UEPos=WmoActor->GetActorLocation();
    bGameObject = WmoActor->ActorHasTag(GameObjectWmoTag);

    int32 GroupsLoaded = 0;

    // Load each group as UStaticMesh with Nanite support
    for (uint32 GroupIdx = FMath::Max(FirstGroup,0); GroupIdx < RootData.NumGroups && GroupIdx<uint64(FMath::Max(FirstGroup,0))+uint64(FMath::Max(GroupLimit,0)); ++GroupIdx)
    {
        FString GroupPath = GetGroupPath(WmoPath, GroupIdx);

        FWmoGroupData OwnedGroup;
        const bool Prepared=PreparedGroup && PreparedGroup->Index==int32(GroupIdx);
        if(!Prepared)
        {
            FWowStreamingProfile P(TEXT("wmoReadParse")); TArray<uint8> GroupRaw;
            if(!Mpq->ReadFile(GroupPath,GroupRaw)) continue;
            OwnedGroup=FWmoParser::ParseGroup(GroupRaw);
        }
        else if(!PreparedGroup->Data) continue;
        const auto& GroupData=Prepared?*PreparedGroup->Data:OwnedGroup;
        if (!GroupData.bIsValid || GroupData.Vertices.Num() == 0 || GroupData.Indices.Num() == 0)
        {
            continue;
        }

        auto& Room=Area->Groups[GroupIdx]; Room.Id=GroupData.GroupId; Room.Flags=GroupData.Flags; Room.Bounds=GroupData.BoundingBox;
        Room.PortalStart=GroupData.PortalStart; Room.PortalCount=GroupData.PortalCount;
        Room.Collision=[&](){FWowStreamingProfile P(TEXT("wmoCollision")); return FWowWorldCollision::AddWmo(RootComp,
            *FString::Printf(TEXT("WmoCollision_%u"), GroupIdx), GroupData, &Room.OutdoorLightFaces);}();
        if (bGameObject)
        {
            if (auto* Body = Room.Collision.Get())
            {
                Body->SetCollisionObjectType(ECC_WorldDynamic);
                Body->SetCollisionResponseToAllChannels(ECR_Ignore);
                Body->SetCanEverAffectNavigation(false);
                Body->ComponentTags.Remove(TEXT("WowGroundSurface"));
                Body->ComponentTags.Add(GameObjectCollisionTag);
                SyncGameObjectWmoBody(*Body, *WmoActor);
            }
        }
        if (!Prepared)
        {
            Room.Lighting = FWowWmoLighting::PrepareVertices(RootData, GroupData);
            Room.GroundLink = FWowWmoGroundLink::Build(GroupData);
        }
        else if (PreparedGroup.IsUnique())
        {
            Room.Lighting = MoveTemp(PreparedGroup->Lighting);
            Room.GroundLink = MoveTemp(PreparedGroup->GroundLink);
        }
        else
        {
            Room.Lighting = PreparedGroup->Lighting;
            Room.GroundLink = PreparedGroup->GroundLink;
        }
        if (!Room.Collision.IsValid() && !Room.GroundLink.IsEmpty())
        {
            Room.GroundLink.LocalVertices.Reserve(GroupData.Vertices.Num());
            for (const FVector& Vertex : GroupData.Vertices)
                Room.GroundLink.LocalVertices.Add(FVector3f(Vertex));
        }
        Room.FallbackLight=FLinearColor(RootData.AmbientColor.R/255.f,RootData.AmbientColor.G/255.f,RootData.AmbientColor.B/255.f);
        if(auto* Lights=World->GetSubsystem<UWowM2LightSubsystem>()) for(uint16 Ref:GroupData.DoodadRefs)
        {
            if(!RootData.Doodads.IsValidIndex(Ref) || !RootData.IsDoodadInSet(Ref,Placement.DoodadSet)) continue;
            const auto& D = RootData.Doodads[Ref];
            if (D.Path.IsEmpty()) continue;
            const bool Interior = !(GroupData.Flags & 0x48);
            if (const auto* ExistingLight = Area->DoodadLighting.Find(Ref))
            {
                if (!Interior) (*ExistingLight)->UseOutdoorLight();
                continue;
            }
            auto Light = MakeShared<FWowWmoPropLight>();
            Light->Tint = D.Color;
            Light->Interior = Interior;
            Area->DoodadLighting.Add(Ref, Light);
            Lights->QueueWmoModel(RootComp,D.Path,FTransform(FWowCoordinate::ModelRotationToUE(D.Rotation),FWowCoordinate::ModelToUE(D.Position),FVector(D.Scale)),Mpq,Cache,Light);
        }

        // Create UStaticMesh with Nanite for this group
        UStaticMesh* GroupMesh = [&](){FWowStreamingProfile P(TEXT("wmoMesh")); return CreateStaticMeshFromWmoGroup(GroupData, RootData, Room.Lighting, WmoPath, GroupIdx, Mpq, Cache,Prepared?PreparedGroup.Get():nullptr);}();
        if (!GroupMesh) continue;

        FName CompName = *FString::Printf(TEXT("WmoGroup_%d"), GroupIdx);
        UStaticMeshComponent* MeshComp = NewObject<UStaticMeshComponent>(WmoActor, CompName);
        MeshComp->SetupAttachment(RootComp);
        MeshComp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        MeshComp->SetStaticMesh(GroupMesh);
        if (bGameObject) MeshComp->ComponentTags.Add(GameObjectWmoMeshTag);
        MeshComp->SetCastShadow(true);
        MeshComp->bCastShadowAsTwoSided=true;
        MeshComp->RegisterComponent();
        ++GroupsLoaded;

        const uint32 LiquidType = GroupData.ResolveLiquidType(RootData.Flags);
        const auto& Liquid = GroupData.Liquid;
        if (LiquidType == 0 || !Liquid.HasLiquid()) continue;

        TArray<int32> Indices;
        for (uint32 Y = 0; Y < Liquid.YTiles; ++Y)
        {
            for (uint32 X = 0; X < Liquid.XTiles; ++X)
            {
                if (!FWmoLiquidData::IsWet(Liquid.TileFlags[Y * Liquid.XTiles + X])) continue;
                const int32 TL = Y * Liquid.XVerts + X, BL = TL + Liquid.XVerts;
                Indices.Append({TL, BL, TL + 1, TL + 1, BL, BL + 1});
            }
        }
        if (Indices.IsEmpty()) continue;

        const auto* Type = FDbcStore::Get().LiquidTypes().GetById(LiquidType);
        const uint32 Category = Type && Type->Type <= 3 ? Type->Type : LiquidType == 14 ? 1 : LiquidType == 19 ? 2 : LiquidType == 20 ? 3 : 0;
        const bool bWater = Category <= 1;
        auto* Water = World->GetSubsystem<UWowOutdoorWaterSubsystem>();
        UMaterialInterface* Material = (bWater || Type) && Water && LiquidType <= MAX_uint16 ?
            Water->GetMaterial(uint16(LiquidType), Type) : FWowWaterMaterial::GetMaterialForCategory(Category);
        const bool bTranslucent = bWater && Material && Material->GetBlendMode() == BLEND_Translucent;
        const float WaveScale = Type && FMath::IsFinite(Type->WaveUVScale) ? Type->WaveUVScale : 1.f;
        const float WaveAngle = Type && FMath::IsFinite(Type->WaveUVAngle) ? Type->WaveUVAngle : 0.f;
        const float WaveCos = FMath::Cos(WaveAngle), WaveSin = FMath::Sin(WaveAngle);
        FLinearColor Tint = Category == 2 ? FLinearColor(1.f, .4f, .1f) :
            Category == 3 ? FLinearColor(.2f, .7f, .1f) : FLinearColor(.1f, .3f, .6f);
        if (!bWater && Type && Type->MaterialID == 2 && Water && LiquidType <= MAX_uint16)
        {
            const FColor Diffuse = RootData.Materials.IsValidIndex(Liquid.MaterialId)
                ? RootData.Materials[Liquid.MaterialId].DiffuseColor : FColor::White;
            Tint = Diffuse.ReinterpretAsLinear();
        }
        TArray<FVector> Vertices, Normals;
        TArray<FVector2D> UVs;
        TArray<FVector4f> Colors;
        Vertices.Reserve(Liquid.Vertices.Num());
        Normals.Init(FVector::UpVector, Liquid.Vertices.Num());
        UVs.Reserve(Liquid.Vertices.Num());
        Colors.Reserve(Liquid.Vertices.Num());
        for (uint32 Y = 0; Y < Liquid.YVerts; ++Y)
        {
            for (uint32 X = 0; X < Liquid.XVerts; ++X)
            {
                const auto& Vertex = Liquid.Vertices[Y * Liquid.XVerts + X];
                const double LocalX = FWmoLiquidData::TileSize * X, LocalY = FWmoLiquidData::TileSize * Y;
                Vertices.Add(FWowCoordinate::ModelToUE(FVector(Liquid.Position.X + LocalX, Liquid.Position.Y + LocalY, Vertex.Height)));
                if (bWater)
                {
                    UVs.Add(FVector2D(LocalX * WaveCos - LocalY * WaveSin, LocalX * WaveSin + LocalY * WaveCos) * (.06 * WaveScale));
                }
                else
                {
                    const int16 S = int16(uint16(Vertex.Flow1) | (uint16(Vertex.Flow2) << 8));
                    const int16 T = int16(uint16(Vertex.FlowPct) | (uint16(Vertex.Filler) << 8));
                    UVs.Emplace(S / 256.f, T / 256.f);
                }
                if (bTranslucent)
                    Colors.Emplace(1.f, 1.f, 1.f, UWowOutdoorWaterSubsystem::DepthCoordinate(Vertex.Flow1, Type ? Type->DepthTable : 0));
                else Colors.Emplace(Tint.R, Tint.G, Tint.B, 1.f);
            }
        }

        auto* Mesh = NewObject<UStaticMesh>();
        FWowRuntimeStaticMesh::Initialize(Mesh, FWowRuntimeStaticMesh::PrepareSurface(Vertices, Normals, UVs, Indices, &Colors), {Material});
        const FName Name = *FString::Printf(TEXT("WmoLiquid_%d"), GroupIdx);
        auto* Component = NewObject<UStaticMeshComponent>(WmoActor, Name);
        Component->SetupAttachment(RootComp);
        Component->SetStaticMesh(Mesh);
        Component->SetCastShadow(false);
        Component->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Component->RegisterComponent();

        if (Area->Liquids.IsEmpty())
        {
            if (auto* Manager = Cast<AWowWorldManager>(UGameplayStatics::GetActorOfClass(World, AWowWorldManager::StaticClass())))
                Manager->TrackWmoLiquid(*Area);
        }
        Area->Liquids.Add(GroupIdx, UWowWmoAreaComponent::FGroupLiquid{Liquid, LiquidType});
        UE_LOG(LogWowWmo, Log, TEXT("WMO liquid %s group=%u type=%u category=%u wetTiles=%d"),
            *WmoPath, GroupIdx, LiquidType, Category, Indices.Num() / 6);
    }

    if (GroupsLoaded == 0 && !Existing && GroupLimit!=0)
    {
        WmoActor->Destroy();
        return nullptr;
    }

    UE_LOG(LogWowWmo, Log, TEXT("Spawned WMO %s with %d/%d groups at %s"),
        *WmoPath, GroupsLoaded, RootData.NumGroups, *UEPos.ToString());

    return WmoActor;
}

TArray<int32> FWowWmoRenderer::GroupLoadOrder(const FWmoRootData& Root,const FVector& ModelPosition)
{
    TArray<int32> Order; for(uint32 I=0;I<Root.NumGroups && I<4096;++I) Order.Add(int32(I));
    Order.Sort([&](int32 A,int32 B) {const auto Distance=[&](int32 I){return Root.GroupBounds.IsValidIndex(I) && Root.GroupBounds[I].IsValid?Root.GroupBounds[I].ComputeSquaredDistanceToPoint(ModelPosition):MAX_dbl;}; const double DA=Distance(A),DB=Distance(B); return DA==DB?A<B:DA<DB;}); return Order;
}
UStaticMesh* FWowWmoRenderer::CreateStaticMeshFromWmoGroup(
    const FWmoGroupData& GroupData, const FWmoRootData& RootData, const FWowWmoVertexLighting& Lighting,
    const FString& WmoPath, int32 GroupIdx,
    FMpqManager* Mpq, FWowAssetCache* Cache,FWowPreparedWmoGroup* Prepared)
{
    if (GroupData.Vertices.Num() == 0 || GroupData.Indices.Num() == 0)
    {
        return nullptr;
    }

    const FString CacheKey=FString::Printf(TEXT("wmo:lit2:%s:%d"),*WmoPath.ToLower().Replace(TEXT("/"),TEXT("\\")),GroupIdx);
    if(Cache) if(auto* Existing=Cache->FindMesh(CacheKey)) return Existing;

    UStaticMesh* SM = NewObject<UStaticMesh>();
    SM->CreateBodySetup();
    SM->GetBodySetup()->bNeverNeedsCookedCollisionData = true;

    const int32 LightingCount = Lighting.Num();
    const bool bUnifiedExterior = FWowWmoLighting::UsesUnifiedExteriorLighting(RootData, GroupData);
    const bool bHasMocv = !GroupData.VertexColors.IsEmpty();
    const bool bUnified = (RootData.Flags & 2) != 0;
    const bool bAmbientInVertexTint = bHasMocv ? bUnified && !bUnifiedExterior : (GroupData.Flags & 0x48) == 0;
    const FColor Ambient = bAmbientInVertexTint || (bHasMocv && !bUnified) ? RootData.AmbientColor : FColor::Black;
    // Build materials BEFORE mesh so sections are initialized correctly
    UMaterial* BaseMat = LoadObject<UMaterial>(nullptr,TEXT("/Game/Materials/M_WowWmo"));
    if (!BaseMat) BaseMat=FWowTerrainMaterial::GetSimpleObjectMaterial();
    UMaterial* FallbackMat = LoadObject<UMaterial>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial"));

    TArray<UMaterialInterface*> SectionMaterials;
    if (GroupData.Batches.Num() > 0)
    {
        for (int32 BatchIdx = 0; BatchIdx < GroupData.Batches.Num(); ++BatchIdx)
        {
            const FWmoGroupData::FBatch& Batch = GroupData.Batches[BatchIdx];
            UMaterialInterface* Mat = FallbackMat;

            if (Batch.MaterialIndex < RootData.Materials.Num() && Cache && BaseMat)
            {
                const FWmoMaterial& WmoMat = RootData.Materials[Batch.MaterialIndex];
                UTexture2D* Tex = nullptr;
                if (!WmoMat.TexturePath1.IsEmpty())
                {
                    constexpr uint32 ClampU = 0x40;
                    constexpr uint32 ClampV = 0x80;
                    const int32 Wrap = ((WmoMat.Flags & ClampU) ? 0 : 1) | ((WmoMat.Flags & ClampV) ? 0 : 2);
                    Tex = FWowTerrainMaterial::LoadBlpTexture(WmoMat.TexturePath1, Mpq, Cache,
                        /*bUseAuthoredMips=*/true, Wrap);
                }

                if (Tex)
                {
                    const bool bComposite = HasCompositeLayer(WmoMat);
                    UMaterial* EffectMat = nullptr;
                    if (bComposite)
                    {
                        EffectMat = LoadObject<UMaterial>(nullptr, TEXT("/Game/Materials/M_WowWmoComposite"));
                    }
                    else if (WmoMat.BlendMode == 0 && (WmoMat.Shader == 3 || WmoMat.Shader == 5) && !WmoMat.TexturePath2.IsEmpty())
                    {
                        // Base alpha is the reflection mask for both environment effects.
                        EffectMat = LoadObject<UMaterial>(nullptr, TEXT("/Game/Materials/M_WowWmoEnvironment"));
                    }
                    UTexture2D* EffectTex = EffectMat
                        ? FWowTerrainMaterial::LoadBlpTexture(WmoMat.TexturePath2, Mpq, Cache, /*bUseAuthoredMips=*/true)
                        : nullptr;
                    UMaterialInstanceDynamic* MID = UMaterialInstanceDynamic::Create(EffectTex ? EffectMat : BaseMat, SM);
                    MID->SetTextureParameterValue(FName(TEXT("Layer0Texture")), Tex);
                    if (EffectTex)
                    {
                        MID->SetTextureParameterValue(bComposite ? TEXT("Layer1Texture") : TEXT("EnvironmentTexture"), EffectTex);
                        if (!bComposite)
                        {
                            MID->SetScalarParameterValue(TEXT("TintEnvironmentWithBase"), WmoMat.Shader == 5 ? 1.f : 0.f);
                        }
                    }
                    MID->SetScalarParameterValue(TEXT("UseTextureAlpha"), WmoMat.BlendMode != 0 ? 1.f : 0.f);
                    MID->SetScalarParameterValue(TEXT("ShowBackfaces"), (WmoMat.Flags & 0x4) ? 1.f : 0.f);
                    const bool bUnlit = (WmoMat.Flags & 0x1) != 0;
                    // The unified exterior pass adds vertex lighting instead of tinting the base texture.
                    const bool bAddLight = bUnifiedExterior && !bUnlit && bHasMocv &&
                        LightingCount == GroupData.Vertices.Num();
                    const bool bUseBaked = LightingCount == GroupData.Vertices.Num() && !bAddLight;
                    MID->SetScalarParameterValue(TEXT("UnifiedExterior"), bAddLight ? 1.f : 0.f);
                    MID->SetScalarParameterValue(TEXT("BakedLightStrength"), bUseBaked ? 1.f : 0.f);
                    MID->SetVectorParameterValue(TEXT("WmoAmbient"), FLinearColor(Ambient.R / 255.f, Ambient.G / 255.f, Ambient.B / 255.f));
                    MID->SetScalarParameterValue(TEXT("AmbientInVertexTint"), bAmbientInVertexTint ? 1.f : 0.f);
                    MID->SetScalarParameterValue(TEXT("Unlit"), bUnlit ? 1.f : 0.f);
                    // These effects have no separate light-driven specular term.
                    if (WmoMat.Shader == 0 || WmoMat.Shader == 4 || WmoMat.Shader == 6 || EffectTex)
                    {
                        MID->SetScalarParameterValue(TEXT("Specular"), 0.f);
                    }
                    Mat = MID;
                }
            }
            SectionMaterials.Add(Mat);
        }
    }
    else
    {
        SectionMaterials.Add(FallbackMat);
    }

    // Rendering buffers need neither editor topology commits nor an imported
    // physics body: original WMO collision is a separate procedural component.
    FWowRuntimeStaticMesh::Initialize(SM, Prepared ? MoveTemp(Prepared->RenderData) :
        PrepareWmoGeometry(GroupData, RootData, Lighting), SectionMaterials);

    if(Cache) Cache->CacheMesh(CacheKey,SM);
    return SM;
}

uint32 FWowWmoRenderer::GetWmoGroupCount(const FString& WmoPath, FMpqManager* Mpq)
{
    if (!Mpq || WmoPath.IsEmpty())
    {
        return 0;
    }

    TArray<uint8> RootRaw;
    if (!Mpq->ReadFile(WmoPath, RootRaw))
    {
        return 0;
    }

    FWmoRootData RootData = FWmoParser::ParseRoot(RootRaw);
    if (!RootData.bIsValid)
    {
        return 0;
    }

    return RootData.NumGroups;
}
