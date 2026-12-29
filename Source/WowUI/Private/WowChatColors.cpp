#include "WowChatColors.h"
#include "LuaApi/LuaApiRegistry.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"
#include "Formats/Dbc/DbcStore.h"

#if __has_include("lua.h")
extern "C" {
#include "lua.h"
#include "lauxlib.h"
}
#endif

namespace
{
struct FChatColor
{
    const TCHAR* Name;
    uint32 RGB;
};

// Build 12340 s_chatTypeInfo order. GetChatTypeIndex is one-based and appends ten channel slots.
constexpr FChatColor Colors[] = {
    {TEXT("SYSTEM"), 0xFFFF00}, {TEXT("SAY"), 0xFFFFFF},
    {TEXT("PARTY"), 0xAAAAFF}, {TEXT("RAID"), 0xFF7F00},
    {TEXT("GUILD"), 0x40FF40}, {TEXT("OFFICER"), 0x40C040},
    {TEXT("YELL"), 0xFF4040}, {TEXT("WHISPER"), 0xFF80FF},
    {TEXT("WHISPER_FOREIGN"), 0xFF80FF}, {TEXT("WHISPER_INFORM"), 0xFF80FF},
    {TEXT("EMOTE"), 0xFF8040}, {TEXT("TEXT_EMOTE"), 0xFF8040},
    {TEXT("MONSTER_SAY"), 0xFFFF9F}, {TEXT("MONSTER_PARTY"), 0xAAAAFF},
    {TEXT("MONSTER_YELL"), 0xFF4040}, {TEXT("MONSTER_WHISPER"), 0xFFB5EB},
    {TEXT("MONSTER_EMOTE"), 0xFF8040}, {TEXT("CHANNEL"), 0xFFC0C0},
    {TEXT("CHANNEL_JOIN"), 0xC08080}, {TEXT("CHANNEL_LEAVE"), 0xC08080},
    {TEXT("CHANNEL_LIST"), 0xC08080}, {TEXT("CHANNEL_NOTICE"), 0xC0C0C0},
    {TEXT("CHANNEL_NOTICE_USER"), 0xC0C0C0}, {TEXT("AFK"), 0xFF80FF},
    {TEXT("DND"), 0xFF80FF}, {TEXT("IGNORED"), 0xFF0000},
    {TEXT("SKILL"), 0x5555FF}, {TEXT("LOOT"), 0x00AA00},
    {TEXT("MONEY"), 0xFFFF00}, {TEXT("OPENING"), 0x8080FF},
    {TEXT("TRADESKILLS"), 0xFFFFFF}, {TEXT("PET_INFO"), 0x8080FF},
    {TEXT("COMBAT_MISC_INFO"), 0x8080FF}, {TEXT("COMBAT_XP_GAIN"), 0x6F6FFF},
    {TEXT("COMBAT_HONOR_GAIN"), 0xE0CA0A}, {TEXT("COMBAT_FACTION_CHANGE"), 0x8080FF},
    {TEXT("BG_SYSTEM_NEUTRAL"), 0xFF780A}, {TEXT("BG_SYSTEM_ALLIANCE"), 0x00AEEF},
    {TEXT("BG_SYSTEM_HORDE"), 0xFF0000}, {TEXT("RAID_LEADER"), 0xFF4809},
    {TEXT("RAID_WARNING"), 0xFF4800}, {TEXT("RAID_BOSS_EMOTE"), 0xFFDD00},
    {TEXT("RAID_BOSS_WHISPER"), 0xFFDD00}, {TEXT("FILTERED"), 0xFF0000},
    {TEXT("BATTLEGROUND"), 0xFF7F00}, {TEXT("BATTLEGROUND_LEADER"), 0xFFDBB7},
    {TEXT("RESTRICTED"), 0xFF0000}, {TEXT("BATTLENET"), 0xFFFFFF},
    {TEXT("ACHIEVEMENT"), 0xFFFF00}, {TEXT("GUILD_ACHIEVEMENT"), 0x40FF40},
    {TEXT("ARENA_POINTS"), 0xFFFFFF}, {TEXT("PARTY_LEADER"), 0x76C8FF},
    {TEXT("TARGETICONS"), 0xFFFF00}, {TEXT("BN_WHISPER"), 0x00FFF6},
    {TEXT("BN_WHISPER_INFORM"), 0x00FFF6}, {TEXT("BN_CONVERSATION"), 0x00B1F0},
    {TEXT("BN_CONVERSATION_NOTICE"), 0x00B1F0}, {TEXT("BN_CONVERSATION_LIST"), 0x00B1F0},
    {TEXT("BN_INLINE_TOAST_ALERT"), 0x82C5FF}, {TEXT("BN_INLINE_TOAST_BROADCAST"), 0x82C5FF},
    {TEXT("BN_INLINE_TOAST_BROADCAST_INFORM"), 0x82C5FF}, {TEXT("BN_INLINE_TOAST_CONVERSATION"), 0x82C5FF},
    {TEXT("CHANNEL1"), 0xFFC0C0}, {TEXT("CHANNEL2"), 0xFFC0C0},
    {TEXT("CHANNEL3"), 0xFFC0C0}, {TEXT("CHANNEL4"), 0xFFC0C0},
    {TEXT("CHANNEL5"), 0xFFC0C0}, {TEXT("CHANNEL6"), 0xFFC0C0},
    {TEXT("CHANNEL7"), 0xFFC0C0}, {TEXT("CHANNEL8"), 0xFFC0C0},
    {TEXT("CHANNEL9"), 0xFFC0C0}, {TEXT("CHANNEL10"), 0xFFC0C0}
};
static_assert(UE_ARRAY_COUNT(Colors) == 72);

#if __has_include("lua.h")
int32 FindColor(const TCHAR* Name)
{
    for (int32 Index = 0; Index < UE_ARRAY_COUNT(Colors); ++Index)
        if (FCString::Stricmp(Name, Colors[Index].Name) == 0) return Index;
    return INDEX_NONE;
}

FString PreferenceKey(const FChatColor& Color)
{
    return FString(TEXT("chat_color_")) + Color.Name;
}

void PublishColor(FWowEventSystem& Events, const FChatColor& Color, uint32 RGB)
{
    Events.FireEventTyped(TEXT("UPDATE_CHAT_COLOR"), [&](lua_State* L)
    {
        lua_pushstring(L, TCHAR_TO_UTF8(Color.Name));
        lua_pushnumber(L, ((RGB >> 16) & 0xFF) / 255.0);
        lua_pushnumber(L, ((RGB >> 8) & 0xFF) / 255.0);
        lua_pushnumber(L, (RGB & 0xFF) / 255.0);
        return 4;
    });
}

int ChangeColor(lua_State* L)
{
    const int32 Index = FindColor(UTF8_TO_TCHAR(luaL_checkstring(L, 1)));
    const double Red = luaL_checknumber(L, 2), Green = luaL_checknumber(L, 3), Blue = luaL_checknumber(L, 4);
    if (Index == INDEX_NONE || !FMath::IsFinite(Red) || !FMath::IsFinite(Green) || !FMath::IsFinite(Blue)) return 0;

    const auto Byte = [](double Value) { return static_cast<uint32>(FMath::Clamp(Value, 0.0, 1.0) * 255.0); };
    const uint32 RGB = (Byte(Red) << 16) | (Byte(Green) << 8) | Byte(Blue);
    const auto& Color = Colors[Index];
    WowLuaApi::SetUiPreference(L, PreferenceKey(Color), RGB);
    if (const auto* Context = WowLuaApi::GetContext(L); Context && Context->EventSystem)
        PublishColor(*Context->EventSystem, Color, RGB);
    return 0;
}

FString ClassPreferenceKey(const FChatColor& Color)
{
    return FString(TEXT("chat_class_color_")) + Color.Name;
}

void PublishClassColor(FWowEventSystem& Events, const FChatColor& Color, bool bEnabled)
{
    Events.FireEventTyped(TEXT("UPDATE_CHAT_COLOR_NAME_BY_CLASS"), [&](lua_State* L)
    {
        lua_pushstring(L, TCHAR_TO_UTF8(Color.Name));
        lua_pushboolean(L, bEnabled);
        return 2;
    });
}

bool ClassColorEnabled(lua_State* L)
{
    if (lua_isboolean(L, 2)) return lua_toboolean(L, 2) != 0;
    if (lua_type(L, 2) == LUA_TNUMBER)
    {
        const double Value = lua_tonumber(L, 2);
        return FMath::IsFinite(Value) && (Value >= 1.0 || Value <= -1.0);
    }
    const char* Value = lua_tostring(L, 2);
    if (!Value) return false;
    return (*Value >= '1' && *Value <= '9') || *Value == 't' || *Value == 'T'
        || *Value == 'y' || *Value == 'Y' || FCStringAnsi::Stricmp(Value, "on") == 0
        || FCStringAnsi::Stricmp(Value, "enabled") == 0;
}

FORCENOINLINE int ApplyClassColor(lua_State* L, const char* Key)
{
    const int32 Index = FindColor(UTF8_TO_TCHAR(Key));
    if (Index == INDEX_NONE) return 0;
    const auto& Color = Colors[Index];
    const bool bEnabled = ClassColorEnabled(L);
    WowLuaApi::SetUiPreference(L, ClassPreferenceKey(Color), bEnabled ? 1 : 0);
    if (const auto* Context = WowLuaApi::GetContext(L); Context && Context->EventSystem)
        PublishClassColor(*Context->EventSystem, Color, bEnabled);
    return 0;
}

int ChangeClassColor(lua_State* L)
{
    return ApplyClassColor(L, luaL_checkstring(L, 1));
}

FORCENOINLINE uint64 ReadPlayerGuid(const char* Text)
{
    FString Digits = UTF8_TO_TCHAR(Text);
    Digits.RemoveFromStart(TEXT("0x"), ESearchCase::IgnoreCase);
    if (Digits.IsEmpty() || Digits.Len() > 16) return 0;
    for (const TCHAR Digit : Digits)
        if (!FChar::IsHexDigit(Digit)) return 0;
    return FCString::Strtoui64(*Digits, nullptr, 16);
}

FORCENOINLINE int PushPlayerInfo(lua_State* L, uint64 Guid)
{
    if ((Guid & 0xF000000000000000ull) || !(Guid & 0xF07FFFFFFFFFFFFFull)) return 0;
    const auto* Context = WowLuaApi::GetContext(L);
    if (!Context || !Context->ConnectionManager) return 0;

    auto& Packets = Context->ConnectionManager->PacketHandler;
    const auto* Name = Packets.PlayerNameCache.Find(Guid);
    if (!Name || Name->IsEmpty()) return 0;
    const auto* Identity = Packets.PlayerIdentities.Find(Guid);
    const auto* Player = Packets.EntityManager.FindPlayer(Guid);
    if (!Identity && !Player) return 0;

    const uint8 Class = Identity ? Identity->Class : Player->GetClassId();
    const uint8 Race = Identity ? Identity->Race : Player->GetRaceId();
    const uint8 Gender = Identity ? Identity->Gender : Player->GetGenderId();
    if (!WowLuaApi::PushClassInfo(L, Class))
    {
        lua_pushnil(L);
        lua_pushnil(L);
    }
    if (const auto* RaceData = FDbcStore::Get().ChrRaces().GetById(Race))
    {
        const FString& GenderName = Gender == 1 ? RaceData->FemaleName : RaceData->MaleName;
        lua_pushstring(L, TCHAR_TO_UTF8(*(GenderName.IsEmpty() ? RaceData->Name : GenderName)));
        lua_pushstring(L, TCHAR_TO_UTF8(*RaceData->ClientFileString));
    }
    else
    {
        lua_pushnil(L);
        lua_pushnil(L);
    }
    lua_pushinteger(L, Gender == 0 ? 2 : Gender == 1 ? 3 : 1);
    lua_pushstring(L, TCHAR_TO_UTF8(**Name));
    lua_pushstring(L, Identity ? TCHAR_TO_UTF8(*Identity->Realm) : "");
    return 7;
}

int PlayerInfoByGuid(lua_State* L)
{
    const uint64 Guid = ReadPlayerGuid(luaL_checkstring(L, 1));
    if (!Guid) return luaL_error(L, "Usage: GetPlayerInfoByGUID(playerGUID)");
    return PushPlayerInfo(L, Guid);
}

const FWowChatRecord* FindComplaintRecord(lua_State* L, const FWowLuaContext* Context)
{
    const bool bByLineId = lua_isnumber(L, 1) != 0;
    if (!bByLineId && !lua_isstring(L, 1))
    {
        luaL_error(L, "Expected a chat line ID or a sender name with optional message text");
        return nullptr;
    }
    if (!Context || !Context->ConnectionManager || !Context->EventSystem) return nullptr;
    const auto& Packets = Context->ConnectionManager->PacketHandler;
    const auto* Player = Packets.EntityManager.GetLocalPlayer();
    if (!Packets.ChatComplaintMode || !Player) return nullptr;

    const FWowChatRecord* Record = nullptr;
    if (bByLineId)
    {
        const double LineId = lua_tonumber(L, 1);
        if (!FMath::IsFinite(LineId) || LineId < 1.0 || LineId > double(MAX_uint32)) return nullptr;
        Record = Context->EventSystem->FindChatRecord(static_cast<uint32>(LineId), FString(), FString());
    }
    else
    {
        const FString Name = UTF8_TO_TCHAR(lua_tostring(L, 1));
        const bool bHasText = lua_isstring(L, 2) != 0;
        const FString Text = bHasText ? UTF8_TO_TCHAR(lua_tostring(L, 2)) : TEXT("");
        if (Name.IsEmpty() || (bHasText && Text.IsEmpty())) return nullptr;
        Record = Context->EventSystem->FindChatRecord(0, Name, Text);
    }
    if (!Record || !Record->SenderGuid || Record->SenderGuid == Player->Guid) return nullptr;
    if (Packets.FriendsList.ContainsByPredicate([&](const FWowFriendInfo& Friend) { return Friend.Guid == Record->SenderGuid; }))
        return nullptr;
    return Record;
}

int CanComplainChat(lua_State* L)
{
    if (FindComplaintRecord(L, WowLuaApi::GetContext(L))) lua_pushinteger(L, 1);
    else lua_pushnil(L);
    return 1;
}

int ComplainChat(lua_State* L)
{
    const auto* Context = WowLuaApi::GetContext(L);
    const auto* Record = FindComplaintRecord(L, Context);
    if (!Record) return 0;

    auto& Connection = *Context->ConnectionManager;
    if (Connection.PacketHandler.HasComplainedAboutChatSender(Record->SenderGuid))
    {
        auto& Events = *Context->EventSystem;
        Events.FireChatMessage(0, 0, 0, FString(), Events.ResolveText(TEXT("COMPLAINT_ADDED")), FString());
        return 0;
    }
    const double Age = FPlatformTime::Seconds() - Record->ReceivedAt;
    const uint32 AgeSeconds = static_cast<uint32>(FMath::Clamp(Age, 0.0, double(MAX_uint32)));
    Connection.SendChatComplaint(Record->SenderGuid, Record->SenderContext, Record->Type, Record->ChannelId, AgeSeconds, Record->Description);
    return 0;
}
#endif
}

const TCHAR* WowChatColors::GetPacketTypeName(uint8 Type)
{
    if (Type == 8) return Colors[7].Name; // Foreign whispers use the regular whisper event in Wrath.
    if (Type == 47 || Type == 50 || Type > 51) return Colors[0].Name;
    return Colors[Type].Name;
}

void WowChatColors::RegisterLua(lua_State* L)
{
#if __has_include("lua.h")
    lua_register(L, "GetChatTypeIndex", [](lua_State* State) -> int
    {
        lua_pushinteger(State, FindColor(UTF8_TO_TCHAR(luaL_checkstring(State, 1))) + 1);
        return 1;
    });
    lua_register(L, "ChangeChatColor", ChangeColor);
    lua_register(L, "SetChatColorNameByClass", ChangeClassColor);
    lua_register(L, "GetPlayerInfoByGUID", PlayerInfoByGuid);
    lua_register(L, "CanComplainChat", CanComplainChat);
    lua_register(L, "ComplainChat", ComplainChat);
#endif
}

void WowChatColors::Publish(lua_State* L, FWowEventSystem& Events, bool bPublishDefaultClassColors)
{
#if __has_include("lua.h")
    if (!L) return;
    for (const auto& Color : Colors)
    {
        const int32 Saved = WowLuaApi::GetUiPreference(L, PreferenceKey(Color), Color.RGB);
        PublishColor(Events, Color, Saved >= 0 && Saved <= 0xFFFFFF ? uint32(Saved) : Color.RGB);
        const int32 ClassColor = WowLuaApi::GetUiPreference(L, ClassPreferenceKey(Color), INDEX_NONE);
        if (ClassColor == 0 || ClassColor == 1 || bPublishDefaultClassColors)
            PublishClassColor(Events, Color, ClassColor == 1);
    }
#endif
}
