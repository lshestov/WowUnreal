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

    const auto TerrainPixel=[&]() -> TOptional<FColor>
    {
        if(!Renderer.MiniTarget.IsValid()) return {};
        TArray<FColor> Pixels;
        auto* Resource=Renderer.MiniTarget->GameThread_GetRenderTargetResource();
        if(!Resource || !Resource->ReadPixels(Pixels,FReadSurfaceDataFlags(),FIntRect(170,128,171,129)) || Pixels.Num()!=1) return {};
        return Pixels[0];
    };
    const auto HasTerrain=[&]()
    {
        const auto Color=TerrainPixel();
        return Color.IsSet() && FMath::Max3(Color->R,Color->G,Color->B)>10;
    };
    const auto Loaded=[&](const TCHAR* Name)
    {
        const auto* Tile=Renderer.Tiles.Find(FString(TEXT("Textures\\Minimap\\"))+Name);
        return Tile && Tile->IsValid();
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
    const auto AfterLogout=TerrainPixel();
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

    Pawn->SetActorEnableCollision(true);
    TestTrue(TEXT("A hidden vehicle rider still uses the live actor coordinates"),
        FVector::DistSquared2D(WowMinimapUi::Position(&Context,PlayerGuid),LoginPosition)<.01);
    return true;
}
#endif
