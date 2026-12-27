#include "Misc/AutomationTest.h"
#include "WowRenderSettings.h"
#include "WowCameraOptions.h"
#include "WowM2EmitterComponent.h"
#include "Formats/M2Types.h"
#include "WowLuaVM.h"
#include "WowConnectionManager.h"
#include "../LuaApi/LuaApiRegistry.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "UObject/StrongObjectPtr.h"

#if WITH_DEV_AUTOMATION_TESTS && __has_include("lua.h")
namespace
{
struct FGraphicsFixture
{
    UWorld* World=UWorld::CreateWorld(EWorldType::Game,false);
    FWowLuaVM Lua;
    FWowLuaContext Context;
    TStrongObjectPtr<UWowConnectionManager> Connection{NewObject<UWowConnectionManager>()};
    AActor* Actor=nullptr;
    FGraphicsFixture()
    {
        GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
        Actor=World->SpawnActor<AActor>();
        Lua.Initialize(false); WowLuaApi::RegisterAll(Lua.GetState());
        Context.ConnectionManager=Connection.Get(); Context.ResolveActor=[this](uint64){return Actor;};
        WowLuaApi::SetContext(Lua.GetState(),&Context);
    }
    ~FGraphicsFixture()
    {
        WowLuaApi::ClearContext(Lua.GetState()); Lua.Shutdown();
        World->DestroyWorld(false); GEngine->DestroyWorldContext(World);
    }
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGraphicsNativeSettings,"WowUnreal.Graphics.NativeSettings",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FGraphicsNativeSettings::RunTest(const FString&)
{
    FGraphicsFixture F; auto* Settings=F.World->GetSubsystem<UWowRenderSettings>();
    if(!TestNotNull(TEXT("World owns native render settings"),Settings)) return false;
    auto* Existing=NewObject<UInstancedStaticMeshComponent>(F.Actor); Existing->RegisterComponent();
    Settings->RegisterDoodad(Existing,2);
    TestTrue(TEXT("Live native values take precedence over a stale saved preference"),F.Lua.ExecuteString(TEXT("IdleWowUIState={cvar_particledensity='0.1',cvar_environmentdetail='0.5'}; assert(tonumber(GetCVar('particleDensity'))==1 and tonumber(GetCVar('environmentDetail'))==1)")));
    TestTrue(TEXT("Stock SetCVar reaches the native minimum"),F.Lua.ExecuteString(TEXT("SetCVar('particleDensity',0.1); SetCVar('environmentDetail',0.5)")));
    TestEqual(TEXT("Particle renderer reads the native minimum"),Settings->GetParticleDensity(),.1f);
    TestEqual(TEXT("Existing instances update immediately"),Existing->InstanceEndCullDistance,10000);
    auto* Late=NewObject<UInstancedStaticMeshComponent>(F.Actor); Late->RegisterComponent(); Settings->RegisterDoodad(Late,2);
    TestEqual(TEXT("New streaming batches inherit the current preference"),Late->InstanceEndCullDistance,10000);
    TestTrue(TEXT("Native maximum applies without changing the render shadow flag"),F.Lua.ExecuteString(TEXT("SetCVar('particleDensity',1); SetCVar('environmentDetail',1.5)")));
    TestEqual(TEXT("Existing instance maximum"),Existing->InstanceEndCullDistance,30000);
    TestEqual(TEXT("New instance maximum"),Late->InstanceEndCullDistance,30000);
    TestTrue(TEXT("Distance culling is active and shadows remain enabled"),!Late->bNeverDistanceCull && Late->CastShadow);
    TestTrue(TEXT("Invalid saved preferences load through native clamps"),F.Lua.ExecuteString(TEXT("IdleWowUIState={cvar_particledensity='-5',cvar_environmentdetail='900'}")));
    WowLuaApi::ApplySavedUiSettings(F.Lua.GetState());
    TestEqual(TEXT("Legacy density clamps at load"),Settings->GetParticleDensity(),.1f);
    TestEqual(TEXT("Legacy detail clamps at load"),Settings->GetEnvironmentDetail(),1.5f);
    TestTrue(TEXT("Both stock defaults apply through the same native path"),F.Lua.ExecuteString(TEXT("assert(tonumber(GetCVarDefault('particleDensity'))==1 and tonumber(GetCVarDefault('environmentDetail'))==1); SetCVar('particleDensity',GetCVarDefault('particleDensity')); SetCVar('environmentDetail',GetCVarDefault('environmentDetail'))")));
    TestEqual(TEXT("Default density"),Settings->GetParticleDensity(),1.f);
    TestEqual(TEXT("Default distance"),Existing->InstanceEndCullDistance,20000);
    TestTrue(TEXT("Saved endpoints are ready for another world"),F.Lua.ExecuteString(TEXT("SetCVar('particleDensity',0.1); SetCVar('environmentDetail',0.5)")));
    {
        FGraphicsFixture Next; auto* NextSettings=Next.World->GetSubsystem<UWowRenderSettings>();
        TestEqual(TEXT("A fresh world starts with independent defaults"),NextSettings->GetParticleDensity(),1.f);
        TestTrue(TEXT("Restored SavedVariables parse in a fresh VM"),Next.Lua.ExecuteString(TEXT("IdleWowUIState={cvar_particledensity='0.1',cvar_environmentdetail='0.5'}")));
        WowLuaApi::ApplySavedUiSettings(Next.Lua.GetState());
        TestEqual(TEXT("A fresh world's renderer receives saved density"),NextSettings->GetParticleDensity(),.1f);
        TestEqual(TEXT("A fresh world's renderer receives saved distance"),NextSettings->GetEnvironmentDetail(),.5f);
    }
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGraphicsViewDistance,"WowUnreal.Graphics.ViewDistance",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FGraphicsViewDistance::RunTest(const FString&)
{
    FGraphicsFixture F;
    const auto* Settings = F.World->GetSubsystem<UWowRenderSettings>();
    if (!TestNotNull(TEXT("View distance belongs to the world renderer"), Settings)) return false;
    TestTrue(TEXT("The stock slider and effective renderer ranges are distinct"), F.Lua.ExecuteString(TEXT(
        "assert(GetCVarMin('farclip')==177 and GetCVarMax('farclip')==1277 and tonumber(GetCVarDefault('farclip'))==350); SetCVar('FaRcLiP',177)")));
    TestEqual(TEXT("The request preserves the value displayed by the minimum slider"), Settings->GetRequestedViewDistance(), 177.f);
    TestEqual(TEXT("The renderer uses the original 550/3 lower limit"), Settings->GetEffectiveViewDistance(530), 550.f / 3.f);
    TestTrue(TEXT("Saved numeric strings are normalized and replayed"), F.Lua.ExecuteString(TEXT("IdleWowUIState={cvar_farclip='1277.000000'}")));
    WowLuaApi::ApplySavedUiSettings(F.Lua.GetState(), F.World);
    TestEqual(TEXT("Maximum requested value survives preference load"), Settings->GetRequestedViewDistance(), 1277.f);
    TestEqual(TEXT("Azeroth applies the legacy cap"), Settings->GetEffectiveViewDistance(0), 2375.f / 3.f);
    TestEqual(TEXT("Hellfire Ramparts keeps the legacy cap"), WowRenderPolicy::EffectiveViewDistance(1277.f, 543, false), 2375.f / 3.f);
    TestEqual(TEXT("Utgarde Pinnacle keeps the legacy cap"), WowRenderPolicy::EffectiveViewDistance(1277.f, 575, false), 2375.f / 3.f);
    TestEqual(TEXT("Outland can use the requested maximum"), WowRenderPolicy::EffectiveViewDistance(1277.f, 530, false), 1277.f);
    TestEqual(TEXT("Original low-memory path still caps Outland"), WowRenderPolicy::EffectiveViewDistance(1277.f, 530, true), 2375.f / 3.f);
    TestTrue(TEXT("The character profile may have no prior view-distance setting"), F.Lua.ExecuteString(TEXT("IdleWowUIState={}")));
    WowLuaApi::ApplySavedUiSettings(F.Lua.GetState(), F.World);
    TestEqual(TEXT("An empty profile clears the previous character's distance"), Settings->GetRequestedViewDistance(), 350.f);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCameraFrameXmlOptions, "WowUnreal.UI.CameraFrameXmlOptions",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FCameraFrameXmlOptions::RunTest(const FString&)
{
    FGraphicsFixture F;
    const auto* Options = F.World->GetSubsystem<UWowCameraOptions>();
    if (!TestNotNull(TEXT("World camera settings"), Options)) return false;
    TestTrue(TEXT("FrameXML reads the effective native defaults and exact slider range"), F.Lua.ExecuteString(TEXT(
        "assert(GetCVarBool('cameraWaterCollision') and not GetCVarBool('mouseInvertPitch')); "
        "assert(GetCVarMin('cameraDistanceMaxFactor')==1 and GetCVarMax('cameraDistanceMaxFactor')==2); "
        "assert(tonumber(GetCVarDefault('cameraDistanceMaxFactor'))==2)")));
    TestEqual(TEXT("Uninverted mouselook preserves the native sign"), Options->GetMousePitchInput(5.f), -5.f);
    TestTrue(TEXT("Stock option writes reach the same world as the pawn"), F.Lua.ExecuteString(TEXT(
        "SetCVar('CameraWaterCollision',0); SetCVar('mOuSeInvertPitch',true); SetCVar('cameraDistanceMaxFactor',1.5)")));
    TestFalse(TEXT("The stock checkbox disables water retraction"), Options->bWaterCollision);
    TestEqual(TEXT("Inverted mouselook reverses the native vertical delta"), Options->GetMousePitchInput(5.f), 5.f);
    TestEqual(TEXT("The slider reaches the camera"), Options->GetZoomFactor(), 1.5f);
    TestTrue(TEXT("Invalid data and mixed saved numeric formats are accepted safely"), F.Lua.ExecuteString(TEXT(
        "IdleWowUIState={cvar_camerawatercollision='1',cvar_mouseinvertpitch='0',cvar_cameradistancemaxfactor='-8.5'}")));
    WowLuaApi::ApplySavedUiSettings(F.Lua.GetState(), F.World);
    TestTrue(TEXT("Saved numeric preferences restore live camera booleans"), Options->bWaterCollision && !Options->bInvertPitch);
    TestEqual(TEXT("Saved distances below the panel range clamp"), Options->GetZoomFactor(), 1.f);
    TestTrue(TEXT("An empty profile clears previous camera settings"), F.Lua.ExecuteString(TEXT("IdleWowUIState={}")));
    WowLuaApi::ApplySavedUiSettings(F.Lua.GetState(), F.World);
    TestEqual(TEXT("An empty profile restores the existing 30-yard cap"), Options->GetZoomFactor(), 2.f);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGraphicsParticleDensity,"WowUnreal.Graphics.ParticleDensity",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FGraphicsParticleDensity::RunTest(const FString&)
{
    FGraphicsFixture F; auto* Settings=F.World->GetSubsystem<UWowRenderSettings>();
    auto Model=MakeShared<FM2Data>(); auto& E=Model->ParticleEmitters.AddDefaulted_GetRef();
    E.EmitterType=1; E.RateTrack.Sequences.AddDefaulted(); E.RateTrack.Sequences[0].Times={0}; E.RateTrack.Sequences[0].Values={100};
    E.LifeTrack.Sequences.AddDefaulted(); E.LifeTrack.Sequences[0].Times={0}; E.LifeTrack.Sequences[0].Values={5};
    const auto MakeEmitter=[&]() {
        auto* C=NewObject<UWowM2EmitterComponent>(F.Actor); C->RegisterComponent();
        C->Model=Model; C->ActiveEmitters={0}; C->Accumulators={0}; C->PerEmitterCapacity=128; C->Random.Initialize(12340); return C;
    };
    auto* Low=MakeEmitter(); Settings->SetParticleDensity(.1f);
    for(int32 I=0;I<10;++I) Low->AdvanceParticles(.1f,I*100);
    TestEqual(TEXT("Minimum emits ten live authored particles"),Low->GetParticleCount(),10);
    auto* High=MakeEmitter(); Settings->SetParticleDensity(1);
    for(int32 I=0;I<10;++I) High->AdvanceParticles(.1f,I*100);
    TestEqual(TEXT("Maximum emits one hundred with the same rate and time"),High->GetParticleCount(),100);
    Settings->SetParticleDensity(.1f); High->AdvanceParticles(.1f,1000);
    TestEqual(TEXT("Changing a live effect preserves its existing particles"),High->GetParticleCount(),101);
    High->StopEmitting(); High->AdvanceParticles(.1f,1100);
    TestEqual(TEXT("Stop does not emit or erase the tail"),High->GetParticleCount(),101);
    High->AdvanceParticles(6,7100);
    TestEqual(TEXT("Existing particles expire with their authored lifetime"),High->GetParticleCount(),0);
    auto* Glue=MakeEmitter(); Glue->ConfigureGlueScene();
    for(int32 I=0;I<10;++I) Glue->AdvanceParticles(.1f,I*100);
    TestEqual(TEXT("World effects preference preserves the separate login scene"),Glue->GetParticleCount(),100);
    return true;
}
#endif
