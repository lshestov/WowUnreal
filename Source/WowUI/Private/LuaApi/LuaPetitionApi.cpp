#include "LuaApiRegistry.h"
#include "WowConnectionManager.h"
#include "WowEventSystem.h"
#include "WowLuaVM.h"

#if __has_include("lua.h")
extern "C" {
#include "lua.h"
#include "lauxlib.h"
}

struct FWowPetitionUiView
{
    uint64 RegistrarGuid = 0;
    uint64 CharterGuid = 0;
    uint64 WaitingDecliner = 0;
    uint64 WaitingOfferError = 0;
    uint32 RegistrarRevision = 0;
    uint32 CharterRevision = 0;
    uint32 SignRevision = 0;
    uint32 DeclineRevision = 0;
    uint32 OfferErrorRevision = 0;
    uint32 TurnInRevision = 0;
    uint8 ItemTemplates = 0;
    uint8 WaitingVendorRow = 0;
    bool bArena = false;
    bool bHasArenaCharter = false;
    bool bClosingRegistrar = false;
    bool bClosingCharter = false;
    bool bCanSign = false;
    FString OwnerName;
    TArray<FString> SignerNames;
};

namespace
{
FWowPacketHandler* PetitionPackets(FWowLuaContext* Context)
{
    return Context && Context->ConnectionManager ? &Context->ConnectionManager->PacketHandler : nullptr;
}

FWowPetitionUiView& PetitionView(FWowLuaContext& Context)
{
    if (!Context.PetitionUi) Context.PetitionUi = MakeShared<FWowPetitionUiView>();
    return *Context.PetitionUi;
}

void PetitionFlag(lua_State* L, bool Value)
{
    if (Value) lua_pushinteger(L, 1);
    else lua_pushnil(L);
}

void PushPetitionText(lua_State* L, const FString& Text)
{
    lua_pushstring(L, TCHAR_TO_UTF8(*Text));
}

FString PetitionPlayerName(const FWowLuaContext& Context, const FWowPacketHandler& Handler, uint64 Guid)
{
    if (Guid && Guid == Handler.EntityManager.LocalPlayerGuid && Context.ConnectionManager &&
        !Context.ConnectionManager->GetCharacterName().IsEmpty()) return Context.ConnectionManager->GetCharacterName();
    return Handler.PlayerNameCache.FindRef(Guid);
}

void PetitionMessage(FWowLuaContext& Context, const TCHAR* Key, const FString& Name = FString(), bool bInfo = false)
{
    if (!Context.EventSystem) return;
    FString Message = Context.EventSystem->ResolveText(Key);
    if (!Name.IsEmpty()) Message = Message.Replace(TEXT("%s"), *Name);
    if (bInfo) Context.EventSystem->FireChatMessage(0, 0, 0, FString(), Message, FString());
    else Context.EventSystem->FireEvent(TEXT("UI_ERROR_MESSAGE"), {Message});
}

uint32 PetitionEntry(uint32 TeamSize)
{
    switch (TeamSize)
    {
        case 0: return 5863;
        case 2: return 23560;
        case 3: return 23561;
        case 5: return 23562;
        default: return 0;
    }
}

uint64 OwnedCharter(const FWowPacketHandler& Handler, uint32 Entry)
{
    if (!Entry) return 0;
    for (const auto* Item : Handler.EntityManager.GetInventoryItems(false, false))
    {
        if (Item->Entry == Entry && Item->GetEnchantmentId(0) && !Item->IsWrapped()) return Item->Guid;
    }
    return 0;
}

bool HasArenaCharter(const FWowPacketHandler& Handler)
{
    for (const auto* Item : Handler.EntityManager.GetInventoryItems(false, false))
    {
        if ((Item->Entry == PetitionEntry(2) || Item->Entry == PetitionEntry(3) || Item->Entry == PetitionEntry(5)) &&
            Item->GetEnchantmentId(0) && !Item->IsWrapped()) return true;
    }
    return false;
}

bool PetitionCanSign(const FWowPacketHandler& Handler)
{
    const auto& Charter = Handler.Petition.Charter;
    const auto* Player = Handler.EntityManager.GetLocalPlayer();
    return Player && Charter.IsReady() && Charter.bOffer && !Charter.bSignPending &&
        Player->Guid != Charter.OwnerGuid && (Charter.TeamSize || !Player->GetField(PlayerField::GUILD_ID)) &&
        Charter.Signatures.Num() < static_cast<int32>(Charter.MaxSignatures) &&
        !Charter.Signatures.Contains(Player->Guid);
}

bool ParsePetitionName(lua_State* L, int32 Index, FWowLuaContext& Context, FString& OutName)
{
    size_t Size = 0;
    const char* Name = luaL_checklstring(L, Index, &Size);
    if (Size < 2 || Size > 96 || static_cast<size_t>(FCStringAnsi::Strlen(Name)) != Size)
    {
        PetitionMessage(Context, TEXT("ERR_NAME_INVALID"));
        return false;
    }
    OutName = UTF8_TO_TCHAR(Name);
    if (OutName.Len() < 2 || OutName.Len() > 24 || OutName.TrimStartAndEnd() != OutName)
    {
        PetitionMessage(Context, TEXT("ERR_NAME_INVALID"));
        return false;
    }
    return true;
}

void HidePetitionRenameDialogs(lua_State* L)
{
    for (const char* Dialog : {"RENAME_GUILD", "RENAME_ARENA_TEAM"})
    {
        lua_getglobal(L, "StaticPopup_Hide");
        if (lua_isfunction(L, -1))
        {
            lua_pushstring(L, Dialog);
            if (lua_pcall(L, 1, 0, 0) != 0)
            {
                UE_LOG(LogTemp, Warning, TEXT("Cannot close petition dialog: %s"), UTF8_TO_TCHAR(lua_tostring(L, -1)));
                lua_pop(L, 1);
            }
        }
        else lua_pop(L, 1);
    }
}

int BuyCharter(lua_State* L, int32 Slot, int32 NameArg, bool bGuild)
{
    auto* Context = WowLuaApi::GetContext(L);
    auto* Handler = PetitionPackets(Context);
    FString Name;
    bool bSent = false;
    if (Handler && Handler->Petition.Registrar.Guid && (!bGuild || !Handler->Petition.Registrar.bArena) &&
        Handler->Petition.Registrar.Offers.IsValidIndex(Slot) && ParsePetitionName(L, NameArg, *Context, Name))
    {
        bSent = Handler->BuyPetition(Handler->Petition.Registrar.Offers[Slot].Index, Name);
    }
    PetitionFlag(L, bSent);
    return 1;
}

void CloseRegistrar(FWowLuaContext* Context, bool bArena)
{
    if (auto* Handler = PetitionPackets(Context); Handler && Handler->Petition.Registrar.Guid &&
        Handler->Petition.Registrar.bArena == bArena && !PetitionView(*Context).bClosingRegistrar)
    {
        const uint64 VisibleGuid = PetitionView(*Context).RegistrarGuid;
        if (!VisibleGuid || VisibleGuid == Handler->Petition.Registrar.Guid) Handler->ClosePetitionRegistrar();
    }
}

bool BannerColor(lua_State* L, int32 Index, uint32& Color)
{
    int32 RGB[3];
    for (int32 Channel = 0; Channel < 3; ++Channel)
    {
        const double Value = luaL_checknumber(L, Index + Channel);
        if (!FMath::IsFinite(Value)) return false;
        RGB[Channel] = FMath::RoundToInt(FMath::Clamp(static_cast<float>(Value), 0.0f, 1.0f) * 255.0f);
    }
    Color = 0xff000000u | (uint32(RGB[0]) << 16) | (uint32(RGB[1]) << 8) | uint32(RGB[2]);
    return true;
}

void RegisterPetitionFunction(lua_State* L, const char* Name, lua_CFunction Function)
{
    lua_pushcfunction(L, Function);
    lua_setglobal(L, Name);
}
}

void WowLuaApi::InstallArenaBannerColorPicker(FWowLuaVM& Lua)
{
    // The stock banner opener only sets func on the shared picker. Use its
    // standard entry point to give each banner channel its own rollback state.
    Lua.ExecuteString(TEXT(R"LUA(
if type(PVPBannerFrame_OpenColorPicker) ~= 'function' or type(OpenColorPicker) ~= 'function' then return end

function PVPBannerFrame_OpenColorPicker(_, texture)
    local update
    if texture == PVPBannerFrameStandardEmblem then
        update = PVPBannerFrame_SetEmblemColor
    elseif texture == PVPBannerFrameStandardBorder then
        update = PVPBannerFrame_SetBorderColor
    elseif texture == PVPBannerFrameStandardBanner then
        update = PVPBannerFrame_SetBannerColor
    else
        return
    end

    local r, g, b, alpha = texture:GetVertexColor()
    OpenColorPicker({r = r, g = g, b = b, swatchFunc = update,
        cancelFunc = function(previous)
            texture.r, texture.g, texture.b = previous.r, previous.g, previous.b
            texture:SetVertexColor(previous.r, previous.g, previous.b, alpha)
        end})
end
)LUA"), TEXT("=ArenaBannerColorPicker"));
}

void WowLuaApi::RegisterPetitionApi(lua_State* L)
{
    RegisterPetitionFunction(L, "GetGuildCharterCost", [](lua_State* S) -> int
    {
        const auto* Handler = PetitionPackets(GetContext(S));
        const auto* Registrar = Handler ? &Handler->Petition.Registrar : nullptr;
        lua_pushinteger(S, Registrar && Registrar->Guid && !Registrar->bArena && !Registrar->Offers.IsEmpty()
            ? Registrar->Offers[0].Cost : 0);
        return 1;
    });
    RegisterPetitionFunction(L, "CloseGuildRegistrar", [](lua_State* S) -> int { CloseRegistrar(GetContext(S), false); return 0; });
    RegisterPetitionFunction(L, "ClosePetitionVendor", [](lua_State* S) -> int { CloseRegistrar(GetContext(S), true); return 0; });
    RegisterPetitionFunction(L, "BuyGuildCharter", [](lua_State* S) -> int { return BuyCharter(S, 0, 1, true); });
    RegisterPetitionFunction(L, "BuyPetition", [](lua_State* S) -> int
    {
        const lua_Integer Row = luaL_checkinteger(S, 1);
        return BuyCharter(S, Row >= 1 && Row <= 3 ? static_cast<int32>(Row - 1) : INDEX_NONE, 2, false);
    });
    RegisterPetitionFunction(L, "GetNumPetitionItems", [](lua_State* S) -> int
    {
        const auto* Handler = PetitionPackets(GetContext(S));
        lua_pushinteger(S, Handler && Handler->Petition.Registrar.Guid ? Handler->Petition.Registrar.Offers.Num() : 0);
        return 1;
    });
    RegisterPetitionFunction(L, "GetPetitionItemInfo", [](lua_State* S) -> int
    {
        const lua_Integer Index = luaL_checkinteger(S, 1);
        auto* Context = GetContext(S);
        const auto* Handler = PetitionPackets(Context);
        if (Handler && Handler->Petition.Registrar.Guid && Index >= 1 &&
            Index <= Handler->Petition.Registrar.Offers.Num())
        {
            const auto& Offer = Handler->Petition.Registrar.Offers[Index - 1];
            if (const auto* Item = QueryItemTemplate(Context, Offer.ItemEntry))
            {
                PushPetitionText(S, Item->Name);
                PushPetitionText(S, ItemIconForUi(Context, Offer.ItemEntry, Offer.DisplayId));
                lua_pushinteger(S, Offer.Cost);
                return 3;
            }
            if (Handler->Petition.Registrar.bArena) PetitionView(*Context).WaitingVendorRow = static_cast<uint8>(Index);
        }
        lua_pushnil(S);
        lua_pushnil(S);
        lua_pushinteger(S, 0);
        return 3;
    });
    RegisterPetitionFunction(L, "GetTabardInfo", [](lua_State* S) -> int
    {
        auto* Context = GetContext(S);
        auto* Handler = PetitionPackets(Context);
        if (Handler && Handler->Petition.Registrar.Guid && !Handler->Petition.Registrar.bArena)
        {
            const uint64 Guid = Handler->Petition.Registrar.Guid;
            TArray<uint8> Data;
            Data.Append(reinterpret_cast<const uint8*>(&Guid), sizeof(Guid));
            if (Handler->OnSendPacket.IsBound()) Handler->OnSendPacket.Execute(0x01F2, Data);
            CloseRegistrar(Context, false);
        }
        return 0;
    });
    RegisterPetitionFunction(L, "HasFilledPetition", [](lua_State* S) -> int
    {
        const auto* Handler = PetitionPackets(GetContext(S));
        PetitionFlag(S, Handler && Handler->Petition.Registrar.Guid && Handler->Petition.Registrar.bArena && HasArenaCharter(*Handler));
        return 1;
    });
    RegisterPetitionFunction(L, "TurnInGuildCharter", [](lua_State* S) -> int
    {
        auto* Context = GetContext(S);
        auto* Handler = PetitionPackets(Context);
        if (!Handler || !Handler->Petition.Registrar.Guid || Handler->Petition.Registrar.bArena) return 0;
        if (const uint64 Guid = OwnedCharter(*Handler, PetitionEntry(0))) Handler->TurnInPetition(Guid);
        else PetitionMessage(*Context, TEXT("ERR_NO_GUILD_CHARTER"));
        return 0;
    });
    RegisterPetitionFunction(L, "TurnInArenaPetition", [](lua_State* S) -> int
    {
        const lua_Integer Size = luaL_checkinteger(S, 1);
        auto* Context = GetContext(S);
        auto* Handler = PetitionPackets(Context);
        if (!Handler || !Handler->Petition.Registrar.Guid || !Handler->Petition.Registrar.bArena ||
            (Size != 2 && Size != 3 && Size != 5)) return 0;
        const uint64 Guid = OwnedCharter(*Handler, PetitionEntry(Size));
        if (!Guid)
        {
            PetitionMessage(*Context, TEXT("ERR_NO_ARENA_CHARTER"));
            return 0;
        }
        FWowPetitionBanner Banner;
        if (lua_gettop(S) == 1) Banner = {MAX_uint32, MAX_uint32, MAX_uint32, MAX_uint32, MAX_uint32};
        else
        {
            if (lua_gettop(S) < 12) return 0;
            const lua_Integer Icon = luaL_checkinteger(S, 5);
            const lua_Integer Border = luaL_checkinteger(S, 9);
            if (Icon < 1 || Icon > 102 || Border < 1 || Border > 6 ||
                !BannerColor(S, 2, Banner.Background) || !BannerColor(S, 6, Banner.IconColor) ||
                !BannerColor(S, 10, Banner.BorderColor)) return 0;
            Banner.Icon = Icon;
            Banner.Border = Border;
        }
        Handler->TurnInPetition(Guid, &Banner);
        return 0;
    });

    RegisterPetitionFunction(L, "GetPetitionInfo", [](lua_State* S) -> int
    {
        auto* Context = GetContext(S);
        const auto* Handler = PetitionPackets(Context);
        if (Handler && Handler->Petition.Charter.IsReady())
        {
            const auto& Charter = Handler->Petition.Charter;
            lua_pushstring(S, Charter.TeamSize ? "arena" : "guild");
            PushPetitionText(S, Charter.Name);
            PushPetitionText(S, Charter.Body);
            lua_pushinteger(S, Charter.MaxSignatures);
            const FString Owner = PetitionPlayerName(*Context, *Handler, Charter.OwnerGuid);
            if (Owner.IsEmpty()) lua_pushnil(S);
            else PushPetitionText(S, Owner);
            PetitionFlag(S, Charter.OwnerGuid == Handler->EntityManager.LocalPlayerGuid);
            lua_pushinteger(S, FMath::Min(uint32(Charter.RequiredSignatures), 9u));
        }
        else
        {
            lua_pushnil(S);
            lua_pushnil(S);
            lua_pushnil(S);
            lua_pushinteger(S, 0);
            lua_pushnil(S);
            lua_pushnil(S);
            lua_pushinteger(S, 0);
        }
        return 7;
    });
    RegisterPetitionFunction(L, "GetNumPetitionNames", [](lua_State* S) -> int
    {
        const auto* Handler = PetitionPackets(GetContext(S));
        lua_pushinteger(S, Handler && Handler->Petition.Charter.IsReady() ? Handler->Petition.Charter.Signatures.Num() : 0);
        return 1;
    });
    RegisterPetitionFunction(L, "GetPetitionNameInfo", [](lua_State* S) -> int
    {
        const lua_Integer Index = luaL_checkinteger(S, 1);
        auto* Context = GetContext(S);
        const auto* Handler = PetitionPackets(Context);
        const auto* Charter = Handler ? &Handler->Petition.Charter : nullptr;
        if (Charter && Charter->IsReady() && Index >= 1 && Index <= Charter->Signatures.Num())
        {
            const FString Name = PetitionPlayerName(*Context, *Handler, Charter->Signatures[Index - 1]);
            if (!Name.IsEmpty()) { PushPetitionText(S, Name); return 1; }
        }
        lua_pushnil(S);
        return 1;
    });
    RegisterPetitionFunction(L, "CanSignPetition", [](lua_State* S) -> int
    {
        const auto* Handler = PetitionPackets(GetContext(S));
        PetitionFlag(S, Handler && PetitionCanSign(*Handler));
        return 1;
    });
    RegisterPetitionFunction(L, "SignPetition", [](lua_State* S) -> int
    {
        auto* Handler = PetitionPackets(GetContext(S));
        const lua_Integer Choice = lua_isnumber(S, 1) ? lua_tointeger(S, 1) : 1;
        if (Handler && PetitionCanSign(*Handler) && Choice >= 0 && Choice <= MAX_uint8)
            Handler->SignPetition(static_cast<uint8>(Choice));
        return 0;
    });
    RegisterPetitionFunction(L, "OfferPetition", [](lua_State* S) -> int
    {
        auto* Context = GetContext(S);
        auto* Handler = PetitionPackets(Context);
        if (!Handler || !Handler->Petition.Charter.IsReady() ||
            Handler->Petition.Charter.OwnerGuid != Handler->EntityManager.LocalPlayerGuid) return 0;
        const uint64 Target = uint64(Context->ConnectionManager->GetTargetGuid());
        const auto* Peer = Handler->EntityManager.FindPlayer(Target);
        if (!Peer) return 0;
        if (Target == Handler->EntityManager.LocalPlayerGuid)
        {
            PetitionMessage(*Context, TEXT("ERR_PETITION_CREATOR"));
        }
        else if (Handler->OfferPetition(Target))
        {
            const FString Name = PetitionPlayerName(*Context, *Handler, Target);
            if (!Name.IsEmpty()) PetitionMessage(*Context, TEXT("ERR_PETITION_OFFERED_S"), Name, true);
        }
        return 0;
    });
    RegisterPetitionFunction(L, "RenamePetition", [](lua_State* S) -> int
    {
        auto* Context = GetContext(S);
        auto* Handler = PetitionPackets(Context);
        FString Name;
        if (Handler && Handler->Petition.Charter.IsReady() &&
            Handler->Petition.Charter.OwnerGuid == Handler->EntityManager.LocalPlayerGuid &&
            ParsePetitionName(S, 1, *Context, Name))
        {
            Handler->RenamePetition(Handler->Petition.Charter.Guid, Name);
        }
        return 0;
    });
    RegisterPetitionFunction(L, "ClosePetition", [](lua_State* S) -> int
    {
        auto* Context = GetContext(S);
        if (auto* Handler = PetitionPackets(Context); Handler && !PetitionView(*Context).bClosingCharter)
        {
            const uint64 VisibleGuid = PetitionView(*Context).CharterGuid;
            if (!VisibleGuid || VisibleGuid == Handler->Petition.Charter.Guid) Handler->ClosePetition();
            HidePetitionRenameDialogs(S);
        }
        return 0;
    });
}

bool WowLuaApi::UsePetitionItem(FWowLuaContext* Context, uint64 Guid, uint32 Entry, const FWowItemTemplate* Item)
{
    constexpr uint32 PetitionFlagMask = 0x00002000u;
    if ((!Item || !(Item->Flags & PetitionFlagMask)) && Entry != PetitionEntry(0) && Entry != PetitionEntry(2) &&
        Entry != PetitionEntry(3) && Entry != PetitionEntry(5)) return false;
    if (auto* Handler = PetitionPackets(Context); Handler && Guid) Handler->OpenPetitionItem(Guid);
    return true;
}

namespace
{
void UpdatePetitionRegistrar(lua_State* L, FWowLuaContext& Context, FWowPacketHandler& Handler, FWowPetitionUiView& View)
{
    auto& State = Handler.Petition;
    if (View.RegistrarGuid && View.RegistrarGuid != State.Registrar.Guid)
    {
        View.RegistrarGuid = 0;
        View.WaitingVendorRow = 0;
        if (View.bArena)
        {
            lua_getglobal(L, "ArenaRegistrarPurchaseFrame");
            if (lua_istable(L, -1))
            {
                lua_pushnil(L);
                lua_setfield(L, -2, "waitingForPetitionInfo");
            }
            lua_pop(L, 1);
        }
        const TGuardValue<bool> IgnoreOnHide(View.bClosingRegistrar, true);
        Context.EventSystem->FireEvent(View.bArena ? TEXT("PETITION_VENDOR_CLOSED") : TEXT("GUILD_REGISTRAR_CLOSED"));
    }

    if (!State.Registrar.Guid) return;
    const bool bOpened = !View.RegistrarGuid;
    if (bOpened)
    {
        View.RegistrarGuid = State.Registrar.Guid;
        View.bArena = State.Registrar.bArena;
        Context.EventSystem->FireEvent(View.bArena ? TEXT("PETITION_VENDOR_SHOW") : TEXT("GUILD_REGISTRAR_SHOW"));
    }
    if (!State.Registrar.Guid || !View.bArena) return;

    uint8 Templates = 0;
    for (const auto& Offer : State.Registrar.Offers)
    {
        if (Offer.Index >= 1 && Offer.Index <= 3 && WowLuaApi::QueryItemTemplate(&Context, Offer.ItemEntry))
            Templates |= 1 << (Offer.Index - 1);
    }
    const bool bOwned = HasArenaCharter(Handler);
    if (View.WaitingVendorRow && !(Templates & (1 << (View.WaitingVendorRow - 1)))) return;
    if (bOpened || View.WaitingVendorRow || Templates != View.ItemTemplates || bOwned != View.bHasArenaCharter ||
        View.RegistrarRevision != State.RegistrarRevision)
    {
        View.ItemTemplates = Templates;
        View.WaitingVendorRow = 0;
        View.bHasArenaCharter = bOwned;
        View.RegistrarRevision = State.RegistrarRevision;
        // The purchase script consumes its waiting flag on the first update.
        Context.EventSystem->FireEvent(TEXT("PETITION_VENDOR_UPDATE"));
    }
}

void UpdatePetitionWindow(lua_State* L, FWowLuaContext& Context, FWowPacketHandler& Handler, FWowPetitionUiView& View)
{
    auto& State = Handler.Petition;
    const uint64 Guid = State.Charter.IsReady() ? State.Charter.Guid : 0;
    if (View.CharterGuid && View.CharterGuid != Guid)
    {
        View.CharterGuid = 0;
        const TGuardValue<bool> IgnoreOnHide(View.bClosingCharter, true);
        HidePetitionRenameDialogs(L);
        Context.EventSystem->FireEvent(TEXT("PETITION_CLOSED"));
    }
    if (!Guid || State.Charter.Guid != Guid) return;

    FString Owner = PetitionPlayerName(Context, Handler, State.Charter.OwnerGuid);
    TArray<FString> Names;
    for (const uint64 Signer : State.Charter.Signatures) Names.Add(PetitionPlayerName(Context, Handler, Signer));
    const bool bCanSign = PetitionCanSign(Handler);
    if (View.CharterGuid == Guid && View.CharterRevision == State.CharterRevision &&
        View.bCanSign == bCanSign && View.OwnerName == Owner && View.SignerNames == Names) return;
    View.CharterGuid = Guid;
    View.CharterRevision = State.CharterRevision;
    View.OwnerName = MoveTemp(Owner);
    View.SignerNames = MoveTemp(Names);
    View.bCanSign = bCanSign;
    Context.EventSystem->FireEvent(TEXT("PETITION_SHOW"));
}
}

void WowLuaApi::UpdatePetitionState(lua_State* L)
{
    auto* Context = GetContext(L);
    auto* Handler = PetitionPackets(Context);
    if (!Handler || !Context->EventSystem) return;
    auto& View = PetitionView(*Context);
    auto& State = Handler->Petition;
    UpdatePetitionRegistrar(L, *Context, *Handler, View);
    UpdatePetitionWindow(L, *Context, *Handler, View);

    if (View.SignRevision != State.SignResultRevision)
    {
        View.SignRevision = State.SignResultRevision;
        const auto& Result = State.SignResult;
        if (Result.bLocalSigner)
        {
            static const TCHAR* Keys[] = {TEXT("ERR_PETITION_SIGNED"), TEXT("ERR_PETITION_ALREADY_SIGNED"),
                TEXT("ERR_PETITION_IN_GUILD"), TEXT("ERR_PETITION_CREATOR"), nullptr, TEXT("ERR_PETITION_NOT_SAME_SERVER"),
                nullptr, nullptr, TEXT("ERR_PETITION_FULL"), nullptr, TEXT("ERR_PETITION_ALREADY_SIGNED_OTHER"),
                TEXT("ERR_PETITION_RESTRICTED_ACCOUNT")};
            if (Result.Code < UE_ARRAY_COUNT(Keys) && Keys[Result.Code])
                PetitionMessage(*Context, Keys[Result.Code], FString(), Result.Code == 0);
        }
        else if (Result.Code == 0)
        {
            const FString Name = PetitionPlayerName(*Context, *Handler, Result.SignerGuid);
            if (!Name.IsEmpty()) PetitionMessage(*Context, TEXT("ERR_PETITION_SIGNED_S"), Name, true);
        }
    }
    if (View.DeclineRevision != State.DeclineRevision)
    {
        View.DeclineRevision = State.DeclineRevision;
        View.WaitingDecliner = State.DeclinerGuid;
    }
    if (View.WaitingDecliner)
    {
        const FString Name = PetitionPlayerName(*Context, *Handler, View.WaitingDecliner);
        if (!Name.IsEmpty())
        {
            View.WaitingDecliner = 0;
            PetitionMessage(*Context, TEXT("ERR_PETITION_DECLINED_S"), Name, true);
        }
    }
    if (View.OfferErrorRevision != State.OfferErrorRevision)
    {
        View.OfferErrorRevision = State.OfferErrorRevision;
        View.WaitingOfferError = State.OfferErrorGuid;
    }
    if (View.WaitingOfferError)
    {
        const FString Name = PetitionPlayerName(*Context, *Handler, View.WaitingOfferError);
        if (!Name.IsEmpty())
        {
            View.WaitingOfferError = 0;
            PetitionMessage(*Context, TEXT("ERR_ALREADY_IN_ARENA_TEAM_S"), Name);
        }
    }
    if (View.TurnInRevision != State.TurnInResultRevision)
    {
        View.TurnInRevision = State.TurnInResultRevision;
        switch (State.TurnInResult.Code)
        {
            case 2: PetitionMessage(*Context, TEXT("ERR_PETITION_IN_GUILD")); break;
            case 4: PetitionMessage(*Context, TEXT("ERR_PETITION_NOT_ENOUGH_SIGNATURES")); break;
            case 11: PetitionMessage(*Context, TEXT("ERR_GUILD_PERMISSIONS")); break;
            default: break;
        }
    }
}
#else
void WowLuaApi::InstallArenaBannerColorPicker(FWowLuaVM&) {}
void WowLuaApi::RegisterPetitionApi(lua_State*) {}
void WowLuaApi::UpdatePetitionState(lua_State*) {}
bool WowLuaApi::UsePetitionItem(FWowLuaContext*, uint64, uint32, const FWowItemTemplate*) { return false; }
#endif
