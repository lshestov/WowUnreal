#include "LuaApiRegistry.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"
#include "Formats/Dbc/DbcStore.h"
#include "WowMapUi.h"
#include "WowMinimapUi.h"
#include "Coord/WowCoordinate.h"
#include "GameFramework/Actor.h"
#include "WowOpcodes.h"

uint32 WowLuaApi::ResolveAreaId(const FWowLuaContext* C)
{
    if(!C || !C->ConnectionManager || !C->EntityManager || !C->EntityManager->GetLocalPlayer()) return 0;
    const auto& H=C->ConnectionManager->PacketHandler; const auto& Areas=FDbcStore::Get().AreaTable();
    if(C->ResolveArea) if(const auto* A=Areas.GetById(C->ResolveArea()); A && A->MapID==H.CurrentMapId) return A->ID;
    if(H.ServerAreaMapId==H.CurrentMapId)
        if(const auto* A=Areas.GetById(H.ServerAreaId?H.ServerAreaId:H.ServerZoneId); A && A->MapID==H.CurrentMapId) return A->ID;
    return 0;
}

#if __has_include("lua.h")
extern "C" {
#include "lua.h"
#include "lauxlib.h"
}
namespace
{
const FAreaTableDbcEntry* Area(lua_State* L) {return FDbcStore::Get().AreaTable().GetById(WowLuaApi::ResolveAreaId(WowLuaApi::GetContext(L)));}
const FAreaTableDbcEntry* Zone(const FAreaTableDbcEntry* A)
{
    for(int32 Depth=0;A && A->ParentAreaID && Depth<8;++Depth) A=FDbcStore::Get().AreaTable().GetById(A->ParentAreaID);
    return A;
}
void Register(lua_State* L,const char* Name,lua_CFunction Function) {lua_pushcfunction(L,Function); lua_setglobal(L,Name);}
int ZoneText(lua_State* L) {const auto* A=Zone(Area(L)); lua_pushstring(L,A?TCHAR_TO_UTF8(*A->Name):""); return 1;}
FString HomeInnText(lua_State* L)
{
    lua_getglobal(L,"HOME_INN");
    const char* Text=lua_tostring(L,-1);
    const FString Result=Text ? UTF8_TO_TCHAR(Text) : TEXT("");
    lua_pop(L,1);
    return Result;
}
bool BinderInRange(const FWowLuaContext* C,uint64 BinderGuid)
{
    if(!BinderGuid || !C || !C->EntityManager) return false;
    const auto* Player=C->EntityManager->GetLocalPlayer();
    const auto* Binder=C->EntityManager->Find(BinderGuid);
    if(!Player || !Binder || !Binder->IsUnit() || Binder->IsPlayer()) return false;
    const auto Position=[C](const FWowEntity& Unit)
    {
        if(C->ResolveActor)
            if(const auto* Actor=C->ResolveActor(Unit.Guid)) return FWowCoordinate::UEToWow(Actor->GetActorLocation());
        return Unit.Movement.Position;
    };
    const float Range=4.f+FMath::Max(0.f,Binder->GetFieldFloat(UnitField::COMBATREACH));
    return FVector::DistSquared(Position(*Player),Position(*Binder))<=FMath::Square(Range);
}
TPair<FString,FString> Names(lua_State* L)
{
    const auto* A=Area(L); const auto* Z=Zone(A); TPair<FString,FString> Result(Z?Z->Name:FString(),A && Z && A->ID!=Z->ID?A->Name:FString());
    if(auto* C=WowLuaApi::GetContext(L))
    {
        const auto& W=WowMinimapUi::View(C).Location;
        if(!W.ZoneName.IsEmpty() && W.ZoneName!=Result.Value) {Result.Key=W.ZoneName; Result.Value.Empty();}
        if(!W.SubzoneName.IsEmpty()) Result.Value=W.SubzoneName;
    }
    return Result;
}
}
void WowLuaApi::RegisterMapApi(lua_State* L)
{
    Register(L,"GetRealZoneText",ZoneText);
    Register(L,"GetZoneText",[](lua_State* S)->int {const auto N=Names(S); lua_pushstring(S,TCHAR_TO_UTF8(*N.Key)); return 1;});
    Register(L,"GetSubZoneText",[](lua_State* S)->int {const auto N=Names(S); lua_pushstring(S,TCHAR_TO_UTF8(*N.Value)); return 1;});
    Register(L,"IsSubZonePVPPOI",[](lua_State* S)->int {
        constexpr uint32 OutdoorPvpPoiFlag=0x8000;
        const auto* Subzone=Area(S);
        if(Subzone && (Subzone->Flags & OutdoorPvpPoiFlag)) lua_pushinteger(S,1);
        else lua_pushnil(S);
        return 1;
    });
    Register(L,"GetMinimapZoneText",[](lua_State* S)->int {const auto N=Names(S); lua_pushstring(S,TCHAR_TO_UTF8(*(N.Value.IsEmpty()?N.Key:N.Value))); return 1;});
    Register(L,"GetBindLocation",[](lua_State* S)->int {
        const auto* C=GetContext(S);
        const auto* A=C && C->ConnectionManager ? FDbcStore::Get().AreaTable().GetById(C->ConnectionManager->PacketHandler.BindAreaId) : nullptr;
        const FString Text=A ? A->Name : HomeInnText(S);
        lua_pushstring(S,TCHAR_TO_UTF8(*Text));
        return 1;
    });
    Register(L,"CheckBinderDist",[](lua_State* S)->int {
        auto* C=GetContext(S);
        if(C && C->ConnectionManager)
        {
            auto& H=C->ConnectionManager->PacketHandler;
            if(BinderInRange(C,H.PendingBinderGuid))
            {
                lua_pushinteger(S,1);
                return 1;
            }
            H.PendingBinderGuid=0;
        }
        lua_pushnil(S);
        return 1;
    });
    Register(L,"ConfirmBinder",[](lua_State* S)->int {
        auto* C=GetContext(S);
        if(!C || !C->ConnectionManager) return 0;
        auto& H=C->ConnectionManager->PacketHandler;
        const uint64 Guid=H.PendingBinderGuid;
        H.PendingBinderGuid=0;
        H.bShowBinderConfirmation=false;
        if(BinderInRange(C,Guid))
        {
            TArray<uint8> Data;
            Data.Append(reinterpret_cast<const uint8*>(&Guid),sizeof(Guid));
            C->ConnectionManager->SendRawPacket(WowOpcode::CMSG_BINDER_ACTIVATE,Data);
        }
        return 0;
    });
    Register(L,"GetZonePVPInfo",[](lua_State* S)->int {
        const auto* A=Area(S); const auto* Z=Zone(A); if(!A || !Z) return 0;
        const char* Type=A->Flags&0x800?"sanctuary":A->Flags&0x80?"arena":A->Flags&0x1000000?"combat":nullptr;
        if(Type) {lua_pushstring(S,Type); if(A!=Z) lua_pushinteger(S,1); else lua_pushnil(S); return 2;}
        const auto* C=GetContext(S); const auto* Player=C && C->EntityManager?C->EntityManager->GetLocalPlayer():nullptr;
        if(!C || !C->ConnectionManager || !Player) return 0;
        bool PvpRealm=false; for(const auto& R:C->ConnectionManager->GetCachedRealms()) if(R.Name==C->ConnectionManager->GetRealmName()) PvpRealm=R.Type==1 || R.Type==8;
        if(!PvpRealm && !(Z->Flags&0x10)) return 0;
        const auto* Race=FDbcStore::Get().ChrRaces().GetById(Player->GetRaceId());
        if(!Race) return 0;
        // ChrRaces uses 0 for Alliance and 1 for Horde. AreaTable uses masks.
        constexpr uint32 AllianceTeamMask=2;
        constexpr uint32 HordeTeamMask=4;
        const uint32 Team=Race->FactionGroup==1?HordeTeamMask:AllianceTeamMask;
        Type=A->Flags&0x40000?"contested":Z->Team&Team?"friendly":Z->Team && Z->Team!=6?"hostile":"contested";
        lua_pushstring(S,Type); lua_pushnil(S);
        const char* Faction=Z->Team==AllianceTeamMask?"FACTION_ALLIANCE":Z->Team==HordeTeamMask?"FACTION_HORDE":nullptr;
        if(Faction) {lua_getglobal(S,Faction); if(!lua_isstring(S,-1)) {lua_pop(S,1); lua_pushstring(S,"");}} else lua_pushstring(S,""); return 3;
    });
}
void WowLuaApi::UpdateMapState(lua_State* L)
{
    auto* C=GetContext(L); if(!C || !C->ConnectionManager || C->ConnectionManager->GetState()!=EWowSessionState::WorldInGame || !C->EventSystem) return;
    C->ConnectionManager->RequestQuestPois();
    C->ConnectionManager->UpdateCorpseMarkers();
    auto& H=C->ConnectionManager->PacketHandler; auto& V=WowMapUi::View(C);
    if(H.bShowBinderConfirmation)
    {
        H.bShowBinderConfirmation=false;
        if(BinderInRange(C,H.PendingBinderGuid))
        {
            const auto* Subzone=Area(L);
            C->EventSystem->FireEvent(TEXT("CONFIRM_BINDER"),{Subzone ? Subzone->Name : HomeInnText(L)});
        }
        else H.PendingBinderGuid=0;
    }
    const auto* Player=C->EntityManager?C->EntityManager->GetLocalPlayer():nullptr;
    uint32 Explored=0,Quests=0,ObjectiveNames=0;
    if(Player) {for(int32 I=0;I<128;++I) Explored=HashCombineFast(Explored,Player->GetField(PlayerField::BASE+0x037D+I)); for(int32 I=0;I<125;++I) Quests=HashCombineFast(Quests,Player->GetField(PlayerField::BASE+0x000A+I));}
    for(const auto& Q:H.QuestLog)
    {
        const auto* T=H.QuestTemplates.Find(Q.QuestId); Quests=HashCombineFast(Quests,T?T->Id:0); if(!T) continue;
        for (int32 Index=0; Index<4; ++Index) if(T->CreatureId[Index] && T->ObjectiveText[Index].IsEmpty())
        {
            if (const auto* Name=WowMapUi::QuestObjectiveName(C,T->CreatureId[Index]))
                ObjectiveNames=HashCombineFast(ObjectiveNames,GetTypeHash(*Name));
        }
        for(uint32 Id:T->ItemId) if(Id) {if(const auto* Item=H.ItemTemplates.Find(Id)) ObjectiveNames=HashCombineFast(ObjectiveNames,GetTypeHash(Item->Name));}
    }
    const bool MapChanged=V.WorldRevision!=H.WorldStateRevision || V.PoiRevision!=H.MapPoiRevision || V.ExplorationHash!=Explored;
    const bool NamesChanged=V.ObjectiveNamesHash!=ObjectiveNames;
    const bool QuestChanged=V.QuestRevision!=H.QuestPoiRevision || V.QuestHash!=Quests || NamesChanged;
    V.ObjectiveNamesHash=ObjectiveNames;
    V.WorldRevision=H.WorldStateRevision; V.PoiRevision=H.MapPoiRevision; V.ExplorationHash=Explored; V.QuestRevision=H.QuestPoiRevision; V.QuestHash=Quests;
    if(MapChanged) C->EventSystem->FireEvent(TEXT("WORLD_MAP_UPDATE"));
    if(NamesChanged) C->EventSystem->FireEvent(TEXT("QUEST_LOG_UPDATE"));
    if(QuestChanged) C->EventSystem->FireEvent(TEXT("QUEST_POI_UPDATE"));
    const auto* A=Area(L); const auto* Z=Zone(A); if(!A || !Z) return;
    const uint32 WmoHash=WowMinimapUi::View(C).WmoHash;
    const bool AreaChanged=C->LastAreaId!=A->ID || C->LastWmoHash!=WmoHash,ZoneChanged=C->LastZoneId!=Z->ID;
    C->LastAreaId=A->ID; C->LastZoneId=Z->ID;
    C->LastWmoHash=WmoHash;
    if(ZoneChanged)
    {
        TArray<uint8> Data; Data.Append(reinterpret_cast<const uint8*>(&Z->ID),4); C->ConnectionManager->SendRawPacket(0x1F4,Data);
        C->EventSystem->FireEvent(TEXT("ZONE_CHANGED_NEW_AREA"));
    }
    if(AreaChanged) {C->EventSystem->FireEvent(TEXT("ZONE_CHANGED")); C->EventSystem->FireEvent(TEXT("MINIMAP_ZONE_CHANGED"));}
}
#else
void WowLuaApi::RegisterMapApi(lua_State*) {}
void WowLuaApi::UpdateMapState(lua_State*) {}
#endif
