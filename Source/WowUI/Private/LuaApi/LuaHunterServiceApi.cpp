#include "LuaApiRegistry.h"
#include "Coord/WowCoordinate.h"
#include "Formats/Dbc/DbcStore.h"
#include "GameFramework/Actor.h"
#include "WowConnectionManager.h"

#if __has_include("lua.h")
extern "C" {
#include "lua.h"
#include "lauxlib.h"
}

namespace
{
FWowPacketHandler* Packets(lua_State* State)
{
    auto* Context = WowLuaApi::GetContext(State);
    return Context && Context->ConnectionManager ? &Context->ConnectionManager->PacketHandler : nullptr;
}

bool TalentMasterInRange(lua_State* State, uint64 Guid)
{
    auto* Context = WowLuaApi::GetContext(State);
    if (!Guid || !Context || !Context->EntityManager) return false;
    const auto* Player = Context->EntityManager->GetLocalPlayer();
    const auto* Trainer = Context->EntityManager->Find(Guid);
    if (!Player || !Trainer || !Trainer->IsUnit() || Trainer->IsPlayer()) return false;
    const auto Position = [Context](const FWowEntity& Unit)
    {
        if (Context->ResolveActor)
            if (const auto* Actor = Context->ResolveActor(Unit.Guid)) return FWowCoordinate::UEToWow(Actor->GetActorLocation());
        return Unit.Movement.Position;
    };
    const float Range = 4.0f + Trainer->GetFieldFloat(UnitField::COMBATREACH);
    return FVector::DistSquared(Position(*Player), Position(*Trainer)) <= FMath::Square(Range);
}

void Register(lua_State* State, const char* Name, lua_CFunction Function)
{
    lua_pushcfunction(State, Function);
    lua_setglobal(State, Name);
}
}

void WowLuaApi::RegisterHunterServiceApi(lua_State* State)
{
    Register(State, "GetSummonConfirmTimeLeft", [](lua_State* S)->int
    {
        const auto* Handler = Packets(S);
        lua_pushnumber(S, Handler ? FMath::FloorToDouble(Handler->SummonTimeLeft()) : 0.0);
        return 1;
    });
    Register(State, "GetSummonConfirmSummoner", [](lua_State* S)->int
    {
        auto* Handler = Packets(S);
        FString Name;
        if (Handler) Name = Handler->PlayerNameCache.FindRef(Handler->SummonOffer.Guid);
        lua_pushstring(S, TCHAR_TO_UTF8(*Name));
        return 1;
    });
    Register(State, "GetSummonConfirmAreaName", [](lua_State* S)->int
    {
        const auto* Handler = Packets(S);
        const auto* Area = Handler ? FDbcStore::Get().AreaTable().GetById(Handler->SummonOffer.Area) : nullptr;
        lua_pushstring(S, Area ? TCHAR_TO_UTF8(*Area->Name) : "");
        return 1;
    });
    Register(State, "PlayerCanTeleport", [](lua_State* S)->int
    {
        const auto* Handler = Packets(S);
        lua_pushboolean(S, Handler && Handler->CanAcceptSummon());
        return 1;
    });
    Register(State, "ConfirmSummon", [](lua_State* S)->int
    {
        if (auto* Handler = Packets(S)) Handler->RespondToSummon(true);
        return 0;
    });
    Register(State, "CancelSummon", [](lua_State* S)->int
    {
        if (auto* Handler = Packets(S)) Handler->RespondToSummon(false);
        return 0;
    });
    Register(State, "CheckTalentMasterDist", [](lua_State* S)->int
    {
        if (auto* Handler = Packets(S))
        {
            if (TalentMasterInRange(S, Handler->TalentWipeTrainerGuid))
            {
                lua_pushinteger(S, 1);
                return 1;
            }
            Handler->TalentWipeTrainerGuid = 0;
        }
        lua_pushnil(S);
        return 1;
    });
    Register(State, "ConfirmTalentWipe", [](lua_State* S)->int
    {
        if (auto* Handler = Packets(S); Handler && TalentMasterInRange(S, Handler->TalentWipeTrainerGuid)) Handler->ConfirmTalentWipe();
        return 0;
    });
}

#else
void WowLuaApi::RegisterHunterServiceApi(lua_State*) {}
#endif
