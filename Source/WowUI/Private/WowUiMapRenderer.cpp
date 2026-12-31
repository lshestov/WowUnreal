#include "WowUiMapRenderer.h"
#include "WowMapUi.h"
#include "WowMinimapUi.h"
#include "WowFrameManager.h"
#include "LuaApi/LuaApiRegistry.h"
#include "WowConnectionManager.h"
#include "WowEntityManager.h"
#include "Formats/Dbc/DbcStore.h"
#include "Coord/WowCoordinate.h"
#include "Mpq/MpqManager.h"
#include "CanvasItem.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/Image.h"
#include "Components/TextBlock.h"
#include "Engine/Canvas.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Kismet/KismetRenderingLibrary.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "TextureResource.h"

namespace
{
constexpr double TerrainTileWidth=1600./3;

UImage* ImageFor(FWowFrameManager& Frames,int64 Handle,int32 Layer)
{
    auto* Canvas=Cast<UCanvasPanel>(Frames.GetWidgetForHandle(Handle)); if(!Canvas) return nullptr;
    auto* Image=NewObject<UImage>(Canvas); Image->SetVisibility(ESlateVisibility::HitTestInvisible);
    if(auto* Slot=Canvas->AddChildToCanvas(Image)) { Slot->SetAnchors(FAnchors(0,0,1,1)); Slot->SetOffsets(FMargin(0)); Slot->SetZOrder(Layer); }
    return Image;
}
UTextureRenderTarget2D* Target(int32 Width,int32 Height)
{
    auto* Result=NewObject<UTextureRenderTarget2D>(); Result->RenderTargetFormat=RTF_RGBA8;
    Result->ClearColor=FLinearColor(.025f,.025f,.025f,1); Result->InitAutoFormat(Width,Height); Result->UpdateResourceImmediate(true); return Result;
}
void Arrow(UCanvas* Canvas,FVector2D Point,float Angle,float Size)
{
    const FVector2D Forward(FMath::Sin(Angle),-FMath::Cos(Angle)),Right(-Forward.Y,Forward.X);
    Canvas->K2_DrawLine(Point+Forward*Size,Point-Forward*Size*.7f+Right*Size*.6f,2,FLinearColor(1,.9f,.2f));
    Canvas->K2_DrawLine(Point+Forward*Size,Point-Forward*Size*.7f-Right*Size*.6f,2,FLinearColor(1,.9f,.2f));
    Canvas->K2_DrawLine(Point-Forward*Size*.7f+Right*Size*.6f,Point-Forward*Size*.7f-Right*Size*.6f,2,FLinearColor(1,.9f,.2f));
}
}
FWowUiMapRenderer::FWowUiMapRenderer(FWowFrameManager& InFrames,FWowLuaContext& InContext):Frames(InFrames),Context(InContext) {}

UTexture2D* FWowUiMapRenderer::Texture(const FString& Path)
{
    if(auto* Found=Tiles.Find(Path))
    {
        Found->LastUse=++TileUse;
        return Found->Art.Get();
    }
    Pending.AddUnique(Path); return nullptr;
}
UTexture2D* FWowUiMapRenderer::LoadTexture(const FString& Path)
{
    Pending.RemoveSingle(Path);
    if(Tiles.Num()>=TileCapacity)
    {
        FString OldestPath;
        uint64 OldestUse=MAX_uint64;
        for(const auto& Tile:Tiles)
        {
            if(Tile.Value.LastUse<OldestUse)
            {
                OldestPath=Tile.Key;
                OldestUse=Tile.Value.LastUse;
            }
        }
        Tiles.Remove(OldestPath);
    }
    auto* Result=Frames.LoadUITexture(Path);
    Tiles.Add(Path,FTile{TStrongObjectPtr<UTexture2D>(Result),++TileUse});
    NextDraw=0;
    return Result;
}
void FWowUiMapRenderer::Tick(UWorld* World)
{
    if(!World) return;
    const auto* Player=Context.EntityManager ? Context.EntityManager->GetLocalPlayer() : nullptr;
    if(!Context.ConnectionManager || !Player)
    {
        if(DrawnMap.IsSet())
        {
            if(MiniTarget.IsValid()) UKismetRenderingLibrary::ClearRenderTarget2D(World,MiniTarget.Get(),FLinearColor::Black);
            DrawnMap.Reset();
            Pending.Reset();
        }
        return;
    }
    if(auto* Mpq=Frames.GetMpqManager(); Mpq && !bLoadedIndex)
    {
        bLoadedIndex=true; TArray<uint8> Bytes;
        if(Mpq->ReadFile(TEXT("Textures\\Minimap\\md5translate.trs"),Bytes))
        {
            Bytes.Add(0); TArray<FString> Lines; FString(UTF8_TO_TCHAR(reinterpret_cast<const char*>(Bytes.GetData()))).ParseIntoArrayLines(Lines);
            for(const auto& Line:Lines) { FString Key,Value; if(Line.Split(TEXT("\t"),&Key,&Value)) TileNames.Add(Key.ToLower(),Value.TrimStartAndEnd()); }
        }
    }
    if(!MiniImage.IsValid()) if(const auto Handle=Frames.FindFrame(TEXT("Minimap")); Handle>=0)
    {
        MiniImage=ImageFor(Frames,Handle,-100); MiniTarget.Reset(Target(256,256));
        if(auto* Base=LoadObject<UMaterialInterface>(nullptr,TEXT("/Game/Materials/M_WowUiImage.M_WowUiImage")))
        {
            MiniMaterial.Reset(UMaterialInstanceDynamic::Create(Base,GetTransientPackage())); MiniMaterial->SetTextureParameterValue(TEXT("Image"),MiniTarget.Get()); MiniMaterial->SetScalarParameterValue(TEXT("Circle"),1);
            FSlateBrush Brush; Brush.DrawAs=ESlateBrushDrawType::Image; Brush.SetResourceObject(MiniMaterial.Get()); if(MiniImage.IsValid()) MiniImage->SetBrush(Brush);
        }
    }
    auto& Mini=WowMinimapUi::View(&Context);
    const auto Handle=Frames.FindFrame(TEXT("Minimap"));
    const bool bMinimapVisible=MiniImage.IsValid() && MiniTarget.IsValid() && Frames.IsFrameDrawn(Handle);
    const uint32 MapId=Context.ConnectionManager->PacketHandler.CurrentMapId;
    const auto* Map=FDbcStore::Get().Maps().GetById(MapId);
    const FVector Pos=WowMinimapUi::Position(&Context,Player->Guid);
    const FVector2D Center(32-Pos.Y/TerrainTileWidth,32-Pos.X/TerrainTileWidth);
    const bool bIndoor=Mini.LocationMap==MapId && Mini.Location.Minimap && Mini.Location.Component.IsValid();
    const uint32 IndoorRoom=bIndoor ? Mini.WmoHash : 0;
    TOptional<FIntPoint> OutdoorTile;
    if(!bIndoor && Map) OutdoorTile.Emplace(FMath::FloorToInt(Center.X),FMath::FloorToInt(Center.Y));
    const bool bWorldChanged=DrawnMap!=MapId || DrawnPlayer!=Player->Guid;
    if(!bMinimapVisible || !Map) bMinimapDrawn=false;
    const bool bPrimeCurrentView=bMinimapVisible && Map && (bWorldChanged || !bMinimapDrawn ||
        DrawnIndoorRoom!=IndoorRoom || DrawnOutdoorTile!=OutdoorTile || DrawnZoom!=Frames.MinimapZoom);
    if(bWorldChanged || bPrimeCurrentView)
    {
        Pending.Reset();
        NextDraw=0;
        if(bWorldChanged && MiniTarget.IsValid() && (!bMinimapVisible || !Map))
            UKismetRenderingLibrary::ClearRenderTarget2D(World,MiniTarget.Get(),FLinearColor::Black);
    }
    // Reserve this tick's upload for the view we are about to draw.
    if(Pending.Num() && !bPrimeCurrentView)
    {
        const FString Path=Pending[0];
        LoadTexture(Path);
    }
    const double Now=FPlatformTime::Seconds(); if(Now<NextDraw) return; NextDraw=Now+.1;
    DrawnMap=MapId;
    DrawnPlayer=Player->Guid;
    if(Mini.bSampleResources)
    {
        Mini.ResourceSampleMap.Reset();
        Mini.DrawnResources.Reset();
    }
    const float Facing=Player->Movement.Orientation;
    if(Mini.OwnsTooltip && !bMinimapVisible)
    {const int64 T=Frames.FindFrame(TEXT("GameTooltip")); const auto* S=Frames.GetTooltipState(T); if(S && S->OwnerHandle==Handle) Frames.SetFrameVisible(T,false); Mini.OwnsTooltip=false;}
    if(bMinimapVisible && Map)
    {
        UKismetRenderingLibrary::ClearRenderTarget2D(World,MiniTarget.Get(),FLinearColor::Black);
        UCanvas* Canvas=nullptr; FVector2D Size; FDrawToRenderTargetContext Draw;
        UKismetRenderingLibrary::BeginDrawCanvasToRenderTarget(World,MiniTarget.Get(),Canvas,Size,Draw);
        if(Canvas)
        {
            bMinimapDrawn=true;
            const float Radius=WowMinimapUi::Radius(&Context,bIndoor);
            const float Angle=Mini.Rotates?Facing:0;
            DrawnIndoorRoom=IndoorRoom;
            DrawnZoom=Frames.MinimapZoom;
            DrawnOutdoorTile=OutdoorTile;
            if(bIndoor) DrawIndoor(Canvas,Pos,Radius,Facing,bPrimeCurrentView);
            else DrawOutdoor(Canvas,Map->InternalName,Center,Radius,Angle,bPrimeCurrentView);
            const auto Rect=Frames.GetLayoutRect(Handle); const auto Blips=WowMinimapUi::Blips(&Context);
            const uint32 MarkerHash=HashCombineFast(Context.ConnectionManager->PacketHandler.QuestGiverStatusRevision,Mini.TrackingHash);
            if(MarkerHash!=Mini.MarkerLogHash)
            {
                Mini.MarkerLogHash=MarkerHash;
                UE_LOG(LogWowLuaFrame,Log,TEXT("Minimap: tracking=%s nearby=%d questgivers=%d radius=%.2f"),*Mini.CommonKey,Blips.Num(),Context.ConnectionManager->PacketHandler.QuestGiverStatuses.Num(),Radius);
            }
            const FString* Hover=nullptr; const FVector2D Pointer=Frames.GetPointerPosition()/FMath::Max(.001f,Frames.GetScreenScale());
            auto* Icons=Texture(Mini.BlipTexture);
            if(Mini.bSampleResources && Icons) Mini.ResourceSampleMap=MapId;
            if(Icons) for(const auto& B:Blips)
            {
                const auto P=WowMinimapUi::Offset(&Context,Pos,B.Position,Radius,Facing);
                // ObjectIcons uses the 8x2 object/class UV table; the separate
                // 8x4 table in build 12340 belongs to the vehicle atlas.
                Canvas->K2_DrawTexture(Icons,FVector2D(128)+P*256-FVector2D(8),FVector2D(16),FVector2D((B.Icon&7)/8.,(B.Icon>>3)/2.),FVector2D(1./8,1./2),FLinearColor::White);
                if(Mini.bSampleResources && B.Icon==8)
                    if(const auto* Entity=Context.EntityManager->Find(B.Guid); Entity && Entity->IsGameObject())
                        Mini.DrawnResources.Add({B.Guid,Entity->Entry,B.Position});
                const FVector2D Screen(Rect.X+Rect.Z*(.5+P.X),Rect.Y+Rect.W*(.5+P.Y));
                if(Frames.HitTestFrames(Pointer.X*Frames.GetScreenScale(),Pointer.Y*Frames.GetScreenScale())==Handle && FVector2D::DistSquared(Screen,Pointer)<=FMath::Square(Rect.Z/256*10)) Hover=&B.Name;
            }
            const int64 Tooltip=Frames.FindFrame(TEXT("GameTooltip"));
            if(Hover && Tooltip>=0) {Frames.TooltipSetOwner(Tooltip,Handle,TEXT("ANCHOR_CURSOR")); Frames.TooltipSetText(Tooltip,*Hover); Frames.SetFrameVisible(Tooltip,true); Mini.OwnsTooltip=true;}
            else if(Mini.OwnsTooltip) {const auto* State=Frames.GetTooltipState(Tooltip); if(State && State->OwnerHandle==Handle) Frames.SetFrameVisible(Tooltip,false); Mini.OwnsTooltip=false;}
            const auto ArrowSize=Mini.PlayerSize*256/FVector2D(FMath::Max(1.,Rect.Z),FMath::Max(1.,Rect.W))*Frames.GetEffectiveFrameScale(Handle);
            if(auto* Art=Texture(Mini.PlayerTexture)) Canvas->K2_DrawTexture(Art,FVector2D(128)-ArrowSize/2,ArrowSize,FVector2D::ZeroVector,FVector2D::UnitVector,FLinearColor::White,BLEND_Translucent,Mini.Rotates?0:-FMath::RadiansToDegrees(Facing),FVector2D(.5));
            else Arrow(Canvas,FVector2D(128),Mini.Rotates?0:-Facing,8);
            if(auto* Compass=Frames.GetNamedTexture(TEXT("MinimapCompassTexture"))) Compass->SetRenderTransformAngle(Mini.Rotates?FMath::RadiansToDegrees(Facing):0);
        }
        UKismetRenderingLibrary::EndDrawCanvasToRenderTarget(World,Draw);
    }
    DrawQuestBlobs(World);
}
void FWowUiMapRenderer::DrawOutdoor(UCanvas* Canvas,const FString& MapName,const FVector2D& Center,float Radius,float Angle,bool bPrimeCurrentTile)
{
    const double TileSize=256*TerrainTileWidth/(2*Radius);
    const double RadiusInTiles=Radius/TerrainTileWidth;
    const FIntPoint Middle(FMath::FloorToInt(Center.X),FMath::FloorToInt(Center.Y));
    const double Cos=FMath::Cos(Angle),Sin=FMath::Sin(Angle);
    const auto DrawTile=[&](const FIntPoint& Cell)
    {
        const FString Key=FString::Printf(TEXT("%s\\map%02d_%02d.blp"),*MapName,Cell.X,Cell.Y).ToLower();
        const auto* Hash=TileNames.Find(Key);
        if(!Hash) return;
        const FString Path=TEXT("Textures\\Minimap\\")+*Hash;
        UTexture2D* Art=nullptr;
        if(bPrimeCurrentTile && !Tiles.Contains(Path))
        {
            Art=LoadTexture(Path);
            bPrimeCurrentTile=false;
        }
        else Art=Texture(Path);
        if(!Art) return;
        const FVector2D P=(FVector2D(Cell.X,Cell.Y)-Center)*TileSize;
        const FVector2D TopLeft=FVector2D(128)+FVector2D(P.X*Cos-P.Y*Sin,P.X*Sin+P.Y*Cos);
        Canvas->K2_DrawTexture(Art,TopLeft,FVector2D(TileSize),FVector2D::ZeroVector,FVector2D::UnitVector,FLinearColor::White,BLEND_Opaque,FMath::RadiansToDegrees(Angle),FVector2D::ZeroVector);
    };
    DrawTile(Middle);
    for(int32 Y=Middle.Y-1;Y<=Middle.Y+1;++Y) for(int32 X=Middle.X-1;X<=Middle.X+1;++X)
    {
        if(X==Middle.X && Y==Middle.Y) continue;
        const FVector2D Nearest(FMath::Clamp(Center.X,double(X),X+1.),FMath::Clamp(Center.Y,double(Y),Y+1.));
        if(FVector2D::DistSquared(Center,Nearest)<=FMath::Square(RadiusInTiles)) DrawTile(FIntPoint(X,Y));
    }
}
void FWowUiMapRenderer::DrawIndoor(UCanvas* Canvas,const FVector& Pos,float Radius,float Facing,bool bPrimeCurrentRoom)
{
    auto& V=WowMinimapUi::View(&Context); const auto* Meta=V.Location.Component.Get(); if(!Meta) return;
    FString Base=Meta->Path.ToLower(); Base.ReplaceInline(TEXT("/"),TEXT("\\")); Base.RemoveFromStart(TEXT("world\\")); Base.RemoveFromEnd(TEXT(".wmo"));
    for(const auto& Q:Meta->MapQuads(V.Location,Radius,V.PortalDepth))
    {
        FVector2D Points[4]; const FVector P[]={FVector(Q.Bounds.Min.X,Q.Bounds.Max.Y,V.Location.LocalPosition.Z),FVector(Q.Bounds.Max.X,Q.Bounds.Max.Y,V.Location.LocalPosition.Z),FVector(Q.Bounds.Min.X,Q.Bounds.Min.Y,V.Location.LocalPosition.Z),FVector(Q.Bounds.Max.X,Q.Bounds.Min.Y,V.Location.LocalPosition.Z)};
        FVector2D Min(MAX_dbl),Max(-MAX_dbl);
        for(int32 I=0;I<4;++I) {Points[I]=FVector2D(128)+WowMinimapUi::Offset(&Context,Pos,FWowCoordinate::UEToWow(Meta->ToWorld(P[I])),Radius,Facing)*256; Min.X=FMath::Min(Min.X,Points[I].X); Min.Y=FMath::Min(Min.Y,Points[I].Y); Max.X=FMath::Max(Max.X,Points[I].X); Max.Y=FMath::Max(Max.Y,Points[I].Y);}
        if(Min.X>256 || Min.Y>256 || Max.X<0 || Max.Y<0) continue;
        const FString Key=FString::Printf(TEXT("%s_%03d_%02d_%02d.blp"),*Base,Q.Group,Q.X,Q.Y);
        const auto* Hash=TileNames.Find(Key); if(!Hash) continue;
        const FString Path=TEXT("Textures\\Minimap\\")+*Hash;
        UTexture2D* Art=nullptr;
        if(bPrimeCurrentRoom && (V.Location.WholeMap || Q.Group==V.Location.Group) && !Tiles.Contains(Path))
        {
            Art=LoadTexture(Path);
            bPrimeCurrentRoom=false;
        }
        else Art=Texture(Path);
        const auto* Resource=Art?Art->GetResource():nullptr;
        if(!Resource) continue;
        const FVector2D Half(.5/Art->GetSizeX(),.5/Art->GetSizeY()); const FVector2D UV[]={Half,FVector2D(1-Half.X,Half.Y),FVector2D(Half.X,1-Half.Y),FVector2D(1)-Half}; TArray<FCanvasUVTri> Triangles;
        for(const auto Indices:{FIntVector(0,1,2),FIntVector(2,1,3)}) {FCanvasUVTri T; T.V0_Pos=Points[Indices.X]; T.V1_Pos=Points[Indices.Y]; T.V2_Pos=Points[Indices.Z]; T.V0_UV=UV[Indices.X]; T.V1_UV=UV[Indices.Y]; T.V2_UV=UV[Indices.Z]; T.V0_Color=T.V1_Color=T.V2_Color=FLinearColor::White; Triangles.Add(T);}
        // Build 12340 alpha-tests room art so the current room's clear texels
        // leave connected rooms visible underneath.
        FCanvasTriangleItem Item(Triangles,Resource);
        Item.BlendMode=SE_BLEND_Masked;
        Canvas->DrawItem(Item);
    }
}
void FWowUiMapRenderer::DrawQuestBlobs(UWorld* World)
{
    if(!Context.Map) return;
    int32 Rendered=0;
    for(const auto& Pair:Context.Map->Blobs)
    {
        const int64 Handle=Pair.Key; if(!Frames.IsFrameDrawn(Handle) || ++Rendered>8) continue;
        auto& Image=BlobImages.FindOrAdd(Handle); auto& RenderTarget=BlobTargets.FindOrAdd(Handle);
        if(!Image.IsValid()) {Image=ImageFor(Frames,Handle,-10); if(!Image.IsValid()) continue;}
        if(!RenderTarget.IsValid()) {RenderTarget.Reset(Target(1024,768)); FSlateBrush B; B.DrawAs=ESlateBrushDrawType::Image; B.SetResourceObject(RenderTarget.Get()); B.SetUVRegion(FBox2D(FVector2D::ZeroVector,FVector2D(1002./1024,668./768))); Image->SetBrush(B);}
        const auto& Style=Pair.Value; const auto Shapes=WowMapUi::QuestShapes(&Context,Style);
        UKismetRenderingLibrary::ClearRenderTarget2D(World,RenderTarget.Get(),FLinearColor::Transparent);
        if(Shapes.IsEmpty()) continue;
        auto* Fill=Texture(Style.FillTexture); auto* Border=Texture(Style.BorderTexture);
        UCanvas* Canvas=nullptr; FVector2D Size; FDrawToRenderTargetContext Draw;
        UKismetRenderingLibrary::BeginDrawCanvasToRenderTarget(World,RenderTarget.Get(),Canvas,Size,Draw);
        if(Canvas) for(const auto& Shape:Shapes)
        {
            if(Shape.Points.Num()<3) continue; const auto Pixels=[](const FVector2D& P){return P*FVector2D(1002,668);};
            TArray<FCanvasUVTri> Triangles; const FLinearColor Color(1,1,1,Style.FillAlpha/255);
            for(int32 I=1;I<Shape.Points.Num()-1;++I)
            {
                FCanvasUVTri T; T.V0_Pos=Pixels(Shape.Points[0]); T.V1_Pos=Pixels(Shape.Points[I]); T.V2_Pos=Pixels(Shape.Points[I+1]);
                T.V0_UV=T.V0_Pos/64; T.V1_UV=T.V1_Pos/64; T.V2_UV=T.V2_Pos/64; T.V0_Color=T.V1_Color=T.V2_Color=Color; Triangles.Add(T);
            }
            if(Fill) Canvas->K2_DrawTriangle(Fill,Triangles);
            for(int32 I=0;I<Shape.Points.Num();++I)
            {
                const auto A=Pixels(Shape.Points[I]),B=Pixels(Shape.Points[(I+1)%Shape.Points.Num()]),D=B-A;
                if(Border) Canvas->K2_DrawTexture(Border,A,FVector2D(D.Length(),8*Style.BorderScale),FVector2D::ZeroVector,FVector2D::UnitVector,FLinearColor(1,1,1,Style.BorderAlpha/255),BLEND_Translucent,FMath::RadiansToDegrees(FMath::Atan2(D.Y,D.X)),FVector2D(0,.5));
            }
        }
        UKismetRenderingLibrary::EndDrawCanvasToRenderTarget(World,Draw);
    }
}
