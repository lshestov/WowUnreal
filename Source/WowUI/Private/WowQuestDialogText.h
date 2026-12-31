#pragma once

#include "Formats/Dbc/DbcStore.h"
#include "WowPacketHandler.h"

namespace WowQuestDialogText
{
inline const FString* ObjectName(const FWowPacketHandler& Handler, const FWowEntity& Giver)
{
    if (Giver.IsGameObject())
    {
        if (const auto* Object = Handler.GameObjectTemplates.Find(Giver.Entry)) return &Object->Name;
    }
    else if (Giver.IsItem())
    {
        if (const auto* Item = Handler.ItemTemplates.Find(Giver.Entry)) return &Item->Name;
    }
    return nullptr;
}

inline const FString* BackgroundMaterial(const FWowPacketHandler& Handler, uint64 GiverGuid)
{
    const auto* Giver = Handler.EntityManager.Find(GiverGuid);
    if (!Giver) return nullptr;

    uint32 Material = 0;
    if (Giver->IsItem())
    {
        if (const auto* Item = Handler.ItemTemplates.Find(Giver->Entry)) Material = Item->PageMaterial;
    }
    else if (Giver->IsGameObject())
    {
        if (const auto* Object = Handler.GameObjectTemplates.Find(Giver->Entry))
            Material = Object->Type == WowGameObjectType::QUESTGIVER ? Object->Data[2] : Object->PageMaterial();
    }
    return Material ? FDbcStore::Get().ItemUi().PageMaterialName(Material) : nullptr;
}

inline FLinearColor InkColor(const FString& Material, bool bTitle)
{
    if (bTitle)
    {
        if (Material == TEXT("Stone") || Material == TEXT("Marble") || Material == TEXT("Silver") || Material == TEXT("Bronze"))
            return FLinearColor::FromSRGBColor(FColor(237, 209, 0));
        return FLinearColor::Black;
    }
    if (Material == TEXT("Stone")) return FLinearColor::White;
    if (Material == TEXT("Marble")) return FLinearColor::Black;
    if (Material == TEXT("Silver")) return FLinearColor::FromSRGBColor(FColor(31, 31, 31));
    return FLinearColor::FromSRGBColor(FColor(46, 31, 15));
}
}
