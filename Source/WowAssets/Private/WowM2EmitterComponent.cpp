#include "WowM2EmitterComponent.h"
#include "WowM2AnimInstance.h"
#include "WowRenderSettings.h"
#include "WowRenderPolicy.h"
#include "Formats/M2Types.h"
#include "Formats/BlpParser.h"
#include "Mpq/MpqManager.h"
#include "WowAssetCache.h"
#include "WowTextureFactory.h"
#include "Coord/WowCoordinate.h"
#include "ProceduralMeshComponent.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "GameFramework/PlayerController.h"
#include "Engine/World.h"
#include "Engine/Texture2D.h"
#include "Components/SkeletalMeshComponent.h"
#if UE_BUILD_DEVELOPMENT
#include "Components/SceneCaptureComponent2D.h"
#include "Misc/CommandLine.h"
#include "Misc/DefaultValueHelper.h"
#include "Misc/Parse.h"
#endif

namespace
{
constexpr float FullModelAlpha = .99998999f;
constexpr float MinimumModelAlpha = .0001f;
constexpr uint16 TwoSided = 0x4;
constexpr uint16 NoDepthTest = 0x8;
constexpr uint16 NoDepthWrite = 0x10;
const FName SpellAlphaKeyAlpha(TEXT("ElementAlpha"));

bool IsSupportedSpellAlphaKey(const FM2RenderPass& Pass)
{
    return Pass.BlendMode == 1 && Pass.TextureCount == 1 && Pass.Combiner == 1 && Pass.TexCoord <= 1;
}
}

#if UE_BUILD_DEVELOPMENT
namespace
{
bool SkyOpaqueBase(const FM2RenderPass& Pass, float Alpha)
{
    return Pass.BaseMaterialBlendMode <= 1 && Alpha >= FullModelAlpha;
}
}

void UWowM2EmitterComponent::ConfigureSkyProbe()
{
    bSkyProbe = true;
    PrimaryComponentTick.bStartWithTickEnabled = false;
}

void UWowM2EmitterComponent::PrepareSkyProbe(float Weight, int32 LayerIndex,
    const FRotator& ViewRotation, int32 PhaseMs, USceneCaptureComponent2D& Capture)
{
    if (!bSkyProbe || GeometryPasses.IsEmpty()) return;
    const float NewWeight = FMath::Clamp(Weight, 0.f, 1.f);
    if (!SkyProbeRotation || !SkyProbeRotation->Equals(ViewRotation, .001) || SkyProbeWeight != NewWeight || SkyProbePhaseMs != PhaseMs)
    {
        SkyProbeRotation = ViewRotation;
        SkyProbeWeight = NewWeight;
        SkyProbePhaseMs = PhaseMs;
        SetCaptureView(FVector::ZeroVector, ViewRotation);
        AnimateBones(float(PhaseMs));
        RenderGeometry();
    }

    struct FOrder
    {
        int32 Slot;
        bool OpaqueBase;
        int8 Priority;
        double Depth;
        uint16 MaterialLayer;
        uint16 BlendMode;
    };
    TArray<FOrder, TInlineAllocator<48>> Order;
    for (int32 Slot = 0; Slot < GeometryPasses.Num(); ++Slot)
    {
        if (SkyProbeAlphas[Slot] < .0001f) continue;
        const auto& Pass = Model->RenderPasses[GeometryPasses[Slot]];
        const auto& Section = Model->Submeshes[Pass.SubmeshIndex];
        const FVector Center(Section.SortCenter.Y, Section.SortCenter.X, Section.SortCenter.Z);
        // Both admitted models have header flag 0x10. The stock comparator uses the
        // radial depth of the transformed SKIN sort center for that branch.
        const auto Bone = GetModelBoneTransform(Section.SortCenterBone);
        const double Depth = Bone.TransformPosition(Center * FWowCoordinate::SCALE).SizeSquared();
        Order.Add({Slot, SkyOpaqueBase(Pass, SkyProbeAlphas[Slot]), Pass.PriorityPlane, Depth,
                   Pass.MaterialLayer, Pass.BlendMode});
    }
    Order.StableSort([](const FOrder& A, const FOrder& B)
    {
        if (A.OpaqueBase != B.OpaqueBase) return A.OpaqueBase;
        if (!A.OpaqueBase && A.Priority != B.Priority) return A.Priority < B.Priority;
        if (!A.OpaqueBase && A.Depth != B.Depth) return A.Depth > B.Depth;
        if (A.MaterialLayer != B.MaterialLayer) return A.MaterialLayer < B.MaterialLayer;
        return A.BlendMode < B.BlendMode;
    });
    for (int32 Rank = 0; Rank < Order.Num(); ++Rank)
    {
        auto* Primitive = SectionMeshes[Order[Rank].Slot].Get();
        const int32 Priority = LayerIndex * 64 + Rank;
        if (Primitive->TranslucencySortPriority != Priority) Primitive->SetTranslucentSortPriority(Priority);
        Capture.ShowOnlyComponent(Primitive);
    }
}

namespace
{
struct FWorldEmitterCaptureSettings
{
    int32 PhaseMs;
    int32 Seed;
};

TOptional<FWorldEmitterCaptureSettings> ParseWorldEmitterCapture(const TCHAR* CommandLine)
{
    FString Phase, Seed;
    const bool bHasPhase = FParse::Value(CommandLine, TEXT("WowWorldEmitterPhaseMs="), Phase);
    const bool bHasSeed = FParse::Value(CommandLine, TEXT("WowWorldEmitterSeed="), Seed);
    if (!bHasPhase && !bHasSeed)
        return {};

    FWorldEmitterCaptureSettings Settings{};
    if (!bHasPhase || !bHasSeed || !FDefaultValueHelper::ParseInt(Phase, Settings.PhaseMs) ||
        !FDefaultValueHelper::ParseInt(Seed, Settings.Seed) || Settings.PhaseMs < 0 || Settings.PhaseMs > 60000)
    {
        UE_LOG(LogTemp, Warning, TEXT("WorldEmitterCapture requires -WowWorldEmitterPhaseMs=0..60000 and -WowWorldEmitterSeed=<int32>"));
        return {};
    }

    UE_LOG(LogTemp, Display, TEXT("WorldEmitterCapture phaseMs=%d seed=%d"), Settings.PhaseMs, Settings.Seed);
    return Settings;
}
}

bool UWowM2EmitterComponent::ConfigureWorldEmitterCapture()
{
    static const auto Settings = ParseWorldEmitterCapture(FCommandLine::Get());
    if (Settings.IsSet())
    {
        WorldCapturePhaseMs = Settings->PhaseMs;
        WorldCaptureSeed = Settings->Seed;
    }
    return Settings.IsSet();
}

void UWowM2EmitterComponent::CaptureWorldEmitterPhase()
{
    constexpr int32 StepMs = 16;
    Random.Initialize(WorldCaptureSeed);
    InitializeWorldAnimation(WorldCaptureSeed);
    CapturedEmitterTransform = GetComponentTransform();
    // Billboard bones may query the camera during the simulation. Give the
    // pre-roll a source-relative view so streaming order cannot change it.
    const auto OriginalView = CaptureView;
    CaptureView = CapturedEmitterTransform;
    const int32 TargetMs = WorldCapturePhaseMs.GetValue();
    for (int32 TimeMs = 0; TimeMs < TargetMs;)
    {
        const int32 DeltaMs = FMath::Min(StepMs, TargetMs - TimeMs);
        TimeMs += DeltaMs;
        AnimateBones(float(TimeMs));
        AdvanceParticles(DeltaMs / 1000.f, float(TimeMs));
        UpdateRibbons(DeltaMs / 1000.f, AnimationTimeMs);
    }
    CaptureView = OriginalView;
    AnimateBones(float(TargetMs));
}
#endif

namespace
{
FVector M2Vector(const FVector& V) {return FVector(V.Y,V.X,V.Z)*FWowCoordinate::SCALE;}
// CM2Model applies a quarter turn around +Z in emitter space before the
// authored origin and bone. The origin itself stays in model space.
FVector EmitterVector(const FVector& V) {return M2Vector(FVector(-V.Y,V.X,V.Z));}
UTexture2D* ParticleTexture(const FString& Path,FMpqManager* Mpq,FWowAssetCache* Cache,int32 Wrap=-1,bool LegacyColor=false,bool bUseAuthoredMips=false)
{
    const TCHAR* CacheNamespace = bUseAuthoredMips ? TEXT("sky-model") : TEXT("particle");
    const FString Key=FString::Printf(TEXT("%s:%d:%d:"),CacheNamespace,Wrap,int32(LegacyColor))+Path.ToLower().Replace(TEXT("/"),TEXT("\\"));
    if(auto* Existing=Cache->FindTexture(Key)) return Existing;
    TArray<uint8> Raw; if(!Mpq->ReadFile(Path,Raw)) return nullptr;
    const auto Blp=FBlpParser::Parse(Raw); if(!Blp.bIsValid) return nullptr;
    auto* Texture = FWowTextureFactory::CreateTexture(Blp,
        MakeUniqueObjectName(GetTransientPackage(), UTexture2D::StaticClass(), TEXT("M2ParticleTexture")).ToString(),
        bUseAuthoredMips, !LegacyColor, Wrap);
    if (Texture) Cache->CacheTexture(Key, Texture);
    return Texture;
}
}

UWowM2EmitterComponent::UWowM2EmitterComponent()
{
    PrimaryComponentTick.bCanEverTick=true; PrimaryComponentTick.TickGroup=TG_PostUpdateWork;
}
bool UWowM2EmitterComponent::Initialize(TSharedPtr<const FM2Data> InModel,FMpqManager* Mpq,FWowAssetCache* Cache,float EmitSeconds,
    bool DepthGeometry,bool IncludeModelGeometry,TConstArrayView<int32> PersistentRenderPasses)
{
    if(!InModel || !Mpq || !Cache || !GetOwner() || !GetWorld()) return false;
    Model=MoveTemp(InModel); Random.Initialize(GetUniqueID());
    bPersistentGeometry = !PersistentRenderPasses.IsEmpty();
    const bool bUseModelMaterials = bGlueScene || bPersistentGeometry;
    const bool bUseSpellDepth = bSpellOpaqueDepth && !bUseModelMaterials;
    // The full-screen portal has 87 emitters. It shares the existing 8192-particle
    // login budget, while in-world effects keep their smaller per-model limit.
    const int32 EmitterLimit = bGlueScene ? 128 : 64;
    for(int32 I=0;!bPersistentGeometry && I<FMath::Min(Model->ParticleEmitters.Num(),EmitterLimit);++I)
    {
        const auto& E=Model->ParticleEmitters[I];
        if((E.EmitterType!=1 && E.EmitterType!=2) || !(E.Flags&0x60000) || E.BlendMode<2 || E.BlendMode>4 || !Model->TexturePaths.IsValidIndex(E.Texture)) continue;
        const auto& Path=Model->TexturePaths[E.Texture]; if(Path.IsEmpty()) continue;
        auto* Texture=ParticleTexture(Path,Mpq,Cache,-1,bGlueScene); if(!Texture) continue;
        const TCHAR* MaterialPath=E.BlendMode==2?TEXT("/Game/Materials/M_WowParticleAlpha"):TEXT("/Game/Materials/M_WowParticleAdd");
        auto* Parent=LoadObject<UMaterial>(nullptr,MaterialPath); if(!Parent) continue;
        auto* Material=UMaterialInstanceDynamic::Create(Parent,this); Material->SetTextureParameterValue(TEXT("ParticleTexture"),Texture); Material->SetScalarParameterValue(TEXT("IgnoreAlpha"),E.BlendMode==3?1:0);
        ActiveEmitters.Add(I); Textures.Add(Texture); Materials.Add(Material);
    }
    for(int32 I=0;IncludeModelGeometry && I<Model->RenderPasses.Num();++I)
    {
        if (bPersistentGeometry && !PersistentRenderPasses.Contains(I)) continue;
        const auto& Pass=Model->RenderPasses[I]; if(!Model->TexturePaths.IsValidIndex(Pass.TextureIndex) || !Model->Submeshes.IsValidIndex(Pass.SubmeshIndex)) continue;
        const bool bUseSpellAlphaKey = bUseSpellDepth && IsSupportedSpellAlphaKey(Pass);
        const int32 Wrap = (bUseModelMaterials || bUseSpellAlphaKey) && Model->TextureFlags.IsValidIndex(Pass.TextureIndex)
            ? Model->TextureFlags[Pass.TextureIndex] : -1;
        auto* Texture = ParticleTexture(Model->TexturePaths[Pass.TextureIndex], Mpq, Cache, Wrap, bGlueScene, bSkyProbe || bUseSpellAlphaKey);
        if (!Texture) continue;
        const TCHAR* MaterialPath=bUseModelMaterials?(Pass.BlendMode==0?TEXT("/Game/Materials/M_WowGlueOpaque"):Pass.BlendMode==1?TEXT("/Game/Materials/M_WowGlueMasked"):Pass.BlendMode==3 || Pass.BlendMode==4?TEXT("/Game/Materials/M_WowGlueAdd"):TEXT("/Game/Materials/M_WowGlueAlpha")):
            DepthGeometry && Pass.BlendMode==0?TEXT("/Game/Materials/M_WowM2Opaque"):
            DepthGeometry && Pass.BlendMode==1?TEXT("/Game/Materials/M_WowM2Masked"):
            Pass.BlendMode==3 || Pass.BlendMode==4?TEXT("/Game/Materials/M_WowParticleAdd"):TEXT("/Game/Materials/M_WowParticleAlpha");
        const FString ModelMaterialPath=bUseModelMaterials?FString(MaterialPath)+((Pass.Flags&4)?TEXT("TwoSided"):TEXT(""))+((Pass.Flags&8)?TEXT("NoDepth"):TEXT("")):FString();
        auto* Parent=LoadObject<UMaterial>(nullptr,bUseModelMaterials?*ModelMaterialPath:MaterialPath); if(!Parent) continue;
        auto* Material=UMaterialInstanceDynamic::Create(Parent,this); Material->SetTextureParameterValue(TEXT("ParticleTexture"),Texture); Material->SetScalarParameterValue(TEXT("IgnoreAlpha"),Pass.BlendMode==0 || Pass.BlendMode==3?1:0);
        if(bUseModelMaterials)
        {
            Material->SetScalarParameterValue(TEXT("Combiner"),Pass.Combiner);Material->SetScalarParameterValue(TEXT("SecondCombiner"),Pass.SecondaryCombiner);
            UTexture2D* Second = nullptr;
            if(Pass.TextureCount==2 && Model->TexturePaths.IsValidIndex(Pass.SecondaryTextureIndex))
                Second=ParticleTexture(Model->TexturePaths[Pass.SecondaryTextureIndex],Mpq,Cache,Model->TextureFlags.IsValidIndex(Pass.SecondaryTextureIndex)?Model->TextureFlags[Pass.SecondaryTextureIndex]:3,bGlueScene);
            if (bPersistentGeometry && Pass.TextureCount == 2 && !Second) continue;
            if (Second)
            {
                Material->SetTextureParameterValue(TEXT("SecondTexture"),Second);
                Material->SetScalarParameterValue(TEXT("UseSecond"),1);
                Textures.Add(Second);
            }
        }
        UMaterialInstanceDynamic* SpellDepthMaterial = nullptr;
        bool bSpellAlphaKey = false;
        if (bUseSpellAlphaKey)
        {
            const bool bWritesOpaqueDepth = Pass.BaseMaterialBlendMode <= 1 && !(Pass.Flags & (NoDepthTest | NoDepthWrite));
            const TCHAR* BlendPath = Pass.Flags & NoDepthTest
                ? TEXT("/Game/Materials/M_WowSpellAlphaKeyNoDepth.M_WowSpellAlphaKeyNoDepth")
                : TEXT("/Game/Materials/M_WowSpellAlphaKeyFade.M_WowSpellAlphaKeyFade");
            auto* FadeParent = LoadObject<UMaterial>(nullptr, BlendPath);
            auto* DepthParent = bWritesOpaqueDepth ? LoadObject<UMaterial>(nullptr,
                TEXT("/Game/Materials/M_WowSpellAlphaKey.M_WowSpellAlphaKey")) : nullptr;
            if (FadeParent && (!bWritesOpaqueDepth || DepthParent))
            {
                const float ShowBackfaces = Pass.Flags & TwoSided ? 1.f : 0.f;
                Material = UMaterialInstanceDynamic::Create(FadeParent, this);
                Material->SetTextureParameterValue(TEXT("ParticleTexture"), Texture);
                Material->SetScalarParameterValue(TEXT("ShowBackfaces"), ShowBackfaces);
                Material->SetScalarParameterValue(TEXT("AlwaysBlend"), Pass.BaseMaterialBlendMode > 1 ? 1.f : 0.f);
                if (DepthParent)
                {
                    SpellDepthMaterial = UMaterialInstanceDynamic::Create(DepthParent, this);
                    SpellDepthMaterial->SetTextureParameterValue(TEXT("ParticleTexture"), Texture);
                    SpellDepthMaterial->SetScalarParameterValue(TEXT("ShowBackfaces"), ShowBackfaces);
                }
                bSpellAlphaKey = true;
            }
        }
        else if (bUseSpellDepth && Pass.BlendMode == 0 && Pass.BaseMaterialBlendMode == 0 &&
            !(Pass.Flags & (NoDepthTest | NoDepthWrite)))
        {
            // Keep the spell's unlit colour and texture sampling. Only this
            // pass may switch to depth-writing geometry at full model alpha.
            const TCHAR* DepthPath = Pass.Flags & TwoSided
                ? TEXT("/Game/Materials/M_WowM2Opaque")
                : TEXT("/Game/Materials/M_WowGlueOpaque");
            if (auto* DepthParent = LoadObject<UMaterial>(nullptr, DepthPath))
            {
                SpellDepthMaterial = UMaterialInstanceDynamic::Create(DepthParent, this);
                SpellDepthMaterial->SetTextureParameterValue(TEXT("ParticleTexture"), Texture);
            }
        }
        const bool bAuthoredWinding = bUseModelMaterials || bSpellAlphaKey || (SpellDepthMaterial && !(Pass.Flags & TwoSided));

        // Skin section vertex ranges address the skin lookup, while the parser
        // resolves triangle indices to the M2 vertex array. Build a compact
        // section from those resolved indices, including nonidentity lookups.
        const auto& Section=Model->Submeshes[Pass.SubmeshIndex];
        TArray<int32> Vertices;
        TArray<int32> Triangles;
        TMap<int32,int32> Remap;
        for(int32 Triangle=Section.StartTriangle;Triangle<int32(Section.StartTriangle)+Section.NumTriangles && Triangle+2<Model->Indices.Num();Triangle+=3)
        {
            const int32 A=Model->Indices[Triangle],B=Model->Indices[Triangle+1],C=Model->Indices[Triangle+2];
            if(!Model->Vertices.IsValidIndex(A) || !Model->Vertices.IsValidIndex(B) || !Model->Vertices.IsValidIndex(C)) continue;
            // Original M2 batches cull clockwise source faces. The model
            // coordinate reflection already changes their winding for UE.
            const int32 Corners[]={A,bAuthoredWinding?B:C,bAuthoredWinding?C:B};
            for(const int32 Index:Corners)
            {
                auto* Local=Remap.Find(Index);
                if(!Local) Local=&Remap.Add(Index,Vertices.Add(Index));
                Triangles.Add(*Local);
            }
        }
        if (Triangles.IsEmpty()) continue;
        if (bSkyProbe)
        {
            UMaterialInstanceDynamic* Alpha = nullptr;
            if (Pass.BlendMode == 0)
            {
                const TCHAR* Path = Pass.Flags & 4 ? TEXT("/Game/Materials/M_WowGlueAlphaTwoSided") : TEXT("/Game/Materials/M_WowGlueAlpha");
                auto* AlphaParent = LoadObject<UMaterial>(nullptr, Path);
                if (!AlphaParent) return false;
                Alpha = UMaterialInstanceDynamic::Create(AlphaParent, this);
                Alpha->SetTextureParameterValue(TEXT("ParticleTexture"), Texture);
                Alpha->SetScalarParameterValue(TEXT("Combiner"), 0.f);
            }
            SkyProbeAlphaMaterials.Add(Alpha);
        }
        if (bUseSpellDepth)
        {
            SpellDepthMaterials.Add(SpellDepthMaterial);
            SpellAlphaKeyPasses.Add(bSpellAlphaKey);
        }
        GeometryPasses.Add(I); Textures.Add(Texture); Materials.Add(Material);
        GeometryVertices.Add(MoveTemp(Vertices)); GeometryTriangles.Add(MoveTemp(Triangles));
    }
    for(int32 I=0;!bPersistentGeometry && I<Model->Ribbons.Num();++I)
    {
        const auto& Ribbon=Model->Ribbons[I]; if(!Model->TexturePaths.IsValidIndex(Ribbon.Texture)) continue;
        auto* Texture=ParticleTexture(Model->TexturePaths[Ribbon.Texture],Mpq,Cache); if(!Texture) continue;
        auto* Parent=LoadObject<UMaterial>(nullptr,Ribbon.BlendMode==3 || Ribbon.BlendMode==4?TEXT("/Game/Materials/M_WowParticleAdd"):TEXT("/Game/Materials/M_WowParticleAlpha")); if(!Parent) continue;
        auto* Material=UMaterialInstanceDynamic::Create(Parent,this); Material->SetTextureParameterValue(TEXT("ParticleTexture"),Texture); Material->SetScalarParameterValue(TEXT("IgnoreAlpha"),Ribbon.BlendMode==3?1:0);
        ActiveRibbons.Add(I); Textures.Add(Texture); Materials.Add(Material);
    }
    RibbonNodes.SetNum(ActiveRibbons.Num()); RibbonLastSpawn.Init(-1,ActiveRibbons.Num());
    if(ActiveEmitters.IsEmpty() && GeometryPasses.IsEmpty() && ActiveRibbons.IsEmpty()) return false;
    PerEmitterCapacity=bGlueScene?FMath::Min(512,8192/FMath::Max(1,ActiveEmitters.Num())):FMath::Min(128,512/FMath::Max(1,ActiveEmitters.Num())); Accumulators.Init(0,ActiveEmitters.Num()); if(!bPersistentGeometry) Particles.Reserve(bGlueScene?8192:512);
    Mesh=NewObject<UProceduralMeshComponent>(GetOwner()); GetOwner()->AddInstanceComponent(Mesh); Mesh->SetupAttachment(this);
    Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision); Mesh->SetCastShadow(false); Mesh->SetCanEverAffectNavigation(false); Mesh->RegisterComponent();
    Mesh->SetVisibleInRayTracing(false); Mesh->bAffectDistanceFieldLighting=false; Mesh->bAffectDynamicIndirectLighting=false;
    if(bUseModelMaterials)
    {
        // CM2Scene orders translucent geometry AND emitters by the authored
        // priority plane, then by depth. A single UE primitive sorts all its
        // sections together and loses the model's blend order.
        TMap<int32,UProceduralMeshComponent*> Planes;Planes.Add(0,Mesh);
        const int32 Count=ActiveEmitters.Num()+GeometryPasses.Num()+ActiveRibbons.Num();
        for(int32 S=0;S<Count;++S)
        {
            const int32 Priority=S<ActiveEmitters.Num()?Model->ParticleEmitters[ActiveEmitters[S]].Priority:
                S<ActiveEmitters.Num()+GeometryPasses.Num()?Model->RenderPasses[GeometryPasses[S-ActiveEmitters.Num()]].PriorityPlane:0;
            auto** Existing=Planes.Find(Priority);UProceduralMeshComponent* Draw=!bSkyProbe && Existing?*Existing:nullptr;
            if(!Draw)
            {
                Draw=NewObject<UProceduralMeshComponent>(GetOwner());GetOwner()->AddInstanceComponent(Draw);Draw->SetupAttachment(this);
                Draw->SetCollisionEnabled(ECollisionEnabled::NoCollision);Draw->SetCastShadow(false);Draw->SetCanEverAffectNavigation(false);
                Draw->SetVisibleInRayTracing(false);Draw->bAffectDistanceFieldLighting=false;Draw->bAffectDynamicIndirectLighting=false;
                Draw->TranslucencySortPriority=Priority;
                if (bSkyProbe) Draw->SetVisibleInSceneCaptureOnly(true);
                Draw->RegisterComponent();
                if (!bSkyProbe) Planes.Add(Priority,Draw);
            }
            SectionMeshes.Add(Draw);
        }
    }
    if(GetAttachParent()) AddTickPrerequisiteComponent(GetAttachParent());
    StartedAt=LastAt=FPlatformTime::Seconds(); EmitUntil=StartedAt+FMath::Clamp(EmitSeconds>0?EmitSeconds:60.f,.01f,60.f);
    LoopAnimation=EmitSeconds>OneShotSeconds(*Model)+.1f; Emitting=true;
#if UE_BUILD_DEVELOPMENT
    if (WorldCapturePhaseMs.IsSet()) CaptureWorldEmitterPhase();
    else
#endif
    {
        InitializeWorldAnimation(GetUniqueID());
        AnimateBones(0);
    }
    if (bSkyProbe)
    {
        SetComponentTickEnabled(false);
        SkyProbeAlphas.SetNumZeroed(GeometryPasses.Num());
    }
    Render(); return true;
}
float UWowM2EmitterComponent::OneShotSeconds(const FM2Data& Data)
{
    // Sequence zero is the authored effect clip. Emitter-only models can have
    // no bones/animation sequence, but still carry finite rate/visibility keys.
    float Duration=Data.Animations.Num()?Data.Animations[0].Length/1000.f:0;
    if(Duration<=0) for(const auto& E:Data.ParticleEmitters)
        for(const auto* Track:{&E.RateTrack,&E.VisibilityTrack}) if(Track->GlobalSequence<0 && Track->Sequences.Num() && Track->Sequences[0].Times.Num())
            Duration=FMath::Max(Duration,Track->Sequences[0].Times.Last()/1000.f);
    return FMath::Clamp(Duration>0?Duration:.5f,.05f,30.f);
}
void UWowM2EmitterComponent::StopEmitting()
{
    if(!Emitting) return; Emitting=false; StopAgeMs=float((FPlatformTime::Seconds()-StartedAt)*1000);
}
float UWowM2EmitterComponent::SampleTrack(const FM2ParticleFloatTrack& Track,float Default) const
{
    return Track.Sample(AnimationIndex,Track.GlobalSequence>=0?ModelAgeMs:AnimationTimeMs,Model->GlobalSequenceDurations,Default);
}
namespace
{
template<typename T,typename L> T SampleBone(const TArray<uint32>& Times,const TArray<T>& Values,float Time,const T& Default,L Lerp)
{
    const int32 Count=FMath::Min(Times.Num(),Values.Num()); if(!Count) return Default;
    if(Count==1 || Time<=Times[0]) return Values[0];
    for(int32 I=1;I<Count;++I) if(Time<Times[I]) return Lerp(Values[I-1],Values[I],(Time-Times[I-1])/FMath::Max(1.f,float(Times[I]-Times[I-1])));
    return Values[Count-1];
}
}

void UWowM2EmitterComponent::InitializeWorldAnimation(int32 Seed)
{
    if (!bWorldAnimation) return;
    const auto& Sequences = Model->Animations;
    WorldIdleSequence = Sequences.IndexOfByPredicate([](const auto& Sequence)
    {
        return Sequence.AnimationId == 0 && Sequence.SubAnimationId == 0;
    });
    if (WorldIdleSequence == INDEX_NONE) return;
    // A standalone Idle is not a request to replace the object's active
    // sequence. In particular, flying machines emit during Spawn, not Idle.
    const int32 Next = Sequences[WorldIdleSequence].NextAnimation;
    if (!Sequences.IsValidIndex(Next) || Next == WorldIdleSequence || Sequences[Next].AnimationId != 0)
    {
        WorldIdleSequence = INDEX_NONE;
        return;
    }

    WorldAnimationRandom.Initialize(Seed);
    WorldSequenceStartMs = 0;
    AnimationIndex = SelectWorldIdleVariation(WorldAnimationRandom.RandRange(0, 32767));
}

int32 UWowM2EmitterComponent::SelectWorldIdleVariation(uint32 Roll) const
{
    const auto& Sequences = Model->Animations;
    TArray<int32, TInlineAllocator<8>> Visited;
    // CM2Model::PickRandomSequenceVariation walks source indices. Emitter-only
    // variations may have authored particle keys without any bone tracks.
    for (int32 Index = WorldIdleSequence; Sequences.IsValidIndex(Index) && !Visited.Contains(Index);)
    {
        const auto& Sequence = Sequences[Index];
        if (Sequence.AnimationId != 0) break;
        if (Roll < Sequence.Frequency) return Index;
        Roll -= Sequence.Frequency;
        Visited.Add(Index);
        Index = Sequence.NextAnimation;
    }
    return WorldIdleSequence;
}

float UWowM2EmitterComponent::AdvanceWorldAnimation(float TimeMs)
{
    const auto& Sequences = Model->Animations;
    for (;;)
    {
        const auto& Sequence = Sequences[AnimationIndex];
        const double DurationMs = Sequence.Length;
        const double LocalTimeMs = double(TimeMs) - WorldSequenceStartMs;
        if (!Sequence.Length || (Sequence.Flags & 1)) return float(FMath::Min(LocalTimeMs, DurationMs));
        if (LocalTimeMs < DurationMs) return float(LocalTimeMs);

        // A doodad requests random Idle at creation and again from the head
        // of the chain on completion. Keep the time elapsed after the boundary.
        WorldSequenceStartMs += DurationMs;
        AnimationIndex = SelectWorldIdleVariation(WorldAnimationRandom.RandRange(0, 32767));
    }
}

void UWowM2EmitterComponent::AnimateBones(float TimeMs)
{
    ModelAgeMs=TimeMs; ModelVisible=Emitting;
    const auto& Sequences=Model->Animations;
    if (WorldIdleSequence != INDEX_NONE)
        TimeMs = AdvanceWorldAnimation(TimeMs);
    else
    {
        AnimationIndex=0;
        if(!Emitting && LoopAnimation)
        {
            const int32 Decay=Sequences.IndexOfByPredicate([](const auto& A){return A.AnimationId==159;});
            if(Decay>=0) {AnimationIndex=Decay; TimeMs=FMath::Max(0.f,TimeMs-StopAgeMs); ModelVisible=TimeMs<Sequences[Decay].Length;}
        }
        else if(LoopAnimation && Sequences.Num() && TimeMs>=Sequences[0].Length)
        {
            const int32 Hold=Sequences.IndexOfByPredicate([](const auto& A){return A.AnimationId==158;});
            if(Hold>=0) {TimeMs-=Sequences[0].Length; AnimationIndex=Hold;}
            if(Sequences[AnimationIndex].Length) TimeMs=FMath::Fmod(TimeMs,float(Sequences[AnimationIndex].Length));
        }
    }
    if (bPersistentGeometry || bFollowParentAnimation)
    {
        if (Sequences.Num() && Sequences[0].IsLooping() && Sequences[0].Length)
            TimeMs = FMath::Fmod(TimeMs, float(Sequences[0].Length));
        const auto* SkeletalMesh = Cast<USkeletalMeshComponent>(GetAttachParent());
        const auto* Anim = SkeletalMesh ? Cast<UWowM2AnimInstance>(SkeletalMesh->GetAnimInstance()) : nullptr;
        if (Anim)
        {
            const int32 Id = Anim->GetM2AnimationId();
            const int32 Variation = Anim->GetM2VariationId();
            const int32 Index = Sequences.IndexOfByPredicate([Id, Variation](const auto& Sequence)
            {
                return Sequence.AnimationId == Id && Sequence.SubAnimationId == Variation;
            });
            if (Index != INDEX_NONE)
            {
                AnimationIndex = Index;
                TimeMs = Anim->GetM2Time() * 1000.f;
            }
        }
    }
    AnimationTimeMs=TimeMs; BoneTransforms.SetNum(Model->Bones.Num());
    const auto* Animation=Sequences.IsValidIndex(AnimationIndex)?Model->AnimationTracks.FindByPredicate([&](const auto& A){return A.AnimationId==Sequences[AnimationIndex].AnimationId && A.SubAnimationId==Sequences[AnimationIndex].SubAnimationId;}):nullptr;
    for(int32 I=0;I<Model->Bones.Num();++I)
    {
        const auto& Bone=Model->Bones[I]; FTransform Local=FTransform::Identity;
        if(Animation && Animation->BoneTracks.IsValidIndex(I))
        {
            const auto& Track=Animation->BoneTracks[I]; const auto Lerp=[](const FVector& A,const FVector& B,float T){return FMath::Lerp(A,B,T);};
            const auto TrackTime=[&](int16 G){return (bGlueScene || bPersistentGeometry) && Model->GlobalSequenceDurations.IsValidIndex(G) && Model->GlobalSequenceDurations[G]?FMath::Fmod(ModelAgeMs,float(Model->GlobalSequenceDurations[G])):TimeMs;};
            const FVector Translation=SampleBone(Track.TransTimestamps,Track.TransValues,TrackTime(Track.TranslationGlobal),FVector::ZeroVector,Lerp);
            const FVector Scale=SampleBone(Track.ScaleTimestamps,Track.ScaleValues,TrackTime(Track.ScaleGlobal),FVector::OneVector,Lerp);
            const FQuat R=SampleBone(Track.RotTimestamps,Track.RotValues,TrackTime(Track.RotationGlobal),FQuat::Identity,[](const FQuat& A,const FQuat& B,float T){return FQuat::Slerp(A,B,T).GetNormalized();});
            const FQuat Rotation(-R.Y,-R.X,-R.Z,R.W); const FVector Pivot=M2Vector(Bone.PivotPoint);
            Local=FTransform(Rotation,Pivot+M2Vector(Translation)-Rotation.RotateVector(Pivot*FVector(Scale.Y,Scale.X,Scale.Z)),FVector(Scale.Y,Scale.X,Scale.Z));
        }
        if(Bone.Flags&0x48)
        {
            FVector Camera; FRotator View; if(CaptureView.IsSet() || GetWorld()->GetFirstPlayerController())
            {
                if(CaptureView.IsSet()) {Camera=CaptureView->GetLocation();View=CaptureView->Rotator();}
                else GetWorld()->GetFirstPlayerController()->GetPlayerViewPoint(Camera,View);
                const FVector Pivot=M2Vector(Bone.PivotPoint);
                FVector Direction=GetComponentTransform().InverseTransformPosition(Camera)-Pivot;
                if(Bone.Flags&0x40) Direction.Z=0;
                if(!Direction.IsNearlyZero())
                {
                    const FQuat Rotation=FRotationMatrix::MakeFromYZ(Direction.GetSafeNormal(),FVector::UpVector).ToQuat();
                    const FVector Center=Local.TransformPosition(Pivot);
                    Local.SetRotation(Rotation); Local.SetTranslation(Center-Rotation.RotateVector(Pivot*Local.GetScale3D()));
                }
            }
        }
        BoneTransforms[I]=Bone.ParentBone>=0 && Bone.ParentBone<I?Local*BoneTransforms[Bone.ParentBone]:Local;
    }
}
void UWowM2EmitterComponent::RenderGeometry()
{
    const bool bUseModelMaterials = bGlueScene || bPersistentGeometry;
    const auto& Durations=Model->GlobalSequenceDurations;
    const auto SampleTime=[this](int16 GlobalSequence){return GlobalSequence>=0?ModelAgeMs:AnimationTimeMs;};
    const auto TextureMatrix=[&](int16 Index)
    {
        if (!Model->TextureTransforms.IsValidIndex(Index)) return FTransform::Identity;
        const auto& Track=Model->TextureTransforms[Index];
        const FVector Translation(Track.Translation.Sample(SampleTime(Track.Translation.GlobalSequence),Durations,FVector3f::ZeroVector,AnimationIndex));
        const FVector Scale(Track.Scale.Sample(SampleTime(Track.Scale.GlobalSequence),Durations,FVector3f(1),AnimationIndex));
        const FQuat Rotation(Track.Rotation.Sample(SampleTime(Track.Rotation.GlobalSequence),Durations,FQuat4f::Identity,AnimationIndex).GetNormalized());
        const FVector Center(.5,.5,0);
        const FVector Offset=Center-Rotation.RotateVector(Center*Scale)+Translation;
        return FTransform(Rotation,Offset,Scale);
    };
    for(int32 S=0;S<GeometryPasses.Num();++S)
    {
        const int32 MaterialSlot=ActiveEmitters.Num()+S;
        auto* Draw=SectionMeshes.IsValidIndex(MaterialSlot)?SectionMeshes[MaterialSlot].Get():Mesh.Get();
        const int32 Section=bSkyProbe?0:MaterialSlot;
        if(!ModelVisible){Draw->SetMeshSectionVisible(Section,false);continue;}
        const auto& Pass=Model->RenderPasses[GeometryPasses[S]];
        FLinearColor Color=FLinearColor::White;
        if(Model->Colors.IsValidIndex(Pass.ColorIndex))
        {
            const auto& C=Model->Colors[Pass.ColorIndex];const auto RGB=C.Color.Sample(C.Color.GlobalSequence>=0?ModelAgeMs:AnimationTimeMs,Durations,FVector3f(1),AnimationIndex);
            Color=FLinearColor(RGB.X,RGB.Y,RGB.Z,SampleTrack(C.Alpha,1));
        }
        if(Model->TextureWeights.IsValidIndex(Pass.AlphaIndex)) Color.A*=SampleTrack(Model->TextureWeights[Pass.AlphaIndex],1);
        if (bSkyProbe)
        {
            Color.A *= SkyProbeWeight;
            SkyProbeAlphas[S] = Color.A;
        }
        const bool bSpellAlphaKey = SpellAlphaKeyPasses.IsValidIndex(S) && SpellAlphaKeyPasses[S];
        auto* Material = Materials[MaterialSlot].Get();
        if (SpellDepthMaterials.IsValidIndex(S) && SpellDepthMaterials[S] && Color.A >= FullModelAlpha)
            Material = SpellDepthMaterials[S].Get();
        else if (bSpellAlphaKey && Color.A >= MinimumModelAlpha)
            Material->SetScalarParameterValue(SpellAlphaKeyAlpha, Color.A);
        if (bSkyProbe && SkyProbeAlphaMaterials[S] && Color.A < FullModelAlpha)
            Material = SkyProbeAlphaMaterials[S].Get();
        if ((bPersistentGeometry || bSpellAlphaKey) && Color.A < MinimumModelAlpha)
        {
            if (Draw->IsMeshSectionVisible(Section)) Draw->SetMeshSectionVisible(Section,false);
            continue;
        }
        const FTransform PrimaryUV=TextureMatrix(Pass.TransformIndex);
        const FTransform SecondaryUV=bUseModelMaterials && Pass.TextureCount==2
            ?TextureMatrix(Pass.SecondaryTransformIndex):FTransform::Identity;
        TArray<FVector> Positions,Normals;TArray<FVector2D> UV,UV1,EmptyUV;TArray<FLinearColor> Colors;TArray<FProcMeshTangent> Tangents;
        for(const int32 I:GeometryVertices[S])
        {
            const auto& Vertex=Model->Vertices[I];const FVector Position=M2Vector(Vertex.Position),Normal(Vertex.Normal.Y,Vertex.Normal.X,Vertex.Normal.Z);
            FVector Skinned=FVector::ZeroVector,SkinnedNormal=FVector::ZeroVector;float Weight=0;
            for(int32 J=0;J<4;++J) if(Vertex.BoneWeights[J] && BoneTransforms.IsValidIndex(Vertex.BoneIndices[J]))
            {
                const float W=Vertex.BoneWeights[J]/255.f;const auto& Bone=BoneTransforms[Vertex.BoneIndices[J]];
                Skinned+=Bone.TransformPosition(Position)*W;SkinnedNormal+=Bone.TransformVectorNoScale(Normal)*W;Weight+=W;
            }
            const FVector P=Weight>0?Skinned/Weight:Position,N=Weight>0?SkinnedNormal.GetSafeNormal():Normal;
            Positions.Add(P);Normals.Add(bUseModelMaterials?N:Normal);
            auto TexCoord=[&](uint16 Coord,const FTransform& Matrix)
            {
                FVector2D Tex=Coord==1?Vertex.TexCoord2:Vertex.TexCoord;
                if(bGlueScene && Coord>2 && CaptureView.IsSet())
                {
                    const FVector Eye=GetComponentTransform().InverseTransformPosition(CaptureView->GetLocation());
                    const FVector V=(Eye-P).GetSafeNormal(),R=2*FVector::DotProduct(N,V)*N-V;
                    const FVector Right=CaptureView->GetRotation().GetRightVector(),Up=CaptureView->GetRotation().GetUpVector(),Forward=CaptureView->GetRotation().GetForwardVector();
                    const float X=FVector::DotProduct(R,Right),Y=FVector::DotProduct(R,Up),Z=FVector::DotProduct(R,Forward);
                    const float D=2*FMath::Sqrt(X*X+Y*Y+(Z+1)*(Z+1));Tex=FVector2D(.5f+X/FMath::Max(.001f,D),.5f-Y/FMath::Max(.001f,D));
                }
                const FVector Value=Matrix.TransformPosition(FVector(Tex.X,Tex.Y,0));
                return FVector2D(Value.X,Value.Y);
            };
            UV.Add(TexCoord(bUseModelMaterials || bSpellAlphaKey ? Pass.TexCoord : 0, PrimaryUV));
            if(bUseModelMaterials && Pass.TextureCount==2) UV1.Add(TexCoord(Pass.SecondaryTexCoord,SecondaryUV));
            FLinearColor C=Color;
            if(bGlueScene && !(Pass.Flags&1))
            {
                const auto Lit = GlueLighting.Shade(P, N);
                C.R *= Lit.R;
                C.G *= Lit.G;
                C.B *= Lit.B;
            }
            Colors.Add(C);
        }
        const auto* ExistingSection=Draw->GetProcMeshSection(Section);
        if(ExistingSection && !ExistingSection->ProcIndexBuffer.IsEmpty())
        {
            Draw->UpdateMeshSection_LinearColor(Section,Positions,Normals,UV,UV1,EmptyUV,EmptyUV,Colors,Tangents,false);
            if (!Draw->IsMeshSectionVisible(Section)) Draw->SetMeshSectionVisible(Section,true);
        }
        else
        {
            Draw->CreateMeshSection_LinearColor(Section,Positions,GeometryTriangles[S],Normals,UV,UV1,EmptyUV,EmptyUV,Colors,Tangents,false,false);
        }
        if (Draw->GetMaterial(Section) != Material) Draw->SetMaterial(Section, Material);
    }
}
void UWowM2EmitterComponent::UpdateRibbons(float Delta,float TimeMs)
{
    for(int32 I=0;I<ActiveRibbons.Num();++I)
    {
        const auto& R=Model->Ribbons[ActiveRibbons[I]]; auto& Nodes=RibbonNodes[I];
        for(auto& Node:Nodes) {Node.Age+=Delta; Node.Position.Z-=R.Gravity*FWowCoordinate::SCALE*Node.Age*Delta;}
        Nodes.RemoveAll([&](const auto& Node){return Node.Age>=R.EdgeLifetime;});
        if(!Emitting || SampleTrack(R.Visibility,1)<=0 || TimeMs-RibbonLastSpawn[I]<1000.f/R.EdgesPerSecond) continue;
        RibbonLastSpawn[I]=TimeMs;
        const auto Bone=BoneTransforms.IsValidIndex(R.Bone)?BoneTransforms[R.Bone]:FTransform::Identity;
        const auto Transform=GetComponentTransform();
        FRibbonNode Node; Node.Position=Transform.TransformPosition(Bone.TransformPosition(M2Vector(R.Position))); Node.Up=Transform.TransformVector(Bone.TransformVector(FVector::UpVector));
        if(Nodes.Num()>=64) Nodes.RemoveAt(0,1,EAllowShrinking::No); Nodes.Add(Node);
    }
}
void UWowM2EmitterComponent::RenderRibbons()
{
    FTransform SimulationTransform = GetComponentTransform();
#if UE_BUILD_DEVELOPMENT
    if (WorldCapturePhaseMs.IsSet()) SimulationTransform = CapturedEmitterTransform;
#endif
    for(int32 I=0;I<ActiveRibbons.Num();++I)
    {
        const int32 Section=ActiveEmitters.Num()+GeometryPasses.Num()+I; const auto& R=Model->Ribbons[ActiveRibbons[I]];
        const auto& Nodes=RibbonNodes[I]; const auto& Durations=Model->GlobalSequenceDurations;
        const auto RGB=R.Color.Sample(R.Color.GlobalSequence>=0?ModelAgeMs:AnimationTimeMs,Durations,FVector3f(1),AnimationIndex); const FLinearColor Color(RGB.X,RGB.Y,RGB.Z,SampleTrack(R.Alpha,1));
        const float Above=SampleTrack(R.Above,.1f)*FWowCoordinate::SCALE,Below=SampleTrack(R.Below,.1f)*FWowCoordinate::SCALE;
        const int32 Rows=FMath::Max(1,int32(R.Rows)),Cols=FMath::Max(1,int32(R.Cols)),Cell=FMath::Max(0,FMath::FloorToInt(SampleTrack(R.Slot)))%(Rows*Cols);
        TArray<FVector> Positions,Normals; TArray<FVector2D> UV; TArray<FLinearColor> Colors; TArray<FProcMeshTangent> Tangents;
        Positions.SetNumZeroed(128); Normals.Init(FVector::UpVector,128); UV.SetNumZeroed(128); Colors.Init(FLinearColor::Transparent,128);
        for(int32 N=0;N<Nodes.Num();++N)
        {
            const auto& Node=Nodes[N];
            Positions[N*2]=SimulationTransform.InverseTransformPosition(Node.Position+Node.Up*Above); Positions[N*2+1]=SimulationTransform.InverseTransformPosition(Node.Position-Node.Up*Below);
            const float U=(Cell%Cols+FMath::Clamp(Node.Age/R.EdgeLifetime,0.f,1.f))/Cols;
            UV[N*2]=FVector2D(U,float(Cell/Cols)/Rows); UV[N*2+1]=FVector2D(U,float(Cell/Cols+1)/Rows); Colors[N*2]=Colors[N*2+1]=Color;
        }
        if(Mesh->GetProcMeshSection(Section)) Mesh->UpdateMeshSection_LinearColor(Section,Positions,Normals,UV,Colors,Tangents,false);
        else
        {
            TArray<int32> Indices; for(int32 N=0;N<63;++N) {const int32 V=N*2; Indices.Append({V,V+1,V+2,V+2,V+1,V+3});}
            Mesh->CreateMeshSection_LinearColor(Section,Positions,Indices,Normals,UV,Colors,Tangents,false,false); Mesh->SetMaterial(Section,Materials[Section]);
        }
    }
}
void UWowM2EmitterComponent::Emit(int32 Index,float TimeMs)
{
    const auto& E=Model->ParticleEmitters[ActiveEmitters[Index]]; const auto& Global=Model->GlobalSequenceDurations;
    const float Width=SampleTrack(E.WidthTrack),Length=SampleTrack(E.LengthTrack);
    FVector Position(Random.FRandRange(-.5f,.5f)*Width,Random.FRandRange(-.5f,.5f)*Length,0);
    const float Speed=SampleTrack(E.SpeedTrack)*(1+Random.FRandRange(-1.f,1.f)*SampleTrack(E.VariationTrack));
    const float Lat=Random.FRandRange(-1.f,1.f)*SampleTrack(E.LatitudeTrack),Lon=Random.FRandRange(-1.f,1.f)*SampleTrack(E.LongitudeTrack);
    const float Z=SampleTrack(E.ZSourceTrack);
    FVector Direction(FMath::Cos(Lon)*FMath::Sin(Lat),FMath::Sin(Lon)*FMath::Sin(Lat),FMath::Cos(Lat));
    if(E.EmitterType==2)
    {
        Direction=FVector(FMath::Cos(Lon)*FMath::Cos(Lat),FMath::Sin(Lon)*FMath::Cos(Lat),FMath::Sin(Lat));
        Position=Direction*FMath::Lerp(Width,Length,Random.FRand());
        if(E.Flags&0x100) Direction=FVector::UpVector;
    }
    if(Z!=0) Direction=FVector(Position.X,Position.Y,Position.Z-Z).GetSafeNormal();
    const FVector Velocity=Direction*Speed;
    FParticle P; P.Emitter=Index; P.Local=(E.Flags&0x10)!=0;
    P.Position=M2Vector(E.Position)+EmitterVector(Position);
    P.Velocity=EmitterVector(Velocity);
    if(!P.Local && BoneTransforms.IsValidIndex(E.Bone)) {P.Position=BoneTransforms[E.Bone].TransformPosition(P.Position); P.Velocity=BoneTransforms[E.Bone].TransformVector(P.Velocity);}
    if(!P.Local) {P.Position=GetComponentTransform().TransformPosition(P.Position); P.Velocity=GetComponentTransform().TransformVector(P.Velocity);}
    P.Life=FMath::Clamp(SampleTrack(E.LifeTrack,1)+Random.FRandRange(-1.f,1.f)*E.LifeVariation,.001f,10.f);
    P.ScaleSeed=FVector2f(Random.FRandRange(-1.f,1.f),Random.FRandRange(-1.f,1.f));
    P.Spin=E.InitialSpin+Random.FRandRange(-1.f,1.f)*E.InitialSpinVariation; P.SpinRate=E.Spin+Random.FRandRange(-1.f,1.f)*E.SpinVariation;
    const int32 Cells=FMath::Clamp(int32(E.Rows),1,256)*FMath::Clamp(int32(E.Cols),1,256); if(E.Flags&0x10000) P.Cell=Random.RandRange(0,Cells-1);
    Particles.Add(P);
}
void UWowM2EmitterComponent::TickComponent(float Delta,ELevelTick Type,FActorComponentTickFunction* Function)
{
    Super::TickComponent(Delta,Type,Function); if(!Model || !Mesh) return;
#if UE_BUILD_DEVELOPMENT
    if (WorldCapturePhaseMs.IsSet())
    {
        AnimateBones(float(WorldCapturePhaseMs.GetValue()));
        Render();
        return;
    }
#endif
    const double Now=FPlatformTime::Seconds(); const float Elapsed=FMath::Max(0.f,float(Now-LastAt)),TimeMs=float((Now-StartedAt)*1000); LastAt=Now;
    // Login scenes own their renderer until EndPlay, even after a long pause between frames.
    if(!bGlueScene && !bPersistentGeometry && Emitting && Now>=EmitUntil) StopEmitting();
    AnimateBones(TimeMs);
    AdvanceParticles(Elapsed,TimeMs);
    UpdateRibbons(Elapsed,AnimationTimeMs);
    Render(); if(!Emitting && !ModelVisible && Particles.IsEmpty() && !RibbonNodes.ContainsByPredicate([](const auto& Nodes){return !Nodes.IsEmpty();})) DestroyComponent();
}
void UWowM2EmitterComponent::AdvanceParticles(float Elapsed,float TimeMs)
{
    const float Step=FMath::Min(Elapsed,.1f);
    const auto* Settings=GetWorld()->GetSubsystem<UWowRenderSettings>();
    const float Density=!bGlueScene && Settings?Settings->GetParticleDensity():1.f;
    TArray<int32> Counts; Counts.Init(0,ActiveEmitters.Num());
    for(int32 I=Particles.Num()-1;I>=0;--I)
    {
        auto& P=Particles[I]; P.Age+=Elapsed;
        if(P.Age>=P.Life) {Particles.RemoveAtSwap(I,1,EAllowShrinking::No); continue;}
        const auto& E=Model->ParticleEmitters[ActiveEmitters[P.Emitter]];
        const float Gravity=SampleTrack(E.GravityTrack);
        P.Velocity.Z-=Gravity*FWowCoordinate::SCALE*Step; P.Velocity*=FMath::Exp(-FMath::Max(0.f,E.Drag)*Step); P.Position+=P.Velocity*Step; ++Counts[P.Emitter];
    }
    if(Emitting) for(int32 I=0;I<ActiveEmitters.Num();++I)
    {
        const auto& E=Model->ParticleEmitters[ActiveEmitters[I]];
        if(SampleTrack(E.VisibilityTrack,1)<=0) continue;
        const int32 Count=WowRenderPolicy::EmitCount(Accumulators[I],SampleTrack(E.RateTrack),Step,Density,PerEmitterCapacity-Counts[I]);
        for(int32 N=0;N<Count;++N) Emit(I,TimeMs);
    }
}
void UWowM2EmitterComponent::Render()
{
    if(!Mesh || !Model) return;
    const double Began=FPlatformTime::Seconds();
    FVector Camera=FVector::ZeroVector; FRotator View=FRotator::ZeroRotator; if(auto* PC=GetWorld()->GetFirstPlayerController()) PC->GetPlayerViewPoint(Camera,View);
    if(CaptureView.IsSet()) {Camera=CaptureView->GetLocation();View=CaptureView->Rotator();}
    const FRotationMatrix ViewBasis(View);
    const FVector Right=ViewBasis.GetUnitAxis(EAxis::Y),Up=ViewBasis.GetUnitAxis(EAxis::Z);
    const FVector Forward=ViewBasis.GetUnitAxis(EAxis::X);
    const FTransform Transform=GetComponentTransform();
    FTransform SimulationToWorld = FTransform::Identity;
#if UE_BUILD_DEVELOPMENT
    if (WorldCapturePhaseMs.IsSet()) SimulationToWorld = CapturedEmitterTransform.Inverse() * Transform;
#endif
    for(int32 S=0;S<ActiveEmitters.Num();++S)
    {
        auto* Draw=SectionMeshes.IsValidIndex(S)?SectionMeshes[S].Get():Mesh.Get();
        const auto& E=Model->ParticleEmitters[ActiveEmitters[S]]; const int32 Rows=FMath::Clamp(int32(E.Rows),1,256),Cols=FMath::Clamp(int32(E.Cols),1,256);
        TArray<FVector> Vertices,Normals; TArray<FVector2D> UV; TArray<FLinearColor> Colors; TArray<FProcMeshTangent> Tangents;
        Vertices.SetNumZeroed(PerEmitterCapacity*8); Normals.Init(FVector::UpVector,Vertices.Num()); UV.SetNumZeroed(Vertices.Num()); Colors.Init(FLinearColor::Transparent,Vertices.Num());
        const FTransform Bone=BoneTransforms.IsValidIndex(E.Bone)?BoneTransforms[E.Bone]:FTransform::Identity;
        // Only flagged sprites inherit the length of the transformed emitter X axis
        // (model Y, i.e. UE X). Other sizes are already given in world yards.
        const double SizeScale = FWowCoordinate::SCALE * ((E.Flags & 0x20)
            ? Transform.TransformVector(Bone.TransformVector(FVector::ForwardVector)).Size() : 1.0);
        struct FDrawParticle { int32 Index; FVector Center; double Depth; };
        TArray<FDrawParticle, TInlineAllocator<128>> DrawParticles;
        for (int32 Index = 0; Index < Particles.Num(); ++Index)
        {
            const auto& P = Particles[Index];
            if (P.Emitter != S) continue;
            const FVector Center = P.Local ? Transform.TransformPosition(Bone.TransformPosition(P.Position)) : SimulationToWorld.TransformPosition(P.Position);
            DrawParticles.Add({Index, Center, FVector::DotProduct(Center - Camera, Forward)});
        }
        // CM2Model maps the authored 0x2 bit to depth sorting in
        // CParticleEmitter2::BuildParticleVertices. Keep the simulation order.
        if (E.Flags & 0x2)
            DrawParticles.StableSort([](const FDrawParticle& A, const FDrawParticle& B) { return A.Depth > B.Depth; });
        const int32 SlotCount = FMath::Min(DrawParticles.Num(), PerEmitterCapacity);
        for (int32 Slot = 0; Slot < SlotCount; ++Slot)
        {
            const auto& DrawParticle = DrawParticles[Slot];
            const auto& P = Particles[DrawParticle.Index];
            const FVector& Center = DrawParticle.Center;
            const float Age=FMath::Clamp(P.Age/P.Life,0.f,1.f); const FVector3f RGB=E.ColorCurve.Sample(Age,FVector3f(1));
            const float Alpha = E.AlphaCurve.Sample(Age, 1.f) * DisplayOpacity;
            const auto Scale=E.ScaleCurve.Sample(Age,FVector2f(1)); const FVector2f Size(Scale.X*(1+P.ScaleSeed.X*E.ScaleVariance.X),Scale.Y*(1+P.ScaleSeed.Y*E.ScaleVariance.Y));
            const float Angle=P.Spin+P.Age*P.SpinRate,Cos=FMath::Cos(Angle),Sin=FMath::Sin(Angle);
            const FVector X=Right*Cos+Up*Sin,Y=Up*Cos-Right*Sin;
            const float Corners[4][2]={{-1,1},{-1,-1},{1,1},{1,-1}};
            for(int32 Kind=0;Kind<2;++Kind)
            {
                if(!(E.Flags&(Kind==0?0x20000:0x40000))) continue;
                const int32 Cell=(P.Cell+FMath::Max(0,FMath::FloorToInt((Kind==0?E.HeadCellCurve:E.TailCellCurve).Sample(Age,0.f))))%(Rows*Cols);
                const FVector Velocity=P.Local?Transform.TransformVector(Bone.TransformVector(P.Velocity)):SimulationToWorld.TransformVector(P.Velocity);
                const FVector Tail=-Velocity*FMath::Min(P.Age,FMath::Max(0.f,E.TailLengthUnits));
                FVector Side=FVector::CrossProduct(Tail,(Camera-Center).GetSafeNormal()).GetSafeNormal(); if(Side.IsNearlyZero()) Side=Right;
                for(int32 V=0;V<4;++V)
                {
                    const int32 Index=Slot*8+Kind*4+V;
                    const FVector World=Kind==0?Center+X*(Corners[V][0]*Size.X*SizeScale)+Y*(Corners[V][1]*Size.Y*SizeScale):Center+(V%2?Tail:FVector::ZeroVector)+Side*(Corners[V][0]*Size.X*SizeScale);
                    Vertices[Index]=Transform.InverseTransformPosition(World);
                    UV[Index]=FVector2D((Cell%Cols+(V>=2?1:0))/float(Cols),(Cell/Cols+(V%2?1:0))/float(Rows)); Colors[Index]=FLinearColor(RGB.X,RGB.Y,RGB.Z,Alpha);
                }
            }
        }
        if(Draw->GetProcMeshSection(S)) Draw->UpdateMeshSection_LinearColor(S,Vertices,Normals,UV,Colors,Tangents,false);
        else
        {
            TArray<int32> Indices; for(int32 I=0;I<PerEmitterCapacity*2;++I) {const int32 V=I*4; Indices.Append({V,V+1,V+2,V+2,V+1,V+3});}
            Draw->CreateMeshSection_LinearColor(S,Vertices,Indices,Normals,UV,Colors,Tangents,false,false); Draw->SetMaterial(S,Materials[S]);
        }
    }
    RenderGeometry(); RenderRibbons();
    RenderMilliseconds=(FPlatformTime::Seconds()-Began)*1000;
}
void UWowM2EmitterComponent::OnComponentDestroyed(bool Hierarchy)
{
    TSet<UProceduralMeshComponent*> Retired;
    for(auto& Draw:SectionMeshes) if(IsValid(Draw) && Draw!=Mesh && !Retired.Contains(Draw))
    {
        Retired.Add(Draw);
        if (bSkyProbe && GetOwner()) GetOwner()->RemoveInstanceComponent(Draw);
        Draw->DestroyComponent();
    }
    SectionMeshes.Reset();
    if (IsValid(Mesh))
    {
        if (bSkyProbe && GetOwner()) GetOwner()->RemoveInstanceComponent(Mesh);
        Mesh->DestroyComponent();
    }
    Mesh=nullptr;
    Super::OnComponentDestroyed(Hierarchy);
}
