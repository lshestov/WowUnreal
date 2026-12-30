#include "WowEventSystem.h"
#include "HAL/PlatformFileManager.h"
#include "Misc/Paths.h"
#include "LuaApi/LuaApiRegistry.h"
#include "WowTextBlock.h"

#if __has_include("lua.h")
extern "C" {
#include "lua.h"
}
#define HAS_LUA 1
#else
#define HAS_LUA 0
#endif

DEFINE_LOG_CATEGORY_STATIC(LogWowPlayerLogging, Log, All);

namespace
{
void AppendLine(TUniquePtr<IFileHandle>& File, FString Line, const TCHAR* LogName)
{
    Line.ReplaceInline(TEXT("\r"), TEXT("\\r"));
    Line.ReplaceInline(TEXT("\n"), TEXT("\\n"));
    const FDateTime Now = FDateTime::Now();
    const FString Record = FString::Printf(TEXT("%d/%d %02d:%02d:%02d.%03d  %s\r\n"),
        Now.GetMonth(), Now.GetDay(), Now.GetHour(), Now.GetMinute(), Now.GetSecond(), Now.GetMillisecond(), *Line);
    const FTCHARToUTF8 Bytes(*Record);
    if (!File->Write(reinterpret_cast<const uint8*>(Bytes.Get()), Bytes.Length()))
    {
        File.Reset();
        UE_LOG(LogWowPlayerLogging, Warning, TEXT("Stopped writing %s after a file write failed"), LogName);
    }
}

#if HAS_LUA
bool ReadLoggingFlag(lua_State* L)
{
    switch (lua_type(L, 1))
    {
    case LUA_TNIL:
        return false;
    case LUA_TBOOLEAN:
        return lua_toboolean(L, 1) != 0;
    case LUA_TNUMBER:
        return lua_tointeger(L, 1) != 0;
    case LUA_TSTRING:
    {
        const FString Text = UTF8_TO_TCHAR(lua_tostring(L, 1));
        const TCHAR Initial = FChar::ToLower((*Text)[0]);
        return Initial != '0' && Initial != 'f' && Initial != 'n' &&
            !Text.Equals(TEXT("off"), ESearchCase::IgnoreCase) && !Text.Equals(TEXT("disabled"), ESearchCase::IgnoreCase);
    }
    default:
        return true;
    }
}
#endif
}

void FWowEventSystem::RegisterPlayerLogging(lua_State* L)
{
#if HAS_LUA
    lua_register(L, "LoggingChat", [](lua_State* S) { return LuaPlayerLogging(S, false); });
    lua_register(L, "LoggingCombat", [](lua_State* S) { return LuaPlayerLogging(S, true); });
#endif
}

int32 FWowEventSystem::LuaPlayerLogging(lua_State* L, bool bCombat)
{
#if HAS_LUA
    const auto* Context = WowLuaApi::GetContext(L);
    auto* Events = Context ? Context->EventSystem : nullptr;
    if (Events)
    {
        auto& File = bCombat ? Events->CombatLogFile : Events->ChatLogFile;
        if (lua_gettop(L) != 0)
        {
            if (!ReadLoggingFlag(L))
                File.Reset();
            else if (!File)
            {
                const TCHAR* Name = bCombat ? TEXT("WoWCombatLog.txt") : TEXT("WoWChatLog.txt");
                const FString Directory = FPaths::ProjectLogDir();
                auto& PlatformFile = FPlatformFileManager::Get().GetPlatformFile();
                if (PlatformFile.CreateDirectoryTree(*Directory))
                    File.Reset(PlatformFile.OpenWrite(*FPaths::Combine(Directory, Name), true, true));
                if (!File)
                    UE_LOG(LogWowPlayerLogging, Warning, TEXT("Could not open %s for append"), Name);
            }
        }
        if (File)
        {
            lua_pushinteger(L, 1);
            return 1;
        }
    }
    lua_pushnil(L);
    return 1;
#else
    return 0;
#endif
}

void FWowEventSystem::RestorePlayerLogging(FWowEventSystem& Previous)
{
    ChatLogFile = MoveTemp(Previous.ChatLogFile);
    CombatLogFile = MoveTemp(Previous.CombatLogFile);
}

void FWowEventSystem::WriteChatLog(uint8 Type, uint32 Language, const FString& Kind, const FString& Sender,
    const FString& Message, const FString& DisplayChannel)
{
    // Allow text-bearing Wrath chat types. Channel-management notices, failure
    // notifications, Battle.net, and unrecognized wire types carry other data.
    const bool bConversation = Type <= 17 || Type == 23 || Type == 24;
    const bool bPlayerReport = Type >= 26 && Type <= 42;
    const bool bBattleground = Type == 44 || Type == 45;
    const bool bAchievementOrLeader = Type == 48 || Type == 49 || Type == 51;
    if (Language == MAX_uint32 || Message.IsEmpty()
        || !(bConversation || bPlayerReport || bBattleground || bAchievementOrLeader)) return;

    FString Prefix;
    if (!DisplayChannel.IsEmpty() && Kind == TEXT("CHANNEL"))
        Prefix = FString::Printf(TEXT("[%s] %s: "), *DisplayChannel, *Sender);
    else if (!Sender.IsEmpty())
    {
        const FString Key = TEXT("CHAT_") + Kind + TEXT("_GET");
        Prefix = ResolveText(Key);
        if (Prefix == Key)
            Prefix = FString::Printf(TEXT("[%s] %s: "), *Kind, *Sender);
        else
            Prefix.ReplaceInline(TEXT("%s"), *Sender, ESearchCase::CaseSensitive);
    }
    AppendLine(ChatLogFile, UWowTextBlock::ParseMarkup(Prefix + Message).Plain, TEXT("WoWChatLog.txt"));
}

void FWowEventSystem::WriteCombatLog(lua_State* L, int32 First, int32 Count, bool bHasSpell)
{
#if HAS_LUA
    // Reuse the resolved Wrath tuple, leaving its timestamp and Lua presentation out of the CSV fields.
    const FString Event = UTF8_TO_TCHAR(lua_tostring(L, First + 1));
    const int32 Payload = bHasSpell ? 11 : 8;
    const bool bEnvironmental = Event == TEXT("ENVIRONMENTAL_DAMAGE");
    const bool bDamage = bEnvironmental || Event == TEXT("SWING_DAMAGE") || Event == TEXT("RANGE_DAMAGE") ||
        Event == TEXT("SPELL_DAMAGE") || Event == TEXT("SPELL_PERIODIC_DAMAGE") ||
        Event == TEXT("SPELL_BUILDING_DAMAGE") || Event == TEXT("DAMAGE_SHIELD") || Event == TEXT("DAMAGE_SPLIT");
    const int32 Damage = Payload + (bEnvironmental ? 1 : 0);
    const bool bMiss = Event.EndsWith(TEXT("_MISSED"));
    const bool bExtraSpell = Event == TEXT("SPELL_DISPEL") || Event == TEXT("SPELL_STOLEN") ||
        Event == TEXT("SPELL_AURA_BROKEN_SPELL");
    const int32 AuraType = bExtraSpell ? Payload + 3 : Event.StartsWith(TEXT("SPELL_AURA_")) ? Payload : INDEX_NONE;
    FString Line = Event;
    for (int32 Index = 2; Index < Count; ++Index)
    {
        Line.AppendChar(',');
        const int32 Argument = First + Index;
        // The Lua tuple uses nil for absent mitigation. The 12340 file writes three integers there.
        if (lua_isnil(L, Argument))
            Line += bDamage && Index >= Damage + 3 && Index <= Damage + 5 ? TEXT("0") : TEXT("nil");
        else if (Index == 4 || Index == 7 || (bHasSpell && Index == 10))
            Line += FString::Printf(TEXT("0x%x"), static_cast<uint32>(lua_tonumber(L, Argument)));
        else if (lua_type(L, Argument) == LUA_TNUMBER)
            Line += UTF8_TO_TCHAR(lua_tostring(L, Argument));
        else
        {
            FString Field = UTF8_TO_TCHAR(lua_tostring(L, Argument));
            const bool bGuid = Index == 2 || Index == 5;
            const bool bAuraToken = Index == AuraType && (Field == TEXT("BUFF") || Field == TEXT("DEBUFF"));
            const bool bToken = bAuraToken || (Index == Payload && (bEnvironmental || bMiss));
            if (!bGuid && !bToken)
            {
                Field.ReplaceInline(TEXT("\\"), TEXT("\\\\"));
                Field.ReplaceInline(TEXT("\""), TEXT("\\\""));
                Field = TEXT("\"") + Field + TEXT("\"");
            }
            Line += Field;
        }
    }
    AppendLine(CombatLogFile, MoveTemp(Line), TEXT("WoWCombatLog.txt"));
#endif
}
