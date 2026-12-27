#include "Misc/AutomationTest.h"
#include "WowRuntimeStaticMesh.h"
#include "WowRuntimeMeshMaterials.h"
#include "Engine/StaticMesh.h"
#include "Materials/Material.h"
#include "MeshDescription.h"
#include "StaticMeshAttributes.h"
#include "StaticMeshResources.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Components/StaticMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "Formats/AdtTypes.h"
#include "Formats/WmoParser.h"
#include "GameFramework/Actor.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Mpq/MpqManager.h"
#include "WowAssetCache.h"
#include "WowTerrainMaterial.h"
#include "WowWmoRenderer.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowObjectBuffers,"WowUnreal.Rendering.ObjectBuffersMatchEngineBuilder",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FIdleWowObjectBuffers::RunTest(const FString&)
{
    FMeshDescription Mesh; FStaticMeshAttributes A(Mesh); A.Register(); const auto Group=Mesh.CreatePolygonGroup();
    TArray<FVertexInstanceID> Triangle;
    for(int32 I=0;I<3;++I)
    {
        const auto V=Mesh.CreateVertex();
        A.GetVertexPositions()[V]=FVector3f(I==1?100:0,I==2?100:0,10);
        const auto VI=Mesh.CreateVertexInstance(V); Triangle.Add(VI);
        A.GetVertexInstanceNormals()[VI]=FVector3f(0,0,1); A.GetVertexInstanceTangents()[VI]=FVector3f(1,0,0); A.GetVertexInstanceBinormalSigns()[VI]=1;
        A.GetVertexInstanceUVs().Set(VI,0,FVector2f(I*.25f,.75f)); A.GetVertexInstanceColors()[VI]=FVector4f(.1f+I*.2f,.5f,1,.25f);
    }
    Mesh.CreatePolygon(Group,Triangle);
    auto* Original=NewObject<UStaticMesh>(); Original->bAllowCPUAccess=true; Original->CreateBodySetup();
    FWowRuntimeMeshMaterials::AssignSingle(Original,Mesh,UMaterial::GetDefaultMaterial(MD_Surface));
    UStaticMesh::FBuildMeshDescriptionsParams P; P.bBuildSimpleCollision=false; P.bFastBuild=true;
    Original->BuildFromMeshDescriptions(TArray<const FMeshDescription*>{&Mesh},P);
    auto Prepared=FWowRuntimeStaticMesh::Prepare(Mesh,true,true);
    const auto& Old=Original->GetRenderData()->LODResources[0]; const auto& New=Prepared->LODResources[0];
    TestTrue(TEXT("WMO/M2 retain actual section shadow flags, not just component flags"),New.Sections.Num()==1 && New.Sections[0].bCastShadow);
    TestEqual(TEXT("Original material section indices survive"),New.Sections[0].MaterialIndex,Old.Sections[0].MaterialIndex);
    for(int32 I=0;I<3;++I)
    {
        TestEqual(TEXT("Prepared authored colours match Unreal's previous mesh builder byte-for-byte"),New.VertexBuffers.ColorVertexBuffer.VertexColor(I),Old.VertexBuffers.ColorVertexBuffer.VertexColor(I));
        TestTrue(TEXT("Original object positions and UVs survive"),New.VertexBuffers.PositionVertexBuffer.VertexPosition(I)==Old.VertexBuffers.PositionVertexBuffer.VertexPosition(I) && New.VertexBuffers.StaticMeshVertexBuffer.GetVertexUV(I,0)==Old.VertexBuffers.StaticMeshVertexBuffer.GetVertexUV(I,0));
    }
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowHyjalWmoSurface, "WowUnreal.Rendering.HyjalWmoSurface",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowHyjalWmoSurface::RunTest(const FString&)
{
    FString DataPath;
    if (!FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath))
    {
        AddError(TEXT("Supply existing -wowdata"));
        return false;
    }

    FMpqManager Mpq;
    TArray<uint8> Raw;
    const FString Model = TEXT("WORLD\\WMO\\DUNGEON\\CAVERNSOFTIME\\CAVERNSOFTIMEHYJAL.WMO");
    const FString Sand = TEXT("DUNGEONS\\TEXTURES\\FLOOR\\JLO_CVRNS_SAND.BLP");
    if (!TestTrue(TEXT("Read the original Hyjal cave root"), Mpq.Initialize(DataPath) && Mpq.ReadFile(Model, Raw)))
    {
        return false;
    }
    auto Root = FWmoParser::ParseRoot(Raw);
    if (!TestTrue(TEXT("Cave material 0 is tiled MapObjDiffuse sand"),
        Root.RootId == 4632 && Root.Materials.IsValidIndex(0) && Root.Materials[0].Shader == 0 &&
        Root.Materials[0].Flags == 0 && Root.Materials[0].TexturePath1 == Sand))
    {
        return false;
    }

    const auto Group = FWowWmoRenderer::PrepareGroup(&Mpq, Model, Root, 0);
    if (!TestTrue(TEXT("Entrance group prepares runtime vertex buffers"), Group->Data &&
        Group->Data->GroupId == 21314 && Group->RenderData && Group->RenderData->LODResources.Num() == 1))
    {
        return false;
    }
    const auto& Buffers = Group->RenderData->LODResources[0].VertexBuffers;
    if (!TestTrue(TEXT("The sand triangle's vertices have color and UV data"),
        Buffers.ColorVertexBuffer.GetNumVertices() > 22 && Buffers.StaticMeshVertexBuffer.GetNumVertices() > 22))
    {
        return false;
    }
    // At the area trigger the floor is triangle 32, with original MOCV colors
    // (15,21,38,0), (8,11,22,0) and (11,14,28,0). Classic MapObjDiffuse
    // interpolates the prepared colors and doubles their product with the texture.
    TestEqual(TEXT("Sand vertex 17 retains the prepared MOCV bytes"), Buffers.ColorVertexBuffer.VertexColor(17), FColor(7, 10, 19, 0));
    TestEqual(TEXT("Sand vertex 21 retains the prepared MOCV bytes"), Buffers.ColorVertexBuffer.VertexColor(21), FColor(4, 5, 11, 0));
    TestEqual(TEXT("Sand vertex 22 retains the prepared MOCV bytes"), Buffers.ColorVertexBuffer.VertexColor(22), FColor(5, 7, 14, 0));
    TestTrue(TEXT("Sand retains the authored tiled UVs"),
        Buffers.StaticMeshVertexBuffer.GetVertexUV(17, 0).Equals(FVector2f(-11.2730093f, 9.9556656f), .004f));

    const auto LampRoom = FWowWmoRenderer::PrepareGroup(&Mpq, Model, Root, 4);
    constexpr int32 LampFloorTriangle = 215 * 3;
    if (!TestTrue(TEXT("Kalidar's illuminated sand triangle is present in group 21318"),
        LampRoom->Data && LampRoom->Data->GroupId == 21318 && LampRoom->RenderData &&
        LampRoom->RenderData->LODResources.Num() == 1 && LampRoom->Data->Indices.IsValidIndex(LampFloorTriangle + 2)))
    {
        return false;
    }
    const auto& LampColors = LampRoom->RenderData->LODResources[0].VertexBuffers.ColorVertexBuffer;
    const uint16 LampVertices[] = {95, 93, 61};
    const FColor Expected[] = {FColor(62, 106, 155, 0), FColor(64, 108, 159, 0), FColor(49, 85, 122, 0)};
    for (int32 Corner = 0; Corner < UE_ARRAY_COUNT(LampVertices); ++Corner)
    {
        const uint16 Vertex = LampVertices[Corner];
        TestEqual(TEXT("The stock sand triangle uses the expected vertex"), LampRoom->Data->Indices[LampFloorTriangle + Corner], Vertex);
        if (TestTrue(TEXT("Kalidar sand vertex exists in the GPU buffer"), Vertex < LampColors.GetNumVertices()))
        {
            TestEqual(TEXT("Bright and ordinary MOCV bytes survive together in the triangle"),
                LampColors.VertexColor(Vertex), Expected[Corner]);
        }
    }

    FWowAssetCache Cache;
    auto* Terrain = FWowTerrainMaterial::LoadBlpTexture(Sand, &Mpq, &Cache);
    if (!TestNotNull(TEXT("Preload the shared base-only terrain cache entry"), Terrain))
    {
        return false;
    }

    auto* World = UWorld::CreateWorld(EWorldType::Game, false);
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    Root.Doodads.Reset();
    const auto SpawnSandTexture = [&](int32 GroupIndex)
    {
        auto* Wmo = FWowWmoRenderer::SpawnWmo(World, Model, FAdtWmoPlacement(), &Mpq, &Cache, nullptr,
            &Root, GroupIndex, 1, GroupIndex == 0 ? Group : nullptr);
        const FName MeshName(*FString::Printf(TEXT("WmoGroup_%d"), GroupIndex));
        const auto* Mesh = Wmo ? FindObjectFast<UStaticMeshComponent>(Wmo, MeshName) : nullptr;
        const auto* Material = Mesh ? Cast<UMaterialInstanceDynamic>(Mesh->GetMaterial(0)) : nullptr;
        UTexture* Texture = nullptr;
        if (Material)
        {
            Material->GetTextureParameterValue(FMaterialParameterInfo(TEXT("Layer0Texture")), Texture);
        }
        return Cast<UTexture2D>(Texture);
    };

    auto* Tiled = SpawnSandTexture(0);
    TestTrue(TEXT("A neighbouring stock batch reuses the tiled texture"), Tiled && SpawnSandTexture(1) == Tiled);
    Root.Materials[0].Flags |= 0x40; // Exercise the same source BLP with clamped U.
    auto* Clamped = SpawnSandTexture(2);
    if (TestNotNull(TEXT("Sand has a bound WMO texture"), Tiled))
    {
        TestTrue(TEXT("The WMO sampler is distinct from the existing terrain entry"), Tiled != Terrain);
        TestEqual(TEXT("Sand preserves the authored nine-mip DXT1 chain"), Tiled->GetNumMips(), 9);
        TestTrue(TEXT("Sand samples trilinearly with both axes wrapped"),
            Tiled->Filter == TF_Trilinear && Tiled->AddressX == TA_Wrap && Tiled->AddressY == TA_Wrap);
    }
    if (TestNotNull(TEXT("The clamped batch has a bound WMO texture"), Clamped))
    {
        TestTrue(TEXT("Addressing variants keep separate sampler state"), Clamped != Tiled &&
            Clamped->AddressX == TA_Clamp && Clamped->AddressY == TA_Wrap && Clamped->GetNumMips() == 9);
    }
    TestEqual(TEXT("The existing terrain entry keeps its base-only chain"), Terrain->GetNumMips(), 1);
    TestTrue(TEXT("The existing terrain entry keeps its wrap state"),
        Terrain->AddressX == TA_Wrap && Terrain->AddressY == TA_Wrap);
    World->DestroyWorld(false);
    GEngine->DestroyWorldContext(World);
    return true;
}
#endif
