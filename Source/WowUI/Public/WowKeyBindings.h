#pragma once
#include "CoreMinimal.h"
#include "InputCoreTypes.h"
struct lua_State;

class WOWUI_API FWowKeyBindings
{
public:
    static void RegisterApi(lua_State* L);
    static FString Action(lua_State* L, const FString& Key, bool bAllowModifierFallback = false,
        bool bIncludeOverrides = false, FString* MatchedChord = nullptr);
    static const TCHAR* PanelScript(const FString& Action);

    struct FSpecialBinding
    {
        FString Command;
        FString Chord;
        FString Button;
        FKey SourceKey;
        int64 ClickFrame = INDEX_NONE;
        uint8 ModifiersAtPress = 0;
    };
    static bool IsSpecialAction(const FString& Command);
    static bool DismissPopups(lua_State* L);
    static FSpecialBinding ResolveSpecialAction(lua_State* L, const FString& Chord, const FString& Command);
    static void DispatchSpecialAction(lua_State* L, const FSpecialBinding& Binding, bool bDown);
    static void ReleaseSpecialAction(lua_State* L, const FSpecialBinding& Pressed);
    static void CancelSpecialAction(lua_State* L, const FSpecialBinding& Binding);
    static FString KeyName(const FKey& Key);
    static FKey GameplayKey(const FString& Action);
    static bool IsDefaultGameplayKey(const FKey& Key);
};
