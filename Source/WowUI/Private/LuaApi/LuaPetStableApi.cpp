#include "LuaApiRegistry.h"
#include "Formats/Dbc/DbcStore.h"
#include "WowConnectionManager.h"
#include "WowFrameManager.h"

#if __has_include("lua.h")
extern "C" {
#include "lua.h"
#include "lauxlib.h"
}

namespace
{
const FWowPlayerEntity* LocalPlayer(const FWowLuaContext* Context)
{
    return Context && Context->EntityManager ? Context->EntityManager->GetLocalPlayer() : nullptr;
}

const FWowEntity* CurrentPet(const FWowLuaContext* Context, const FWowPlayerEntity* Player)
{
    if (!Player) return nullptr;
    const uint64 Charm = Player->GetField64(UnitField::CHARM);
    return Context->EntityManager->FindUnit(Charm ? Charm : Player->GetField64(UnitField::SUMMON));
}

const FWowEntity* HunterPet(const FWowLuaContext* Context)
{
    const auto* Player = LocalPlayer(Context);
    if (!Player || Player->GetClassId() != 3) return nullptr;
    const auto* Pet = CurrentPet(Context, Player);
    return Pet && Pet->GetField(UnitField::PETNUMBER) && Pet->GetField64(UnitField::CREATEDBY) == Player->Guid ? Pet : nullptr;
}

uint32 HunterPetFamily(const FWowLuaContext* Context)
{
    const auto* Pet = HunterPet(Context);
    if (!Pet || !Context->ConnectionManager) return 0;
    const auto& Packets = Context->ConnectionManager->PacketHandler;
    const uint32 Family = Packets.CreatureFamilies.FindRef(Pet->Entry);
    return Family ? Family : Packets.PetActionBar.PetGuid == Pet->Guid ? Packets.PetActionBar.Family : 0;
}

bool ActivePetSelected(FWowLuaContext* Context)
{
    if (!Context || !Context->StableSelectedPetGuid) return false;
    const auto* Pet = HunterPet(Context);
    if (Pet && Pet->Guid == Context->StableSelectedPetGuid) return true;
    Context->StableSelectedPetGuid = 0;
    return false;
}

void Register(lua_State* L, const char* Name, lua_CFunction Function)
{
    lua_pushcfunction(L, Function);
    lua_setglobal(L, Name);
}

int PushPetPermission(lua_State* L, uint8 Flag)
{
    const auto* Context = WowLuaApi::GetContext(L);
    const auto* Player = LocalPlayer(Context);
    const auto* Pet = CurrentPet(Context, Player);
    if (Pet && Pet->GetField64(UnitField::SUMMONEDBY) == Player->Guid && (Pet->GetFieldByte(UnitField::BYTES_2, 2) & Flag))
        lua_pushinteger(L, 1);
    else lua_pushnil(L);
    return 1;
}
}

void WowLuaApi::RegisterPetStableApi(lua_State* L)
{
    // FrameXML updates PetStable even while its panel is closed. A closed
    // panel has no realm-provided stable slot snapshot, and slot zero may
    // still show the local player's currently summoned hunter pet.
    Register(L, "GetNumStableSlots", [](lua_State* State)->int { lua_pushinteger(State, 0); return 1; });
    Register(L, "GetNumStablePets", [](lua_State* State)->int { lua_pushinteger(State, 0); return 1; });
    Register(L, "IsAtStableMaster", [](lua_State* State)->int { lua_pushboolean(State, false); return 1; });
    Register(L, "GetNextStableSlotCost", [](lua_State* State)->int { lua_pushinteger(State, FDbcStore::Get().StableSlotPrice(1)); return 1; });
    Register(L, "GetStablePetInfo", [](lua_State* State)->int {
        luaL_checknumber(State, 1);
        lua_pushnil(State);
        lua_pushnil(State);
        lua_pushinteger(State, 0);
        return 3;
    });
    Register(L, "GetStablePetFoodTypes", [](lua_State* State)->int { luaL_checknumber(State, 1); return 0; });
    Register(L, "GetSelectedStablePet", [](lua_State* State)->int {
        lua_pushinteger(State, ActivePetSelected(GetContext(State)) ? 0 : -1);
        return 1;
    });
    Register(L, "ClickStablePet", [](lua_State* State)->int {
        const double Index = luaL_checknumber(State, 1);
        if (auto* Context = GetContext(State))
        {
            const auto* Pet = Index == 0 ? HunterPet(Context) : nullptr;
            Context->StableSelectedPetGuid = Pet ? Pet->Guid : 0;
        }
        lua_pushinteger(State, 1);
        return 1;
    });
    Register(L, "SetPetStablePaperdoll", [](lua_State* State)->int {
        luaL_checktype(State, 1, LUA_TTABLE);
        auto* Context = GetContext(State);
        if (!Context || !Context->FrameManager) return 0;
        lua_getfield(State, 1, "__handle");
        const int64 Handle = lua_tointeger(State, -1);
        lua_pop(State, 1);
        const auto* Definition = Context->FrameManager->GetFrameDef(Handle);
        if (!Definition || Definition->Type != EWowFrameType::PlayerModel || !Context->FrameManager->OnUnitModel) return 0;
        const auto* Pet = ActivePetSelected(Context) ? HunterPet(Context) : nullptr;
        Context->FrameManager->OnUnitModel(Handle, Pet ? Pet->Guid : 0);
        return 0;
    });
    Register(L, "ClosePetStables", [](lua_State*)->int { return 0; });
    Register(L, "GetPetExperience", [](lua_State* State)->int {
        const auto* Pet = HunterPet(GetContext(State));
        lua_pushinteger(State, Pet ? Pet->GetField(UnitField::PET_EXPERIENCE) : 0);
        lua_pushinteger(State, Pet ? Pet->GetField(UnitField::PET_NEXT_LEVEL_XP) : 0);
        return 2;
    });
    Register(L, "GetPetHappiness", [](lua_State* State)->int {
        const auto* Pet = HunterPet(GetContext(State));
        const auto* Personality = FDbcStore::Get().HunterPetPersonality();
        if (!Pet || !Personality)
        {
            lua_pushnil(State);
            lua_pushnumber(State, 100);
            return 2;
        }
        const uint32 Happiness = Pet->GetField(UnitField::POWER5);
        int32 Index = 0;
        while (Index < 2 && Happiness >= Personality->Threshold[Index + 1]) ++Index;
        lua_pushinteger(State, Index + 1);
        lua_pushnumber(State, Personality->Damage[Index] * 100.0f);
        return 2;
    });
    Register(L, "GetPetSpellBonusDamage", [](lua_State* State)->int {
        const auto* Player = LocalPlayer(GetContext(State));
        lua_pushinteger(State, Player ? int32(Player->GetField(PlayerField::PET_SPELL_POWER)) : 0);
        return 1;
    });
    Register(L, "PetCanBeRenamed", [](lua_State* State)->int { return PushPetPermission(State, 1); });
    Register(L, "PetCanBeAbandoned", [](lua_State* State)->int { return PushPetPermission(State, 2); });
    Register(L, "GetPetIcon", [](lua_State* State)->int {
        const auto* Family = FDbcStore::Get().CreatureFamilies().GetById(HunterPetFamily(GetContext(State)));
        if (Family && !Family->Icon.IsEmpty()) lua_pushstring(State, TCHAR_TO_UTF8(*Family->Icon));
        else lua_pushnil(State);
        return 1;
    });
    Register(L, "GetPetTalentTree", [](lua_State* State)->int {
        const auto& Tabs = FDbcStore::Get().TalentTabs();
        const auto* Family = Tabs.PetFamily(HunterPetFamily(GetContext(State)));
        if (Family && Family->TalentType >= 0 && Family->TalentType < 32)
            for (const auto& Tab : Tabs.GetAll())
                if (Tab.PetTalentMask & (1u << Family->TalentType))
                {
                    lua_pushstring(State, TCHAR_TO_UTF8(*Tab.Name));
                    return 1;
                }
        lua_pushnil(State);
        return 1;
    });
    Register(L, "GetPetFoodTypes", [](lua_State* State)->int {
        const auto& Dbc = FDbcStore::Get();
        const auto* Family = Dbc.CreatureFamilies().GetById(HunterPetFamily(GetContext(State)));
        if (!Family) return 0;
        int32 Num = 0;
        for (uint32 Food = 1; Food <= 32; ++Food)
            if (Family->FoodMask & (1u << (Food - 1)))
                if (const auto* Name = Dbc.PetFoodName(Food))
                {
                    lua_pushstring(State, TCHAR_TO_UTF8(**Name));
                    ++Num;
                }
        return Num;
    });
}

#else
void WowLuaApi::RegisterPetStableApi(lua_State*) {}
#endif
