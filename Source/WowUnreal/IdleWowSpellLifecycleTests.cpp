#include "Misc/AutomationTest.h"
#include "WowPacketHandler.h"
#include "WowGameplayController.h"
#include "WowConnectionManager.h"
#include "Formats/Dbc/DbcStore.h"
#include "Formats/M2Types.h"
#include "WowDoodadManager.h"
#include "WowM2EmitterComponent.h"
#include "Mpq/MpqManager.h"
#include "WowAnimationController.h"
#include "WowM2AnimInstance.h"
#include "WowCharacterBuilder.h"
#include "WowAssetCache.h"
#include "Engine/Engine.h"
#include "Engine/Texture2D.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "Components/SceneCaptureComponent2D.h"
#include "MaterialShaderPrecompileMode.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Math/PerspectiveMatrix.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/ScopeExit.h"
#include "ProceduralMeshComponent.h"
#include "RenderingThread.h"
#include "RHIGlobals.h"
#include "UnrealClient.h"

#if WITH_DEV_AUTOMATION_TESTS
namespace
{
void Word(TArray<uint8>& P,uint32 V) {P.Append(reinterpret_cast<const uint8*>(&V),4);}
void Wide(TArray<uint8>& P,uint64 V) {P.Append(reinterpret_cast<const uint8*>(&V),8);}
void Float(TArray<uint8>& P,float V) {P.Append(reinterpret_cast<const uint8*>(&V),4);}
TArray<uint8> GroundGo()
{
    TArray<uint8> P={1,1,1,1,37}; Word(P,10); Word(P,0); Word(P,0xfffffff0); P.Add(2); Wide(P,2); Wide(P,3); P.Add(0);
    Word(P,0x60); P.Add(0); Float(P,1); Float(P,2); Float(P,3); P.Add(0); Float(P,4); Float(P,5); Float(P,6); P.Add(0); return P;
}
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FQueuedMeleeFeedbackTest,"WowUnreal.Gameplay.QueuedMeleeFeedback",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FQueuedMeleeFeedbackTest::RunTest(const FString&)
{
    FString Path;if(!FParse::Value(FCommandLine::Get(),TEXT("wowdata="),Path)) return false;
    FMpqManager Mpq;if(!Mpq.Initialize(Path)) return false;
    auto& Dbc=FDbcStore::Get();if(!Dbc.IsLoaded()) Dbc.LoadAll(Mpq);if(!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);
    UWorld* World=UWorld::CreateWorld(EWorldType::Game,false);if(!World) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    auto* Controller=World->SpawnActor<AWowGameplayController>();
    Controller->ConnectionManager=NewObject<UWowConnectionManager>(Controller);
    auto& Handler=Controller->ConnectionManager->PacketHandler;Handler.EntityManager.LocalPlayerGuid=1;
    Handler.OnSpellStart.AddUObject(Controller,&AWowGameplayController::OnSpellStart);
    TArray<uint8> Start={1,1,1,1,40};Word(Start,78);Word(Start,0);Word(Start,0);Word(Start,0);
    Handler.HandlePacket(WowOpcode::SMSG_SPELL_START,Start);
    TestTrue(TEXT("Accepted next-swing packet queues the ability without a generic cast or hand effects"),
        Handler.LocalQueuedMeleeSpell==78 && Handler.LocalQueuedMeleeCounter==40 && !Controller->bIsCasting
        && Controller->CurrentSpellId==0 && Controller->ActiveCastEffects.IsEmpty() && !Handler.Casts.Contains(1));
    // A queued melee acceptance must not replace a separately tracked timed cast.
    Controller->bIsCasting=true;Controller->CurrentSpellId=133;Controller->CastDuration=3;
    const double Now=FPlatformTime::Seconds();Handler.Casts.Add(1,{133,39,Now,Now+3,false});
    Start[4]=41;Handler.HandlePacket(WowOpcode::SMSG_SPELL_START,Start);
    TestTrue(TEXT("Next-swing feedback leaves an unrelated ordinary cast intact"),
        Controller->bIsCasting && Controller->CurrentSpellId==133 && Controller->CastDuration==3
        && Handler.Casts[1].Spell==133 && Handler.Casts[1].Counter==39 && Handler.LocalQueuedMeleeCounter==41
        && Controller->ActiveCastEffects.IsEmpty());
    Controller->Destroy();World->DestroyWorld(false);GEngine->DestroyWorldContext(World);return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpellGroundTargetPacket,"WowUnreal.Gameplay.SpellGroundTargets",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FSpellGroundTargetPacket::RunTest(const FString&)
{
    TestTrue(TEXT("Spell visual attachment enums resolve separately from raw M2 IDs"),FSpellVisualDbcEntry::EffectAttachment(1)==34 && FSpellVisualDbcEntry::EffectAttachment(3)==21 && FSpellVisualDbcEntry::EffectAttachment(1,true)==1 && FSpellVisualDbcEntry::EffectAttachment(MAX_uint32)==MAX_uint32);
    FWowPacketHandler H; int32 Count=0; FWowSpellLaunch Last;
    H.OnSpellLaunch.AddLambda([&](const FWowSpellLaunch& L){Last=L; ++Count;}); const auto P=GroundGo();
    H.HandlePacket(WowOpcode::SMSG_SPELL_GO,P);
    TestTrue(TEXT("Ground source, destination, every hit and cast identity survive the packet"),Count==1 && Last.HasSource && Last.HasDestination && Last.Source==FVector(1,2,3) && Last.Destination==FVector(4,5,6) && Last.HitTargets==TArray<uint64>{2,3} && Last.Counter==37 && Last.ReceivedAt>0);
    for(int32 Cut=1;Cut<=25;++Cut) {auto Short=P; Short.SetNum(P.Num()-Cut); H.HandlePacket(WowOpcode::SMSG_SPELL_GO,Short);}
    TestEqual(TEXT("A partial ground target cannot release or impact an existing cast"),Count,1);
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpellDelayChannelIdentity,"WowUnreal.Gameplay.SpellDelayChannelIdentity",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FSpellDelayChannelIdentity::RunTest(const FString&)
{
    FWowPacketHandler H; const double Now=FPlatformTime::Seconds(); H.Casts.Add(1,{133,37,Now,Now+3,false});
    uint8 Kind=0,Counter=0; H.OnCastState.BindLambda([&](uint64,uint32,uint8 K,uint8 C){Kind=K; Counter=C;});
    TArray<uint8> P={1,1}; Word(P,500); H.HandlePacket(0x1e2,P);
    TestTrue(TEXT("Server pushback extends the matching cast, with the delayed UI event and original counter"),H.Casts[1].Ends==Now+3.5 && Kind==9 && Counter==37);
    auto Short=P; Short.Pop(); H.HandlePacket(0x1e2,Short); TestEqual(TEXT("Partial pushback cannot change the deadline"),H.Casts[1].Ends,Now+3.5);
    H.Casts[1].Spell=10; H.HandlePacket(WowOpcode::SMSG_SPELL_GO,GroundGo());
    P={1,1}; Word(P,10); Word(P,8000); H.HandlePacket(0x139,P);
    TestTrue(TEXT("Channel start following GO retains the release counter after the precast is removed"),H.Casts[1].Channel && H.Casts[1].Spell==10 && H.Casts[1].Counter==37);
    const double End=H.Casts[1].Ends; P={1,1}; Word(P,500); H.HandlePacket(0x1e2,P); TestEqual(TEXT("Cast pushback cannot extend a channel"),H.Casts[1].Ends,End);
    P={1,1}; Word(P,0); H.HandlePacket(0x13a,P); TestTrue(TEXT("Zero channel update removes the channel"),!H.Casts.Contains(1));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpellDynamicObjectPosition,"WowUnreal.Gameplay.SpellDynamicObjectPosition",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FSpellDynamicObjectPosition::RunTest(const FString&)
{
    FWowPacketHandler H; TArray<uint8> P; Word(P,2);
    const auto Guid=[&](uint64 V){uint8 Mask=0; TArray<uint8> Bytes; for(int32 I=0;I<8;++I) if(uint8 B=V>>(I*8)) {Mask|=1<<I; Bytes.Add(B);} P.Add(Mask); P.Append(Bytes);};
    for(uint64 Id:{0xF100000000000001ULL,0xF100000000000002ULL})
    {
        P.Add(2); Guid(Id); P.Add(6); const uint16 Flags=0x150; P.Append(reinterpret_cast<const uint8*>(&Flags),2);
        P.Add(0); for(float V:{10.f,20.f,30.f,10.f,20.f,30.f,.5f,0.f}) Float(P,V); Word(P,Id&0xffffffff);
        P.Add(1); Word(P,0xfff); Wide(P,Id); Word(P,65); Word(P,0); Word(P,0); Float(P,1); Wide(P,17); Word(P,0); Word(P,10); Float(P,8); Word(P,1234);
    }
    H.HandlePacket(WowOpcode::SMSG_UPDATE_OBJECT,P);
    for(uint64 Id:{0xF100000000000001ULL,0xF100000000000002ULL})
    {
        const auto* E=H.EntityManager.FindDynamicObject(Id);
        TestTrue(TEXT("Dynamic object POSITION takes precedence over STATIONARY_POSITION without shifting the next block"),E && E->GetCasterGuid()==17 && E->GetSpellId()==10 && E->GetRadius()==8 && E->Movement.Position==FVector(10,20,30));
    }
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpellPhaseModelCoverage,"WowUnreal.Gameplay.SpellPhaseModelCoverage",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FSpellPhaseModelCoverage::RunTest(const FString&)
{
    FString Path; if(!FParse::Value(FCommandLine::Get(),TEXT("wowdata="),Path)) return false; FMpqManager Mpq; if(!Mpq.Initialize(Path)) return false;
    auto& D=FDbcStore::Get(); if(!D.IsLoaded()) D.LoadAll(Mpq); if(!D.IsDeferredLoaded()) D.LoadDeferred(Mpq);
    TestTrue(TEXT("Original area procedure model resolves from its DBC"),!D.SpellVisualKits().AreaModel(0).IsEmpty() && Mpq.FileExists(D.SpellVisualKits().AreaModel(0)));
    TSet<uint32> Checked; int32 Geometry=0,Particles=0,Tails=0;
    const auto Check=[&](uint32 Id)
    {
        if(!Id || Checked.Contains(Id)) return; Checked.Add(Id);
        const auto* Effect=D.SpellVisualEffectNames().GetById(Id); if(!TestNotNull(TEXT("Effect definition exists"),Effect)) return;
        const auto Model=FWowDoodadManager::GetOrParseM2(Effect->FilePath,&Mpq);
        if(!TestTrue(FString::Printf(TEXT("Original phase model parses: %s"),*Effect->FilePath),Model && Model->bIsValid)) return;
        Geometry+=!Model->Vertices.IsEmpty(); Particles+=!Model->ParticleEmitters.IsEmpty();
        for(const auto& E:Model->ParticleEmitters) Tails+=(E.Flags&0x40000)!=0;
        const float Duration=UWowM2EmitterComponent::OneShotSeconds(*Model); TestTrue(TEXT("Every one-shot has a finite bounded authored duration"),Duration>=.05f && Duration<=30 && FMath::IsFinite(Duration));
        AddInfo(FString::Printf(TEXT("PhaseModel effect=%u path=%s verts=%d emitters=%d duration=%.3f"),Id,*Effect->FilePath,Model->Vertices.Num(),Model->ParticleEmitters.Num(),Duration));
    };
    for(uint32 Id:{133u,116u,585u,2061u,139u,17u,1459u,5143u,10u,1449u})
    {
        const auto* Spell=D.Spells().GetById(Id); const auto* V=Spell?D.SpellVisuals().GetById(Spell->SpellVisual[0]):nullptr; if(!TestNotNull(TEXT("Representative spell has a visual"),V)) continue;
        for(uint32 KitId:{V->PrecastKit,V->CastKit,V->ImpactKit,V->StateKit,V->StateDoneKit,V->ChannelKit,V->InstantAreaKit,V->ImpactAreaKit,V->PersistentAreaKit})
            if(const auto* K=D.SpellVisualKits().GetById(KitId)) for(uint32 E:{K->HeadEffectID,K->ChestEffectID,K->BaseEffectID,K->LeftHandEffectID,K->RightHandEffectID,K->BreathEffectID,K->WorldEffectID}) Check(E);
        if(V->HasMissile && V->MissileModel>0) Check(V->MissileModel);
    }
    TestTrue(TEXT("Coverage includes authored geometry, particle-only effects and tails"),Geometry>=3 && Particles>=10 && Tails>=1 && Checked.Num()>=15);
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpellCharacterAnimations,"WowUnreal.Gameplay.SpellCharacterAnimations",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ProductFilter)
bool FSpellCharacterAnimations::RunTest(const FString&)
{
    FString Path; if(!FParse::Value(FCommandLine::Get(),TEXT("wowdata="),Path)) return false;
    FMpqManager Mpq; if(!Mpq.Initialize(Path)) return false;
    auto& D=FDbcStore::Get(); if(!D.IsLoaded()) D.LoadAll(Mpq); if(!D.IsDeferredLoaded()) D.LoadDeferred(Mpq);
    for(uint32 Spell:{635u,639u,19750u,2061u})
    {
        TestEqual(TEXT("Holy Light and Flash heals prepare with ReadySpellOmni, never a repeated directed release"),UWowAnimationController::ResolveSpellAnimation(Spell,false),52);
        TestEqual(TEXT("Healing release uses its own SpellCastOmni kit"),UWowAnimationController::ResolveSpellAnimation(Spell,true),54);
    }
    TestEqual(TEXT("Fireball keeps a directed ready pose"),UWowAnimationController::ResolveSpellAnimation(133,false),51);
    TestEqual(TEXT("Fireball release remains directed"),UWowAnimationController::ResolveSpellAnimation(133,true),53);
    TestEqual(TEXT("Missing visual cannot invent a gesture"),UWowAnimationController::ResolveSpellAnimation(MAX_uint32,false),INDEX_NONE);
    UWorld* World=UWorld::CreateWorld(EWorldType::Game,false);
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    FWowAssetCache Cache;
    auto* Actor=FWowCharacterBuilder::SpawnCharacter(World,&Mpq,&Cache,FWowCharacterBuilder::ERace::Human,FWowCharacterBuilder::EGender::Male,FVector::ZeroVector);
    auto* Animation=Actor?FWowCharacterBuilder::GetAnimationController(Actor):nullptr;
    auto* Runtime=Animation?Animation->GetRuntimeInstance():nullptr;
    if(TestNotNull(TEXT("Real HumanMale MPQ model has a runtime animation controller"),Runtime))
    {
        TestTrue(TEXT("Holy Light ready pose starts"),Animation->PlaySpellAnimation(635));
        TestEqual(TEXT("Human model samples animation 52 during the cast"),Runtime->GetM2SpellAnimationId(),52);
        const float Duration=Runtime->GetM2SpellDuration(); Runtime->NativeUpdateAnimation(Duration+.25f);
        TestTrue(TEXT("Ready gesture loops independently of locomotion"),!Animation->IsPlayingOneShot() && Runtime->GetM2SpellTime()<Duration && Runtime->GetM2AnimationId()==0);
        TestTrue(TEXT("Holy Light release starts"),Animation->PlaySpellAnimation(635,true));
        TestEqual(TEXT("Release switches the spell layer to animation 54"),Runtime->GetM2SpellAnimationId(),54);
        TestFalse(TEXT("Spell release does not lock the locomotion layer"),Animation->IsPlayingOneShot());
        Runtime->NativeUpdateAnimation(Runtime->GetM2SpellDuration()+.25f);
        TestFalse(TEXT("One-shot release drains instead of repeating"),Runtime->HasM2SpellAnimation());
        Animation->PlaySpellAnimation(635); Animation->StopSpellAnimation(true);
        TestTrue(TEXT("Interruption can immediately clear the spell layer"),Runtime->GetM2AnimationId()==0 && !Runtime->HasM2SpellAnimation());

        Animation->UpdateServerSpell(10,37,true,105,100); Runtime->NativeUpdateAnimation(.3f);
        TestEqual(TEXT("Blizzard channel uses its own animation 125"),Runtime->GetM2SpellAnimationId(),125);
        const float ChannelTime=Runtime->GetM2SpellTime();
        Animation->UpdateServerSpell(10,37,true,109,106);
        TestEqual(TEXT("Channel extension beyond the original deadline keeps the same playback clock"),Runtime->GetM2SpellTime(),ChannelTime);
        Animation->ReleaseServerSpell(133,36);
        TestEqual(TEXT("Late completion cannot replace a newer channel"),Runtime->GetM2SpellAnimationId(),125);
        Animation->ReleaseServerSpell(10,37);
        TestEqual(TEXT("Completion arriving after channel start cannot downgrade its phase"),Runtime->GetM2SpellTime(),ChannelTime);
        Animation->UpdateServerSpell(10,37,true,109,110); Runtime->NativeUpdateAnimation(.2f);
        TestFalse(TEXT("Channel deadline expiration clears its pose"),Runtime->HasM2SpellAnimation());
        Animation->MaintainServerSpell(5143,38,true);
        TestEqual(TEXT("Arcane Missiles selects the directed channel pose 124"),Runtime->GetM2SpellAnimationId(),124);
        Animation->ClearServerSpell(); Runtime->NativeUpdateAnimation(.2f);
        TestFalse(TEXT("Server removal/zero duration clears the channel layer"),Runtime->HasM2SpellAnimation());
        const auto Intro=UWowAnimationController::ResolveSpellAnimationPlan(52440,EWowSpellPosePhase::Precast);
        TestTrue(TEXT("Original Swarm precast kit contains a distinct intro and hold"),Intro.Intro==54 && Intro.Animation==125);
        Animation->MaintainServerSpell(52440,40,false);
        TestTrue(TEXT("Intro starts on the actual model"),Runtime->GetM2SpellAnimationId()==54 && Runtime->IsM2SpellIntro());
        Runtime->NativeUpdateAnimation(Runtime->GetM2SpellDuration()+.2f);
        TestTrue(TEXT("Intro transitions once into the authored looping pose"),Runtime->GetM2SpellAnimationId()==125 && Runtime->IsM2SpellLooping() && !Runtime->IsM2SpellIntro());
        const float HoldTime=Runtime->GetM2SpellTime(); Animation->MaintainServerSpell(52440,40,false);
        TestEqual(TEXT("Refresh does not replay the intro"),Runtime->GetM2SpellTime(),HoldTime);
        Animation->MaintainServerSpell(52440,41,false); Runtime->NativeUpdateAnimation(.1f);
        Animation->ReleaseServerSpell(52440,40);
        TestTrue(TEXT("A new counter restarts the intro and rejects the previous completion"),Runtime->GetM2SpellAnimationId()==54 && Runtime->IsM2SpellIntro() && FMath::IsNearlyEqual(Runtime->GetM2SpellTime(),.1f));
        Animation->StopSpellAnimation(); Runtime->NativeUpdateAnimation(2.f);
        TestFalse(TEXT("Cancellation discards the queued hold"),Runtime->HasM2SpellAnimation());
    }
    World->DestroyWorld(false); GEngine->DestroyWorldContext(World);
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowPersistentSpellDepthTest, "WowUnreal.Gameplay.PersistentSpellDepth",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowPersistentSpellDepthTest::RunTest(const FString&)
{
    FString DataPath;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open the local 12340 assets"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath) && Mpq.Initialize(DataPath))) return false;
    auto& Dbc = FDbcStore::Get();
    if (!Dbc.IsLoaded() && !Dbc.LoadAll(Mpq)) return false;
    if (!Dbc.IsDeferredLoaded()) Dbc.LoadDeferred(Mpq);

    constexpr uint32 Banner = 61574, IceBlock = 45438;
    constexpr int32 BannerOpaquePass = 1;
    const auto BannerModel = FWowDoodadManager::GetOrParseM2(TEXT("Spells\\HordeCTFflag_spell.m2"), &Mpq);
    if (!TestTrue(TEXT("The banner has one opaque strip between two alpha batches"), BannerModel &&
        BannerModel->RenderPasses.Num() == 3 && BannerModel->RenderPasses[0].BlendMode == 2 &&
        BannerModel->RenderPasses[BannerOpaquePass].BlendMode == 0 &&
        BannerModel->RenderPasses[BannerOpaquePass].Flags == 0 && BannerModel->RenderPasses[2].BlendMode == 2))
        return false;

    FWowAssetCache Cache;
    auto* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Test world"), World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    ON_SCOPE_EXIT { World->DestroyWorld(false); GEngine->DestroyWorldContext(World); };

    auto* Controller = World->SpawnActor<AWowGameplayController>();
    auto* Target = World->SpawnActor<AActor>();
    if (!TestTrue(TEXT("Create a controller and spell target"), Controller && Target)) return false;
    Target->SetRootComponent(NewObject<USceneComponent>(Target));
    Target->GetRootComponent()->RegisterComponent();
    Controller->ConnectionManager = NewObject<UWowConnectionManager>(Controller);
    Controller->CachedMpq = &Mpq;
    Controller->CachedAssetCache = &Cache;
    constexpr uint64 TargetGuid = 0xF130000071000101ULL;
    Controller->SpawnedEntityActors.Add(TargetGuid, Target);
    auto& Entity = Controller->ConnectionManager->PacketHandler.EntityManager.PromoteToTyped(
        TargetGuid, WowTypeMask::OBJECT | WowTypeMask::UNIT);
    for (const uint32 Spell : {Banner, IceBlock})
    {
        auto& Aura = Entity.Auras.AddDefaulted_GetRef();
        Aura.SpellId = Spell;
        Aura.CasterGuid = TargetGuid;
        Aura.bActive = true;
    }
    Controller->UpdateSpellEffects();

    auto FindAura = [Target](uint32 Spell) -> UWowM2EmitterComponent*
    {
        const FName Tag(*FString::Printf(TEXT("spell:%u"), Spell));
        for (auto* Effect : TInlineComponentArray<UWowM2EmitterComponent*>(Target))
            if (Effect->ComponentHasTag(TEXT("phase:aura")) && Effect->ComponentHasTag(Tag))
                return Effect;
        return nullptr;
    };
    auto CheckBlend = [&](const TCHAR* Label, const UWowM2EmitterComponent& Effect, int32 Pass, EBlendMode Blend)
    {
        const int32 RenderedPass = Effect.GeometryPasses.IndexOfByKey(Pass);
        const auto* Material = RenderedPass != INDEX_NONE && Effect.Mesh
            ? Effect.Mesh->GetMaterial(Effect.GetEmitterCount() + RenderedPass) : nullptr;
        return TestTrue(Label, Material && Material->GetBlendMode() == Blend);
    };
    const auto* Flag = FindAura(Banner);
    const auto* Ice = FindAura(IceBlock);
    if (!TestTrue(TEXT("Production persistent aura updates attach both original models"), Flag && Ice)) return false;
    TestTrue(TEXT("The same procedural model retains every banner batch"), Flag->GetGeometryCount() == 3);
    CheckBlend(TEXT("The fully opaque banner section uses a depth-writing base material"), *Flag, BannerOpaquePass, BLEND_Opaque);
    CheckBlend(TEXT("The banner cloth still blends"), *Flag, 0, BLEND_Translucent);
    CheckBlend(TEXT("The second blended section sharing the standard texture still blends"), *Flag, 2, BLEND_Translucent);
    TestEqual(TEXT("Both Ice Block batches stay present"), Ice->GetGeometryCount(), 2);
    CheckBlend(TEXT("Ice Block base keeps its animated additive material"), *Ice, 0, BLEND_Additive);
    CheckBlend(TEXT("Ice Block overlay keeps its animated additive material"), *Ice, 1, BLEND_Additive);

    // Clone the real geometry and give its opaque section an authored fade.
    // The source depth flags and each of the two alpha tracks matter.
    auto FadeModel = MakeShared<FM2Data>(*BannerModel);
    auto MakeFade = [](FM2ParticleFloatTrack& Track)
    {
        Track.Interpolation = 1;
        auto& Sequence = Track.Sequences.AddDefaulted_GetRef();
        Sequence.Times = {0, 500, 1000};
        Sequence.Values = {1.f, .5f, 1.f};
    };
    const int32 Weight = FadeModel->TextureWeights.AddDefaulted();
    const int32 Color = FadeModel->Colors.AddDefaulted();
    MakeFade(FadeModel->TextureWeights[Weight]);
    MakeFade(FadeModel->Colors[Color].Alpha);
    const FM2RenderPass Source = FadeModel->RenderPasses[BannerOpaquePass];
    auto& Animated = FadeModel->RenderPasses[BannerOpaquePass];
    Animated.AlphaIndex = Weight;
    Animated.ColorIndex = Color;
    const int32 NoDepthTest = FadeModel->RenderPasses.Add(Source);
    FadeModel->RenderPasses[NoDepthTest].Flags |= 0x8;
    const int32 NoDepthWrite = FadeModel->RenderPasses.Add(Source);
    FadeModel->RenderPasses[NoDepthWrite].Flags |= 0x10;

    auto MakeEffect = [&](TSharedPtr<const FM2Data> Model)
    {
        auto* Effect = NewObject<UWowM2EmitterComponent>(Target);
        Target->AddInstanceComponent(Effect);
        Effect->SetupAttachment(Target->GetRootComponent());
        Effect->ConfigureSpellOpaqueDepth();
        Effect->RegisterComponent();
        return Effect->Initialize(MoveTemp(Model), &Mpq, &Cache, 60.f) ? Effect : nullptr;
    };
    auto* Fade = MakeEffect(FadeModel);
    if (!TestNotNull(TEXT("The fading opaque fixture renders"), Fade)) return false;
    CheckBlend(TEXT("Model and texture alphas of one allow depth writes"), *Fade, BannerOpaquePass, BLEND_Opaque);
    CheckBlend(TEXT("An opaque material with the no-depth-test flag stays on its existing path"), *Fade, NoDepthTest, BLEND_Translucent);
    CheckBlend(TEXT("An opaque material with the no-depth-write flag stays on its existing path"), *Fade, NoDepthWrite, BLEND_Translucent);
    Fade->AnimationTimeMs = 500.f;
    Fade->RenderGeometry();
    CheckBlend(TEXT("A partial model alpha restores the original translucent draw"), *Fade, BannerOpaquePass, BLEND_Translucent);
    const auto* Section = Fade->Mesh->GetProcMeshSection(Fade->GetEmitterCount() + Fade->GeometryPasses.IndexOfByKey(BannerOpaquePass));
    TestTrue(TEXT("The rendered vertex alpha keeps the product of colour and texture weight"),
        Section && !Section->ProcVertexBuffer.IsEmpty() &&
        FMath::Abs(int32(Section->ProcVertexBuffer[0].Color.A) - 64) <= 1);
    Fade->AnimationTimeMs = 1000.f;
    Fade->RenderGeometry();
    CheckBlend(TEXT("The same section writes depth again when the fade ends"), *Fade, BannerOpaquePass, BLEND_Opaque);

    const auto Fire = FWowDoodadManager::GetOrParseM2(TEXT("Spells\\Fire_Cast_Hand.m2"), &Mpq);
    const auto* Sprite = MakeEffect(Fire);
    if (!TestTrue(TEXT("Particle-only spells still create their authored emitters"), Sprite &&
        Sprite->GetEmitterCount() == 3 && Sprite->GetGeometryCount() == 0)) return false;
    for (int32 Index = 0; Index < Sprite->GetEmitterCount(); ++Index)
    {
        const auto& SourceEmitter = Fire->ParticleEmitters[Sprite->ActiveEmitters[Index]];
        const EBlendMode Blend = SourceEmitter.BlendMode == 2 ? BLEND_Translucent : BLEND_Additive;
        TestEqual(TEXT("Each particle keeps its existing blend parent"), Sprite->Materials[Index]->GetBlendMode(), Blend);
    }
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowPersistentSpellAlphaKeyTest, "WowUnreal.Gameplay.PersistentSpellAlphaKey",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FWowPersistentSpellAlphaKeyTest::RunTest(const FString&)
{
    FString DataPath;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("Open the local 12340 assets"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath) && Mpq.Initialize(DataPath))) return false;
    const auto Model = FWowDoodadManager::GetOrParseM2(TEXT("Spells\\BlessingofProtection_Base.m2"), &Mpq);
    constexpr int32 KeyPass = 4;
    if (!TestTrue(TEXT("Hand of Protection has its original alpha-key batch"), Model &&
        Model->RenderPasses.IsValidIndex(KeyPass) && Model->RenderPasses[KeyPass].BlendMode == 1)) return false;

    FWowAssetCache Cache;
    auto* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Test world"), World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    ON_SCOPE_EXIT { World->DestroyWorld(false); GEngine->DestroyWorldContext(World); };

    auto* Actor = World->SpawnActor<AActor>();
    if (!TestNotNull(TEXT("Test spell target"), Actor)) return false;
    Actor->SetRootComponent(NewObject<USceneComponent>(Actor));
    Actor->GetRootComponent()->RegisterComponent();
    auto* Effect = NewObject<UWowM2EmitterComponent>(Actor);
    Actor->AddInstanceComponent(Effect);
    Effect->SetupAttachment(Actor->GetRootComponent());
    Effect->ConfigureSpellOpaqueDepth();
    Effect->RegisterComponent();
    if (!TestTrue(TEXT("The real state model initializes"), Effect->Initialize(Model, &Mpq, &Cache, 10.f))) return false;
    const int32 RenderedPass = Effect->GeometryPasses.IndexOfByKey(KeyPass);
    if (!TestTrue(TEXT("The alpha-key batch is rendered"), RenderedPass != INDEX_NONE && Effect->Mesh)) return false;
    const int32 Section = Effect->GetEmitterCount() + RenderedPass;
    auto* Full = Effect->Mesh->GetMaterial(Section);
    auto* FullParent = Full ? Full->GetMaterial() : nullptr;
    if (!TestTrue(TEXT("Full alpha uses the cookable depth-writing 224/255 mask"), FullParent &&
        FullParent->GetFName() == TEXT("M_WowSpellAlphaKey") && Full->GetBlendMode() == BLEND_Masked &&
        FMath::IsNearlyEqual(Full->GetOpacityMaskClipValue(), 224.f / 255.f))) return false;
    int32 AdditivePasses = 0;
    for (int32 Slot = 0; Slot < Effect->GetGeometryCount(); ++Slot)
        if (const auto* Material = Effect->Mesh->GetMaterial(Effect->GetEmitterCount() + Slot))
            AdditivePasses += Material->GetBlendMode() == BLEND_Additive;
    TestEqual(TEXT("All five additive materials survive"), AdditivePasses, 5);

    Effect->StopEmitting();
    Effect->AnimateBones(Effect->StopAgeMs + 80.f);
    Effect->RenderGeometry();
    auto* Fade = Effect->Mesh->GetMaterial(Section);
    auto* FadeParent = Fade ? Fade->GetMaterial() : nullptr;
    float Alpha = 0.f;
    const float Expected = (14090.f / 32767.f) * (1.f - 80.f / 167.f);
    if (!TestTrue(TEXT("Sequence 159 uses the fade parent and the original unquantized texture weight"), FadeParent &&
        FadeParent->GetFName() == TEXT("M_WowSpellAlphaKeyFade") && Fade->GetBlendMode() == BLEND_Translucent &&
        Fade->GetScalarParameterValue(FMaterialParameterInfo(TEXT("ElementAlpha")), Alpha) && FMath::IsNearlyEqual(Alpha, Expected, .002f))) return false;
    TestTrue(TEXT("The alpha-key section remains visible during the fade"), Effect->Mesh->IsMeshSectionVisible(Section));
    Effect->AnimateBones(Effect->StopAgeMs + 167.f);
    Effect->RenderGeometry();
    TestFalse(TEXT("The alpha-key section is hidden when its track reaches zero"), Effect->Mesh->IsMeshSectionVisible(Section));

    if (GUsingNullRHI)
    {
        AddInfo(TEXT("GPU alpha boundary requires a rendering editor run"));
        return true;
    }

    // Sample the cutoff and a white control through the GPU parents used by the aura.
    constexpr uint8 AlphaBytes[] = {223, 224, 225, 255};
    constexpr uint8 GuideGreen[] = {64, 128, 192, 255};
    constexpr int32 TexelCount = UE_ARRAY_COUNT(AlphaBytes);
    constexpr float FadeAlpha = .5f;
    if (!TestNotNull(TEXT("The test world has a render scene"), World->Scene)) return false;
    UTexture2D* Strip = UTexture2D::CreateTransient(TexelCount, 1, PF_B8G8R8A8);
    if (!TestNotNull(TEXT("Synthetic alpha strip"), Strip)) return false;
    auto& Bulk = Strip->GetPlatformData()->Mips[0].BulkData;
    auto* Texels = static_cast<FColor*>(Bulk.Lock(LOCK_READ_WRITE));
    for (int32 Index = 0; Index < TexelCount; ++Index)
        Texels[Index] = FColor(255, GuideGreen[Index], 255, AlphaBytes[Index]);
    Bulk.Unlock();
    Strip->Filter = TF_Nearest;
    Strip->SRGB = true;
    Strip->UpdateResource();

    auto* Quad = NewObject<UProceduralMeshComponent>(Actor);
    Actor->AddInstanceComponent(Quad);
    Quad->SetupAttachment(Actor->GetRootComponent());
    Quad->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Quad->SetCastShadow(false);
    constexpr double QuadDepth = 300.;
    constexpr double QuadHalfWidth = 290.;
    const TArray<FVector> Vertices{{QuadDepth,-QuadHalfWidth,-150}, {QuadDepth,QuadHalfWidth,-150},
        {QuadDepth,QuadHalfWidth,150}, {QuadDepth,-QuadHalfWidth,150}};
    const TArray<FVector2D> UVs{{0,1}, {1,1}, {1,0}, {0,0}};
    const TArray<FColor> Colors{FColor::White, FColor::White, FColor::White, FColor::White};
    Quad->CreateMeshSection(0, Vertices, {0,1,2, 0,2,3}, {}, UVs, Colors, {}, false);
    Quad->RegisterComponent();
    if (!TestTrue(TEXT("The sample quad is registered with a render state"),
        Quad->IsRegistered() && Quad->IsRenderStateCreated())) return false;

    auto* ControlParent = LoadObject<UMaterial>(nullptr, TEXT("/Game/Materials/M_WowM2Opaque.M_WowM2Opaque"));
    if (!TestNotNull(TEXT("Known opaque calibration material"), ControlParent)) return false;
#if WITH_EDITOR
    for (auto* Parent : {ControlParent, FullParent, FadeParent})
    {
        // A newly loaded parent may still be missing permutations even when its
        // pending jobs have finished. Never measure the fallback material.
        Parent->EnsureIsComplete();
        if (!Parent->IsComplete())
            Parent->ForceRecompileForRendering(EMaterialShaderPrecompileMode::Synchronous);
        if (!TestTrue(FString::Printf(TEXT("The capture shader is ready for %s"), *Parent->GetName()), Parent->IsComplete()))
            return false;
    }
#endif
    auto* ControlStrip = UMaterialInstanceDynamic::Create(ControlParent, Quad);
    auto* FullStrip = UMaterialInstanceDynamic::Create(FullParent, Quad);
    auto* FadeStrip = UMaterialInstanceDynamic::Create(FadeParent, Quad);
    ControlStrip->SetTextureParameterValue(TEXT("ParticleTexture"), Strip);
    FullStrip->SetTextureParameterValue(TEXT("ParticleTexture"), Strip);
    FadeStrip->SetTextureParameterValue(TEXT("ParticleTexture"), Strip);
    FadeStrip->SetScalarParameterValue(TEXT("ElementAlpha"), FadeAlpha);

    constexpr int32 Size = 96;
    constexpr double NearPlane = 10.;
    constexpr double FarPlane = 1000.;
    constexpr double HalfFov = UE_DOUBLE_PI / 4.;
    auto* Capture = NewObject<USceneCaptureComponent2D>(Actor);
    Actor->AddInstanceComponent(Capture);
    Capture->SetupAttachment(Actor->GetRootComponent());
    auto* Target = NewObject<UTextureRenderTarget2D>(Capture);
    Target->ClearColor = FLinearColor::Black;
    Target->InitCustomFormat(Size, Size, PF_FloatRGBA, true);
    Target->UpdateResourceImmediate(true);
    Capture->TextureTarget = Target;
    Capture->ProjectionType = ECameraProjectionMode::Perspective;
    Capture->FOVAngle = 90.f;
    Capture->bUseCustomProjectionMatrix = true;
    Capture->CustomProjectionMatrix = FReversedZPerspectiveMatrix(HalfFov, Size, Size, NearPlane, FarPlane);
    Capture->bOverride_CustomNearClippingPlane = true;
    Capture->CustomNearClippingPlane = NearPlane;
    Capture->MaxViewDistanceOverride = FarPlane;
    Capture->bRenderInMainRenderer = false;
    Capture->CaptureSource = SCS_SceneColorHDR;
    Capture->CompositeMode = SCCM_Overwrite;
    Capture->bCaptureEveryFrame = false;
    Capture->bCaptureOnMovement = false;
    Capture->ShowFlags.SetAntiAliasing(false);
    Capture->ShowFlags.SetTemporalAA(false);
    Capture->ShowFlags.SetScreenPercentage(false);
    Capture->ShowFlags.SetTranslucency(true);
    Capture->ShowFlags.SetSeparateTranslucency(false);
    Capture->ShowFlags.SetEyeAdaptation(false);
    Capture->ShowFlags.SetFog(false);
    Capture->ShowFlags.SetBloom(false);
    Capture->ShowFlags.SetMotionBlur(false);
    Capture->PrimitiveRenderMode = ESceneCapturePrimitiveRenderMode::PRM_UseShowOnlyList;
    Capture->RegisterComponent();
    ON_SCOPE_EXIT { Capture->DestroyComponent(); };
    Capture->SetWorldLocationAndRotation(FVector::ZeroVector, FRotator::ZeroRotator);
    Capture->ShowOnlyComponent(Quad);
    auto* Resource = Target->GameThread_GetRenderTargetResource();
    if (!TestTrue(TEXT("The camera is registered and has a render target"), Capture->IsRegistered() && Resource)) return false;

    const auto Sample = [&](UMaterialInstanceDynamic* Material, TArray<FLinearColor>& Pixels)
    {
        Quad->SetMaterial(0, Material);
        // Blend-mode changes recreate the primitive render state before capture.
        World->SendAllEndOfFrameUpdates();
        Capture->CaptureScene();
        FlushRenderingCommands();
        return Resource->ReadLinearColorPixels(Pixels, FReadSurfaceDataFlags(RCM_MinMax)) && Pixels.Num() == Size * Size;
    };
    const auto PixelX = [](int32 Texel)
    {
        const double QuadPixels = QuadHalfWidth * Size / (QuadDepth * FMath::Tan(HalfFov));
        return FMath::FloorToInt((Size - QuadPixels) * .5 + (Texel + .5) * QuadPixels / TexelCount);
    };
    const auto Pixel = [](const TArray<FLinearColor>& Pixels, int32 X) { return Pixels[Size * (Size / 2) + X]; };

    TArray<FLinearColor> ControlPixels;
    if (!TestTrue(TEXT("Read the opaque calibration capture"), Sample(ControlStrip, ControlPixels))) return false;
    const FLinearColor White = Pixel(ControlPixels, PixelX(TexelCount - 1));
    const float Outside = ControlPixels[Size * (Size / 8) + Size / 2].R;
    AddInfo(FString::Printf(TEXT("Alpha key fixture near=%.1f far=%.1f quadDepth=%.1f white=%s outsideR=%.6f"),
        NearPlane, FarPlane, QuadDepth, *White.ToString(), Outside));
    constexpr float Tolerance = .02f;
    bool bCalibrated = TestTrue(TEXT("The capture contains a white card on a black background"),
        FMath::IsFinite(White.R) && White.R > .1f && FMath::Abs(Outside) < Tolerance * White.R);
    const float Reference = FMath::Max(.01f, White.R);
    for (int32 Index = 0; Index < TexelCount; ++Index)
    {
        const int32 X = PixelX(Index);
        const FLinearColor Control = Pixel(ControlPixels, X);
        AddInfo(FString::Printf(TEXT("Alpha key calibration byte=%d pixel=(%d,%d) RGBA=%s"),
            AlphaBytes[Index], X, Size / 2, *Control.ToString()));
        const float ExpectedGreen = FLinearColor::FromSRGBColor(FColor(255, GuideGreen[Index], 255)).G;
        bCalibrated &= TestTrue(FString::Printf(TEXT("Opaque control resolves texture column %d"), Index),
            FMath::IsNearlyEqual(Control.R / Reference, 1.f, Tolerance) &&
            FMath::IsNearlyEqual(Control.G / Reference, ExpectedGreen, Tolerance));
    }
    if (!bCalibrated)
    {
        Capture->CaptureSource = SCS_SceneDepth;
        TArray<FLinearColor> DepthPixels;
        if (Sample(ControlStrip, DepthPixels))
            AddInfo(FString::Printf(TEXT("Alpha key fixture center depth=%.3f cm, expected %.3f cm"),
                Pixel(DepthPixels, Size / 2).R, QuadDepth));
        return false;
    }

    TArray<FLinearColor> FullPixels, FadePixels;
    if (!TestTrue(TEXT("Read both alpha-key GPU captures"), Sample(FullStrip, FullPixels) && Sample(FadeStrip, FadePixels))) return false;
    for (int32 Index = 0; Index < TexelCount; ++Index)
    {
        const int32 Byte = AlphaBytes[Index];
        const int32 X = PixelX(Index);
        const float FullRed = Pixel(FullPixels, X).R;
        const float FadeRed = Pixel(FadePixels, X).R;
        const float FullSignal = FullRed / Reference;
        const float FadeSignal = FadeRed / Reference;
        const bool bSurvives = Byte >= 224;
        const float ExpectedFull = bSurvives ? 1.f : 0.f;
        const float ExpectedFade = bSurvives ? FadeAlpha * Byte / 255.f : 0.f;
        AddInfo(FString::Printf(TEXT("Alpha key byte=%d pixel=(%d,%d) fullR=%.6f fadeR=%.6f fullRelative=%.6f fadeRelative=%.6f expectedFade=%.6f"),
            Byte, X, Size / 2, FullRed, FadeRed, FullSignal, FadeSignal, ExpectedFade));
        TestTrue(FString::Printf(TEXT("Byte %d has the expected coverage at full alpha"), Byte),
            FMath::IsNearlyEqual(FullSignal, ExpectedFull, Tolerance));
        TestTrue(FString::Printf(TEXT("Byte %d has the expected texture-weighted signal at half alpha"), Byte),
            FMath::IsNearlyEqual(FadeSignal, ExpectedFade, Tolerance));
    }
    return true;
}
#endif
