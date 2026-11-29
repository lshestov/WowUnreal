#include "LuaApiRegistry.h"
#include "Formats/Dbc/DbcStore.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"
#include "WowOpcodes.h"

#if __has_include("lua.h")
extern "C" {
#include "lua.h"
}
namespace
{
constexpr uint32 AimFlags = WowMovementFlags::PITCH_UP | WowMovementFlags::PITCH_DOWN;

FWowEntity* ControlledVehicle(FWowLuaContext* Context)
{
    if (!Context || !Context->ConnectionManager) return nullptr;
    auto& Handler = Context->ConnectionManager->PacketHandler;
    const auto* Base = Handler.GetRiddenVehicle(Handler.EntityManager.GetLocalPlayer());
    return Base && Base->Guid == Handler.GetActiveMover() ? Handler.EntityManager.FindUnit(Base->Guid) : nullptr;
}

float NormalizedPitch(const FMapUiDbc::FVehicle& Row, float Pitch)
{
    const float Range = Row.MaxPitch - Row.MinPitch;
    return Range > KINDA_SMALL_NUMBER ? FMath::Clamp((Pitch - Row.MinPitch) / Range, 0.f, 1.f) : 0.f;
}

void NotifyPitch(FWowLuaContext& Context, const FMapUiDbc::FVehicle& Row, float Pitch)
{
    if (Context.EventSystem)
        Context.EventSystem->FireEventTyped(TEXT("VEHICLE_ANGLE_UPDATE"), [&](lua_State* L)
        {
            lua_pushnumber(L, NormalizedPitch(Row, Pitch));
            lua_pushnumber(L, Pitch);
            return 2;
        });
}

void StopPitch(FWowLuaContext& Context, FWowEntity& Base)
{
    Context.AimingVehicle = 0;
    Base.Movement.MoveFlags &= ~AimFlags;
    Context.ConnectionManager->SendMovementInfo(WowOpcode::MSG_MOVE_STOP_PITCH, Base.Movement, Base.Guid);
}

int SetPitch(lua_State* L, bool bNormalized, int ButtonDirection)
{
    auto* Context = WowLuaApi::GetContext(L);
    auto* Base = ControlledVehicle(Context);
    const auto* Row = Base ? FDbcStore::Get().MapUi().Vehicle(Base->VehicleId) : nullptr;
    if (!Row || !(Row->Flags & 0x400)) return 0;
    WowLuaApi::UpdateVehicleAim(L);
    float Target;
    if (ButtonDirection)
        Target = ButtonDirection > 0 ? Row->MaxPitch : Row->MinPitch;
    else
    {
        if (!lua_isnumber(L, 1)) return 0;
        Target = float(lua_tonumber(L, 1));
        if (!FMath::IsFinite(Target)) return 0;
        if (bNormalized) Target = FMath::Lerp(Row->MinPitch, Row->MaxPitch, Target);
        Target = FMath::Clamp(Target, Row->MinPitch, Row->MaxPitch);
    }
    auto& Move = Base->Movement;
    const bool bInterpolate = ButtonDirection || (Move.MoveFlags2 & 0x10); // Full-speed pitching.
    const uint32 Direction = Target > Move.Pitch ? WowMovementFlags::PITCH_UP : WowMovementFlags::PITCH_DOWN;
    if (Context->AimingVehicle && (!bInterpolate || FMath::IsNearlyEqual(Target, Move.Pitch) ||
        (Move.MoveFlags & AimFlags) != Direction))
        StopPitch(*Context, *Base);
    if (FMath::IsNearlyEqual(Target, Move.Pitch)) return 0;
    if (bInterpolate)
    {
        Context->VehicleAimTarget = Target;
        Context->VehicleAimTime = FPlatformTime::Seconds();
        Context->AimingVehicle = Base->Guid;
        if ((Move.MoveFlags & AimFlags) != Direction)
        {
            Move.MoveFlags = (Move.MoveFlags & ~AimFlags) | Direction;
            Context->ConnectionManager->SendMovementInfo(Direction == WowMovementFlags::PITCH_UP
                ? WowOpcode::MSG_MOVE_START_PITCH_UP : WowOpcode::MSG_MOVE_START_PITCH_DOWN, Move, Base->Guid);
        }
    }
    else
    {
        Move.Pitch = Target;
        Context->ConnectionManager->SendMovementInfo(WowOpcode::MSG_MOVE_SET_PITCH, Move, Base->Guid);
        NotifyPitch(*Context, *Row, Target);
    }
    return 0;
}

int ReleasePitch(lua_State* L, uint32 Direction)
{
    auto* Context = WowLuaApi::GetContext(L);
    WowLuaApi::UpdateVehicleAim(L);
    if (auto* Base = ControlledVehicle(Context); Base && Context->AimingVehicle == Base->Guid &&
        (Base->Movement.MoveFlags & Direction))
        StopPitch(*Context, *Base);
    return 0;
}

int ReadPitch(lua_State* L, bool bNormalized)
{
    const auto* Base = ControlledVehicle(WowLuaApi::GetContext(L));
    const auto* Row = Base ? FDbcStore::Get().MapUi().Vehicle(Base->VehicleId) : nullptr;
    lua_pushnumber(L, Row ? (bNormalized ? NormalizedPitch(*Row, Base->Movement.Pitch) : Base->Movement.Pitch) : 0);
    return 1;
}
}

void WowLuaApi::UpdateVehicleAim(lua_State* L)
{
    auto* Context = GetContext(L);
    if (!Context || !Context->AimingVehicle) return;
    auto* Base = ControlledVehicle(Context);
    const auto* Row = Base ? FDbcStore::Get().MapUi().Vehicle(Base->VehicleId) : nullptr;
    if (!Row || Base->Guid != Context->AimingVehicle)
    {
        if (auto* Previous = Context->ConnectionManager ? Context->ConnectionManager->PacketHandler.EntityManager.FindUnit(Context->AimingVehicle) : nullptr)
            Previous->Movement.MoveFlags &= ~AimFlags;
        Context->AimingVehicle = 0;
        return;
    }
    const double Now = FPlatformTime::Seconds();
    const float Rate = Row->PitchRate > 0 ? Row->PitchRate : Base->Movement.PitchRate;
    const float Distance = FMath::Max(0.f, float(Now - Context->VehicleAimTime) * Rate);
    Context->VehicleAimTime = Now;
    const float OldPitch = Base->Movement.Pitch;
    Base->Movement.Pitch += FMath::Clamp(Context->VehicleAimTarget - OldPitch, -Distance, Distance);
    if (FMath::IsNearlyEqual(Base->Movement.Pitch, Context->VehicleAimTarget))
    {
        Base->Movement.Pitch = Context->VehicleAimTarget;
        StopPitch(*Context, *Base);
    }
    if (OldPitch != Base->Movement.Pitch) NotifyPitch(*Context, *Row, Base->Movement.Pitch);
}

void WowLuaApi::RegisterVehicleAim(lua_State* L)
{
    lua_register(L, "IsVehicleAimPowerAdjustable", [](lua_State* S) -> int {
        const auto* Base = ControlledVehicle(GetContext(S));
        const auto* Row = Base ? FDbcStore::Get().MapUi().Vehicle(Base->VehicleId) : nullptr;
        if (Row && (Row->Flags & 0x800)) lua_pushinteger(S, 1); else lua_pushnil(S);
        return 1;
    });
    lua_register(L, "VehicleAimGetNormPower", [](lua_State* S) -> int {
        const auto* Context = GetContext(S);
        lua_pushnumber(S, Context && Context->ConnectionManager ? Context->ConnectionManager->VehicleAimPower : 0);
        return 1;
    });
    lua_register(L, "VehicleAimSetNormPower", [](lua_State* S) -> int {
        auto* Context = GetContext(S);
        if (ControlledVehicle(Context) && lua_isnumber(S, 1))
        {
            const float Power = float(lua_tonumber(S, 1));
            if (FMath::IsFinite(Power)) Context->ConnectionManager->VehicleAimPower = FMath::Clamp(Power, 0.f, 1.f);
        }
        return 0;
    });
    lua_register(L, "VehicleAimGetAngle", [](lua_State* S) { return ReadPitch(S, false); });
    lua_register(L, "VehicleAimGetNormAngle", [](lua_State* S) { return ReadPitch(S, true); });
    lua_register(L, "VehicleAimRequestAngle", [](lua_State* S) { return SetPitch(S, false, 0); });
    lua_register(L, "VehicleAimRequestNormAngle", [](lua_State* S) { return SetPitch(S, true, 0); });
    lua_register(L, "VehicleAimUpStart", [](lua_State* S) { return SetPitch(S, false, 1); });
    lua_register(L, "VehicleAimDownStart", [](lua_State* S) { return SetPitch(S, false, -1); });
    lua_register(L, "VehicleAimUpStop", [](lua_State* S) { return ReleasePitch(S, WowMovementFlags::PITCH_UP); });
    lua_register(L, "VehicleAimDownStop", [](lua_State* S) { return ReleasePitch(S, WowMovementFlags::PITCH_DOWN); });
}
#else
void WowLuaApi::RegisterVehicleAim(lua_State*) {}
void WowLuaApi::UpdateVehicleAim(lua_State*) {}
#endif
