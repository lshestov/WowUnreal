#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "../LuaApi/LuaApiRegistry.h"
#include "../WowMinimapUi.h"
#include "../WowUiMapRenderer.h"
#include "Components/CanvasPanel.h"
#include "Coord/WowCoordinate.h"
#include "Engine/Texture2D.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "Formats/Dbc/DbcStore.h"
#include "Formats/WmoParser.h"
#include "GameFramework/Character.h"
#include "Misc/ScopeExit.h"
#include "Mpq/MpqManager.h"
#include "TextureResource.h"
#include "WowAssetCache.h"
#include "WowConnectionManager.h"
#include "WowFrameManager.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHudMinimapWorldEntry, "WowUnreal.Hud.MinimapWorldEntry",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter | EAutomationTestFlags::NonNullRHI)

bool FHudMinimapWorldEntry::RunTest(const FString&)
{
    FString Path;
    FMpqManager Mpq;
    if(!TestTrue(TEXT("Open the original client data"), FParse::Value(FCommandLine::Get(),TEXT("wowdata="),Path) && Mpq.Initialize(Path)))
        return false;
    auto& Dbc=FDbcStore::Get();
    if(!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);

    TStrongObjectPtr<UCanvasPanel> Root(NewObject<UCanvasPanel>());
    FWowAssetCache Cache;
    FWowFrameManager Frames;
    Frames.Initialize(Root.Get());
    Frames.SetMpqManager(&Mpq);
    Frames.SetAssetCache(&Cache);
    FWowFrameDef Minimap;
    Minimap.Name=TEXT("Minimap");
    Minimap.Parent=TEXT("UIParent");
    Minimap.Width=Minimap.Height=160;
    Minimap.Anchors.Add({EWowAnchorPoint::TOPRIGHT,TEXT("UIParent"),EWowAnchorPoint::TOPRIGHT,0,0});
    const auto Handle=Frames.CreateFrame(Minimap);
    Frames.RefreshLayout();
    if(!TestTrue(TEXT("Create the minimap frame"),Frames.IsFrameDrawn(Handle))) return false;

    auto* World=UWorld::CreateWorld(EWorldType::Game,false);
    ON_SCOPE_EXIT { World->DestroyWorld(false); };
    auto* Pawn=World->SpawnActor<ACharacter>();
    if(!TestNotNull(TEXT("Create the pawn deferred by world entry"), Pawn)) return false;
    Pawn->SetActorHiddenInGame(true);
    Pawn->SetActorEnableCollision(false);

    TStrongObjectPtr<UWowConnectionManager> Connection(NewObject<UWowConnectionManager>());
    auto& Packets=Connection->PacketHandler;
    auto& Entities=Packets.EntityManager;
    constexpr uint64 PlayerGuid=1;
    Entities.LocalPlayerGuid=PlayerGuid;
    auto& Player=Entities.PromoteToTyped(PlayerGuid,WowTypeMask::PLAYER);
    FWowLuaContext Context;
    Context.FrameManager=&Frames;
    Context.EntityManager=&Entities;
    Context.ConnectionManager=Connection.Get();
    Context.ResolveActor=[Pawn](uint64 Guid) -> AActor* { return Guid==PlayerGuid ? Pawn : nullptr; };
    FWowUiMapRenderer Renderer(Frames,Context);

    const auto MapPixel=[&](int32 X,int32 Y) -> TOptional<FColor>
    {
        if(!Renderer.MiniTarget.IsValid()) return {};
        TArray<FColor> Pixels;
        auto* Resource=Renderer.MiniTarget->GameThread_GetRenderTargetResource();
        if(!Resource || !Resource->ReadPixels(Pixels,FReadSurfaceDataFlags(),FIntRect(X,Y,X+1,Y+1)) || Pixels.Num()!=1) return {};
        return Pixels[0];
    };
    const auto HasMapArt=[&](int32 X,int32 Y)
    {
        const auto Color=MapPixel(X,Y);
        return Color.IsSet() && FMath::Max3(Color->R,Color->G,Color->B)>10;
    };
    const auto HasTerrain=[&]() { return HasMapArt(170,128); };
    const auto Loaded=[&](const TCHAR* Name)
    {
        const auto* Tile=Renderer.Tiles.Find(FString(TEXT("Textures\\Minimap\\"))+Name);
        return Tile && Tile->Art.IsValid();
    };

    // The positions and art for Northshire and Orgrimmar come from build 12340.
    // These are the Azeroth map32_48, Kalimdor map40_28 and Kalimdor map32_48
    // entries of the installed archive's md5translate.trs.
    constexpr const TCHAR* Northshire=TEXT("b53fb722839e0c7a81bae678ea694f5c.blp");
    constexpr const TCHAR* Orgrimmar=TEXT("cc707cef4cd6e9d8ada1e7a40e63f72f.blp");
    constexpr const TCHAR* PreviousCellOnKalimdor=TEXT("507d416760f6d168b898e8ec9635882b.blp");
    const FVector LoginPosition(-8939.6,-132.3,83.7);
    Player.Movement.Position=LoginPosition;
    Renderer.Tick(World);
    TestTrue(TEXT("The first tick preloads and draws the genuine tile under the server spawn"),
        Loaded(Northshire) && Renderer.Tiles.Num()==1 && HasTerrain());

    Entities.LocalPlayerGuid=0;
    Renderer.Tick(World);
    const auto AfterLogout=MapPixel(170,128);
    TestTrue(TEXT("Logging out clears the previous character's rendered terrain"),
        AfterLogout.IsSet() && AfterLogout->R==0 && AfterLogout->G==0 && AfterLogout->B==0);

    Entities.LocalPlayerGuid=PlayerGuid;
    Renderer.Tick(World);
    TestTrue(TEXT("Re-entry draws the cached art immediately while the pawn is still suspended"), HasTerrain());

    Pawn->SetActorLocation(FWowCoordinate::WowToUE(LoginPosition));
    auto& View=WowMinimapUi::View(&Context);
    View.LocationMap=0;
    View.Location.Minimap=true;
    View.Location.Component=NewObject<UWowWmoAreaComponent>(Pawn);
    View.WmoHash=1;
    Packets.CurrentMapId=1;
    Player.Movement.Position=FVector(1676,-4315,24);
    Renderer.Tick(World);
    TestTrue(TEXT("A map transfer draws the destination terrain on the first tick"),
        Loaded(Orgrimmar) && HasTerrain());
    TestTrue(TEXT("The transfer rejects the previous room and the previous pawn cell"),
        Renderer.DrawnIndoorRoom==0 && !Loaded(PreviousCellOnKalimdor));

    // At this spawn the minimap straddles the western and southern edges of
    // Kalimdor map40_28. Both neighboring tiles have art in the 12340 index.
    constexpr const TCHAR* WestOfOrgrimmar=TEXT("6ef3b0bb9a5b9b8d5ad8d09d21388116.blp");
    constexpr const TCHAR* SouthOfOrgrimmar=TEXT("97d3bbc464589877d93aaf159234ba6a.blp");
    const FString WestPath=FString(TEXT("Textures\\Minimap\\"))+WestOfOrgrimmar;
    const FString SouthPath=FString(TEXT("Textures\\Minimap\\"))+SouthOfOrgrimmar;
    // Simulate the cache reaching its limit with old entries from earlier views.
    // The usual draw has already queued the two real neighbors at this position.
    while(Renderer.Tiles.Num()<Renderer.TileCapacity)
    {
        const FString OldPath=FString::Printf(TEXT("Old tile %d"),Renderer.Tiles.Num());
        Renderer.Tiles.Add(OldPath, FWowUiMapRenderer::FTile{});
    }
    if(!TestTrue(TEXT("Both neighboring tiles are waiting for upload"),
        Renderer.Pending.Num() && Renderer.Pending[0]==WestPath && Renderer.Pending.Contains(SouthPath))) return false;
    const int32 ReadyBefore=Renderer.Tiles.Num();
    Renderer.Tick(World);
    TestTrue(TEXT("Uploading a neighbor at capacity keeps the center tile on screen"),
        Loaded(WestOfOrgrimmar) && Loaded(Orgrimmar) && HasTerrain());
    TestTrue(TEXT("One eviction keeps the cache bounded and the second neighbor pending"),
        Renderer.Tiles.Num()==ReadyBefore && Renderer.Pending.Contains(SouthPath) && !Loaded(SouthOfOrgrimmar));

    Pawn->SetActorEnableCollision(true);
    TestTrue(TEXT("A hidden vehicle rider still uses the live actor coordinates"),
        FVector::DistSquared2D(WowMinimapUi::Position(&Context,PlayerGuid),LoginPosition)<.01);

    // HyjalPast_39_24.adt places root 4632 at this origin with a 56-degree MODF yaw.
    // The entrance stands in group 000 and shares its atlas footprint with group 001.
    const FString HyjalPath=TEXT("World\\WMO\\Dungeon\\CavernsOfTime\\CavernsofTimeHyjal");
    TArray<uint8> Bytes;
    if(!TestTrue(TEXT("Read the original Hyjal entrance WMO"),Mpq.ReadFile(HyjalPath+TEXT(".wmo"),Bytes))) return false;
    const auto Wmo=FWmoParser::ParseRoot(Bytes);
    if(!TestTrue(TEXT("Load the entrance and its four connected groups"),Wmo.RootId==4632 && Wmo.NumGroups==5)) return false;
    auto* Area=NewObject<UWowWmoAreaComponent>(Pawn);
    Pawn->AddInstanceComponent(Area);
    Area->RegisterComponent();
    Area->Path=HyjalPath+TEXT(".wmo");
    Area->RootId=Wmo.RootId;
    Area->Bounds=Wmo.BoundingBox;
    Area->PortalVertices=Wmo.PortalVertices;
    Area->Portals=Wmo.Portals;
    Area->PortalRefs=Wmo.PortalRefs;
    Area->Groups.SetNum(Wmo.NumGroups);
    for(int32 I=0;I<Area->Groups.Num();++I)
    {
        if(!TestTrue(TEXT("Read the original Hyjal WMO group"),
            Mpq.ReadFile(FString::Printf(TEXT("%s_%03d.wmo"),*HyjalPath,I),Bytes))) return false;
        const auto Model=FWmoParser::ParseGroup(Bytes);
        auto& Group=Area->Groups[I];
        Group.Id=Model.GroupId;
        Group.Flags=Model.Flags;
        Group.Bounds=Model.BoundingBox;
        Group.PortalStart=Model.PortalStart;
        Group.PortalCount=Model.PortalCount;
    }

    Pawn->SetActorEnableCollision(false);
    Pawn->SetActorLocation(FWowCoordinate::WowToUE(4231.8376,-4167.933,880.0641));
    Pawn->SetActorRotation(FWowCoordinate::WmoRotationToUEQuat(FVector(0,56,0)));
    Packets.CurrentMapId=534;
    Player.Movement.Position=FVector(4259.61,-4233.77,868.199);
    View.LocationMap=534;
    View.Location=Area->Location(0,FWowCoordinate::WowToUE(Player.Movement.Position),534);
    View.WmoHash=2;
    Frames.MinimapZoom=3;
    Renderer.Tick(World);
    for(int32 I=0;I<12 && Renderer.Pending.Num();++I) Renderer.Tick(World);

    TestTrue(TEXT("The current and connected room both have their original BLPs"),
        Loaded(TEXT("30d6eedec817367759c525feab579903.blp")) &&
        Loaded(TEXT("7fead409bb7fc2201f1ace0b6207899b.blp")));
    // Projected 12340 BLP samples at the stock 60-yard radius. At (101,41),
    // group 001 is solid while group 000 drawn over it has a clear texel.
    TestTrue(TEXT("The current room's alpha cutout exposes the connected room"),HasMapArt(101,41));
    TestTrue(TEXT("Opaque art of the current room remains visible"),HasMapArt(142,76));
    const auto ClearOfRooms=MapPixel(199,122);
    TestTrue(TEXT("The unpainted area outside the room art stays black"),
        ClearOfRooms.IsSet() && ClearOfRooms->R==0 && ClearOfRooms->G==0 && ClearOfRooms->B==0);

    // At zoom 0 on map 530, the y=29 tile boundary is at render-target y=45.714.
    // The two near edges are black. Only the distant north edge of map27_28 has art.
    Packets.CurrentMapId = 530;
    Player.Movement.Position = FVector(1450, 2400, 300);
    Pawn->SetActorLocation(FWowCoordinate::WowToUE(Player.Movement.Position));
    Frames.MinimapZoom = 0;
    Renderer.Tick(World);
    for (int32 I = 0; I < 12 && Renderer.Pending.Num(); ++I) Renderer.Tick(World);

    TestTrue(TEXT("Outland loads the two original exterior BLPs around the void"),
        Loaded(TEXT("4cf0f173d7f35f6358de04186542cd84.blp")) &&
        Loaded(TEXT("6aa269d9f174f3a65f982669afa4d5c6.blp")));
    const auto OutlandSeam = MapPixel(128, 45);
    TestTrue(TEXT("Outdoor minimap tiles do not sample the opposite edge across the void"),
        OutlandSeam.IsSet() && OutlandSeam->R == 0 && OutlandSeam->G == 0 && OutlandSeam->B == 0);
    TestTrue(TEXT("The nearby Hellfire shore remains textured"), HasMapArt(128, 246));

    // The same point at the 12340 default is farther from the shore than the minimap radius.
    Renderer.NextDraw = FPlatformTime::Seconds() + 1.0;
    Frames.MinimapZoom = FWowFrameManager::DefaultMinimapZoom;
    Renderer.Tick(World);
    const auto DefaultZoomShore = MapPixel(128, 246);
    TestTrue(TEXT("The Hellfire shore is beyond the default outdoor radius"),
        DefaultZoomShore.IsSet() && DefaultZoomShore->R == 0 && DefaultZoomShore->G == 0 && DefaultZoomShore->B == 0);
    Renderer.NextDraw = FPlatformTime::Seconds() + 1.0;
    Frames.MinimapZoom = 0;
    Renderer.Tick(World);
    TestTrue(TEXT("Zooming back out immediately restores the shore before the next timed redraw"), HasMapArt(128, 246));

    const auto MoveMinimap = [&](uint32 MapId, const FVector& Position)
    {
        Packets.CurrentMapId = MapId;
        Player.Movement.Position = Position;
        Pawn->SetActorLocation(FWowCoordinate::WowToUE(Position));
        Renderer.Tick(World);
    };
    Frames.MinimapZoom = 5;
    MoveMinimap(530, FVector(12947.4, -6893.31, 5.68398));
    TestTrue(TEXT("Quel'Danas loads the original Expansion01 map44_07 on the first frame"),
        Loaded(TEXT("055ebca5e0041b8c4c42e0bd152ea062.blp")));
    TestTrue(TEXT("The island minimap draws the original terrain near the player"), HasMapArt(170, 128));

    // The positions lie on either side of the row 09/10 boundary, in column 45, at two ordinary creature spawns.
    MoveMinimap(530, FVector(11736.2, -7094.91, 25.1708));
    TestTrue(TEXT("The original Expansion01 map45_09 loads just before the boundary"),
        Loaded(TEXT("9aacbba2fb4caec93fc501993a87d3f6.blp")));
    MoveMinimap(530, FVector(11732.2, -7073.28, 25.2117));
    TestTrue(TEXT("The same lookup loads the ordinary two-digit Expansion01 map45_10 across the boundary"),
        Loaded(TEXT("d4dedc6b1b064a5dd3e4c9dcc435f672.blp")));

    // The original development directory has a padded X even with a two-digit Y.
    MoveMinimap(451, FVector(2933.33333, 12533.33333, 100));
    TestTrue(TEXT("The original development map08_26 loads with a leading zero in X"),
        Loaded(TEXT("8de3eb895be8ead1a997b4bd6cf7b877.blp")));
    return true;
}
#endif
