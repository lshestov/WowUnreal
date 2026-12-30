#include "LuaApiRegistry.h"
#include "Formats/Dbc/DbcStore.h"
#include "WowBarberShop.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"

#if __has_include("lua.h")
extern "C" {
#include "lua.h"
#include "lauxlib.h"
}

namespace
{
FWowPacketHandler* Packets(lua_State* L)
{
    const auto* Context = WowLuaApi::GetContext(L);
    return Context && Context->ConnectionManager ? &Context->ConnectionManager->PacketHandler : nullptr;
}

const FWowBarberSelection* OpenSelection(const FWowPacketHandler* Handler)
{
    return Handler && Handler->Barber.Open && Handler->Barber.PlayerGuid &&
        Handler->Barber.PlayerGuid == Handler->EntityManager.LocalPlayerGuid
        ? &Handler->Barber.Selection : nullptr;
}

int32 ReadSlot(lua_State* L)
{
    const double Slot = luaL_checknumber(L, 1);
    return Slot >= 1 && Slot < 5 ? int32(Slot) : 0;
}

bool ReadBackward(lua_State* L)
{
    if (lua_type(L, 2) == LUA_TBOOLEAN) return lua_toboolean(L, 2) != 0;
    if (lua_type(L, 2) == LUA_TNUMBER)
    {
        const double Value = lua_tonumber(L, 2);
        return FMath::IsFinite(Value) && (Value >= 1 || Value <= -1);
    }
    if (lua_type(L, 2) != LUA_TSTRING) return false;
    const char* Text = lua_tostring(L, 2);
    const TCHAR First = FChar::ToLower(TCHAR(*Text));
    return (First >= '1' && First <= '9') || First == 't' || First == 'y' ||
        FCStringAnsi::Stricmp(Text, "on") == 0 || FCStringAnsi::Stricmp(Text, "enabled") == 0;
}

int GetStyleInfo(lua_State* L)
{
    const auto* Selection = OpenSelection(Packets(L));
    if (!Selection) return 0;
    const int32 Slot = ReadSlot(L);
    if (!Slot || (Slot == 4 && !Selection->CanAlterSkin())) return 0;

    if (Slot == 2)
    {
        lua_pushnil(L);
        lua_pushnil(L);
    }
    else
    {
        const FString Name = Selection->Name(Slot);
        const FString Description = Selection->Description(Slot);
        lua_pushstring(L, TCHAR_TO_UTF8(*Name));
        lua_pushstring(L, TCHAR_TO_UTF8(*Description));
    }
    lua_pushnumber(L, Selection->Cost(Slot));
    if (Selection->IsCurrent(Slot)) lua_pushinteger(L, 1);
    else lua_pushnil(L);
    return 4;
}

int GetCustomization(lua_State* L, bool bFacial)
{
    const auto* Handler = Packets(L);
    FString Label;
    if (const auto* Selection = OpenSelection(Handler))
    {
        Label = bFacial ? Selection->FacialLabel() : Selection->HairLabel();
    }
    else if (const auto* Player = Handler ? Handler->EntityManager.GetLocalPlayer() : nullptr)
    {
        if (const auto* Race = FDbcStore::Get().ChrRaces().GetById(Player->GetRaceId()))
        {
            Label = bFacial ? (Player->GetGenderId() == 1 ? Race->FacialHairCustomization2 : Race->FacialHairCustomization1)
                : Race->HairCustomization;
        }
    }
    lua_pushstring(L, Label.IsEmpty() ? "NORMAL" : TCHAR_TO_UTF8(*Label));
    return 1;
}

void RunPanelScript(lua_State* L, const char* Script)
{
    if (luaL_dostring(L, Script) != 0)
    {
        UE_LOG(LogWowLuaFrame, Warning, TEXT("Barber Shop FrameXML: %hs"), lua_tostring(L, -1));
        lua_pop(L, 1);
    }
}

void PublishOpenState(lua_State* L, FWowLuaContext& Context, bool bOpen)
{
    Context.bBarberShopOpenPublished = bOpen;
    Context.EventSystem->FireEvent(bOpen ? TEXT("BARBER_SHOP_OPEN") : TEXT("BARBER_SHOP_CLOSE"));
    if (bOpen)
    {
        // The addon initializes its layout on first load. It can already be loaded when a chair opens.
        RunPanelScript(L, R"LUA(
            if not BarberShopFrame then return end
            BarberShop_UpdateHairCustomization()
            BarberShop_UpdateFacialHairCustomization()
            if CanAlterSkin() then
                if not BarberShopFrameSelector4:IsShown() then BarberShop_ToFourAttributeFormat() end
            elseif BarberShopFrameSelector4:IsShown() then
                BarberShopFrameSelector4:Hide()
                BarberShopFrameSelector2:SetPoint("TOPLEFT", BarberShopFrameSelector1, "BOTTOMLEFT", 0, -1)
                BarberShopFrameSelector3:SetPoint("TOPLEFT", BarberShopFrameSelector2, "BOTTOMLEFT", 0, -1)
                BarberShopFrameMoneyFrame:SetPoint("TOP", BarberShopFrameSelector3, "BOTTOM", 7, -10)
                BarberShopFrameOkayButton:SetPoint("RIGHT", BarberShopFrameSelector3, "BOTTOM", -2, -48)
            end
            BarberShop_UpdateCost()
        )LUA");
    }
    else
    {
        // Stock UIParent only hides a visible frame. A hidden UIParent can still own a shown panel.
        RunPanelScript(L, R"LUA(
            if BarberShopFrame and BarberShopFrame:IsShown() then BarberShopFrame:Hide() end
            if BarberShopBannerFrame and BarberShopBannerFrame:IsShown() then BarberShopBannerFrame:Hide() end
        )LUA");
    }
}
}

void WowLuaApi::RegisterBarberShopApi(lua_State* L)
{
    static const luaL_Reg Functions[] = {
        {"GetBarberShopStyleInfo", GetStyleInfo},
        {"GetBarberShopTotalCost", [](lua_State* State) -> int
        {
            const auto* Selection = OpenSelection(Packets(State));
            lua_pushnumber(State, Selection ? Selection->TotalCost() : 0);
            return 1;
        }},
        {"SetNextBarberShopStyle", [](lua_State* State) -> int
        {
            const int32 Slot = ReadSlot(State);
            if (auto* Handler = Packets(State); Slot && OpenSelection(Handler))
                Handler->NextBarberStyle(Slot, ReadBackward(State));
            return 0;
        }},
        {"BarberShopReset", [](lua_State* State) -> int
        {
            if (auto* Handler = Packets(State); OpenSelection(Handler)) Handler->ResetBarberShop();
            lua_pushnil(State);
            return 1;
        }},
        {"CancelBarberShop", [](lua_State* State) -> int
        {
            if (auto* Handler = Packets(State); OpenSelection(Handler)) Handler->CancelBarberShop();
            return 0;
        }},
        {"ApplyBarberShopStyle", [](lua_State* State) -> int
        {
            if (auto* Handler = Packets(State); OpenSelection(Handler)) Handler->ApplyBarberStyle();
            return 0;
        }},
        {"CanAlterSkin", [](lua_State* State) -> int
        {
            const auto* Selection = OpenSelection(Packets(State));
            lua_pushboolean(State, Selection && Selection->CanAlterSkin());
            return 1;
        }},
        {"GetHairCustomization", [](lua_State* State) -> int { return GetCustomization(State, false); }},
        {"GetFacialHairCustomization", [](lua_State* State) -> int { return GetCustomization(State, true); }},
        {nullptr, nullptr},
    };
    for (const luaL_Reg* Entry = Functions; Entry->name; ++Entry)
    {
        lua_pushcfunction(L, Entry->func);
        lua_setglobal(L, Entry->name);
    }
}

void WowLuaApi::UpdateBarberShopUi(lua_State* L)
{
    auto* Context = GetContext(L);
    if (!Context || !Context->EventSystem || !Context->ConnectionManager) return;
    auto& Handler = Context->ConnectionManager->PacketHandler;
    auto& Events = *Context->EventSystem;
    // Lua can enqueue an action while handling an event. Deliver newly enqueued work on the next tick.
    const auto Pending = MoveTemp(Handler.Barber.Events);
    for (const EWowBarberEvent Event : Pending)
    {
        switch (Event)
        {
        case EWowBarberEvent::Open: PublishOpenState(L, *Context, true); break;
        case EWowBarberEvent::Close: PublishOpenState(L, *Context, false); break;
        case EWowBarberEvent::Success: Events.FireEvent(TEXT("BARBER_SHOP_SUCCESS")); break;
        case EWowBarberEvent::Applied:
            Events.FireEvent(TEXT("BARBER_SHOP_APPEARANCE_APPLIED"));
            Events.FireEvent(TEXT("UNIT_PORTRAIT_UPDATE"), {TEXT("player")});
            Events.FireEvent(TEXT("UNIT_MODEL_CHANGED"), {TEXT("player")});
            break;
        case EWowBarberEvent::NoMoney:
            Events.FireEvent(TEXT("UI_ERROR_MESSAGE"), {Events.ResolveText(TEXT("ERR_NOT_ENOUGH_MONEY"))});
            break;
        case EWowBarberEvent::NotSeated:
            Events.FireEvent(TEXT("UI_ERROR_MESSAGE"), {Events.ResolveText(TEXT("ERR_NOT_BARBER_SITTING"))});
            break;
        }
    }
    // A reloaded UI may attach after the original Open event was consumed.
    if (Handler.Barber.Events.IsEmpty() && Context->bBarberShopOpenPublished != Handler.Barber.Open)
        PublishOpenState(L, *Context, Handler.Barber.Open);
}
#else
void WowLuaApi::RegisterBarberShopApi(lua_State*) {}
void WowLuaApi::UpdateBarberShopUi(lua_State*) {}
#endif
