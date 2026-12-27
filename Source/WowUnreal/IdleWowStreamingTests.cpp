#include "Misc/AutomationTest.h"
#include "Components/StaticMeshComponent.h"
#include "Coord/WowCoordinate.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "WowTerrainGeometry.h"
#include "WowTerrainMeshBuilder.h"
#include "WowWorldManager.h"
#include "Formats/AdtTypes.h"
#include "StaticMeshAttributes.h"
#include "StaticMeshResources.h"
#include "Async/Async.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowLod1Placement, "WowUnreal.World.Lod1Placement",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowLod1Placement::RunTest(const FString&)
{
    auto* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Test world"), World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    auto* Manager = World->SpawnActor<AWowWorldManager>();
    auto Data = MakeUnique<FAdtData>();
    Data->bIsValid = true;
    for (auto& Chunk : Data->Chunks) Chunk.Holes = 0xffff;
    auto& Chunk = Data->Chunks[0];
    Chunk.Holes = 0;
    Chunk.IndexX = Chunk.IndexY = 8;
    Chunk.WorldZ = 75.f;
    for (FVector& Normal : Chunk.Normals) Normal = FVector::UpVector;

    for (const FIntPoint Tile : {FIntPoint(29, 33), FIntPoint(34, 29)})
    {
        Manager->SpawnLod1Tile(Tile.X, Tile.Y, *Data, MakeShared<FWowTerrainGeometry>(*Data, Tile.X, Tile.Y, true));
        auto* Actor = Manager->Lod1Tiles.FindRef(Manager->TileKey(Tile.X, Tile.Y)).Get();
        auto* Mesh = Actor ? Actor->FindComponentByClass<UStaticMeshComponent>() : nullptr;
        if (TestNotNull(TEXT("The real LOD1 spawn path registers its mesh"), Mesh))
        {
            const FVector Expected = FWowCoordinate::TileToWorld(Tile.X, Tile.Y);
            TestTrue(TEXT("A distant LOD1 actor is registered at its tile center"),
                Actor->GetActorLocation().Equals(Expected, 0.1));
            TestTrue(TEXT("The rendered mesh uses the same tile-local frame"),
                Mesh->GetComponentLocation().Equals(Expected, 0.1));
            const FVector Bounds = Mesh->Bounds.Origin - Expected;
            TestTrue(TEXT("The sample chunk is at its proper position and elevation"),
                FMath::Abs(Bounds.X) < 3400. && FMath::Abs(Bounds.Y) < 3400. && FMath::IsNearlyEqual(Bounds.Z, 7500., .1));
            TestEqual(TEXT("Visual LOD1 does not obstruct movement or selection"),
                Mesh->GetCollisionEnabled(), ECollisionEnabled::NoCollision);
        }
    }

    World->DestroyWorld(false);
    GEngine->DestroyWorldContext(World);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowWorkerTerrain,"WowUnreal.World.WorkerTerrainGeometry",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FIdleWowWorkerTerrain::RunTest(const FString&)
{
    auto Data=MakeShared<FAdtData>(); Data->bIsValid=true;
    for(int32 I=0;I<256;++I)
    {
        auto& C=Data->Chunks[I]; C.IndexX=I%16; C.IndexY=I/16; C.WorldZ=30+I*.1f; C.TextureIndices={I%4,4,5};
        for(int32 V=0;V<145;++V){C.Heights[V]=FMath::Sin(float(V)*.07f); C.Normals[V]=FVector(.1,1,.2).GetSafeNormal();}
    }
    Data->Chunks[0].Holes=0x1021; Data->Chunks[255].Holes=0xffff;
    auto Future=Async(EAsyncExecution::ThreadPool,[Data](){return MakeShared<FWowTerrainGeometry>(*Data,32,48);});
    auto Geometry=Future.Get(); const auto& Render=Geometry->RenderData->LODResources[0];
    const auto& Positions=Render.VertexBuffers.PositionVertexBuffer; const auto& UVs=Render.VertexBuffers.StaticMeshVertexBuffer;
    if (!TestEqual(TEXT("Detailed terrain stores UVs for the alpha atlas, tiled texture and cell index"), int32(UVs.GetNumTexCoords()), 3)) return false;
    TestEqual(TEXT("All visible chunks survive worker preparation"),Geometry->Chunks,255);
    int32 Vertex=0,Triangles=0;
    for(int32 I=0;I<256;++I)
    {
        const auto Original=FTerrainMeshBuilder::BuildChunkMesh(Data->Chunks[I],32,48); if(Original.Indices.IsEmpty()) continue;
        Triangles+=Original.Indices.Num()/3;
        for(int32 V=0;V<Original.Vertices.Num();++V,++Vertex)
        {
            if(Positions.VertexPosition(Vertex)!=FVector3f(Original.Vertices[V]) || UVs.GetVertexUV(Vertex,0)!=FVector2f(Original.UVs[V]) || UVs.GetVertexUV(Vertex,1)!=FVector2f(Original.TiledUVs[V]) || UVs.GetVertexUV(Vertex,2)!=FVector2f(Data->Chunks[I].IndexX,Data->Chunks[I].IndexY))
            {AddError(TEXT("Worker changed terrain position or alpha/tiled/cell UVs")); return false;}
        }
    }
    TestEqual(TEXT("Original triangle/hole topology survives the handoff"),int32(Render.IndexBuffer.GetNumIndices()),Triangles*3);
    int32 SectionTriangles=0;
    for(int32 I=0;I<Render.Sections.Num();++I) {SectionTriangles+=Render.Sections[I].NumTriangles; TestEqual(TEXT("Explicit material indices survive direct runtime buffers"),Render.Sections[I].MaterialIndex,I);}
    TestEqual(TEXT("All section triangles remain drawable"),SectionTriangles,Triangles);
    TestEqual(TEXT("Independent runtime collision has identical triangle count"),Geometry->CollisionIndices.Num(),Triangles*3);
    auto Lod=Async(EAsyncExecution::ThreadPool,[Data](){return MakeShared<FWowTerrainGeometry>(*Data,32,48,true);}).Get();
    TestTrue(TEXT("LOD worker does not allocate full-detail alpha textures or collision"),Lod->AlphaPixels.IsEmpty() && Lod->CollisionVertices.IsEmpty() && Lod->Chunks==255);
    TestEqual(TEXT("LOD1 terrain stores two UV channels"),
        int32(Lod->RenderData->LODResources[0].VertexBuffers.StaticMeshVertexBuffer.GetNumTexCoords()), 2);
    return true;
}
#endif
