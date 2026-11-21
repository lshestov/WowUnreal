#include "LuaApiRegistry.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"
#include "WowOpcodes.h"
#include "Formats/Dbc/DbcStore.h"
#include "GameFramework/Actor.h"

#if __has_include("lua.h")
extern "C" {
#include "lua.h"
#include "lauxlib.h"
}

namespace
{
void Register(lua_State* L, const char* Name, lua_CFunction Function)
{
    lua_pushcfunction(L, Function);
    lua_setglobal(L, Name);
}

FWowTaxiData* Session(FWowLuaContext* Context)
{
    if (!Context || !Context->ConnectionManager) return nullptr;
    auto& Data = Context->ConnectionManager->PacketHandler.TaxiData;
    return Data.bTaxiWindowOpen ? &Data : nullptr;
}

uint32 NodeId(const FWowTaxiData* Data, lua_State* L)
{
    const int32 Index = int32(lua_tointeger(L, 1)) - 1;
    return Data && Data->VisibleNodes.IsValidIndex(Index) ? Data->VisibleNodes[Index] : 0;
}

FVector2D Position(const FWowTaxiData* Data, uint32 Id)
{
    if (!Data) return FVector2D::ZeroVector;
    const auto& MapDbc = FDbcStore::Get().MapUi();
    const auto* Node = Data->FindNode(Id);
    const auto* Continent = MapDbc.Continent(Data->DisplayMapId);
    if (!Node || !Continent) return FVector2D::ZeroVector;

    const auto Extent = Continent->TaxiMax - Continent->TaxiMin;
    if (Extent.X <= 0 || Extent.Y <= 0) return FVector2D::ZeroVector;
    FVector World(Node->X, Node->Y, Node->Z);
    uint32 Floor = 0;
    MapDbc.Transform(Node->MapId, World, Floor);
    return FVector2D((Continent->TaxiMax.Y - World.Y) / Extent.Y, (World.X - Continent->TaxiMin.X) / Extent.X);
}

const FWowTaxiData::FRoute* Route(const FWowTaxiData* Data, lua_State* L)
{
    return Data ? Data->Routes.Find(NodeId(Data, L)) : nullptr;
}

uint32 RouteCost(FWowLuaContext* Context, const FWowTaxiData& Data, const FWowTaxiData::FRoute& Chosen)
{
    const auto* Player = Context->EntityManager ? Context->EntityManager->GetLocalPlayer() : nullptr;
    const auto* Npc = Context->EntityManager ? Context->EntityManager->FindUnit(Data.NpcGuid) : nullptr;
    if (!Player || !Npc) return Chosen.Cost;
    const auto& Dbc = FDbcStore::Get();
    const uint32 Faction = Dbc.ItemUi().FactionForTemplate(Npc->GetFactionTemplate());
    const auto* Reputation = Dbc.Factions().FindByPredicate([Faction](const FDbcStore::FFaction& F) { return F.Id == Faction; });
    if (!Reputation || Reputation->Index < 0) return Chosen.Cost;
    const auto& State = Context->ConnectionManager->PacketHandler.Reputations;
    const int32 Standing = Reputation->BaseFor(Player->GetRaceId(), Player->GetClassId()) +
        (State.IsValidIndex(Reputation->Index) ? State[Reputation->Index].Standing : 0);
    const int32 Discount = Standing >= 42000 ? 20 : Standing >= 21000 ? 15 : Standing >= 9000 ? 10 : Standing >= 3000 ? 5 : 0;
    uint32 Cost = 0;
    for (int32 Index = 1; Index < Chosen.Nodes.Num(); ++Index)
    {
        const auto* Paths = Dbc.TaxiNodes().PathsFrom(Chosen.Nodes[Index - 1]);
        if (!Paths) continue;
        const uint32 Destination = Chosen.Nodes[Index];
        const auto* Leg = Paths->FindByPredicate([Destination](const FTaxiNodesDbc::FPath& Path) { return Path.To == Destination; });
        if (Leg) Cost += (Leg->Cost * (100 - Discount)) / 100;
    }
    return Cost;
}

void Close(FWowLuaContext* Context)
{
    if (auto* Data = Session(Context))
    {
        Data->Clear();
        if (Context->EventSystem) Context->EventSystem->FireEvent(TEXT("TAXIMAP_CLOSED"));
    }
}

int RouteCoordinate(lua_State* L, bool bDestination, bool bY)
{
    const auto* Data = Session(WowLuaApi::GetContext(L));
    const auto* Chosen = Route(Data, L);
    const int32 Edge = int32(lua_tointeger(L, 2));
    const int32 Index = bDestination ? Edge : Edge - 1;
    const auto P = Chosen && Edge > 0 && Edge < Chosen->Nodes.Num()
        ? Position(Data, Chosen->Nodes[Index]) : FVector2D::ZeroVector;
    lua_pushnumber(L, bY ? P.Y : P.X);
    return 1;
}
}

void WowLuaApi::RegisterTaxiApi(lua_State* L)
{
    Register(L, "SetTaxiMap", [](lua_State* S)->int {
        const auto* Data = Session(GetContext(S));
        if (!Data || !(lua_istable(S, 1) || lua_isuserdata(S, 1))) return 0;
        const FString Path = FString::Printf(TEXT("Interface\\TaxiFrame\\TAXIMAP%u"), Data->DisplayMapId);
        lua_getfield(S, 1, "SetTexture");
        if (!lua_isfunction(S, -1)) return 0;
        lua_pushvalue(S, 1);
        lua_pushstring(S, TCHAR_TO_UTF8(*Path));
        lua_call(S, 2, 0);
        return 0;
    });
    Register(L, "NumTaxiNodes", [](lua_State* S)->int {
        const auto* Data = Session(GetContext(S));
        lua_pushinteger(S, Data ? Data->VisibleNodes.Num() : 0);
        return 1;
    });
    Register(L, "TaxiNodeName", [](lua_State* S)->int {
        const auto* Data = Session(GetContext(S));
        const auto* Node = Data ? Data->FindNode(NodeId(Data, S)) : nullptr;
        lua_pushstring(S, Node ? TCHAR_TO_UTF8(*Node->Name) : "INVALID");
        return 1;
    });
    Register(L, "TaxiNodeGetType", [](lua_State* S)->int {
        const auto* Data = Session(GetContext(S));
        const uint32 Id = NodeId(Data, S);
        lua_pushstring(S, !Id ? "NONE" : Id == Data->CurrentNodeId ? "CURRENT" : Data->Routes.Contains(Id) ? "REACHABLE" : "NONE");
        return 1;
    });
    Register(L, "TaxiNodePosition", [](lua_State* S)->int {
        const auto* Data = Session(GetContext(S));
        const auto P = Position(Data, NodeId(Data, S));
        lua_pushnumber(S, P.X);
        lua_pushnumber(S, P.Y);
        return 2;
    });
    Register(L, "TaxiNodeCost", [](lua_State* S)->int {
        auto* Context = GetContext(S);
        const auto* Data = Session(Context);
        const auto* Chosen = Route(Data, S);
        lua_pushinteger(S, Chosen ? RouteCost(Context, *Data, *Chosen) : 0);
        return 1;
    });
    // Route coordinates are already keyed by the supplied slot.
    Register(L, "TaxiNodeSetCurrent", [](lua_State*)->int { return 0; });
    Register(L, "GetNumRoutes", [](lua_State* S)->int {
        const auto* Chosen = Route(Session(GetContext(S)), S);
        lua_pushinteger(S, Chosen ? Chosen->Nodes.Num() - 1 : 0);
        return 1;
    });
    Register(L, "TaxiGetSrcX", [](lua_State* S)->int { return RouteCoordinate(S, false, false); });
    Register(L, "TaxiGetSrcY", [](lua_State* S)->int { return RouteCoordinate(S, false, true); });
    Register(L, "TaxiGetDestX", [](lua_State* S)->int { return RouteCoordinate(S, true, false); });
    Register(L, "TaxiGetDestY", [](lua_State* S)->int { return RouteCoordinate(S, true, true); });
    Register(L, "CloseTaxiMap", [](lua_State* S)->int { Close(GetContext(S)); return 0; });
    Register(L, "TakeTaxiNode", [](lua_State* S)->int {
        auto* Context = GetContext(S);
        const auto* Data = Session(Context);
        const auto* Chosen = Route(Data, S);
        if (!Chosen || Chosen->Nodes.Num() < 2 ||
            Context->ConnectionManager->GetState() != EWowSessionState::WorldInGame) return 0;

        const uint32 Count = uint32(Chosen->Nodes.Num());
        TArray<uint8> Payload;
        Payload.Append(reinterpret_cast<const uint8*>(&Data->NpcGuid), sizeof(Data->NpcGuid));
        if (Count > 2) Payload.Append(reinterpret_cast<const uint8*>(&Count), sizeof(Count));
        Payload.Append(reinterpret_cast<const uint8*>(Chosen->Nodes.GetData()), Chosen->Nodes.Num() * int32(sizeof(uint32)));
        Context->ConnectionManager->SendRawPacket(Count == 2 ? WowOpcode::CMSG_ACTIVATETAXI : WowOpcode::CMSG_ACTIVATETAXIEXPRESS, Payload);
        return 0;
    });
}

void WowLuaApi::UpdateTaxi(lua_State* L)
{
    auto* Context = GetContext(L);
    const auto* Data = Session(Context);
    if (!Data) return;
    const auto* Player = Context->EntityManager ? Context->EntityManager->GetLocalPlayer() : nullptr;
    if (!Player || !Player->GetHealth() || !Context->EntityManager->FindUnit(Data->NpcGuid) ||
        Context->ConnectionManager->GetState() != EWowSessionState::WorldInGame)
    {
        Close(Context);
        return;
    }
    if (Context->ResolveActor)
    {
        const auto* PlayerActor = Context->ResolveActor(Player->Guid);
        const auto* MerchantActor = Context->ResolveActor(Data->NpcGuid);
        if (IsValid(PlayerActor) && IsValid(MerchantActor) &&
            FVector::DistSquared(PlayerActor->GetActorLocation(), MerchantActor->GetActorLocation()) > FMath::Square(500.f))
            Close(Context);
    }
}
#else
void WowLuaApi::RegisterTaxiApi(lua_State*) {}
void WowLuaApi::UpdateTaxi(lua_State*) {}
#endif
