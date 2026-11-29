#include "LuaApiRegistry.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"
#include "WowOpcodes.h"
#include "Formats/Dbc/DbcStore.h"

#if __has_include("lua.h")
extern "C" {
#include "lua.h"
#include "lauxlib.h"
}

namespace
{
FString ContactNoticeText(lua_State* L, uint8 Result, const FString& Name, bool Missing)
{
    static constexpr const char* Keys[] = {
        "ERR_FRIEND_NOT_FOUND", "ERR_FRIEND_LIST_FULL", "ERR_FRIEND_ONLINE_SS", "ERR_FRIEND_OFFLINE_S",
        "ERR_FRIEND_NOT_FOUND", "ERR_FRIEND_REMOVED_S", "ERR_FRIEND_ADDED_S", "ERR_FRIEND_ADDED_S",
        "ERR_FRIEND_ALREADY_S", "ERR_FRIEND_SELF", "ERR_FRIEND_WRONG_FACTION", "ERR_IGNORE_FULL",
        "ERR_IGNORE_SELF", "ERR_IGNORE_NOT_FOUND", "ERR_IGNORE_ALREADY_S", "ERR_IGNORE_ADDED_S",
        "ERR_IGNORE_REMOVED_S", "ERR_IGNORE_AMBIGUOUS", "ERR_VOICE_IGNORE_FULL", "ERR_VOICE_IGNORE_SELF",
        "ERR_VOICE_IGNORE_NOT_FOUND", "ERR_VOICE_IGNORE_ALREADY_S", "ERR_VOICE_IGNORE_ADDED_S",
        "ERR_VOICE_IGNORE_REMOVED_S", "ERR_VOICE_IGNORE_AMBIGUOUS"
    };
    const char* Key = Result < UE_ARRAY_COUNT(Keys) ? Keys[Result] : "ERR_FRIEND_ERROR";
    if (Missing)
    {
        if (Result == 5) Key = "ERR_FRIEND_DELETED";
        else if (Result == 16) Key = "ERR_IGNORE_DELETED";
        else if (Result == 23) Key = "ERR_VOICE_IGNORE_DELETED";
        else return {};
    }
    lua_getglobal(L, Key);
    if (!lua_isstring(L,-1)) { lua_pop(L,1); return {}; }
    if (!Name.IsEmpty())
    {
        lua_getglobal(L,"format");
        lua_insert(L,-2);
        lua_pushstring(L,TCHAR_TO_UTF8(*Name));
        if (Result == 2) lua_pushstring(L,TCHAR_TO_UTF8(*Name)); // clickable link and its caption
        if (lua_pcall(L, Result == 2 ? 3 : 2, 1, 0) != 0) { lua_pop(L,1); return {}; }
    }
    const FString Text = UTF8_TO_TCHAR(lua_tostring(L,-1));
    lua_pop(L,1);
    return Text;
}

UWowConnectionManager* Connection(lua_State* L)
{
    auto* Context = WowLuaApi::GetContext(L);
    return Context ? Context->ConnectionManager : nullptr;
}

const TArray<FWowFriendInfo>& Rows(lua_State* L, bool Ignore)
{
    static const TArray<FWowFriendInfo> Empty;
    const auto* Net = Connection(L);
    if (!Net) return Empty;
    return Ignore ? Net->PacketHandler.IgnoreList : Net->PacketHandler.FriendsList;
}

const FWowFriendInfo* FindContact(lua_State* L, bool Ignore)
{
    const auto& List = Rows(L, Ignore);
    if (lua_isnumber(L, 1))
    {
        const int32 Index = lua_tointeger(L, 1) - 1;
        return List.IsValidIndex(Index) ? &List[Index] : nullptr;
    }
    if (!lua_isstring(L, 1)) return nullptr;
    const FString Name = UTF8_TO_TCHAR(lua_tostring(L, 1));
    return List.FindByPredicate([&](const auto& Row) { return Row.Name.Equals(Name, ESearchCase::IgnoreCase); });
}

void Send(lua_State* L, uint16 Opcode, const TArray<uint8>& Body)
{
    auto* Net = Connection(L);
    if (Net && Net->GetState() == EWowSessionState::WorldInGame) Net->SendRawPacket(Opcode, Body);
}

int ShowFriends(lua_State* L)
{
    Send(L, WowOpcode::CMSG_FRIEND_LIST, {1, 0, 0, 0});
    return 0;
}

int RandomRoll(lua_State* L)
{
    const int64 Minimum = FCString::Atoi64(UTF8_TO_TCHAR(luaL_checkstring(L, 1)));
    const int64 Maximum = FCString::Atoi64(UTF8_TO_TCHAR(luaL_checkstring(L, 2)));
    if (auto* Net = Connection(L); Net && Minimum >= 0 && Minimum <= Maximum && Maximum <= 1000000)
        Net->PacketHandler.RequestRandomRoll(uint32(Minimum), uint32(Maximum));
    return 0;
}

int SetOptOutOfLoot(lua_State* L)
{
    auto* Context = WowLuaApi::GetContext(L);
    if (!Context || !Context->ConnectionManager) return 0;
    const bool bPass = lua_toboolean(L, 1) != 0;
    Context->ConnectionManager->PacketHandler.SetPassOnGroupLoot(bPass);
    lua_getglobal(L, bPass ? "OPT_OUT_LOOT_TOGGLE_ON" : "OPT_OUT_LOOT_TOGGLE_OFF");
    if (Context->EventSystem && lua_isstring(L, -1))
        Context->EventSystem->FireChatMessage(0, 0, 0, {}, UTF8_TO_TCHAR(lua_tostring(L, -1)), {});
    lua_pop(L, 1);
    return 0;
}

void ReportRandomRolls(lua_State* L, FWowLuaContext& Context)
{
    auto& Net = *Context.ConnectionManager;
    auto& Handler = Net.PacketHandler;
    auto Rolls = MoveTemp(Handler.PendingRandomRolls);
    for (const auto& Roll : Rolls)
    {
        FString Name = Handler.PlayerNameCache.FindRef(Roll.Roller);
        if (Name.IsEmpty() && Roll.Roller == Handler.EntityManager.LocalPlayerGuid) Name = Net.GetCharacterName();
        if (Name.IsEmpty())
        {
            if (!Handler.MissingContactNames.Contains(Roll.Roller)) Handler.PendingRandomRolls.Add(Roll);
            continue;
        }
        lua_getglobal(L, "format");
        lua_getglobal(L, "RANDOM_ROLL_RESULT");
        lua_pushstring(L, TCHAR_TO_UTF8(*Name));
        lua_pushnumber(L, Roll.Result);
        lua_pushnumber(L, Roll.Minimum);
        lua_pushnumber(L, Roll.Maximum);
        if (lua_pcall(L, 5, 1, 0) == 0 && lua_isstring(L, -1))
            Context.EventSystem->FireChatMessage(0, 0, 0, {}, UTF8_TO_TCHAR(lua_tostring(L, -1)), {});
        lua_pop(L, 1);
    }
}

void AppendText(TArray<uint8>& Body, const char* Text)
{
    Body.Append(reinterpret_cast<const uint8*>(Text), FCStringAnsi::Strlen(Text) + 1);
}

int AddContact(lua_State* L, bool Ignore)
{
    TArray<uint8> Body;
    AppendText(Body, luaL_checkstring(L, 1));
    if (!Ignore) AppendText(Body, luaL_optstring(L, 2, ""));
    Send(L, Ignore ? WowOpcode::CMSG_ADD_IGNORE : WowOpcode::CMSG_ADD_FRIEND, Body);
    return 0;
}

int RemoveContact(lua_State* L, bool Ignore)
{
    if (const auto* Row = FindContact(L, Ignore))
    {
        TArray<uint8> Body;
        Body.Append(reinterpret_cast<const uint8*>(&Row->Guid), sizeof(Row->Guid));
        Send(L, Ignore ? WowOpcode::CMSG_DEL_IGNORE : WowOpcode::CMSG_DEL_FRIEND, Body);
    }
    return 0;
}

int SetFriendNotes(lua_State* L)
{
    if (const auto* Row = FindContact(L, false))
    {
        TArray<uint8> Body;
        Body.Append(reinterpret_cast<const uint8*>(&Row->Guid), sizeof(Row->Guid));
        AppendText(Body, luaL_optstring(L, 2, ""));
        Send(L, WowOpcode::CMSG_SET_CONTACT_NOTES, Body);
        ShowFriends(L); // The server does not reply to SET_CONTACT_NOTES.
    }
    return 0;
}

int GetFriendInfo(lua_State* L)
{
    const auto* Row = FindContact(L, false);
    if (!Row) lua_pushnil(L);
    else if (Row->Name.IsEmpty()) lua_getglobal(L, "UNKNOWN");
    else lua_pushstring(L, TCHAR_TO_UTF8(*Row->Name));
    lua_pushinteger(L, Row ? Row->Level : 0);
    const auto& Dbc = FDbcStore::Get();
    const FString Class = Row && Row->Class <= MAX_uint8 ? Dbc.CharacterCreation().ClassName(uint8(Row->Class)) : FString();
    if (Class.IsEmpty()) lua_getglobal(L, "UNKNOWN");
    else lua_pushstring(L, TCHAR_TO_UTF8(*Class));
    const auto* Area = Row ? Dbc.AreaTable().GetById(Row->AreaId) : nullptr;
    if (Area && Area->ParentAreaID)
        if (const auto* Zone = Dbc.AreaTable().GetById(Area->ParentAreaID)) Area = Zone;
    if (!Area) lua_getglobal(L, "UNKNOWN");
    else lua_pushstring(L, TCHAR_TO_UTF8(*Area->Name));
    const uint8 Status = Row ? Row->Status : 0;
    const bool Connected = Row && Row->bConnected;
    if (Connected) lua_pushinteger(L, 1); else lua_pushnil(L);
    if (Connected && (Status & 4)) lua_getglobal(L, "CHAT_FLAG_DND");
    else if (Connected && (Status & 2)) lua_getglobal(L, "CHAT_FLAG_AFK");
    else lua_pushliteral(L, "");
    if (Row && !Row->Note.IsEmpty()) lua_pushstring(L, TCHAR_TO_UTF8(*Row->Note)); else lua_pushnil(L);
    if (Status & 8) lua_pushinteger(L, 1); else lua_pushnil(L);
    return 8;
}

int SelectContact(lua_State* L, bool Ignore, bool Set)
{
    auto* Context = WowLuaApi::GetContext(L);
    if (!Context)
    {
        if (Set) return 0;
        lua_pushinteger(L, 0);
        return 1;
    }
    uint64& Selection = Ignore ? Context->SelectedIgnore : Context->SelectedFriend;
    if (Set)
    {
        const auto* Row = FindContact(L, Ignore);
        Selection = Row ? Row->Guid : 0;
        return 0;
    }
    lua_pushinteger(L, Rows(L, Ignore).IndexOfByPredicate([=](const auto& Row) { return Row.Guid == Selection; }) + 1);
    return 1;
}
}
#endif

void WowLuaApi::RegisterSocialApi(lua_State* L)
{
#if __has_include("lua.h")
    lua_register(L, "ShowFriends", ShowFriends);
    lua_register(L, "RandomRoll", RandomRoll);
    lua_register(L, "SetOptOutOfLoot", SetOptOutOfLoot);
    lua_register(L, "GetOptOutOfLoot", [](lua_State* S) {
        const auto* Net = Connection(S);
        if (Net && Net->PacketHandler.bPassOnGroupLoot) lua_pushnumber(S, 1);
        else lua_pushnil(S);
        return 1;
    });
    lua_register(L, "GetNumFriends", [](lua_State* S) -> int {
        const auto& List = Rows(S, false);
        int32 Online = 0;
        for (const auto& Row : List) if (Row.bConnected) ++Online;
        lua_pushinteger(S, List.Num());
        lua_pushinteger(S, Online);
        return 2;
    });
    lua_register(L, "GetFriendInfo", GetFriendInfo);
    lua_register(L, "AddFriend", [](lua_State* S) { return AddContact(S, false); });
    lua_register(L, "RemoveFriend", [](lua_State* S) { return RemoveContact(S, false); });
    lua_register(L, "AddOrRemoveFriend", [](lua_State* S) { return FindContact(S, false) ? RemoveContact(S, false) : AddContact(S, false); });
    lua_register(L, "SetFriendNotes", SetFriendNotes);
    lua_register(L, "GetSelectedFriend", [](lua_State* S) { return SelectContact(S, false, false); });
    lua_register(L, "SetSelectedFriend", [](lua_State* S) { return SelectContact(S, false, true); });
    lua_register(L, "GetNumIgnores", [](lua_State* S) { lua_pushinteger(S, Rows(S, true).Num()); return 1; });
    lua_register(L, "GetIgnoreName", [](lua_State* S) {
        const auto* Row = FindContact(S, true);
        if (Row && !Row->Name.IsEmpty()) lua_pushstring(S, TCHAR_TO_UTF8(*Row->Name)); else lua_getglobal(S, "UNKNOWN");
        return 1;
    });
    lua_register(L, "AddIgnore", [](lua_State* S) { return AddContact(S, true); });
    lua_register(L, "DelIgnore", [](lua_State* S) { return RemoveContact(S, true); });
    lua_register(L, "AddOrDelIgnore", [](lua_State* S) { return FindContact(S, true) ? RemoveContact(S, true) : AddContact(S, true); });
    lua_register(L, "SetSelectedIgnore", [](lua_State* S) { return SelectContact(S, true, true); });
    lua_register(L, "GetSelectedIgnore", [](lua_State* S) { return SelectContact(S, true, false); });
#endif
}

void WowLuaApi::UpdateSocialState(lua_State* L)
{
#if __has_include("lua.h")
    auto* Context = GetContext(L);
    if (!Context || !Context->ConnectionManager || !Context->EventSystem) return;
    auto& Handler = Context->ConnectionManager->PacketHandler;
    ReportRandomRolls(L, *Context);
    if (Context->FriendRevision != Handler.FriendRevision)
    {
        Context->FriendRevision = Handler.FriendRevision;
        Context->EventSystem->FireEvent(TEXT("FRIENDLIST_UPDATE"));
    }
    if (Context->IgnoreRevision != Handler.IgnoreRevision)
    {
        Context->IgnoreRevision = Handler.IgnoreRevision;
        Context->EventSystem->FireEvent(TEXT("IGNORELIST_UPDATE"));
    }
    auto Notices = MoveTemp(Handler.ContactNotices);
    for (const auto& Notice : Notices)
    {
        FString Name = Handler.PlayerNameCache.FindRef(Notice.NameGuid);
        const bool Missing = Handler.MissingContactNames.Contains(Notice.NameGuid);
        if (Notice.NameGuid && Name.IsEmpty() && !Missing)
        {
            Handler.ContactNotices.Add(Notice);
            continue;
        }
        if (const auto* Identity = Handler.PlayerIdentities.Find(Notice.NameGuid); Identity && !Identity->Realm.IsEmpty() && !Name.IsEmpty())
            Name += TEXT("-") + Identity->Realm;
        const FString Text = ContactNoticeText(L, Notice.Result, Name, Missing);
        if (!Text.IsEmpty()) Context->EventSystem->FireChatMessage(0, 0, 0, FString(), Text, FString());
    }
#endif
}
