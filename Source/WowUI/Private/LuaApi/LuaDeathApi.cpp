#include "LuaApiRegistry.h"
#include "Coord/WowCoordinate.h"
#include "Formats/Dbc/DbcStore.h"
#include "GameFramework/Actor.h"
#include "WowConnectionManager.h"
#include "WowEntityManager.h"
#include "WowEventSystem.h"
#include "WowOpcodes.h"

#if __has_include("lua.h")
extern "C" {
#include "lua.h"
}

namespace
{
constexpr uint32 GhostFlag = 0x10;
constexpr uint32 OutOfBoundsFlag = 0x4000;
constexpr uint32 ReleaseTimerFlag = 0x08;
constexpr uint32 CorpseBonesFlag = 0x01;
constexpr uint32 PreventResurrectionAura = 314;
constexpr double ReleaseDurationSeconds = 360.0;
constexpr double CorpseReclaimRadius = 39.0;

enum class EDeathState : uint8 { Alive, Dead, Ghost };

bool IsGhost(const FWowEntity* Unit)
{
    return Unit && Unit->IsPlayer() && (Unit->GetField(PlayerField::FLAGS) & GhostFlag) != 0;
}

bool IsDead(const FWowEntity* Unit)
{
    return Unit && Unit->IsUnit() &&
        ((Unit->GetMaxHealth() > 0 && Unit->GetHealth() <= 0) ||
         Unit->GetFieldByte(UnitField::BYTES_1, 0) == WowStandState::DEAD);
}

const FWowPlayerEntity* Player(const FWowLuaContext* Context)
{
    return Context && Context->EntityManager ? Context->EntityManager->GetLocalPlayer() : nullptr;
}

bool CannotResurrect(const FWowPlayerEntity* P)
{
    if (!P) return false;
    const auto& Spells = FDbcStore::Get().Spells();
    for (const auto& Aura : P->Auras)
    {
        if (!Aura.bActive || !Aura.SpellId) continue;
        if (const auto* Spell = Spells.GetById(Aura.SpellId))
            for (const uint32 Type : Spell->EffectApplyAuraName)
                if (Type == PreventResurrectionAura) return true;
    }
    return false;
}

uint64 CorpseInRange(const FWowLuaContext& Context, const FWowPlayerEntity& P)
{
    FVector Position = P.Movement.Position;
    if (Context.ResolveActor)
        if (const AActor* Actor = Context.ResolveActor(P.Guid))
            Position = FWowCoordinate::UEToWow(Actor->GetActorLocation());
    for (const auto& Pair : Context.EntityManager->GetAll())
    {
        const auto& Corpse = *Pair.Value;
        if (Corpse.IsCorpse() && Corpse.GetField64(CorpseField::OWNER) == P.Guid &&
            !(Corpse.GetField(CorpseField::FLAGS) & CorpseBonesFlag) &&
            FVector::DistSquared(Position, Corpse.Movement.Position) <= FMath::Square(CorpseReclaimRadius))
            return Corpse.Guid;
    }
    return 0;
}

bool InWorld(const FWowLuaContext* Context)
{
    return Context && Context->ConnectionManager &&
        Context->ConnectionManager->GetState() == EWowSessionState::WorldInGame;
}

FWowPacketHandler* AreaSpiritHandler(const FWowLuaContext* Context)
{
    return InWorld(Context) ? &Context->ConnectionManager->PacketHandler : nullptr;
}

bool SpiritHealerInRange(const FWowLuaContext* Context)
{
    const auto* Local = Player(Context);
    if (!IsGhost(Local) || !Context->ConnectionManager) return false;
    const auto& Handler = Context->ConnectionManager->PacketHandler;
    const auto* Healer = Handler.EntityManager.Find(Handler.SpiritHealerGuid);
    if (!Healer || !Healer->IsUnit() || !(Healer->GetField(UnitField::NPC_FLAGS) & WowNpcFlags::SPIRIT_HEALER)) return false;
    FVector Position = Local->Movement.Position;
    if (Context->ResolveActor)
        if (const AActor* Actor = Context->ResolveActor(Local->Guid))
            Position = FWowCoordinate::UEToWow(Actor->GetActorLocation());
    const double Range = 4.0 + Healer->GetFieldFloat(UnitField::COMBATREACH);
    return FVector::DistSquared(Position, Healer->Movement.Position) <= FMath::Square(Range);
}

int ResurrectionSicknessDuration(lua_State* L)
{
    const auto* Context = WowLuaApi::GetContext(L);
    const auto* Local = Player(Context);
    if (!Local) { lua_pushnil(L); return 1; }
    const auto& Data = FDbcStore::Get();
    const auto* Race = Data.ChrRaces().GetById(Local->GetFieldByte(UnitField::BYTES_0,0));
    const auto* Spell = Data.Spells().GetById(Race ? Race->ResSicknessSpellID : 15007);
    double Milliseconds = Spell ? Data.Spells().DurationAtLevelMs(Spell->DurationIndex, Local->GetLevel()) : 0;
    if (Spell && Context->ConnectionManager)
        Milliseconds = Context->ConnectionManager->PacketHandler.ApplySpellModifier(*Spell,
            FWowPacketHandler::ESpellModifierOp::Duration, Milliseconds);
    if (Milliseconds < 1000) { lua_pushnil(L); return 1; }
    lua_getglobal(L, "SecondsToTime");
    lua_pushnumber(L, Milliseconds / 1000);
    lua_pushboolean(L, 0);
    lua_pushboolean(L, 1);
    lua_pushinteger(L, 1);
    if (lua_pcall(L, 4, 1, 0) != 0) { lua_pop(L,1); lua_pushnil(L); }
    return 1;
}

double CorpseDelay(const FWowLuaContext* Context)
{
    return Context && Context->ConnectionManager
        ? FMath::Max(0.0, Context->ConnectionManager->PacketHandler.CorpseReclaimReadyAt - FPlatformTime::Seconds())
        : 0.0;
}

void Register(lua_State* L, const char* Name, lua_CFunction Function)
{
    lua_pushcfunction(L, Function);
    lua_setglobal(L, Name);
}
}

struct FWowDeathUiView
{
    uint64 Guid = 0;
    uint32 SpiritHealerRevision = 0;
    uint64 ShownAreaSpiritHealer = 0;
    uint32 AreaSpiritHealerRevision = 0;
    EDeathState State = EDeathState::Alive;
    double ReleaseDeadline = 0;
    uint64 NearbyCorpse = 0;
};

namespace
{
void HideAreaSpiritHealer(FWowLuaContext& Context)
{
    if (!Context.DeathUi || !Context.DeathUi->ShownAreaSpiritHealer) return;
    Context.DeathUi->ShownAreaSpiritHealer = 0;
    Context.EventSystem->FireEvent(TEXT("AREA_SPIRIT_HEALER_OUT_OF_RANGE"));
}

void SetAreaSpiritPopupDeadline(lua_State* L, double Deadline)
{
    // The stock getter returns whole seconds. Keep the dialog's own timer
    // precise so its deferred label updates even during the last second.
    const int32 Top = lua_gettop(L);
    lua_getglobal(L, "StaticPopup_Visible");
    if (lua_isfunction(L, -1))
    {
        lua_pushliteral(L, "AREA_SPIRIT_HEAL");
        if (lua_pcall(L, 1, 1, 0) == 0 && lua_type(L, -1) == LUA_TSTRING)
        {
            lua_getglobal(L, lua_tostring(L, -1));
            if (lua_istable(L, -1))
            {
                lua_pushnumber(L, FMath::Max(UE_DOUBLE_SMALL_NUMBER, Deadline - FPlatformTime::Seconds()));
                lua_setfield(L, -2, "timeleft");
            }
        }
    }
    lua_settop(L, Top);
}

void UpdateAreaSpiritPopup(lua_State* L, FWowLuaContext& Context, const FWowPacketHandler* Handler,
    EDeathState DeathState)
{
    if (!Handler || DeathState != EDeathState::Ghost || !Handler->AreaSpiritHealer.bInRange ||
        !Handler->AreaSpiritHealer.Guid || Handler->AreaSpiritHealer.Deadline <= FPlatformTime::Seconds())
    {
        HideAreaSpiritHealer(Context);
        return;
    }

    auto& View = *Context.DeathUi;
    const auto& State = Handler->AreaSpiritHealer;
    const uint64 Guid = State.Guid;
    const uint32 Revision = State.Revision;
    if (View.ShownAreaSpiritHealer == Guid && View.AreaSpiritHealerRevision == Revision) return;
    const bool bReplaced = View.ShownAreaSpiritHealer && View.ShownAreaSpiritHealer != Guid;
    View.ShownAreaSpiritHealer = Guid;
    View.AreaSpiritHealerRevision = Revision;
    if (bReplaced) Context.EventSystem->FireEvent(TEXT("AREA_SPIRIT_HEALER_OUT_OF_RANGE"));
    if (State.Guid != Guid || !State.bInRange) return;
    // UIParent's real handler accepts the queue before showing StaticPopup.
    Context.EventSystem->FireEvent(TEXT("AREA_SPIRIT_HEALER_IN_RANGE"));
    if (State.Guid == Guid && State.bInRange) SetAreaSpiritPopupDeadline(L, State.Deadline);
}
}

void WowLuaApi::RegisterDeathApi(lua_State* L)
{
    Register(L, "GetAreaSpiritHealerTime", [](lua_State* S) {
        const auto* Handler = AreaSpiritHandler(GetContext(S));
        lua_pushinteger(S, Handler ? Handler->GetAreaSpiritHealerTime() : 0);
        return 1;
    });
    Register(L, "AcceptAreaSpiritHeal", [](lua_State* S) {
        if (auto* Handler = AreaSpiritHandler(GetContext(S)); Handler &&
            Handler->AreaSpiritHealer.Deadline > FPlatformTime::Seconds())
            Handler->AcceptAreaSpiritHeal();
        return 0;
    });
    Register(L, "CancelAreaSpiritHeal", [](lua_State* S) {
        if (auto* Handler = AreaSpiritHandler(GetContext(S))) Handler->CancelAreaSpiritHeal();
        return 0;
    });
    Register(L, "GetResSicknessDuration", ResurrectionSicknessDuration);
    Register(L, "CheckSpiritHealerDist", [](lua_State* S) {
        if (SpiritHealerInRange(GetContext(S))) lua_pushinteger(S,1);
        else lua_pushnil(S);
        return 1;
    });
    Register(L, "AcceptXPLoss", [](lua_State* S) {
        auto* Context = GetContext(S);
        if (InWorld(Context) && SpiritHealerInRange(Context))
            Context->ConnectionManager->PacketHandler.AcceptSpiritHealer();
        return 0;
    });
    Register(L,"ResurrectHasSickness",[](lua_State* S)->int {
        const auto* C=GetContext(S);
        if (C && C->ConnectionManager && C->ConnectionManager->PacketHandler.ResurrectionOffer.Sickness) lua_pushinteger(S,1);
        else lua_pushnil(S);
        return 1;
    });
    Register(L,"ResurrectHasTimer",[](lua_State* S)->int {
        const auto* C=GetContext(S);
        const auto* H=C && C->ConnectionManager ? &C->ConnectionManager->PacketHandler : nullptr;
        const auto* Map=H ? FDbcStore::Get().Maps().GetById(H->CurrentMapId) : nullptr;
        if (H && H->ResurrectionOffer.UseTimer && (!Map || Map->MapType!=4)) lua_pushinteger(S,1);
        else lua_pushnil(S);
        return 1;
    });
    Register(L,"AcceptResurrect",[](lua_State* S)->int {
        auto* C=GetContext(S);
        if (InWorld(C) && !CannotResurrect(Player(C))) C->ConnectionManager->PacketHandler.RespondToResurrection(true);
        return 0;
    });
    Register(L,"DeclineResurrect",[](lua_State* S)->int {
        auto* C=GetContext(S);
        if (InWorld(C)) C->ConnectionManager->PacketHandler.RespondToResurrection(false);
        return 0;
    });
    Register(L, "UnitIsGhost", [](lua_State* S) -> int
    {
        lua_pushboolean(S, IsGhost(ResolveUnitToken(S)));
        return 1;
    });
    Register(L, "UnitIsDeadOrGhost", [](lua_State* S) -> int
    {
        const auto* Unit = ResolveUnitToken(S);
        lua_pushboolean(S, IsDead(Unit) || IsGhost(Unit));
        return 1;
    });
    Register(L, "GetReleaseTimeRemaining", [](lua_State* S) -> int
    {
        const auto* Context = GetContext(S);
        const auto* P = Player(Context);
        double Remaining = 0.0;
        if (IsDead(P) && !IsGhost(P))
        {
            Remaining = -1.0;
            if (Context->DeathUi && (P->GetField(PlayerField::FIELD_BYTES) & ReleaseTimerFlag))
                Remaining = FMath::Max(0.0, Context->DeathUi->ReleaseDeadline - FPlatformTime::Seconds());
        }
        lua_pushnumber(S, Remaining);
        return 1;
    });
    Register(L, "CannotBeResurrected", [](lua_State* S) -> int
    {
        lua_pushboolean(S, CannotResurrect(Player(GetContext(S))));
        return 1;
    });
    Register(L, "IsOutOfBounds", [](lua_State* S) -> int
    {
        const auto* P = Player(GetContext(S));
        lua_pushboolean(S, P && (P->GetField(PlayerField::FLAGS) & OutOfBoundsFlag));
        return 1;
    });
    Register(L, "HasSoulstone", [](lua_State* S) -> int
    {
        const auto* P = Player(GetContext(S));
        const auto* Spell = P ? FDbcStore::Get().Spells().GetById(P->GetField(PlayerField::SELF_RES_SPELL)) : nullptr;
        if (IsDead(P) && !IsGhost(P) && Spell && !Spell->SpellName.IsEmpty())
            lua_pushstring(S, TCHAR_TO_UTF8(*Spell->SpellName));
        else
            lua_pushnil(S);
        return 1;
    });
    Register(L, "UseSoulstone", [](lua_State* S) -> int
    {
        auto* Context = GetContext(S);
        const auto* P = Player(Context);
        if (InWorld(Context) && IsDead(P) && !IsGhost(P) && !CannotResurrect(P) &&
            P->GetField(PlayerField::SELF_RES_SPELL))
            Context->ConnectionManager->SendRawPacket(WowOpcode::CMSG_SELF_RES);
        return 0;
    });
    Register(L, "RepopMe", [](lua_State* S) -> int
    {
        auto* Context = GetContext(S);
        const auto* P = Player(Context);
        if (InWorld(Context) && IsDead(P) && !IsGhost(P) && !CannotResurrect(P))
            Context->ConnectionManager->SendRawPacket(WowOpcode::CMSG_REPOP_REQUEST, {0});
        return 0;
    });
    Register(L, "GetCorpseRecoveryDelay", [](lua_State* S) -> int
    {
        lua_pushnumber(S, CorpseDelay(GetContext(S)));
        return 1;
    });
    Register(L, "RetrieveCorpse", [](lua_State* S) -> int
    {
        auto* Context = GetContext(S);
        const auto* P = Player(Context);
        if (!InWorld(Context) || !IsGhost(P) || CorpseDelay(Context) > 0.0) return 0;
        const uint64 Guid = CorpseInRange(*Context, *P);
        if (!Guid) return 0;
        TArray<uint8> Data;
        Data.Append(reinterpret_cast<const uint8*>(&Guid), sizeof(Guid));
        Context->ConnectionManager->SendRawPacket(WowOpcode::CMSG_RECLAIM_CORPSE, Data);
        return 0;
    });
}

void WowLuaApi::UpdateDeathState(lua_State* L)
{
    auto* Context = GetContext(L);
    if (!Context || !Context->EventSystem) return;
    auto* AreaHandler = AreaSpiritHandler(Context);
    if (AreaHandler) AreaHandler->UpdateAreaSpiritHealer();
    const auto* P = Player(Context);
    if (!P || (!IsGhost(P) && P->GetMaxHealth() <= 0))
    {
        HideAreaSpiritHealer(*Context);
        Context->DeathUi.Reset();
        return;
    }

    if (!Context->DeathUi || Context->DeathUi->Guid != P->Guid)
    {
        HideAreaSpiritHealer(*Context);
        Context->DeathUi = MakeShared<FWowDeathUiView>();
        Context->DeathUi->Guid = P->Guid;
    }
    auto& View = *Context->DeathUi;
    if (Context->ConnectionManager)
    {
        auto& Handler = Context->ConnectionManager->PacketHandler;
        if (Handler.SpiritHealerGuid && !SpiritHealerInRange(Context)) Handler.SpiritHealerGuid = 0;
        if (View.SpiritHealerRevision != Handler.SpiritHealerRevision)
        {
            View.SpiritHealerRevision = Handler.SpiritHealerRevision;
            if (Handler.SpiritHealerGuid)
                Context->EventSystem->FireEventNumbers(TEXT("CONFIRM_XP_LOSS"), {double(P->GetNextLevelXp() / 20)});
        }
    }
    const EDeathState NewState = IsGhost(P) ? EDeathState::Ghost
        : IsDead(P) ? EDeathState::Dead : EDeathState::Alive;
    const EDeathState PreviousState = View.State;
    if (NewState != PreviousState)
    {
        View.State = NewState;
        if (NewState==EDeathState::Alive && Context->ConnectionManager)
            Context->ConnectionManager->PacketHandler.ResurrectionOffer = {};
        if (NewState == EDeathState::Dead)
        {
            View.ReleaseDeadline = FPlatformTime::Seconds() + ReleaseDurationSeconds;
            Context->EventSystem->FireEvent(TEXT("PLAYER_DEAD"));
        }
        else
        {
            Context->EventSystem->FireEvent(TEXT("PLAYER_ALIVE"));
            if (PreviousState == EDeathState::Ghost)
                Context->EventSystem->FireEvent(TEXT("PLAYER_UNGHOST"));
        }
    }
    const uint64 Corpse = NewState == EDeathState::Ghost ? CorpseInRange(*Context, *P) : 0;
    if (Corpse != View.NearbyCorpse)
    {
        View.NearbyCorpse = Corpse;
        Context->EventSystem->FireEvent(Corpse ? TEXT("CORPSE_IN_RANGE") : TEXT("CORPSE_OUT_OF_RANGE"));
    }
    UpdateAreaSpiritPopup(L, *Context, AreaHandler, NewState);
}
#else
void WowLuaApi::RegisterDeathApi(lua_State*) {}
void WowLuaApi::UpdateDeathState(lua_State*) {}
#endif
