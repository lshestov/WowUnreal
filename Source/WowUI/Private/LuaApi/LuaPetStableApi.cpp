#include "LuaApiRegistry.h"
#include "Formats/Dbc/DbcStore.h"
#include "WowConnectionManager.h"
#include "WowFrameManager.h"
#include "WowLuaVM.h"
#include "WowOpcodes.h"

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

FWowPacketHandler* StablePackets(FWowLuaContext* Context)
{
    return Context && Context->ConnectionManager ? &Context->ConnectionManager->PacketHandler : nullptr;
}

const FCreatureFamilyDbcEntry* StableFamily(const FWowPacketHandler* Packets, const FWowPacketHandler::FStablePet* Pet)
{
    return Pet ? FDbcStore::Get().CreatureFamilies().GetById(Packets->CreatureFamilies.FindRef(Pet->Entry)) : nullptr;
}

const FString* StableFamilyTalent(uint32 FamilyId)
{
    const auto& Tabs = FDbcStore::Get().TalentTabs();
    const auto* Family = Tabs.PetFamily(FamilyId);
    if (Family && Family->TalentType >= 0 && Family->TalentType < 32)
        for (const auto& Tab : Tabs.GetAll())
            if (Tab.PetTalentMask & (1u << Family->TalentType)) return &Tab.Name;
    return nullptr;
}

int PushStableFoodTypes(lua_State* State, const FCreatureFamilyDbcEntry* Family)
{
    if (!Family) return 0;
    int32 Num = 0;
    for (uint32 Food = 1; Food <= 32; ++Food)
        if (Family->FoodMask & (1u << (Food - 1)))
            if (const auto* Name = FDbcStore::Get().PetFoodName(Food))
            {
                lua_pushstring(State, TCHAR_TO_UTF8(**Name));
                ++Num;
            }
    return Num;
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

int PushPetPermission(lua_State* L, bool bAllowed)
{
    if (bAllowed) lua_pushinteger(L, 1);
    else lua_pushnil(L);
    return 1;
}
}

void WowLuaApi::RegisterPetStableApi(lua_State* L)
{
    Register(L, "GetNumStableSlots", [](lua_State* State)->int {
        const auto* Packets = StablePackets(GetContext(State));
        lua_pushinteger(State, Packets ? Packets->Stable.Slots : 0);
        return 1;
    });
    Register(L, "GetNumStablePets", [](lua_State* State)->int {
        const auto* Packets = StablePackets(GetContext(State));
        lua_pushinteger(State, Packets ? Packets->Stable.Stored.Num() : 0);
        return 1;
    });
    Register(L, "IsAtStableMaster", [](lua_State* State)->int {
        const auto* Packets = StablePackets(GetContext(State));
        lua_pushboolean(State, Packets && Packets->Stable.Guid && Packets->Stable.Guid != Packets->EntityManager.LocalPlayerGuid);
        return 1;
    });
    Register(L, "GetNextStableSlotCost", [](lua_State* State)->int {
        const auto* Packets = StablePackets(GetContext(State));
        const int32 Slots = Packets ? Packets->Stable.Slots : 0;
        lua_pushinteger(State, Slots < 4 ? FDbcStore::Get().StableSlotPrice(Slots + 1) : 0);
        return 1;
    });
    Register(L, "GetStablePetInfo", [](lua_State* State)->int {
        const int32 Index = luaL_checkinteger(State, 1);
        const auto* Packets = StablePackets(GetContext(State));
        const auto* Pet = Packets ? Packets->Stable.GetPet(Index) : nullptr;
        if (const auto* Family = StableFamily(Packets, Pet))
        {
            lua_pushstring(State, TCHAR_TO_UTF8(*Family->Icon));
            lua_pushstring(State, TCHAR_TO_UTF8(*Pet->Name));
            lua_pushinteger(State, Pet->Level);
            lua_pushstring(State, TCHAR_TO_UTF8(*Family->Name));
            const auto* Talent = StableFamilyTalent(Family->ID);
            lua_pushstring(State, Talent ? TCHAR_TO_UTF8(**Talent) : "");
            return 5;
        }
        lua_pushnil(State);
        lua_pushnil(State);
        lua_pushinteger(State, 0);
        return 3;
    });
    Register(L, "GetStablePetFoodTypes", [](lua_State* State)->int {
        const int32 Index = luaL_checkinteger(State, 1);
        const auto* Packets = StablePackets(GetContext(State));
        return PushStableFoodTypes(State, StableFamily(Packets, Packets ? Packets->Stable.GetPet(Index) : nullptr));
    });
    Register(L, "GetSelectedStablePet", [](lua_State* State)->int {
        auto* Context = GetContext(State);
        const auto* Packets = StablePackets(Context);
        lua_pushinteger(State, Packets && Packets->Stable.Guid ? Packets->Stable.GetSelectedIndex() : ActivePetSelected(Context) ? 0 : -1);
        return 1;
    });
    Register(L, "PickupStablePet", [](lua_State* State)->int {
        const int32 Index = luaL_checkinteger(State, 1);
        auto* Context = GetContext(State);
        auto* Packets = StablePackets(Context);
        if (Packets && !Context->ConnectionManager->HasCursorPayload())
            if (const auto* Pet = Packets->Stable.GetPet(Index))
                if (const auto* Family = StableFamily(Packets, Pet)) Context->ConnectionManager->PickupStablePetCursor(Pet->Number, Family->Icon);
        return 0;
    });
    Register(L, "ClickStablePet", [](lua_State* State)->int {
        const int32 Index = luaL_checkinteger(State, 1);
        auto* Context = GetContext(State);
        if (auto* Packets = StablePackets(Context); Packets && Packets->Stable.Guid)
        {
            auto& Stable = Packets->Stable;
            const auto* Target = Stable.GetPet(Index);
            if (const uint32 Held = Context->ConnectionManager->GetCursorStablePet())
            {
                const int32 From = Stable.FindPetIndex(Held);
                Context->ConnectionManager->ClearCursorPayload();
                if (From > 0 && Index == 0)
                    Packets->RequestStableAction(HunterPet(Context) ? WowOpcode::CMSG_STABLE_SWAP_PET : WowOpcode::CMSG_UNSTABLE_PET, Held);
                else if (From == 0 && Index > 0 && Index <= Stable.Slots)
                {
                    if (Target) Packets->RequestStableAction(WowOpcode::CMSG_STABLE_SWAP_PET, Target->Number);
                    else Packets->RequestStableAction(WowOpcode::CMSG_STABLE_PET);
                }
                lua_pushnil(State);
                return 1;
            }
            Stable.SelectedNumber = Target ? Target->Number : 0;
        }
        else if (Context)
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
        if (const auto* Packets = StablePackets(Context); Packets && Packets->Stable.Guid)
        {
            const int32 Index = Packets->Stable.GetSelectedIndex();
            if (const auto* Pet = Index == 0 ? HunterPet(Context) : nullptr)
            {
                Context->FrameManager->OnUnitModel(Handle, Pet->Guid);
                return 0;
            }
            if (const auto* Pet = Packets->Stable.GetPet(Index); Pet && Context->FrameManager->OnCreatureModel)
                if (const auto* Details = Packets->CreatureQueryDetails.Find(Pet->Entry))
                    for (const uint32 Display : Details->DisplayIds)
                        if (Display)
                        {
                            Context->FrameManager->OnCreatureModel(Handle, Display);
                            return 0;
                        }
            Context->FrameManager->OnUnitModel(Handle, 0);
        }
        else
        {
            const auto* Pet = ActivePetSelected(Context) ? HunterPet(Context) : nullptr;
            Context->FrameManager->OnUnitModel(Handle, Pet ? Pet->Guid : 0);
        }
        return 0;
    });
    Register(L, "ClosePetStables", [](lua_State* State)->int {
        if (auto* Packets = StablePackets(GetContext(State))) Packets->CloseStable();
        return 0;
    });
    Register(L, "BuyStableSlot", [](lua_State* State)->int {
        auto* Packets = StablePackets(GetContext(State));
        if (Packets && Packets->Stable.Slots < 4 && Packets->Stable.Guid != Packets->EntityManager.LocalPlayerGuid)
            Packets->RequestStableAction(WowOpcode::CMSG_BUY_STABLE_SLOT);
        return 0;
    });
    Register(L, "StablePet", [](lua_State* State)->int {
        auto* Packets = StablePackets(GetContext(State));
        if (Packets && Packets->Stable.Active.IsSet() && Packets->Stable.Stored.Num() < Packets->Stable.Slots)
            Packets->RequestStableAction(WowOpcode::CMSG_STABLE_PET);
        return 0;
    });
    Register(L, "UnstablePet", [](lua_State* State)->int {
        const int32 Index = luaL_checkinteger(State, 1);
        auto* Context = GetContext(State);
        if (auto* Packets = StablePackets(Context); Packets && Index > 0 && !CurrentPet(Context, LocalPlayer(Context)))
            if (const auto* Pet = Packets->Stable.GetPet(Index)) Packets->RequestStableAction(WowOpcode::CMSG_UNSTABLE_PET, Pet->Number);
        return 0;
    });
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
    Register(L, "PetCanBeRenamed", [](lua_State* State)->int {
        const auto* Packets = StablePackets(GetContext(State));
        return PushPetPermission(State, Packets && Packets->CanRenameHunterPet());
    });
    Register(L, "PetCanBeAbandoned", [](lua_State* State)->int {
        const auto* Packets = StablePackets(GetContext(State));
        return PushPetPermission(State, Packets && Packets->CanAbandonHunterPet());
    });
    Register(L, "PetRename", [](lua_State* State)->int {
        size_t Length = 0;
        const char* Name = luaL_checklstring(State, 1, &Length);
        if (auto* Packets = StablePackets(GetContext(State)); Packets && Length == static_cast<size_t>(FCStringAnsi::Strlen(Name)))
            Packets->RenameHunterPet(UTF8_TO_TCHAR(Name));
        return 0;
    });
    Register(L, "PetAbandon", [](lua_State* State)->int {
        if (auto* Packets = StablePackets(GetContext(State))) Packets->AbandonHunterPet();
        return 0;
    });
    Register(L, "GetPetIcon", [](lua_State* State)->int {
        const auto* Family = FDbcStore::Get().CreatureFamilies().GetById(HunterPetFamily(GetContext(State)));
        if (Family && !Family->Icon.IsEmpty()) lua_pushstring(State, TCHAR_TO_UTF8(*Family->Icon));
        else lua_pushnil(State);
        return 1;
    });
    Register(L, "GetPetTalentTree", [](lua_State* State)->int {
        const auto* Talent = StableFamilyTalent(HunterPetFamily(GetContext(State)));
        if (Talent) lua_pushstring(State, TCHAR_TO_UTF8(**Talent));
        else lua_pushnil(State);
        return 1;
    });
    Register(L, "GetPetFoodTypes", [](lua_State* State)->int {
        return PushStableFoodTypes(State, FDbcStore::Get().CreatureFamilies().GetById(HunterPetFamily(GetContext(State))));
    });
}

void WowLuaApi::InstallHunterPetDialogs(FWowLuaVM& Lua)
{
    Lua.ExecuteString(TEXT(R"LUA(
        if not StaticPopupDialogs then return end

        local function protect(which, canAct)
            local dialog = StaticPopupDialogs[which]
            if not dialog then return end
            local shown, hidden = dialog.OnShow, dialog.OnHide
            local accept, update, enter = dialog.OnAccept, dialog.OnUpdate, dialog.EditBoxOnEnterPressed
            local function stillOwnsPet(frame)
                local guid = frame.wowUnrealPetGuid
                return guid and guid == UnitGUID('pet') and canAct()
            end
            dialog.OnShow = function(self, ...)
                self.wowUnrealPetGuid = canAct() and UnitGUID('pet') or nil
                if shown then return shown(self, ...) end
            end
            dialog.OnHide = function(self, ...)
                self.wowUnrealPetGuid = nil
                if hidden then return hidden(self, ...) end
            end
            dialog.OnAccept = function(self, ...)
                if stillOwnsPet(self) then return accept(self, ...) end
            end
            dialog.OnUpdate = function(self, ...)
                if not stillOwnsPet(self) then self:Hide()
                elseif update then return update(self, ...) end
            end
            if enter then
                dialog.EditBoxOnEnterPressed = function(self, ...)
                    local frame = self:GetParent()
                    if stillOwnsPet(frame) then return enter(self, ...) end
                    frame:Hide()
                end
            end
        end

        local function canRename()
            return PetCanBeAbandoned() and PetCanBeRenamed()
        end
        protect('RENAME_PET', canRename)
        protect('PETRENAMECONFIRM', canRename)
        protect('ABANDON_PET', PetCanBeAbandoned)
    )LUA"), TEXT("=hunter_pet_dialogs"));
}

#else
void WowLuaApi::RegisterPetStableApi(lua_State*) {}
void WowLuaApi::InstallHunterPetDialogs(FWowLuaVM&) {}
#endif
