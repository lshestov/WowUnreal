#include "Misc/AutomationTest.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Engine/SkeletalMesh.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "Coord/WowCoordinate.h"
#include "Engine/Texture2D.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Materials/MaterialInterface.h"
#include "Misc/ScopeExit.h"
#include "Formats/Dbc/DbcStore.h"
#include "Formats/Dbc/CreatureDisplayInfoExtraDbc.h"
#include "Formats/M2Parser.h"
#include "Mpq/MpqManager.h"
#include "WowAssetCache.h"
#include "WowCharacterBuilder.h"
#include "WowAnimationController.h"
#include "WowM2AnimInstance.h"
#include "WowM2EmitterComponent.h"
#include "WowRuntimeMeshMaterials.h"
#include "WowPacketHandler.h"
#include "WowGameplayController.h"
#include "WowConnectionManager.h"
#include "Components/SceneComponent.h"
#include "GameFramework/Pawn.h"

#if WITH_DEV_AUTOMATION_TESTS
namespace
{
template<typename T> void Append(TArray<uint8>& Bytes, const T& Value) { Bytes.Append(reinterpret_cast<const uint8*>(&Value), sizeof(T)); }
void Point(TArray<uint8>& Bytes, float X, float Y, float Z) { Append(Bytes, X); Append(Bytes, Y); Append(Bytes, Z); }
TArray<uint8> MonsterHeader(uint8 Type)
{
    TArray<uint8> Bytes = {1, 1, 0}; // packed GUID 1, movement extension
    Point(Bytes, 100, 200, 10);
    Append(Bytes, uint32(7)); Append(Bytes, Type);
    return Bytes;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowNpcExtra, "WowUnreal.Npc.AppearanceRecords",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FIdleWowNpcExtra::RunTest(const FString& Parameters)
{
    TArray<uint8> Bytes;
    for (uint32 Header : {0x43424457u, 1u, 21u, 84u, 10u}) Append(Bytes, Header);
    for (uint32 Field = 0; Field < 21; ++Field) Append(Bytes, Field == 20 ? 1u : 100u + Field);
    const uint8 Strings[] = {0,'s','k','i','n','.','b','l','p',0};
    Bytes.Append(Strings, UE_ARRAY_COUNT(Strings));
    FDbcParser Parser;
    TestTrue(TEXT("Valid client DBC record"), Parser.Parse(Bytes));
    FCreatureDisplayInfoExtraDbc Table;
    TestTrue(TEXT("Extra display table loads"), Table.Load(Parser));
    const auto* Extra = Table.GetById(100);
    if (!TestNotNull(TEXT("Extra appearance lookup"), Extra)) return false;
    TestEqual(TEXT("Race column"), Extra->Race, 101u);
    TestEqual(TEXT("Gender column"), Extra->Gender, 102u);
    TestEqual(TEXT("Hair customization column"), Extra->HairColor, 106u);
    TestEqual(TEXT("Chest item display"), Extra->ItemDisplay[3], 111u);
    TestEqual(TEXT("Cape item display"), Extra->ItemDisplay[10], 118u);
    TestEqual(TEXT("Baked NPC skin"), Extra->BakedTexture, FString(TEXT("skin.blp")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowNpcRoutes, "WowUnreal.Npc.ServerMovement",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FIdleWowNpcRoutes::RunTest(const FString& Parameters)
{
    FWowPacketHandler Handler;
    auto& Entity = Handler.EntityManager.GetOrCreate(1);
    auto Packet = MonsterHeader(0);
    Append(Packet, uint32(0)); Append(Packet, uint32(2000)); Append(Packet, uint32(2));
    Point(Packet, 110, 220, 10);
    const uint32 Packed = (12u & 0x7FF) | ((uint32(-20) & 0x7FF) << 11);
    Append(Packet, Packed);
    Handler.HandlePacket(WowOpcode::SMSG_MONSTER_MOVE, Packet);
    TestEqual(TEXT("Both points decoded"), Entity.Movement.SplineWaypoints.Num(), 2);
    TestTrue(TEXT("Packed waypoint is midpoint minus signed offset"), Entity.Movement.SplineWaypoints[0].Position.Equals(FVector(102, 215, 10)));

    Packet = MonsterHeader(4); // final angle still carries a movement route
    Append(Packet, 1.25f); Append(Packet, uint32(0x00200800));
    Append(Packet, uint8(0)); Append(Packet, uint32(5)); // animation transition
    Append(Packet, uint32(1000)); Append(Packet, 2.0f); Append(Packet, uint32(10)); // parabolic payload
    Append(Packet, uint32(1)); Point(Packet, 105, 200, 10);
    Handler.HandlePacket(WowOpcode::SMSG_MONSTER_MOVE, Packet);
    TestTrue(TEXT("Facing angle does not discard the route"), Entity.Movement.bHasActiveSpline);
    Entity.Movement.AdvanceSpline(1.1f);
    TestTrue(TEXT("Final angle applied on arrival"), FMath::IsNearlyEqual(Entity.Movement.Orientation, 1.25f));

    Packet = MonsterHeader(3); Append(Packet, uint64(99)); // facing target, not angle
    Append(Packet, uint32(0x00040000)); Append(Packet, uint32(1000)); Append(Packet, uint32(2));
    Point(Packet, 101, 200, 10); Point(Packet, 110, 200, 10);
    Handler.HandlePacket(WowOpcode::SMSG_MONSTER_MOVE, Packet);
    TestEqual(TEXT("64-bit facing target"), Entity.Movement.SplineFacingTarget, uint64(99));
    TestTrue(TEXT("Full spline points are not interpreted as packed offsets"), Entity.Movement.SplineWaypoints[1].Position.Equals(FVector(110, 200, 10)));
    Entity.Movement.AdvanceSpline(0.5f);
    TestTrue(TEXT("Unequal segments advance by distance rather than equal time per point"), Entity.Movement.Position.Equals(FVector(105, 200, 10), 0.001));
    TestTrue(TEXT("Server route speed drives gait"), FMath::IsNearlyEqual(Entity.Movement.GetSplineSpeed(), 10.0f));
    const auto Before = Entity.Movement;
    Handler.HandlePacket(WowOpcode::SMSG_MONSTER_MOVE, MonsterHeader(0));
    TestEqual(TEXT("Truncated packet preserves the current route"), Entity.Movement.SplineElapsed, Before.SplineElapsed);
    auto FinalFacing = Before;
    const FVector FacingTarget(110, 210, 10);
    FinalFacing.AdvanceSpline(0.6f, &FacingTarget);
    TestTrue(TEXT("Final target facing uses the target position after arrival"), FMath::IsNearlyEqual(FinalFacing.Orientation, float(PI / 2), 0.001f));
    Handler.HandlePacket(WowOpcode::SMSG_MONSTER_MOVE, MonsterHeader(1));
    TestFalse(TEXT("Stop clears movement"), Entity.Movement.bHasActiveSpline);
    FWowMovementInfo Cycle;
    Cycle.bHasActiveSpline = true; Cycle.SplineDuration = 1000; Cycle.SplineFlags = 0x00080000;
    Cycle.SplineWaypoints = {FWowSplineWaypoint(FVector(10, 0, 0)), FWowSplineWaypoint(FVector::ZeroVector)};
    Cycle.AdvanceSpline(1.25f);
    TestTrue(TEXT("Cyclic route remains active and wraps by elapsed duration"), Cycle.bHasActiveSpline && Cycle.Position.Equals(FVector(5, 0, 0), 0.001));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowNpcFacingTest, "WowUnreal.Npc.StationaryTargetFacing",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FIdleWowNpcFacingTest::RunTest(const FString&)
{
    UWorld* World=UWorld::CreateWorld(EWorldType::Game,false);
    if(!TestNotNull(TEXT("Facing test world"),World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    auto* Controller=World->SpawnActor<AWowGameplayController>();
    Controller->ConnectionManager=NewObject<UWowConnectionManager>(Controller);
    auto& Handler=Controller->ConnectionManager->PacketHandler;
    auto& Entities=Handler.EntityManager;
    constexpr uint64 NpcGuid=1,PlayerGuid=0x100000099ULL;
    auto& Npc=Entities.PromoteToTyped(NpcGuid,WowTypeMask::OBJECT|WowTypeMask::UNIT);
    auto& Player=Entities.PromoteToTyped(PlayerGuid,WowTypeMask::OBJECT|WowTypeMask::UNIT|WowTypeMask::PLAYER);
    Entities.LocalPlayerGuid=PlayerGuid;
    Npc.SetField(UnitField::HEALTH,50);Npc.SetField(UnitField::MAXHEALTH,50);
    Npc.Movement.Position=FVector(100,200,10);Npc.Movement.Orientation=PI;
    auto* Model=World->SpawnActor<AActor>();
    auto* ModelRoot=NewObject<USceneComponent>(Model);Model->SetRootComponent(ModelRoot);ModelRoot->RegisterComponent();
    Model->SetActorLocation(FWowCoordinate::WowToUE(Npc.Movement.Position));
    Controller->SpawnedEntityActors.Add(NpcGuid,Model);
    auto* Pawn=World->SpawnActor<APawn>();
    auto* PawnRoot=NewObject<USceneComponent>(Pawn);Pawn->SetRootComponent(PawnRoot);PawnRoot->RegisterComponent();
    Controller->Possess(Pawn);
    Pawn->SetActorLocation(FWowCoordinate::WowToUE(FVector(100,210,10)));
    // Intentionally stale network position: local visual movement has not sent a heartbeat yet.
    Player.Movement.Position=FVector(90,200,10);
    Entities.OnEntityUpdated.AddUObject(Controller,&AWowGameplayController::OnEntityUpdated);
    const auto SetTargetPacket=[&](uint64 Target)
    {
        TArray<uint8> Packet;Append(Packet,uint32(1));Append(Packet,uint8(UpdateType::VALUES));
        Packet.Add(1);Packet.Add(1); // packed NPC GUID 1
        Append(Packet,uint8(1));Append(Packet,(1u<<UnitField::TARGET)|(1u<<(UnitField::TARGET+1)));
        Append(Packet,uint32(Target));Append(Packet,uint32(Target>>32));
        Handler.HandlePacket(WowOpcode::SMSG_UPDATE_OBJECT,Packet);
    };
    const auto FacesPawn=[&]()
    {
        const FVector Toward=(Pawn->GetActorLocation()-Model->GetActorLocation()).GetSafeNormal2D();
        return FVector::DotProduct(Model->GetActorForwardVector(),Toward)>.9999;
    };
    const auto HasRawFacing=[&]()
    {return FMath::Abs(FMath::FindDeltaAngleDegrees(Model->GetActorRotation().Yaw,-FMath::RadiansToDegrees(Npc.Movement.Orientation)))<.001f;};

    SetTargetPacket(PlayerGuid);
    TestEqual(TEXT("Facing uses all 64 bits of the server target field"),Npc.GetField64(UnitField::TARGET),PlayerGuid);
    TestTrue(TEXT("A stationary target update faces the actual local pawn"),FacesPawn());
    TestEqual(TEXT("Render facing does not overwrite the authoritative movement angle"),Npc.Movement.Orientation,float(PI));
    for(const FVector Offset:{FVector(10,0,0),FVector(0,10,0),FVector(-10,0,0),FVector(0,-10,0)})
    {
        Pawn->SetActorLocation(FWowCoordinate::WowToUE(Npc.Movement.Position+Offset));
        Controller->UpdateEntitySplineMovement(.016f);
        TestTrue(TEXT("Stationary NPC tracks the target across all WoW/UE quadrants without a movement packet"),FacesPawn());
        TestEqual(TEXT("Tracking leaves raw server facing intact"),Npc.Movement.Orientation,float(PI));
    }
    Model->SetActorRotation(FRotator(0,45,0));
    Controller->OnAttackerStateUpdate(NpcGuid,PlayerGuid,0,0);
    TestTrue(TEXT("The server hit callback corrects render facing before an attack can play"),FacesPawn());
    SetTargetPacket(0);
    TestTrue(TEXT("Clearing the authoritative target restores server facing"),HasRawFacing());
    SetTargetPacket(0x200000099ULL);
    TestTrue(TEXT("A missing target does not invent a facing direction"),HasRawFacing());
    SetTargetPacket(0);

    auto Packet=MonsterHeader(4);Append(Packet,1.25f);Append(Packet,uint32(0));
    Append(Packet,uint32(1));Append(Packet,uint32(1));Point(Packet,100,200,10);
    Npc.Movement.MoveFlags=0x08000001;
    Handler.HandlePacket(WowOpcode::SMSG_MONSTER_MOVE,Packet);
    Controller->UpdateEntitySplineMovement(.01f);
    TestEqual(TEXT("A stationary one-millisecond facing spline applies the server angle"),Npc.Movement.Orientation,1.25f);
    TestTrue(TEXT("Server angle uses the inverse WoW-to-UE yaw"),HasRawFacing());
    TestTrue(TEXT("Turning in place preserves position and clears completed movement flags"),
        Npc.Movement.Position.Equals(FVector(100,200,10)) && !(Npc.Movement.MoveFlags&0x0800000F));

    // Final target facing uses server positions and survives the same zero-distance route.
    Player.Movement.Position=FVector(100,210,10);
    Packet=MonsterHeader(3);Append(Packet,PlayerGuid);Append(Packet,uint32(0));
    Append(Packet,uint32(1));Append(Packet,uint32(1));Point(Packet,100,200,10);
    Handler.HandlePacket(WowOpcode::SMSG_MONSTER_MOVE,Packet);
    Controller->UpdateEntitySplineMovement(.01f);
    TestEqual(TEXT("A stationary target-facing packet resolves its 64-bit target"),Npc.Movement.Orientation,float(PI/2),1.e-6f);
    TestTrue(TEXT("Final target packet updates the actual actor"),HasRawFacing());

    Pawn->SetActorLocation(FWowCoordinate::WowToUE(FVector(110,210,10)));
    SetTargetPacket(PlayerGuid);
    Packet=MonsterHeader(0);Append(Packet,uint32(0));Append(Packet,uint32(1000));Append(Packet,uint32(1));Point(Packet,110,200,10);
    Npc.Movement.MoveFlags=0x08000001;
    Handler.HandlePacket(WowOpcode::SMSG_MONSTER_MOVE,Packet);
    Controller->UpdateEntitySplineMovement(.5f);
    TestTrue(TEXT("Active path direction takes priority over stationary target facing"),HasRawFacing() && !FacesPawn());
    Controller->UpdateEntitySplineMovement(.6f);
    TestTrue(TEXT("Finishing a chase follows the target without retaining stale forward flags"),FacesPawn() && !Npc.Movement.bHasActiveSpline && !(Npc.Movement.MoveFlags&0xF));

    struct FGuard {uint16 Field;uint32 Value;};
    for(const FGuard Guard: {FGuard{UnitField::FLAGS,0x00040000},FGuard{UnitField::FLAGS,0x01000000},
        FGuard{UnitField::FLAGS_2,0x8000},FGuard{UnitField::BYTES_1,1},FGuard{UnitField::NPC_EMOTESTATE,1},FGuard{UnitField::CHANNEL_SPELL,1}})
    {
        Npc.SetField(Guard.Field,Guard.Value);Controller->UpdateEntitySplineMovement(.016f);
        TestTrue(TEXT("Server turn restrictions and authored poses retain raw facing"),HasRawFacing());
        Npc.SetField(Guard.Field,0);
    }
    Npc.Movement.TransportGuid=88;Controller->UpdateEntitySplineMovement(.016f);
    TestTrue(TEXT("Unsupported transport-relative facing retains its authoritative angle"),HasRawFacing());
    Npc.Movement.TransportGuid=0;
    Npc.SetField(UnitField::HEALTH,0);Controller->UpdateEntitySplineMovement(.016f);
    TestTrue(TEXT("A dead NPC does not track a target"),HasRawFacing());
    Npc.SetField(UnitField::HEALTH,50);
    Npc.Movement.MoveFlags=0x08000001;Controller->UpdateEntitySplineMovement(.016f);
    TestTrue(TEXT("Non-spline movement flags also prevent stationary tracking"),HasRawFacing());
    Handler.HandlePacket(WowOpcode::SMSG_MONSTER_MOVE,MonsterHeader(1));
    TestTrue(TEXT("A server stop clears stale moving flags and restores stationary target facing"),FacesPawn() && !(Npc.Movement.MoveFlags&0x0800000F));

    Player.SetField(UnitField::TARGET,uint32(NpcGuid));Player.Movement.Orientation=.4f;
    Controller->UpdateEntityFacing(Player,Pawn);
    TestEqual(TEXT("Other players retain their authoritative facing even with a target"),Pawn->GetActorRotation().Yaw,double(-FMath::RadiansToDegrees(.4f)),.001);
    FWowGameObjectEntity Gate;
    Gate.Movement.Orientation = 3.80482f;
    const FQuat GateOrientation = FRotator(.45, -308, -.55).Quaternion();
    Model->SetActorRotation(GateOrientation);
    Controller->UpdateEntityFacing(Gate, Model);
    TestTrue(TEXT("Unit facing updates leave the rotated gate and its collision aligned"),
        Model->GetActorQuat().Equals(GateOrientation, .0001));
    Controller->Destroy();World->DestroyWorld(false);GEngine->DestroyWorldContext(World);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowCreatureDisplayOpacity, "WowUnreal.Npc.CreatureDisplayOpacity",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FIdleWowCreatureDisplayOpacity::RunTest(const FString&)
{
    FString DataPath;
    if (!FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath))
    {
        AddError(TEXT("Supply -wowdata=<existing client Data>"));
        return false;
    }
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Existing client MPQs open"), Mpq.Initialize(DataPath))) return false;
    auto& Dbc = FDbcStore::Get();
    Dbc.LoadAll(Mpq);
    Dbc.LoadDeferred(Mpq);
    FWowAssetCache Cache;
    UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);

    const FMaterialParameterInfo OpacityParameter(FWowRuntimeMeshMaterials::DisplayOpacityParameter);
    const FMaterialParameterInfo BaseTextureParameter(TEXT("BaseTexture"));
    TArray<UTexture*> OpaqueWolfTextures;
    struct FDisplay { uint32 Id; uint32 Opacity; };
    const FDisplay Displays[] = {{161, 255}, {25265, 130}, {1355, 255}, {14212, 0}, {26454, 255}, {26814, 85}};
    for (const FDisplay& Display : Displays)
    {
        AddInfo(FString::Printf(TEXT("Creature display %u with authored alpha %u"), Display.Id, Display.Opacity));
        const auto* Appearance = Dbc.CreatureDisplayInfo().GetById(Display.Id);
        if (!TestNotNull(TEXT("Original appearance record"), Appearance)) continue;
        TestEqual(TEXT("Original DBC alpha byte"), Appearance->Opacity, Display.Opacity);
        auto* Actor = FWowCharacterBuilder::SpawnCreatureByDisplayId(World, &Mpq, &Cache, Display.Id, FVector::ZeroVector);
        if (!TestNotNull(TEXT("The unit remains present for all alpha values"), Actor)) continue;
        TestEqual(TEXT("Only zero alpha hides all rendered parts"), Actor->IsHidden(), Display.Opacity == 0);
        TestNotNull(TEXT("Alpha retains the native animation controller"), FWowCharacterBuilder::GetAnimationController(Actor));
        auto* Mesh = Actor->FindComponentByClass<USkeletalMeshComponent>();
        if (!TestNotNull(TEXT("The display keeps the skeletal mesh and its bounds"), Mesh)) continue;
        TestTrue(TEXT("The display keeps non-empty bounds"), Mesh->Bounds.SphereRadius > 0.0);
        const bool bPartial = Display.Opacity > 0 && Display.Opacity < 255;
        for (int32 Slot = 0; Slot < Mesh->GetNumMaterials(); ++Slot)
        {
            const auto* Material = Mesh->GetMaterial(Slot);
            if (!TestNotNull(TEXT("Skeletal section has a material"), Material)) continue;
            if (bPartial)
            {
                float Opacity = 0.0f;
                TestTrue(TEXT("Every partial section receives the authored alpha"),
                    Material->GetScalarParameterValue(OpacityParameter, Opacity) && FMath::IsNearlyEqual(Opacity, Display.Opacity / 255.0f));
                TestTrue(TEXT("Partial sections use translucency or their authored effect blend"),
                    Material->GetBlendMode() == BLEND_Translucent || Material->GetBlendMode() == BLEND_Additive ||
                    Material->GetBlendMode() == BLEND_Modulate);
            }
            if (Display.Id == 161 || Display.Id == 25265)
            {
                UTexture* Texture = nullptr;
                TestTrue(TEXT("Wolf section retains its resolved texture"),
                    Material->GetTextureParameterValue(BaseTextureParameter, Texture) && Texture);
                if (Display.Id == 161)
                {
                    TestTrue(TEXT("Fully opaque wolf keeps its original masked parent"), Material->GetBlendMode() == BLEND_Masked);
                    OpaqueWolfTextures.Add(Texture);
                }
                else
                {
                    TestTrue(TEXT("The opacity-only wolf variant uses the same texture for this layer"),
                        OpaqueWolfTextures.IsValidIndex(Slot) && OpaqueWolfTextures[Slot] == Texture);
                }
            }
        }
        if (Display.Id == 26814)
        {
            TInlineComponentArray<UStaticMeshComponent*> Equipment(Actor);
            TestTrue(TEXT("The translucent dwarf retains its shoulder models"), !Equipment.IsEmpty());
            for (const auto* Item : Equipment)
            {
                float Opacity = 0.0f;
                const auto* Material = Item->GetMaterial(0);
                TestTrue(TEXT("The attached model inherits the display opacity"), Material && Material->GetBlendMode() == BLEND_Translucent &&
                    Material->GetScalarParameterValue(OpacityParameter, Opacity) && FMath::IsNearlyEqual(Opacity, 85.0f / 255.0f));
            }
        }
    }
    World->DestroyWorld(false);
    GEngine->DestroyWorldContext(World);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowInvisibleCreatureModelTest, "WowUnreal.Npc.InvisibleCreatureModel",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FIdleWowInvisibleCreatureModelTest::RunTest(const FString&)
{
    FString DataPath;
    if (!FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath))
    {
        AddError(TEXT("Supply -wowdata=<existing client Data>"));
        return false;
    }
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Existing client MPQs open"), Mpq.Initialize(DataPath))) return false;
    TArray<uint8> Model, Skin;
    if (!TestTrue(TEXT("The original trigger model and skin are present"),
        Mpq.ReadFile(TEXT("Creature\\InvisibleStalker\\InvisibleStalker.m2"), Model) &&
        Mpq.ReadFile(TEXT("Creature\\InvisibleStalker\\InvisibleStalker00.skin"), Skin) && !Skin.IsEmpty())) return false;
    const auto Parsed = FM2Parser::Parse(Model, Skin);
    TestTrue(TEXT("Original model declares a skin with no render geometry"),
        Parsed.bIsValid && Parsed.bHasAuthoredEmptySkin && Parsed.Vertices.IsEmpty() && Parsed.Indices.IsEmpty());
    TestFalse(TEXT("A missing skin is not an authored empty skin"), FM2Parser::Parse(Model, {}).bHasAuthoredEmptySkin);
    Skin[0] = 0;
    TestFalse(TEXT("A corrupt skin is not an authored empty skin"), FM2Parser::Parse(Model, Skin).bHasAuthoredEmptySkin);

    auto& Dbc = FDbcStore::Get();
    Dbc.LoadAll(Mpq);
    Dbc.LoadDeferred(Mpq);
    FWowAssetCache Cache;
    UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    ON_SCOPE_EXIT
    {
        World->DestroyWorld(false);
        GEngine->DestroyWorldContext(World);
    };
    auto* Controller = World->SpawnActor<AWowGameplayController>();
    Controller->Possess(World->SpawnActor<APawn>());
    Controller->ConnectionManager = NewObject<UWowConnectionManager>(Controller);
    Controller->CachedMpq = &Mpq;
    Controller->CachedAssetCache = &Cache;

    constexpr uint64 Guid = 17379391421131276267ull;
    constexpr uint32 VisibleDisplay = 31048;
    constexpr uint32 HiddenDisplay = 11686;
    auto& Entity = Controller->ConnectionManager->PacketHandler.EntityManager.PromoteToTyped(Guid, WowTypeMask::OBJECT | WowTypeMask::UNIT);
    Entity.Entry = 27365;
    Entity.SetField(UnitField::DISPLAYID, VisibleDisplay);
    Entity.Movement.Orientation = FMath::DegreesToRadians(-35.0f);
    Controller->OnEntityUpdated(Entity);
    auto* Visible = Controller->SpawnedEntityActors.FindRef(Guid).Get();
    if (!TestNotNull(TEXT("The ordinary visible display spawns"), Visible)) return false;
    const FVector Location(100, 200, 300);
    Visible->SetActorLocation(Location);

    Entity.SetField(UnitField::DISPLAYID, HiddenDisplay);
    Controller->OnEntityUpdated(Entity);
    auto* Hidden = Controller->SpawnedEntityActors.FindRef(Guid).Get();
    if (!TestNotNull(TEXT("The meshless display keeps a unit actor"), Hidden)) return false;
    TestTrue(TEXT("The previous rendered model is retired"), Hidden != Visible && Visible->IsActorBeingDestroyed());
    TestTrue(TEXT("The hidden root retains world position and facing"), Hidden->GetRootComponent() &&
        Hidden->GetActorLocation().Equals(Location, 0.01) && Hidden->GetActorRotation().Equals(FRotator(0, 35, 0), 0.01));
    TestTrue(TEXT("The placeholder is hidden and has no collision or body"), Hidden->IsHidden() &&
        !Hidden->GetActorEnableCollision() && !Hidden->FindComponentByClass<UMeshComponent>());
    TestEqual(TEXT("The normal update path records the hidden display"), Controller->RenderedCreatureDisplays.FindRef(Guid), HiddenDisplay);

    constexpr uint32 CrystalsongTreeBeam = 59044;
    Controller->OnSpellStart(Guid, CrystalsongTreeBeam, 0, 0);
    TestTrue(TEXT("The instant trigger spell has no precast lights"), Controller->ActiveCastEffects.IsEmpty());
    TestFalse(TEXT("The instant trigger spell holds no authored precast kit"), Controller->AuthoredCastEffects.Contains(Guid));

    Controller->OnEntityUpdated(Entity);
    TestTrue(TEXT("Repeated movement or values updates reuse the same hidden actor"), Controller->SpawnedEntityActors.FindRef(Guid).Get() == Hidden);

    constexpr uint32 CloudDisplay = 22460;
    Entity.SetField(UnitField::DISPLAYID, CloudDisplay);
    Controller->OnEntityUpdated(Entity);
    auto* Cloud = Controller->SpawnedEntityActors.FindRef(Guid).Get();
    if (!TestNotNull(TEXT("The Nagrand cloud spawns without triangles"), Cloud)) return false;
    auto* Effects = Cloud->FindComponentByClass<UWowM2EmitterComponent>();
    if (!TestNotNull(TEXT("The cloud uses its M2 emitters"), Effects)) return false;
    TestTrue(TEXT("The hidden trigger is replaced by a visible emitter-only unit"),
        Hidden->IsActorBeingDestroyed() && !Cloud->IsHidden() && !Cloud->GetActorEnableCollision() &&
        Effects->GetEmitterCount() == 4 && Effects->GetGeometryCount() == 0 && Effects->IsEmitting() &&
        Effects->GetRelativeScale3D().Equals(FVector(2.0)) && Effects->GetComponentLocation().Equals(Location, 0.01));
    Controller->OnEntityUpdated(Entity);
    TestTrue(TEXT("Value updates keep the running cloud instead of restarting it"),
        Controller->SpawnedEntityActors.FindRef(Guid).Get() == Cloud &&
        Cloud->FindComponentByClass<UWowM2EmitterComponent>() == Effects);

    Entity.SetField(UnitField::DISPLAYID, VisibleDisplay);
    Controller->OnEntityUpdated(Entity);
    auto* Restored = Controller->SpawnedEntityActors.FindRef(Guid).Get();
    if (!TestNotNull(TEXT("A later visible display restores the body"), Restored)) return false;
    TestTrue(TEXT("The restored unit renders at the same position"), Cloud->IsActorBeingDestroyed() && !Restored->IsHidden() &&
        Restored->GetActorLocation().Equals(Location, 0.01) && Restored->FindComponentByClass<USkeletalMeshComponent>());

    Controller->OnSpellStart(Guid, CrystalsongTreeBeam, 0, 0);
    TestTrue(TEXT("An instant start on a rigged caster does not create generic precast lights"),
        Controller->ActiveCastEffects.IsEmpty());

    constexpr uint32 Fireball = 3140;
    constexpr uint8 CastCounter = 7;
    auto& Casts = Controller->ConnectionManager->PacketHandler.Casts;
    const double Now = FPlatformTime::Seconds();
    Casts.Add(Guid, FWowPacketHandler::FCast{Fireball, CastCounter, Now, Now + 3.0, false});
    Controller->OnSpellStart(Guid, Fireball, 0, 3000);
    const auto* Authored = Controller->AuthoredCastEffects.Find(Guid);
    TestTrue(TEXT("A timed cast still starts the matching authored precast kit"),
        Authored && Authored->Spell == Fireball && Authored->Counter == CastCounter && !Authored->Components.IsEmpty());
    Casts.Remove(Guid);
    Controller->StopAuthoredCastEffects(Guid, Fireball, CastCounter);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowNpcModels, "WowUnreal.Npc.MpqModels",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FIdleWowNpcModels::RunTest(const FString& Parameters)
{
    FString DataPath;
    if (!FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath)) { AddError(TEXT("Supply -wowdata=<existing client Data> for this integration test")); return false; }
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Existing local MPQ data opens"), Mpq.Initialize(DataPath))) return false;
    auto& Dbc = FDbcStore::Get();
    Dbc.LoadAll(Mpq); Dbc.LoadDeferred(Mpq);
    TestEqual(TEXT("Bent Staff uses the original long two-handed swing"),int32(Dbc.ItemUi().MeleeSequences(35).Attack),19);
    TestEqual(TEXT("Battleworn Hammer uses the original two-handed swing"),int32(Dbc.ItemUi().MeleeSequences(2361).Attack),18);
    TestEqual(TEXT("Worn Shortsword uses the original one-handed swing"),int32(Dbc.ItemUi().MeleeSequences(25).Attack),17);
    FWowAssetCache Cache;
    UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    for (uint32 Display : {3275u, 3276u, 31048u, 31049u})
    {
        const FVector Location(12345, 23456, 789);
        AActor* Actor = FWowCharacterBuilder::SpawnCreatureByDisplayId(World, &Mpq, &Cache, Display, Location, FRotator(0, 35, 0));
        if (!TestNotNull(TEXT("Actual NPC display model spawns"), Actor)) continue;
        TestTrue(TEXT("Root preserves server position"), Actor->GetActorLocation().Equals(Location, 0.01));
        TestTrue(TEXT("Root preserves server facing"), Actor->GetActorRotation().Equals(FRotator(0, 35, 0), 0.01));
        const auto* Mesh = Actor->FindComponentByClass<USkeletalMeshComponent>();
        if (!TestNotNull(TEXT("Skeletal NPC mesh"), Mesh)) continue;
        TArray<USkeletalMeshComponent*> Parts;
        Actor->GetComponents(Parts);
        for (const auto* Part : Parts)
            if (Part->GetName() == TEXT("HairMesh"))
                TestTrue(TEXT("Hair shares the animated body's basis and position"), Part->GetComponentTransform().Equals(Mesh->GetComponentTransform(), 0.001));
        TestNotNull(TEXT("NPC model has real geometry"), Mesh->GetSkeletalMeshAsset()->GetResourceForRendering());
        UTexture* Texture = nullptr;
        TestTrue(TEXT("NPC section has a resolved skin texture"), Mesh->GetMaterial(0)->GetTextureParameterValue(FMaterialParameterInfo(TEXT("BaseTexture")), Texture) && Texture);
        if (Display == 31048)
        {
            TestTrue(TEXT("Northshire wolf uses the original small display on the full-sized Wolf M2"),
                FMath::IsNearlyEqual(double(Mesh->GetComponentScale().Z), .55, .001));
            const auto* Render = Mesh->GetSkeletalMeshAsset()->GetResourceForRendering();
            if (Render && !Render->LODRenderData.IsEmpty())
            {
                const auto& Positions = Render->LODRenderData[0].StaticVertexBuffers.PositionVertexBuffer;
                FBox Bounds(ForceInit);
                if (Positions.GetVertexData()) for (uint32 I = 0; I < Positions.GetNumVertices(); ++I) Bounds += FVector(Positions.VertexPosition(I));
                TestTrue(TEXT("Visible wolf stands about one yard tall in reference pose"), Bounds.IsValid &&
                    FMath::IsNearlyEqual(Bounds.GetSize().Z * Mesh->GetComponentScale().Z / FWowCoordinate::SCALE, 1.03, .03));
            }
            TestEqual(TEXT("Diseased wolf has separate fur and body layers"), Mesh->GetNumMaterials(), 2);
            const TCHAR* Expected[] = {TEXT("WolfSkinDiseasedAlpha.blp"), TEXT("WolfSkinDiseased.blp")};
            for (int32 Slot = 0; Slot < UE_ARRAY_COUNT(Expected); ++Slot)
            {
                UTexture* Bound = nullptr;
                const auto* Material = Mesh->GetMaterial(Slot);
                if (!TestTrue(FString::Printf(TEXT("M2 layer %d binds the CreatureDisplayInfo replacement %s"), Slot, Expected[Slot]), Material &&
                    Material->GetTextureParameterValue(FMaterialParameterInfo(TEXT("BaseTexture")), Bound) &&
                    Bound && Bound->GetFName().GetPlainNameString().EndsWith(Expected[Slot]))) continue;
                const auto* Skin = Cast<UTexture2D>(Bound);
                TestTrue(TEXT("Original wolf skin has all nine sampling levels"), Skin && Skin->GetNumMips() == 9 &&
                    Skin->Filter == TF_Trilinear);
            }
        }
        auto* Controller = FWowCharacterBuilder::GetAnimationController(Actor);
        if (!TestNotNull(TEXT("NPC native animation controller"), Controller)) continue;
        TestTrue(TEXT("The actor owns the controller across garbage collection"),Actor->GetInstanceComponents().Contains(Controller));
        TestTrue(TEXT("NPC has an available walking clip"), Controller->PlayAnimationById(EWowAnimId::Walk));
        if (Display==31048)
        {
            auto* Runtime=Controller->GetRuntimeInstance();
            FWowMovementInfo Stationary;
            Controller->UpdateAnimationState(Stationary,true);
            TestEqual(TEXT("Wolf without ReadyUnarmed uses the authored Stand in combat"),Runtime->GetM2AnimationId(),0);
            TestTrue(TEXT("Wolf can bite from the fallback stance"),Controller->PlayAttackAnimation());
            TestEqual(TEXT("Bite uses the creature's unarmed clip"),Runtime->GetM2AnimationId(),16);
            Runtime->NativeUpdateAnimation(Runtime->GetM2Duration());
            Controller->UpdateAnimationState(Stationary,true);
            TestEqual(TEXT("Wolf resumes Stand when the bite ends, while combat is still active"),Runtime->GetM2AnimationId(),0);
            Controller->PlayAnimationById(EWowAnimId::Walk);
            TArray<FTransform> Walking,Corpse;
            Runtime->SampleLocalPose(Walking);
            Controller->UpdateDeathPose();
            Runtime->NativeUpdateAnimation(Runtime->GetM2Duration()+1.f);
            Controller->UpdateDeathPose();
            Runtime->SampleLocalPose(Corpse);
            TestEqual(TEXT("Wolf holds its authored Death clip"), Runtime->GetM2AnimationId(),1);
            TestEqual(TEXT("Wolf corpse stays on the final sample"), Runtime->GetM2Time(),Runtime->GetM2Duration());
            int32 Changed=0;
            for (int32 I=0;I<FMath::Min(Walking.Num(),Corpse.Num());++I)
                if (!Walking[I].Equals(Corpse[I],.01)) ++Changed;
            TestTrue(TEXT("Death changes the actual wolf skeleton"),Changed>2);
        }
        if (const auto* Info = Dbc.CreatureDisplayInfo().GetById(Display))
        {
            if (Info->ExtendedDisplayInfoID)
            {
                const auto* Extra = Dbc.CreatureDisplayInfoExtra().GetById(Info->ExtendedDisplayInfoID);
                TestNotNull(TEXT("Humanoid NPC customization resolved"), Extra);
                if (Extra) TestTrue(TEXT("Baked NPC outfit exists in local MPQs"), Mpq.FileExists(TEXT("Textures\\BakedNpcTextures\\") + Extra->BakedTexture));
            }
        }
    }
    World->DestroyWorld(false); GEngine->DestroyWorldContext(World);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIdleWowNpcSwimAnimationFallback, "WowUnreal.Npc.SwimAnimationFallback",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FIdleWowNpcSwimAnimationFallback::RunTest(const FString&)
{
    FString DataPath;
    if (!FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath))
    {
        AddError(TEXT("Supply -wowdata=<existing client Data> for original animation data"));
        return false;
    }
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open original MPQ"), Mpq.Initialize(DataPath))) return false;
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);
    if (!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);

    using namespace WowMovementFlags;
    struct FSwimTestCase
    {
        const TCHAR* Label;
        uint32 Direction;
        int32 RatAnimation;
        int32 HumanAnimation;
    };
    constexpr FSwimTestCase Cases[] = {
        {TEXT("forward"), FORWARD, 4, 42},
        {TEXT("backward"), BACKWARD, 4, 45},
        {TEXT("left"), STRAFE_LEFT, 0, 43},
        {TEXT("right"), STRAFE_RIGHT, 0, 44},
        {TEXT("idle"), 0, 0, 41}
    };
    FWowAssetCache Cache;
    UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    for (uint32 Display : {1141u, 49u})
    {
        const bool bRat = Display == 1141;
        auto* Actor = FWowCharacterBuilder::SpawnCreatureByDisplayId(
            World, &Mpq, &Cache, Display, FVector::ZeroVector, FRotator::ZeroRotator);
        auto* Controller = FWowCharacterBuilder::GetAnimationController(Actor);
        if (!TestNotNull(TEXT("Original display creates an animation controller"), Controller)) continue;
        auto* Runtime = Controller->GetRuntimeInstance();
        if (!TestNotNull(TEXT("Original M2 supports native animation"), Runtime)) continue;

        FWowMovementInfo Movement;
        Movement.SplineDuration = 1000;
        Movement.SplineWaypoints = {FWowSplineWaypoint(FVector(5, 0, 0))};
        for (const auto& Case : Cases)
        {
            Movement.MoveFlags = SWIMMING | Case.Direction;
            Movement.bHasActiveSpline = Case.Direction != 0;
            Controller->UpdateAnimationState(Movement);
            TestEqual(FString::Printf(TEXT("Display %u uses the original %s swim selection"), Display, Case.Label),
                Runtime->GetM2AnimationId(), bRat ? Case.RatAnimation : Case.HumanAnimation);
            if (bRat && Case.Direction == FORWARD)
            {
                Runtime->NativeUpdateAnimation(0.1f);
                TestTrue(TEXT("Walk fallback follows the 5 yd/s NPC spline at twice the authored speed"),
                    FMath::IsNearlyEqual(Runtime->GetM2Time(), 0.2f, 0.001f));
            }
        }
        Movement.MoveFlags = FORWARD;
        Movement.bHasActiveSpline = true;
        Controller->UpdateAnimationState(Movement);
        TestEqual(TEXT("Leaving the water restores the model's Run clip"), Runtime->GetM2AnimationId(), 5);
    }
    World->DestroyWorld(false);
    GEngine->DestroyWorldContext(World);
    return true;
}
#endif
