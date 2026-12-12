#include "WowWmoPortalSnapshot.h"
#include "Algo/Count.h"
#include "Components/StaticMeshComponent.h"
#include "ConvexVolume.h"
#include "Coord/WowCoordinate.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/GameViewportClient.h"
#include "Engine/LocalPlayer.h"
#include "Engine/StaticMesh.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/Pawn.h"
#include "ProceduralMeshComponent.h"
#include "SceneView.h"
#include "WowWmoArea.h"
#include "WowWorldManager.h"

namespace
{
TArray<TSharedPtr<FJsonValue>> Numbers(std::initializer_list<double> Values)
{
    TArray<TSharedPtr<FJsonValue>> Result;
    for (double Value : Values) Result.Add(MakeShared<FJsonValueNumber>(Value));
    return Result;
}

TSharedRef<FJsonObject> DescribeRoom(const FWowWmoLocation& Room)
{
    auto Result = MakeShared<FJsonObject>();
    const auto* Area = Room.Component.Get();
    Result->SetNumberField(TEXT("root"), Area ? Area->RootId : 0);
    Result->SetNumberField(TEXT("group"), Room.Group);
    Result->SetNumberField(TEXT("floor"), Room.FloorId);
    Result->SetBoolField(TEXT("indoors"), Room.Indoors);
    Result->SetBoolField(TEXT("minimap"), Room.Minimap);
    Result->SetBoolField(TEXT("usesWmoLighting"), Room.bUsesWmoLighting);
    Result->SetNumberField(TEXT("outdoorLight"), Room.OutdoorLight);
    Result->SetArrayField(TEXT("lighting"), Numbers({Room.Lighting.R, Room.Lighting.G, Room.Lighting.B, Room.Lighting.A}));
    return Result;
}

TSharedRef<FJsonObject> DescribeRoot(const UWowWmoAreaComponent& Area, const FWowWmoLocation& CameraRoom,
    const FSceneViewProjectionData& Projection, const FConvexVolume& Frustum, const FMatrix& ViewProjection)
{
    auto Root = MakeShared<FJsonObject>();
    AActor* Owner = Area.GetOwner();
    Root->SetNumberField(TEXT("root"), Area.RootId);
    Root->SetStringField(TEXT("path"), Area.Path);
    Root->SetBoolField(TEXT("moving"), Owner->ActorHasTag(UWowWmoAreaComponent::TransportGeometryTag));
    Root->SetNumberField(TEXT("cameraGroup"), CameraRoom.Component.Get() == &Area ? CameraRoom.Group : INDEX_NONE);
    const FVector LocalEye = Area.ToLocal(Projection.ViewOrigin);
    Root->SetArrayField(TEXT("eyeModel"), Numbers({LocalEye.X, LocalEye.Y, LocalEye.Z}));

    TArray<TSharedPtr<FJsonValue>> Groups;
    for (int32 Index = 0; Index < Area.Groups.Num(); ++Index)
    {
        const auto& Group = Area.Groups[Index];
        auto Item = MakeShared<FJsonObject>();
        Item->SetNumberField(TEXT("index"), Index);
        Item->SetNumberField(TEXT("groupId"), Group.Id);
        Item->SetNumberField(TEXT("flags"), Group.Flags);
        Item->SetBoolField(TEXT("hasGroupData"), Group.Bounds.IsValid != 0);
        Item->SetBoolField(TEXT("eyeInBounds"), Group.Bounds.IsValid && Group.Bounds.IsInsideOrOn(LocalEye));
        const auto* Mesh = FindObjectFast<UStaticMeshComponent>(Owner, FName(*FString::Printf(TEXT("WmoGroup_%d"), Index)));
        if (Mesh && Mesh->IsRegistered() && Mesh->GetStaticMesh())
        {
            const UStaticMesh* Asset = Mesh->GetStaticMesh();
            const double AgeOnScreen = Area.GetWorld()->GetTimeSeconds() - Mesh->GetLastRenderTimeOnScreen();
            Item->SetBoolField(TEXT("meshVisible"), Mesh->IsVisible() && !Owner->IsHidden());
            Item->SetBoolField(TEXT("inFrustum"), Frustum.IntersectBox(Mesh->Bounds.Origin, Mesh->Bounds.BoxExtent));
            Item->SetBoolField(TEXT("recentOnScreen"), AgeOnScreen >= 0. && AgeOnScreen <= .15);
            Item->SetNumberField(TEXT("secondsSinceOnScreen"), AgeOnScreen);
            Item->SetNumberField(TEXT("lod0Triangles"), Asset->GetNumLODs() ? Asset->GetNumTriangles(0) : 0);
            Item->SetNumberField(TEXT("naniteAssetTriangles"), Asset->HasValidNaniteData() ? Asset->GetNumNaniteTriangles() : 0);
            Item->SetBoolField(TEXT("castsShadow"), Mesh->CastShadow != 0);
            Item->SetBoolField(TEXT("castsDynamicShadow"), Mesh->CastShadow && Mesh->bCastDynamicShadow);
            Item->SetBoolField(TEXT("castsTwoSidedShadow"), Mesh->CastShadow && Mesh->bCastShadowAsTwoSided);
        }
        if (const auto* Collision = Group.Collision.Get())
        {
            const bool bQueryCollision = Collision->IsRegistered() && Collision->IsQueryCollisionEnabled();
            Item->SetBoolField(TEXT("blocksPawn"), bQueryCollision && Collision->GetCollisionResponseToChannel(ECC_Pawn) == ECR_Block);
            Item->SetBoolField(TEXT("blocksCamera"), bQueryCollision && Collision->GetCollisionResponseToChannel(ECC_Camera) == ECR_Block);
            Item->SetBoolField(TEXT("blocksVisibility"), bQueryCollision && Collision->GetCollisionResponseToChannel(ECC_Visibility) == ECR_Block);
        }
        Item->SetNumberField(TEXT("preparedLightingVertices"), Group.Lighting.Num());
        Item->SetNumberField(TEXT("preparedBlackRgbVertices"), Algo::CountIf(Group.Lighting, [](const FLinearColor& Color)
        {
            return FMath::Max3(Color.R, Color.G, Color.B) < .001f;
        }));
        TArray<TSharedPtr<FJsonValue>> Exits;
        for (int32 RefIndex = Group.PortalStart; RefIndex < Group.PortalStart + Group.PortalCount; ++RefIndex)
        {
            if (!Area.PortalRefs.IsValidIndex(RefIndex)) break;
            const auto& Ref = Area.PortalRefs[RefIndex];
            auto Exit = MakeShared<FJsonObject>();
            Exit->SetNumberField(TEXT("portal"), Ref.Portal);
            Exit->SetNumberField(TEXT("to"), Ref.Group);
            Exit->SetNumberField(TEXT("side"), Ref.Side);
            Exits.Add(MakeShared<FJsonValueObject>(Exit));
        }
        Item->SetArrayField(TEXT("exits"), Exits);
        Groups.Add(MakeShared<FJsonValueObject>(Item));
    }
    Root->SetArrayField(TEXT("groups"), Groups);

    TArray<TSharedPtr<FJsonValue>> Portals;
    for (const auto& Portal : Area.Portals)
    {
        auto Item = MakeShared<FJsonObject>();
        Item->SetNumberField(TEXT("eyeSide"), FVector::DotProduct(Portal.Normal, LocalEye) + Portal.Distance);
        TArray<TSharedPtr<FJsonValue>> Vertices;
        if (Portal.Count >= 3 && Portal.Start + Portal.Count <= Area.PortalVertices.Num())
            for (int32 Index = Portal.Start; Index < Portal.Start + Portal.Count; ++Index)
            {
                const FVector4 Clip = ViewProjection.TransformFVector4(FVector4(Area.ToWorld(Area.PortalVertices[Index]), 1.));
                Vertices.Add(MakeShared<FJsonValueArray>(Numbers({Clip.X, Clip.Y, Clip.Z, Clip.W})));
            }
        Item->SetArrayField(TEXT("clipVertices"), Vertices);
        Portals.Add(MakeShared<FJsonValueObject>(Item));
    }
    Root->SetArrayField(TEXT("portals"), Portals);
    return Root;
}

TSharedRef<FJsonObject> CollisionRay(APlayerController& Controller, const FVector2D& Pixel)
{
    auto Row = MakeShared<FJsonObject>();
    Row->SetArrayField(TEXT("pixel"), Numbers({Pixel.X, Pixel.Y}));
    FVector Origin, Direction;
    if (!Controller.DeprojectScreenPositionToWorld(Pixel.X, Pixel.Y, Origin, Direction)) return Row;
    FCollisionQueryParams Query(SCENE_QUERY_STAT(WmoPortalAuditRay), true, Controller.GetPawn());
    Query.bReturnFaceIndex = true;
    FHitResult Hit;
    if (!Controller.GetWorld()->LineTraceSingleByChannel(Hit, Origin, Origin + Direction * 35000., ECC_Camera, Query)) return Row;
    Row->SetStringField(TEXT("actor"), GetNameSafe(Hit.GetActor()));
    Row->SetStringField(TEXT("body"), GetNameSafe(Hit.GetComponent()));
    Row->SetNumberField(TEXT("faceIndex"), Hit.FaceIndex);
    Row->SetNumberField(TEXT("distanceYards"), Hit.Distance / FWowCoordinate::SCALE);
    const auto* Actor = Hit.GetActor();
    const auto* Area = Actor ? Actor->FindComponentByClass<UWowWmoAreaComponent>() : nullptr;
    if (!Area) return Row;
    Row->SetNumberField(TEXT("root"), Area->RootId);
    for (int32 Index = 0; Index < Area->Groups.Num(); ++Index)
    {
        const auto& Group = Area->Groups[Index];
        if (Group.Collision.Get() != Hit.GetComponent()) continue;
        Row->SetNumberField(TEXT("group"), Index);
        const auto* Collision = Cast<UProceduralMeshComponent>(Hit.GetComponent());
        const auto* Section = Collision ? const_cast<UProceduralMeshComponent*>(Collision)->GetProcMeshSection(0) : nullptr;
        if (Section && Hit.FaceIndex >= 0 && Section->ProcIndexBuffer.IsValidIndex(Hit.FaceIndex * 3 + 2))
        {
            TArray<TSharedPtr<FJsonValue>> Colors;
            for (int32 Corner = 0; Corner < 3; ++Corner)
            {
                const uint32 Vertex = Section->ProcIndexBuffer[Hit.FaceIndex * 3 + Corner];
                if (!Group.Lighting.IsValidIndex(Vertex)) break;
                const auto& Color = Group.Lighting[Vertex];
                Colors.Add(MakeShared<FJsonValueArray>(Numbers({Color.R, Color.G, Color.B, Color.A})));
            }
            Row->SetArrayField(TEXT("preparedTriangleColors"), Colors);
        }
        break;
    }
    return Row;
}
}

TSharedPtr<FJsonObject> WowWmoPortalSnapshot(APlayerController& Controller, uint32 MapId, const FJsonObject& Step)
{
    UWorld* World = Controller.GetWorld();
    const auto* Player = Controller.GetLocalPlayer();
    const APawn* Pawn = Controller.GetPawn();
    if (!World || !Pawn || !Player || !Player->ViewportClient || !Player->ViewportClient->Viewport) return {};
    FSceneViewProjectionData Projection;
    if (!Player->GetProjectionData(Player->ViewportClient->Viewport, Projection)) return {};
    const FMatrix ViewProjection = Projection.ComputeViewProjectionMatrix();
    FConvexVolume Frustum;
    GetViewFrustumBounds(Frustum, ViewProjection, true);
    const auto CameraRoom = UWowWmoAreaComponent::Locate(World, Projection.ViewOrigin, MapId);
    const FVector PawnLocation = Pawn->GetActorLocation();
    const auto Floor = UWowWmoAreaComponent::Locate(World, PawnLocation, MapId);
    const auto* FloorMeta = Floor.Component.Get();
    const bool bExteriorDeck = FloorMeta && FloorMeta->Groups.IsValidIndex(Floor.Group) &&
        (FloorMeta->Groups[Floor.Group].Flags & 8) && FloorMeta->GetOwner()->ActorHasTag(UWowWmoAreaComponent::TransportGeometryTag);

    TMap<uint32, const UWowWmoAreaComponent*> Nearest;
    const auto& WantedRoots = Step.GetArrayField(TEXT("roots"));
    for (const auto& RootId : WantedRoots) Nearest.Add(uint32(RootId->AsNumber()), nullptr);
    for (TActorIterator<AActor> It(World); It; ++It)
    {
        const auto* Meta = It->FindComponentByClass<UWowWmoAreaComponent>();
        if (!Meta || !Meta->Bounds.IsValid || It->IsActorBeingDestroyed() || It->IsHidden()) continue;
        auto* Existing = Nearest.Find(Meta->RootId);
        if (!Existing) continue;
        if (!*Existing || Meta->Bounds.ComputeSquaredDistanceToPoint(Meta->ToLocal(Projection.ViewOrigin)) <
            (*Existing)->Bounds.ComputeSquaredDistanceToPoint((*Existing)->ToLocal(Projection.ViewOrigin)))
            *Existing = Meta;
    }
    TArray<TSharedPtr<FJsonValue>> Roots;
    for (const auto& RootId : WantedRoots)
    {
        const auto* Area = Nearest.FindRef(uint32(RootId->AsNumber()));
        if (!Area) return {};
        Roots.Add(MakeShared<FJsonValueObject>(DescribeRoot(*Area, CameraRoom, Projection, Frustum, ViewProjection)));
    }

    auto Result = MakeShared<FJsonObject>();
    Result->SetNumberField(TEXT("mapId"), MapId);
    Result->SetNumberField(TEXT("worldSeconds"), World->GetTimeSeconds());
    FVector ViewOrigin;
    FRotator ViewRotation;
    Controller.GetPlayerViewPoint(ViewOrigin, ViewRotation);
    Result->SetArrayField(TEXT("cameraUE"), Numbers({Projection.ViewOrigin.X, Projection.ViewOrigin.Y, Projection.ViewOrigin.Z}));
    Result->SetArrayField(TEXT("cameraRotation"), Numbers({ViewRotation.Pitch, ViewRotation.Yaw, ViewRotation.Roll}));
    Result->SetArrayField(TEXT("pawnUE"), Numbers({PawnLocation.X, PawnLocation.Y, PawnLocation.Z}));
    for (TActorIterator<AWowWorldManager> It(World); It; ++It)
    {
        Result->SetBoolField(TEXT("streamingIdle"), It->IsStreamingWorkIdle());
        Result->SetNumberField(TEXT("pendingWmoGroups"), It->GetPendingWmoGroupCount());
        break;
    }
    Result->SetObjectField(TEXT("cameraRoom"), DescribeRoom(CameraRoom));
    Result->SetObjectField(TEXT("physicalFloor"), DescribeRoom(Floor));
    if (bExteriorDeck)
        Result->SetObjectField(TEXT("deckParentRoom"), DescribeRoom(UWowWmoAreaComponent::Locate(World, PawnLocation, MapId, FloorMeta->GetOwner())));
    Result->SetArrayField(TEXT("roots"), Roots);
    const FIntRect ViewRect = Projection.GetConstrainedViewRect();
    TArray<TSharedPtr<FJsonValue>> Rays;
    for (const FVector2D Ratio : {FVector2D(.18, .42), FVector2D(.46, .60), FVector2D(.76, .42)})
        Rays.Add(MakeShared<FJsonValueObject>(CollisionRay(Controller,
            FVector2D(ViewRect.Min.X, ViewRect.Min.Y) + FVector2D(ViewRect.Width(), ViewRect.Height()) * Ratio)));
    Result->SetArrayField(TEXT("cameraCollisionRays"), Rays);
    return Result;
}
