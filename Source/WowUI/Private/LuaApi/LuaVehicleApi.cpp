#include "LuaApiRegistry.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"
#include "WowLuaVM.h"
#include <new>
#include "Formats/Dbc/DbcStore.h"

uint32 WowLuaApi::ResolveVehicleSeatId(const FWowPacketHandler& Handler, uint64 RiderGuid)
{
    if (const auto* Rider = Handler.EntityManager.Find(RiderGuid))
    {
        const auto* Base = Handler.GetRiddenVehicle(Rider);
        const auto* Vehicle = Base ? FDbcStore::Get().MapUi().Vehicle(Base->VehicleId) : nullptr;
        const int8 SeatIndex = Rider->Movement.TransportSeat;
        return Vehicle && SeatIndex >= 0 && SeatIndex < 8 ? Vehicle->Seats[SeatIndex] : 0;
    }

    const auto* Member = Handler.RemoteGroupMembers.Find(RiderGuid);
    return Member && (Member->Status & WowGroupMemberStatus::ONLINE) ? Member->VehicleSeat : 0;
}

#if __has_include("lua.h")
extern "C" {
#include "lua.h"
#include "lauxlib.h"
}
namespace
{
FWowPacketHandler* VehicleEjectHandler(lua_State* L)
{
    const auto* Context = WowLuaApi::GetContext(L);
    auto* Connection = Context ? Context->ConnectionManager : nullptr;
    return Connection && Connection->GetState() == EWowSessionState::WorldInGame ? &Connection->PacketHandler : nullptr;
}

int32 EjectVehicleSeatIndex(lua_State* L)
{
    const lua_Number Index = luaL_checknumber(L, 1);
    return Index >= 1 && Index <= MAX_int32 ? int32(Index) - 1 : INDEX_NONE;
}

struct FVehicleEjectSelection
{
    uint64 Owner;
    uint64 Passenger;
    uint32 VehicleId;
    int32 Seat;
};

int CaptureVehiclePassengerEject(lua_State* L)
{
    const int32 Seat = EjectVehicleSeatIndex(L);
    const auto* Handler = VehicleEjectHandler(L);
    const auto* Owner = Handler ? Handler->EntityManager.GetLocalPlayer() : nullptr;
    const uint64 Passenger = Owner && Seat != INDEX_NONE ? Handler->GetEjectableVehiclePassenger(Seat) : 0;
    if (!Passenger)
    {
        lua_pushnil(L);
        return 1;
    }

    // Store the full GUID in Lua-owned storage rather than converting it to a number.
    new (lua_newuserdata(L, sizeof(FVehicleEjectSelection))) FVehicleEjectSelection{Owner->Guid, Passenger, Owner->VehicleId, Seat};
    lua_pushcclosure(L, [](lua_State* S) -> int
    {
        const auto* Selection = static_cast<const FVehicleEjectSelection*>(lua_touserdata(S, lua_upvalueindex(1)));
        auto* CurrentHandler = VehicleEjectHandler(S);
        const auto* CurrentOwner = CurrentHandler ? CurrentHandler->EntityManager.GetLocalPlayer() : nullptr;
        if (CurrentOwner && Selection && CurrentOwner->Guid == Selection->Owner && CurrentOwner->VehicleId == Selection->VehicleId)
            CurrentHandler->RequestVehiclePassengerEject(Selection->Seat, Selection->Passenger);
        return 0;
    }, 1);
    return 1;
}

struct FVehicleView
{
    const FWowEntity* Rider = nullptr;
    const FWowEntity* Base = nullptr;
    const FMapUiDbc::FVehicle* Vehicle = nullptr;
    const FMapUiDbc::FVehicleSeat* Seat = nullptr;
};
FVehicleView View(lua_State* L, bool bLocal)
{
    FVehicleView V;
    const auto* C = WowLuaApi::GetContext(L);
    if (!C || !C->ConnectionManager) return V;
    const auto& H = C->ConnectionManager->PacketHandler;
    V.Rider = bLocal ? H.EntityManager.GetLocalPlayer() : WowLuaApi::ResolveUnitToken(L);
    V.Base = H.GetRiddenVehicle(V.Rider);
    if (V.Base)
    {
        const auto& D = FDbcStore::Get().MapUi();
        V.Vehicle = D.Vehicle(V.Base->VehicleId);
        V.Seat = D.Seat(V.Base->VehicleId, V.Rider->Movement.TransportSeat);
    }
    return V;
}
int LocalFlag(lua_State* L, uint32 Mask)
{
    const auto V = View(L,true);
    if (V.Seat && (V.Seat->Flags & Mask)) lua_pushinteger(L,1); else lua_pushnil(L);
    return 1;
}
const char* VehicleSkin(const FMapUiDbc::FVehicleSeat* Seat)
{
    static const char* const Skins[] = {"Natural", "Mechanical"};
    return Seat && Seat->Skin < UE_ARRAY_COUNT(Skins) ? Skins[Seat->Skin] : "";
}
const FMapUiDbc::FVehicleSeat* UnitSeat(lua_State* L)
{
    const auto* Context = WowLuaApi::GetContext(L);
    const uint64 Guid = WowLuaApi::ResolveUnitTokenGuid(L);
    if (!Context || !Context->ConnectionManager || !Guid) return nullptr;
    const uint32 SeatId = WowLuaApi::ResolveVehicleSeatId(Context->ConnectionManager->PacketHandler, Guid);
    return FDbcStore::Get().MapUi().SeatById(SeatId);
}

int PushVehicleEventArgs(lua_State* L, const char* Unit, const FMapUiDbc::FVehicleSeat* Seat, uint32 Indicator)
{
    const auto* Sound = Seat && Seat->EnterUiSound
        ? FDbcStore::Get().SoundEntries().GetById(Seat->EnterUiSound) : nullptr;
    lua_pushstring(L, Unit);
    lua_pushboolean(L, Seat && (Seat->Flags & 0x20000000));
    lua_pushstring(L, VehicleSkin(Seat));
    lua_pushstring(L, Sound ? TCHAR_TO_UTF8(*Sound->Name) : "");
    lua_pushboolean(L, Seat && (Seat->Flags & 0x800));
    lua_pushinteger(L, Indicator);
    return 6;
}

bool RiderState(lua_State* L,bool bIncludeBoarding)
{
    const auto V=View(L,false);
    if (!V.Rider) return false;
    if (V.Base)
        return bIncludeBoarding || !(V.Rider->Movement.bHasActiveSpline && (V.Rider->Movement.SplineFlags & 0x00800000));
    const auto* C=WowLuaApi::GetContext(L);
    const auto& H=C->ConnectionManager->PacketHandler;
    const auto* Remote=H.EntityManager.Find(V.Rider->Guid) ? nullptr : H.RemoteGroupMembers.Find(V.Rider->Guid);
    return Remote && (Remote->Status & 0x200);
}

void RefreshVehicleVitals(FWowLuaContext& Context, const FWowEntity* Base, bool bEntered)
{
    if (!Base || !Base->IsUnit() || !bEntered)
    {
        Context.DisplayedVehicleVitals.Reset();
        return;
    }
    const auto& Unit = static_cast<const FWowUnitEntity&>(*Base);
    const uint8 PowerType = Unit.GetPowerTypeId();
    const FWowLuaContext::FVehicleVitals Current{
        Unit.GetHealth(), Unit.GetMaxHealth(), Unit.GetPower(PowerType), Unit.GetMaxPower(PowerType), PowerType};
    const auto Previous = Context.DisplayedVehicleVitals;
    Context.DisplayedVehicleVitals = Current;
    // UNIT_ENTERED_VEHICLE initializes the bars for the new unit.
    if (Base->Guid != Context.DisplayedVehicle || !Previous.IsSet()) return;

    if (Current.MaxHealth != Previous->MaxHealth)
        Context.EventSystem->FireEvent(TEXT("UNIT_MAXHEALTH"), {TEXT("vehicle")});
    else if (Current.Health != Previous->Health)
        Context.EventSystem->FireEvent(TEXT("UNIT_HEALTH"), {TEXT("vehicle")});

    static const TCHAR* const PowerEvents[] = {
        TEXT("UNIT_MANA"), TEXT("UNIT_RAGE"), TEXT("UNIT_FOCUS"), TEXT("UNIT_ENERGY"),
        TEXT("UNIT_HAPPINESS"), TEXT("UNIT_MANA"), TEXT("UNIT_RUNIC_POWER")};
    static const TCHAR* const MaxPowerEvents[] = {
        TEXT("UNIT_MAXMANA"), TEXT("UNIT_MAXRAGE"), TEXT("UNIT_MAXFOCUS"), TEXT("UNIT_MAXENERGY"),
        TEXT("UNIT_MAXHAPPINESS"), TEXT("UNIT_MAXMANA"), TEXT("UNIT_MAXRUNIC_POWER")};
    const uint8 EventIndex = PowerType < UE_ARRAY_COUNT(PowerEvents) ? PowerType : 0;
    if (PowerType != Previous->PowerType)
        Context.EventSystem->FireEvent(TEXT("UNIT_DISPLAYPOWER"), {TEXT("vehicle")});
    else if (Current.MaxPower != Previous->MaxPower)
        Context.EventSystem->FireEvent(MaxPowerEvents[EventIndex], {TEXT("vehicle")});
    else if (Current.Power != Previous->Power)
        Context.EventSystem->FireEvent(PowerEvents[EventIndex], {TEXT("vehicle")});
}
}
void WowLuaApi::NotifyGroupVehicleSeat(FWowLuaContext& Context, const FString& Token, uint32 SeatId)
{
    if (!SeatId)
    {
        Context.EventSystem->FireEvent(TEXT("UNIT_EXITED_VEHICLE"), {Token});
        return;
    }
    const auto* Seat = FDbcStore::Get().MapUi().SeatById(SeatId);
    Context.EventSystem->FireEventTyped(TEXT("UNIT_ENTERED_VEHICLE"), [&](lua_State* L) {
        return PushVehicleEventArgs(L, TCHAR_TO_UTF8(*Token), Seat, 0);
    });
}

void WowLuaApi::RegisterVehicleApi(lua_State* L)
{
    RegisterVehicleAim(L);
    lua_register(L, "CanEjectPassengerFromSeat", [](lua_State* S) -> int
    {
        const int32 Seat = EjectVehicleSeatIndex(S);
        const auto* Handler = VehicleEjectHandler(S);
        lua_pushboolean(S, Handler && Seat != INDEX_NONE && Handler->GetEjectableVehiclePassenger(Seat));
        return 1;
    });
    lua_register(L, "EjectPassengerFromSeat", [](lua_State* S) -> int
    {
        const int32 Seat = EjectVehicleSeatIndex(S);
        if (auto* Handler = VehicleEjectHandler(S); Handler && Seat != INDEX_NONE)
            if (const uint64 Passenger = Handler->GetEjectableVehiclePassenger(Seat))
                Handler->RequestVehiclePassengerEject(Seat, Passenger);
        return 0;
    });
    lua_register(L, "IdleWowCaptureVehiclePassengerEject", CaptureVehiclePassengerEject);
    lua_register(L,"UnitInVehicle",[](lua_State* S)->int {if (RiderState(S,false)) lua_pushinteger(S,1); else lua_pushnil(S); return 1;});
    lua_register(L,"UnitUsingVehicle",[](lua_State* S)->int {if (RiderState(S,true)) lua_pushinteger(S,1); else lua_pushnil(S); return 1;});
    lua_register(L,"UnitHasVehicleUI",[](lua_State* S)->int {
        const auto* Seat = UnitSeat(S);
        lua_pushboolean(S, Seat && (Seat->Flags & 0x20000000));
        return 1;
    });
    lua_register(L,"UnitTargetsVehicleInRaidUI",[](lua_State* S)->int {
        const auto* Seat = UnitSeat(S);
        lua_pushboolean(S, Seat && (Seat->FlagsB & 0x8));
        return 1;
    });
    lua_register(L,"UnitVehicleSkin",[](lua_State* S)->int {
        const auto* Seat = UnitSeat(S);
        if (!Seat) return 0;
        lua_pushstring(S, VehicleSkin(Seat));
        return 1;
    });
    lua_register(L,"UnitControllingVehicle",[](lua_State* S)->int {
        const auto V=View(S,false);
        lua_pushboolean(S,V.Base && V.Rider->GetField64(UnitField::CHARM)==V.Base->Guid); return 1;
    });
    lua_register(L,"CanExitVehicle",[](lua_State* S)->int {return LocalFlag(S,0x02000000);});
    lua_register(L,"CanSwitchVehicleSeats",[](lua_State* S)->int {return LocalFlag(S,0x04000000);});
    lua_register(L,"CanSwitchVehicleSeat",[](lua_State* S)->int {
        const auto V = View(S, true);
        lua_pushboolean(S, V.Seat && (V.Seat->Flags & 0x04000000));
        return 1;
    });
    lua_register(L,"VehicleExit",[](lua_State* S)->int {
        const auto* C=GetContext(S); if (C && C->ConnectionManager) C->ConnectionManager->PacketHandler.RequestVehicleExit(); return 0;
    });
    lua_register(L,"VehiclePrevSeat",[](lua_State* S)->int {
        const auto* C = GetContext(S);
        if (C && C->ConnectionManager) C->ConnectionManager->PacketHandler.RequestVehicleSeatStep(false);
        return 0;
    });
    lua_register(L,"VehicleNextSeat",[](lua_State* S)->int {
        const auto* C = GetContext(S);
        if (C && C->ConnectionManager) C->ConnectionManager->PacketHandler.RequestVehicleSeatStep(true);
        return 0;
    });
    lua_register(L,"UnitSwitchToVehicleSeat",[](lua_State* S)->int {
        const auto* C = GetContext(S);
        const auto* Rider = ResolveUnitToken(S);
        const lua_Integer Index = lua_tointeger(S, 2);
        if (C && C->ConnectionManager && Rider && Index >= 1 && Index <= MAX_int32
            && Rider->Guid == C->ConnectionManager->PacketHandler.EntityManager.LocalPlayerGuid)
        {
            C->ConnectionManager->PacketHandler.RequestVehicleSeatSwitch(int32(Index - 1));
        }
        return 0;
    });
    lua_register(L,"IsVehicleAimAngleAdjustable",[](lua_State* S)->int {
        const auto V = View(S, true);
        if (V.Vehicle && (V.Vehicle->Flags & 0x400)) lua_pushinteger(S, 1); else lua_pushnil(S);
        return 1;
    });
    lua_register(L,"GetVehicleUIIndicator",[](lua_State* S)->int {
        const auto* I=FDbcStore::Get().MapUi().Indicator(luaL_checkinteger(S,1));
        if (!I) return 0;
        lua_pushstring(S,TCHAR_TO_UTF8(*I->Texture)); lua_pushinteger(S,I->Seats.Num()); return 2;
    });
    lua_register(L,"GetVehicleUIIndicatorSeat",[](lua_State* S)->int {
        const auto* I=FDbcStore::Get().MapUi().Indicator(luaL_checkinteger(S,1));
        const int32 Index=luaL_checkinteger(S,2)-1;
        if (!I || !I->Seats.IsValidIndex(Index)) return 0;
        const auto& Seat=I->Seats[Index]; lua_pushinteger(S,Seat.VirtualIndex);
        lua_pushnumber(S,Seat.Position.X); lua_pushnumber(S,Seat.Position.Y); return 3;
    });
    lua_register(L,"UnitVehicleSeatInfo",[](lua_State* S)->int {
        const auto* C = GetContext(S);
        const lua_Integer Index = luaL_checkinteger(S,2);
        if (!C || !C->ConnectionManager || Index < 1 || Index > MAX_int32) return 0;
        const auto& H = C->ConnectionManager->PacketHandler;
        const auto* Rider = ResolveUnitToken(S);
        const FWowEntity* Root = nullptr;
        int8 Slot = -1;
        const auto* Base = H.ResolveVehicleVirtualSeat(Rider, int32(Index - 1), Slot, &Root);
        const auto* Seat = Base ? FDbcStore::Get().MapUi().Seat(Base->VehicleId, Slot) : nullptr;
        if (!Seat) return 0;
        FString Name;
        if (const auto* Occupant = H.FindVehicleSeatOccupant(Base->Guid, Slot))
        {
            if (Occupant->Guid == H.EntityManager.LocalPlayerGuid) Name = C->ConnectionManager->GetCharacterName();
            else Name = Occupant->IsPlayer() ? H.PlayerNameCache.FindRef(Occupant->Guid) : H.CreatureNameCache.FindRef(Occupant->Entry);
        }
        lua_pushstring(S, (Seat->Flags & 0x800) ? (Base == Root ? "Root" : "Child") : "None");
        if (Name.IsEmpty()) lua_pushnil(S); else lua_pushstring(S,TCHAR_TO_UTF8(*Name));
        lua_pushnil(S); lua_pushboolean(S,Seat->FlagsB&0x20); lua_pushboolean(S,Seat->Flags&0x04000000); return 5;
    });
}

void WowLuaApi::InstallVehicleSeatMenu(FWowLuaVM& Lua)
{
    Lua.ExecuteString(TEXT(R"LUA(
        local menu = VehicleSeatIndicatorDropDown
        local stockClick = VehicleSeatIndicatorButton_OnClick
        local capture = IdleWowCaptureVehiclePassengerEject
        if not menu or type(stockClick) ~= "function" or type(capture) ~= "function" then return end

        VehicleSeatIndicatorButton_OnClick = function(self, button, ...)
            if button == "RightButton" then
                local seat = self.virtualID
                local ejectPassenger = capture(seat)
                if ejectPassenger then
                    ToggleDropDownMenu(1, seat, menu, self:GetName(), 0, -5, ejectPassenger)
                    return
                end
            end
            return stockClick(self, button, ...)
        end

        menu.initialize = function(_, level, ejectPassenger)
            if level ~= 1 or type(ejectPassenger) ~= "function" then return end
            local info = UIDropDownMenu_CreateInfo()
            info.text = EJECT_PASSENGER
            info.func = function()
                ejectPassenger()
                PlaySound("UChatScrollButton")
            end
            UIDropDownMenu_AddButton(info)
        end
    )LUA"), TEXT("=vehicle_passenger_eject_menu"));
}

void WowLuaApi::UpdateVehicleState(lua_State* L)
{
    auto* C=GetContext(L);
    if (!C || !C->EventSystem || !C->ConnectionManager) return;
    const auto& Handler = C->ConnectionManager->PacketHandler;
    const uint64 ActionBarGuid = Handler.HasControlledVehicleActionBar() ? Handler.PetActionBar.PetGuid : 0;
    if (ActionBarGuid != C->DisplayedVehicleActionBarGuid)
    {
        const bool bPageChanged = (ActionBarGuid == 0) != (C->DisplayedVehicleActionBarGuid == 0);
        C->DisplayedVehicleActionBarGuid = ActionBarGuid;
        if (bPageChanged)
        {
            C->EventSystem->FireEvent(TEXT("ACTIONBAR_PAGE_CHANGED"));
            C->EventSystem->FireEvent(TEXT("UPDATE_BONUS_ACTIONBAR"));
        }
        // A new vehicle can make the same numbered slots usable after the pet packet.
        C->EventSystem->FireEventNumbers(TEXT("ACTIONBAR_SLOT_CHANGED"), {0.});
    }
    const auto V=View(L,true);
    const uint32 Kit=V.Rider ? V.Rider->VehicleId : 0;
    if (Kit!=C->DisplayedPlayerVehicleKit)
    {
        C->DisplayedPlayerVehicleKit=Kit;
        const auto* Row=FDbcStore::Get().MapUi().Vehicle(Kit);
        C->EventSystem->FireEventTyped(Kit?TEXT("PLAYER_GAINS_VEHICLE_DATA"):TEXT("PLAYER_LOSES_VEHICLE_DATA"),[&](lua_State* S) {
            lua_pushstring(S,"player"); lua_pushinteger(S,Row?Row->Indicator:0); return 2;
        });
    }
    const uint64 Base=V.Base ? V.Base->Guid : 0;
    const int8 Seat=V.Base ? V.Rider->Movement.TransportSeat : -1;
    const uint64 Watched=Base ? Base : (Kit ? V.Rider->Guid : 0);
    uint64 Occupants[8]={};
    if (Watched) for (const auto& Pair:C->ConnectionManager->PacketHandler.EntityManager.GetAll())
    {
        const auto& M=Pair.Value->Movement;
        if (M.TransportGuid==Watched && M.TransportSeat>=0 && M.TransportSeat<8) Occupants[M.TransportSeat]=Pair.Key;
    }
    const bool bSeatChange=Base!=C->DisplayedVehicle || Seat!=C->DisplayedVehicleSeat;
    const bool bEntered=Base && !(V.Rider->Movement.bHasActiveSpline && (V.Rider->Movement.SplineFlags & 0x00800000));
    RefreshVehicleVitals(*C, V.Base, bEntered);
    const bool bOccupantsChanged=FMemory::Memcmp(Occupants,C->DisplayedVehicleOccupants,sizeof(Occupants))!=0;
    if (!bSeatChange && bEntered==C->bDisplayedVehicleEntered && !bOccupantsChanged) return;
    const uint64 Previous=C->DisplayedVehicle;
    C->DisplayedVehicle=Base; C->DisplayedVehicleSeat=Seat;
    const bool bNewlyEntered=bEntered && (!C->bDisplayedVehicleEntered || bSeatChange);
    C->bDisplayedVehicleEntered=bEntered;
    FMemory::Memcpy(C->DisplayedVehicleOccupants,Occupants,sizeof(Occupants));
    if (Previous && Previous!=Base)
    {
        C->EventSystem->FireEvent(TEXT("UNIT_EXITING_VEHICLE"),{TEXT("player")});
        C->EventSystem->FireEvent(TEXT("UNIT_EXITED_VEHICLE"),{TEXT("player")});
    }
    if (Base)
    {
        auto Args=[&](lua_State* S) {
            return PushVehicleEventArgs(S, "player", V.Seat, V.Vehicle ? V.Vehicle->Indicator : 0);
        };
        if (bSeatChange) C->EventSystem->FireEventTyped(TEXT("UNIT_ENTERING_VEHICLE"),Args);
        if (bNewlyEntered) C->EventSystem->FireEventTyped(TEXT("UNIT_ENTERED_VEHICLE"),Args);
    }
    C->EventSystem->FireEvent(TEXT("VEHICLE_UPDATE"));
    C->EventSystem->FireEvent(TEXT("VEHICLE_PASSENGERS_CHANGED"));
}
#else
void WowLuaApi::RegisterVehicleApi(lua_State*) {}
void WowLuaApi::InstallVehicleSeatMenu(FWowLuaVM&) {}
void WowLuaApi::UpdateVehicleState(lua_State*) {}
void WowLuaApi::NotifyGroupVehicleSeat(FWowLuaContext&, const FString&, uint32) {}
#endif
