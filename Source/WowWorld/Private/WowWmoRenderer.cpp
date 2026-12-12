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
static TUniquePtr<FStaticMeshRenderData> PrepareWmoGeometry(const FWmoGroupData& GroupData,const TArray<FLinearColor>& Lighting)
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

        if (Lighting.IsValidIndex(i))
        {
            const FLinearColor& LC=Lighting[i];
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

    return FWowRuntimeStaticMesh::Prepare(MeshDesc,true,true);
}
TSharedPtr<FWowPreparedWmoGroup> FWowWmoRenderer::PrepareGroup(FMpqManager* Mpq,const FString& Path,const FWmoRootData& Root,int32 Index)
{
    FWowStreamingProfile P(TEXT("wmoPrepareWorker")); auto Result=MakeShared<FWowPreparedWmoGroup>(); Result->Index=Index;
    TArray<uint8> Raw; if(!Mpq || !Mpq->ReadFile(GetGroupPath(Path,Index),Raw)) return Result;
    Result->Data=MakeShared<FWmoGroupData>(FWmoParser::ParseGroup(Raw));
    if(!Result->Data->bIsValid || Result->Data->Vertices.IsEmpty() || Result->Data->Indices.IsEmpty()){Result->Data.Reset(); return Result;}
    Result->Lighting=FWowWmoLighting::Prepare(Root,*Result->Data);
    Result->RenderData=PrepareWmoGeometry(*Result->Data,Result->Lighting);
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
        Room.Lighting=Prepared?PreparedGroup->Lighting:FWowWmoLighting::Prepare(RootData,GroupData);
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
        UStaticMesh* GroupMesh = [&](){FWowStreamingProfile P(TEXT("wmoMesh")); return CreateStaticMeshFromWmoGroup(GroupData, RootData, WmoPath, GroupIdx, Mpq, Cache,Prepared?PreparedGroup.Get():nullptr);}();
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

        // Create liquid mesh for this group if MLIQ data exists
        if (GroupData.Liquid.HasLiquid())
        {
            const FWmoLiquidData& Liq = GroupData.Liquid;
            uint32 XTiles = Liq.XVerts - 1;
            uint32 YTiles = Liq.YVerts - 1;

            TArray<FVector3f> LiqVerts;
            TArray<FVector2f> LiqUVs;
            TArray<FVector4f> LiqColors;
            TArray<int32> LiqIndices;
            LiqVerts.Reserve(Liq.XVerts * Liq.YVerts);
            LiqUVs.Reserve(Liq.XVerts * Liq.YVerts);
            LiqColors.Reserve(Liq.XVerts * Liq.YVerts);

            int32 Category = Liq.GetLiquidCategory();

            for (uint32 y = 0; y < Liq.YVerts; y++)
            {
                for (uint32 x = 0; x < Liq.XVerts; x++)
                {
                    uint32 Idx = y * Liq.XVerts + x;
                    float Height = (Idx < (uint32)Liq.Vertices.Num()) ? Liq.Vertices[Idx].Height : 0.0f;

                    // MLIQ grid in WMO model space (X=east, Y=north, Z=up)
                    constexpr float LIQUID_UNIT = 4.1667f;
                    float ModelX = Liq.Position.X + LIQUID_UNIT * x;
                    float ModelY = Liq.Position.Y + LIQUID_UNIT * y;
                    float ModelZ = Height;

                    // WMO model → UE local: (Y, X, Z) * SCALE (same as group mesh)
                    LiqVerts.Add(FVector3f(ModelY * FWowCoordinate::SCALE,
                                           ModelX * FWowCoordinate::SCALE,
                                           ModelZ * FWowCoordinate::SCALE));

                    float U = (float)x / FMath::Max(1u, Liq.XVerts - 1);
                    float V = (float)y / FMath::Max(1u, Liq.YVerts - 1);
                    LiqUVs.Add(FVector2f(U, V));

                    // Depth opacity from flow data
                    float DepthAlpha = 0.7f;
                    if (Idx < (uint32)Liq.Vertices.Num())
                    {
                        DepthAlpha = FMath::Lerp(0.3f, 0.9f, Liq.Vertices[Idx].Flow1 / 255.0f);
                    }
                    if (Category == 2 || Category == 3) DepthAlpha = 1.0f;

                    FVector4f VC;
                    switch (Category)
                    {
                    case 0: case 1: VC = FVector4f(0.1f, 0.3f, 0.6f, DepthAlpha); break;
                    case 2: VC = FVector4f(1.0f, 0.4f, 0.1f, 1.0f); break;
                    case 3: VC = FVector4f(0.2f, 0.7f, 0.1f, 1.0f); break;
                    default: VC = FVector4f(0.1f, 0.3f, 0.6f, DepthAlpha); break;
                    }
                    LiqColors.Add(VC);
                }
            }

            // Build triangles, respecting tile visibility flags
            for (uint32 y = 0; y < YTiles; y++)
            {
                for (uint32 x = 0; x < XTiles; x++)
                {
                    uint32 TileIdx = y * XTiles + x;
                    if (TileIdx < (uint32)Liq.TileFlags.Num())
                    {
                        // Bit 3 (0x08) means tile is invisible
                        if (Liq.TileFlags[TileIdx] & 0x08) continue;
                    }

                    int32 TL = y * Liq.XVerts + x;
                    int32 TR = TL + 1;
                    int32 BL = TL + Liq.XVerts;
                    int32 BR = BL + 1;

                    LiqIndices.Add(TL); LiqIndices.Add(BL); LiqIndices.Add(TR);
                    LiqIndices.Add(TR); LiqIndices.Add(BL); LiqIndices.Add(BR);
                }
            }

            if (LiqIndices.Num() > 0)
            {
                // Build liquid static mesh via FMeshDescription
                FMeshDescription LiqMeshDesc;
                FStaticMeshAttributes LiqAttrs(LiqMeshDesc);
                LiqAttrs.Register();

                auto LiqVertPos = LiqAttrs.GetVertexPositions();
                auto LiqInstNormals = LiqAttrs.GetVertexInstanceNormals();
                auto LiqInstTangents = LiqAttrs.GetVertexInstanceTangents();
                auto LiqInstBinSigns = LiqAttrs.GetVertexInstanceBinormalSigns();
                auto LiqInstUVs = LiqAttrs.GetVertexInstanceUVs();
                auto LiqInstColors = LiqAttrs.GetVertexInstanceColors();

                FPolygonGroupID LiqPolyGroup = LiqMeshDesc.CreatePolygonGroup();
                LiqMeshDesc.ReserveNewVertices(LiqVerts.Num());
                LiqMeshDesc.ReserveNewVertexInstances(LiqVerts.Num());
                LiqMeshDesc.ReserveNewPolygons(LiqIndices.Num() / 3);

                TArray<FVertexInstanceID> LiqInstIDs;
                LiqInstIDs.SetNum(LiqVerts.Num());

                for (int32 v = 0; v < LiqVerts.Num(); v++)
                {
                    FVertexID VID = LiqMeshDesc.CreateVertex();
                    LiqVertPos[VID] = LiqVerts[v];
                    FVertexInstanceID IID = LiqMeshDesc.CreateVertexInstance(VID);
                    LiqInstIDs[v] = IID;
                    LiqInstNormals[IID] = FVector3f(0, 0, 1);
                    LiqInstTangents[IID] = FVector3f(1, 0, 0);
                    LiqInstBinSigns[IID] = 1.0f;
                    LiqInstUVs.Set(IID, 0, (v < LiqUVs.Num()) ? LiqUVs[v] : FVector2f(0, 0));
                    LiqInstColors[IID] = (v < LiqColors.Num()) ? LiqColors[v] : FVector4f(1, 1, 1, 0.7f);
                }

                for (int32 t = 0; t < LiqIndices.Num(); t += 3)
                {
                    TArray<FVertexInstanceID> Tri;
                    Tri.Add(LiqInstIDs[LiqIndices[t]]);
                    Tri.Add(LiqInstIDs[LiqIndices[t + 1]]);
                    Tri.Add(LiqInstIDs[LiqIndices[t + 2]]);
                    LiqMeshDesc.CreatePolygon(LiqPolyGroup, Tri);
                }

                UStaticMesh* LiqSM = NewObject<UStaticMesh>();
                UMaterial* LiqMat = FWowWaterMaterial::GetMaterialForCategory(Category);
                FWowRuntimeMeshMaterials::AssignSingle(LiqSM, LiqMeshDesc, LiqMat);
                TArray<const FMeshDescription*> LiqDescs;
                LiqDescs.Add(&LiqMeshDesc);
                UStaticMesh::FBuildMeshDescriptionsParams LiqBuild;
                LiqBuild.bBuildSimpleCollision = false;
                LiqBuild.bFastBuild = true;
                LiqSM->BuildFromMeshDescriptions(LiqDescs, LiqBuild);
                LiqSM->NeverStream = true;
                LiqSM->InitResources();
                for (FStaticMaterial& Mat : LiqSM->GetStaticMaterials()) { Mat.UVChannelData.bInitialized = true; }

                if (LiqMat)
                {
                    if (LiqSM->GetStaticMaterials().Num() <= 0)
                    {
                        LiqSM->GetStaticMaterials().SetNum(1);
                    }
                    LiqSM->GetStaticMaterials()[0].MaterialInterface = LiqMat;
                    LiqSM->GetStaticMaterials()[0].UVChannelData.bInitialized = true;
                }

                FName LiqCompName = *FString::Printf(TEXT("WmoLiquid_%d"), GroupIdx);
                UStaticMeshComponent* LiqComp = NewObject<UStaticMeshComponent>(WmoActor, LiqCompName);
                LiqComp->SetupAttachment(RootComp);
                LiqComp->SetStaticMesh(LiqSM);
                LiqComp->SetCastShadow(false);
                LiqComp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
                LiqComp->RegisterComponent();

                UE_LOG(LogWowWmo, Log, TEXT("  Created WMO liquid mesh for group %d (%d tris, cat=%d)"),
                    GroupIdx, LiqIndices.Num() / 3, Category);
            }
        }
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
    const FWmoGroupData& GroupData, const FWmoRootData& RootData,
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

    const auto Lighting=Prepared?TArray<FLinearColor>():FWowWmoLighting::Prepare(RootData,GroupData);
    const int32 LightingCount=Prepared?Prepared->Lighting.Num():Lighting.Num();
    // UnifiedRender selects daylight for every non-transition batch of an exterior group.
    const bool bUnifiedExterior = (RootData.Flags & 0x2) && (GroupData.Flags & 0x48) &&
        GroupData.TransitionBatchCount == 0 &&
        GroupData.InteriorBatchCount + GroupData.ExteriorBatchCount == GroupData.Batches.Num();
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
                    Tex = FWowTerrainMaterial::LoadBlpTexture(WmoMat.TexturePath1, Mpq, Cache);
                }

                if (Tex)
                {
                    UMaterialInstanceDynamic* MID = UMaterialInstanceDynamic::Create(BaseMat, SM);
                    MID->SetTextureParameterValue(FName(TEXT("Layer0Texture")), Tex);
                    MID->SetScalarParameterValue(TEXT("UseTextureAlpha"), WmoMat.BlendMode != 0 ? 1.f : 0.f);
                    MID->SetScalarParameterValue(TEXT("ShowBackfaces"), (WmoMat.Flags & 0x4) ? 1.f : 0.f);
                    const bool bUnlit = (WmoMat.Flags & 0x1) != 0;
                    // The unified exterior pass adds vertex lighting instead of tinting the base texture.
                    const bool bAddLight = bUnifiedExterior && !bUnlit && !GroupData.VertexColors.IsEmpty() &&
                        LightingCount == GroupData.Vertices.Num();
                    const bool bUseBaked = LightingCount == GroupData.Vertices.Num() && !bAddLight;
                    MID->SetScalarParameterValue(TEXT("UnifiedExterior"), bAddLight ? 1.f : 0.f);
                    MID->SetScalarParameterValue(TEXT("BakedLightStrength"), bUseBaked ? 1.f : 0.f);
                    MID->SetVectorParameterValue(TEXT("WmoAmbient"),(RootData.Flags&2) || GroupData.VertexColors.IsEmpty()?FLinearColor::Black:FLinearColor(RootData.AmbientColor.R/255.f,RootData.AmbientColor.G/255.f,RootData.AmbientColor.B/255.f));
                    MID->SetScalarParameterValue(TEXT("Unlit"), bUnlit ? 1.f : 0.f);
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
    FWowRuntimeStaticMesh::Initialize(SM,Prepared?MoveTemp(Prepared->RenderData):PrepareWmoGeometry(GroupData,Lighting),SectionMaterials);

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
