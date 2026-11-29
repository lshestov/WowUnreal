#include "LuaApiRegistry.h"
#include "Formats/Dbc/DbcStore.h"
#include "WowConnectionManager.h"
#include "WowUiText.h"

#if __has_include("lua.h")
extern "C" {
#include "lua.h"
}

namespace
{
FWowPacketHandler* ItemTextPackets(lua_State* L)
{
    auto* Context = WowLuaApi::GetContext(L);
    return Context && Context->ConnectionManager ? &Context->ConnectionManager->PacketHandler : nullptr;
}

int PushItemTextString(lua_State* L, const FString* Text)
{
    if (Text) lua_pushstring(L, TCHAR_TO_UTF8(**Text));
    else lua_pushnil(L);
    return 1;
}
}

void WowLuaApi::RegisterItemTextApi(lua_State* L)
{
    lua_register(L, "ItemTextGetItem", [](lua_State* S) -> int {
        const auto* Packets = ItemTextPackets(S);
        return PushItemTextString(S, Packets && Packets->ItemText.Guid ? &Packets->ItemText.Name : nullptr);
    });
    lua_register(L, "ItemTextGetCreator", [](lua_State* S) -> int {
        const auto* Packets = ItemTextPackets(S);
        if (!Packets || !Packets->ItemText.Creator) return PushItemTextString(S, nullptr);
        const uint64 Creator = Packets->ItemText.Creator;
        if (Creator == Packets->EntityManager.LocalPlayerGuid)
        {
            const auto Name = GetContext(S)->ConnectionManager->GetCharacterName();
            if (!Name.IsEmpty()) return PushItemTextString(S, &Name);
        }
        return PushItemTextString(S, Packets->PlayerNameCache.Find(Creator));
    });
    lua_register(L, "ItemTextGetMaterial", [](lua_State* S) -> int {
        const auto* Packets = ItemTextPackets(S);
        const auto* Material = Packets && Packets->ItemText.Material
            ? FDbcStore::Get().ItemUi().PageMaterialName(Packets->ItemText.Material) : nullptr;
        return PushItemTextString(S, Material);
    });
    lua_register(L, "ItemTextGetPage", [](lua_State* S) -> int {
        const auto* Packets = ItemTextPackets(S);
        lua_pushinteger(S, Packets ? Packets->ItemText.Page + 1 : 1);
        return 1;
    });
    lua_register(L, "ItemTextGetText", [](lua_State* S) -> int {
        const auto* Packets = ItemTextPackets(S);
        const auto* Text = Packets ? Packets->GetItemTextBody() : nullptr;
        if (!Text)
        {
            lua_pushliteral(S, "");
            return 1;
        }
        const auto* Player = Packets->EntityManager.GetLocalPlayer();
        const auto* Race = Player ? FDbcStore::Get().ChrRaces().GetById(Player->GetRaceId()) : nullptr;
        const FString Rendered = WowQuestText(*Text, GetContext(S)->ConnectionManager->GetCharacterName(),
            Player ? Player->GetClassId() : 0, Race ? Race->Name : FString(), Player && Player->GetGenderId() == 1);
        return PushItemTextString(S, &Rendered);
    });
    lua_register(L, "ItemTextHasNextPage", [](lua_State* S) -> int {
        const auto* Packets = ItemTextPackets(S);
        if (Packets && Packets->HasNextItemTextPage()) lua_pushinteger(S, 1);
        else lua_pushnil(S);
        return 1;
    });
    lua_register(L, "ItemTextNextPage", [](lua_State* S) -> int {
        if (auto* Packets = ItemTextPackets(S)) Packets->MoveItemTextPage(1);
        return 0;
    });
    lua_register(L, "ItemTextPrevPage", [](lua_State* S) -> int {
        if (auto* Packets = ItemTextPackets(S)) Packets->MoveItemTextPage(-1);
        return 0;
    });
    lua_register(L, "CloseItemText", [](lua_State* S) -> int {
        if (auto* Packets = ItemTextPackets(S)) Packets->CloseItemText();
        return 0;
    });
}
#else
void WowLuaApi::RegisterItemTextApi(lua_State*) {}
#endif
