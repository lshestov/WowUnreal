#include "WowRenderSettings.h"
#include "HAL/PlatformMemory.h"
#include "Components/PrimitiveComponent.h"
#include "Components/InstancedStaticMeshComponent.h"

float UWowRenderSettings::GetEffectiveViewDistance(int32 MapId) const
{
    constexpr uint64 OneGiB = 1024ull * 1024 * 1024;
    const uint64 Memory = FPlatformMemory::GetConstants().TotalPhysical;
    return WowRenderPolicy::EffectiveViewDistance(ViewDistance, MapId, Memory > 0 && Memory <= OneGiB);
}

void UWowRenderSettings::SetParticleDensity(float Value)
{Density=WowRenderPolicy::ParticleDensity(Value);}

void UWowRenderSettings::ApplyDoodad(UPrimitiveComponent* Visual,int32 FadeLevel) const
{
    Visual->bNeverDistanceCull=false;
    const float Distance=WowRenderPolicy::DoodadCullDistanceCm(FadeLevel,Detail);
    if(auto* Instances=Cast<UInstancedStaticMeshComponent>(Visual))
        Instances->SetCullDistances(0,FMath::RoundToInt(Distance));
    else Visual->SetCullDistance(Distance);
}
void UWowRenderSettings::SetEnvironmentDetail(float Value)
{
    Detail=WowRenderPolicy::EnvironmentDetail(Value);
    for(auto It=Doodads.CreateIterator();It;++It)
        if(auto* Visual=It.Key().Get();IsValid(Visual)) ApplyDoodad(Visual,It.Value());
        else It.RemoveCurrent();
}
void UWowRenderSettings::RegisterDoodad(UPrimitiveComponent* Visual,int32 FadeLevel)
{
    if(!IsValid(Visual) || Visual->GetWorld()!=GetWorld()) return;
    Visual->ComponentTags.AddUnique(TEXT("WowDistanceDoodad"));
    Doodads.Add(TWeakObjectPtr<UPrimitiveComponent>(Visual),FadeLevel); ApplyDoodad(Visual,FadeLevel);
    if(++RegistrationsSincePrune>=128)
    {
        for(auto It=Doodads.CreateIterator();It;++It) if(!It.Key().IsValid()) It.RemoveCurrent();
        RegistrationsSincePrune=0;
    }
}
void UWowRenderSettings::Deinitialize()
{Doodads.Reset(); Super::Deinitialize();}
