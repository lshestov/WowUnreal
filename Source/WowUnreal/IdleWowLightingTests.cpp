#include "Misc/AutomationTest.h"
#include "WowSkyManager.h"
#include "WowRenderSettings.h"
#include "WowWorldManager.h"
#include "WowGameplayController.h"
#include "WowConnectionManager.h"
#include "Formats/Dbc/DbcStore.h"
#include "Engine/World.h"
#include "Engine/Engine.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Components/PostProcessComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SkyLightComponent.h"
#include "Engine/TextureCube.h"
#include "Engine/StaticMesh.h"
#include "GameFramework/Character.h"
#include "Kismet/GameplayStatics.h"
#include "Components/PointLightComponent.h"
#include "Components/SceneComponent.h"
#include "WowWmoRenderer.h"
#include "WowWmoLighting.h"
#include "WowAssetCache.h"
#include "Formats/AdtTypes.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Mpq/MpqManager.h"
#include "Formats/WmoParser.h"
#include "Formats/Dbc/LightDbc.h"
#include "Coord/WowCoordinate.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLightingRealmClock, "WowUnreal.Lighting.RealmClock", EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FLightingRealmClock::RunTest(const FString&)
{
    auto* World = UWorld::CreateWorld(EWorldType::Game, false);
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    auto* Sky = World->SpawnActor<AWowSkyManager>();
    auto* Controller = World->SpawnActor<AWowGameplayController>();
    Controller->ConnectionManager = NewObject<UWowConnectionManager>(Controller);
    auto& Handler = Controller->ConnectionManager->PacketHandler;
    // Packed date containing 23:59, two game minutes per second, realm TZ offset 3.
    TArray<uint8> Data = {0xfb, 0xc5, 0xe2, 0x18, 0, 0, 0, 0x40, 3, 0, 0, 0};
    Handler.HandlePacket(WowOpcode::SMSG_LOGIN_SETTIMESPEED, Data);
    if (TestTrue(TEXT("Wire time is cached before the UI binds"), Handler.RealmClock.IsSet()))
    {
        const auto Clock = Handler.RealmClock.GetValue();
        TestEqual(TEXT("Use realm-local hours and minutes"), Clock.MinuteOfDay, 1439);
        TestEqual(TEXT("Use server speed and wrap around midnight"), Clock.MinutesAt(Clock.ReceivedAt + 3.), 5.);
        TestEqual(TEXT("Invalid month does not supply a lunar epoch"),Clock.DayAt(Clock.ReceivedAt),0);
        auto Dated = Data;
        Dated[2] = 0xb2; // December 12, 2024, 23:59
        Handler.HandlePacket(WowOpcode::SMSG_LOGIN_SETTIMESPEED, Dated);
        const auto BeforeMidnight = Handler.RealmClock.GetValue();
        const auto Day = BeforeMidnight.DayAt(BeforeMidnight.ReceivedAt);
        TestTrue(TEXT("Packed civil date reaches the sky clock"),Day>20000);
        TestEqual(TEXT("Lunar clock advances on the same frame as the minutes wrap"),BeforeMidnight.DayAt(BeforeMidnight.ReceivedAt+.5),Day+1);
        Handler.HandlePacket(WowOpcode::SMSG_LOGIN_SETTIMESPEED, {0, 0, 0, 0});
        TestEqual(TEXT("A truncated update preserves the previous clock"), Handler.RealmClock->ReceivedAt, BeforeMidnight.ReceivedAt);
        const double BeforeBind = BeforeMidnight.MinutesAt(FPlatformTime::Seconds());
        Controller->BindEntityEvents();
        const double AfterBind = BeforeMidnight.MinutesAt(FPlatformTime::Seconds());
        const double ReplayOffset = FMath::Fmod(Sky->TimeOfDay - BeforeBind + 1440., 1440.);
        const double BindDuration = FMath::Fmod(AfterBind - BeforeBind + 1440., 1440.);
        TestTrue(TEXT("Late binding replays the cached time into the sky"),
            ReplayOffset <= BindDuration + .00001 && Sky->TimeSpeed == 2.f);
        Handler.ResetRealmClock();
        TestTrue(TEXT("Session reset clears cached time and restores the fallback"),
            !Handler.RealmClock.IsSet() && Sky->TimeOfDay == GetDefault<AWowSkyManager>()->TimeOfDay);
        Data[0] = 0x43; Data[1] = 2; // 09:03
        Handler.HandlePacket(WowOpcode::SMSG_LOGIN_SETTIMESPEED, Data);
        TestTrue(TEXT("A fresh clock reaches an already-bound sky"),
            Sky->TimeOfDay >= 543. && Sky->TimeOfDay <= Handler.RealmClock->MinutesAt(FPlatformTime::Seconds()));
        Sky->FreezeTime(630.);
        Handler.HandlePacket(WowOpcode::SMSG_LOGIN_SETTIMESPEED, Data);
        TestTrue(TEXT("Explicit capture time survives later packets"), Sky->TimeOfDay == 630. && Sky->TimeSpeed == 0.f);
    }
    World->DestroyWorld(false);
    GEngine->DestroyWorldContext(World);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLightingDataLifecycle,"WowUnreal.Lighting.LoginAndMapLighting",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FLightingDataLifecycle::RunTest(const FString&)
{
    FString Path;
    if(!FParse::Value(FCommandLine::Get(),TEXT("wowdata="),Path)) {AddError(TEXT("Supply existing -wowdata")); return false;}
    auto& Dbc=FDbcStore::Get();
    if(!Dbc.IsLoaded())
    {
        FMpqManager Mpq;
        if(!Mpq.Initialize(Path) || !Dbc.LoadAll(Mpq)) return false;
    }
    if(!TestTrue(TEXT("Original client lighting tables are present"),Dbc.Lights().Num()>0 && Dbc.LightIntParams().Num()>0 && Dbc.LightFloatParams().Num()>0)) return false;
    TestTrue(TEXT("Coldridge inherits Dun Morogh's character ambient"), FMath::IsNearlyEqual(Dbc.AreaTable().GetCharacterAmbientScale(132), 1.6f));
    TestEqual(TEXT("Elwynn uses base character ambient"), Dbc.AreaTable().GetCharacterAmbientScale(12), 1.f);
    TestEqual(TEXT("An unknown area uses base character ambient"), Dbc.AreaTable().GetCharacterAmbientScale(0), 1.f);
    // Reproduce the real login ordering: sky begins first, essential tables
    // become available afterwards. Preserve the shared DBC state for all tests.
    auto SavedLights=MoveTemp(Dbc.Lights()); Dbc.Lights()=FLightDbc();
    auto SavedInts=MoveTemp(Dbc.LightIntParams()); Dbc.LightIntParams()=FLightIntParamsDbc();
    auto SavedFloats=MoveTemp(Dbc.LightFloatParams()); Dbc.LightFloatParams()=FLightFloatParamsDbc();
    auto* World=UWorld::CreateWorld(EWorldType::Game,false);
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    auto* Sky=World->SpawnActor<AWowSkyManager>();
    Sky->TimeOfDay=630; Sky->TimeSpeed=0; Sky->DispatchBeginPlay();
    const auto& Post = Sky->WorldColor->Settings;
    FLinearColor Parameter;
    TestTrue(TEXT("Room haze uses a separate depth range and colour"), Sky->IndoorFog &&
        Sky->IndoorFog->GetVectorParameterValue(FMaterialParameterInfo(TEXT("FogRange")), Parameter) &&
        Sky->IndoorFog->GetVectorParameterValue(FMaterialParameterInfo(TEXT("FogRGB")), Parameter));
    const auto Cavern = AWowSkyManager::ResolveOutdoorFog(466.9753f, .10138889f, 450.f, true);
    TestTrue(TEXT("Hyjal 08:26 uses the clipped shader range and minimum exponent"),
        FMath::IsNearlyEqual(Cavern.Start, 45.625f, .001f) && Cavern.End == 450.f && Cavern.Rate == 1.5f);
    TestTrue(TEXT("World lighting preserves authored shadow and highlight contrast"),
        Post.bOverride_LocalExposureShadowContrastScale && Post.LocalExposureShadowContrastScale == 1.f &&
        Post.bOverride_LocalExposureHighlightContrastScale && Post.LocalExposureHighlightContrastScale == 1.f);
    TestFalse(TEXT("Early login starts with a fallback until tables exist"),Sky->bLightTablesReady || Sky->bHasDbcLights || Sky->bHasFloatParams);
    TestTrue(TEXT("Fallback sunlight is filtered by the sky atmosphere"), Sky->SunLight->IsUsedAsAtmosphereSunLight());
    Dbc.Lights()=MoveTemp(SavedLights); Dbc.LightIntParams()=MoveTemp(SavedInts); Dbc.LightFloatParams()=MoveTemp(SavedFloats);
    Sky->Tick(.1f);
    TestTrue(TEXT("Next sky update adopts the loaded colour and fog bands"),Sky->bLightTablesReady && Sky->bHasDbcLights && Sky->bHasFloatParams);
    TestFalse(TEXT("Atmosphere does not filter the authored ground light twice"), Sky->SunLight->IsUsedAsAtmosphereSunLight());
    TestEqual(TEXT("Late loading retains the Eastern Kingdoms bands"),Sky->MapLights.Num(),Dbc.Lights().GetByMap(0).Num());
    TestEqual(TEXT("Lighting refresh preserves the game clock"),Sky->TimeOfDay,630.);
    TestTrue(TEXT("Ambient uses a uniform source across both hemispheres"),
        Sky->SkyLight->SourceType == SLS_SpecifiedCubemap && Sky->SkyLight->Cubemap &&
        Sky->SkyLight->Cubemap->GetSizeX() == 1 && Sky->SkyLight->Cubemap->GetSizeY() == 1 &&
        !Sky->SkyLight->bRealTimeCapture && !Sky->SkyLight->bLowerHemisphereIsBlack);
    for (const double Minutes : {0., 360., 720., 1080., 1286.})
    {
        Sky->TimeOfDay = Minutes;
        Sky->Tick(.11f);
        const FLinearColor Ambient = Sky->BlendZoneColor(AWowSkyManager::LP_GlobalAmbient, FVector::ZeroVector);
        const FLinearColor Diffuse = Sky->BlendZoneColor(AWowSkyManager::LP_GlobalDiffuse, FVector::ZeroVector);
        const float Height = float(-Sky->SunLight->GetForwardVector().Z);
        const auto ExpectedGround = (Ambient + Diffuse * Height).ToFColor(false);
        const auto RenderedGround = Sky->SkyLight->GetLightColor() + Sky->SunLight->GetLightColor() * (Height * Sky->SunLight->Intensity / UE_PI);
        TestTrue(TEXT("Authored ambient reaches the light without a second time-of-day multiplier"),
            Sky->SkyLight->GetLightColor().ToFColorSRGB() == Ambient.ToFColor(false) && Sky->SkyLight->Intensity == 1.f);
        const FColor Ground = RenderedGround.ToFColorSRGB();
        TestTrue(TEXT("Day and night reproduce stock ground irradiance within component quantization"),
            Sky->SunLight->IsVisible() && !Sky->MoonLight->IsVisible() && FMath::Abs(int(Ground.R)-ExpectedGround.R)<=2 &&
            FMath::Abs(int(Ground.G)-ExpectedGround.G)<=2 && FMath::Abs(int(Ground.B)-ExpectedGround.B)<=2);
        const auto Aim = Sky->SunLight->GetComponentRotation();
        const float Opacity = Sky->BlendZoneColor(AWowSkyManager::LP_ShadowOpacity, FVector::ZeroVector).R;
        const auto StockShadow = (ExpectedGround.ReinterpretAsLinear() * FMath::Lerp(FLinearColor::White, Ambient / 3.f, Opacity)).ToFColor(false);
        const float ShadowLuma = FMath::Lerp(RenderedGround.GetLuminance(), Sky->SkyLight->GetLightColor().GetLuminance(), Sky->SunLight->ShadowAmount);
        TestTrue(TEXT("Cast shadow strength reproduces the stock attenuation above the ambient floor"),
            FMath::IsNearlyEqual(ShadowLuma, FMath::Max(FLinearColor::FromSRGBColor(StockShadow).GetLuminance(), Sky->SkyLight->GetLightColor().GetLuminance()), .015f));
        TestEqual(TEXT("Contact shadows use the same authored strength as the projected shadow"),
            Sky->SunLight->ContactShadowCastingIntensity, Sky->SunLight->ShadowAmount);
        TestTrue(TEXT("The world light stays low and uses a fixed azimuth"),
            Aim.Pitch >= -37.01 && Aim.Pitch <= -19.99 && FMath::IsNearlyEqual(Aim.Yaw, 135., .01));
    }
    Sky->LoadLightZones(571);
    Sky->TimeOfDay = 82.;
    const FVector Gate = FWowCoordinate::WowToUE(2131.54464, 5288.52463, 24.68148);
    const auto GateBand = Sky->BlendZoneColor(AWowSkyManager::LP_GlobalAmbient, Gate);
    TestTrue(TEXT("Valiance Keep uses the local glow strength from LightParams 616"),
        FMath::IsNearlyEqual(Sky->WorldGlowAt(Gate, 0, false), 25.f / 255.f));
    TestTrue(TEXT("Valiance Keep gets Light 914 at 01:22, not the continent ambient"),
        GateBand.Equals(FLinearColor(89/255.f, 98/255.f, 107/255.f), 2.f/255.f));
    TestTrue(TEXT("The zone also controls fog distance"),
        FMath::IsNearlyEqual(Sky->BlendZoneFloat(AWowSkyManager::FP_FogDistance, Gate),
                             Sky->InterpolateDbcFloat(616, AWowSkyManager::FP_FogDistance)));
    const auto CheckZone = [&](const TCHAR* Label, const FVector& Position, FColor Expected)
    {
        const auto Color = Sky->BlendZoneColor(AWowSkyManager::LP_GlobalAmbient, FWowCoordinate::WowToUE(Position));
        TestTrue(Label, Color.Equals(Expected.ReinterpretAsLinear(), 2.f/255.f));
    };
    CheckZone(TEXT("Dragonblight Light 825"), FVector(3545.,275.,342.), FColor(71,109,94));
    CheckZone(TEXT("Sholazar Light 1796"), FVector(4950.,5300.,70.), FColor(87,92,126));
    CheckZone(TEXT("The overlapping Tundra and Basin contours blend in table order"),
        FVector(4626.88709,5222.07839,70.), FColor(70,87,115));
    Sky->LoadLightZones(534);
    TestTrue(TEXT("Hyjal Summit has a map entry but zero light rows"),
        Dbc.Maps().GetById(534) && Dbc.Lights().GetByMap(534).IsEmpty());
    TestTrue(TEXT("Hyjal Summit inherits the default light after leaving Northrend"),
        Sky->bHasDbcLights && Sky->MapLights.Num() == 1 && Sky->MapLights[0]->ID == 1);
    TestTrue(TEXT("Hyjal quantizes LightParams 12 on land and switches to band 13 underwater"),
        FMath::IsNearlyEqual(Sky->WorldGlowAt(Gate, 0, false), 165.f / 255.f) &&
        Sky->WorldGlowAt(Gate, 0, true) == 1.f);
    TestTrue(TEXT("An explicit liquid light takes precedence over the map band"),
        FMath::IsNearlyEqual(Sky->WorldGlowAt(Gate, 616, true), 25.f / 255.f));
    if (TestEqual(TEXT("World glow loads all intermediate passes"), Sky->WorldGlowPasses.Num(), 4))
    {
        float Value = 0.f;
        TestTrue(TEXT("The final pass combines the original image with the blurred layer"),
            Sky->WorldGlowPasses.Last()->GetScalarParameterValue(FMaterialParameterInfo(TEXT("GlowStrength")), Value) &&
            Sky->WorldGlowPasses.Last()->GetScalarParameterValue(FMaterialParameterInfo(TEXT("BlurStrength")), Value) &&
            Sky->WorldGlowPasses.Last()->GetScalarParameterValue(FMaterialParameterInfo(TEXT("WaveStrength")), Value) &&
            Sky->WorldGlowPasses.Last()->GetScalarParameterValue(FMaterialParameterInfo(TEXT("WaveTimeSeconds")), Value));
    }
    FWowPlayerEntity Viewer;
    Viewer.SetField(PlayerField::BYTES_3, 0xFE001901u);
    TestEqual(TEXT("Only byte one carries the drink level"), int32(Viewer.GetInebriation()), 25);
    TestEqual(TEXT("Dry blur truncates after scaling to a byte"), int32(Sky->ScreenBlur(Viewer.GetInebriation(), false)), 63);
    TestEqual(TEXT("Immersion sets a minimum blur"), int32(Sky->ScreenBlur(Viewer.GetInebriation(), true)), 84);
    Viewer.SetField(PlayerField::FAKE_INEBRIATION, 80);
    TestEqual(TEXT("A stronger aura replaces the drink and immersion minimum"),
        int32(Sky->ScreenBlur(Viewer.GetInebriation(), true)), 204);
    Viewer.SetField(PlayerField::FAKE_INEBRIATION, 140);
    TestEqual(TEXT("Effects clamp to a full image"), int32(Viewer.GetInebriation()), 100);
    Viewer.SetField(PlayerField::FAKE_INEBRIATION, 0xffffffffu);
    TestEqual(TEXT("A negative aura does not override the player"), int32(Viewer.GetInebriation()), 25);
    Sky->TimeOfDay = 630.;
    auto* Manager=World->SpawnActor<AWowWorldManager>();
    TestTrue(TEXT("Selecting Kalimdor succeeds"),Manager->SelectMap(1));
    TestEqual(TEXT("Sky follows the selected terrain map"),Sky->CurrentMapId,1);
    TestEqual(TEXT("Kalimdor gets its own lighting table"),Sky->MapLights.Num(),Dbc.Lights().GetByMap(1).Num());
    for(const auto* Light:Sky->MapLights) if(Light->MapID!=1) {AddError(TEXT("Previous map lighting leaked through transfer")); break;}
    TestEqual(TEXT("Map transfer does not reset the game clock"),Sky->TimeOfDay,630.);
    // A same-map selection used to return before refreshing an early sky.
    Sky->LoadLightZones(999999);
    TestEqual(TEXT("A missing map uses the quantized DayNight fallback for glow"),
        Sky->WorldGlowAt(Gate, 0, false) * 255.f, 127.f, .0001f);
    TestFalse(TEXT("Unknown map has a fallback"),Sky->bHasDbcLights);
    TestTrue(TEXT("Reselecting the current map succeeds"),Manager->SelectMap(1));
    TestTrue(TEXT("Same-map login restores authored lighting"),Sky->bHasDbcLights && Sky->CurrentMapId==1);
    TestTrue(TEXT("Returning to Eastern Kingdoms succeeds"),Manager->SelectMap(0));
    TestEqual(TEXT("Return transfer restores the original map"),Sky->CurrentMapId,0);

    const auto* Azeroth = Dbc.Maps().GetById(0);
    const auto* Ulduar = Dbc.Maps().GetById(603);
    const auto* RingOfValor = Dbc.Maps().GetById(618);
    TestTrue(TEXT("Azeroth keeps the realm time"), Azeroth && Azeroth->TimeOfDayOverride == -1);
    TestTrue(TEXT("Ulduar fixes the sky to midnight"), Ulduar && Ulduar->TimeOfDayOverride == 0);
    TestTrue(TEXT("Ring of Valor fixes the sky to noon"), RingOfValor && RingOfValor->TimeOfDayOverride == 720);
    Sky->ApplyRealmTime(617., 0.f, 1);
    Sky->LoadLightZones(603);
    Sky->Tick(.11f);
    TestEqual(TEXT("Ulduar uses its authored midnight even at a different realm time"), Sky->GetTimeOfDay(), 0.);
    TestTrue(TEXT("Ulduar uses date zero for both moons"), Sky->MoonDiscMesh->IsVisible() && Sky->SecondMoonDiscMesh->IsVisible());
    Sky->ApplyRealmTime(642., 0.f, 1);
    TestEqual(TEXT("A clock packet inside the instance preserves the map lighting time"), Sky->GetTimeOfDay(), 0.);
    Sky->LoadLightZones(618);
    Sky->Tick(.11f);
    TestTrue(TEXT("Ring of Valor displays its fixed noon sun"), Sky->GetTimeOfDay() == 720. && Sky->SunDiscMesh->IsVisible());
    Sky->LoadLightZones(1);
    TestEqual(TEXT("Leaving the fixed-time maps resumes the latest realm time"), Sky->GetTimeOfDay(), 642.);

    const auto LegacyFog = AWowSkyManager::ResolveOutdoorFog(500.f, .25f, 350.f, false);
    TestEqual(TEXT("Legacy fog starts at a fraction of the clipped end"), LegacyFog.Start, 87.5f);
    TestEqual(TEXT("Legacy fog ends at the shorter of the authored distance and far clip"), LegacyFog.End, 350.f);
    const auto AuthoredLegacyFog = AWowSkyManager::ResolveOutdoorFog(200.f, -.25f, 350.f, false);
    TestEqual(TEXT("Legacy fog retains a negative authored start"), AuthoredLegacyFog.Start, -50.f);
    TestEqual(TEXT("Legacy fog can end before the far clip"), AuthoredLegacyFog.End, 200.f);
    const auto CloseFog = AWowSkyManager::ResolveOutdoorFog(200.f, .5f, 550.f/3.f, true);
    TestEqual(TEXT("Exponential fog stays finite below the authored 200-yard rate reference"), CloseFog.Rate, 1.5f);
    const auto OutlandFog = AWowSkyManager::ResolveOutdoorFog(200.f, .5f, 350.f, true);
    TestEqual(TEXT("Exponential fog uses the extended end for the start scalar"), OutlandFog.Start, 175.f);
    TestEqual(TEXT("Exponential fog extends to the far clip"), OutlandFog.End, 350.f);
    TestTrue(TEXT("Exponential fog still derives its rate from the authored width"), FMath::IsNearlyEqual(OutlandFog.Rate, 10.f / 3.f, .0001f));
    const auto ShortFog = AWowSkyManager::ResolveOutdoorFog(20.f, -.5f, 350.f, true);
    TestTrue(TEXT("Short fog retains its end and clamps its start in shader mode"), ShortFog.End == 20.f && ShortFog.Start == 0.f && ShortFog.Rate == 1.f);
    Sky->FreezeTime(0.);
    Sky->Tick(.11f);
    const float KalimdorEnd = Sky->BlendZoneFloat(AWowSkyManager::FP_FogDistance, FVector::ZeroVector);
    const float KalimdorMultiplier = Sky->BlendZoneFloat(AWowSkyManager::FP_FogStartMultiplier, FVector::ZeroVector);
    const float KalimdorStart = FMath::Max(0.f, FMath::Min(350.f, KalimdorEnd) * KalimdorMultiplier);
    TestEqual(TEXT("Kalimdor applies the authored start to the running fog component"), Sky->HeightFog->StartDistance, KalimdorStart * FWowCoordinate::SCALE);

    auto* Controller = World->SpawnActor<APlayerController>();
    // This isolated world hasn't initialized actors for play. Make player zero
    // available to the same lookup as the live sky and fog code.
    if (World->GetFirstPlayerController() != Controller) World->AddController(Controller);
    Controller->SetAsLocalPlayerController();
    const FVector Bank = FWowCoordinate::WowToUE(506.25, 6643.75, 23.31);
    auto* Observer = World->SpawnActor<ACharacter>(Bank, FRotator::ZeroRotator);
    Controller->Possess(Observer);
    TestTrue(TEXT("Fog samples player zero on the Serpent Lake bank"),
        Observer && UGameplayStatics::GetPlayerPawn(World, 0) == Observer && Observer->GetActorLocation().Equals(Bank, 1.));
    Sky->LoadLightZones(530);
    // Stock LightIntBand 7766 stays RGB (35, 72, 133) across both time keys.
    auto* ViewSettings = World->GetSubsystem<UWowRenderSettings>();
    if (!TestNotNull(TEXT("Fog sees the native view-distance preference"), ViewSettings)) return false;
    ViewSettings->SetViewDistance(177.f);
    Sky->FreezeTime(554.);
    Sky->Tick(.11f);
    TestTrue(TEXT("The running Serpent Lake fog follows the effective minimum"), FMath::IsNearlyEqual(Sky->GetFogState().EndYards, 550.f/3.f));
    ViewSettings->SetViewDistance(677.f);
    Sky->Tick(.11f);
    TestTrue(TEXT("The same view follows a farther outdoor limit"), FMath::IsNearlyEqual(Sky->GetFogState().EndYards, 677.f));
    ViewSettings->SetViewDistance(350.f);
    const FColor SerpentLakeFog(35, 72, 133);
    for (const double Minutes : {554., 0.})
    {
        Sky->FreezeTime(Minutes);
        Sky->Tick(.11f);
        const FLinearColor Fog = Sky->HeightFog->FogInscatteringLuminance;
        const FColor Actual = Fog.ToFColorSRGB();
        TestTrue(FString::Printf(TEXT("Serpent Lake fog at minute %.0f, expected %s, got %s"), Minutes,
            *SerpentLakeFog.ToString(), *Actual.ToString()), Actual == SerpentLakeFog);
        FLinearColor Horizon;
        TestTrue(FString::Printf(TEXT("Serpent Lake horizon matches the fog at minute %.0f"), Minutes),
            Sky->SkydomeMaterial && Sky->SkydomeMaterial->GetVectorParameterValue(FMaterialParameterInfo(TEXT("SkyHorizonColor")), Horizon) &&
            Horizon.Equals(Fog));
    }
    World->DestroyWorld(false); GEngine->DestroyWorldContext(World);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLightingSubjectBudget,"WowUnreal.Lighting.MovingUnitBudget",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FLightingSubjectBudget::RunTest(const FString&)
{
    auto* Parent = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Materials/M_WowCharacter.M_WowCharacter"));
    auto* Shape = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
    if (!TestNotNull(TEXT("Character material"), Parent) || !TestNotNull(TEXT("One-slot mesh"), Shape)) return false;
    auto* World = UWorld::CreateWorld(EWorldType::Game, false);
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    auto* Sky = World->SpawnActor<AWowSkyManager>();
    auto* Controller = World->SpawnActor<APlayerController>();
    if (World->GetFirstPlayerController() != Controller) World->AddController(Controller);
    Controller->SetAsLocalPlayerController();
    const auto Unit = [World](double X)
    {
        auto* Actor = World->SpawnActor<ACharacter>(FVector(X, 0, 0), FRotator::ZeroRotator);
        Actor->GetMesh()->SetLightingChannels(false, true, false);
        return Actor;
    };
    auto* Observer = Unit(0);
    Controller->Possess(Observer);
    auto* Moving = Unit(100);
    for (int32 I = 1; I <= 63; ++I) Unit(100. + I * 125.);
    auto* Gear = NewObject<UStaticMeshComponent>(Moving);
    Gear->SetStaticMesh(Shape);
    auto* Material = UMaterialInstanceDynamic::Create(Parent, Gear);
    Gear->SetMaterial(0, Material);
    Gear->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Gear->RegisterComponent();
    Sky->bHasDbcLights = true;
    Sky->CharacterAmbientScale = Sky->TargetCharacterAmbientScale = 1.6f;
    Sky->OutdoorAmbientBand = FLinearColor(.35f, .4f, .45f);
    Sky->UpdateInteriorUnits(.1f);
    TestEqual(TEXT("One player leaves 63 nearby slots"), Sky->LightingSubjects.Num(), 63);
    const auto HasFill = [&](bool Expected)
    {
        FLinearColor Value;
        return Material->GetVectorParameterValue(FMaterialParameterInfo(TEXT("WowInteriorAmbient")), Value)
            && (Value.GetLuminance() > .001f) == Expected;
    };
    TestTrue(TEXT("Nearby unit receives the area fill"), HasFill(true));
    Material->SetScalarParameterValue(TEXT("WowRoomWeight"), .75f);
    Moving->SetActorLocation(FVector(9100., 0, 0));
    Sky->UpdateInteriorUnits(1.f);
    float Weight = -1.f;
    TestTrue(TEXT("The 64th NPC remains within 100 yards but loses both overrides"),
        !Sky->LightingSubjects.Contains(Moving) && HasFill(false) &&
        Material->GetScalarParameterValue(FMaterialParameterInfo(TEXT("WowRoomWeight")), Weight) && Weight == 0.f);
    Moving->SetActorLocation(FVector(100., 0, 0));
    Sky->UpdateInteriorUnits(1.f);
    TestTrue(TEXT("Returning to the nearby set reapplies the fill"), HasFill(true));
    auto* Manager = World->SpawnActor<AWowWorldManager>();
    Manager->bStreamingEnabled = true;
    Sky->UpdateInteriorUnits(.1f);
    TestTrue(TEXT("World post-processing resumes before the next NPC scan"), Sky->WorldColor->bEnabled);
    Manager->bStreamingEnabled = false;
    Sky->UpdateInteriorUnits(.1f);
    TestFalse(TEXT("Suspending streaming immediately disables world effects"), Sky->WorldColor->bEnabled);
    Controller->UnPossess();
    Sky->UpdateInteriorUnits(.1f);
    TestTrue(TEXT("Loss of the viewpoint releases the nearby set"), Sky->LightingSubjects.IsEmpty() && HasFill(false));
    World->DestroyWorld(false);
    GEngine->DestroyWorldContext(World);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLightingSunCycle,"WowUnreal.Lighting.DayNightAndShadows",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FLightingSunCycle::RunTest(const FString&)
{
    TestTrue(TEXT("Sunrise at the horizon"),FMath::Abs(AWowSkyManager::SunRotationForTime(360).Pitch)<.01);
    TestTrue(TEXT("Noon sun points down"),AWowSkyManager::SunRotationForTime(720).Pitch<-89);
    TestTrue(TEXT("Midnight sun is below the horizon"),AWowSkyManager::SunRotationForTime(0).Pitch>89);
    auto* World=UWorld::CreateWorld(EWorldType::Game,false);
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    auto* Sky=World->SpawnActor<AWowSkyManager>();
    TestEqual(TEXT("Shadow direction is updated every frame"),Sky->PrimaryActorTick.TickInterval,0.f);
    TestTrue(TEXT("Default clock advances one game minute per real minute"),FMath::IsNearlyEqual(Sky->TimeSpeed,1.f/60.f));
    Sky->DispatchBeginPlay();
    Sky->LoadLightZones(999999); // This path exercises the fallback when a map has no authored bands.
    TArray<UDirectionalLightComponent*> Lights; Sky->GetComponents(Lights);
    TestEqual(TEXT("Sun and moon are separate lights"),Lights.Num(),2);
    for (auto* Light:Lights)
    {
        TestTrue(TEXT("Runtime geometry uses movable shadows"),Light->Mobility==EComponentMobility::Movable && Light->CastShadows);
        TestTrue(TEXT("Contact shadow length is bounded in world units"),Light->ContactShadowLengthInWS && Light->ContactShadowLength>0 && Light->ContactShadowLength<=100);
        TestTrue(TEXT("Cascades stay local to the player"),Light->DynamicShadowDistanceMovableLight<=15000 && Light->DynamicShadowCascades<=3);
    }
    Sky->TimeOfDay=0; Sky->TimeSpeed=0; Sky->Tick(.1f);
    auto* Sun = FindObjectFast<UStaticMeshComponent>(Sky, TEXT("SunDiscComp"));
    auto* Moon = FindObjectFast<UStaticMeshComponent>(Sky, TEXT("MoonDiscComp"));
    auto* Second = FindObjectFast<UStaticMeshComponent>(Sky, TEXT("SecondMoonDiscComp"));
    if (TestNotNull(TEXT("Solar disc"),Sun) && TestNotNull(TEXT("Primary moon"),Moon) && TestNotNull(TEXT("Blue moon"),Second))
    {
        TestTrue(TEXT("Both moons are visible at the start of the 17-day cycle"),!Sun->IsVisible() && Moon->IsVisible() && Second->IsVisible());
        TestTrue(TEXT("Moon at 55 degrees with mirrored azimuth"), Moon->GetComponentRotation().Equals(FRotator(55,-45,0),.01));
        TestTrue(TEXT("Second moon has its own bearing"), Second->GetComponentRotation().Equals(FRotator(55,-135,0),.01));
        Sky->FreezeTime(0,1); Sky->Tick(.1f);
        TestTrue(TEXT("The 1.7 day cycle is independent of the primary moon"), Moon->IsVisible() && !Second->IsVisible());
        Sky->FreezeTime(720); Sky->Tick(.1f);
        TestTrue(TEXT("Noon uses the visible body's distinct path"), Sun->IsVisible() && !Moon->IsVisible() && Sun->GetComponentRotation().Equals(FRotator(85,-45,0),.01));
        Sky->FreezeTime(240); Sky->Tick(.1f);
        TestTrue(TEXT("Moonset precedes sunrise"),!Moon->IsVisible() && !Sun->IsVisible());
        Sky->FreezeTime(210); Sky->Tick(.1f);
        TestTrue(TEXT("Moon remains partially visible once its center is below the horizon"),
            Moon->IsVisible() && Moon->GetComponentRotation().Pitch < 0.);
        Sky->FreezeTime(350); Sky->Tick(.1f);
        TestFalse(TEXT("Sun remains hidden while its upper limb is below the horizon"), Sun->IsVisible());
        Sky->FreezeTime(367); Sky->Tick(.1f);
        TestTrue(TEXT("Sunrise shows the upper limb before the center clears the horizon"),
            Sun->IsVisible() && Sun->GetComponentRotation().Pitch < 0.);
        const auto* Dome = FindObjectFast<UStaticMeshComponent>(Sky, TEXT("SkydomeComp"));
        const auto* Cloud = FindObjectFast<UStaticMeshComponent>(Sky, TEXT("CloudComp"));
        if (TestNotNull(TEXT("Sky background"), Dome) && TestNotNull(TEXT("Cloud shell"), Cloud))
        {
            Sky->SetActorLocation(FVector(50, 60, 200)); Sky->Tick(.1f);
            TestTrue(TEXT("Sky background covers views below the horizon"), Dome->GetStaticMesh()->GetBoundingBox().Min.Z < -800000.);
            TestTrue(TEXT("Clouds share the same origin and extend down to the horizon"),
                Cloud->GetComponentLocation().Equals(Dome->GetComponentLocation()) &&
                FMath::IsNearlyZero(Cloud->GetStaticMesh()->GetBoundingBox().Min.Z));
            TestTrue(TEXT("The sun's azimuth and elevation remain fixed relative to the sky origin"),
                (Sun->GetComponentLocation() - Dome->GetComponentLocation()).GetSafeNormal().Equals(Sun->GetForwardVector(), .0001));
        }
        Sky->FreezeTime(0); Sky->Tick(.1f);
    }
    for (auto* Light:Lights) if (Light->GetName()==TEXT("SunLight")) TestFalse(TEXT("Sun does not illuminate the world at midnight"),Light->IsVisible());
    Sky->TimeOfDay=1200; Sky->TimeSpeed=1.f/60.f;
    const double Before=Sky->TimeOfDay;
    for(int32 I=0;I<600;++I) Sky->Tick(1.f/600.f);
    TestTrue(TEXT("Realtime clock retains increments at high frame rates"),FMath::Abs(Sky->TimeOfDay-Before-1./60.)<1.e-7);
    TestEqual(TEXT("Horizon has no below-ground direct light"),AWowSkyManager::HorizonWeight(0),0.f);
    TestEqual(TEXT("Daylight retains full shadowed light"),AWowSkyManager::HorizonWeight(8),1.f);
    TestTrue(TEXT("Old five-degree cutoff is now continuous"),FMath::Abs(AWowSkyManager::HorizonWeight(5.001f)-AWowSkyManager::HorizonWeight(4.999f))<.001f);
    World->DestroyWorld(false); GEngine->DestroyWorldContext(World);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLightingWmoBake,"WowUnreal.Lighting.WmoBakedColors",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FLightingWmoBake::RunTest(const FString&)
{
    auto* Mat=LoadObject<UMaterial>(nullptr,TEXT("/Game/Materials/M_WowWmo"));
    if (!TestNotNull(TEXT("Cookable WMO lighting material"),Mat)) return false;
    TestTrue(TEXT("World surfaces receive dynamic lighting"),Mat->GetShadingModels().HasShadingModel(MSM_DefaultLit));
    float Value=1;
    TestTrue(TEXT("Groups without baked colors retain their albedo"),Mat->GetScalarParameterValue(FMaterialParameterInfo(TEXT("BakedLightStrength")),Value) && Value==0);
    FString Path; if (!FParse::Value(FCommandLine::Get(),TEXT("wowdata="),Path)) { AddError(TEXT("Supply existing -wowdata")); return false; }
    FMpqManager Mpq; if (!Mpq.Initialize(Path)) return false;
    TArray<uint8> Raw; Mpq.ReadFile(TEXT("WORLD\\WMO\\AZEROTH\\BUILDINGS\\NSABBEY\\NSABBEY.WMO"),Raw);
    const auto Root=FWmoParser::ParseRoot(Raw);
    int32 Colored=0;
    auto* World=UWorld::CreateWorld(EWorldType::Game,false);
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    auto* Actor=World->SpawnActor<AActor>(); auto* Scene=NewObject<USceneComponent>(Actor);
    Actor->SetRootComponent(Scene); Scene->RegisterComponent();
    int32 Interiors=0;
    for (uint32 I=0; I<Root.NumGroups; ++I)
    {
        Raw.Reset(); Mpq.ReadFile(FString::Printf(TEXT("WORLD\\WMO\\AZEROTH\\BUILDINGS\\NSABBEY\\NSABBEY_%03u.WMO"),I),Raw);
        const auto Group=FWmoParser::ParseGroup(Raw);
        for (const auto& Color:Group.VertexColors) if (Color.R<240 || Color.G<240 || Color.B<240) ++Colored;
        const auto Lighting=FWowWmoLighting::Prepare(Root,Group);
        if (!(Group.Flags&0x48) && !Lighting.IsEmpty())
        {
            ++Interiors;
            TestEqual(TEXT("Floor and surface lighting have one value per original vertex"),Lighting.Num(),Group.Vertices.Num());
            for(const auto& C:Lighting) if(!FMath::IsFinite(C.R+C.G+C.B+C.A) || C.A<0 || C.A>1) {AddError(TEXT("Invalid prepared WMO lighting")); break;}
        }
    }
    TestTrue(TEXT("Actual abbey has baked lighting colors to preserve"),Colored>100);
    TestTrue(TEXT("Actual abbey supplies local floor colours for units"),Interiors>0);
    World->DestroyWorld(false); GEngine->DestroyWorldContext(World);
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLightingWmoExterior, "WowUnreal.Lighting.WmoUnifiedExterior", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FLightingWmoExterior::RunTest(const FString&)
{
    FString DataPath;
    if (!FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath))
    {
        AddError(TEXT("Supply existing -wowdata"));
        return false;
    }
    FMpqManager Mpq;
    if (!Mpq.Initialize(DataPath)) return false;
    const FString Model = TEXT("WORLD\\WMO\\NORTHREND\\BUILDINGS\\HUMAN\\ND_HUMAN_BOREANALLIANCETOWN_BARRACKS\\ND_HUMAN_BOREANALLIANCETOWN_BARRACKS");
    const FString Path = Model + TEXT(".WMO");
    TArray<uint8> Raw;
    if (!TestTrue(TEXT("Read the Valiance Keep barracks root"), Mpq.ReadFile(Path, Raw))) return false;
    auto Root = FWmoParser::ParseRoot(Raw);
    if (!TestEqual(TEXT("Barracks root comes from the original client"), Root.RootId, 5057u)) return false;
    if (!TestTrue(TEXT("Read the exterior gate group"), Mpq.ReadFile(Model + TEXT("_003.WMO"), Raw))) return false;
    auto Group = FWmoParser::ParseGroup(Raw);
    const int32 Black = Group.VertexColors.Find(FColor(0, 0, 0));
    const int32 Tinted = Group.VertexColors.Find(FColor(24, 18, 6));
    const auto Lighting = FWowWmoLighting::Prepare(Root, Group);
    if (!TestTrue(TEXT("The gate has black and tinted authored vertices"), Lighting.IsValidIndex(Black) && Lighting.IsValidIndex(Tinted))) return false;
    TestTrue(TEXT("A black MOCV contributes no extra exterior light"), Lighting[Black].Equals(FLinearColor(0, 0, 0, 1)));
    TestTrue(TEXT("A tinted MOCV contributes twice its encoded RGB"),
        Lighting[Tinted].Equals(FLinearColor(48.f / 255.f, 36.f / 255.f, 12.f / 255.f, 1.f)));
    Group.Flags &= ~0x48u;
    const auto InteriorLighting = FWowWmoLighting::Prepare(Root, Group);
    TestTrue(TEXT("The same MOCV in an interior keeps the root ambient"),
        InteriorLighting[Black].Equals(FLinearColor(71.f / 255.f, 55.f / 255.f, 49.f / 255.f, 0.f)));

    auto* World = UWorld::CreateWorld(EWorldType::Game, false);
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    Root.Doodads.Reset();
    const auto CheckSpecular = [&](const TCHAR* Label, uint32 Shader, float Expected)
    {
        FWowAssetCache Cache;
        Root.Materials[Group.Batches[0].MaterialIndex].Shader = Shader;
        auto* Wmo = FWowWmoRenderer::SpawnWmo(World, Path, FAdtWmoPlacement(), &Mpq, &Cache, nullptr, &Root, 3, 1);
        auto* Mesh = Wmo ? FindObjectFast<UStaticMeshComponent>(Wmo, TEXT("WmoGroup_3")) : nullptr;
        if (TestNotNull(TEXT("Gate group enters the normal WMO material path"), Mesh))
        {
            auto* Material = Cast<UMaterialInstanceDynamic>(Mesh->GetMaterial(0));
            float Specular = -1.f;
            TestTrue(Label, Material && Material->GetScalarParameterValue(FMaterialParameterInfo(TEXT("Specular")), Specular) &&
                FMath::IsNearlyEqual(Specular, Expected));
        }
        if (Wmo) Wmo->Destroy();
    };
    if (TestTrue(TEXT("The first gate batch uses the diffuse shader"), !Group.Batches.IsEmpty() &&
            Root.Materials.IsValidIndex(Group.Batches[0].MaterialIndex) && Root.Materials[Group.Batches[0].MaterialIndex].Shader == 0))
    {
        CheckSpecular(TEXT("Stock diffuse gate has no specular response"), 0, 0.f);
        CheckSpecular(TEXT("Opaque variant has no specular response"), 4, 0.f);
        CheckSpecular(TEXT("Specular variant retains the current material response"), 1, .05f);
    }
    World->DestroyWorld(false);
    GEngine->DestroyWorldContext(World);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLightingDbcUnits,"WowUnreal.Lighting.DbcCoordinatesAndUnits",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FLightingDbcUnits::RunTest(const FString&)
{
    TArray<uint8> Bytes; Bytes.SetNumZeroed(20+120+1);
    const uint32 Header[]={0x43424457,2,15,60,1}; FMemory::Memcpy(Bytes.GetData(),Header,20);
    const auto U=[&](int32 Row,int32 Col,uint32 V){FMemory::Memcpy(Bytes.GetData()+20+Row*60+Col*4,&V,4);};
    const auto F=[&](int32 Row,int32 Col,float V){FMemory::Memcpy(Bytes.GetData()+20+Row*60+Col*4,&V,4);};
    U(0,0,1); F(0,6,100); U(0,7,1); // Global identity is the zero position, not the radius.
    U(1,0,2); U(1,7,1);
    F(1,2,(FWowCoordinate::MAP_ORIGIN+130)*36); F(1,3,80*36); F(1,4,(FWowCoordinate::MAP_ORIGIN+8900)*36);
    F(1,5,20*36); F(1,6,40*36);
    FDbcParser Parser; if(!TestTrue(TEXT("Fixture DBC parses"),Parser.Parse(Bytes))) return false;
    FLightDbc Lights; Lights.Load(Parser); const auto* L=Lights.GetById(2);
    if(!TestNotNull(TEXT("Local light loaded"),L)) return false;
    TestTrue(TEXT("DBC east/height/south editor coordinates become movement coordinates"),FVector(L->X,L->Y,L->Z).Equals(FVector(-8900,-130,80),.01));
    TestEqual(TEXT("Falloff start is in yards"),L->FalloffStart,20.f); TestEqual(TEXT("Falloff end is in yards"),L->FalloffEnd,40.f);
    TestTrue(TEXT("Global position is preserved even with nonzero falloff"),Lights.GetById(1)->IsGlobal());
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLightingWmoPortal,"WowUnreal.Lighting.WmoPortalColors",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FLightingWmoPortal::RunTest(const FString&)
{
    FWmoRootData Root; Root.GroupFlags={8}; Root.PortalVertices={{0,-2,-2},{0,2,-2},{0,2,2},{0,-2,2}};
    FWmoRootData::FPortal Portal; Portal.Count=4; Portal.Normal=FVector(1,0,0); Root.Portals.Add(Portal);
    FWmoRootData::FPortalRef Ref; Ref.Side=1; Root.PortalRefs.Add(Ref);
    FWmoGroupData Group; Group.PortalCount=1; Group.TransitionBatchCount=1;
    Group.Vertices={{2,0,0},{10,0,0}}; Group.VertexColors={FColor(200,100,60,0),FColor(200,100,60,0)};
    Group.Batches.SetNum(1); Group.Batches[0].VertexEnd=1;
    TestTrue(TEXT("Two yards inside an exterior portal retain 70% outdoor light"),FMath::IsNearlyEqual(FWowWmoLighting::PortalWeight(Root,Group,{2,0,0}),.7f));
    TestEqual(TEXT("Far from doorway uses baked interior"),FWowWmoLighting::PortalWeight(Root,Group,{10,0,0}),0.f);
    TestEqual(TEXT("Outside the portal polygon cannot leak sunlight sideways"),FWowWmoLighting::PortalWeight(Root,Group,{2,100,0}),0.f);
    const auto Colors=FWowWmoLighting::Prepare(Root,Group);
    TestTrue(TEXT("Transition floor alpha varies across one group"),Colors.Num()==2 && Colors[0].A>.69 && Colors[1].A==0);
    TestTrue(TEXT("Baked hue survives away from the door"),Colors[1].R>Colors[1].G && Colors[1].G>Colors[1].B);
    const auto Fill=FWowWmoLighting::UnitDiffuse(FLinearColor(.1f,.2f,.3f))+FWowWmoLighting::UnitAmbient(FLinearColor(.1f,.2f,.3f));
    TestTrue(TEXT("Original diffuse minimum and ambient cap retain the floor hue"),FMath::IsNearlyEqual(Fill.B,168.f/255.f+.3f,1.e-5f) && FMath::IsNearlyEqual(Fill.R/Fill.B,1.f/3.f,1.e-5f));
    // Valiance Keep gate floor and the Northrend day bands, rounded to bytes.
    const FLinearColor Floor(116.f/255.f,88.f/255.f,57.f/255.f);
    const FLinearColor MapAmbient(31.f/255.f,82.f/255.f,125.f/255.f);
    const FLinearColor MapDiffuse(199.f/255.f,168.f/255.f,134.f/255.f);
    const auto Gate=FWowWmoLighting::ResolveUnit(Floor,MapAmbient,MapDiffuse,2.f/3.f,2.2f);
    TestTrue(TEXT("The gate applies the character multiplier to mixed ambient bytes"),
        FMath::IsNearlyEqual(Gate.Ambient.R,116.f/255.f,.001f) &&
        FMath::IsNearlyEqual(Gate.Ambient.B,218.f/255.f,.001f));
    TestTrue(TEXT("The gate mixes warm directional light and keeps the original portal gain"),
        FMath::IsNearlyEqual(Gate.Diffuse.R,(168.f+2.f*199.f)/765.f,1.e-5f) && FMath::IsNearlyEqual(Gate.DiffuseScale,2.f));
    const auto Exterior=FWowWmoLighting::ResolveUnit(Floor,MapAmbient,MapDiffuse,1.f,2.2f);
    TestTrue(TEXT("Full outdoor weight uses the authored map bands"),
        Exterior.Diffuse.Equals(MapDiffuse,1.e-5f) && Exterior.Ambient.Equals((MapAmbient*2.2f).GetClamped(),1.e-5f));
    for (const TCHAR* Name : {TEXT("M_WowCharacter"), TEXT("M_WowCharacterAlpha"), TEXT("M_WowCharacterCameraFade")})
    {
        UMaterialInterface* Material = LoadObject<UMaterialInterface>(nullptr, *FString::Printf(TEXT("/Game/Materials/%s.%s"), Name, Name));
        if (!TestNotNull(Name, Material)) continue;
        float Weight = -1.f;
        TestTrue(TEXT("Previews and outdoor meshes start without a room override"),
            Material->GetScalarParameterValue(FMaterialParameterInfo(TEXT("WowRoomWeight")), Weight) && Weight == 0.f);
        for (const TCHAR* Band : {TEXT("WowRoomAmbient"), TEXT("WowRoomDiffuse"), TEXT("WowRoomDirection")})
        {
            FLinearColor Value;
            TestTrue(Band, Material->GetVectorParameterValue(FMaterialParameterInfo(Band), Value));
        }
    }
    Group.VertexColors.Pop(); TestTrue(TEXT("Incomplete MOCV falls back without indexing missing vertices"),FWowWmoLighting::Prepare(Root,Group).IsEmpty());
    return true;
}
#endif
