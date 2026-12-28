#include "WowSavedVariables.h"
#include "WowAddonLoader.h"
#include "WowLuaVM.h"
#include "WowFrameManager.h"
#include "LuaApi/LuaApiRegistry.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "HAL/PlatformFileManager.h"

#if __has_include("lua.h")
extern "C" {
#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
}
#define HAS_LUA 1
#else
#define HAS_LUA 0
#endif

DEFINE_LOG_CATEGORY_STATIC(LogWowSV, Log, All);

FString FWowSavedVariables::AccountName = TEXT("WowTestUser");
FString FWowSavedVariables::ServerName = TEXT("WowUnreal");
FString FWowSavedVariables::CharacterName = TEXT("Player");

void FWowSavedVariables::SetIdentity(const FString& Account, const FString& Server, const FString& Character)
{
	AccountName = Account.IsEmpty() ? TEXT("WowTestUser") : Account;
	ServerName = Server.IsEmpty() ? TEXT("WowUnreal") : Server;
	CharacterName = Character.IsEmpty() ? TEXT("Player") : Character;
}

FString FWowSavedVariables::GetAccountSVPath()
{
	return FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("WTF"), TEXT("Account"), AccountName, TEXT("SavedVariables"));
}

FString FWowSavedVariables::GetCharacterSVPath()
{
	return FPaths::Combine(GetCharacterDirectory(), TEXT("SavedVariables"));
}

FString FWowSavedVariables::GetCharacterDirectory()
{
	return FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("WTF"), TEXT("Account"), AccountName, ServerName, CharacterName);
}

#if HAS_LUA
namespace
{
// The registry belongs to the Lua VM and is kept until its final save and close.
char SavedAddonsKey;

void PushSavedAddons(lua_State* L)
{
	lua_pushlightuserdata(L, &SavedAddonsKey);
	lua_rawget(L, LUA_REGISTRYINDEX);
}

void PushVariableNames(lua_State* L, const TArray<FString>& Names)
{
	lua_createtable(L, Names.Num(), 0);
	for (int32 Index = 0; Index < Names.Num(); ++Index)
	{
		lua_pushstring(L, TCHAR_TO_UTF8(*Names[Index]));
		lua_rawseti(L, -2, Index + 1);
	}
}

void ReadVariableNames(lua_State* L, TArray<FString>& Out)
{
	const int32 Count = static_cast<int32>(lua_objlen(L, -1));
	Out.Reserve(Count);
	for (int32 Index = 1; Index <= Count; ++Index)
	{
		lua_rawgeti(L, -1, Index);
		Out.Emplace(UTF8_TO_TCHAR(lua_tostring(L, -1)));
		lua_pop(L, 1);
	}
}
}
#endif

void FWowSavedVariables::RegisterAddon(lua_State* L, const FString& AddonName, const FWowTocData& Toc)
{
#if HAS_LUA
	if (!L || (Toc.SavedVariables.IsEmpty() && Toc.SavedVariablesPerCharacter.IsEmpty())) return;
	PushSavedAddons(L);
	if (lua_isnil(L, -1))
	{
		lua_pop(L, 1);
		lua_newtable(L);
		lua_pushlightuserdata(L, &SavedAddonsKey);
		lua_pushvalue(L, -2);
		lua_rawset(L, LUA_REGISTRYINDEX);
	}
	lua_createtable(L, 2, 0);
	PushVariableNames(L, Toc.SavedVariables);
	lua_rawseti(L, -2, 1);
	PushVariableNames(L, Toc.SavedVariablesPerCharacter);
	lua_rawseti(L, -2, 2);
	lua_setfield(L, -2, TCHAR_TO_UTF8(*AddonName));
	lua_pop(L, 1);
#endif
}

void FWowSavedVariables::LoadForAddon(lua_State* L, const FString& AddonName, const FWowTocData& Toc)
{
#if HAS_LUA
	if (!L) return;

	// Load account-wide saved variables
	if (Toc.SavedVariables.Num() > 0)
	{
		FString FilePath = FPaths::Combine(GetAccountSVPath(), AddonName + TEXT(".lua"));
		if (FPaths::FileExists(FilePath))
		{
			TArray<uint8> Data;
			if (FFileHelper::LoadFileToArray(Data, *FilePath))
			{
				FTCHARToUTF8 ChunkName(*FString::Printf(TEXT("@SavedVariables/%s"), *AddonName));
				if (luaL_loadbuffer(L, (const char*)Data.GetData(), Data.Num(), ChunkName.Get()) == 0)
				{
					if (lua_pcall(L, 0, 0, 0) == 0)
					{
						UE_LOG(LogWowSV, Log, TEXT("Loaded SavedVariables for %s"), *AddonName);
					}
					else
					{
						UE_LOG(LogWowSV, Warning, TEXT("Error executing SavedVariables for %s: %s"),
							*AddonName, UTF8_TO_TCHAR(lua_tostring(L, -1)));
						lua_pop(L, 1);
					}
				}
				else
				{
					UE_LOG(LogWowSV, Warning, TEXT("Error parsing SavedVariables for %s: %s"),
						*AddonName, UTF8_TO_TCHAR(lua_tostring(L, -1)));
					lua_pop(L, 1);
				}
			}
		}
	}

	// Load per-character saved variables
	if (Toc.SavedVariablesPerCharacter.Num() > 0)
	{
		FString FilePath = FPaths::Combine(GetCharacterSVPath(), AddonName + TEXT(".lua"));
		if (FPaths::FileExists(FilePath))
		{
			TArray<uint8> Data;
			if (FFileHelper::LoadFileToArray(Data, *FilePath))
			{
				FTCHARToUTF8 ChunkName(*FString::Printf(TEXT("@SavedVariablesPerCharacter/%s"), *AddonName));
				if (luaL_loadbuffer(L, (const char*)Data.GetData(), Data.Num(), ChunkName.Get()) == 0)
				{
					if (lua_pcall(L, 0, 0, 0) == 0)
					{
						UE_LOG(LogWowSV, Log, TEXT("Loaded SavedVariablesPerCharacter for %s"), *AddonName);
					}
					else
					{
						UE_LOG(LogWowSV, Warning, TEXT("Error executing SavedVariablesPerCharacter for %s: %s"),
							*AddonName, UTF8_TO_TCHAR(lua_tostring(L, -1)));
						lua_pop(L, 1);
					}
				}
				else
				{
					UE_LOG(LogWowSV, Warning, TEXT("Error parsing SavedVariablesPerCharacter for %s: %s"),
						*AddonName, UTF8_TO_TCHAR(lua_tostring(L, -1)));
					lua_pop(L, 1);
				}
			}
		}
	}
#endif
}

void FWowSavedVariables::SaveForAddon(lua_State* L, const FString& AddonName, const FWowTocData& Toc)
{
#if HAS_LUA
	if (!L) return;

	// Save account-wide variables
	if (Toc.SavedVariables.Num() > 0)
	{
		FString Output;
		for (const FString& VarName : Toc.SavedVariables)
		{
			FTCHARToUTF8 VarNameUtf8(*VarName);
			lua_getglobal(L, VarNameUtf8.Get());
			Output += VarName + TEXT(" = ");
			SerializeLuaValue(L, lua_gettop(L), Output, 0);
			Output += TEXT("\n");
			lua_pop(L, 1);
		}

		if (!Output.IsEmpty())
		{
			FString DirPath = GetAccountSVPath();
			IFileManager::Get().MakeDirectory(*DirPath, true);
			FString FilePath = FPaths::Combine(DirPath, AddonName + TEXT(".lua"));
			const FString Temporary=FilePath+TEXT(".tmp");
            if(!FFileHelper::SaveStringToFile(Output,*Temporary,FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM) ||
               !IFileManager::Get().Move(*FilePath,*Temporary,true,true))
            { UE_LOG(LogWowSV,Error,TEXT("Failed to save %s"),*FilePath); return; }
			UE_LOG(LogWowSV, Log, TEXT("Saved %d SavedVariables for %s"), Toc.SavedVariables.Num(), *AddonName);
		}
	}

	// Save per-character variables
	if (Toc.SavedVariablesPerCharacter.Num() > 0)
	{
		FString Output;
		for (const FString& VarName : Toc.SavedVariablesPerCharacter)
		{
			FTCHARToUTF8 VarNameUtf8(*VarName);
			lua_getglobal(L, VarNameUtf8.Get());
			Output += VarName + TEXT(" = ");
			SerializeLuaValue(L, lua_gettop(L), Output, 0);
			Output += TEXT("\n");
			lua_pop(L, 1);
		}

		if (!Output.IsEmpty())
		{
			FString DirPath = GetCharacterSVPath();
			IFileManager::Get().MakeDirectory(*DirPath, true);
			FString FilePath = FPaths::Combine(DirPath, AddonName + TEXT(".lua"));
			const FString Temporary=FilePath+TEXT(".tmp");
            if(!FFileHelper::SaveStringToFile(Output,*Temporary,FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM) ||
               !IFileManager::Get().Move(*FilePath,*Temporary,true,true))
            { UE_LOG(LogWowSV,Error,TEXT("Failed to save %s"),*FilePath); return; }
			UE_LOG(LogWowSV, Log, TEXT("Saved %d SavedVariablesPerCharacter for %s"),
				Toc.SavedVariablesPerCharacter.Num(), *AddonName);
		}
	}
#endif
}

void FWowSavedVariables::SaveAll(lua_State* L)
{
#if HAS_LUA
	if (!L) return;
	if (auto* Context=WowLuaApi::GetContext(L); Context && Context->FrameManager) Context->FrameManager->SaveUserPlacedFrames();
	PushSavedAddons(L);
	if (lua_isnil(L, -1))
	{
		lua_pop(L, 1);
		return;
	}

	int32 Count = 0;
	lua_pushnil(L);
	while (lua_next(L, -2))
	{
		const FString Name = UTF8_TO_TCHAR(lua_tostring(L, -2));
		FWowTocData Toc;
		lua_rawgeti(L, -1, 1);
		ReadVariableNames(L, Toc.SavedVariables);
		lua_pop(L, 1);
		lua_rawgeti(L, -1, 2);
		ReadVariableNames(L, Toc.SavedVariablesPerCharacter);
		lua_pop(L, 2);
		SaveForAddon(L, Name, Toc);
		++Count;
	}
	lua_pop(L, 1);
	UE_LOG(LogWowSV, Log, TEXT("SaveAll: saved variables for %d addons"), Count);
#endif
}

void FWowSavedVariables::AppendIndent(FString& Out, int Indent)
{
	for (int i = 0; i < Indent; i++)
	{
		Out += TEXT("\t");
	}
}

void FWowSavedVariables::SerializeLuaValue(lua_State* L, int Idx, FString& Out, int Indent)
{
#if HAS_LUA
	// Prevent excessive recursion
	if (Indent > 20)
	{
		Out += TEXT("nil -- max depth exceeded");
		return;
	}

	int Type = lua_type(L, Idx);
	switch (Type)
	{
	case LUA_TNIL:
		Out += TEXT("nil");
		break;

	case LUA_TBOOLEAN:
		Out += lua_toboolean(L, Idx) ? TEXT("true") : TEXT("false");
		break;

	case LUA_TNUMBER:
	{
		double Val = lua_tonumber(L, Idx);
		// Use integer format if it's a whole number
		if (Val == FMath::FloorToDouble(Val) && FMath::Abs(Val) < 1e15)
		{
			Out += FString::Printf(TEXT("%lld"), (int64)Val);
		}
		else
		{
			Out += FString::Printf(TEXT("%.17g"), Val);
		}
		break;
	}

	case LUA_TSTRING:
	{
        size_t Length=0; const char* Str=lua_tolstring(L,Idx,&Length);
        Out+=TEXT("\"");
        // Preserve Lua's UTF-8/binary bytes exactly. Fixed-width decimal escapes
        // also prevent an escaped byte from consuming a following ASCII digit.
        for(size_t I=0;I<Length;++I)
        {
            const uint8 Byte=static_cast<uint8>(Str[I]);
            if(Byte=='\\') Out+=TEXT("\\\\");
            else if(Byte=='"') Out+=TEXT("\\\"");
            else if(Byte<32 || Byte>=127) Out+=FString::Printf(TEXT("\\%03u"),Byte);
            else Out+=static_cast<TCHAR>(Byte);
        }
        Out+=TEXT("\"");
		break;
	}

	case LUA_TTABLE:
	{
		Out += TEXT("{\n");
		int NewIndent = Indent + 1;

		// Check if table is array-like (sequential integer keys starting at 1)
		int ArrayLen = 0;
#if LUA_VERSION_NUM >= 502
		ArrayLen = (int)lua_rawlen(L, Idx);
#else
		ArrayLen = (int)lua_objlen(L, Idx);
#endif

		// Serialize array part
		for (int i = 1; i <= ArrayLen; i++)
		{
			lua_rawgeti(L, Idx, i);
			if (lua_isnil(L, -1))
			{
				lua_pop(L, 1);
				break;
			}
			AppendIndent(Out, NewIndent);
			SerializeLuaValue(L, lua_gettop(L), Out, NewIndent);
			Out += TEXT(", -- [");
			Out += FString::FromInt(i);
			Out += TEXT("]\n");
			lua_pop(L, 1);
		}

		// Serialize hash part (non-integer or out-of-range keys)
		lua_pushnil(L);
		while (lua_next(L, Idx) != 0)
		{
			// Skip array keys we already serialized
			if (lua_type(L, -2) == LUA_TNUMBER)
			{
				double Key = lua_tonumber(L, -2);
				if (Key == FMath::FloorToDouble(Key) && Key >= 1 && Key <= ArrayLen)
				{
					lua_pop(L, 1);
					continue;
				}
			}

			AppendIndent(Out, NewIndent);

			// Key
			if (lua_type(L, -2) == LUA_TSTRING)
			{
                Out+=TEXT("[");
                SerializeLuaValue(L,lua_gettop(L)-1,Out,NewIndent);
                Out+=TEXT("]");
			}
			else if (lua_type(L, -2) == LUA_TNUMBER)
			{
				Out += TEXT("[");
				double Key = lua_tonumber(L, -2);
				if (Key == FMath::FloorToDouble(Key))
					Out += FString::Printf(TEXT("%lld"), (int64)Key);
				else
					Out += FString::Printf(TEXT("%.17g"), Key);
				Out += TEXT("]");
			}
			else
			{
				// Skip non-string/number keys (can't be serialized)
				lua_pop(L, 1);
				continue;
			}

			Out += TEXT(" = ");
			SerializeLuaValue(L, lua_gettop(L), Out, NewIndent);
			Out += TEXT(",\n");
			lua_pop(L, 1); // pop value, keep key for next iteration
		}

		AppendIndent(Out, Indent);
		Out += TEXT("}");
		break;
	}

	default:
		// Functions, userdata, threads — skip with nil
		Out += TEXT("nil");
		break;
	}
#endif
}
