#pragma once
#include "CoreMinimal.h"

/** WoW expansion for login screen theming */
enum class EWowExpansion : uint8
{
    Classic = 0,
    BurningCrusade,
    WrathOfTheLichKing,
    Count
};

// Empty overrides keep the active client's AccountLogin and GlueParent choices.
struct FWowLoginTheme
{
    const TCHAR* ModelOverride;
    const TCHAR* MusicOverride;
    const TCHAR* Logo;

    static FWowLoginTheme For(EWowExpansion Expansion)
    {
        switch (Expansion)
        {
        case EWowExpansion::Classic:
            return {TEXT("Interface\\Glues\\Models\\UI_MainMenu\\UI_MainMenu.m2"),
                    TEXT("GS_Retail"), TEXT("Interface\\Glues\\Common\\Glues-WoW-Logo")};
        case EWowExpansion::BurningCrusade:
            return {TEXT("Interface\\Glues\\Models\\UI_MainMenu_BurningCrusade\\UI_MainMenu_BurningCrusade.m2"),
                    TEXT("GS_BurningCrusade"), TEXT("Interface\\Glues\\Common\\Glues-WoW-BCLogo")};
        default:
            return {TEXT(""), TEXT(""), TEXT("Interface\\Glues\\Common\\Glues-WoW-WotLKLogo")};
        }
    }
};
