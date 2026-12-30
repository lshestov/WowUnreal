#include "LuaApiRegistry.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"
#include "WowMapUi.h"
#include "Formats/Dbc/DbcStore.h"

namespace
{
struct FPvpSortOrder
{
    explicit FPvpSortOrder(int32 Count)
    {
        for (int32 Column = 0; Column < Count; ++Column)
            Columns.Add({Column, false});
    }

    void Select(int32 Column)
    {
        const int32 Position = Columns.IndexOfByPredicate([Column](const FColumn& Key) { return Key.Index == Column; });
        if (Position == INDEX_NONE) return;
        auto Key = Columns[Position];
        if (Position == 0) Key.bReverse = !Key.bReverse;
        Columns.RemoveAt(Position);
        Columns.Insert(Key, 0);
    }

    template<typename FCompare>
    bool Less(FCompare&& Compare) const
    {
        for (const auto& Key : Columns)
        {
            const int32 Result = Compare(Key.Index);
            if (Result != 0) return Key.bReverse ? Result > 0 : Result < 0;
        }
        return false;
    }

private:
    struct FColumn { int32 Index; bool bReverse; };
    TArray<FColumn, TInlineAllocator<17>> Columns;
};

struct FBattlefieldScorePlayer
{
    FString Name;
    uint8 Race = 0;
    uint8 Class = 0;
};

struct FBattlefieldScoreRows
{
    FPvpSortOrder Sort{17};
    TArray<FWowPvpState::FScore> Scores;
    TArray<FBattlefieldScorePlayer> Players;
    TArray<int32> Indices;
    FWowPvpState::FTeam Teams[2];
    uint32 Revision = 0;
    int32 Winner = -1;
    bool bArena = false;
    bool bOrderDirty = true;
    bool bNotify = false;
};

struct FArenaRosterSelection
{
    uint32 Team = 0;
    uint64 Guid = 0;
};
}

struct FWowPvpUiView
{
    uint32 Revision=0,List=0,Positions=0,Arena=0,Invite=0,Result=0,World=MAX_uint32,HonorHash=0;
    uint32 Selected=0,WorldEvent=0; int32 Instance=0,Faction=-1;
    FBattlefieldScoreRows BattlefieldRows;
    FPvpSortOrder ArenaSort{7};
    FArenaRosterSelection RosterSelection[3];
    double StatusAt=0,ScoreAt=0,PositionAt=0,ListAt=0;
    TArray<uint32> Types;
    TMap<uint32,double> ArenaQueries;
    TMap<uint64,double> NameQueries;
    uint32 ArenaResult=0,Level=0;
    bool InArena=false;
    uint64 FlagPlayer = 0;
    uint32 PlayerFlags = 0;
    double FlagExpiresAt = 0;
    TSet<uint64> VisibleOpponents;
    TMap<uint64, int32> ArenaPets;
    TSet<uint64> DestroyedOpponents;
};

uint64 WowLuaApi::ArenaPetGuid(const FWowEntity* Owner)
{
    if (!Owner) return 0;
    const uint64 Charm = Owner->GetField64(UnitField::CHARM);
    return Charm ? Charm : Owner->GetField64(UnitField::SUMMON);
}

#if __has_include("lua.h")
extern "C" {
#include "lua.h"
#include "lauxlib.h"
}
namespace
{
using FBattlefield=FPvpUiDbc::FBattlefield;
FWowPvpUiView& View(FWowLuaContext* C) {if(!C->PvpUi) C->PvpUi=MakeShared<FWowPvpUiView>(); return *C->PvpUi;}
FWowPacketHandler* Handler(FWowLuaContext* C) {return C && C->ConnectionManager?&C->ConnectionManager->PacketHandler:nullptr;}
const FWowPlayerEntity* Player(FWowLuaContext* C) {return C && C->EntityManager?C->EntityManager->GetLocalPlayer():nullptr;}
const FPvpUiDbc& Data() {return FDbcStore::Get().PvpUi();}
void Reg(lua_State* L,const char* N,lua_CFunction F) {lua_pushcfunction(L,F); lua_setglobal(L,N);}
void String(lua_State* L,const FString& S) {lua_pushstring(L,TCHAR_TO_UTF8(*S));}
void Flag(lua_State* L,bool B) {if(B) lua_pushinteger(L,1); else lua_pushnil(L);}
bool Bool(lua_State* L,int32 I) {return lua_toboolean(L,I)!=0 && (!lua_isnumber(L,I) || lua_tonumber(L,I)!=0);}
struct FWire {TArray<uint8> B; template<typename T> FWire& Add(T V) {B.Append(reinterpret_cast<const uint8*>(&V),sizeof(V)); return *this;} FWire& Text(const FString& S) {FTCHARToUTF8 V(*S); B.Append(reinterpret_cast<const uint8*>(V.Get()),V.Length()+1); return *this;}};
bool Send(FWowLuaContext* C,uint32 Op,const FWire& W=FWire()) {if(!C || !C->ConnectionManager || C->ConnectionManager->GetState()!=EWowSessionState::WorldInGame) return false; C->ConnectionManager->SendRawPacket(Op,W.B); return true;}
bool ExactDuelName(lua_State* L)
{
    const int32 Type = lua_type(L, 2);
    if (Type == LUA_TBOOLEAN) return lua_toboolean(L, 2) != 0;
    if (Type == LUA_TNUMBER)
    {
        const double Value = lua_tonumber(L, 2);
        return Value >= 1.0 || Value <= -1.0;
    }
    if (Type != LUA_TSTRING) return false;
    const FString Value = UTF8_TO_TCHAR(lua_tostring(L, 2));
    if (Value.IsEmpty()) return false;
    const TCHAR First = FChar::ToLower(Value[0]);
    return (First >= '1' && First <= '9') || First == 't' || First == 'y'
        || Value.Equals(TEXT("on"), ESearchCase::IgnoreCase) || Value.Equals(TEXT("enabled"), ESearchCase::IgnoreCase);
}

uint64 FindDuelOpponent(lua_State* L, UWowConnectionManager& Connection)
{
    const char* Requested = lua_tostring(L, 1);
    const FString Text = Requested ? FString(UTF8_TO_TCHAR(Requested)).TrimStartAndEnd() : FString();
    if (Text.IsEmpty()) return uint64(Connection.GetTargetGuid());

    auto& Handler = Connection.PacketHandler;
    auto& Entities = Handler.EntityManager;
    const auto* Player = Entities.GetLocalPlayer();
    if (!Player) return 0;

    const bool bExact = ExactDuelName(L);
    if (const auto* Unit = WowLuaApi::ResolveUnitToken(L))
    {
        const auto* Name = Handler.PlayerNameCache.Find(Unit->Guid);
        // A unit token takes precedence. An actual name can still be a prefix for a closer player.
        if (bExact || !Name || !Name->Equals(Text, ESearchCase::IgnoreCase)) return Unit->Guid;
    }

    FString Name, Realm;
    if (Text.Split(TEXT("-"), &Name, &Realm))
    {
        if (!Realm.Equals(Connection.GetRealmName(), ESearchCase::IgnoreCase)) return 0;
    }
    else Name = Text;
    if (Name.IsEmpty()) return 0;

    double BestDistance = TNumericLimits<double>::Max();
    uint64 BestGuid = 0;
    for (const auto& Pair : Entities.GetAll())
    {
        if (!Pair.Value.IsValid()) continue;
        const auto& Unit = *Pair.Value;
        if (!Unit.IsPlayer() || Unit.Guid == Player->Guid || !Unit.GetHealth()) continue;
        const auto* CandidateName = Handler.PlayerNameCache.Find(Unit.Guid);
        if (!CandidateName || !(bExact ? CandidateName->Equals(Name, ESearchCase::IgnoreCase)
                                     : CandidateName->StartsWith(Name, ESearchCase::IgnoreCase))) continue;
        const double Distance = FVector::DistSquared(Player->Movement.Position, Unit.Movement.Position);
        if (Distance < BestDistance || (Distance == BestDistance && Unit.Guid < BestGuid))
        {
            BestDistance = Distance;
            BestGuid = Unit.Guid;
        }
    }
    return BestGuid;
}

uint32 Field(FWowLuaContext* C,uint32 Offset) {const auto* P=Player(C); return P?P->GetField(UnitField::END+Offset):0;}
constexpr uint32 PvpDesired = 0x200;
constexpr uint32 PvpTimer = 0x40000;

bool UpdatePlayerFlags(FWowPvpUiView& State, const FWowPlayerEntity* Local)
{
    const uint64 Guid = Local ? Local->Guid : 0;
    const uint32 Flags = Local ? Local->GetPlayerFlags() : 0;
    if (State.FlagPlayer == Guid && State.PlayerFlags == Flags) return false;
    if ((Flags & PvpTimer) && !(Flags & PvpDesired))
    {
        if (State.FlagPlayer != Guid || !(State.PlayerFlags & PvpTimer) || !State.FlagExpiresAt)
            State.FlagExpiresAt = FPlatformTime::Seconds() + 300.0;
    }
    else State.FlagExpiresAt = 0;
    State.FlagPlayer = Guid;
    State.PlayerFlags = Flags;
    return true;
}
bool Alliance(uint8 Race) {return Race==1 || Race==3 || Race==4 || Race==7 || Race==11;}
const TCHAR* ClassFile(uint8 Class) {static const TCHAR* Files[]={TEXT(""),TEXT("WARRIOR"),TEXT("PALADIN"),TEXT("HUNTER"),TEXT("ROGUE"),TEXT("PRIEST"),TEXT("DEATHKNIGHT"),TEXT("SHAMAN"),TEXT("MAGE"),TEXT("WARLOCK"),TEXT(""),TEXT("DRUID")}; return Class<UE_ARRAY_COUNT(Files)?Files[Class]:TEXT("");}
FString LocalizedClass(lua_State* L,uint8 Class)
{const int32 Top=lua_gettop(L); FString S=ClassFile(Class); lua_getglobal(L,"LOCALIZED_CLASS_NAMES_MALE"); if(lua_istable(L,-1)) {lua_getfield(L,-1,TCHAR_TO_UTF8(*S)); if(lua_isstring(L,-1)) S=UTF8_TO_TCHAR(lua_tostring(L,-1));} lua_settop(L,Top); return S;}
const FWowPvpState::FQueue* Queue(FWowLuaContext* C,int32 Index) {const auto* H=Handler(C); return H && Index>=1 && Index<=3?&H->Pvp.Queues[Index-1]:nullptr;}
const FWowPvpState::FQueue* Active(FWowLuaContext* C) {const auto* H=Handler(C); if(H) for(const auto& Q:H->Pvp.Queues) if(Q.Status==3) return &Q; return nullptr;}
uint32 Elapsed(const FWowPvpState::FQueue* Q) {return Q?uint32(FMath::Min(4294967295.,FMath::Max(0.,FPlatformTime::Seconds()-Q->At)*1000.)):0;}
bool Arena(FWowLuaContext* C) {if(const auto* Q=Active(C)) return Q->Arena!=0; const auto* H=Handler(C); const auto* M=H?FDbcStore::Get().Maps().GetById(H->CurrentMapId):nullptr; return M && M->MapType==4;}
void DeliverBattlegroundNotices(FWowLuaContext& C, FWowPacketHandler& H)
{
    auto& Notices = H.Pvp.BattlegroundNotices;
    const double Now = FPlatformTime::Seconds();
    TArray<FWowPvpState::FBattlegroundNotice> Ready;
    for (int32 Index = 0; Index < Notices.Num(); )
    {
        const auto& Notice = Notices[Index];
        const bool bReady = H.PlayerNameCache.Contains(Notice.Guid);
        if (bReady) Ready.Add(Notice);
        if (bReady || Now >= Notice.ExpiresAt || H.MissingContactNames.Contains(Notice.Guid)) Notices.RemoveAt(Index);
        else ++Index;
    }

    for (const auto& Notice : Ready)
    {
        FString Name = H.PlayerNameCache.FindRef(Notice.Guid);
        if (Name.IsEmpty()) continue;
        if (const auto* Identity = H.PlayerIdentities.Find(Notice.Guid); Identity && !Identity->Realm.IsEmpty())
            Name += TEXT("-") + Identity->Realm;
        const TCHAR* Key = Notice.bJoined ? TEXT("ERR_BG_PLAYER_JOINED_SS") : TEXT("ERR_BG_PLAYER_LEFT_S");
        FString Text = C.EventSystem->ResolveText(Key);
        if (Text == Key) continue;
        Text.ReplaceInline(TEXT("%1$s"), *Name);
        Text.ReplaceInline(TEXT("%2$s"), *Name);
        Text.ReplaceInline(TEXT("%s"), *Name);
        C.EventSystem->FireChatMessage(0, 0, 0, FString(), Text, FString());
    }
}
FString QueueName(const FWowPvpState::FQueue* Q) {if(!Q) return FString(); const auto* B=Data().Battlefield(Q->Type); if(Q->Status==3 && Q->Map) if(const auto* M=FDbcStore::Get().Maps().GetById(Q->Map)) return M->Name; return B?B->Name:FString();}
bool Eligible(FWowLuaContext* C,const FBattlefield& B) {const auto* P=Player(C); const uint32 Level=P?uint32(P->GetLevel()):0; return P && (B.Id==32?Level>=80:Level>=B.Min && (!B.Max || Level<=B.Max));}
bool Holiday(FWowLuaContext* C,const FBattlefield& B) {const auto* H=Handler(C); return H && B.Holiday && H->WorldStates.FindRef(B.Holiday)!=0;}
TArray<uint32>& Types(FWowLuaContext* C)
{
    auto& V=View(C); if(V.Types.IsEmpty()) for(const auto& B:Data().Battlefields()) if(B.Type==3) V.Types.Add(B.Id); return V.Types;
}
const FBattlefield* ByIndex(FWowLuaContext* C,int32 Index) {if(!C) return nullptr; const auto& T=Types(C); return T.IsValidIndex(Index-1)?Data().Battlefield(T[Index-1]):nullptr;}
const FBattlefield* Selected(FWowLuaContext* C) {const auto* H=Handler(C); return C?Data().Battlefield(View(C).Selected?View(C).Selected:H?H->Pvp.List.Type:0):nullptr;}
int32 Info(lua_State* L,FWowLuaContext* C,const FBattlefield* B,bool Full)
{
    if(!B) return 0; String(L,B->Name); if(Full) {const auto* P=Player(C); String(L,B->Maps.Num()?Data().Description(B->Maps[0],P && Alliance(P->GetRaceId())):FString()); lua_pushinteger(L,B->Group);}
    Flag(L,Eligible(C,*B)); Flag(L,Holiday(C,*B)); Flag(L,B->Id==32); if(!Full) lua_pushinteger(L,B->Id); return Full?6:5;
}
void ListRequest(FWowLuaContext* C,const FBattlefield* B,uint8 Source)
{if(!C || !B) return; auto& V=View(C); const double Now=FPlatformTime::Seconds(); if(V.Selected==B->Id && Now<V.ListAt) return; V.Selected=B->Id; V.Instance=0; V.ListAt=Now+.25; Send(C,0x23C,FWire().Add(B->Id).Add(Source).Add(uint8(1)));}
uint32 TeamId(FWowLuaContext* C,int32 Slot) {return Slot>=1 && Slot<=3?Field(C,0x454+(Slot-1)*7):0;}
void QueryTeam(FWowLuaContext* C,uint32 Id,bool Roster=false)
{if(!C || !Id) return; auto& At=View(C).ArenaQueries.FindOrAdd(Id); if(FPlatformTime::Seconds()<At) return; At=FPlatformTime::Seconds()+4; Send(C,0x34B,FWire().Add(Id)); if(Roster) Send(C,0x34D,FWire().Add(Id));}
int32 ScoreFaction(const FBattlefieldScoreRows& Rows, const FWowPvpState::FScore& Score, uint8 Race)
{
    if (Rows.bArena) return Score.Team;
    return Alliance(Race) ? 1 : 0;
}

struct FPvpPlayerIdentity
{
    uint8 Race;
    uint8 Class;
};

FPvpPlayerIdentity PlayerIdentity(const FWowLuaContext& Context, const FWowPacketHandler& Packets, uint64 Guid)
{
    const auto* Cached = Packets.PlayerIdentities.Find(Guid);
    FPvpPlayerIdentity Identity = Cached ? FPvpPlayerIdentity{Cached->Race, Cached->Class} : FPvpPlayerIdentity{};
    if (const auto* Unit = Context.EntityManager ? Context.EntityManager->FindPlayer(Guid) : nullptr)
    {
        if (const uint8 Race = uint8(Unit->GetRaceId())) Identity.Race = Race;
        if (const uint8 Class = uint8(Unit->GetClassId())) Identity.Class = Class;
    }
    return Identity;
}

void RefreshBattlefieldScorePlayers(const FWowLuaContext& Context, const FWowPacketHandler& Packets,
    FBattlefieldScoreRows& Rows)
{
    const auto& State = Packets.Pvp;
    const bool bNewSnapshot = Rows.Revision != State.ScoreRevision || Rows.Scores.Num() != State.Scores.Num();
    bool bChanged = bNewSnapshot;

    // Keep serving the previous complete rows while any identity in the new packet is unresolved.
    for (int32 Index = 0; Index < State.Scores.Num(); ++Index)
    {
        const uint64 Guid = State.Scores[Index].Guid;
        const FString* Name = Packets.PlayerNameCache.Find(Guid);
        const auto [Race, Class] = PlayerIdentity(Context, Packets, Guid);
        if (!Name || Name->IsEmpty() || !Race || !Class) return;

        if (!bChanged)
        {
            const auto& Player = Rows.Players[Index];
            bChanged = !Player.Name.Equals(*Name, ESearchCase::CaseSensitive) ||
                Player.Race != Race || Player.Class != Class;
        }
    }
    if (!bChanged) return;

    if (bNewSnapshot)
    {
        Rows.Revision = State.ScoreRevision;
        Rows.Scores = State.Scores;
        Rows.Teams[0] = State.Teams[0];
        Rows.Teams[1] = State.Teams[1];
        Rows.Winner = State.Winner;
        Rows.bArena = State.ScoreArena;
    }
    Rows.Players.SetNum(State.Scores.Num());
    for (int32 Index = 0; Index < State.Scores.Num(); ++Index)
    {
        const uint64 Guid = State.Scores[Index].Guid;
        const auto [Race, Class] = PlayerIdentity(Context, Packets, Guid);
        Rows.Players[Index] = {Packets.PlayerNameCache.FindChecked(Guid), Race, Class};
    }
    Rows.bOrderDirty = true;
    Rows.bNotify = true;
}

FBattlefieldScoreRows* PublishedBattlefieldScores(FWowLuaContext* Context)
{
    const auto* Packets = Handler(Context);
    if (!Packets) return nullptr;

    auto& Rows = View(Context).BattlefieldRows;
    if (Rows.Revision != Packets->Pvp.ScoreRevision || Rows.Scores.Num() != Packets->Pvp.Scores.Num())
        RefreshBattlefieldScorePlayers(*Context, *Packets, Rows);
    return &Rows;
}

void NotifyBattlefieldScores(FWowLuaContext& Context, FBattlefieldScoreRows& Rows)
{
    Rows.bNotify = false;
    if (Context.EventSystem) Context.EventSystem->FireEvent(TEXT("UPDATE_BATTLEFIELD_SCORE"));
}

int32 Descending(uint32 Left, uint32 Right)
{
    return Left == Right ? 0 : Left > Right ? -1 : 1;
}

const TArray<int32>* Scores(FWowLuaContext* Context)
{
    auto* Published = PublishedBattlefieldScores(Context);
    if (!Published) return nullptr;

    auto& Cache = *Published;
    const int32 Faction = View(Context).Faction;
    if (!Cache.bOrderDirty) return &Cache.Indices;

    Cache.bOrderDirty = false;
    Cache.Indices.Reset();
    for (int32 Index = 0; Index < Cache.Scores.Num(); ++Index)
        if (Faction < 0 || ScoreFaction(Cache, Cache.Scores[Index], Cache.Players[Index].Race) == Faction)
            Cache.Indices.Add(Index);

    Cache.Indices.StableSort([&](int32 LeftIndex, int32 RightIndex)
    {
        const auto& Left = Cache.Scores[LeftIndex];
        const auto& Right = Cache.Scores[RightIndex];
        const auto& LeftPlayer = Cache.Players[LeftIndex];
        const auto& RightPlayer = Cache.Players[RightIndex];
        return Cache.Sort.Less([&](int32 Column)
        {
            switch (Column)
            {
            case 0: return Descending(Left.Blows, Right.Blows);
            case 1: return Descending(Left.Deaths, Right.Deaths);
            case 2: return Descending(Left.Honor, Right.Honor);
            case 3: return LeftPlayer.Name.Compare(RightPlayer.Name, ESearchCase::CaseSensitive);
            case 4: return Descending(LeftPlayer.Class, RightPlayer.Class);
            case 5: return Descending(Left.Kills, Right.Kills);
            case 6: return Descending(Left.Damage, Right.Damage);
            case 7: return Descending(Left.Healing, Right.Healing);
            case 8: return Descending(ScoreFaction(Cache, Right, RightPlayer.Race), ScoreFaction(Cache, Left, LeftPlayer.Race));
            default:
                const int32 Stat = Column - 9;
                const uint32 LeftStat = Left.Extra.IsValidIndex(Stat) ? Left.Extra[Stat] : 0;
                const uint32 RightStat = Right.Extra.IsValidIndex(Stat) ? Right.Extra[Stat] : 0;
                return Descending(LeftStat, RightStat);
            }
        });
    });
    return &Cache.Indices;
}

int32 ScoreIndex(FWowLuaContext* Context, int32 Index)
{
    const auto* Rows = Scores(Context);
    return Rows && Index >= 1 && Rows->IsValidIndex(Index - 1) ? (*Rows)[Index - 1] : INDEX_NONE;
}

const FWowPvpState::FArena* ArenaTeam(FWowLuaContext* Context, int32 Slot)
{
    const auto* Packets = Handler(Context);
    const uint32 Id = TeamId(Context, Slot);
    return Packets && Id ? Packets->Pvp.ArenaTeams.Find(Id) : nullptr;
}

TArray<const FWowPvpState::FArenaMember*, TInlineAllocator<10>> ArenaRoster(lua_State* State, FWowLuaContext* Context, int32 Slot)
{
    TArray<const FWowPvpState::FArenaMember*, TInlineAllocator<10>> Rows;
    const auto* Team = ArenaTeam(Context, Slot);
    if (!Team) return Rows;

    for (const auto& Member : Team->Members) Rows.Add(&Member);
    const auto& Sort = View(Context).ArenaSort;
    Rows.StableSort([&](const FWowPvpState::FArenaMember& Left, const FWowPvpState::FArenaMember& Right)
    {
        return Sort.Less([&](int32 Column)
        {
            switch (Column)
            {
            case 0: return Left.Name.Compare(Right.Name, ESearchCase::CaseSensitive);
            case 1: return LocalizedClass(State, Left.Class).Compare(LocalizedClass(State, Right.Class), ESearchCase::IgnoreCase);
            case 2: return Descending(Left.Games, Right.Games);
            case 3: return Descending(Left.Wins, Right.Wins);
            case 4: return Descending(Left.SeasonGames, Right.SeasonGames);
            case 5: return Descending(Left.SeasonWins, Right.SeasonWins);
            case 6: return Descending(Left.Rating, Right.Rating);
            default: return 0;
            }
        });
    });
    return Rows;
}

void ReconcileArenaSelection(FWowLuaContext* Context, int32 Slot)
{
    auto& Selection = View(Context).RosterSelection[Slot - 1];
    if (!Selection.Guid) return;
    const auto* Team = ArenaTeam(Context, Slot);
    if (Selection.Team != TeamId(Context, Slot) ||
        (Team && !Team->Members.ContainsByPredicate([&](const auto& Member) { return Member.Guid == Selection.Guid; })))
        Selection = {};
}
TArray<const FPvpUiDbc::FWorldState*> WorldRows(FWowLuaContext* C,bool Stats)
{
    TArray<const FPvpUiDbc::FWorldState*> Out; const auto* H=Handler(C); if(!H) return Out;
    for(const auto& S:Data().WorldStates()) if(S.Type==2?Stats:!Stats)
        if((S.Map==MAX_uint32 || S.Map==H->CurrentMapId) && (!S.Area || S.Area==H->ServerZoneId || S.Area==H->ServerAreaId) && (Stats || (S.Variable && H->WorldStates.Contains(S.Variable)))) Out.Add(&S);
    Out.Sort([](const auto& A,const auto& B) {return A.Id<B.Id;}); return Out;
}
FString FormatState(FWowLuaContext* C,FString S)
{
    const auto* H=Handler(C); if(!H) return S;
    for(int32 I=0;I<S.Len();++I) if(S[I]==TCHAR('%')) {int32 End=I+1; while(End<S.Len() && FChar::IsDigit(S[End])) ++End; if(End>I+1 && End<S.Len() && S[End]==TCHAR('w')) {const FString V=FString::FromInt(H->WorldStates.FindRef(FCString::Atoi(*S.Mid(I+1,End-I-1)))); S=S.Left(I)+V+S.Mid(End+1); I+=V.Len()-1;}} return S;
}
int Honor(lua_State* L)
{
    auto* C=WowLuaApi::GetContext(L); const int K=lua_tointeger(L,lua_upvalueindex(1));
    if(K==0) {lua_pushinteger(L,Field(C,0x435)&0xFFFF); lua_pushinteger(L,Field(C,0x436)); return 2;}
    if(K==1) {lua_pushinteger(L,Field(C,0x435)>>16); lua_pushinteger(L,Field(C,0x437)); return 2;}
    lua_pushinteger(L,Field(C,K==2 || K==3?0x438:K==4?0x469:0x46A)); if(K==2) {lua_pushinteger(L,0); return 2;} return 1;
}
int Team(lua_State* L)
{
    auto* C=WowLuaApi::GetContext(L); auto* H=Handler(C); const int32 Slot=luaL_checkinteger(L,1); const uint32 Id=TeamId(C,Slot); if(!H || !Id) return 0; QueryTeam(C,Id,true);
    const auto* M=H->ArenaIdentities.Find(Id); const auto* T=H->Pvp.ArenaTeams.Find(Id); if(!M || !T) return 0;
    String(L,M->Name); lua_pushinteger(L,M->Size); lua_pushinteger(L,T->Rating); lua_pushinteger(L,T->Games); lua_pushinteger(L,T->Wins); lua_pushinteger(L,T->SeasonGames); lua_pushinteger(L,T->SeasonWins);
    lua_pushinteger(L,Field(C,0x454+(Slot-1)*7+3)); lua_pushinteger(L,Field(C,0x454+(Slot-1)*7+4)); lua_pushinteger(L,T->Rank); lua_pushinteger(L,Field(C,0x454+(Slot-1)*7+6));
    const auto Color=[&](uint32 V) {lua_pushnumber(L,((V>>16)&255)/255.); lua_pushnumber(L,((V>>8)&255)/255.); lua_pushnumber(L,(V&255)/255.);};
    Color(M->Background); lua_pushinteger(L,M->Emblem); Color(M->EmblemColor); lua_pushinteger(L,M->Border); Color(M->BorderColor); return 22;
}
int Port(lua_State* L)
{auto* C=WowLuaApi::GetContext(L); const auto* Q=Queue(C,luaL_checkinteger(L,1)); if(Q && Q->Status && (!Bool(L,2) || Q->Status==2)) Send(C,0x2D5,FWire().Add(Q->Arena).Add(uint8(0)).Add(Q->Type).Add(uint16(0x1F90)).Add(uint8(Bool(L,2)))); return 0;}
}
void WowLuaApi::RegisterPvpApi(lua_State* L)
{
    Reg(L, "StartDuel", [](lua_State* S) {
        const auto* Context = GetContext(S);
        if (Context && Context->ConnectionManager)
            Context->ConnectionManager->SendStartDuel(FindDuelOpponent(S, *Context->ConnectionManager));
        return 0;
    });
    Reg(L, "AcceptDuel", [](lua_State* S) {
        const auto* Context = GetContext(S);
        if (Context && Context->ConnectionManager)
        {
            auto& Connection = *Context->ConnectionManager;
            Connection.SendAcceptDuel(int64(Connection.PacketHandler.CurrentDuel.ArbiterGuid));
        }
        return 0;
    });
    Reg(L, "CancelDuel", [](lua_State* S) {
        const auto* Context = GetContext(S);
        if (Context && Context->ConnectionManager)
        {
            auto& Connection = *Context->ConnectionManager;
            Connection.SendCancelDuel(int64(Connection.PacketHandler.CurrentDuel.ArbiterGuid));
        }
        return 0;
    });
    Reg(L, "TogglePVP", [](lua_State* S) {
        Send(GetContext(S), WowOpcode::CMSG_TOGGLE_PVP);
        return 0;
    });
    Reg(L, "SetPVP", [](lua_State* S) {
        const uint8 Enabled = lua_isnumber(S, 1) ? uint8(lua_tointeger(S, 1)) : 0;
        Send(GetContext(S), WowOpcode::CMSG_TOGGLE_PVP, FWire().Add(Enabled));
        return 0;
    });
    Reg(L, "GetPVPDesired", [](lua_State* S) {
        const auto* Local = Player(GetContext(S));
        lua_pushinteger(S, Local && (Local->GetPlayerFlags() & PvpDesired) ? 1 : 0);
        return 1;
    });
    Reg(L, "IsPVPTimerRunning", [](lua_State* S) {
        const auto* Local = Player(GetContext(S));
        Flag(S, Local && (Local->GetPlayerFlags() & PvpTimer));
        return 1;
    });
    Reg(L, "GetPVPTimer", [](lua_State* S) {
        auto* Context = GetContext(S);
        const auto* Local = Player(Context);
        double Remaining = 0;
        if (Local)
        {
            const auto& State = View(Context);
            const double Now = FPlatformTime::Seconds();
            Remaining = 301000;
            if ((Local->GetPlayerFlags() & PvpTimer) && State.FlagPlayer == Local->Guid && (State.PlayerFlags & PvpTimer))
                Remaining = State.FlagExpiresAt > Now ? 1000 + (State.FlagExpiresAt - Now) * 1000 : 999;
        }
        lua_pushnumber(S, Remaining);
        return 1;
    });
    const char* HonorNames[]={"GetPVPSessionStats","GetPVPYesterdayStats","GetPVPLifetimeStats","GetLifetimeHonorableKills","GetHonorCurrency","GetArenaCurrency"};
    for(int32 I=0;I<UE_ARRAY_COUNT(HonorNames);++I) {lua_pushinteger(L,I); lua_pushcclosure(L,Honor,1); lua_setglobal(L,HonorNames[I]);}
    Reg(L,"GetPVPRankProgress",[](lua_State* S)->int {lua_pushnumber(S,0); return 1;}); // Ranked honor progression was removed before 12340.
    Reg(L,"GetCurrentArenaSeason",[](lua_State* S)->int {const auto* H=Handler(GetContext(S)); lua_pushinteger(S,H && H->WorldStates.FindRef(3191)?H->WorldStates.FindRef(3901):0); return 1;});
    Reg(L,"GetPreviousArenaSeason",[](lua_State* S)->int {const auto* H=Handler(GetContext(S)); const int32 Id=H?H->WorldStates.FindRef(3901):0; lua_pushinteger(S,FMath::Max(0,Id-(H && H->WorldStates.FindRef(3191)?1:0))); return 1;});
    Reg(L,"GetNumBattlegroundTypes",[](lua_State* S)->int {auto* C=GetContext(S); lua_pushinteger(S,C?Types(C).Num():0); return 1;});
    Reg(L,"GetBattlegroundInfo",[](lua_State* S)->int {auto* C=GetContext(S); return Info(S,C,ByIndex(C,luaL_optinteger(S,1,0)),false);});
    Reg(L,"GetBattlefieldInfo",[](lua_State* S)->int {auto* C=GetContext(S); return Info(S,C,Selected(C),true);});
    Reg(L,"SortBGList",[](lua_State* S)->int {auto* C=GetContext(S); if(C) Types(C).Sort([C](uint32 A,uint32 B){const auto* X=Data().Battlefield(A); const auto* Y=Data().Battlefield(B); const int32 PX=A==32?2:Holiday(C,*X)?1:0,PY=B==32?2:Holiday(C,*Y)?1:0; return PX!=PY?PX>PY:A<B;}); return 0;});
    Reg(L,"RequestBattlegroundInstanceInfo",[](lua_State* S)->int {auto* C=GetContext(S); ListRequest(C,ByIndex(C,luaL_optinteger(S,1,1)),1); return 0;});
    Reg(L,"ShowBattlefieldList",[](lua_State* S)->int {auto* C=GetContext(S); ListRequest(C,Data().Battlefield(luaL_checkinteger(S,1)),0); return 0;});
    Reg(L,"GetNumBattlefields",[](lua_State* S)->int {auto* C=GetContext(S); const auto* H=Handler(C); lua_pushinteger(S,H && C && H->Pvp.List.Type==View(C).Selected?H->Pvp.List.Instances.Num():0); return 1;});
    Reg(L,"GetBattlefieldInstanceInfo",[](lua_State* S)->int {const auto* H=Handler(GetContext(S)); const int32 I=luaL_checkinteger(S,1)-1; if(!H || !H->Pvp.List.Instances.IsValidIndex(I)) return 0; lua_pushinteger(S,H->Pvp.List.Instances[I]); return 1;});
    Reg(L,"GetSelectedBattlefield",[](lua_State* S)->int {auto* C=GetContext(S); lua_pushinteger(S,C?View(C).Instance:0); return 1;});
    Reg(L,"SetSelectedBattlefield",[](lua_State* S)->int {auto* C=GetContext(S); if(C) View(C).Instance=FMath::Max(0,int32(luaL_checkinteger(S,1))); return 0;});
    Reg(L,"CanJoinBattlefieldAsGroup",[](lua_State* S)->int {auto* C=GetContext(S); const auto* B=Selected(C); Flag(S,B && B->Groups); return 1;});
    Reg(L,"IsBattlefieldArena",[](lua_State* S)->int {const auto* B=Selected(GetContext(S)); Flag(S,B && B->Type==4); return 1;});
    Reg(L,"JoinBattlefield",[](lua_State* S)->int {auto* C=GetContext(S); const auto* H=Handler(C); const auto* B=Selected(C); if(!H || !B || !Eligible(C,*B)) return 0; const int32 I=luaL_optinteger(S,1,0)-1; if(B->Type==4) {if(I>=0 && I<3 && H->Pvp.List.Vendor) Send(C,0x358,FWire().Add(H->Pvp.List.Vendor).Add(uint8(I)).Add(uint8(Bool(S,2))).Add(uint8(Bool(S,3)))); return 0;} const uint32 Instance=I>=0 && H->Pvp.List.Type==B->Id && H->Pvp.List.Instances.IsValidIndex(I)?H->Pvp.List.Instances[I]:0; Send(C,0x2EE,FWire().Add(H->Pvp.List.Type==B->Id?H->Pvp.List.Vendor:uint64(0)).Add(B->Id).Add(Instance).Add(uint8(Bool(S,2)))); return 0;});
    Reg(L,"JoinArena",[](lua_State* S)->int {auto* C=GetContext(S); const auto* H=Handler(C); const int32 Slot=luaL_checkinteger(S,1)-1; if(H && Slot>=0 && Slot<3) Send(C,0x358,FWire().Add(H->Pvp.List.Vendor).Add(uint8(Slot)).Add(uint8(Bool(S,2))).Add(uint8(Bool(S,3)))); return 0;});
    Reg(L,"GetBattlefieldStatus",[](lua_State* S)->int {const auto* Q=Queue(GetContext(S),luaL_checkinteger(S,1)); if(!Q || !Q->Status) {lua_pushstring(S,"none"); return 1;} lua_pushstring(S,Q->Status==1?"queued":Q->Status==2?"confirm":"active"); String(S,QueueName(Q)); lua_pushinteger(S,Q->Instance); lua_pushinteger(S,Q->Min); lua_pushinteger(S,Q->Max); lua_pushinteger(S,Q->Arena); Flag(S,Q->Rated); return 7;});
    Reg(L, "GetBattlefieldMapIconScale", [](lua_State* State) -> int {
        const auto* Queue = Active(GetContext(State));
        const auto* Map = FDbcStore::Get().Maps().GetById(Queue ? Queue->Map : 0);
        lua_pushnumber(State, Map ? Map->MinimapIconScale : 1.0);
        return 1;
    });
    Reg(L,"GetBattlefieldEstimatedWaitTime",[](lua_State* S)->int {const auto* Q=Queue(GetContext(S),luaL_checkinteger(S,1)); lua_pushinteger(S,Q?Q->Wait:0); return 1;});
    Reg(L,"GetBattlefieldTimeWaited",[](lua_State* S)->int {const auto* Q=Queue(GetContext(S),luaL_checkinteger(S,1)); lua_pushnumber(S,Q && Q->Status==1?double(Q->Elapsed)+Elapsed(Q):0); return 1;});
    Reg(L,"GetBattlefieldPortExpiration",[](lua_State* S)->int {const auto* Q=Queue(GetContext(S),luaL_checkinteger(S,1)); lua_pushnumber(S,Q && Q->Status==2?FMath::Max(0.,double(Q->Expiry)-Elapsed(Q))/1000.:0); return 1;});
    Reg(L,"GetBattlefieldInstanceExpiration",[](lua_State* S)->int {const auto* Q=Active(GetContext(S)); lua_pushnumber(S,Q && Q->Expiry?FMath::Max(0.,double(Q->Expiry)-Elapsed(Q)):0); return 1;});
    Reg(L,"GetBattlefieldInstanceRunTime",[](lua_State* S)->int {const auto* Q=Active(GetContext(S)); lua_pushnumber(S,Q?double(Q->Elapsed)+Elapsed(Q):0); return 1;});
    Reg(L,"IsActiveBattlefieldArena",[](lua_State* S)->int {auto* C=GetContext(S); Flag(S,Arena(C)); const auto* Q=Active(C); Flag(S,Q && Q->Rated); return 2;});
    Reg(L,"AcceptBattlefieldPort",Port);
    Reg(L,"LeaveBattlefield",[](lua_State* S)->int {auto* C=GetContext(S); const auto* Q=Active(C); if(Q) Send(C,0x2E1,FWire().Add(Q->Arena).Add(uint8(0)).Add(Q->Type).Add(uint16(0x1F90))); return 0;});
    Reg(L,"CloseBattlefield",[](lua_State*)->int {return 0;}); // Closing a list does not leave its queue.
    Reg(L,"GetRandomBGHonorCurrencyBonuses",[](lua_State* S)->int {const auto* H=Handler(GetContext(S)); const auto R=H?H->Pvp.List.RandomReward:FWowPvpState::FRewards(); Flag(S,R.Won); lua_pushinteger(S,R.Honor); lua_pushinteger(S,R.Arena); lua_pushinteger(S,R.LossHonor); lua_pushinteger(S,0); return 5;});
    Reg(L,"GetHolidayBGHonorCurrencyBonuses",[](lua_State* S)->int {const auto* H=Handler(GetContext(S)); const auto R=H?H->Pvp.List.Reward:FWowPvpState::FRewards(); Flag(S,R.Won); lua_pushinteger(S,R.Honor); lua_pushinteger(S,R.Arena); lua_pushinteger(S,R.LossHonor); lua_pushinteger(S,0); return 5;});
    Reg(L, "GetBattlefieldWinner", [](lua_State* S) -> int {
        const auto* Rows = PublishedBattlefieldScores(GetContext(S));
        if (Rows && Rows->Winner >= 0) lua_pushinteger(S, Rows->Winner);
        else lua_pushnil(S);
        return 1;
    });
    Reg(L,"RequestBattlefieldScoreData",[](lua_State* S)->int {auto* C=GetContext(S); if(C && FPlatformTime::Seconds()>=View(C).ScoreAt) {View(C).ScoreAt=FPlatformTime::Seconds()+1; Send(C,0x2E0);} return 0;});
    Reg(L, "SetBattlefieldScoreFaction", [](lua_State* S) -> int {
        auto* Context = GetContext(S);
        if (!Context) return 0;
        const int32 FactionIndex = lua_isnumber(S, 1) ? FMath::Clamp(int32(lua_tointeger(S, 1)), 0, 1) : -1;
        auto& ViewState = View(Context);
        if (ViewState.Faction != FactionIndex)
        {
            ViewState.Faction = FactionIndex;
            if (auto* Rows = PublishedBattlefieldScores(Context))
            {
                Rows->bOrderDirty = true;
                NotifyBattlefieldScores(*Context, *Rows);
            }
        }
        return 0;
    });
    Reg(L, "SortBattlefieldScoreData", [](lua_State* S) -> int {
        const FString Key = UTF8_TO_TCHAR(luaL_checkstring(S, 1));
        auto* Context = GetContext(S);
        if (!Handler(Context)) return 0;
        static constexpr const TCHAR* Columns[] = {TEXT("kills"), TEXT("deaths"), TEXT("cp"), TEXT("name"),
            TEXT("class"), TEXT("hk"), TEXT("damage"), TEXT("healing"), TEXT("team")};
        int32 Column = 0; // 12340 defaults an unrecognized ordinary key to killing blows.
        if (Key.StartsWith(TEXT("stat"), ESearchCase::IgnoreCase))
        {
            const int32 Stat = FCString::Atoi(*Key.Mid(4));
            if (Stat < 0 || Stat > 8) return 0;
            Column = 8 + Stat;
        }
        else
        {
            for (int32 Index = 0; Index < UE_ARRAY_COUNT(Columns); ++Index)
                if (Key.Equals(Columns[Index], ESearchCase::IgnoreCase)) { Column = Index; break; }
        }
        auto& Rows = *PublishedBattlefieldScores(Context);
        Rows.Sort.Select(Column);
        Rows.bOrderDirty = true;
        NotifyBattlefieldScores(*Context, Rows);
        return 0;
    });
    Reg(L, "GetNumBattlefieldScores", [](lua_State* S) -> int {
        const auto* Rows = Scores(GetContext(S));
        lua_pushinteger(S, Rows ? Rows->Num() : 0);
        return 1;
    });
    Reg(L, "GetBattlefieldScore", [](lua_State* S) -> int {
        auto* Context = GetContext(S);
        const int32 Index = ScoreIndex(Context, luaL_checkinteger(S, 1));
        if (Index == INDEX_NONE) return 0;
        const auto& Rows = View(Context).BattlefieldRows;
        const auto& Row = Rows.Scores[Index];
        const auto& Player = Rows.Players[Index];
        String(S, Player.Name);
        lua_pushinteger(S, Row.Blows);
        lua_pushinteger(S, Row.Kills);
        lua_pushinteger(S, Row.Deaths);
        lua_pushinteger(S, Row.Honor);
        lua_pushinteger(S, ScoreFaction(Rows, Row, Player.Race));
        lua_pushinteger(S, 0);
        const auto* RaceInfo = FDbcStore::Get().ChrRaces().GetById(Player.Race);
        String(S, RaceInfo ? RaceInfo->Name : FString());
        String(S, LocalizedClass(S, Player.Class));
        lua_pushstring(S, TCHAR_TO_UTF8(ClassFile(Player.Class)));
        lua_pushinteger(S, Row.Damage);
        lua_pushinteger(S, Row.Healing);
        return 12;
    });
    Reg(L, "GetBattlefieldTeamInfo", [](lua_State* S) -> int {
        const int32 Index = luaL_checkinteger(S, 1);
        const auto* Rows = PublishedBattlefieldScores(GetContext(S));
        if (!Rows || Index < 0 || Index > 1) return 0;
        const auto& Team = Rows->Teams[Index];
        String(S, Team.Name);
        lua_pushinteger(S, Team.Lost);
        lua_pushinteger(S, Team.Won);
        lua_pushinteger(S, Team.Skill);
        return 4;
    });
    Reg(L,"GetNumBattlefieldStats",[](lua_State* S)->int {lua_pushinteger(S,WorldRows(GetContext(S),true).Num()); return 1;});
    Reg(L,"GetBattlefieldStatInfo",[](lua_State* S)->int {const auto Rows=WorldRows(GetContext(S),true); const int32 I=luaL_checkinteger(S,1)-1; if(!Rows.IsValidIndex(I)) return 0; String(S,Rows[I]->Text); String(S,Rows[I]->Icon); String(S,Rows[I]->Tooltip); return 3;});
    Reg(L, "GetBattlefieldStatData", [](lua_State* S) -> int {
        auto* Context = GetContext(S);
        const int32 Index = ScoreIndex(Context, luaL_checkinteger(S, 1));
        const int32 Stat = luaL_checkinteger(S, 2);
        if (Index == INDEX_NONE || Stat < 1) return 0;
        const auto& Stats = View(Context).BattlefieldRows.Scores[Index].Extra;
        if (!Stats.IsValidIndex(Stat - 1)) return 0;
        lua_pushinteger(S, Stats[Stat - 1]);
        return 1;
    });
    Reg(L,"RequestBattlefieldPositions",[](lua_State* S)->int {auto* C=GetContext(S); if(C && FPlatformTime::Seconds()>=View(C).PositionAt) {View(C).PositionAt=FPlatformTime::Seconds()+1; Send(C,0x2E9);} return 0;});
    Reg(L,"GetNumBattlefieldPositions",[](lua_State* S)->int {const auto* H=Handler(GetContext(S)); lua_pushinteger(S,H?H->Pvp.Positions.Num():0); return 1;});
    Reg(L,"GetNumBattlefieldFlagPositions",[](lua_State* S)->int {const auto* H=Handler(GetContext(S)); lua_pushinteger(S,H?H->Pvp.Flags.Num():0); return 1;});
    const auto Position=[](lua_State* S)->int {
        auto* C=GetContext(S);
        const auto* H=Handler(C);
        const bool Flags=lua_toboolean(S,lua_upvalueindex(1))!=0;
        const auto Index=luaL_checkinteger(S,1);
        const auto* Rows=H ? (Flags ? &H->Pvp.Flags : &H->Pvp.Positions) : nullptr;
        if(!Rows || Index<1 || Index>Rows->Num())
        {
            // FrameXML visits every raid marker slot and expects numeric coordinates for empty slots.
            lua_pushnumber(S,0);
            lua_pushnumber(S,0);
            return 2;
        }

        const auto& Row=(*Rows)[static_cast<int32>(Index)-1];
        const auto XY=WowMapUi::Project(C,H->CurrentMapId,FVector(Row.World.X,Row.World.Y,0));
        lua_pushnumber(S,XY.X);
        lua_pushnumber(S,XY.Y);
        if(Flags) lua_pushstring(S,Alliance(PlayerIdentity(*C, *H, Row.Guid).Race)?"Alliance":"Horde");
        else
        {
            const auto* Name=H->PlayerNameCache.Find(Row.Guid);
            String(S,Name?*Name:FString());
        }
        return 3;
    };
    lua_pushboolean(L,false); lua_pushcclosure(L,Position,1); lua_setglobal(L,"GetBattlefieldPosition"); lua_pushboolean(L,true); lua_pushcclosure(L,Position,1); lua_setglobal(L,"GetBattlefieldFlagPosition");
    Reg(L,"GetNumWorldStateUI",[](lua_State* S)->int {lua_pushinteger(S,WorldRows(GetContext(S),false).Num()); return 1;});
    Reg(L,"GetWorldStateUIInfo",[](lua_State* S)->int {auto* C=GetContext(S); const auto* H=Handler(C); const auto Rows=WorldRows(C,false); const int32 I=luaL_checkinteger(S,1)-1; if(!H || !Rows.IsValidIndex(I)) return 0; const auto& R=*Rows[I]; lua_pushinteger(S,R.Type); lua_pushinteger(S,H->WorldStates.FindRef(R.Variable)); String(S,FormatState(C,R.Text)); String(S,FormatState(C,R.Icon)); String(S,FormatState(C,R.DynamicIcon)); String(S,FormatState(C,R.Tooltip)); String(S,FormatState(C,R.DynamicTooltip)); String(S,R.ExtendedUi); for(auto Id:R.Extended) lua_pushinteger(S,H->WorldStates.FindRef(Id)); return 11;});
    Reg(L,"GetArenaTeam",Team);
    Reg(L, "IdleWowArenaTeamId", [](lua_State* S) -> int
    {
        const uint32 Id = TeamId(GetContext(S), luaL_checkinteger(S, 1));
        if (!Id) return 0;
        lua_pushinteger(S, Id);
        return 1;
    });
    Reg(L, "IdleWowArenaMemberGuid", [](lua_State* S) -> int
    {
        const int32 Slot = luaL_checkinteger(S, 1);
        const FString Name = UTF8_TO_TCHAR(luaL_checkstring(S, 2));
        const auto* Team = ArenaTeam(GetContext(S), Slot);
        if (!Team || Name.IsEmpty()) return 0;

        const FWowPvpState::FArenaMember* Match = nullptr;
        for (const auto& Member : Team->Members)
        {
            if (!Member.Name.Equals(Name, ESearchCase::IgnoreCase)) continue;
            if (Match) return 0;
            Match = &Member;
        }
        if (!Match || !Match->Guid) return 0;
        String(S, FString::Printf(TEXT("0x%016llX"), static_cast<unsigned long long>(Match->Guid)));
        return 1;
    });
    Reg(L,"GetNumArenaTeams",[](lua_State* S)->int {auto* C=GetContext(S); int N=0; for(int I=1;I<=3;++I) N+=TeamId(C,I)!=0; lua_pushinteger(S,N); return 1;});
    Reg(L,"GetNumArenaOpponents",[](lua_State* S)->int {auto* C=GetContext(S); lua_pushinteger(S,C?C->ArenaOpponents.Num():0); return 1;});
    Reg(L,"IsInArenaTeam",[](lua_State* S)->int {auto* C=GetContext(S); bool In=false; for(int I=1;I<=3;++I) In|=TeamId(C,I)!=0; Flag(S,In); return 1;});
    Reg(L,"ArenaTeamRoster",[](lua_State* S)->int {auto* C=GetContext(S); const uint32 Id=TeamId(C,luaL_checkinteger(S,1)); if(Id) Send(C,0x34D,FWire().Add(Id)); return 0;});
    Reg(L, "GetNumArenaTeamMembers", [](lua_State* S) -> int {
        const auto* Team = ArenaTeam(GetContext(S), luaL_checkinteger(S, 1));
        lua_pushinteger(S, Team ? Team->Members.Num() : 0);
        return 1;
    });
    Reg(L, "SortArenaTeamRoster", [](lua_State* S) -> int {
        const FString Key = UTF8_TO_TCHAR(luaL_checkstring(S, 1));
        auto* Context = GetContext(S);
        if (!Handler(Context)) return 0;
        static constexpr const TCHAR* Columns[] = {TEXT("name"), TEXT("class"), TEXT("played"),
            TEXT("won"), TEXT("seasonplayed"), TEXT("seasonwon"), TEXT("rating")};
        int32 Column = 0;
        for (int32 Index = 0; Index < UE_ARRAY_COUNT(Columns); ++Index)
            if (Key.Equals(Columns[Index], ESearchCase::IgnoreCase)) { Column = Index; break; }
        View(Context).ArenaSort.Select(Column);
        for (int32 Slot = 1; Slot <= 3; ++Slot)
        {
            const auto* Team = ArenaTeam(Context, Slot);
            if (Team && !Team->Members.IsEmpty())
            {
                if (Context->EventSystem) Context->EventSystem->FireEvent(TEXT("ARENA_TEAM_ROSTER_UPDATE"));
                break;
            }
        }
        return 0;
    });
    Reg(L, "GetArenaTeamRosterInfo", [](lua_State* S) -> int {
        const int32 Slot = luaL_checkinteger(S, 1);
        const int32 Index = luaL_checkinteger(S, 2);
        const auto Rows = ArenaRoster(S, GetContext(S), Slot);
        if (Index < 1 || !Rows.IsValidIndex(Index - 1)) return 0;
        const auto& Member = *Rows[Index - 1];
        String(S, Member.Name);
        lua_pushinteger(S, Member.Rank);
        lua_pushinteger(S, Member.Level);
        String(S, LocalizedClass(S, Member.Class));
        Flag(S, Member.Online);
        lua_pushinteger(S, Member.Games);
        lua_pushinteger(S, Member.Wins);
        lua_pushinteger(S, Member.SeasonGames);
        lua_pushinteger(S, Member.SeasonWins);
        lua_pushinteger(S, Member.Rating);
        return 10;
    });
    Reg(L,"IsArenaTeamCaptain",[](lua_State* S)->int {auto* C=GetContext(S); const int I=luaL_checkinteger(S,1); Flag(S,TeamId(C,I) && !Field(C,0x454+(I-1)*7+2)); return 1;});
    Reg(L, "SetArenaTeamRosterSelection", [](lua_State* S) -> int {
        const int32 Slot = luaL_checkinteger(S, 1);
        const int32 Index = luaL_checkinteger(S, 2);
        auto* Context = GetContext(S);
        if (!Context || Slot < 1 || Slot > 3) return 0;
        const auto Rows = ArenaRoster(S, Context, Slot);
        auto& Selection = View(Context).RosterSelection[Slot - 1];
        if (Index >= 1 && Rows.IsValidIndex(Index - 1))
            Selection = {TeamId(Context, Slot), Rows[Index - 1]->Guid};
        else
            Selection = {};
        return 0;
    });
    Reg(L, "GetArenaTeamRosterSelection", [](lua_State* S) -> int {
        const int32 Slot = luaL_checkinteger(S, 1);
        auto* Context = GetContext(S);
        int32 Index = INDEX_NONE;
        if (Context && Slot >= 1 && Slot <= 3)
        {
            ReconcileArenaSelection(Context, Slot);
            const uint64 Guid = View(Context).RosterSelection[Slot - 1].Guid;
            if (Guid)
            {
                const auto Rows = ArenaRoster(S, Context, Slot);
                Index = Rows.IndexOfByPredicate([Guid](const auto* Member) { return Member->Guid == Guid; });
            }
        }
        lua_pushinteger(S, Index + 1);
        return 1;
    });
    const char* Control[]={"ArenaTeamInviteByName","ArenaTeamUninviteByName","ArenaTeamSetLeaderByName","ArenaTeamLeave","ArenaTeamDisband"}; const uint32 Ops[]={0x34F,0x354,0x356,0x353,0x355};
    for(int I=0;I<5;++I) {lua_pushinteger(L,Ops[I]); lua_pushcclosure(L,[](lua_State* S)->int {auto* C=GetContext(S); const uint32 Id=TeamId(C,luaL_checkinteger(S,1)),Op=lua_tointeger(S,lua_upvalueindex(1)); if(!Id) return 0; FWire W; W.Add(Id); if(Op<=0x356 && Op!=0x353 && Op!=0x355) {const FString Name=UTF8_TO_TCHAR(luaL_checkstring(S,2)); if(Name.IsEmpty() || FTCHARToUTF8(*Name).Length()>48) return 0; W.Text(Name);} Send(C,Op,W); return 0;},1); lua_setglobal(L,Control[I]);}
    Reg(L,"AcceptArenaTeam",[](lua_State* S)->int {auto* C=GetContext(S); auto* H=Handler(C); if(H && !H->Pvp.Invitation.IsEmpty()) {Send(C,0x351); H->Pvp.Invitation.Empty();} return 0;});
    Reg(L,"DeclineArenaTeam",[](lua_State* S)->int {auto* C=GetContext(S); auto* H=Handler(C); if(H && !H->Pvp.Invitation.IsEmpty()) {Send(C,0x352); H->Pvp.Invitation.Empty();} return 0;});
    Reg(L,"CloseArenaTeamRoster",[](lua_State*)->int {return 0;});
    Reg(L,"ReportPlayerIsPVPAFK",[](lua_State* S)->int {auto* C=GetContext(S); const auto* H=Handler(C); const FString Name=UTF8_TO_TCHAR(luaL_checkstring(S,1)); if(H && Active(C)) for(const auto& Pair:H->PlayerNameCache) if(Pair.Value.Equals(Name,ESearchCase::IgnoreCase)) {Send(C,0x3E4,FWire().Add(Pair.Key)); break;} return 0;});
    Reg(L,"PlayerIsPVPInactive",[](lua_State* S)->int {
        luaL_checkstring(S,1);
        const auto* Unit=ResolveUnitToken(S);
        const auto* H=Handler(GetContext(S));
        const auto* Remote=Unit && H && !H->EntityManager.Find(Unit->Guid) ? H->RemoteGroupMembers.Find(Unit->Guid) : nullptr;
        constexpr uint32 InactiveSpellId=43681;
        const bool Inactive=Unit && (!Remote || (Remote->Status & 1)) && Unit->Auras.ContainsByPredicate(
            [](const auto& Aura) {return Aura.bActive && Aura.SpellId==InactiveSpellId;});
        lua_pushboolean(S,Inactive);
        return 1;
    });
    Reg(L,"CanHearthAndResurrectFromArea",[](lua_State* S)->int {auto* C=GetContext(S); const auto* H=Handler(C); const auto* P=Player(C); Flag(S,H && P && H->ServerZoneId==4197 && P->GetHealth()==0); return 1;});
    Reg(L,"HearthAndResurrectFromArea",[](lua_State* S)->int {auto* C=GetContext(S); const auto* H=Handler(C); const auto* P=Player(C); if(H && P && H->ServerZoneId==4197 && !P->GetHealth()) Send(C,0x49C); return 0;});
    Reg(L,"GetWorldPVPQueueStatus",[](lua_State* S)->int {
        const auto* H = Handler(GetContext(S));
        const int32 Index = luaL_checkinteger(S, 1) - 1;
        TArray<uint32> Ids;
        if (H) H->Pvp.WorldQueues.GetKeys(Ids);
        Ids.Sort();
        if (Index != 0 && !Ids.IsValidIndex(Index)) return 0;
        const auto* Queue = Ids.IsValidIndex(Index) ? H->Pvp.WorldQueues.Find(Ids[Index]) : nullptr;
        const auto* Area = Queue ? FDbcStore::Get().AreaTable().GetById(Queue->Zone) : nullptr;
        const bool Confirm = Queue && Queue->Status == 2;
        lua_pushstring(S, Confirm ? "confirm" : Queue ? "queued" : "none");
        if (Area) String(S, Area->Name);
        else lua_pushnil(S);
        lua_pushinteger(S, Queue ? Queue->Id : 0);
        int64 Seconds = 0;
        if (Confirm)
        {
            const auto& Clock = H->AccountDataTimes;
            const int64 Now = Clock.ServerTime ? Clock.UnixTimeAt(FPlatformTime::Seconds()) : FDateTime::UtcNow().ToUnixTimestamp();
            Seconds = int64(Queue->Expires) - Now;
        }
        lua_pushnumber(S, Seconds);
        return 4;
    });
    const char* WorldControls[]={"BattlefieldMgrEntryInviteResponse","BattlefieldMgrQueueInviteResponse","BattlefieldMgrExitRequest","BattlefieldMgrQueueRequest"}; const uint32 WorldOps[]={0x4DF,0x4E2,0x4E7,0x4E3};
    for(int32 I=0;I<4;++I) {lua_pushinteger(L,WorldOps[I]); lua_pushcclosure(L,[](lua_State* S)->int {auto* C=GetContext(S); const uint32 Id=luaL_checkinteger(S,1),Op=lua_tointeger(S,lua_upvalueindex(1)); if(!Id) return 0; FWire W; W.Add(Id); if(Op==0x4DF || Op==0x4E2) W.Add(uint8(Bool(S,2))); Send(C,Op,W); return 0;},1); lua_setglobal(L,WorldControls[I]);}
    Reg(L,"GetWintergraspWaitTime",[](lua_State* S)->int {const auto* H=Handler(GetContext(S)); const uint32 Time=H?H->WorldStates.FindRef(3781):0; if(!Time) return 0; lua_pushnumber(S,FMath::Max(0.,double(Time)-FDateTime::UtcNow().ToUnixTimestamp())); return 1;});
    Reg(L,"CanQueueForWintergrasp",[](lua_State* S)->int {auto* C=GetContext(S); const auto* P=Player(C); const auto* H=Handler(C); const uint32 Time=H?H->WorldStates.FindRef(3781):0; const double Wait=double(Time)-FDateTime::UtcNow().ToUnixTimestamp(); Flag(S,P && P->GetLevel()>=75 && Time && Wait<=900 && !H->WorldStates.FindRef(3801)); return 1;});
}
void WowLuaApi::UpdatePvpState(lua_State* L)
{
    auto* C=GetContext(L); auto* H=Handler(C); if(!H || !C->EventSystem) return; auto& V=View(C); auto& P=H->Pvp;
    DeliverBattlegroundNotices(*C, *H);
    const auto Event=[&](const TCHAR* Name) {C->EventSystem->FireEvent(Name);};
    const auto* LocalPlayer=Player(C); const uint32 Level=LocalPlayer?uint32(LocalPlayer->GetLevel()):0;
    if (UpdatePlayerFlags(V, LocalPlayer) && LocalPlayer)
        C->EventSystem->FireEvent(TEXT("PLAYER_FLAGS_CHANGED"), {TEXT("player")});
    if(Level!=V.Level) {V.Level=Level; Event(TEXT("PVPQUEUE_ANYWHERE_UPDATE_AVAILABLE"));}
    if(V.Revision!=P.Revision)
    {
        V.Revision=P.Revision;
        // The stock invitation popup only opens for the supplied queue index.
        for(int32 I=1;I<=3;++I) C->EventSystem->FireEventTyped(TEXT("UPDATE_BATTLEFIELD_STATUS"),[I](lua_State* S){lua_pushinteger(S,I); return 1;});
    }
    if(V.List!=P.ListRevision) {V.List=P.ListRevision; if(!V.Selected || !P.List.Source) {V.Selected=P.List.Type; V.Instance=0;} if(P.List.Type==V.Selected) Event(P.List.Source?TEXT("PVPQUEUE_ANYWHERE_SHOW"):TEXT("BATTLEFIELDS_SHOW"));}
    for(const auto& E:P.WorldEvents) if(E.Sequence>V.WorldEvent)
    {
        V.WorldEvent=E.Sequence; const TCHAR* Names[]={TEXT("BATTLEFIELD_MGR_ENTRY_INVITE"),TEXT("BATTLEFIELD_MGR_QUEUE_INVITE"),TEXT("BATTLEFIELD_MGR_QUEUE_REQUEST_RESPONSE"),TEXT("BATTLEFIELD_MGR_ENTERED"),TEXT("BATTLEFIELD_MGR_EJECTED")};
        C->EventSystem->FireEventTyped(Names[E.Kind],[&E](lua_State* S) {lua_pushinteger(S,E.Id); if(E.Kind==0) return 1; if(E.Kind==1 || E.Kind==3) {Flag(S,E.Args[0]!=0); return 2;} if(E.Kind==2) {for(int32 I=0;I<4;++I) Flag(S,E.Args[I]!=0); return 5;} Flag(S,E.Args[0]==0); Flag(S,E.Args[1]!=0); Flag(S,E.Args[2]==2); Flag(S,E.Args[0]==4); return 5;});
    }
    if(C->ConnectionManager->GetState()==EWowSessionState::WorldInGame && FPlatformTime::Seconds()>=V.StatusAt) {V.StatusAt=FPlatformTime::Seconds()+30; Send(C,0x2D3);}
    const auto RequestMissingName=[&](uint64 Guid) {if(!Guid) return; double& At=V.NameQueries.FindOrAdd(Guid); if(FPlatformTime::Seconds()>=At) {At=FPlatformTime::Seconds()+10; Send(C,0x50,FWire().Add(Guid));}};
    auto& ScoreRows = V.BattlefieldRows;
    RefreshBattlefieldScorePlayers(*C, *H, ScoreRows);
    for (const auto& Score : P.Scores)
    {
        const auto* Name = H->PlayerNameCache.Find(Score.Guid);
        const auto [Race, Class] = PlayerIdentity(*C, *H, Score.Guid);
        if (!Name || Name->IsEmpty() || !Race || !Class) RequestMissingName(Score.Guid);
    }
    for (const auto& Position : P.Positions)
        if (!H->PlayerNameCache.Contains(Position.Guid)) RequestMissingName(Position.Guid);
    for (const auto& Flag : P.Flags)
        if (!H->PlayerNameCache.Contains(Flag.Guid)) RequestMissingName(Flag.Guid);
    if (ScoreRows.bNotify) NotifyBattlefieldScores(*C, ScoreRows);
    if(V.Positions!=P.PositionRevision) {V.Positions=P.PositionRevision; Event(TEXT("UPDATE_BATTLEFIELD_POSITIONS"));}
    for (int32 Slot = 1; Slot <= 3; ++Slot) ReconcileArenaSelection(C, Slot);
    if(V.Arena!=P.ArenaRevision) {V.Arena=P.ArenaRevision; Event(TEXT("ARENA_TEAM_UPDATE")); Event(TEXT("ARENA_TEAM_ROSTER_UPDATE"));}
    if(V.ArenaResult!=P.ArenaResultRevision)
    {
        V.ArenaResult=P.ArenaResultRevision;
        if(P.ArenaError)
        {
            const TMap<uint32,const char*> Errors={{1,"ERR_ARENA_TEAM_INTERNAL"},{2,"ERR_ALREADY_IN_ARENA_TEAM"},{3,"ERR_ALREADY_IN_ARENA_TEAM_S"},{4,"ERR_INVITED_TO_ARENA_TEAM"},{5,"ERR_ALREADY_INVITED_TO_ARENA_TEAM_S"},{6,"ERR_ARENA_TEAM_NAME_INVALID"},{7,"ERR_ARENA_TEAM_NAME_EXISTS_S"},{8,"ERR_ARENA_TEAM_PERMISSIONS"},{9,"ERR_ARENA_TEAM_PLAYER_NOT_IN_TEAM"},{10,"ERR_ARENA_TEAM_PLAYER_NOT_IN_TEAM_SS"},{11,"ERR_ARENA_TEAM_PLAYER_NOT_FOUND_S"},{12,"ERR_ARENA_TEAM_NOT_ALLIED"},{19,"ERR_ARENA_TEAM_IGNORING_YOU_S"},{21,"ERR_ARENA_TEAM_TARGET_TOO_LOW_S"},{22,"ERR_ARENA_TEAM_TARGET_TOO_HIGH_S"},{23,"ERR_ARENA_TEAM_TOO_MANY_MEMBERS_S"},{27,"ERR_ARENA_TEAM_NOT_FOUND"},{30,"ERR_ARENA_TEAMS_LOCKED"}};
            const char* const* Key=Errors.Find(P.ArenaError); lua_getglobal(L,Key?*Key:"ERR_ARENA_TEAM_INTERNAL"); FString Message=lua_isstring(L,-1)?UTF8_TO_TCHAR(lua_tostring(L,-1)):TEXT(""); lua_pop(L,1); const FString& Argument = P.ArenaError == 7 ? P.ArenaResultTeam : P.ArenaResultPlayer;
             Message=Message.Replace(TEXT("%s"),*Argument); C->EventSystem->FireEvent(TEXT("UI_ERROR_MESSAGE"),{Message});
        }
    }
    if(V.Invite!=P.InviteRevision) {V.Invite=P.InviteRevision; if(!P.Invitation.IsEmpty()) C->EventSystem->FireEvent(TEXT("ARENA_TEAM_INVITE_REQUEST"),{P.Inviter,P.Invitation});}
    if(V.Result!=P.ResultRevision) {V.Result=P.ResultRevision; if(P.Result<0) {lua_getglobal(L,"ERR_BATTLEGROUND_JOIN_FAILED"); const FString Text=lua_isstring(L,-1)?UTF8_TO_TCHAR(lua_tostring(L,-1)):TEXT(""); lua_pop(L,1); C->EventSystem->FireEvent(TEXT("UI_ERROR_MESSAGE"),{Text});}}
    uint32 Hash=0; for(uint32 Offset:{0x435u,0x436u,0x437u,0x438u,0x469u,0x46Au}) Hash=HashCombine(Hash,Field(C,Offset));
    for(int I=1;I<=3;++I) {const uint32 Id=TeamId(C,I); for(int J=0;J<7;++J) Hash=HashCombine(Hash,Field(C,0x454+(I-1)*7+J)); if(Id && (!H->ArenaIdentities.Contains(Id) || !P.ArenaTeams.Contains(Id))) QueryTeam(C,Id,true);}
    if(Hash!=V.HonorHash) {V.HonorHash=Hash; Event(TEXT("PLAYER_PVP_KILLS_CHANGED")); Event(TEXT("HONOR_CURRENCY_UPDATE")); Event(TEXT("ARENA_TEAM_UPDATE"));}
    if(V.World!=H->WorldStateRevision) {V.World=H->WorldStateRevision; Event(TEXT("UPDATE_WORLD_STATES")); Event(TEXT("ARENA_SEASON_WORLD_STATE"));}
    const bool InArena=Arena(C);
    if(!InArena) {if(V.InArena) {C->ArenaOpponents.Reset(); V.VisibleOpponents.Reset(); V.ArenaPets.Reset(); V.DestroyedOpponents.Reset();} V.InArena=false;}
    else
    {
        if(!V.InArena) {C->ArenaOpponents.Reset(); V.VisibleOpponents.Reset(); V.InArena=true; lua_getglobal(L,"LoadAddOn"); lua_pushstring(L,"Blizzard_ArenaUI"); lua_call(L,1,1); lua_pop(L,1);}
        TSet<uint64> Visible; const auto* Local=Player(C);
        for (auto It = V.DestroyedOpponents.CreateIterator(); It; ++It)
            if (!H->EntityManager.Find(*It)) It.RemoveCurrent();
        for(const auto& Pair:H->EntityManager.GetAll()) if(Pair.Value->IsPlayer() && Local && Pair.Key!=Local->Guid && !V.DestroyedOpponents.Contains(Pair.Key) && CanUnitAttack(C,Local,Pair.Value.Get()))
        {
            int32 Index=C->ArenaOpponents.Find(Pair.Key); if(Index==INDEX_NONE && C->ArenaOpponents.Num()<5) Index=C->ArenaOpponents.Add(Pair.Key);
            if (Index != INDEX_NONE)
            {
                Visible.Add(Pair.Key);
                if (!V.VisibleOpponents.Contains(Pair.Key)) C->EventSystem->FireEvent(TEXT("ARENA_OPPONENT_UPDATE"), {FString::Printf(TEXT("arena%d"), Index + 1), TEXT("seen")});
                if (const uint64 Pet = ArenaPetGuid(Pair.Value.Get()); Pet && !V.DestroyedOpponents.Contains(Pet)) V.ArenaPets.Add(Pet, Index);
            }
        }
        for(const auto Guid:V.VisibleOpponents) if(!Visible.Contains(Guid)) C->EventSystem->FireEvent(TEXT("ARENA_OPPONENT_UPDATE"),{FString::Printf(TEXT("arena%d"),C->ArenaOpponents.Find(Guid)+1),TEXT("unseen")});
        V.VisibleOpponents=MoveTemp(Visible);
    }
}

void WowLuaApi::NotifyArenaUnitDestroyed(lua_State* L, uint64 Guid)
{
    auto* C = GetContext(L);
    auto* H = Handler(C);
    if (!H || !C->EventSystem || !Arena(C)) return;
    auto& V = View(C);
    if (V.DestroyedOpponents.Contains(Guid)) return;

    const int32 Opponent = C->ArenaOpponents.Find(Guid);
    int32 PetIndex = INDEX_NONE;
    if (Opponent == INDEX_NONE)
    {
        for (int32 Index = 0; Index < C->ArenaOpponents.Num(); ++Index)
            if (ArenaPetGuid(H->EntityManager.Find(C->ArenaOpponents[Index])) == Guid) { PetIndex = Index; break; }
        if (PetIndex == INDEX_NONE)
            if (const int32* SeenIndex = V.ArenaPets.Find(Guid)) PetIndex = *SeenIndex;
        if (PetIndex == INDEX_NONE) return;
        V.ArenaPets.Remove(Guid);
    }

    V.VisibleOpponents.Remove(Guid);
    V.DestroyedOpponents.Add(Guid);
    const FString Token = Opponent == INDEX_NONE ? FString::Printf(TEXT("arenapet%d"), PetIndex + 1)
                                                  : FString::Printf(TEXT("arena%d"), Opponent + 1);
    C->EventSystem->FireEvent(TEXT("ARENA_OPPONENT_UPDATE"), {Token, TEXT("destroyed")});
}
#else
void WowLuaApi::RegisterPvpApi(lua_State*) {}
void WowLuaApi::UpdatePvpState(lua_State*) {}
void WowLuaApi::NotifyArenaUnitDestroyed(lua_State*, uint64) {}
#endif
