#include "WowM2LightSubsystem.h"
#include "WowM2Lighting.h"
#include "WowWmoLighting.h"
#include "WowRenderSettings.h"
#include "WowDoodadManager.h"
#include "WowDoodadMaterials.h"
#include "WowM2EmitterComponent.h"
#include "Coord/WowCoordinate.h"
#include "WowWorldCollision.h"
#include "Formats/M2Parser.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "GameFramework/Actor.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "Engine/World.h"
#include "Mpq/MpqManager.h"
#include "HAL/IConsoleManager.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

DEFINE_LOG_CATEGORY_STATIC(LogM2Lights,Log,All);
namespace
{
constexpr int32 LightBudget=32, WmoEmitterBudget=16;
// Visual distance follows the authored size band. Local effects keep their separate budget and range.
constexpr float DrawDistance=15000, GameObjectEmitterDistance=5000;

struct FWmoPlacementVisibility
{
    FVector Center;
    int32 Level;
};

FWmoPlacementVisibility GetWmoPlacementVisibility(const FBox& LocalBounds, const FTransform& Transform)
{
    if (!LocalBounds.IsValid) return {Transform.GetLocation(), 0};
    const FBox Bounds = LocalBounds.TransformBy(Transform);
    return {Bounds.GetCenter(), WowRenderPolicy::DoodadFadeLevel(Bounds.GetSize().GetMax() / FWowCoordinate::SCALE)};
}

bool IsWmoPlacementInRange(const FVector& Focus, const FTransform& Transform, const FWmoPlacementVisibility& Visibility,
    float Detail, bool bHasSpatialEffects)
{
    const double VisualRange = WowRenderPolicy::DoodadCullDistanceCm(Visibility.Level, Detail);
    return FVector::DistSquared(Focus, Visibility.Center) < FMath::Square(VisualRange) ||
        (bHasSpatialEffects && FVector::DistSquared(Focus, Transform.GetLocation()) < FMath::Square(double(DrawDistance)));
}

void ApplyWmoVisualDistance(UStaticMeshComponent& Component, UWowRenderSettings* Settings, int32 Level)
{
    if (Settings)
    {
        Settings->RegisterDoodad(&Component, Level);
        return;
    }
    const float Distance = WowRenderPolicy::DoodadCullDistanceCm(Level, 1.f);
    if (auto* Instances = Cast<UInstancedStaticMeshComponent>(&Component))
        Instances->SetCullDistances(0, FMath::RoundToInt(Distance));
    else
        Component.SetCullDistance(Distance);
}
}
static FIntPoint Cell(const FVector& P) {return FIntPoint(FMath::FloorToInt(P.X/DrawDistance),FMath::FloorToInt(P.Y/DrawDistance));}
static TAutoConsoleVariable<int32> CVarM2Lights(TEXT("wow.M2Lights.Enabled"),1,TEXT("Render authored M2 point lights"));

uint32 UWowM2LightSubsystem::RegisterModel(USceneComponent* Anchor,TSharedPtr<const FM2Data> Model,const FTransform& Local)
{
    if(!IsValid(Anchor) || !Model || Model->Lights.IsEmpty()) return 0;
    const uint32 Id=NextId++; FSource S; S.Anchor=Anchor; S.Model=MoveTemp(Model); S.Local=Local; S.Started=GetWorld()->GetTimeSeconds();
    Sources.Add(Id,MoveTemp(S)); SelectionTimer=0; return Id;
}
void UWowM2LightSubsystem::RegisterWorldEmitters(USceneComponent* Anchor,TSharedPtr<const FM2Data> Model,const FString& Path,
    FMpqManager* Mpq,FWowAssetCache* Cache)
{
    if(!IsValid(Anchor) || !Model || Model->ParticleEmitters.IsEmpty() || !Mpq || !Cache) return;
    FPending Placement;
    Placement.Anchor=Anchor; Placement.Path=Path; Placement.Local=FTransform::Identity;
    Placement.Position=Anchor->GetComponentLocation(); Placement.Mpq=Mpq; Placement.Cache=Cache;
    WmoEmitters.Add({MoveTemp(Placement),MoveTemp(Model),Anchor});
    SelectionTimer=0;
}
void UWowM2LightSubsystem::QueueWmoModel(USceneComponent* Anchor,const FString& Path,const FTransform& Local,FMpqManager* Mpq,FWowAssetCache* Cache,TSharedPtr<FWowWmoPropLight> PropLight)
{
    const FString Key=Path.ToLower().Replace(TEXT("/"),TEXT("\\"));
    if(!IsValid(Anchor) || !Mpq || !Cache || Key.IsEmpty()) return;
    FPending P; P.Anchor=Anchor; P.Path=Key; P.Local=Local; P.Mpq=Mpq; P.Cache=Cache;
    P.PropLight=MoveTemp(PropLight);
    P.Position=Anchor->GetComponentTransform().TransformPosition(Local.GetLocation());
    Pending.FindOrAdd(Cell(P.Position)).Add(MoveTemp(P)); ++PendingCount;
    bHasPendingMiss = false;
}
void UWowM2LightSubsystem::RemoveModel(uint32 Id)
{
    Sources.Remove(Id);
    for(auto It=Active.CreateIterator();It;++It) if(It.Value().Source==Id)
        {if(It.Value().Light.IsValid()) It.Value().Light->DestroyComponent(); It.RemoveCurrent();}
}

static void TagWmoPropForTramProbe(UStaticMeshComponent& Component, const FString& ModelPath)
{
    static const bool bCaptureSource = FParse::Param(FCommandLine::Get(), TEXT("wowtramminimapprobe"));
    if (bCaptureSource) Component.ComponentTags.Add(FName(*FString::Printf(TEXT("WowM2Source:%s"), *ModelPath)));
}

bool UWowM2LightSubsystem::CanReusePendingMiss(const FVector& Focus, float Detail) const
{
    if (!bHasPendingMiss || Focus != PendingMissFocus || Detail != PendingMissDetail) return false;
    for (const auto& Pair : PendingScanAnchors)
    {
        const auto* Anchor = Pair.Key.Get();
        if (!Anchor || !Anchor->GetComponentTransform().Equals(Pair.Value, 0.0)) return false;
    }
    return true;
}

void UWowM2LightSubsystem::ProcessPending(const FVector& Focus)
{
    if (!PendingCount) return;
    auto* Settings = GetWorld()->GetSubsystem<UWowRenderSettings>();
    const float Detail = Settings ? Settings->GetEnvironmentDetail() : 1.f;
    if (CanReusePendingMiss(Focus, Detail)) return;

    // Reuse only a completed miss. On a hit, the next tick can still load the next model.
    bHasPendingMiss = false;
    PendingScanAnchors.Reset();
    // Band 4 is the largest possible distance at any supported detail setting.
    const double DiscoveryRange = WowRenderPolicy::DoodadCullDistanceCm(4, Detail);
    const double DiscoveryRangeSquared = FMath::Square(DiscoveryRange);
    constexpr double EffectsRangeSquared = double(DrawDistance) * DrawDistance;
    const int32 CellRadius = FMath::CeilToInt(DiscoveryRange / DrawDistance) + 1;
    int32 Best = INDEX_NONE;
    FIntPoint BestCell = FIntPoint::ZeroValue;
    double Nearest = TNumericLimits<double>::Max();
    const FIntPoint Center = Cell(Focus);
    for (int32 X = -CellRadius; X <= CellRadius; ++X)
    for (int32 Y = -CellRadius; Y <= CellRadius; ++Y)
    {
        const FIntPoint Key = Center + FIntPoint(X, Y);
        auto* Bucket = Pending.Find(Key);
        if (!Bucket) continue;
        PendingCount -= Bucket->RemoveAllSwap([](const FPending& P) { return !P.Anchor.IsValid(); });
        const USceneComponent* PreviousAnchor = nullptr;
        const FTransform* AnchorTransform = nullptr;
        for (int32 I = 0; I < Bucket->Num(); ++I)
        {
            const auto& P = (*Bucket)[I];
            const auto* Anchor = P.Anchor.Get();
            if (Anchor != PreviousAnchor)
            {
                PreviousAnchor = Anchor;
                AnchorTransform = &PendingScanAnchors.FindOrAdd(P.Anchor, Anchor->GetComponentTransform());
            }
            const FVector Origin = AnchorTransform->TransformPosition(P.Local.GetLocation());
            const double Distance = FVector::DistSquared(Focus, Origin);
            if (Distance >= Nearest) continue;

            if (const auto* Known = WmoModelVisibility.Find(P.Path))
            {
                if (!Known->bHasSpatialEffects || Distance >= EffectsRangeSquared)
                {
                    const FTransform Transform = P.Local * *AnchorTransform;
                    const auto Visibility = GetWmoPlacementVisibility(Known->LocalBounds, Transform);
                    if (!IsWmoPlacementInRange(Focus, Transform, Visibility, Detail, false)) continue;
                }
            }
            else if (Distance >= DiscoveryRangeSquared)
            {
                continue;
            }
            Nearest = Distance;
            Best = I;
            BestCell = Key;
        }
    }
    if (Best == INDEX_NONE)
    {
        PendingMissFocus = Focus;
        PendingMissDetail = Detail;
        bHasPendingMiss = true;
        return;
    }

    // Discover at most one model or build one visual per tick. A classification
    // beyond its own range stays queued so movement or a detail change can activate it.
    const double Before = FPlatformTime::Seconds();
    const auto FinishLoad = [this, Before]()
    {
        MaxLoadMilliseconds = FMath::Max(MaxLoadMilliseconds, (FPlatformTime::Seconds() - Before) * 1000);
    };
    auto& Bucket = Pending.FindChecked(BestCell);
    const auto& NearestPlacement = Bucket[Best];
    auto* Anchor = NearestPlacement.Anchor.Get();
    auto* Owner = Anchor ? Anchor->GetOwner() : nullptr;
    if (!IsValid(Owner) || Owner->IsActorBeingDestroyed() || !Anchor->IsRegistered())
    {
        Bucket.RemoveAtSwap(Best);
        --PendingCount;
        return;
    }

    const auto Model = FWowDoodadManager::GetOrParseM2(NearestPlacement.Path, NearestPlacement.Mpq);
    if (!Model)
    {
        Bucket.RemoveAtSwap(Best);
        --PendingCount;
        FinishLoad();
        return;
    }
    const bool HasEmitters = !Model->ParticleEmitters.IsEmpty() || !Model->Ribbons.IsEmpty();
    auto* ModelVisibility = WmoModelVisibility.Find(NearestPlacement.Path);
    if (!ModelVisibility)
    {
        FWmoModelVisibility Entry;
        if (Model->BoundingBox.IsValid && !Model->BoundingBox.Min.ContainsNaN() && !Model->BoundingBox.Max.ContainsNaN())
        {
            Entry.LocalBounds = FBox(FWowCoordinate::ModelToUE(Model->BoundingBox.Min),
                FWowCoordinate::ModelToUE(Model->BoundingBox.Max));
        }
        else
        {
            for (const auto& Vertex : Model->Vertices) Entry.LocalBounds += FWowCoordinate::ModelToUE(Vertex.Position);
        }
        Entry.bHasSpatialEffects = HasEmitters || !Model->Lights.IsEmpty();
        ModelVisibility = &WmoModelVisibility.Add(NearestPlacement.Path, Entry);
    }
    const FTransform WorldTransform = NearestPlacement.Local * Anchor->GetComponentTransform();
    const auto Placement = GetWmoPlacementVisibility(ModelVisibility->LocalBounds, WorldTransform);
    if (!IsWmoPlacementInRange(Focus, WorldTransform, Placement, Detail, ModelVisibility->bHasSpatialEffects))
    {
        FinishLoad();
        return;
    }
    const FPending P = MoveTemp(Bucket[Best]);
    Bucket.RemoveAtSwap(Best);
    --PendingCount;
    USceneComponent* VisibilityComponent = nullptr;
    if (!Model->Lights.IsEmpty())
    {
        FTransform Local=P.Local;
        if(auto* Mesh=FWowDoodadManager::GetOrCreateStaticMesh(P.Path,P.Mpq,P.Cache,true))
        {
            auto* Visual=NewObject<UStaticMeshComponent>(Owner); Owner->AddInstanceComponent(Visual); Visual->SetupAttachment(Anchor); Visual->SetRelativeTransform(Local);
            Visual->SetMobility(EComponentMobility::Movable); Visual->SetStaticMesh(Mesh); Visual->SetCollisionEnabled(ECollisionEnabled::NoCollision);
            WowDoodadMaterials::ApplyWmoPropMaterial(*Visual, *Model);
            TagWmoPropForTramProbe(*Visual, P.Path);
            P.PropLight->Bind(Visual);
            ApplyWmoVisualDistance(*Visual, Settings, Placement.Level);
            Visual->SetCastShadow(true); Visual->RegisterComponent(); Anchor=Visual; Local=FTransform::Identity;
            VisibilityComponent = Visual;
            TArray<FVector> Vertices; TArray<int32> Indices;
            FWowWorldCollision::AppendM2(*Model,FTransform::Identity,Vertices,Indices); FWowWorldCollision::Create(Visual,TEXT("LitDoodadCollision"),Vertices,Indices);
        }
        RegisterModel(Anchor,Model,Local);
        UE_LOG(LogM2Lights,Display,TEXT("AuthoredM2Light source=%s lights=%d at=%s"),*P.Path,Model->Lights.Num(),*(Local*Anchor->GetComponentTransform()).GetLocation().ToString());
    }
    else
    {
        // A shared mesh may cross a size band when the placement is rotated or scaled.
        auto& Visual = WmoVisuals.FindOrAdd(P.Anchor).FindOrAdd(P.Path).Band[Placement.Level];
        if(!Visual.IsValid())
        {
            if(auto* Mesh=FWowDoodadManager::GetOrCreateStaticMesh(P.Path,P.Mpq,P.Cache,true))
            {
                auto* Instanced=NewObject<UInstancedStaticMeshComponent>(Owner);
                Owner->AddInstanceComponent(Instanced);
                Instanced->SetupAttachment(Anchor);
                Instanced->SetMobility(Anchor->Mobility);
                Instanced->SetStaticMesh(Mesh);
                Instanced->SetNumCustomDataFloats(4);
                WowDoodadMaterials::ApplyWmoPropMaterial(*Instanced, *Model);
                TagWmoPropForTramProbe(*Instanced, P.Path);
                Instanced->SetCollisionEnabled(ECollisionEnabled::NoCollision);
                ApplyWmoVisualDistance(*Instanced, Settings, Placement.Level);
                Instanced->SetCastShadow(true);
                Instanced->RegisterComponent();
                Visual=Instanced;
                UE_LOG(LogM2Lights,Verbose,TEXT("WMO doodad visual model=%s at=%s"),*P.Path,
                    *(P.Local*Anchor->GetComponentTransform()).GetLocation().ToString());
            }
        }
        if(auto* Instanced=Visual.Get())
        {
            TArray<FTransform> Transforms{P.Local};
            TArray<TSharedPtr<FWowWmoPropLight>> Lights{P.PropLight};
            if(!HasEmitters) PendingCount-=Bucket.RemoveAllSwap([&](const FPending& Candidate)
            {
                if (Candidate.Anchor != P.Anchor || Candidate.Path != P.Path) return false;
                const FTransform Transform = Candidate.Local * Anchor->GetComponentTransform();
                const auto OtherPlacement = GetWmoPlacementVisibility(ModelVisibility->LocalBounds, Transform);
                if (OtherPlacement.Level != Placement.Level ||
                    !IsWmoPlacementInRange(Focus, Transform, OtherPlacement, Detail, false)) return false;
                Transforms.Add(Candidate.Local);
                Lights.Add(Candidate.PropLight);
                return true;
            });
            const TArray<int32> Indices = Instanced->AddInstances(Transforms,true,false,false);
            if (!Indices.IsEmpty()) VisibilityComponent = Instanced;
            for (int32 I = 0; I < Indices.Num(); ++I)
                Lights[I]->Bind(Instanced, Indices[I]);
        }
    }
    if (HasEmitters && (VisibilityComponent || Model->Vertices.IsEmpty()))
    {
        WmoEmitters.Add({P, Model, VisibilityComponent ? VisibilityComponent : P.Anchor.Get()});
    }
    FinishLoad();
}

TArray<int32> UWowM2LightSubsystem::SelectWmoEmitters(const FVector& Focus) const
{
    struct FCandidate {int32 Index; double Distance;};
    TArray<FCandidate> Candidates;
    for(int32 Index=0;Index<WmoEmitters.Num();++Index)
    {
        const auto& Source=WmoEmitters[Index];
        const auto* Anchor=Source.Placement.Anchor.Get();
        const auto* Visual=Source.VisibilityComponent.Get();
        if(Source.bUnsupported || !IsValid(Anchor) || !Anchor->IsRegistered() ||
            !IsValid(Visual) || !Visual->IsRegistered() || !Visual->ShouldRender()) continue;
        const auto* Owner=Anchor->GetOwner();
        if(!IsValid(Owner) || Owner->IsActorBeingDestroyed()) continue;
        const double Distance=FVector::DistSquared(Focus,Anchor->GetComponentTransform().TransformPosition(Source.Placement.Local.GetLocation()));
        const float Limit=Source.Placement.PropLight ? DrawDistance : GameObjectEmitterDistance;
        if(Distance<FMath::Square(double(Limit))) Candidates.Add({Index,Distance});
    }
    Candidates.Sort([](const auto& A,const auto& B){return A.Distance==B.Distance?A.Index<B.Index:A.Distance<B.Distance;});
    if(Candidates.Num()>WmoEmitterBudget) Candidates.SetNum(WmoEmitterBudget);
    TArray<int32> Selected;
    Selected.Reserve(Candidates.Num());
    for (const auto& Candidate : Candidates) Selected.Add(Candidate.Index);
    return Selected;
}

void UWowM2LightSubsystem::UpdateWmoEmitters(const FVector& Focus)
{
    const TArray<int32> Candidates = SelectWmoEmitters(Focus);
    TSet<int32> Selected;
    for (const int32 Index : Candidates) Selected.Add(Index);

    // Drop out-of-range effects before allocating their replacements.
    for(int32 Index=0;Index<WmoEmitters.Num();++Index)
    {
        auto& Source=WmoEmitters[Index];
        if(!Selected.Contains(Index) && Source.Effect.IsValid())
        {
            Source.Effect->DestroyComponent();
            Source.Effect.Reset();
        }
    }
    for(const int32 Index:Candidates)
    {
        auto& Source=WmoEmitters[Index];
        if(Source.Effect.IsValid()) continue;
        const auto& P=Source.Placement;
        auto* Anchor=P.Anchor.Get();
        auto* Owner=Anchor->GetOwner();
        if(!IsValid(Owner) || Owner->IsActorBeingDestroyed()) continue;
        auto* Effect=NewObject<UWowM2EmitterComponent>(Owner);
        Owner->AddInstanceComponent(Effect);
        Effect->SetupAttachment(Anchor);
        Effect->SetRelativeTransform(P.Local);
        Effect->RegisterComponent();
        // Only placed WMO props follow the random Idle chain. Game objects
        // also use this pool and retain their state-dependent playback.
        if (P.PropLight) Effect->ConfigureWorldAnimation();
#if UE_BUILD_DEVELOPMENT
        const bool bCapturing=Effect->ConfigureWorldEmitterCapture();
#endif
        if(Effect->Initialize(Source.Model,P.Mpq,P.Cache,60.f,false,false))
        {
            Effect->ExtendEmission(TNumericLimits<double>::Max());
            Source.Effect=Effect;
            UE_LOG(LogM2Lights,Display,TEXT("AuthoredWorldEmitters source=%s count=%d at=%s"),
                *P.Path,Effect->GetEmitterCount(),*P.Position.ToString());
#if UE_BUILD_DEVELOPMENT
            if(bCapturing)
                UE_LOG(LogM2Lights,Display,TEXT("WorldEmitterCaptureSource source=%s emitters=%d particles=%d at=%s sequence=%d sequenceMs=%.1f"),
                    *P.Path,Effect->GetEmitterCount(),Effect->GetParticleCount(),*P.Position.ToString(),
                    Effect->GetCaptureSequenceIndex(),Effect->GetCaptureSequenceTimeMs());
#endif
        }
        else
        {
            Effect->DestroyComponent();
            Source.bUnsupported=true;
        }
    }
}
void UWowM2LightSubsystem::Tick(float DeltaTime)
{
    const double Before=FPlatformTime::Seconds();
    PruneTimer-=DeltaTime;
    if(PruneTimer<=0)
    {
        PruneTimer=1;
        for(auto It=Pending.CreateIterator();It;++It)
        {
            PendingCount-=It.Value().RemoveAllSwap([](const auto& P){return !P.Anchor.IsValid();});
            if(It.Value().IsEmpty()) It.RemoveCurrent();
        }
        for(auto It=WmoVisuals.CreateIterator();It;++It)
            if(!It.Key().IsValid()) It.RemoveCurrent();
        WmoEmitters.RemoveAllSwap([](const FWmoEmitter& Source){return !Source.Placement.Anchor.IsValid();});
    }
    TArray<uint32> Gone; for(const auto& Pair:Sources) if(!Pair.Value.Anchor.IsValid() || !Pair.Value.Anchor->IsRegistered()) Gone.Add(Pair.Key);
    for(uint32 Id:Gone) RemoveModel(Id);
    auto* PC=UGameplayStatics::GetPlayerController(GetWorld(),0); if(!PC) return;
    FVector Focus; FRotator Rotation; PC->GetPlayerViewPoint(Focus,Rotation);
    ProcessPending(Focus);
    const float Now=GetWorld()->GetTimeSeconds(); SelectionTimer-=DeltaTime;
    if(SelectionTimer<=0)
    {
        SelectionTimer=.1f;
        UpdateWmoEmitters(Focus);
        struct FCandidate {uint64 Key; uint32 Source; int32 Index; double Distance;}; TArray<FCandidate> Candidates;
        for(const auto& Pair:Sources)
        {
            if(!CVarM2Lights.GetValueOnGameThread()) break;
            const auto& S=Pair.Value; const auto Transform=S.Local*S.Anchor->GetComponentTransform();
            for(int32 I=0;I<S.Model->Lights.Num();++I)
            {
                if(S.Model->Lights[I].Type!=1) continue;
                const FVector Position=Transform.TransformPosition(FWowCoordinate::ModelToUE(S.Model->Lights[I].Position));
                const double D=FVector::DistSquared(Focus,Position);
                if(D<FMath::Square(double(DrawDistance))) Candidates.Add({(uint64(Pair.Key)<<32)|uint32(I),Pair.Key,I,D});
            }
        }
        Candidates.Sort([](const auto& A,const auto& B){return A.Distance==B.Distance?A.Key<B.Key:A.Distance<B.Distance;});
        if(Candidates.Num()>LightBudget) Candidates.SetNum(LightBudget);
        TSet<uint64> Selected;
        for(const auto& C:Candidates)
        {
            Selected.Add(C.Key); if(Active.Contains(C.Key)) continue;
            const auto& S=Sources.FindChecked(C.Source);
            auto* Light=NewObject<UPointLightComponent>(S.Anchor->GetOwner()); S.Anchor->GetOwner()->AddInstanceComponent(Light);
            Light->SetMobility(EComponentMobility::Movable); Light->SetupAttachment(S.Anchor.Get()); Light->SetUsingAbsoluteScale(true);
            // UE encodes exponent zero as inverse-square in LightData.ush even
            // when bUseInverseSquaredFalloff is false. Keep a nearly flat,
            // nonzero native curve; the material supplies authored attenuation.
            Light->bUseInverseSquaredFalloff=false; Light->LightFalloffExponent=.0001f;
            Light->SetIntensityUnits(ELightUnits::Unitless);
            Light->SetCastShadows(false); Light->SetLightingChannels(true,true,false); Light->MaxDrawDistance=DrawDistance; Light->MaxDistanceFadeRange=2000;
            Light->ComponentTags.Add(TEXT("WowAuthoredM2Light"));
            auto* Base=LoadObject<UMaterial>(nullptr,TEXT("/Game/Materials/M_WowM2LightFunction"));
            if(!ensureMsgf(Base,TEXT("Missing authored M2 falloff material"))) {Light->DestroyComponent(); continue;}
            Light->SetLightFunctionMaterial(UMaterialInstanceDynamic::Create(Base,Light));
            Light->SetLightFunctionFadeDistance(20000); Light->SetLightFunctionDisabledBrightness(0);
            Light->RegisterComponent(); FActive A; A.Light=Light; A.Source=C.Source; A.Index=C.Index; Active.Add(C.Key,A);
        }
        for(auto It=Active.CreateIterator();It;++It) if(!Selected.Contains(It.Key()))
            {if(It.Value().Light.IsValid()) It.Value().Light->DestroyComponent(); It.RemoveCurrent();}
    }
    for(auto& Pair:Active)
    {
        auto& A=Pair.Value; const auto* S=Sources.Find(A.Source); auto* Light=A.Light.Get(); if(!S || !Light) continue;
        const auto Sample=FWowM2Lighting::Sample(*S->Model,A.Index,(Now-S->Started)*1000,Now*1000);
        const FTransform Transform=S->Local*S->Anchor->GetComponentTransform(); const float Scale=Transform.GetScale3D().GetAbsMax();
        const FVector Position=Transform.TransformPosition(Sample.Position);
        const float Bright=FMath::Max3(Sample.Diffuse.R,Sample.Diffuse.G,Sample.Diffuse.B);
        Light->SetWorldLocation(Position); Light->SetAttenuationRadius(Sample.Radius*FWowCoordinate::SCALE*Scale);
        Light->SetLightColor(Bright>0?Sample.Diffuse/Bright:FLinearColor::Black); Light->SetIntensity(PI*Bright);
        Light->SetVisibility(Sample.Visible && S->Anchor->IsVisible());
        if(auto* Material=Cast<UMaterialInstanceDynamic>(Light->LightFunctionMaterial))
        {
            Material->SetVectorParameterValue(TEXT("SourcePosition"),FLinearColor(Position.X,Position.Y,Position.Z));
            Material->SetScalarParameterValue(TEXT("WorldScale"),FWowCoordinate::SCALE*Scale);
            Material->SetScalarParameterValue(TEXT("Start"),Sample.Start); Material->SetScalarParameterValue(TEXT("End"),Sample.End);
            Material->SetScalarParameterValue(TEXT("Radius"),Sample.Radius);
            Material->SetScalarParameterValue(TEXT("AuthoredRange"),Sample.End>Sample.Start && Sample.End>0?1:0);
        }
    }
    TickMilliseconds=(FPlatformTime::Seconds()-Before)*1000;
}
void UWowM2LightSubsystem::Deinitialize()
{
    for(auto& Pair:Active) if(Pair.Value.Light.IsValid()) Pair.Value.Light->DestroyComponent();
    for(auto& Source:WmoEmitters) if(Source.Effect.IsValid()) Source.Effect->DestroyComponent();
    WmoEmitters.Reset();
    Active.Reset(); Sources.Reset(); Pending.Reset(); PendingCount=0;
    PendingScanAnchors.Reset(); bHasPendingMiss = false;
    WmoModelVisibility.Reset(); WmoVisuals.Reset(); Super::Deinitialize();
}
