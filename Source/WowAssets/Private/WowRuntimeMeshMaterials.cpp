#include "WowRuntimeMeshMaterials.h"
#include "Engine/StaticMesh.h"
#include "Materials/Material.h"
#include "StaticMeshAttributes.h"
#include "UObject/StrongObjectPtr.h"

const FName FWowRuntimeMeshMaterials::DisplayOpacityParameter(TEXT("WowDisplayOpacity"));

UMaterialInterface* FWowRuntimeMeshMaterials::GetCreatureAlphaMaterial()
{
    static TStrongObjectPtr<UMaterial> Material(LoadObject<UMaterial>(nullptr,
        TEXT("/Game/Materials/M_WowCharacterAlpha.M_WowCharacterAlpha")));
    return Material.Get();
}

void FWowRuntimeMeshMaterials::Assign(UStaticMesh* Mesh, FMeshDescription& Description,
    const TArray<UMaterialInterface*>& Materials)
{
    FStaticMeshAttributes Attributes(Description);
    auto SlotNames = Attributes.GetPolygonGroupMaterialSlotNames();
    auto& Slots = Mesh->GetStaticMaterials();
    Slots.Reset();
    int32 MaterialIndex = 0;
    for (const FPolygonGroupID Group : Description.PolygonGroups().GetElementIDs())
    {
        const FName SlotName(*FString::Printf(TEXT("WowMaterial_%d"), MaterialIndex));
        SlotNames[Group] = SlotName;
        UMaterialInterface* Material = Materials.IsValidIndex(MaterialIndex) ? Materials[MaterialIndex] : nullptr;
        FStaticMaterial Binding(Material, SlotName);
#if WITH_EDITORONLY_DATA
        Binding.ImportedMaterialSlotName = SlotName;
#endif
        Slots.Add(Binding);
        Slots.Last().UVChannelData.bInitialized = true;
        ++MaterialIndex;
    }
}

void FWowRuntimeMeshMaterials::AssignSingle(UStaticMesh* Mesh, FMeshDescription& Description, UMaterialInterface* Material)
{
    Assign(Mesh, Description, TArray<UMaterialInterface*>{Material});
}
