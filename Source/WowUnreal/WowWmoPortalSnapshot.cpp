#include "WowWmoPortalSnapshot.h"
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
#include "WowSkyManager.h"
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
    Result->SetNumberField(TEXT("unitGroundGroup"), Room.UnitGroundGroup);
    Result->SetNumberField(TEXT("unitGroundFace"), Room.UnitGroundFace);
    Result->SetArrayField(TEXT("unitFloor"), Numbers({Room.UnitFloor.R, Room.UnitFloor.G, Room.UnitFloor.B, Room.UnitFloor.A}));
    return Result;
}

TSharedRef<FJsonObject> DescribeRoot(const UWowWmoAreaComponent& Area, const FWowWmoLocation& CameraRoom,
    const FSceneViewProjectionData& Projection, const FConvexVolume& Frustum, const FMatrix& ViewProjection,
    bool bAuditMask)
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
            if (bAuditMask)
            {
                Item->SetBoolField(TEXT("renderMainPass"), Mesh->bRenderInMainPass);
                Item->SetBoolField(TEXT("renderDepthPass"), Mesh->bRenderInDepthPass);
            }
        }
        if (const auto* Collision = Group.Collision.Get())
        {
            const bool bQueryCollision = Collision->IsRegistered() && Collision->IsQueryCollisionEnabled();
            Item->SetBoolField(TEXT("blocksPawn"), bQueryCollision && Collision->GetCollisionResponseToChannel(ECC_Pawn) == ECR_Block);
            Item->SetBoolField(TEXT("blocksCamera"), bQueryCollision && Collision->GetCollisionResponseToChannel(ECC_Camera) == ECR_Block);
            Item->SetBoolField(TEXT("blocksVisibility"), bQueryCollision && Collision->GetCollisionResponseToChannel(ECC_Visibility) == ECR_Block);
        }
        Item->SetNumberField(TEXT("preparedLightingVertices"), Group.Lighting.Num());
        int32 BlackRgbVertices = 0;
        for (int32 Vertex = 0; Vertex < Group.Lighting.Num(); ++Vertex)
        {
            const FLinearColor Color = Group.Lighting.RoomColor(Vertex);
            if (FMath::Max3(Color.R, Color.G, Color.B) < .001f) ++BlackRgbVertices;
        }
        Item->SetNumberField(TEXT("preparedBlackRgbVertices"), BlackRgbVertices);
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
                const FLinearColor Color = Group.Lighting.RoomColor(Vertex);
                Colors.Add(MakeShared<FJsonValueArray>(Numbers({Color.R, Color.G, Color.B, Color.A})));
            }
            Row->SetArrayField(TEXT("preparedTriangleColors"), Colors);
        }
        break;
    }
    return Row;
}

bool WmoView(const APlayerController& Controller, FSceneViewProjectionData& Projection)
{
    const auto* Player = Controller.GetLocalPlayer();
    return Player && Player->ViewportClient && Player->ViewportClient->Viewport &&
        Player->GetProjectionData(Player->ViewportClient->Viewport, Projection);
}

TMap<uint32, const UWowWmoAreaComponent*> FindNearestAreas(UWorld* World, const FVector& Eye,
    const TArray<TSharedPtr<FJsonValue>>& WantedRoots)
{
    TMap<uint32, const UWowWmoAreaComponent*> Nearest;
    for (const auto& RootId : WantedRoots) Nearest.Add(uint32(RootId->AsNumber()), nullptr);
    for (TActorIterator<AActor> It(World); It; ++It)
    {
        const auto* Meta = It->FindComponentByClass<UWowWmoAreaComponent>();
        if (!Meta || !Meta->Bounds.IsValid || It->IsActorBeingDestroyed() || It->IsHidden()) continue;
        auto* Existing = Nearest.Find(Meta->RootId);
        if (!Existing) continue;
        if (!*Existing || Meta->Bounds.ComputeSquaredDistanceToPoint(Meta->ToLocal(Eye)) <
            (*Existing)->Bounds.ComputeSquaredDistanceToPoint((*Existing)->ToLocal(Eye)))
            *Existing = Meta;
    }
    return Nearest;
}
}

TSharedPtr<FJsonObject> WowWmoPortalSnapshot(APlayerController& Controller, uint32 MapId, const FJsonObject& Step)
{
    UWorld* World = Controller.GetWorld();
    const APawn* Pawn = Controller.GetPawn();
    FSceneViewProjectionData Projection;
    if (!World || !Pawn || !WmoView(Controller, Projection)) return {};
    bool bAuditMask = false;
    Step.TryGetBoolField(TEXT("auditRenderMask"), bAuditMask);
    const AWowWorldManager* Manager = nullptr;
    for (TActorIterator<AWowWorldManager> It(World); It; ++It)
    {
        Manager = *It;
        break;
    }
    if (bAuditMask && (!Manager || !Manager->IsStreamingWorkIdle() || Manager->GetPendingWmoGroupCount() != 0)) return {};

    const FMatrix ViewProjection = Projection.ComputeViewProjectionMatrix();
    FConvexVolume Frustum;
    GetViewFrustumBounds(Frustum, ViewProjection, true);
    const auto CameraRoom = UWowWmoAreaComponent::LocateUnitFloor(World, Projection.ViewOrigin, MapId);
    const FVector PawnLocation = Pawn->GetActorLocation();
    const auto Floor = UWowWmoAreaComponent::LocateUnitFloor(World, PawnLocation, MapId);
    const auto* FloorMeta = Floor.Component.Get();
    const bool bExteriorDeck = FloorMeta && FloorMeta->Groups.IsValidIndex(Floor.Group) &&
        (FloorMeta->Groups[Floor.Group].Flags & 8) && FloorMeta->GetOwner()->ActorHasTag(UWowWmoAreaComponent::TransportGeometryTag);

    const auto& WantedRoots = Step.GetArrayField(TEXT("roots"));
    const auto Nearest = FindNearestAreas(World, Projection.ViewOrigin, WantedRoots);
    TArray<TSharedPtr<FJsonValue>> Roots;
    for (const auto& RootId : WantedRoots)
    {
        const auto* Area = Nearest.FindRef(uint32(RootId->AsNumber()));
        if (!Area) return {};
        Roots.Add(MakeShared<FJsonValueObject>(DescribeRoot(*Area, CameraRoom, Projection, Frustum, ViewProjection, bAuditMask)));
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
    if (Manager)
    {
        Result->SetBoolField(TEXT("streamingIdle"), Manager->IsStreamingWorkIdle());
        Result->SetNumberField(TEXT("pendingWmoGroups"), Manager->GetPendingWmoGroupCount());
    }
    Result->SetObjectField(TEXT("cameraRoom"), DescribeRoom(CameraRoom));
    Result->SetObjectField(TEXT("physicalFloor"), DescribeRoom(Floor));
    if (bExteriorDeck)
        Result->SetObjectField(TEXT("deckParentRoom"), DescribeRoom(UWowWmoAreaComponent::Locate(World, PawnLocation, MapId, FloorMeta->GetOwner())));
    Result->SetArrayField(TEXT("roots"), Roots);
    const FIntRect ViewRect = Projection.GetConstrainedViewRect();
    if (bAuditMask)
    {
        Result->SetArrayField(TEXT("viewRect"), Numbers({double(ViewRect.Min.X), double(ViewRect.Min.Y),
            double(ViewRect.Width()), double(ViewRect.Height())}));
        Result->SetArrayField(TEXT("projectionScale"), Numbers({Projection.ProjectionMatrix.M[0][0], Projection.ProjectionMatrix.M[1][1]}));
        for (TActorIterator<AWowSkyManager> It(World); It; ++It)
        {
            Result->SetNumberField(TEXT("timeOfDay"), It->GetTimeOfDay());
            break;
        }
    }
    TArray<TSharedPtr<FJsonValue>> Rays;
    for (const FVector2D Ratio : {FVector2D(.18, .42), FVector2D(.46, .60), FVector2D(.76, .42)})
        Rays.Add(MakeShared<FJsonValueObject>(CollisionRay(Controller,
            FVector2D(ViewRect.Min.X, ViewRect.Min.Y) + FVector2D(ViewRect.Width(), ViewRect.Height()) * Ratio)));
    Result->SetArrayField(TEXT("cameraCollisionRays"), Rays);
    return Result;
}

#if !UE_BUILD_SHIPPING
FWowWmoRenderMask::~FWowWmoRenderMask()
{
    Restore();
}

FString FWowWmoRenderMask::Apply(APlayerController& Controller, uint32 MapId, const FJsonObject& Step)
{
    Restore();
    const auto& Roots = Step.GetArrayField(TEXT("roots"));
    const auto& Groups = Step.GetArrayField(TEXT("groups"));
    if (Roots.Num() != 1 || !Roots[0] || Groups.IsEmpty() || Groups.Num() > 64 ||
        MapId != uint32(Step.GetIntegerField(TEXT("map"))))
        return TEXT("Expected one static WMO and a bounded room mask on the recorded map");

    UWorld* World = Controller.GetWorld();
    APawn* Pawn = Controller.GetPawn();
    FSceneViewProjectionData Projection;
    if (!World || !Pawn || !WmoView(Controller, Projection)) return TEXT("WMO render mask needs a live camera and pawn");
    const auto Camera = UWowWmoAreaComponent::Locate(World, Projection.ViewOrigin, MapId);
    const auto Floor = UWowWmoAreaComponent::Locate(World, Pawn->GetActorLocation(), MapId);
    const auto* Area = FindNearestAreas(World, Projection.ViewOrigin, Roots).FindRef(uint32(Roots[0]->AsNumber()));
    const auto* Root = Area ? Area->GetOwner()->GetRootComponent() : nullptr;
    if (!Area || Camera.Component.Get() != Area || Camera.Group < 0 ||
        Camera.Group != Step.GetIntegerField(TEXT("cameraGroup")) ||
        !Root || Root->Mobility != EComponentMobility::Static ||
        Area->GetOwner()->ActorHasTag(UWowWmoAreaComponent::TransportGeometryTag) ||
        (Floor.Component.IsValid() ? Floor.Component->RootId : 0) != uint32(Step.GetIntegerField(TEXT("floorRoot"))) ||
        Floor.Group != Step.GetIntegerField(TEXT("floorGroup")))
        return TEXT("WMO render mask requires the recorded camera and floor rooms on a static placement");

    TArray<FMeshState> ToSuppress;
    TSet<int32> Seen;
    for (const auto& Group : Groups)
    {
        double Value = 0;
        if (!Group || !Group->TryGetNumber(Value) || !(Value >= 0 && Value < Area->Groups.Num()) ||
            Value != FMath::FloorToDouble(Value))
            return TEXT("Invalid WMO render group");
        const int32 Index = int32(Value);
        if (Seen.Contains(Index) || Index == Camera.Group || (Floor.Component.Get() == Area && Index == Floor.Group) ||
            !Area->Groups[Index].Bounds.IsValid || (Area->Groups[Index].Flags & 0x10048))
            return TEXT("Mask selects a duplicate, protected or exterior WMO group");
        Seen.Add(Index);
        auto* Mesh = FindObjectFast<UStaticMeshComponent>(Area->GetOwner(), FName(*FString::Printf(TEXT("WmoGroup_%d"), Index)));
        if (!Mesh || !Mesh->IsRegistered() || !Mesh->GetStaticMesh() || !Mesh->IsVisible() ||
            Mesh->GetCollisionEnabled() != ECollisionEnabled::NoCollision || Mesh->bRenderCustomDepth)
            return TEXT("Mask selects an unavailable WMO mesh or a component with collision or custom depth");
        ToSuppress.Add({Mesh, bool(Mesh->bRenderInMainPass), bool(Mesh->bRenderInDepthPass)});
    }
    Saved = MoveTemp(ToSuppress);
    for (const FMeshState& State : Saved)
    {
        auto* Mesh = State.Mesh.Get();
        Mesh->SetRenderInMainPass(false);
        Mesh->SetRenderInDepthPass(false);
    }
    return {};
}

void FWowWmoRenderMask::Restore()
{
    for (const FMeshState& State : Saved)
    {
        if (auto* Mesh = State.Mesh.Get())
        {
            Mesh->SetRenderInMainPass(State.bMainPass);
            Mesh->SetRenderInDepthPass(State.bDepthPass);
        }
    }
    Saved.Reset();
}
#endif
